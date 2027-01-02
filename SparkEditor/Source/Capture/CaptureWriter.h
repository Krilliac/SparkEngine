/**
 * @file CaptureWriter.h
 * @brief Writes game view frames and audio using Media Foundation presentation timestamps.
 */
#pragma once

#include "GameViewRecorder.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <objbase.h>
#include <wrl/client.h>

#include <format>
#include <stdexcept>

namespace SparkEditor::Capture
{
    using Microsoft::WRL::ComPtr;
    constexpr std::int64_t TicksPerSecond = 10'000'000; // Media Foundation presentation time base.

    inline void Check(HRESULT result, const char* action)
    {
        if (FAILED(result))
        {
            throw std::runtime_error(std::format("{} (HRESULT 0x{:08X})", action, static_cast<unsigned long>(result)));
        }
    }

    class Writer
    {
      public:
        virtual ~Writer() = default;
        virtual void Write(std::vector<std::uint8_t>& pixels, std::int64_t start, std::int64_t end) = 0;
        virtual void Finish() = 0;
    };

    std::unique_ptr<Writer> OpenImage(const CaptureSettings& settings, const std::filesystem::path& file);
    std::unique_ptr<Writer> OpenVideo(const CaptureSettings& settings, const std::filesystem::path& file);
} // namespace SparkEditor::Capture
#endif
