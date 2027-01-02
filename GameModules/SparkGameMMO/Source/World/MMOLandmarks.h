/**
 * @file MMOLandmarks.h
 * @brief Immutable showcase staging shared by the runtime builder and headless tests.
 * Values own no resources. Trivial copy/move, allocation-free queries, safe on any thread.
 * Bounds are conservative authored envelopes in meters, before uniform scale and yaw.
 */
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <string_view>

namespace MMOLandmarks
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
        {"MMO_LandmarkPavilion", "Assets/Models/MMO/Kit/mmo_guild_herald_pavilion.obj", -12.800f, 0.000f, -10.000f,
         170.000f, 0.740f, Zone::Foreground, 1.000f, 0.900f, 0.720f, 0.000f, 4.500f, 6.900f, 3.500f},
        {"MMO_LandmarkPortal", "Assets/Models/MMO/Kit/mmo_grand_aether_portal.obj", 35.000f, 0.000f, 32.000f, -151.000f,
         1.500f, Zone::Midground, 0.800f, 0.900f, 1.000f, 0.120f, 6.500f, 11.400f, 2.500f},
        {"MMO_LandmarkMooring", "Assets/Models/MMO/Kit/mmo_skyship_mooring_pylon.obj", -31.000f, 0.000f, 39.000f,
         155.000f, 1.550f, Zone::Background, 0.720f, 0.820f, 0.960f, 0.040f, 5.200f, 12.700f, 5.500f},
    }};

    inline constexpr Landmark Vista{"MMO_VistaTidewatchLighthouse",
                                    "Assets/Models/MMO/Kit/mmo_tidewatch_lighthouse.obj",
                                    20.0f,
                                    0.0f,
                                    51.0f,
                                    -165.0f,
                                    1.5f,
                                    Zone::Background,
                                    0.9f,
                                    0.95f,
                                    1.0f,
                                    0.08f,
                                    3.4f,
                                    12.0f,
                                    3.4f};

    // The runtime and framing tests use the same complete set, including the vista.
    inline constexpr std::array Showcase{Layout[0], Layout[1], Layout[2], Vista};

    // LH +Z forward, Euler degrees, positive pitch down. The field of view is vertical.
    inline constexpr std::array<float, 3> CameraPosition{0.0f, 15.0f, -28.0f};
    inline constexpr std::array<float, 3> CameraTarget{0.0f, 2.5f, 4.0f};
    inline constexpr std::array<float, 3> CameraRotation{21.336859f, 0.0f, 0.0f};
    inline constexpr float CameraFov = 60.0f;
    inline constexpr float CameraNear = 0.2f;
    inline constexpr float CameraFar = 800.0f;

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
} // namespace MMOLandmarks
