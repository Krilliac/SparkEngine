/**
 * @file CaptureAudio.h
 * @brief Mixes timed sound cues into the game view recording.
 */
#pragma once

#include "GameViewRecorder.h"

#ifdef _WIN32
#include <fstream>
#include <span>

namespace SparkEditor::Capture
{
    /// Encoder-thread only. Keeps file handles and one small shared read window, never the entire soundtrack.
    class CueMixer
    {
      public:
        static constexpr std::uint32_t SampleRate = 48'000;
        explicit CueMixer(const CaptureSettings& settings);
        void Mix(std::uint64_t firstFrame, std::span<std::int16_t> stereo);

      private:
        struct Clip
        {
            std::ifstream file;
            std::uint64_t start = 0;  // Stereo sample frames on the output clock.
            std::uint64_t offset = 0; // Data chunk offset in bytes.
            std::uint64_t frames = 0; // Frames on the source clock.
            std::uint32_t rate = 0;
            std::uint16_t channels = 0;
        };

        static Clip OpenClip(const std::filesystem::path& root, const CaptureCue& cue);
        void AddClip(Clip& clip, std::uint64_t firstFrame, std::uint64_t endFrame);

        std::vector<Clip> m_clips;
        std::vector<std::int16_t> m_source;
        std::vector<std::int32_t> m_sum;
    };
} // namespace SparkEditor::Capture
#endif
