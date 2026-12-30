/**
 * @file OWBridgeProfile.h
 * @brief Walkable presentation surface for the Emerald Meadows crossing.
 *
 * The simulation stores region elevation, including on the bridge. Only the
 * explorer's feet follow the local planks. No mutable state or allocation.
 */
#pragma once

#include <Spark/ITemplateSceneService.h>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace OpenWorld::Bridge
{
    constexpr float Centre = 14.0f;
    constexpr float HalfSpan = 4.0f;
    constexpr float HalfWidth = 1.75f;
    constexpr float Rise = 1.32f;
    constexpr float Run = 6.0f;

    inline float Footing(float x, float elevation, float z) noexcept
    {
        const float distance = std::abs(z - Centre);
        if (std::abs(x) > HalfWidth || distance >= HalfSpan + Run)
        {
            return elevation;
        }
        const float slope = std::clamp((HalfSpan + Run - distance) / Run, 0.0f, 1.0f);
        return (std::max)(elevation, slope * Rise);
    }

    inline Spark::TemplateTransform Approach(bool north) noexcept
    {
        constexpr float slab = 0.035f;
        const float side = north ? 1.0f : -1.0f;
        const float angle = std::atan(Rise / Run);
        // Plane.obj's pivot is below its upper face. Overlap the bevelled
        // ramp ends slightly with the planks and the adjoining path.
        return {0,
                Rise * .5f - slab / std::cos(angle),
                Centre + side * (HalfSpan + .5f * Run),
                side * angle * 180.0f / std::numbers::pi_v<float>,
                0,
                0,
                2 * HalfWidth,
                1,
                Run + .2f};
    }
} // namespace OpenWorld::Bridge
