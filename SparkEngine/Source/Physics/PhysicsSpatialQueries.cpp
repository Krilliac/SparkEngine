#include "../Core/Platform.h"
/**
 * @file PhysicsSpatialQueries.cpp
 * @brief Raycasting and overlap queries for PhysicsSystem
 * @author Spark Engine Team
 * @date 2025
 *
 * Raycast, RaycastAll, SphereOverlap, BoxOverlap.
 * Shape casts (sweep tests) live in PhysicsSpatialQueriesCasts.cpp.
 * Filtered raycast/overlap queries live in PhysicsSpatialQueriesFiltered.cpp.
 */

#include "PhysicsSystem.h"
#include "PhysicsSpatialQueriesInternal.h"
#include "../Utils/ContainerUtils.h"
#include "../Utils/LogMacros.h"

#include <Jolt/Jolt.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/Physics/Body/Body.h>
#include <Jolt/Physics/Body/BodyInterface.h>
#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>
#include <Jolt/Physics/Collision/CollideShape.h>
#include <Jolt/Physics/Collision/NarrowPhaseQuery.h>

JPH_SUPPRESS_WARNINGS
#include "JoltWarningRestore.h"

#include <mutex>

using namespace DirectX;

// ============================================================================
// RAYCASTING AND OVERLAP QUERIES
// ============================================================================

RaycastHit PhysicsSystem::Raycast(const XMFLOAT3& origin, const XMFLOAT3& direction, float maxDistance)
{
    RaycastHit hit{};
    hit.hasHit = false;

    {
        std::lock_guard<std::mutex> lock(m_metricsMutex);
        m_metrics.raycastCount++;
    }

    SPARK_LOG_TRACE(Spark::LogCategory::Physics, "Raycast from (%.2f, %.2f, %.2f) dir (%.2f, %.2f, %.2f) maxDist=%.2f",
                    origin.x, origin.y, origin.z, direction.x, direction.y, direction.z, maxDistance);

    if (!m_joltSystem || !IsFiniteFloat3(origin))
    {
        return hit;
    }

    JPH::Vec3 scaledDir = JPH::Vec3::sZero();
    if (!TryBuildScaledRayDirection(direction, maxDistance, scaledDir))
    {
        return hit;
    }

    const JPH::RVec3 rayOrigin(origin.x, origin.y, origin.z);
    const JPH::RRayCast ray(rayOrigin, scaledDir);
    JPH::RayCastResult result{};

    const auto& narrowPhase = m_joltSystem->GetNarrowPhaseQuery();
    if (narrowPhase.CastRay(ray, result))
    {
        const JPH::RVec3 hitPoint = ray.GetPointOnRay(result.mFraction);
        const XMFLOAT3 point(static_cast<float>(hitPoint.GetX()), static_cast<float>(hitPoint.GetY()),
                             static_cast<float>(hitPoint.GetZ()));
        const float distance = result.mFraction * maxDistance;
        if (!IsFiniteFloat3(point) || !std::isfinite(distance) || distance < 0.0f)
        {
            return RaycastHit{};
        }

        hit.hasHit = true;
        hit.point = point;
        hit.distance = distance;

        // Get the hit body
        const JPH::BodyID hitBodyID = result.mBodyID;
        auto& bodyInterface = m_joltSystem->GetBodyInterface();
        if (bodyInterface.IsAdded(hitBodyID))
        {
            // Get world-space surface normal at hit point under a read lock
            {
                JPH::BodyLockRead lock(m_joltSystem->GetBodyLockInterface(), hitBodyID);
                if (lock.Succeeded())
                {
                    const JPH::Vec3 normal = lock.GetBody().GetWorldSpaceSurfaceNormal(result.mSubShapeID2, hitPoint);
                    hit.normal = SanitizeQueryNormal(normal);
                }
            }

            // Find our PhysicsBody wrapper
            const uint64_t userData = bodyInterface.GetUserData(hitBodyID);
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

std::vector<RaycastHit> PhysicsSystem::RaycastAll(const XMFLOAT3& origin, const XMFLOAT3& direction, float maxDistance)
{
    std::vector<RaycastHit> hits;

    {
        std::lock_guard<std::mutex> lock(m_metricsMutex);
        m_metrics.raycastCount++;
    }

    if (!m_joltSystem || !IsFiniteFloat3(origin))
    {
        return hits;
    }

    JPH::Vec3 scaledDir = JPH::Vec3::sZero();
    if (!TryBuildScaledRayDirection(direction, maxDistance, scaledDir))
    {
        return hits;
    }

    const JPH::RVec3 rayOrigin(origin.x, origin.y, origin.z);
    const JPH::RRayCast ray(rayOrigin, scaledDir);

    JPH::AllHitCollisionCollector<JPH::CastRayCollector> collector;
    const auto& narrowPhase = m_joltSystem->GetNarrowPhaseQuery();
    narrowPhase.CastRay(ray, JPH::RayCastSettings(), collector);

    collector.Sort();

    SPARK_LOG_TRACE(Spark::LogCategory::Physics, "RaycastAll: %zu hits", collector.mHits.size());

    auto& bodyInterface = m_joltSystem->GetBodyInterface();
    for (const auto& result : collector.mHits)
    {
        const JPH::RVec3 hitPoint = ray.GetPointOnRay(result.mFraction);
        const XMFLOAT3 point(static_cast<float>(hitPoint.GetX()), static_cast<float>(hitPoint.GetY()),
                             static_cast<float>(hitPoint.GetZ()));
        const float distance = result.mFraction * maxDistance;
        if (!IsFiniteFloat3(point) || !std::isfinite(distance) || distance < 0.0f)
        {
            continue;
        }

        RaycastHit hit{};
        hit.hasHit = true;
        hit.point = point;
        hit.distance = distance;
        hit.normal = {0.0f, 1.0f, 0.0f};

        const JPH::BodyID hitBodyID = result.mBodyID;
        if (bodyInterface.IsAdded(hitBodyID))
        {
            {
                JPH::BodyLockRead lock(m_joltSystem->GetBodyLockInterface(), hitBodyID);
                if (lock.Succeeded())
                {
                    const JPH::Vec3 normal = lock.GetBody().GetWorldSpaceSurfaceNormal(result.mSubShapeID2, hitPoint);
                    hit.normal = SanitizeQueryNormal(normal);
                }
            }

            const uint64_t userData = bodyInterface.GetUserData(hitBodyID);
            if (userData != 0)
            {
                hit.body = reinterpret_cast<PhysicsBody*>(userData);
                hit.userData = hit.body->GetUserData();
                hit.entityId = hit.body->GetEntityID();
            }
        }

        hits.push_back(hit);
    }

    return hits;
}

bool PhysicsSystem::SphereOverlap(const XMFLOAT3& center, float radius, std::vector<PhysicsBody*>& results)
{
    results.clear();

    SPARK_LOG_TRACE(Spark::LogCategory::Physics, "SphereOverlap at (%.2f, %.2f, %.2f) radius=%.2f", center.x, center.y,
                    center.z, radius);

    if (!m_joltSystem || !IsFiniteFloat3(center) || !std::isfinite(radius) || radius <= 0.0f)
    {
        return false;
    }

    // Use Jolt's CollideShape with a sphere
    JPH::SphereShape sphereShape(radius);
    const JPH::RVec3 pos(center.x, center.y, center.z);

    JPH::AllHitCollisionCollector<JPH::CollideShapeCollector> collector;
    const auto& narrowPhase = m_joltSystem->GetNarrowPhaseQuery();
    narrowPhase.CollideShape(&sphereShape, JPH::Vec3::sReplicate(1.0f), JPH::RMat44::sTranslation(pos),
                             JPH::CollideShapeSettings(), JPH::RVec3::sZero(), collector);

    auto& bodyInterface = m_joltSystem->GetBodyInterface();
    for (const auto& result : collector.mHits)
    {
        if (bodyInterface.IsAdded(result.mBodyID2))
        {
            const uint64_t userData = bodyInterface.GetUserData(result.mBodyID2);
            if (userData != 0)
            {
                auto* body = reinterpret_cast<PhysicsBody*>(userData);
                if (!Spark::ContainerUtils::Contains(results, body))
                {
                    results.push_back(body);
                }
            }
        }
    }

    return !results.empty();
}

bool PhysicsSystem::BoxOverlap(const XMFLOAT3& center, const XMFLOAT3& halfExtents, std::vector<PhysicsBody*>& results)
{
    results.clear();

    if (!m_joltSystem || !IsFiniteFloat3(center) || !IsFiniteFloat3(halfExtents) || halfExtents.x <= 0.0f ||
        halfExtents.y <= 0.0f || halfExtents.z <= 0.0f)
    {
        return false;
    }

    const float convexRadius = ComputeSafeBoxConvexRadius(halfExtents);
    JPH::BoxShape boxShape(JPH::Vec3(halfExtents.x, halfExtents.y, halfExtents.z), convexRadius);
    const JPH::RVec3 pos(center.x, center.y, center.z);

    JPH::AllHitCollisionCollector<JPH::CollideShapeCollector> collector;
    const auto& narrowPhase = m_joltSystem->GetNarrowPhaseQuery();
    narrowPhase.CollideShape(&boxShape, JPH::Vec3::sReplicate(1.0f), JPH::RMat44::sTranslation(pos),
                             JPH::CollideShapeSettings(), JPH::RVec3::sZero(), collector);

    auto& bodyInterface = m_joltSystem->GetBodyInterface();
    for (const auto& result : collector.mHits)
    {
        if (bodyInterface.IsAdded(result.mBodyID2))
        {
            const uint64_t userData = bodyInterface.GetUserData(result.mBodyID2);
            if (userData != 0)
            {
                auto* body = reinterpret_cast<PhysicsBody*>(userData);
                if (!Spark::ContainerUtils::Contains(results, body))
                {
                    results.push_back(body);
                }
            }
        }
    }

    return !results.empty();
}
