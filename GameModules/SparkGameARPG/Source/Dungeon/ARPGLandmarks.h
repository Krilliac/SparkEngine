/**
 * @file ARPGLandmarks.h
 * @brief Immutable showcase staging shared by the runtime builder and headless tests.
 * Values own no resources. Trivial copy/move, allocation-free queries, safe on any thread.
 * Bounds are conservative authored envelopes in meters, before uniform scale and yaw.
 */
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <string_view>

namespace ARPGLandmarks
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

    // Use the sanctuary's reserved Crypt_ prefix so restored presentation copies are retired on load.
    inline constexpr std::array<Landmark, 3> Layout{{
        {"Crypt_LandmarkThrone", "Assets/Models/ARPG/Kit/arpg_chained_reliquary_throne.obj", 0.000f, 0.000f, -21.000f,
         0.000f, 1.200f, Zone::Background, 0.720f, 0.740f, 0.940f, 0.040f, 2.800f, 6.000f, 2.200f},
        {"Crypt_LandmarkOssuary", "Assets/Models/ARPG/Kit/arpg_ossuary_archway.obj", -6.200f, 0.000f, -12.000f, 15.000f,
         0.950f, Zone::Midground, 0.790f, 0.870f, 1.000f, 0.060f, 3.800f, 7.600f, 1.600f},
        {"Crypt_LandmarkRitualDais", "Assets/Models/ARPG/Kit/arpg_runic_ritual_dais.obj", 8.000f, 0.000f, 2.000f,
         -20.000f, 0.850f, Zone::Foreground, 1.000f, 0.820f, 0.680f, 0.130f, 3.000f, 4.000f, 3.000f},
    }};

    // Keep the plinth inside the crypt slab (X +/-16, Z -27 to 9).
    inline constexpr Landmark Vista{"Crypt_VistaEclipseBelfry",
                                    "Assets/Models/ARPG/Kit/arpg_eclipse_belfry.obj",
                                    10.9f,
                                    0.0f,
                                    -22.1f,
                                    10.0f,
                                    1.3f,
                                    Zone::Background,
                                    0.84f,
                                    0.88f,
                                    1.0f,
                                    0.055f,
                                    3.0f,
                                    9.3f,
                                    2.6f};

    // The runtime and framing tests use the same complete set, including the vista.
    inline constexpr std::array Showcase{Layout[0], Layout[1], Layout[2], Vista};

    // Offset the view to leave room for the combat HUD on the left.
    // LH +Z forward, Euler degrees, positive pitch down. The field of view is vertical.
    inline constexpr std::array<float, 3> CameraPosition{22.8f, 17.7f, 11.9f};
    inline constexpr std::array<float, 3> CameraTarget{8.8f, 0.7f, -11.1f};
    inline constexpr std::array<float, 3> CameraRotation{32.266846f, -148.671307f, 0.0f};
    inline constexpr float CameraFov = 54.0f;
    inline constexpr float CameraNear = 0.2f;
    inline constexpr float CameraFar = 400.0f;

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
} // namespace ARPGLandmarks
