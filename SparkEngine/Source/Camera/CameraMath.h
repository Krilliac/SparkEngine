#pragma once

#include "../Core/Platform.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>

namespace Spark::CameraMath
{
    constexpr float MaxPitch = DirectX::XM_PIDIV2 - 0.01f;

    inline bool ValidPosition(float x, float y, float z)
    {
        // Leave room for the three products in the view translation dot product.
        constexpr float limit = (std::numeric_limits<float>::max)() / 4.0f;
        return std::abs(x) <= limit && std::abs(y) <= limit && std::abs(z) <= limit;
    }

    inline bool ValidAspect(float aspect)
    {
        return std::isfinite(aspect) && aspect > 1e-5f;
    }

    inline void SanitizeProjection(float& fov, float& aspect, float& nearPlane, float& farPlane)
    {
        if (!std::isfinite(fov) || fov <= 1e-5f || fov >= std::numbers::pi_v<float>)
        {
            fov = std::numbers::pi_v<float> / 2.0f;
        }
        if (!ValidAspect(aspect))
        {
            aspect = 1.0f;
        }
        if (!std::isfinite(nearPlane) || !std::isfinite(farPlane) || nearPlane <= 0.0f ||
            farPlane - nearPlane <= 1e-5f ||
            static_cast<double>(nearPlane) * farPlane / (farPlane - nearPlane) > (std::numeric_limits<float>::max)())
        {
            nearPlane = 0.1f;
            farPlane = 1000.0f;
        }
    }

    // Pure, allocation-free SmoothStep for a finite-duration move. Callers own
    // elapsed time and guard non-finite inputs before advancing their transition.
    inline float TransitionWeight(float elapsed, float duration)
    {
        if (!(duration > 0.0f) || elapsed >= duration)
        {
            return 1.0f;
        }
        const float t = std::clamp(elapsed / duration, 0.0f, 1.0f);
        return t * t * (3.0f - 2.0f * t);
    }
} // namespace Spark::CameraMath
