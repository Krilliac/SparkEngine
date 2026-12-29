#include "../Core/Platform.h"
/**
 * @file PhysicsSpatialQueriesFiltered.cpp
 * @brief Layer-mask filtered raycast and overlap queries for PhysicsSystem
 * @author Spark Engine Team
 * @date 2025
 *
 * RaycastFiltered, RaycastAllFiltered, SphereOverlapFiltered, BoxOverlapFiltered.
 * Unfiltered raycast/overlap queries live in PhysicsSpatialQueries.cpp.
 * Shape casts (sweep tests) live in PhysicsSpatialQueriesCasts.cpp.
 */

#include "PhysicsSystem.h"
#include "PhysicsSpatialQueriesInternal.h"
#include "../Utils/ContainerUtils.h"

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
#include <Jolt/Physics/Body/BodyFilter.h>

JPH_SUPPRESS_WARNINGS
#include "JoltWarningRestore.h"

#include <mutex>

using namespace DirectX;

// ============================================================================
// FILTERED QUERIES (layer mask + ignore body)
// ============================================================================

RaycastHit PhysicsSystem::RaycastFiltered(const XMFLOAT3& origin, const XMFLOAT3& direction, float maxDistance,
                                          uint16_t layerMask, const PhysicsBody* ignoreBody)
{
    RaycastHit hit{};
    hit.hasHit = false;

    {
        std::lock_guard<std::mutex> lock(m_metricsMutex);
        m_metrics.raycastCount++;
    }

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

    LayerMaskBodyFilter bodyFilter(layerMask, ignoreBody);
    const auto& narrowPhase = m_joltSystem->GetNarrowPhaseQuery();
    if (narrowPhase.CastRay(ray, result, {}, {}, bodyFilter))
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

        const JPH::BodyID hitBodyID = result.mBodyID;
        auto& bodyInterface = m_joltSystem->GetBodyInterface();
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
    }

    return hit;
}

std::vector<RaycastHit> PhysicsSystem::RaycastAllFiltered(const XMFLOAT3& origin, const XMFLOAT3& direction,
                                                          float maxDistance, uint16_t layerMask,
                                                          const PhysicsBody* ignoreBody)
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

    LayerMaskBodyFilter bodyFilter(layerMask, ignoreBody);
    JPH::AllHitCollisionCollector<JPH::CastRayCollector> collector;
    const auto& narrowPhase = m_joltSystem->GetNarrowPhaseQuery();
    narrowPhase.CastRay(ray, JPH::RayCastSettings(), collector, {}, {}, bodyFilter);

    collector.Sort();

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
        hit.normal = {0.0f, 1.0f, 0.0f}; // Default normal (matches RaycastAll)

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

static bool PerformShapeOverlapFiltered(JPH::PhysicsSystem* joltSystem, const JPH::Shape* shape, const XMFLOAT3& center,
                                        const JPH::BodyFilter& bodyFilter, std::vector<PhysicsBody*>& results)
{
    results.clear();

    if (!joltSystem || !shape || !IsFiniteFloat3(center))
    {
        return false;
    }

    const JPH::RVec3 pos(center.x, center.y, center.z);

    JPH::AllHitCollisionCollector<JPH::CollideShapeCollector> collector;
    const auto& narrowPhase = joltSystem->GetNarrowPhaseQuery();
    narrowPhase.CollideShape(shape, JPH::Vec3::sReplicate(1.0f), JPH::RMat44::sTranslation(pos),
                             JPH::CollideShapeSettings(), JPH::RVec3::sZero(), collector, {}, {}, bodyFilter);

    auto& bodyInterface = joltSystem->GetBodyInterface();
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

bool PhysicsSystem::SphereOverlapFiltered(const XMFLOAT3& center, float radius, uint16_t layerMask,
                                          std::vector<PhysicsBody*>& results, const PhysicsBody* ignoreBody)
{
    results.clear();
    if (!m_joltSystem || !IsFiniteFloat3(center) || !std::isfinite(radius) || radius <= 0.0f)
    {
        return false;
    }
    JPH::SphereShape sphereShape(radius);
    LayerMaskBodyFilter bodyFilter(layerMask, ignoreBody);
    return PerformShapeOverlapFiltered(m_joltSystem.get(), &sphereShape, center, bodyFilter, results);
}

bool PhysicsSystem::BoxOverlapFiltered(const XMFLOAT3& center, const XMFLOAT3& halfExtents, uint16_t layerMask,
                                       std::vector<PhysicsBody*>& results, const PhysicsBody* ignoreBody)
{
    results.clear();
    if (!m_joltSystem || !IsFiniteFloat3(center) || !IsFiniteFloat3(halfExtents) || halfExtents.x <= 0.0f ||
        halfExtents.y <= 0.0f || halfExtents.z <= 0.0f)
    {
        return false;
    }
    const float convexRadius = ComputeSafeBoxConvexRadius(halfExtents);
    JPH::BoxShape boxShape(JPH::Vec3(halfExtents.x, halfExtents.y, halfExtents.z), convexRadius);
    LayerMaskBodyFilter bodyFilter(layerMask, ignoreBody);
    return PerformShapeOverlapFiltered(m_joltSystem.get(), &boxShape, center, bodyFilter, results);
}
