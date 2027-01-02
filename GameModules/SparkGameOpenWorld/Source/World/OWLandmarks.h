/**
 * @file OWLandmarks.h
 * @brief Immutable showcase staging shared by the runtime builder and headless tests.
 * Values own no resources. Trivial copy/move, allocation-free queries, safe on any thread.
 * Bounds are conservative authored envelopes in meters, before uniform scale and yaw.
 */
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <string_view>

namespace OWLandmarks
{
    enum class Zone
    {
        Foreground,
        Midground,
        Background
    };

    struct Landmark
    {
        const char* name;
        const char* path;
        float x, y, z, yaw, scale;
        Zone zone;
        float r, g, b, emissive;
        float halfWidth, height, halfDepth;
    };

    struct Bounds
    {
        float minX, minY, minZ, maxX, maxY, maxZ;
    };

    inline constexpr std::array<Landmark, 3> Layout{{
        {"OpenWorld_LandmarkShrine", "Assets/Models/OpenWorld/Kit/ow_wayfarer_covered_shrine.obj", -6.750f, 0.000f,
         -8.500f, 165.000f, 1.000f, Zone::Foreground, 1.000f, 0.900f, 0.740f, 0.065f, 3.100f, 5.800f, 2.600f},
        // Align the eastern 4.8 m bay with the road at X = 0 after scaling.
        {"OpenWorld_LandmarkAqueduct", "Assets/Models/OpenWorld/Kit/ow_stone_aqueduct_span.obj", -7.200f, 0.000f,
         49.000f, 180.000f, 1.500f, Zone::Midground, 0.790f, 0.890f, 0.940f, 0.000f, 8.000f, 9.400f, 1.800f},
        {"OpenWorld_LandmarkBeacon", "Assets/Models/OpenWorld/Kit/ow_windcrest_signal_beacon.obj", 24.000f, 0.000f,
         54.000f, -165.000f, 1.550f, Zone::Background, 0.700f, 0.800f, 0.940f, 0.080f, 4.500f, 11.700f, 2.200f},
    }};

    inline constexpr Landmark Vista{"OpenWorld_VistaSkytrailKiteport",
                                    "Assets/Models/OpenWorld/Kit/ow_skytrail_kiteport.obj",
                                    -27.0f,
                                    0.0f,
                                    32.0f,
                                    155.0f,
                                    1.35f,
                                    Zone::Midground,
                                    1.0f,
                                    0.94f,
                                    0.83f,
                                    0.0f,
                                    6.3f,
                                    9.7f,
                                    4.7f};

    // The runtime and framing tests use the same complete set, including the vista.
    inline constexpr std::array Showcase{Layout[0], Layout[1], Layout[2], Vista};

    // LH +Z forward, Euler degrees, positive pitch down. The field of view is vertical.
    inline constexpr std::array<float, 3> CameraPosition{0.0f, 18.0f, -34.0f};
    inline constexpr std::array<float, 3> CameraTarget{-2.115873f, 0.0f, 6.373256f};
    inline constexpr std::array<float, 3> CameraRotation{24.0f, -3.0f, 0.0f};
    inline constexpr float CameraFov = 60.0f;
    inline constexpr float CameraNear = 0.2f;
    inline constexpr float CameraFar = 1200.0f;

    /// Conservative world AABB for a ground-pivot mesh rotated only about Y.
    inline Bounds BoundsFor(const Landmark& prop) noexcept
    {
        constexpr float degreesToRadians = 0.017453292519943295f;
        const float cosine = std::abs(std::cos(prop.yaw * degreesToRadians));
        const float sine = std::abs(std::sin(prop.yaw * degreesToRadians));
        const float halfX = prop.scale * (cosine * prop.halfWidth + sine * prop.halfDepth);
        const float halfZ = prop.scale * (sine * prop.halfWidth + cosine * prop.halfDepth);
        return {prop.x - halfX, prop.y, prop.z - halfZ, prop.x + halfX, prop.y + prop.scale * prop.height,
                prop.z + halfZ};
    }

    /// Validates finite transforms, bounded envelopes, and repo-relative OBJ paths.
    inline bool IsValid(const Landmark& prop) noexcept
    {
        if (!prop.name || !prop.path)
        {
            return false;
        }
        const std::string_view path(prop.path);
        const std::array values{prop.x, prop.y, prop.z,        prop.yaw,       prop.scale,  prop.r,
                                prop.g, prop.b, prop.emissive, prop.halfWidth, prop.height, prop.halfDepth};
        for (const float value : values)
        {
            if (!std::isfinite(value))
            {
                return false;
            }
        }
        const Bounds bounds = BoundsFor(prop);
        return std::ranges::any_of(Showcase, [path](const Landmark& item) { return path == item.path; }) &&
               path.ends_with(".obj") && path.find("..") == std::string_view::npos &&
               path.find('\\') == std::string_view::npos &&
               (prop.zone == Zone::Foreground || prop.zone == Zone::Midground || prop.zone == Zone::Background) &&
               prop.scale > 0 && prop.halfWidth > 0 && prop.height > 0 && prop.halfDepth > 0 && prop.r >= 0 &&
               prop.r <= 1 && prop.g >= 0 && prop.g <= 1 && prop.b >= 0 && prop.b <= 1 && prop.emissive >= 0 &&
               bounds.minX >= -1000 && bounds.maxX <= 1000 && bounds.minZ >= -1000 && bounds.maxZ <= 1000 &&
               bounds.minY >= -100 && bounds.maxY <= 1000;
    }
} // namespace OWLandmarks
