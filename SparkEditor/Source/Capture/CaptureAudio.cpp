#include "CaptureAudio.h"

#ifdef _WIN32
#include <algorithm>
#include <bit>
#include <cmath>
#include <cwchar>
#include <stdexcept>

namespace SparkEditor::Capture
{
    namespace
    {
        namespace fs = std::filesystem;

        template <typename T> T Read(std::ifstream& file)
        {
            static_assert(std::endian::native == std::endian::little);
            T value{};
            file.read(reinterpret_cast<char*>(&value), sizeof(value));
            return value;
        }

        fs::path ResolveWav(const fs::path& root, const std::string& name)
        {
            const fs::path relative(std::u8string(name.begin(), name.end()));
            if (relative.empty() || relative.has_root_path() || name.find(':') != std::string::npos ||
                name.find('\0') != std::string::npos ||
                std::find(relative.begin(), relative.end(), "..") != relative.end())
            {
                throw std::runtime_error("Expected a project-relative WAV path");
            }

            // Resolve symlinks and junctions before checking containment. Reject other volumes too.
            const auto resolved = fs::canonical(root / relative);
            const auto within = resolved.lexically_relative(root);
            if (within.empty() || *within.begin() == ".." || !fs::is_regular_file(resolved) ||
                _wcsicmp(resolved.extension().c_str(), L".wav") != 0)
            {
                throw std::runtime_error("Expected a WAV file inside the project");
            }
            return resolved;
        }
    } // namespace

    CueMixer::CueMixer(const CaptureSettings& settings)
    {
        if (settings.cues.empty())
        {
            return;
        }
        if (settings.cues.size() > 64)
        {
            throw std::runtime_error("A recording supports at most 64 WAV cues");
        }
        const auto root = fs::canonical(settings.projectRoot);
        for (const auto& cue : settings.cues)
        {
            if (!std::isfinite(cue.time) || cue.time < 0 || cue.time >= settings.maxSeconds)
            {
                throw std::runtime_error("Audio cue starts outside the capture interval");
            }
            try
            {
                m_clips.emplace_back(OpenClip(root, cue));
            }
            catch (const std::exception& error)
            {
                throw std::runtime_error("Cannot open WAV cue '" + cue.name + "' (" + cue.path + ") " + error.what());
            }
        }
        std::ranges::stable_sort(m_clips, {}, &Clip::start);
    }

    CueMixer::Clip CueMixer::OpenClip(const std::filesystem::path& root, const CaptureCue& cue)
    {
        Clip clip;
        clip.start = std::llround(static_cast<double>(cue.time) * SampleRate);
        auto& file = clip.file;
        file.exceptions(std::ios::failbit | std::ios::badbit);
        file.open(ResolveWav(root, cue.path), std::ios::binary | std::ios::ate);
        const auto length = static_cast<std::uint64_t>(file.tellg());
        file.seekg(0);
        const auto riff = Read<std::uint32_t>(file);
        const std::uint64_t end = 8ull + Read<std::uint32_t>(file);
        if (riff != 0x46464952 || end < 12 || end > length || Read<std::uint32_t>(file) != 0x45564157)
        {
            throw std::runtime_error("Invalid RIFF/WAVE header");
        }

        std::uint32_t bytes = 0;
        std::size_t chunks = 0;
        for (std::uint64_t pos = 12; pos < end;)
        {
            if (end - pos < 8 || ++chunks > 4096)
            {
                throw std::runtime_error("Invalid WAV chunk table");
            }
            file.seekg(static_cast<std::streamoff>(pos));
            const auto tag = Read<std::uint32_t>(file);
            const auto size = Read<std::uint32_t>(file);
            const auto data = pos + 8;
            pos = data + size + (size & 1u);
            if (pos > end)
            {
                throw std::runtime_error("Truncated WAV chunk");
            }
            if (tag == 0x20746D66) // fmt
            {
                if (clip.rate || size < 16 || Read<std::uint16_t>(file) != 1)
                {
                    throw std::runtime_error("Expected PCM WAV format");
                }
                clip.channels = Read<std::uint16_t>(file);
                clip.rate = Read<std::uint32_t>(file);
                const auto bytesPerSecond = Read<std::uint32_t>(file);
                const auto stride = Read<std::uint16_t>(file);
                const auto bits = Read<std::uint16_t>(file);
                if (clip.channels < 1 || clip.channels > 2 || clip.rate < 8000 || clip.rate > 192000 || bits != 16 ||
                    stride != clip.channels * 2 || bytesPerSecond != clip.rate * stride)
                {
                    throw std::runtime_error("Expected 16-bit mono or stereo PCM at 8-192 kHz");
                }
            }
            else if (tag == 0x61746164) // data
            {
                if (clip.offset || !size)
                {
                    throw std::runtime_error("Invalid WAV sample data");
                }
                clip.offset = data;
                bytes = size;
            }
        }
        if (!clip.rate || !bytes || bytes % (clip.channels * 2))
        {
            throw std::runtime_error("Incomplete WAV file");
        }
        clip.frames = bytes / (clip.channels * 2);
        return clip;
    }

    void CueMixer::Mix(std::uint64_t firstFrame, std::span<std::int16_t> stereo)
    {
        const auto endFrame = firstFrame + stereo.size() / 2;
        m_sum.assign(stereo.size(), 0);
        for (auto& clip : m_clips)
        {
            if (clip.start >= endFrame)
            {
                break;
            }
            AddClip(clip, firstFrame, endFrame);
        }
        for (std::size_t i = 0; i < stereo.size(); ++i)
        {
            stereo[i] = static_cast<std::int16_t>(std::clamp(m_sum[i], -32768, 32767));
        }
    }

    void CueMixer::AddClip(Clip& clip, std::uint64_t firstFrame, std::uint64_t endFrame)
    {
        // Derive every position from the absolute sample clock to avoid cumulative resampling drift.
        const auto begin = std::max(firstFrame, clip.start);
        const auto first = (begin - clip.start) * clip.rate / SampleRate;
        if (first >= clip.frames)
        {
            return;
        }
        const auto end = std::min(clip.frames, (endFrame - 1 - clip.start) * clip.rate / SampleRate + 2);
        m_source.resize(static_cast<std::size_t>((end - first) * clip.channels));
        clip.file.seekg(static_cast<std::streamoff>(clip.offset + first * clip.channels * 2));
        clip.file.read(reinterpret_cast<char*>(m_source.data()), static_cast<std::streamsize>(m_source.size() * 2));

        for (auto frame = begin; frame < endFrame; ++frame)
        {
            const auto position = (frame - clip.start) * clip.rate;
            const auto index = position / SampleRate;
            if (index >= clip.frames)
            {
                break;
            }
            const auto fraction = static_cast<std::int64_t>(position % SampleRate);
            for (std::size_t channel = 0; channel < 2; ++channel)
            {
                const auto a = (index - first) * clip.channels + (clip.channels == 1 ? 0 : channel);
                const auto b = index + 1 < clip.frames ? a + clip.channels : a;
                const auto value = m_source[a] + (m_source[b] - m_source[a]) * fraction / SampleRate;
                m_sum[(frame - firstFrame) * 2 + channel] += static_cast<std::int32_t>(value);
            }
        }
    }
} // namespace SparkEditor::Capture
#endif
