#pragma once

#include "../RHIPipelineTypes.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

// Shared by both Direct3D backends. Keep native SDK types out of these checks.
namespace Spark::RHI::D3D
{
    [[nodiscard]] constexpr uint32_t ConstantBufferWidth(uint64_t size, uint32_t alignment) noexcept
    {
        // Both APIs expose at most 4096 four-component, 32-bit constants per binding.
        constexpr uint32_t maxBytes = 4096 * 16;
        if (size == 0 || size > maxBytes || (alignment != 16 && alignment != 256))
        {
            return 0;
        }
        return (static_cast<uint32_t>(size) + alignment - 1) & ~(alignment - 1);
    }

    // Preserve the previous viewport when no finite, positive area can be submitted.
    [[nodiscard]] inline bool SanitizeViewport(RHIViewport& vp) noexcept
    {
        constexpr float maxBound = 32767.0f;
        if (!std::isfinite(vp.x) || !std::isfinite(vp.y) || !std::isfinite(vp.width) || !std::isfinite(vp.height) ||
            !std::isfinite(vp.minDepth) || !std::isfinite(vp.maxDepth))
        {
            return false;
        }
        vp.x = std::max(0.0f, vp.x);
        vp.y = std::max(0.0f, vp.y);
        vp.width = std::min(vp.width, maxBound - vp.x);
        vp.height = std::min(vp.height, maxBound - vp.y);
        vp.minDepth = std::clamp(vp.minDepth, 0.0f, 1.0f);
        vp.maxDepth = std::clamp(vp.maxDepth, vp.minDepth, 1.0f);
        return vp.width > 0.0f && vp.height > 0.0f;
    }

    [[nodiscard]] constexpr RHIScissorRect SanitizeScissor(RHIScissorRect rect) noexcept
    {
        rect.left = std::max(0, rect.left);
        rect.top = std::max(0, rect.top);
        rect.right = std::max(rect.left, rect.right);
        rect.bottom = std::max(rect.top, rect.bottom);
        return rect;
    }
} // namespace Spark::RHI::D3D
