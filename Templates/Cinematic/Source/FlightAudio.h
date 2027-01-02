/** @file FlightAudio.h @brief Skyrail Express transport for the public game SDK. */
#pragma once

#include <Spark/SparkSDK.h>
#include <Spark/NativeDiagnostics.h>

#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

namespace Skyrail::AudioDetail
{
    namespace fs = std::filesystem;
    inline constexpr std::size_t VideoFrames = 576;
    inline constexpr std::size_t SamplesPerFrame = 2000;
    inline constexpr std::size_t FrameBytes = SamplesPerFrame * 4;
    inline constexpr std::size_t DataBytes = VideoFrames * FrameBytes;
    inline constexpr std::size_t HeaderBytes = 44;
    inline constexpr std::string_view Asset = "Assets/Audio/skyrail_flight.wav";

    inline std::string Utf8(const fs::path& path)
    {
        const auto u = path.generic_u8string();
        return {reinterpret_cast<const char*>(u.data()), u.size()};
    }

    inline void Put32(char* dest, std::size_t value)
    {
        for (int i = 0; i < 4; ++i)
        {
            dest[i] = static_cast<char>((value >> (8 * i)) & 255u);
        }
    }

    // This single authored master has a canonical header. Never parse arbitrary
    // chunk lengths or allocate from data supplied by a project file.
    inline std::array<char, HeaderBytes> Header(std::size_t bytes)
    {
        std::array<char, HeaderBytes> h{};
        std::memcpy(h.data(), "RIFF", 4);
        Put32(h.data() + 4, bytes + 36);
        std::memcpy(h.data() + 8, "WAVEfmt ", 8);
        Put32(h.data() + 16, 16);
        h[20] = 1;
        h[22] = 2;
        Put32(h.data() + 24, 48000);
        Put32(h.data() + 28, 192000);
        h[32] = 4;
        h[34] = 16;
        std::memcpy(h.data() + 36, "data", 4);
        Put32(h.data() + 40, bytes);
        return h;
    }

    inline bool ReadHeader(std::ifstream& in)
    {
        std::array<char, HeaderBytes> header{};
        return static_cast<std::streamoff>(in.tellg()) == static_cast<std::streamoff>(DataBytes + HeaderBytes) &&
               in.seekg(0) && in.read(header.data(), static_cast<std::streamsize>(header.size())) &&
               header == Header(DataBytes);
    }

    inline std::vector<char> Tail(const fs::path& path, double frame)
    {
        if (!std::isfinite(frame) || frame < 0 || frame >= static_cast<double>(VideoFrames))
        {
            return {};
        }
        std::ifstream in(path, std::ios::binary | std::ios::ate);
        if (!ReadHeader(in))
        {
            return {};
        }
        const auto offset = static_cast<std::size_t>(frame * SamplesPerFrame) * 4;
        if (offset >= DataBytes)
        {
            return {};
        }
        const auto bytes = DataBytes - offset;
        std::vector<char> suffix(bytes + HeaderBytes);
        const auto header = Header(bytes);
        std::memcpy(suffix.data(), header.data(), HeaderBytes);
        in.seekg(static_cast<std::streamoff>(HeaderBytes + offset));
        if (!in.read(suffix.data() + HeaderBytes, static_cast<std::streamsize>(bytes)))
        {
            return {};
        }
        return suffix;
    }

    // The host copies PCM synchronously. A seek file never outlives its load.
    class Scratch
    {
      public:
        Scratch() = default;
        Scratch(const Scratch&) = delete;
        Scratch& operator=(const Scratch&) = delete;
        ~Scratch()
        {
            std::error_code ec;
            if (m_wrote)
            {
                fs::remove(m_file, ec);
            }
            if (m_owns)
            {
                fs::remove(m_folder, ec);
            }
        }
        bool Write(const std::vector<char>& bytes)
        {
            if (m_owns || bytes.empty())
            {
                return false;
            }
            const auto root = fs::canonical(fs::temp_directory_path());
            if (root == fs::canonical(fs::current_path()))
            {
                return false;
            }
            const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
            for (int i = 0; i < 8; ++i)
            {
                m_folder = root / ("spark-skyrail-" + std::to_string(stamp) + "-" + std::to_string(i));
                if (fs::create_directory(m_folder))
                {
                    m_owns = true;
                    break;
                }
            }
            if (!m_owns)
            {
                return false;
            }
            m_file = m_folder / "flight.wav";
            std::FILE* out = nullptr;
#ifdef _MSC_VER
            if (_wfopen_s(&out, m_file.c_str(), L"wbx") != 0)
            {
                return false;
            }
#elif defined(_WIN32)
            out = _wfopen(m_file.c_str(), L"wbx");
#else
            out = std::fopen(m_file.c_str(), "wbx");
#endif
            if (!out)
            {
                return false;
            }
            m_wrote = true;
            const auto n = std::fwrite(bytes.data(), 1, bytes.size(), out);
            return std::fclose(out) == 0 && n == bytes.size();
        }
        const fs::path& File() const { return m_file; }

      private:
        fs::path m_folder, m_file;
        bool m_owns = false, m_wrote = false;
    };
} // namespace Skyrail::AudioDetail

namespace Skyrail
{
    // Game thread only. No changes to host-wide gain or unrelated sounds.
    class FlightAudio
    {
      public:
        FlightAudio() = default;
        FlightAudio(const FlightAudio&) = delete;
        FlightAudio& operator=(const FlightAudio&) = delete;
        void Open(Spark::IEngineContext* context, Spark::TemplateSceneSessionId session, bool capture)
        {
            Close();
            if (capture || !context || context->IsHeadless() || !context->GetAudio())
            {
                return;
            }
#ifndef _WIN32
            // PlatformAudioStubs accepts source buffers without playing them.
            (void)session;
#else
            auto* scene = context->GetTemplateSceneService();
            if (!scene || !scene->IsSessionActive(session))
            {
                return;
            }
            const auto root = scene->GetProjectRootUtf8(session);
            if (root.empty())
            {
                return;
            }
            try
            {
                namespace fs = std::filesystem;
                const auto base =
                    fs::canonical(fs::path(std::u8string(reinterpret_cast<const char8_t*>(root.data()), root.size())));
                m_engine = context->GetAudio();
                m_master = "Skyrail.Flight." + std::to_string(session);
                m_tail = m_master + ".Resume";
                m_file = base / AudioDetail::Asset;
                if (Host::AudioHasSound(m_engine, m_tail) || !PrepareMaster())
                {
                    m_engine = nullptr;
                    return;
                }
                // Startup continues after OnLoad. Keep the prepared cue silent
                // until the first live frame has actually been applied.
                m_ready = true;
            }
            catch (const std::exception&)
            {
                Close();
            }
#endif
        }

        void Close()
        {
            Stop();
            ReleaseMaster();
            m_engine = nullptr;
            m_ready = false;
            m_started = false;
            m_muted = false;
            m_playing = false;
            m_frame = 0;
            m_file.clear();
        }

        [[nodiscard]] bool Available() const { return m_ready; }
        [[nodiscard]] bool Muted() const { return m_muted; }
        [[nodiscard]] bool Playing() const
        {
            return m_voice && Host::AudioIsSourcePlayingForSound(m_engine, m_voice, m_suffix ? m_tail : m_master);
        }
        void ToggleMute()
        {
            if (!m_ready)
            {
                return;
            }
            m_muted = !m_muted;
            if (Playing())
            {
                Host::AudioSetSourceVolume(m_engine, m_voice, Gain());
            }
        }

        void Replay()
        {
            if (!m_ready || !m_started)
            {
                return;
            }
            Stop();
            m_playing = true;
            m_frame = 0;
            try
            {
                if (PrepareMaster())
                {
                    m_voice = Host::AudioPlaySound(m_engine, m_master, Gain(), 1.0f, false);
                    if (!m_voice)
                    {
                        ReleaseMaster();
                    }
                }
            }
            catch (const std::exception&)
            {
                ReleaseMaster();
            }
        }

        void Sync(double frame, bool playing, bool liveUpdate = false)
        {
            if (!m_ready)
            {
                return;
            }
            if (!std::isfinite(frame) || frame < 0 || frame >= static_cast<double>(AudioDetail::VideoFrames))
            {
                Stop();
                m_playing = false;
                return;
            }

            if (!m_started)
            {
                // Host pause/resume, a transport click or a seek may precede
                // the first update. None may start a voice behind a loading screen.
                if (!liveUpdate || !playing)
                {
                    m_frame = frame;
                    return;
                }
                m_started = true;
                if (m_frame > 0 && frame >= m_frame)
                {
                    Resume(frame);
                }
                else
                {
                    Replay();
                }
            }
            else if (!playing)
            {
                Stop();
            }
            else if (!m_playing && frame > 0)
            {
                Resume(frame);
            }
            else if (!m_playing || frame < m_frame)
            {
                Replay();
            }
            m_frame = frame;
            m_playing = playing;
        }

      private:
        using Host = Spark::NativeDiagnostics;
        [[nodiscard]] float Gain() const { return m_muted ? 0.f : .91f; }

        bool PrepareMaster()
        {
            if (m_masterLoaded)
            {
                return true;
            }
            if (Host::AudioHasSound(m_engine, m_master) || !std::filesystem::is_regular_file(m_file) ||
                std::filesystem::canonical(m_file) != m_file)
            {
                return false;
            }
            std::ifstream in(m_file, std::ios::binary | std::ios::ate);
            if (!AudioDetail::ReadHeader(in))
            {
                return false;
            }
            in.close();
            m_masterLoaded = Host::AudioLoadSound(m_engine, m_master, AudioDetail::Utf8(m_file));
            return m_masterLoaded;
        }

        void ReleaseMaster()
        {
            if (m_masterLoaded)
            {
                Host::AudioUnloadSound(m_engine, m_master);
                m_masterLoaded = false;
            }
        }

        void Stop()
        {
            // RetireVoices must still see the sound association to wait for XAudio2
            // before freeing its PCM. A plain stop first would detach the pooled voice.
            if (m_suffix)
            {
                Host::AudioUnloadSound(m_engine, m_tail);
                m_suffix = false;
            }
            else if (m_voice)
            {
                ReleaseMaster();
            }
            if (m_voice)
            {
                // The source is retired. Drop its generation-checked SDK token.
                Host::AudioStopSound(m_engine, m_voice);
                m_voice = nullptr;
            }
        }

        // SDK v17 has no arbitrary seek. Resume from an exact stereo sample
        // boundary using one short-lived, uniquely owned file. Stay silent on
        // failure so the startup sound never plays over a later shot.
        void Resume(double frame)
        {
            Stop();
            try
            {
                if (Host::AudioHasSound(m_engine, m_tail) || !std::filesystem::is_regular_file(m_file) ||
                    std::filesystem::canonical(m_file) != m_file)
                {
                    return;
                }
                AudioDetail::Scratch temp;
                if (!temp.Write(AudioDetail::Tail(m_file, frame)))
                {
                    return;
                }
                m_suffix = Host::AudioLoadSound(m_engine, m_tail, AudioDetail::Utf8(temp.File()));
                if (m_suffix)
                {
                    m_voice = Host::AudioPlaySound(m_engine, m_tail, Gain(), 1.0f, false);
                }
                if (!m_voice)
                {
                    Stop();
                }
            }
            catch (const std::exception&)
            {
                Stop();
            }
        }

        ::AudioEngine* m_engine = nullptr;
        void* m_voice = nullptr;
        std::filesystem::path m_file;
        std::string m_master, m_tail;
        bool m_ready = false, m_muted = false, m_playing = false, m_suffix = false;
        bool m_masterLoaded = false;
        bool m_started = false;
        double m_frame = 0;
    };
} // namespace Skyrail
