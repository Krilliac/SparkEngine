#pragma once

#include <numbers>
#include <algorithm>
#include <cmath>
#include <limits>

namespace Spark::Graphics::FogMath
{
    // Stateless, allocation-free arithmetic; safe on any thread. Values are passed
    // by value and no ownership or move semantics are involved.
    inline float FiniteOr(float value, float fallback = 0.0f) noexcept
    {
        return std::isfinite(value) ? value : fallback;
    }

    inline float NonNegative(float value) noexcept
    {
        return std::max(FiniteOr(value), 0.0f);
    }

    inline float SaturateNonNegative(double value) noexcept
    {
        if (!(value > 0.0))
        {
            return 0.0f;
        }
        return static_cast<float>(std::min(value, static_cast<double>(std::numeric_limits<float>::max())));
    }

    inline float ClampPhaseG(float value) noexcept
    {
        // Keep strictly inside the documented open interval, including at +/-1.
        constexpr float limit = 0.98999995f;
        return std::clamp(FiniteOr(value), -limit, limit);
    }

    inline float HenyeyGreenstein(float cosTheta, float g) noexcept
    {
        cosTheta = std::clamp(FiniteOr(cosTheta), -1.0f, 1.0f);
        g = ClampPhaseG(g);
        const float g2 = g * g;
        const float denom = std::max(1.0f + g2 - 2.0f * g * cosTheta, 0.0001f);
        constexpr float pi = std::numbers::pi_v<float>;
        return (1.0f - g2) / (4.0f * pi * std::pow(denom, 1.5f));
    }

    inline float BeerLambert(float opticalDepth) noexcept
    {
        // +infinity is an opaque medium; negative/NaN depth is empty space.
        return opticalDepth > 0.0f ? std::exp(-opticalDepth) : 1.0f;
    }
} // namespace Spark::Graphics::FogMath
