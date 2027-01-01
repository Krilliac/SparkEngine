/**
 * @file Audio.h
 * @brief Verdant's 48 kHz stereo field mix. The render thread owns the immutable
 * stem bank and a fixed XAudio2 queue. The offline path needs no audio device.
 */
#pragma once

#include <windows.h>
#include <objbase.h>
#include <xaudio2.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <thread>
#include <vector>

namespace Verdant
{
    class Audio
    {
        // ForestSound.py --stems writes exactly this interleaved PCM layout.
        static constexpr unsigned Rate = 48000, Frames = Rate * 48, Block = Rate / 50;
        enum Source : unsigned
        {
            Wind = 0,
            Rain = 2,
            Insects = 4,
            Falls = 6,
            Stream = 8,
            Birds = 10,
            Thunder = 12,
            Channels = 14
        };
        using SourceFrame = std::array<int16_t, Channels>;
        using Buffer = std::array<int16_t, Block * 2>;
        struct Header
        {
            char riff[4] = {'R', 'I', 'F', 'F'};
            uint32_t length;
            char waveFmt[8] = {'W', 'A', 'V', 'E', 'f', 'm', 't', ' '};
            uint32_t fmtLength = 16;
            uint16_t pcm = 1, channels;
            uint32_t rate = Rate, bytesPerSec;
            uint16_t align, bits = 16;
            char data[4] = {'d', 'a', 't', 'a'};
            uint32_t bytes;

            explicit Header(uint16_t count)
                : length(36 + Frames * count * 2), channels(count), bytesPerSec(Rate * count * 2),
                  align(uint16_t(count * 2)), bytes(length - 36)
            {
            }
        };
        static_assert(sizeof(Header) == 44 && sizeof(SourceFrame) == Channels * 2);

        struct Stereo
        {
            float left = 0, right = 0;
        };
        using Gains = std::array<Stereo, Channels>;
        struct Mix
        {
            unsigned cursor = 0;
            Gains previous{};
            std::array<unsigned, 2> delay{};
        };

        static float Smooth(float u) noexcept
        {
            u = std::clamp(u, 0.f, 1.f);
            return u * u * (3 - 2 * u);
        }

        // Mirror View.hlsli's river centreline, including the upstream tour.
        static float Bank(float z) noexcept
        {
            return (1 - Smooth((z - 30) / 16)) * 1.75f * std::sin(.134f * z) +
                   Smooth((-z - 30) / 55) * (8 * std::sin(.046f * z) + 4 * std::sin(.089f * z));
        }

        static Gains Place(const auto& c, Mix& mix) noexcept
        {
            Gains gains{};
            const float rain = std::clamp(c.storm, 0.f, 1.f);
            const float wind =
                std::sqrt(std::clamp(c.wind, 0.f, 4.f)) * (.86f + .98f * rain) * (1 + .28f * Smooth(c.eye.y / 32));
            // The listener is immersed in these two diffuse stereo fields.
            gains[Wind].left = gains[Wind + 1].right = wind;
            gains[Rain].left = gains[Rain + 1].right = rain;

            // Finite source radius avoids a singularity inside a waterfall or tree.
            // Project onto the actual camera basis, with mild rear attenuation.
            auto point = [&](unsigned channel, float x, float y, float z, float radius, float level)
            {
                x -= c.eye.x;
                y -= c.eye.y;
                z -= c.eye.z;
                const float distance = std::sqrt(x * x + y * y + z * z);
                auto dot = [&](const auto& v) { return (x * v.x + y * v.y + z * v.z) / std::max(distance, 1.f); };
                const float pan = std::clamp(dot(c.right), -.94f, .94f);
                const float gain =
                    level * (.86f + .14f * dot(c.forward)) * radius / std::sqrt(radius * radius + distance * distance);
                gains[channel].left += gain * std::sqrt(.5f - .5f * pan);
                gains[channel].right += gain * std::sqrt(.5f + .5f * pan);
                return distance;
            };

            // The two sheets in Falls.hlsli launch at 2.0 and 1.41 m/s.
            point(Falls, -1.65f, 2, 50.076f, 17, 1.08f);
            point(Falls + 1, 1.65f, 5, 51.38f, 15, 1.f);
            for (unsigned i = 0; i < 2; ++i)
            {
                const float side = i ? 1.f : -1.f;
                const float z = std::min(c.eye.z + side * 2, 49.f);
                point(Stream + i, Bank(z) + side * 2, .1f, z, 7, 1.2f);

                // Blend between stationary trees along each bank, so crossing
                // a tile boundary never teleports an audible bird.
                const float row = (c.eye.z + side * 9) / 42;
                const float u = Smooth(row - std::floor(row));
                for (int j = 0; j < 2; ++j)
                {
                    const float tree = (std::floor(row) + j) * 42 - side * 9;
                    const float dry = (j ? u : 1 - u) * (1 - rain);
                    point(Insects + i, Bank(tree) + side * 7, 4, tree, 20, dry);
                    point(Birds + i, Bank(tree) + side * 10, i ? 9.f : 18.f, tree, 32, dry * 1.32f);
                }
            }

            // Latch range at each flash, or on resuming after a stall. A
            // subsequent cut must not seek within the same thunder roll.
            const float d0 = point(Thunder, -110, 70, 294, 288, 2.83f * rain);
            const float d1 = point(Thunder + 1, 78, 49, 174, 158, 2.83f * rain);
            if (mix.cursor <= Rate * 32 || !mix.delay[0])
                mix.delay[0] = unsigned(std::min(d0 / 343.f, 48.f) * Rate);
            if (mix.cursor <= Rate * 40 + Rate / 2 || !mix.delay[1])
                mix.delay[1] = unsigned(std::min(d1 / 343.f, 48.f) * Rate);
            return gains;
        }

        void Render(const auto& listener, Mix& mix, Buffer& output) const noexcept
        {
            const Gains target = Place(listener, mix);
            for (unsigned n = 0; n < Block; ++n)
            {
                const unsigned frame = mix.cursor + n;
                const float u = float(n + 1) / Block;
                Stereo sum{};
                for (unsigned channel = 0; channel < Channels; ++channel)
                {
                    const unsigned lag = channel < Thunder ? 0 : mix.delay[channel - Thunder];
                    if (frame < lag)
                        continue;
                    const float sample = float(m_bank[frame - lag][channel]) / 32767;
                    const auto& a = mix.previous[channel];
                    const auto& b = target[channel];
                    sum.left += sample * (a.left + (b.left - a.left) * u);
                    sum.right += sample * (a.right + (b.right - a.right) * u);
                }
                const float fade = Smooth(frame / (.24f * Rate)) * Smooth((Frames - frame - 1) / (.65f * Rate));
                auto encode = [&](float s) { return int16_t(std::round(29490.f * std::tanh(s * fade * 1.67f))); };
                output[n * 2] = encode(sum.left);
                output[n * 2 + 1] = encode(sum.right);
            }
            mix.previous = target;
            mix.cursor = (mix.cursor + Block) % Frames;
        }

        static void Require(HRESULT hr, const char* operation)
        {
            if (FAILED(hr))
                throw std::runtime_error(operation);
        }

        void Open()
        {
            if (!m_engine)
            {
                const auto hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
                if (hr != RPC_E_CHANGED_MODE)
                    Require(hr, "COM initialization failed");
                m_com = SUCCEEDED(hr);
                Require(XAudio2Create(&m_engine), "XAudio2 initialization failed");
            }
            if (!m_master)
                Require(m_engine->CreateMasteringVoice(&m_master), "No XAudio2 output device");
            const WAVEFORMATEX format{WAVE_FORMAT_PCM, 2, Rate, Rate * 4, 4, 16, 0};
            Require(m_engine->CreateSourceVoice(&m_voice, &format), "Cannot create Verdant source voice");
        }

      public:
        explicit Audio(const std::filesystem::path& path)
        {
            std::ifstream stream(path, std::ios::binary | std::ios::ate);
            const Header expected(Channels);
            Header actual(0);
            if (stream.tellg() != std::streamoff(sizeof(Header) + expected.bytes) ||
                !stream.seekg(0).read(reinterpret_cast<char*>(&actual), sizeof(actual)) ||
                std::memcmp(&actual, &expected, sizeof(Header)))
                throw std::runtime_error("Missing or invalid Verdant.stems.wav. Run ForestSound.py --stems");
            m_bank.resize(Frames);
            if (!stream.read(reinterpret_cast<char*>(m_bank.data()), expected.bytes))
                throw std::runtime_error("Cannot read Verdant audio sources");
        }

        Audio(const Audio&) = delete;
        Audio& operator=(const Audio&) = delete;
        ~Audio()
        {
            Restart();
            if (m_master)
                m_master->DestroyVoice();
            if (m_engine)
                m_engine->Release();
            if (m_com)
                CoUninitialize();
        }

        void Restart() noexcept
        {
            // DestroyVoice synchronizes with the engine. A plain flush could
            // leave the currently playing buffer owned by the audio thread.
            if (m_voice)
                m_voice->DestroyVoice();
            m_voice = nullptr;
            m_mix = {};
            m_write = 0;
        }

        void Update(const auto& listener)
        {
            if (!m_voice)
                Open();
            XAUDIO2_VOICE_STATE state{};
            m_voice->GetState(&state);
            if (!state.BuffersQueued)
            {
                // Also re-sync on restore from minimization or a long render stall.
                m_mix = {};
                m_mix.cursor = (unsigned(listener.time * Rate) % Frames) / Block * Block;
            }
            // A queued count includes the active buffer. Only the oldest
            // completed slots can be reused in this single-producer FIFO.
            for (unsigned queued = state.BuffersQueued; queued < m_ring.size(); ++queued)
            {
                Buffer& block = m_ring[m_write];
                Render(listener, m_mix, block);
                XAUDIO2_BUFFER packet{};
                packet.AudioBytes = sizeof(block);
                packet.pAudioData = reinterpret_cast<const BYTE*>(block.data());
                Require(m_voice->SubmitSourceBuffer(&packet), "XAudio2 submission failed");
                m_write = (m_write + 1) % m_ring.size();
            }
            if (!state.BuffersQueued && !state.SamplesPlayed)
                Require(m_voice->Start(), "XAudio2 playback failed");
        }

        void Export(const std::filesystem::path& path, const auto& camera) const
        {
            std::ofstream file;
            file.exceptions(std::ios::failbit | std::ios::badbit);
            file.open(path, std::ios::binary | std::ios::noreplace);
            const Header header(2);
            file.write(reinterpret_cast<const char*>(&header), sizeof(header));
            Mix mix{};
            Buffer block;
            for (unsigned frame = 0; frame < Frames; frame += Block)
            {
                Render(camera(float(frame) / Rate), mix, block);
                file.write(reinterpret_cast<const char*>(block.data()), sizeof(block));
            }
            file.close();
        }

        uint64_t CheckDevice(const auto& camera)
        {
            using Clock = std::chrono::steady_clock;
            uint64_t consumed = 0;
            for (int pass = 0; pass < 2; ++pass)
            {
                Restart();
                Open();
                Require(m_voice->SetVolume(0), "Cannot mute audio smoke check");
                const auto start = Clock::now();
                XAUDIO2_VOICE_STATE state{};
                while (state.SamplesPlayed < 2 * Block * m_ring.size())
                {
                    const auto elapsed = Clock::now() - start;
                    if (elapsed > std::chrono::seconds(3))
                        throw std::runtime_error("XAudio2 did not consume two full buffer rings");
                    Update(camera(std::chrono::duration<float>(elapsed).count()));
                    std::this_thread::sleep_for(std::chrono::milliseconds(5));
                    m_voice->GetState(&state);
                }
                consumed += state.SamplesPlayed;
            }
            Restart();
            return consumed;
        }

      private:
        std::vector<SourceFrame> m_bank;
        std::array<Buffer, 5> m_ring;
        size_t m_write = 0;
        Mix m_mix{};
        IXAudio2* m_engine = nullptr;
        IXAudio2MasteringVoice* m_master = nullptr;
        IXAudio2SourceVoice* m_voice = nullptr;
        bool m_com = false;
    };
} // namespace Verdant
