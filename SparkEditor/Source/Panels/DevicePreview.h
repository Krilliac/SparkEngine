/**
 * @file DevicePreview.h
 * @brief Defines the viewport sizes available in the device preview selector.
 */
#pragma once

#include <algorithm>
#include <array>
#include <cmath>

namespace SparkEditor
{
    struct DevicePreview
    {
        const char* name;
        int width, height;
        float safeX, safeY;

        std::array<float, 2> Fit(float w, float h) const
        {
            if (!std::isfinite(w) || !std::isfinite(h) || w <= 0 || h <= 0 || width <= 0 || height <= 0)
            {
                return {};
            }
            const auto x = static_cast<float>(width), y = static_cast<float>(height);
            const auto scale = std::min({w / x, h / y, 1.f});
            return {x * scale, y * scale};
        }
    };

    inline constexpr DevicePreview kDevicePreviews[] = {
        {"Free", 0, 0, 0, 0},
        {"1920x1080", 1920, 1080, .05f, .05f},
        {"1280x720", 1280, 720, .05f, .05f},
        {"2560x1440", 2560, 1440, .05f, .05f},
        {"3840x2160", 3840, 2160, .05f, .05f},
        {"Phone portrait", 1080, 2400, .035f, .065f},
        {"Phone landscape", 2400, 1080, .065f, .035f},
        {"Tablet", 2048, 1536, .035f, .04f},
        {"Handheld", 1280, 800, .04f, .04f},
        {"Ultrawide", 3440, 1440, .05f, .05f},
    };
} // namespace SparkEditor
