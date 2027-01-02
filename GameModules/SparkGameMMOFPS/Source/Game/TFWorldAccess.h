/** @file TFWorldAccess.h
 * @brief Game-thread value snapshots for the SDK's array-based transform and mesh calls.
 * Load and Save borrow the world only for the call. Only mesh paths allocate.
 */
#pragma once

#include <Spark/NativeDiagnostics.h>
#include <Spark/NativeTypes.h>
#include <cstdint>
#include <string>

namespace Terrafront
{
    struct TFTransformState
    {
        DirectX::XMFLOAT3 position{0, 0, 0}, rotation{0, 0, 0}, scale{1, 1, 1};
        bool Load(const World& world, uint32_t id)
        {
            float p[3], r[3], s[3];
            if (!Spark::NativeDiagnostics::WorldGetTransform(world, id, p, r, s))
                return false;
            position = {p[0], p[1], p[2]};
            rotation = {r[0], r[1], r[2]};
            scale = {s[0], s[1], s[2]};
            return true;
        }
        void Save(World& world, uint32_t id) const
        {
            const float p[]{position.x, position.y, position.z};
            const float r[]{rotation.x, rotation.y, rotation.z};
            const float s[]{scale.x, scale.y, scale.z};
            Spark::NativeDiagnostics::WorldSetTransform(world, id, p, r, s);
        }
    };

    struct TFMeshState
    {
        std::string meshPath, materialPath;
        DirectX::XMFLOAT4 baseColorTint{1, 1, 1, 1};
        float emissive = 0;
        bool visible = true, castShadows = true;
        bool Load(const World& world, uint32_t id)
        {
            float tint[4];
            if (!Spark::NativeDiagnostics::WorldGetMeshProperties(world, id, meshPath, materialPath, tint, emissive,
                                                                  visible, castShadows))
                return false;
            baseColorTint = {tint[0], tint[1], tint[2], tint[3]};
            return true;
        }
        void Save(World& world, uint32_t id) const
        {
            const float tint[]{baseColorTint.x, baseColorTint.y, baseColorTint.z, baseColorTint.w};
            Spark::NativeDiagnostics::WorldSetMeshProperties(world, id, meshPath, materialPath, tint, emissive, visible,
                                                             castShadows);
        }
    };

    // A redundant write at zero health would clear the host's deathProcessed flag.
    inline void TFUpdateHealth(World& world, uint32_t id, float health)
    {
        float current, maximum;
        bool dead;
        if (Spark::NativeDiagnostics::WorldGetHealth(world, id, current, maximum, dead) && health != current)
            Spark::NativeDiagnostics::WorldSetHealth(world, id, health, maximum);
    }
} // namespace Terrafront
