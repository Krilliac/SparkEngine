#pragma once

#include "../RHIPipelineTypes.h"
#include "../RHIResources.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

// Portable policy shared by OpenGL, Vulkan and Metal. No native SDK types.
namespace Spark::RHI::Validation
{
    // Largest float below 2^31. INT32_MAX rounds up when converted to float.
    inline constexpr float MaxSignedExtent = 2147483520.0f;

    [[nodiscard]] inline bool SanitizeViewport(RHIViewport& viewport, float maxWidth = 16384.0f,
                                               float maxHeight = 16384.0f) noexcept
    {
        auto vp = viewport;
        if (!std::isfinite(vp.x) || !std::isfinite(vp.y) || !std::isfinite(vp.width) || !std::isfinite(vp.height) ||
            !std::isfinite(vp.minDepth) || !std::isfinite(vp.maxDepth) || !std::isfinite(maxWidth) ||
            !std::isfinite(maxHeight) || maxWidth <= 0 || maxHeight <= 0 || vp.width <= 0 || vp.height <= 0)
        {
            return false;
        }

        vp.x = std::max(0.0f, vp.x);
        vp.y = std::max(0.0f, vp.y);
        vp.width = std::min(vp.width, std::min(maxWidth, MaxSignedExtent) - vp.x);
        vp.height = std::min(vp.height, std::min(maxHeight, MaxSignedExtent) - vp.y);
        if (vp.width <= 0 || vp.height <= 0)
        {
            return false;
        }
        vp.minDepth = std::clamp(vp.minDepth, 0.0f, 1.0f);
        vp.maxDepth = std::clamp(vp.maxDepth, vp.minDepth, 1.0f);
        viewport = vp;
        return true;
    }

    [[nodiscard]] constexpr RHIScissorRect SanitizeScissor(RHIScissorRect rect, uint32_t maxWidth = INT32_MAX,
                                                           uint32_t maxHeight = INT32_MAX) noexcept
    {
        const auto xLimit = static_cast<int32_t>(std::min<uint32_t>(maxWidth, INT32_MAX));
        const auto yLimit = static_cast<int32_t>(std::min<uint32_t>(maxHeight, INT32_MAX));
        rect.left = std::clamp<int32_t>(rect.left, 0, xLimit);
        rect.top = std::clamp<int32_t>(rect.top, 0, yLimit);
        rect.right = std::clamp(rect.right, rect.left, xLimit);
        rect.bottom = std::clamp(rect.bottom, rect.top, yLimit);
        return rect;
    }

    [[nodiscard]] constexpr bool ValidUpdate(uint64_t bufferSize, uint64_t offset, uint64_t size,
                                             const void* data) noexcept
    {
        return data && IsBufferRangeValid(bufferSize, offset, size);
    }
} // namespace Spark::RHI::Validation
