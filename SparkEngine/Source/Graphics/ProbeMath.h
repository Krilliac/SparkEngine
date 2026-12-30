// Numerical helpers for the two CPU irradiance probe implementations.
#pragma once

#include <algorithm>
#include <cmath>
#include <limits>

namespace Spark::Graphics::ProbeMath
{
    inline bool Normalize(float& x, float& y, float& z)
    {
        const double length = std::hypot(static_cast<double>(x), static_cast<double>(y), static_cast<double>(z));
        if (!(length > 0.0) || !std::isfinite(length))
        {
            return false;
        }
        x = static_cast<float>(x / length);
        y = static_cast<float>(y / length);
        z = static_cast<float>(z / length);
        return true;
    }

    // Project and convolve in double, then narrow once to the representable SH storage range.
    inline float Narrow(double value)
    {
        constexpr double limit = std::numeric_limits<float>::max();
        return static_cast<float>(std::clamp(value, -limit, limit));
    }
} // namespace Spark::Graphics::ProbeMath
