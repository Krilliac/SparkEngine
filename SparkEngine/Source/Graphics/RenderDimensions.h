#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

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
        const double pixels = extent <= (1u << 24) ? static_cast<float>(extent) * scale * dynamicScale
                                                   : static_cast<double>(extent) * scale * dynamicScale;
        return static_cast<uint32_t>(std::clamp(pixels, 1.0, static_cast<double>(UINT32_MAX)));
    }
} // namespace Spark::Graphics
