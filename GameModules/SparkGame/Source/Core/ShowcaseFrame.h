// Shared by the module host entry point and the stand-alone gameplay showcase.
#pragma once

#include <algorithm>
#include <cmath>

namespace ShowcaseFrame
{
    inline float Seconds(float deltaTime)
    {
        constexpr float kMaxFrameDeltaSeconds = 0.25f;
        return (!std::isfinite(deltaTime) || deltaTime <= 0.0f) ? 0.0f : (std::min)(deltaTime, kMaxFrameDeltaSeconds);
    }

    constexpr bool Drawable(int width, int height)
    {
        return width > 0 && height > 0;
    }
} // namespace ShowcaseFrame
