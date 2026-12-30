#include "../Core/Platform.h"
/**
 * @file PhysicsSpatialQueriesCasts.cpp
 * @brief Shape cast (sweep) tests for PhysicsSystem
 * @author Spark Engine Team
 * @date 2025
 *
 * SphereCast, BoxCast, CapsuleCast and their layer-mask filtered variants.
 * Unfiltered raycast/overlap queries live in PhysicsSpatialQueries.cpp.
 * Filtered raycast/overlap queries live in PhysicsSpatialQueriesFiltered.cpp.
 */

#include "PhysicsSystem.h"
#include "PhysicsSpatialQueriesInternal.h"
#include "../Utils/LogMacros.h"

#include <Jolt/Jolt.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/Physics/Body/BodyInterface.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>
#include <Jolt/Physics/Collision/ShapeCast.h>
#include <Jolt/Physics/Collision/NarrowPhaseQuery.h>
#include <Jolt/Physics/Body/BodyFilter.h>

JPH_SUPPRESS_WARNINGS
#include "JoltWarningRestore.h"

using namespace DirectX;

// ============================================================================
// SHAPE CASTING (SWEEP TESTS)
// ============================================================================

static RaycastHit PerformShapeCast(JPH::PhysicsSystem* joltSystem, const JPH::Shape* shape, const XMFLOAT3& from,
                                   const XMFLOAT3& to, const JPH::BodyFilter& bodyFilter = {})
{
    RaycastHit hit{};
    hit.hasHit = false;

    if (!joltSystem || !shape || !IsFiniteFloat3(from) || !IsFiniteFloat3(to))
    {
        return hit;
    }

    const XMFLOAT3 delta(to.x - from.x, to.y - from.y, to.z - from.z);
    if (!IsFiniteFloat3(delta))
    {
        return hit;
    }

    const double lenSq = static_cast<double>(delta.x) * delta.x + static_cast<double>(delta.y) * delta.y +
                         static_cast<double>(delta.z) * delta.z;
    if (!std::isfinite(lenSq) || lenSq <= kMinDirectionLengthSq || lenSq > std::numeric_limits<float>::max() / 16.0)
    {
        return hit;
    }

    const float sweepLength = static_cast<float>(std::sqrt(lenSq));
    if (!std::isfinite(sweepLength) || sweepLength <= 0.0f)
    {
        return hit;
    }

    const JPH::RVec3 startPos(from.x, from.y, from.z);
    const JPH::Vec3 direction(delta.x, delta.y, delta.z);

    const JPH::RShapeCast shapeCast = JPH::RShapeCast::sFromWorldTransform(
        shape, JPH::Vec3::sReplicate(1.0f), JPH::RMat44::sTranslation(startPos), direction);

    JPH::ClosestHitCollisionCollector<JPH::CastShapeCollector> collector;
    const auto& narrowPhase = joltSystem->GetNarrowPhaseQuery();
    narrowPhase.CastShape(shapeCast, JPH::ShapeCastSettings(), JPH::RVec3::sZero(), collector, {}, {}, bodyFilter);

    if (collector.HadHit())
    {
        // Contact point on the surface of the hit body (world space — base offset is zero).
        const JPH::Vec3 contactPoint = collector.mHit.mContactPointOn2;
        const XMFLOAT3 point(contactPoint.GetX(), contactPoint.GetY(), contactPoint.GetZ());
        const float distance = collector.mHit.mFraction * sweepLength;
        if (!IsFiniteFloat3(point) || !std::isfinite(distance) || distance < 0.0f)
        {
            return RaycastHit{};
        }

        hit.hasHit = true;
        hit.point = point;
        hit.distance = distance;

        // Jolt convention: -mPenetrationAxis.Normalized() is the contact normal on the
        // hit surface (unit length, facing back toward the cast shape).
        hit.normal = SanitizeQueryNormal(-collector.mHit.mPenetrationAxis);

        auto& bodyInterface = joltSystem->GetBodyInterface();
        if (bodyInterface.IsAdded(collector.mHit.mBodyID2))
        {
            const uint64_t userData = bodyInterface.GetUserData(collector.mHit.mBodyID2);
            if (userData != 0)
            {
                hit.body = reinterpret_cast<PhysicsBody*>(userData);
                hit.userData = hit.body->GetUserData();
                hit.entityId = hit.body->GetEntityID();
            }
        }
    }

    return hit;
}

RaycastHit PhysicsSystem::SphereCast(float radius, const XMFLOAT3& from, const XMFLOAT3& to)
{
    SPARK_LOG_TRACE(Spark::LogCategory::Physics, "SphereCast radius=%.2f from (%.2f,%.2f,%.2f) to (%.2f,%.2f,%.2f)",
                    radius, from.x, from.y, from.z, to.x, to.y, to.z);
    if (!m_joltSystem || !IsSafeQueryExtent(radius))
    {
        return {};
    }
    JPH::SphereShape sphereShape(radius);
    return PerformShapeCast(m_joltSystem.get(), &sphereShape, from, to);
}

RaycastHit PhysicsSystem::BoxCast(const XMFLOAT3& halfExtents, const XMFLOAT3& from, const XMFLOAT3& to)
{
    SPARK_LOG_TRACE(Spark::LogCategory::Physics,
                    "BoxCast halfExtents=(%.2f,%.2f,%.2f) from (%.2f,%.2f,%.2f) to (%.2f,%.2f,%.2f)", halfExtents.x,
                    halfExtents.y, halfExtents.z, from.x, from.y, from.z, to.x, to.y, to.z);
    if (!m_joltSystem || !IsFiniteFloat3(halfExtents) || halfExtents.x <= 0.0f || halfExtents.y <= 0.0f ||
        halfExtents.z <= 0.0f)
    {
        return {};
    }
    const float convexRadius = ComputeSafeBoxConvexRadius(halfExtents);
    JPH::BoxShape boxShape(JPH::Vec3(halfExtents.x, halfExtents.y, halfExtents.z), convexRadius);
    return PerformShapeCast(m_joltSystem.get(), &boxShape, from, to);
}

RaycastHit PhysicsSystem::CapsuleCast(float radius, float height, const XMFLOAT3& from, const XMFLOAT3& to)
{
    if (!m_joltSystem || !IsSafeQueryExtent(radius) || !std::isfinite(height) || height < 0.0f ||
        !IsSafeQueryExtent(radius + height))
    {
        return {};
    }
    JPH::CapsuleShape capsuleShape((std::max)(0.001f, height * 0.5f), radius);
    return PerformShapeCast(m_joltSystem.get(), &capsuleShape, from, to);
}

// ============================================================================
// FILTERED SHAPE CASTS (layer mask + ignore body)
// ============================================================================

RaycastHit PhysicsSystem::SphereCastFiltered(float radius, const XMFLOAT3& from, const XMFLOAT3& to, uint16_t layerMask,
                                             const PhysicsBody* ignoreBody)
{
    if (!m_joltSystem || !IsSafeQueryExtent(radius))
    {
        return {};
    }
    JPH::SphereShape sphereShape(radius);
    LayerMaskBodyFilter bodyFilter(layerMask, ignoreBody);
    return PerformShapeCast(m_joltSystem.get(), &sphereShape, from, to, bodyFilter);
}

RaycastHit PhysicsSystem::BoxCastFiltered(const XMFLOAT3& halfExtents, const XMFLOAT3& from, const XMFLOAT3& to,
                                          uint16_t layerMask, const PhysicsBody* ignoreBody)
{
    if (!m_joltSystem || !IsFiniteFloat3(halfExtents) || halfExtents.x <= 0.0f || halfExtents.y <= 0.0f ||
        halfExtents.z <= 0.0f)
    {
        return {};
    }
    const float convexRadius = ComputeSafeBoxConvexRadius(halfExtents);
    JPH::BoxShape boxShape(JPH::Vec3(halfExtents.x, halfExtents.y, halfExtents.z), convexRadius);
    LayerMaskBodyFilter bodyFilter(layerMask, ignoreBody);
    return PerformShapeCast(m_joltSystem.get(), &boxShape, from, to, bodyFilter);
}

RaycastHit PhysicsSystem::CapsuleCastFiltered(float radius, float height, const XMFLOAT3& from, const XMFLOAT3& to,
                                              uint16_t layerMask, const PhysicsBody* ignoreBody)
{
    if (!m_joltSystem || !IsSafeQueryExtent(radius) || !std::isfinite(height) || height < 0.0f ||
        !IsSafeQueryExtent(radius + height))
    {
        return {};
    }
    JPH::CapsuleShape capsuleShape((std::max)(0.001f, height * 0.5f), radius);
    LayerMaskBodyFilter bodyFilter(layerMask, ignoreBody);
    return PerformShapeCast(m_joltSystem.get(), &capsuleShape, from, to, bodyFilter);
}
