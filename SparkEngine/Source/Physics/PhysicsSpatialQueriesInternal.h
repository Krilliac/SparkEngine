/**
 * @file PhysicsSpatialQueriesInternal.h
 * @brief Shared internal helpers for the PhysicsSystem spatial-query translation units
 * @author Spark Engine Team
 * @date 2025
 *
 * Internal header — include only from the PhysicsSpatialQueries*.cpp files.
 * Holds the layer-mask body filter shared by the filtered raycast, overlap,
 * and shape cast (sweep) queries. The anonymous namespace is intentional:
 * each including translation unit gets its own internal-linkage copy, exactly
 * as when the class lived in a single .cpp.
 */

#pragma once

#include "PhysicsBody.h"

#include <Jolt/Jolt.h>
#include <Jolt/Physics/Body/Body.h>
#include <Jolt/Physics/Body/BodyFilter.h>
#include <Jolt/Physics/Collision/Shape/ConvexShape.h>
#include <Jolt/Physics/PhysicsSettings.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>

// ============================================================================
// SPATIAL QUERY INPUT VALIDATION & LAYER-MASK BODY FILTER
// ============================================================================

namespace
{
    inline constexpr double kMinDirectionLengthSq = 1.0e-12;

    inline bool IsFiniteFloat3(const DirectX::XMFLOAT3& value) noexcept
    {
        const double lengthSq = static_cast<double>(value.x) * value.x + static_cast<double>(value.y) * value.y +
                                static_cast<double>(value.z) * value.z;
        return std::isfinite(lengthSq) && lengthSq <= std::numeric_limits<float>::max() / 16.0;
    }

    inline bool IsSafeQueryExtent(float extent) noexcept
    {
        return std::isfinite(extent) && extent > 0.0f && extent <= std::sqrt(std::numeric_limits<float>::max()) / 16.0f;
    }

    inline bool TryBuildScaledRayDirection(const DirectX::XMFLOAT3& direction, float maxDistance,
                                           JPH::Vec3& outScaledDirection) noexcept
    {
        if (!IsFiniteFloat3(direction) || !IsSafeQueryExtent(maxDistance))
        {
            return false;
        }

        const double dx = static_cast<double>(direction.x);
        const double dy = static_cast<double>(direction.y);
        const double dz = static_cast<double>(direction.z);
        const double lenSq = dx * dx + dy * dy + dz * dz;
        if (!std::isfinite(lenSq) || lenSq <= kMinDirectionLengthSq)
        {
            return false;
        }

        const double invLen = 1.0 / std::sqrt(lenSq);
        const float ux = static_cast<float>(dx * invLen);
        const float uy = static_cast<float>(dy * invLen);
        const float uz = static_cast<float>(dz * invLen);
        const float sx = ux * maxDistance;
        const float sy = uy * maxDistance;
        const float sz = uz * maxDistance;
        if (!std::isfinite(sx) || !std::isfinite(sy) || !std::isfinite(sz))
        {
            return false;
        }

        const double scaledLenSq =
            static_cast<double>(sx) * sx + static_cast<double>(sy) * sy + static_cast<double>(sz) * sz;
        if (!std::isfinite(scaledLenSq) || scaledLenSq <= 0.0)
        {
            return false;
        }

        outScaledDirection = JPH::Vec3(sx, sy, sz);
        return true;
    }

    inline DirectX::XMFLOAT3 SanitizeQueryNormal(const JPH::Vec3& normal) noexcept
    {
        const float nx = normal.GetX();
        const float ny = normal.GetY();
        const float nz = normal.GetZ();
        if (!std::isfinite(nx) || !std::isfinite(ny) || !std::isfinite(nz))
        {
            return {0.0f, 1.0f, 0.0f};
        }

        const double lenSq = static_cast<double>(nx) * nx + static_cast<double>(ny) * ny + static_cast<double>(nz) * nz;
        if (!std::isfinite(lenSq) || lenSq <= kMinDirectionLengthSq)
        {
            return {0.0f, 1.0f, 0.0f};
        }

        const float invLen = static_cast<float>(1.0 / std::sqrt(lenSq));
        return {nx * invLen, ny * invLen, nz * invLen};
    }

    inline float ComputeSafeBoxConvexRadius(const DirectX::XMFLOAT3& halfExtents) noexcept
    {
        const float minExtent = (std::min)({halfExtents.x, halfExtents.y, halfExtents.z});
        return (std::min)(JPH::cDefaultConvexRadius, (std::max)(0.0f, minExtent * 0.5f));
    }

    /**
     * @brief Jolt BodyFilter that applies the engine's collision-layer bitmask
     *        (PhysicsBody::GetCollisionGroup() vs. query layerMask) and an
     *        optional single-body exclusion.
     *
     * Bodies without a PhysicsBody wrapper (userData == 0) always pass the
     * layer test so raw Jolt-internal bodies (e.g. world geometry created
     * outside CreateBody) are never silently skipped.
     */
    class LayerMaskBodyFilter final : public JPH::BodyFilter
    {
      public:
        LayerMaskBodyFilter(uint16_t layerMask, const PhysicsBody* ignoreBody)
            : m_layerMask(layerMask), m_ignoreBody(ignoreBody)
        {
        }

        bool ShouldCollide(const JPH::BodyID& inBodyID) const override
        {
            // Cheap broadphase-level rejection of the ignored body.
            if (m_ignoreBody != nullptr && inBodyID.GetIndexAndSequenceNumber() == m_ignoreBody->GetJoltBodyID())
            {
                return false;
            }
            return true;
        }

        bool ShouldCollideLocked(const JPH::Body& inBody) const override
        {
            const auto* body = reinterpret_cast<const PhysicsBody*>(inBody.GetUserData());
            if (body == nullptr)
            {
                return true; // No wrapper — cannot classify; include (see class doc)
            }
            if (body == m_ignoreBody)
            {
                return false;
            }
            return (body->GetCollisionGroup() & m_layerMask) != 0;
        }

      private:
        uint16_t m_layerMask;
        const PhysicsBody* m_ignoreBody;
    };
} // namespace
