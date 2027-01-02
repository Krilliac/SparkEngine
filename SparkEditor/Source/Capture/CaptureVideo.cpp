#include "CaptureWriter.h"

#ifdef _WIN32
#include "CaptureAudio.h"

#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cstring>

#ifdef _MSC_VER
#pragma comment(lib, "mfuuid.lib")
#endif

namespace SparkEditor::Capture
{
    namespace
    {
        // Media Foundation is optional on Windows N. Loading only for video recording keeps the
        // editor and still capture usable there, and never searches project folders for DLLs.
        class SystemLibrary
        {
          public:
            explicit SystemLibrary(const wchar_t* name)
                : m_module(LoadLibraryExW(name, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32))
            {
                if (!m_module)
                {
                    throw std::runtime_error("MP4 recording requires the Windows Media Feature Pack");
                }
            }
            ~SystemLibrary() { FreeLibrary(m_module); }
            SystemLibrary(const SystemLibrary&) = delete;
            SystemLibrary& operator=(const SystemLibrary&) = delete;

            template <typename T> T Resolve(const char* name) const
            {
                const auto proc = GetProcAddress(m_module, name);
                if (!proc)
                {
                    throw std::runtime_error(std::string("Media Foundation function unavailable: ") + name);
                }
                return std::bit_cast<T>(proc);
            }

          private:
            HMODULE m_module;
        };

        class Foundation
        {
            SystemLibrary m_platform{L"mfplat.dll"};
            SystemLibrary m_writer{L"mfreadwrite.dll"};
            decltype(&MFShutdown) m_shutdown = m_platform.Resolve<decltype(&MFShutdown)>("MFShutdown");

          public:
            Foundation()
            {
                const auto startup = m_platform.Resolve<decltype(&MFStartup)>("MFStartup");
                Check(startup(MF_VERSION, MFSTARTUP_FULL), "Start Media Foundation");
            }

            ~Foundation() { m_shutdown(); }

            decltype(&MFCreateSinkWriterFromURL) createWriter =
                m_writer.Resolve<decltype(&MFCreateSinkWriterFromURL)>("MFCreateSinkWriterFromURL");
            decltype(&MFCreateMediaType) createType =
                m_platform.Resolve<decltype(&MFCreateMediaType)>("MFCreateMediaType");
            decltype(&MFCreateMemoryBuffer) createBuffer =
                m_platform.Resolve<decltype(&MFCreateMemoryBuffer)>("MFCreateMemoryBuffer");
            decltype(&MFCreateSample) createSample = m_platform.Resolve<decltype(&MFCreateSample)>("MFCreateSample");
        };

        // Convert two top-down rows at a time. Explicit NV12 avoids ambiguous RGB bottom-up stride
        // conventions and dependency on an extra color-conversion transform. BT.709 studio range.
        void ConvertNv12(const BYTE* rgba, BYTE* destination, UINT width, UINT height) noexcept
        {
            auto* uv = destination + width * height;
            for (UINT y = 0; y < height; y += 2)
            {
                for (UINT x = 0; x < width; x += 2)
                {
                    int red = 0;
                    int green = 0;
                    int blue = 0;
                    for (UINT row = y; row < y + 2; ++row)
                    {
                        for (UINT column = x; column < x + 2; ++column)
                        {
                            const auto pixel = row * width + column;
                            const auto* rgb = rgba + 4 * pixel;
                            red += rgb[0];
                            green += rgb[1];
                            blue += rgb[2];
                            const int luma = 47 * rgb[0] + 157 * rgb[1] + 16 * rgb[2];
                            destination[pixel] = static_cast<BYTE>(16 + ((luma + 128) >> 8));
                        }
                    }
                    *uv++ = static_cast<BYTE>(128 + ((-26 * red - 86 * green + 112 * blue + 512) >> 10));
                    *uv++ = static_cast<BYTE>(128 + ((112 * red - 102 * green - 10 * blue + 512) >> 10));
                }
            }
        }

        class VideoWriter final : public Writer
        {
          public:
            VideoWriter(const CaptureSettings& settings, const std::filesystem::path& file)
                : m_mixer(settings), m_width(settings.width), m_height(settings.height), m_audio(!settings.cues.empty())
            {
                Check(m_foundation.createWriter(file.c_str(), nullptr, nullptr, &m_sink), "Create MP4 sink");
                const auto videoOut = VideoType(settings.fps, true);
                const auto videoIn = VideoType(settings.fps, false);
                Check(m_sink->AddStream(videoOut.Get(), &m_videoStream), "Create H.264 stream");
                if (m_audio)
                {
                    const auto audioOut = AudioType(true);
                    Check(m_sink->AddStream(audioOut.Get(), &m_audioStream), "Create AAC stream");
                }
                Check(m_sink->SetInputMediaType(m_videoStream, videoIn.Get(), nullptr), "Open NV12 to H.264 encoder");
                if (m_audio)
                {
                    const auto audioIn = AudioType(false);
                    Check(m_sink->SetInputMediaType(m_audioStream, audioIn.Get(), nullptr), "Open PCM to AAC encoder");
                }
                Check(m_sink->BeginWriting(), "Start MP4 recording");
            }

            void Write(std::vector<std::uint8_t>& pixels, std::int64_t start, std::int64_t end) override
            {
                WriteSample(m_videoStream, start, end, m_width * m_height * 3 / 2,
                            [&](BYTE* buffer) noexcept { ConvertNv12(pixels.data(), buffer, m_width, m_height); });
                if (m_audio)
                {
                    m_audioTarget = (end * CueMixer::SampleRate + TicksPerSecond / 2) / TicksPerSecond;
                    WriteAudio(false);
                }
            }

            void Finish() override
            {
                if (m_audio)
                {
                    WriteAudio(true);
                }
                Check(m_sink->Finalize(), "Finalize MP4");
            }

          private:
            ComPtr<IMFMediaType> MediaType(REFGUID major, REFGUID subtype)
            {
                ComPtr<IMFMediaType> type;
                Check(m_foundation.createType(&type), "Create media type");
                Check(type->SetGUID(MF_MT_MAJOR_TYPE, major), "Set media type");
                Check(type->SetGUID(MF_MT_SUBTYPE, subtype), "Set media subtype");
                return type;
            }

            ComPtr<IMFMediaType> VideoType(UINT fps, bool compressed)
            {
                auto type = MediaType(MFMediaType_Video, compressed ? MFVideoFormat_H264 : MFVideoFormat_NV12);
                Check(MFSetAttributeSize(type.Get(), MF_MT_FRAME_SIZE, m_width, m_height), "Set video dimensions");
                Check(MFSetAttributeRatio(type.Get(), MF_MT_FRAME_RATE, fps, 1), "Set video rate");
                Check(MFSetAttributeRatio(type.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1), "Set pixel ratio");
                Check(type->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive), "Set progressive video");
                Check(type->SetUINT32(MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT709), "Set video matrix");
                Check(type->SetUINT32(MF_MT_VIDEO_PRIMARIES, MFVideoPrimaries_BT709), "Set video primaries");
                Check(type->SetUINT32(MF_MT_TRANSFER_FUNCTION, MFVideoTransFunc_709), "Set transfer function");
                Check(type->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_16_235), "Set video range");
                if (compressed)
                {
                    const UINT bitrate = std::clamp(m_width * m_height * fps / 4, 1'000'000u, 40'000'000u);
                    Check(type->SetUINT32(MF_MT_AVG_BITRATE, bitrate), "Set H.264 bitrate");
                }
                else
                {
                    Check(type->SetUINT32(MF_MT_DEFAULT_STRIDE, m_width), "Set NV12 stride");
                    Check(type->SetUINT32(MF_MT_FIXED_SIZE_SAMPLES, TRUE), "Set fixed-size video samples");
                    Check(type->SetUINT32(MF_MT_SAMPLE_SIZE, m_width * m_height * 3 / 2), "Set NV12 byte count");
                }
                return type;
            }

            ComPtr<IMFMediaType> AudioType(bool compressed)
            {
                auto type = MediaType(MFMediaType_Audio, compressed ? MFAudioFormat_AAC : MFAudioFormat_PCM);
                Check(type->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, CueMixer::SampleRate), "Set audio rate");
                Check(type->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 2), "Set stereo audio");
                Check(type->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16), "Set audio precision");
                Check(type->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, compressed ? 16000 : CueMixer::SampleRate * 4),
                      "Set audio bitrate");
                if (compressed)
                {
                    Check(type->SetUINT32(MF_MT_AAC_PAYLOAD_TYPE, 0), "Set raw AAC payload");
                }
                else
                {
                    Check(type->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, 4), "Set PCM block alignment");
                }
                return type;
            }

            template <typename Fill>
            void WriteSample(DWORD stream, std::int64_t start, std::int64_t end, DWORD bytes, Fill fill)
            {
                ComPtr<IMFMediaBuffer> buffer;
                Check(m_foundation.createBuffer(bytes, &buffer), "Allocate encoder buffer");
                BYTE* target = nullptr;
                Check(buffer->Lock(&target, nullptr, nullptr), "Lock encoder buffer");
                static_assert(noexcept(fill(target)));
                fill(target);
                Check(buffer->Unlock(), "Unlock encoder buffer");
                Check(buffer->SetCurrentLength(bytes), "Set encoder buffer length");

                ComPtr<IMFSample> sample;
                Check(m_foundation.createSample(&sample), "Create encoder sample");
                Check(sample->AddBuffer(buffer.Get()), "Attach encoder buffer");
                Check(sample->SetSampleTime(start), "Set presentation timestamp");
                Check(sample->SetSampleDuration(end - start), "Set presentation duration");
                Check(m_sink->WriteSample(stream, sample.Get()), "Write MP4 sample");
            }

            void WriteAudio(bool final)
            {
                constexpr std::uint64_t chunk = 1024;
                std::array<std::int16_t, 2 * chunk> pcm;
                while (m_audioWritten < m_audioTarget)
                {
                    const auto count = std::min(chunk, m_audioTarget - m_audioWritten);
                    if (!final && count < chunk)
                    {
                        break;
                    }
                    m_mixer.Mix(m_audioWritten, std::span(pcm).first(count * 2));
                    const auto start = m_audioWritten * TicksPerSecond / CueMixer::SampleRate;
                    const auto end = (m_audioWritten + count) * TicksPerSecond / CueMixer::SampleRate;
                    const DWORD bytes = static_cast<DWORD>(count * 4);
                    WriteSample(m_audioStream, start, end, bytes,
                                [&](BYTE* buffer) noexcept { std::memcpy(buffer, pcm.data(), bytes); });
                    m_audioWritten += count;
                }
            }

            Foundation m_foundation;
            CueMixer m_mixer;
            UINT m_width;
            UINT m_height;
            bool m_audio;
            DWORD m_videoStream = 0;
            DWORD m_audioStream = 0;
            std::uint64_t m_audioWritten = 0;
            std::uint64_t m_audioTarget = 0;
            ComPtr<IMFSinkWriter> m_sink;
        };
    } // namespace

    std::unique_ptr<Writer> OpenVideo(const CaptureSettings& settings, const std::filesystem::path& file)
    {
        return std::make_unique<VideoWriter>(settings, file);
    }
} // namespace SparkEditor::Capture
#endif
