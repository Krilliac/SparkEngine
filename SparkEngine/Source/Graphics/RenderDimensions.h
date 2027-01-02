#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>

namespace Spark::Graphics
{
    /// Preserve float rounding at ordinary viewport sizes. Large extents need a wider
    /// product because UINT32_MAX rounds to 2^32 in float, outside the conversion range.
    [[nodiscard]] inline uint32_t ScaleRenderDimension(uint32_t extent, float scale, float dynamicScale = 1.0f) noexcept
    {
        if (!std::isfinite(scale) || !std::isfinite(dynamicScale) || scale <= 0.0f || dynamicScale <= 0.0f)
        {
            return 1;
        }
        // Round each ordinary product as before, but multiply in double so finite
        // scales cannot overflow before the final clamp.
        double pixels = static_cast<double>(extent) * scale;
        const bool roundToFloat = extent <= (1u << 24) && pixels <= (std::numeric_limits<float>::max)();
        if (roundToFloat)
        {
            pixels = static_cast<float>(pixels);
        }
        pixels *= dynamicScale;
        if (roundToFloat && pixels < UINT32_MAX)
        {
            pixels = static_cast<float>(pixels);
        }
        return static_cast<uint32_t>(std::clamp(pixels, 1.0, static_cast<double>(UINT32_MAX)));
    }
} // namespace Spark::Graphics
