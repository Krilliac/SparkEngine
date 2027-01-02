/**
 * @file GameViewRecorder.h
 * @brief Asynchronous capture of top-down Game View RGBA8 frames.
 */
#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace SparkEditor
{
    enum class CaptureFormat : std::uint8_t
    {
        Png,
        Gif,
        Mp4
    };

    struct CaptureCue
    {
        float time = 0.0f; ///< Start in seconds relative to the recording.
        std::string name;
        std::string path; ///< UTF-8 WAV path relative to projectRoot.
    };

    struct CaptureSettings
    {
        CaptureFormat format = CaptureFormat::Png;
        std::filesystem::path output; ///< File including extension. Existing files are never replaced.
        std::uint32_t width = 0;
        std::uint32_t height = 0;
        std::uint32_t fps = 30;
        double maxSeconds = 120.0;
        std::filesystem::path projectRoot;
        std::uint64_t expectedFrames = 0; ///< Offline captures publish only after the entire take.
        std::vector<CaptureCue> cues;     ///< MP4 only. Empty for silent output.
    };

    struct CaptureStatus
    {
        bool active = false;    ///< Includes opening, draining and finalizing.
        bool accepting = false; ///< False once Stop has been requested.
        bool succeeded = false; ///< Only after the completed file has been published.
        std::uint64_t written = 0;
        std::uint64_t dropped = 0; ///< Rejected frames. Use CanSubmit for lossless offline capture.
        double seconds = 0.0;
        std::filesystem::path output;
        std::string error;
    };

    /**
     * Single editor-thread producer, one owned encoder thread. No renderer dependency. The caller
     * transfers a tightly packed RGBA8 buffer on acceptance. Size is fixed until the recording ends.
     * The queue holds up to four frames with an adaptive limit for large viewports. The encoder
     * retains one additional frame to derive its duration from the next presentation timestamp.
     * Windows supplies the codecs. Other platforms return an explicit unsupported status.
     */
    class GameViewRecorder
    {
      public:
        GameViewRecorder();
        ~GameViewRecorder();
        GameViewRecorder(const GameViewRecorder&) = delete;
        GameViewRecorder& operator=(const GameViewRecorder&) = delete;

        /// True means the job was queued. Check Status after completion for codec or file errors.
        bool Start(const CaptureSettings& requested);
        bool CanSubmit() const;
        /// Strictly increasing capture-relative seconds. The first frame covers any initial gap.
        /// PNG stops after its first frame. A timestamp at or beyond maxSeconds stops without enqueueing.
        bool Submit(std::vector<std::uint8_t>&& rgba, double seconds);
        /// Drain asynchronously. By default the last frame lasts one nominal interval.
        void Stop(double seconds = -1.0);
        CaptureStatus Status() const;
        /// Stop and join. For shutdown and offline verification only.
        void Wait();

      private:
        struct Impl;
        std::unique_ptr<Impl> m_impl;
    };
} // namespace SparkEditor
