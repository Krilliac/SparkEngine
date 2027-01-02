#include <cstdint>
#include "GameViewRecorder.h"
#include "CaptureWriter.h"

#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <system_error>
#include <thread>
#include <utility>

namespace SparkEditor
{
#ifdef _WIN32
    namespace
    {
        namespace fs = std::filesystem;
        using Capture::Check;
        using Capture::TicksPerSecond;

        struct ComSession
        {
            ComSession() { Check(CoInitializeEx(nullptr, COINIT_MULTITHREADED), "Initialize capture COM thread"); }
            ~ComSession() { CoUninitialize(); }
        };

        // Encode directly into one file on the destination volume. A private, freshly created
        // directory lets filename-based codecs open the file without racing another recording.
        class PendingFile
        {
          public:
            explicit PendingFile(const fs::path& destination)
            {
                if (fs::exists(destination))
                {
                    throw std::runtime_error("Capture destination already exists");
                }
                fs::create_directories(destination.parent_path());
                GUID id{};
                Check(CoCreateGuid(&id), "Create capture ID");
                wchar_t name[40]{};
                if (!StringFromGUID2(id, name, 40))
                {
                    throw std::runtime_error("Create temporary capture name");
                }
                m_directory = destination.parent_path() / (std::wstring(L".spark-") + name);
                m_file = m_directory / L"capture";
                m_file.replace_extension(destination.extension());
                if (!fs::create_directory(m_directory))
                {
                    throw std::runtime_error("Create temporary capture directory");
                }
            }

            ~PendingFile()
            {
                if (!m_published)
                {
                    DeleteFileW(m_file.c_str());
                }
                RemoveDirectoryW(m_directory.c_str());
            }

            const fs::path& Path() const { return m_file; }

            void Publish(const fs::path& destination)
            {
                if (!fs::file_size(m_file))
                {
                    throw std::runtime_error("Encoder produced an empty file");
                }
                // No MOVEFILE_REPLACE_EXISTING, even if another process raced our initial check.
                if (!MoveFileExW(m_file.c_str(), destination.c_str(), MOVEFILE_WRITE_THROUGH))
                {
                    throw std::system_error(static_cast<int>(GetLastError()), std::system_category(),
                                            "Publish capture");
                }
                m_published = true;
            }

          private:
            fs::path m_directory;
            fs::path m_file;
            bool m_published = false;
        };

        void Validate(const CaptureSettings& settings)
        {
            const bool video = settings.format == CaptureFormat::Mp4;
            const bool gif = settings.format == CaptureFormat::Gif;
            const auto name = settings.output.filename().native();
            const auto ext = settings.output.extension();
            if ((!video && !gif && settings.format != CaptureFormat::Png) ||
                ext != (video ? L".mp4"
                        : gif ? L".gif"
                              : L".png") ||
                name.find(L':') != std::wstring::npos || settings.output.native().find(L'\0') != std::wstring::npos)
            {
                throw std::runtime_error("Expected a capture filename ending in .png, .gif or .mp4");
            }
            if (!settings.width || !settings.height || settings.width > 8192 || settings.height > 8192 ||
                settings.width * settings.height > 4096 * 2304)
            {
                throw std::runtime_error("Invalid or oversized Game View dimensions");
            }
            if (video && ((settings.width | settings.height) & 1u))
            {
                throw std::runtime_error("H.264 capture needs even width and height");
            }
            if (!settings.fps || settings.fps > (gif ? 50u : 60u) || !std::isfinite(settings.maxSeconds) ||
                settings.maxSeconds < 0.01 || settings.maxSeconds > 600.0)
            {
                throw std::runtime_error("Invalid capture rate or duration");
            }
            if (!settings.cues.empty() && (!video || settings.projectRoot.empty()))
            {
                throw std::runtime_error("Audio cues require MP4 and a project root");
            }
        }
    } // namespace
#endif

    struct GameViewRecorder::Impl
    {
        std::mutex mutex;
        CaptureStatus status;
        std::thread worker;

#ifdef _WIN32
        struct Frame
        {
            std::vector<std::uint8_t> rgba;
            std::int64_t time;
        };

        CaptureSettings settings;
        std::condition_variable changed;
        std::deque<Frame> queue;
        std::size_t queueLimit = 0;
        std::size_t frameBytes = 0;
        std::uint64_t accepted = 0;
        std::int64_t last = -1;
        std::int64_t stopTime = 0;
        std::int64_t cap = 0;

        void StopLocked(double seconds)
        {
            if (!status.accepting)
            {
                return;
            }
            status.accepting = false;
            const auto requested = std::isfinite(seconds) && seconds > 0
                                       ? std::llround(std::min(seconds, settings.maxSeconds) * TicksPerSecond)
                                       : 0;
            stopTime = std::min(cap, requested > last ? requested : last + TicksPerSecond / settings.fps);
            changed.notify_one();
        }

        void Encode()
        {
            ComSession com;
            PendingFile pending(settings.output);
            auto writer = settings.format == CaptureFormat::Mp4 ? Capture::OpenVideo(settings, pending.Path())
                                                                : Capture::OpenImage(settings, pending.Path());
            const auto ready = [this] { return !queue.empty() || !status.accepting; };
            for (;;)
            {
                Frame frame;
                std::int64_t end;
                {
                    std::unique_lock lock(mutex);
                    changed.wait(lock, ready);
                    if (queue.empty())
                    {
                        if (settings.expectedFrames && accepted != settings.expectedFrames)
                            throw std::runtime_error(
                                "Sequence export interrupted. Keep Game View visible until it finishes.");
                        if (accepted == 0 || status.written != accepted)
                        {
                            throw std::runtime_error("Capture stopped without a complete set of frames");
                        }
                        break;
                    }
                    frame = std::move(queue.front());
                    queue.pop_front();
                    changed.wait(lock, ready);
                    end = queue.empty() ? stopTime : queue.front().time;
                }

                writer->Write(frame.rgba, frame.time, end);
                std::lock_guard lock(mutex);
                ++status.written;
                status.seconds = static_cast<double>(end) / TicksPerSecond;
            }
            writer->Finish();
            writer.reset(); // Close the codec's stream before the same-volume rename.
            pending.Publish(settings.output);
        }

        void Run()
        {
            std::string error;
            try
            {
                Encode();
            }
            catch (const std::exception& failure)
            {
                error = failure.what();
            }
            catch (...)
            {
                error = "Unexpected capture encoder failure";
            }
            std::lock_guard lock(mutex);
            queue.clear();
            status.active = false;
            status.accepting = false;
            status.succeeded = error.empty();
            status.error = std::move(error);
        }
#endif
    };

    GameViewRecorder::GameViewRecorder() : m_impl(std::make_unique<Impl>()) {}

    GameViewRecorder::~GameViewRecorder()
    {
        Wait();
    }

    bool GameViewRecorder::Start(const CaptureSettings& requested)
    {
        auto& state = *m_impl;
        std::lock_guard lock(state.mutex);
        if (state.status.active)
        {
            return false;
        }
        // An inactive worker has released its final lock and will never touch this state again.
        if (state.worker.joinable())
        {
            state.worker.join();
        }
        state.status = {};
        state.status.output = requested.output;
#ifdef _WIN32
        try
        {
            CaptureSettings settings = requested;
            Validate(settings);
            settings.output = fs::absolute(settings.output);
            if (!settings.cues.empty())
            {
                settings.projectRoot = fs::absolute(settings.projectRoot);
            }
            state.status.output = settings.output;
            state.frameBytes = static_cast<std::size_t>(settings.width) * settings.height * 4;
            state.queueLimit = std::clamp<std::size_t>((64u << 20) / state.frameBytes, 1, 4);
            state.cap = std::llround(settings.maxSeconds * TicksPerSecond);
            state.settings = std::move(settings);
            state.accepted = 0;
            state.last = -1;
            state.worker = std::thread(&Impl::Run, &state);
            state.status.active = true;
            state.status.accepting = true;
            return true;
        }
        catch (const std::exception& failure)
        {
            state.status.error = failure.what();
        }
#else
        state.status.error = "Game View recording requires Windows Imaging Component and Media Foundation";
#endif
        return false;
    }

    bool GameViewRecorder::CanSubmit() const
    {
#ifdef _WIN32
        std::lock_guard lock(m_impl->mutex);
        return m_impl->status.accepting && m_impl->queue.size() < m_impl->queueLimit;
#else
        return false;
#endif
    }

    bool GameViewRecorder::Submit(std::vector<std::uint8_t>&& rgba, double seconds)
    {
#ifdef _WIN32
        auto& state = *m_impl;
        std::lock_guard lock(state.mutex);
        if (!state.status.accepting)
        {
            return false;
        }
        if (!std::isfinite(seconds) || seconds < 0 || rgba.size() != state.frameBytes)
        {
            ++state.status.dropped;
            return false;
        }
        const auto time = std::llround(std::min(seconds, state.settings.maxSeconds) * TicksPerSecond);
        if (time >= state.cap)
        {
            state.StopLocked(state.settings.maxSeconds);
            return false;
        }
        if (time <= state.last || state.queue.size() >= state.queueLimit)
        {
            ++state.status.dropped;
            return false;
        }

        state.queue.push_back({std::move(rgba), state.accepted == 0 ? 0 : time});
        ++state.accepted;
        state.last = time;
        if (state.settings.format == CaptureFormat::Png)
        {
            state.StopLocked(-1.0);
        }
        state.changed.notify_one();
        return true;
#else
        (void)rgba;
        (void)seconds;
        return false;
#endif
    }

    void GameViewRecorder::Stop(double seconds)
    {
#ifdef _WIN32
        std::lock_guard lock(m_impl->mutex);
        m_impl->StopLocked(seconds);
#else
        (void)seconds;
#endif
    }

    CaptureStatus GameViewRecorder::Status() const
    {
        std::lock_guard lock(m_impl->mutex);
        return m_impl->status;
    }

    void GameViewRecorder::Wait()
    {
        Stop();
        if (m_impl->worker.joinable())
        {
            m_impl->worker.join();
        }
    }
} // namespace SparkEditor
