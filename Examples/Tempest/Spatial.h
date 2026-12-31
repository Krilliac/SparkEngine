#pragma once

#include "CameraPath.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <optional>
#include <stdexcept>
#include <windows.h>
#include <mmsystem.h>

namespace Tempest::Audio
{
    constexpr int Rate = 48000;
    constexpr int Frames = Rate / 120;
    constexpr int Duration = 50 * Rate;
    constexpr float Tau = 6.283185307f;
    using Block = std::array<std::int16_t, Frames * 2>;
    using Point = std::array<float, 3>;

    // Random access to the same band-limited textures after scrubbing. Each layer
    // has its own stream and the phase is computed from the absolute sample.
    inline float Noise(int sample, int hz, unsigned seed)
    {
        auto tap = [seed](unsigned x)
        {
            x += seed * 0x9e3779b9u;
            x = (x ^ (x >> 16)) * 0x7feb352du;
            x = (x ^ (x >> 15)) * 0x846ca68bu;
            return float((x ^ (x >> 16)) >> 8) * (3.4641f / 16777216.f) - 1.73205f;
        };
        const auto ticks = std::int64_t(sample) * hz;
        const unsigned index = unsigned(ticks / Rate);
        return std::lerp(tap(index), tap(index + 1), float(ticks % Rate) / Rate);
    }

    struct Stereo
    {
        float left{}, right{};
        void Add(Stereo gain, float value)
        {
            left += gain.left * value;
            right += gain.right * value;
        }
    };

    // Equal-power panning, finite near field and gentle shadow behind the head.
    inline Stereo Project(const Listener& ear, Point source, float radius)
    {
        float side = 0, front = 0, square = 0;
        for (int i = 0; i < 3; ++i)
        {
            const float delta = source[i] - ear.position[i];
            side += delta * ear.right[i];
            front += delta * ear.forward[i];
            square += delta * delta;
        }
        const float length = std::sqrt(square + 0.25f);
        const float pan = std::clamp(side / length, -.99f, .99f);
        const float gain = (.91f + .09f * front / length) / std::sqrt(1 + square / (radius * radius));
        return {gain * std::sqrt(1 - pan), gain * std::sqrt(1 + pan)};
    }

    struct Ramp
    {
        Stereo from, to;
        Stereo At(float phase) const
        {
            return {std::lerp(from.left, to.left, phase), std::lerp(from.right, to.right, phase)};
        }
    };

    inline float Strike(float age, float attack, float decay)
    {
        if (age < 0 || age > 6 * decay)
            return 0;
        return (1 - std::exp(-age / attack)) * std::exp(-age / decay);
    }

    // Synthesize one physics tick. Film gain ramps are reconstructible at any
    // absolute time. While flying the previous pose smooths live changes in yaw.
    inline void Mix(Block& pcm, int start, const Dynamics& dynamics, float sea, float wind, const Listener& previous,
                    const Listener& ear)
    {
        const float time = float(start) / Rate;
        const auto frame = dynamics.Sample(time);
        const auto events = dynamics.Sample(50);
        const auto pan = [&](Point p, float radius)
        { return Ramp{Project(previous, p, radius), Project(ear, p, radius)}; };
        const auto hull = [&](float z) { return Point{0, frame[0] + z * std::sin(frame[1]), z * std::cos(frame[1])}; };
        const auto motor = pan(hull(-55), 145);
        const auto bow = pan(hull(68), 165);
        const auto stern = pan(hull(-64), 165);
        const auto rig = pan({frame[4], frame[5], frame[6]}, 80);
        const auto splash = pan({events[9], dynamics.ImpactSurface(), events[10]}, 95);
        const auto gale = pan({-600, 65, 12}, 1000);
        const auto wall = pan({0, 19, 40 * (41 - time)}, 220);
        // Directions from Weather.hlsli. Thunder follows the four flashes.
        constexpr std::array<float, 4> arrivals{8.7f, 22.4f, 37.25f, 44.7f};
        const int storm = time < 16 ? 0 : time < 31 ? 1 : time < 43 ? 2 : 3;
        constexpr Point bolts[]{{-152, 60, -419}, {194, 92, 691}, {-107, 38, 198}, {-874, 110, 170}};
        const auto bolt = pan(bolts[storm], 1100);
        for (int i = 0; i < Frames; ++i)
        {
            const int sample = start + i;
            const float t = float(sample) / Rate;
            const float u = float(i + 1) / Frames;
            const float glass = std::lerp(float(previous.bridge), float(ear.bridge), u);
            const float outside = 1 - .63f * glass;
            const auto noise = [&](int hz, unsigned seed) { return Noise(sample, hz, seed); };
            const float squall = (t - 28) / 1.12f;
            const float gust = wind * std::clamp(.66f + .16f * noise(2, 1) + .21f * std::sin(.45f * t) +
                                                     .62f * std::exp(-squall * squall),
                                                 .2f, 1.6f);
            const float crank = Tau * (24 * t + .21f * std::sin(2 * t));
            Stereo out;
            out.Add(motor.At(u), (1 - .38f * glass) * (.074f * std::sin(crank) + .044f * std::sin(3 * crank) +
                                                       .026f * std::sin(5 * crank) + .026f * noise(185, 4)));
            const float howl = std::sin(Tau * (439 * t + 8 * std::sin(1.7f * t) + 1.7f * std::sin(4 * t)));
            out.Add(gale.At(u), outside * gust * (.081f * noise(490, 2) + .028f * howl));
            // Diffuse rain and turbulent air surround the listener. Individual
            // drops strike the window with independent left and right delays.
            auto rain = [&](unsigned seed)
            {
                const float tap = float(sample % 2400) / Rate;
                const float delay = .009f + .005f * Noise(sample / 2400, Rate, seed);
                return outside * gust * (.054f * noise(1900, seed + 1) + .032f * noise(Rate, seed + 2)) +
                       glass * wind * .095f * Strike(tap - delay, .0006f, .009f) * noise(6100, seed + 3);
            };
            out.left += rain(10);
            out.right += rain(20);
            auto surf = [&](unsigned seed, float wet)
            {
                const float swell = sea * (.057f + .033f * noise(1, seed));
                return outside * (swell + .38f * wet + .17f * frame[3]) *
                       (noise(350, seed + 1) + .61f * noise(4100, seed + 2));
            };
            out.Add(bow.At(u), surf(30, frame[14]));
            out.Add(stern.At(u), surf(40, frame[15]));
            out.Add(wall.At(u),
                    sea * outside * Strike(t - 37, 3, 5) * (.46f * noise(146, 50) + .24f * noise(5100, 51)));
            const float age = t - arrivals[storm];
            out.Add(bolt.At(u), outside * Strike(age, .012f, .48f) * (.64f * noise(145, 60) + .15f * noise(4900, 61)));
            float tail = 0;
            for (int j = 0; j < 5; ++j)
                tail += Strike(age - .22f * j, .17f, 1.f) * noise(105 + j * 11, 62 + j);
            out.Add(bolt.At(u), outside * .21f * tail);

            if (events[12] >= 0)
            {
                const float slip = t - events[12];
                const float clang = Strike(slip, .001f, .24f) + .75f * Strike(slip - .11f, .001f, .21f) +
                                    .68f * Strike(slip - .38f, .001f, .23f);
                out.Add(rig.At(u),
                        outside * clang *
                            (.27f * noise(5400, 70) + .18f * noise(160, 71) + .15f * std::sin(Tau * 89 * slip) +
                             .10f * std::sin(Tau * 343 * slip) + .07f * std::sin(Tau * 1038 * slip)));
            }
            if (events[8] >= 0)
            {
                const float hit = t - events[8];
                const float scale = std::clamp(events[11] / 13, .4f, 1.4f);
                const float slam = Strike(hit, .003f, .19f) * (.36f * noise(168, 80) + .28f * std::sin(Tau * 65 * hit) +
                                                               .14f * std::sin(Tau * 381 * hit));
                const float spray = Strike(hit, .018f, .71f) * (.58f * noise(310, 81) + .52f * noise(6500, 82));
                const float foam = Strike(hit - .09f, .2f, .82f) * (.19f + .08f * noise(16, 83)) * noise(3200, 84);
                out.Add(splash.At(u), scale * outside * (slam + spray + foam));
            }
            const float fade = std::clamp(std::min(2 * t, 50 - t), 0.f, 1.f);
            pcm[2 * i] = std::int16_t(27850 * fade * std::tanh(out.left));
            pcm[2 * i + 1] = std::int16_t(27850 * fade * std::tanh(out.right));
        }
    }

    struct Stream
    {
        int next = 0;
        std::optional<Listener> last;
        void Seek(int sample)
        {
            next = sample;
            last.reset();
        }
        void Fill(Block& block, const Dynamics& dynamics, float sea, float wind, std::optional<Listener> free = {})
        {
            const Listener ear = free ? *free : FilmListener(float(next) / Rate, dynamics);
            const Listener prior =
                last ? *last : (free ? ear : FilmListener(float(std::max(0, next - Frames)) / Rate, dynamics));
            Mix(block, next, dynamics, sea, wind, prior, ear);
            last = ear;
            next += Frames;
        }
    };

    inline void WriteWave(const std::filesystem::path& file, const Dynamics& dynamics, float sea, float wind,
                          bool turn = false)
    {
        const int length = turn ? 10 * Rate : Duration;
        std::ofstream out;
        out.exceptions(std::ios::badbit | std::ios::failbit);
        out.open(file, std::ios::binary | std::ios::noreplace);
        const auto word = [&](std::uint32_t value) { out.write(reinterpret_cast<const char*>(&value), sizeof(value)); };
        // Windows little-endian PCM, stereo frames of two signed 16-bit samples.
        out.write("RIFF", 4);
        word(36 + length * 4);
        out.write("WAVEfmt ", 8);
        word(16);
        word(1 | (2 << 16));
        word(Rate);
        word(Rate * 4);
        word(4 | (16 << 16));
        out.write("data", 4);
        word(length * 4);
        Block block;
        Stream stream;
        while (stream.next < length)
        {
            const int sample = stream.next;
            std::optional<Listener> listener;
            if (turn)
                listener = FreeListener(16, 11, -55, Tau * sample / length, 0);
            stream.Fill(block, dynamics, sea, wind, listener);
            if (turn && sample >= length - Rate / 4)
            {
                for (int i = 0; i < Frames * 2; ++i)
                {
                    const float fade = float(length - sample - i / 2 - 1) / (Rate / 4);
                    block[i] = std::int16_t(block[i] * fade);
                }
            }
            out.write(reinterpret_cast<const char*>(block.data()), sizeof(block));
        }
        out.close();
    }

    class Playback
    {
      public:
        explicit Playback(bool muted) : m_muted(muted)
        {
            WAVEFORMATEX format{WAVE_FORMAT_PCM, 2, Rate, Rate * 4, 4, 16, 0};
            if (muted || waveOutOpen(&m_device, WAVE_MAPPER, &format, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR)
                return;
            for (auto& slot : m_ring)
            {
                slot.header.lpData = reinterpret_cast<char*>(slot.block.data());
                slot.header.dwBufferLength = sizeof(Block);
                if (waveOutPrepareHeader(m_device, &slot.header, sizeof(WAVEHDR)) != MMSYSERR_NOERROR)
                {
                    Close();
                    break;
                }
            }
        }
        Playback(const Playback&) = delete;
        Playback& operator=(const Playback&) = delete;
        ~Playback() { Close(); }

        const wchar_t* Status() const
        {
            return m_muted ? L"Muted" : m_device ? L"Spatial stereo" : L"Audio unavailable";
        }

        void Update(double seconds, bool sync, bool paused, const Dynamics& dynamics, float sea, float wind,
                    std::optional<Listener> free)
        {
            if (!m_device)
                return;
            const int now = std::clamp(int(std::lround(seconds * Rate / Frames)), 0, Duration / Frames - 1) * Frames;
            // Retire old blocks on seek/edit, or recover if a long graphics
            // frame has exhausted the 100 ms queue.
            // Compare against consumed samples, not just the end of the queued mix.
            MMTIME cursor{};
            cursor.wType = TIME_SAMPLES;
            bool drift = false;
            if (!sync && !paused && waveOutGetPosition(m_device, &cursor, sizeof(cursor)) == MMSYSERR_NOERROR)
            {
                const int frames = cursor.wType == TIME_SAMPLES ? int(cursor.u.sample)
                                 : cursor.wType == TIME_BYTES ? int(cursor.u.cb / 4)
                                 : cursor.wType == TIME_MS ? int(cursor.u.ms * (Rate / 1000)) : -1;
                drift = frames >= 0 && std::abs(m_origin + frames - now) > 5 * Frames;
            }
            if (sync || drift ||
                (!paused && (now > m_stream.next + Frames || m_stream.next > now + int(m_ring.size() + 4) * Frames)))
            {
                if (waveOutReset(m_device) != MMSYSERR_NOERROR)
                    return Close();
                m_origin = now;
                m_stream.Seek(now);
                m_slot = 0;
            }
            if (paused)
                return;
            for (size_t i = 0; i < m_ring.size() && m_stream.next < Duration; ++i)
            {
                auto& slot = m_ring[m_slot];
                if (slot.header.dwFlags & WHDR_INQUEUE)
                    break;
                m_stream.Fill(slot.block, dynamics, sea, wind, free);
                if (waveOutWrite(m_device, &slot.header, sizeof(WAVEHDR)) != MMSYSERR_NOERROR)
                    return Close();
                m_slot = (m_slot + 1) % m_ring.size();
            }
        }

      private:
        void Close()
        {
            if (!m_device)
                return;
            waveOutReset(m_device);
            for (auto& slot : m_ring)
                if (slot.header.dwFlags & WHDR_PREPARED)
                    waveOutUnprepareHeader(m_device, &slot.header, sizeof(WAVEHDR));
            waveOutClose(m_device);
            m_device = nullptr;
        }
        struct Slot
        {
            WAVEHDR header{};
            Block block;
        };
        bool m_muted;
        HWAVEOUT m_device{};
        int m_origin = 0;
        Stream m_stream;
        std::array<Slot, 12> m_ring{};
        size_t m_slot = 0;
    };
} // namespace Tempest::Audio

namespace Tempest
{
    inline void TurnDemo(const std::filesystem::path& output)
    {
        Audio::WriteWave(output, Dynamics{}, 1, 1, true);
    }

    inline void CheckAudio()
    {
        using namespace Audio;
        // Isolate the engine on flat water in still air. Test the actual PCM.
        {
            const Dynamics calm(0, 0, 1);
            const auto measure = [&](float x, float yaw)
            {
                Stream live;
                live.Seek(3 * Rate);
                Stereo power;
                for (int i = 0; i < 12; ++i)
                {
                    Block pcm;
                    live.Fill(pcm, calm, 0, 0, FreeListener(x, 0, -55, yaw, 0));
                    for (int j = 0; j < Frames; ++j)
                    {
                        power.left += float(pcm[2 * j]) * pcm[2 * j];
                        power.right += float(pcm[2 * j + 1]) * pcm[2 * j + 1];
                    }
                }
                return power;
            };
            const auto left = measure(10, 0), right = measure(-10, 0);
            const auto reverse = measure(10, .5f * Tau), farEar = measure(600, 0);
            if (!(left.left > 50 * left.right && right.right > 50 * right.left && reverse.right > 50 * reverse.left))
                throw std::runtime_error("Engine stereo image did not reverse with listener position and yaw");
            if (!(left.left > 10 * farEar.left && farEar.left > 0))
                throw std::runtime_error("Engine distance attenuation failed");
        }
        const Dynamics storm;
        Stream offline, live;
        Block reference{}, actual{};
        for (int sample : {3 * Rate, 18 * Rate, 29 * Rate, 41 * Rate})
        {
            while (offline.next <= sample)
                offline.Fill(reference, storm, 1, 1);
            live.Seek(sample);
            live.Fill(actual, storm, 1, 1);
            if (actual != reference || std::ranges::all_of(actual, [](auto value) { return value == 0; }))
                throw std::runtime_error("Seeked live block differs from sequential non-silent export");
        }
    }
} // namespace Tempest
