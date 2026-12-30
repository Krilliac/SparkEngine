/**
 * @file RPGLandmarks.h
 * @brief Immutable showcase staging shared by the runtime builder and headless tests.
 * Values own no resources. Trivial copy/move, allocation-free queries, safe on any thread.
 * Bounds are conservative authored envelopes in meters, before uniform scale and yaw.
 */
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <string_view>

namespace RPGLandmarks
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
        {"RPG_LandmarkForge", "Assets/Models/RPG/Kit/rpg_blacksmith_forge_hearth.obj", -7.500f, 0.000f, 0.200f,
         165.000f, 0.900f, Zone::Foreground, 1.000f, 0.870f, 0.680f, 0.080f, 2.700f, 4.200f, 1.600f},
        {"RPG_LandmarkGazebo", "Assets/Models/RPG/Kit/rpg_sunspire_gazebo.obj", 16.500f, 0.000f, 7.000f, -142.000f,
         1.220f, Zone::Midground, 0.870f, 0.940f, 1.000f, 0.000f, 3.000f, 6.200f, 3.000f},
        {"RPG_LandmarkGatehouse", "Assets/Models/RPG/Kit/rpg_citadel_gatehouse.obj", 6.800f, 0.000f, 21.000f, -159.000f,
         1.650f, Zone::Background, 0.730f, 0.830f, 0.950f, 0.000f, 5.500f, 8.800f, 2.300f},
    }};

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
        // Only meshes listed in this module's authored layout can be staged.
        return std::ranges::any_of(Layout, [path](const Landmark& item) { return path == item.path; }) &&
               path.ends_with(".obj") && path.find("..") == std::string_view::npos &&
               path.find('\\') == std::string_view::npos &&
               (prop.zone == Zone::Foreground || prop.zone == Zone::Midground || prop.zone == Zone::Background) &&
               prop.scale > 0 && prop.halfWidth > 0 && prop.height > 0 && prop.halfDepth > 0 && prop.r >= 0 &&
               prop.r <= 1 && prop.g >= 0 && prop.g <= 1 && prop.b >= 0 && prop.b <= 1 && prop.emissive >= 0 &&
               bounds.minX >= -1000 && bounds.maxX <= 1000 && bounds.minZ >= -1000 && bounds.maxZ <= 1000 &&
               bounds.minY >= -100 && bounds.maxY <= 1000;
    }
} // namespace RPGLandmarks
