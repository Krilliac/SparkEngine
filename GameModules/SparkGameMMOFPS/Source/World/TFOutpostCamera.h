// SDK-independent math shared by the live TERRAFRONT overview and camera regression tests.
#pragma once

#include <cmath>

namespace Terrafront::OutpostShowcaseDetail
{
    inline constexpr float OverviewFov = 60.0f;
    inline constexpr float PerimeterZ = 3810.0f;

    struct CameraPose
    {
        float eyeX, eyeY, eyeZ;
        float targetX, targetY, targetZ;
    };

    struct ViewAngles
    {
        float pitch, yaw;
    };

    inline float Phase(double seconds)
    {
        // All three pan frequencies and the beacon repeat after 25 pi seconds.
        // Reduce in double precision so even DBL_MAX produces a finite angle.
        constexpr double period = 78.53981633974483;
        return std::isfinite(seconds) && seconds > 0.0 ? static_cast<float>(std::fmod(seconds, period)) : 0.0f;
    }

    inline CameraPose Overview(double seconds, float ground)
    {
        const float t = Phase(seconds);
        return {229.0f + 4.0f * std::sin(t * 0.16f),
                ground + 26.0f + 0.6f * std::sin(t * 0.24f),
                3774.0f + 2.0f * (1.0f - std::cos(t * 0.16f)),
                254.0f,
                ground + 4.0f,
                3836.0f};
    }

    inline ViewAngles LookAt(float x, float y, float z, float targetX, float targetY, float targetZ)
    {
        constexpr float toDegrees = 57.29577951308232f;
        const float dx = targetX - x;
        const float dz = targetZ - z;
        const float horizontal = std::hypot(dx, dz);
        return {std::atan2(y - targetY, horizontal) * toDegrees,
                horizontal > 1.0e-6f ? std::atan2(dx, dz) * toDegrees : 0.0f};
    }
} // namespace Terrafront::OutpostShowcaseDetail
