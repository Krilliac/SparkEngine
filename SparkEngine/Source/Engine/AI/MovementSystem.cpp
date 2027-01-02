/**
 * @file MovementSystem.cpp
 * @brief Implementation of the priority-based movement generator stack
 */

#include "MovementSystem.h"
#include "SteeringBehaviors.h"
#include "../../Core/FaultIsolation.h"
#include "../../Core/SafeCast.h"
#include "../ECS/Components.h"
#include "../ECS/Components/CoreComponents.h"
#include "../../Utils/AngleUtils.h"
#include "../../Utils/MathUtils.h"
#include "../../Utils/Validate.h"
#include <cmath>
#include <algorithm>
#include <limits>

namespace Spark::AI
{

    // =============================================================================
    // Helpers
    // =============================================================================

    static constexpr float kArrivalThreshold = 0.3f;
    static constexpr float kDefaultMoveSpeed = 5.0f;

    static float Distance3D(float x1, float y1, float z1, float x2, float y2, float z2)
    {
        float dx = x2 - x1;
        float dy = y2 - y1;
        float dz = z2 - z1;
        return std::sqrt(dx * dx + dy * dy + dz * dz);
    }

    /// Move position toward target by step, return remaining distance
    static float MoveToward(float& posX, float& posY, float& posZ, float targetX, float targetY, float targetZ,
                            float step)
    {
        if (!SteeringDetail::IsFinite({posX, posY, posZ}) || !SteeringDetail::IsFinite({targetX, targetY, targetZ}) ||
            !std::isfinite(step) || step <= 0.0f)
        {
            return (std::numeric_limits<float>::max)();
        }
        const double dx = static_cast<double>(targetX) - posX;
        const double dy = static_cast<double>(targetY) - posY;
        const double dz = static_cast<double>(targetZ) - posZ;
        const double dist = std::hypot(dx, dy, dz);

        if (dist < 0.001f)
        {
            return 0.0f;
        }

        if (step >= dist)
        {
            posX = targetX;
            posY = targetY;
            posZ = targetZ;
            return 0.0f;
        }

        const double ratio = step / dist;
        posX = static_cast<float>(posX + dx * ratio);
        posY = static_cast<float>(posY + dy * ratio);
        posZ = static_cast<float>(posZ + dz * ratio);
        return static_cast<float>(std::min(dist - step, static_cast<double>((std::numeric_limits<float>::max)())));
    }

    // =============================================================================
    // IdleGenerator
    // =============================================================================

    // Intentional: entity/deltaTime params on generators match IMovementGenerator interface
    void IdleGenerator::Initialize([[maybe_unused]] EntityID entity) {}

    bool IdleGenerator::Update([[maybe_unused]] EntityID entity, [[maybe_unused]] float deltaTime)
    {
        return true; // Idle never completes on its own
    }

    void IdleGenerator::Finalize([[maybe_unused]] EntityID entity) {}
    void IdleGenerator::Reset([[maybe_unused]] EntityID entity) {}

    // =============================================================================
    // RandomWanderGenerator
    // =============================================================================

    void RandomWanderGenerator::Initialize([[maybe_unused]] EntityID entity)
    {
        hasTarget = false;
        reachedTarget = false;
        waitTimer = 0.0f;
        sampleStep = 0;
    }

    bool RandomWanderGenerator::Update([[maybe_unused]] EntityID entity, float deltaTime)
    {
        if (!std::isfinite(deltaTime) || deltaTime <= 0.0f || !std::isfinite(radius) || radius <= 0.0f ||
            !std::isfinite(waitTime) || !std::isfinite(waitTimer))
        {
            return true;
        }
        if (!hasTarget)
        {
            waitTimer += deltaTime;
            if (waitTimer >= waitTime)
            {
                // Pick a deterministic pseudo-random point tethered within radius of the true home origin
                ++sampleStep;
                const float goldenAngle = 2.39996323f;
                // Preserve the replay coefficient exactly across standard libraries.
                constexpr float wanderTimeScale = 0x1.9e3778p+0f;
                float angle = std::fmod(static_cast<float>(sampleStep) * goldenAngle + waitTimer * wanderTimeScale,
                                        Spark::AngleUtils::TWO_PI);
                float radialFrac = 0.35f + 0.65f * std::fmod(static_cast<float>(sampleStep) * 0.75487766f, 1.0f);
                float r = radius * radialFrac;
                targetX = originX + std::cos(angle) * r;
                targetY = originY;
                targetZ = originZ + std::sin(angle) * r;
                hasTarget = true;
                reachedTarget = false;
            }
            return true;
        }

        if (reachedTarget)
        {
            hasTarget = false;
            reachedTarget = false;
            waitTimer = 0.0f;
        }

        return true; // Wander never completes
    }

    void RandomWanderGenerator::Finalize([[maybe_unused]] EntityID entity) {}

    void RandomWanderGenerator::Reset([[maybe_unused]] EntityID entity)
    {
        hasTarget = false;
        reachedTarget = false;
        waitTimer = 0.0f;
    }

    // =============================================================================
    // ChaseGenerator
    // =============================================================================

    void ChaseGenerator::Initialize([[maybe_unused]] EntityID entity) {}

    bool ChaseGenerator::Update([[maybe_unused]] EntityID entity, [[maybe_unused]] float deltaTime)
    {
        // Chase runs until explicitly stopped by the AI layer.
        // Actual position update happens in MovementSystem::Update via Transform.
        return true;
    }

    void ChaseGenerator::Finalize([[maybe_unused]] EntityID entity) {}
    void ChaseGenerator::Reset([[maybe_unused]] EntityID entity) {}

    // =============================================================================
    // FollowGenerator
    // =============================================================================

    void FollowGenerator::Initialize([[maybe_unused]] EntityID entity) {}

    bool FollowGenerator::Update([[maybe_unused]] EntityID entity, [[maybe_unused]] float deltaTime)
    {
        return true; // Follow runs until explicitly stopped
    }

    void FollowGenerator::Finalize([[maybe_unused]] EntityID entity) {}
    void FollowGenerator::Reset([[maybe_unused]] EntityID entity) {}

    // =============================================================================
    // FleeGenerator
    // =============================================================================

    void FleeGenerator::Initialize([[maybe_unused]] EntityID entity)
    {
        elapsed = 0.0f;
    }

    bool FleeGenerator::Update([[maybe_unused]] EntityID entity, float deltaTime)
    {
        if (!std::isfinite(deltaTime) || deltaTime <= 0.0f)
        {
            return elapsed < duration;
        }
        elapsed += deltaTime;
        return elapsed < duration; // Completes when duration expires
    }

    void FleeGenerator::Finalize([[maybe_unused]] EntityID entity) {}

    void FleeGenerator::Reset([[maybe_unused]] EntityID entity)
    {
        elapsed = 0.0f;
    }

    // =============================================================================
    // PointGenerator
    // =============================================================================

    void PointGenerator::Initialize([[maybe_unused]] EntityID entity)
    {
        completed = false;
    }

    bool PointGenerator::Update([[maybe_unused]] EntityID entity, [[maybe_unused]] float deltaTime)
    {
        return !completed;
    }

    void PointGenerator::Finalize([[maybe_unused]] EntityID entity) {}
    void PointGenerator::Reset([[maybe_unused]] EntityID entity)
    {
        completed = false;
    }

    // =============================================================================
    // PatrolGenerator
    // =============================================================================

    void PatrolGenerator::Initialize([[maybe_unused]] EntityID entity)
    {
        currentIndex = 0;
        completed = false;
    }

    bool PatrolGenerator::Update([[maybe_unused]] EntityID entity, [[maybe_unused]] float deltaTime)
    {
        if (waypoints.empty() || completed)
        {
            return false;
        }
        return true;
    }

    void PatrolGenerator::Finalize([[maybe_unused]] EntityID entity) {}

    void PatrolGenerator::Reset([[maybe_unused]] EntityID entity)
    {
        currentIndex = 0;
        completed = false;
    }

    // =============================================================================
    // HomeGenerator
    // =============================================================================

    void HomeGenerator::Initialize([[maybe_unused]] EntityID entity)
    {
        completed = false;
    }

    bool HomeGenerator::Update([[maybe_unused]] EntityID entity, [[maybe_unused]] float deltaTime)
    {
        return !completed;
    }

    void HomeGenerator::Finalize([[maybe_unused]] EntityID entity) {}
    void HomeGenerator::Reset([[maybe_unused]] EntityID entity)
    {
        completed = false;
    }

    // =============================================================================
    // ChargeGenerator
    // =============================================================================

    void ChargeGenerator::Initialize([[maybe_unused]] EntityID entity)
    {
        elapsed = 0.0f;
    }

    bool ChargeGenerator::Update([[maybe_unused]] EntityID entity, float deltaTime)
    {
        if (!std::isfinite(deltaTime) || deltaTime <= 0.0f)
        {
            return elapsed < duration;
        }
        elapsed += deltaTime;
        return elapsed < duration; // Completes when duration expires or arrival (checked in MovementSystem::Update)
    }

    void ChargeGenerator::Finalize([[maybe_unused]] EntityID entity) {}

    void ChargeGenerator::Reset([[maybe_unused]] EntityID entity)
    {
        elapsed = 0.0f;
    }

    // =============================================================================
    // SplineGenerator — Catmull-Rom evaluation
    // =============================================================================

    /// Evaluate a Catmull-Rom spline segment at parameter t in [0,1].
    static void CatmullRom(const std::array<float, 3>& p0, const std::array<float, 3>& p1,
                           const std::array<float, 3>& p2, const std::array<float, 3>& p3, float t, float& outX,
                           float& outY, float& outZ)
    {
        float t2 = t * t;
        float t3 = t2 * t;

        // Catmull-Rom basis: q(t) = 0.5 * ((2*p1) + (-p0+p2)*t + (2*p0-5*p1+4*p2-p3)*t^2 + (-p0+3*p1-3*p2+p3)*t^3)
        outX = 0.5f * (2.0f * p1[0] + (-p0[0] + p2[0]) * t + (2.0f * p0[0] - 5.0f * p1[0] + 4.0f * p2[0] - p3[0]) * t2 +
                       (-p0[0] + 3.0f * p1[0] - 3.0f * p2[0] + p3[0]) * t3);
        outY = 0.5f * (2.0f * p1[1] + (-p0[1] + p2[1]) * t + (2.0f * p0[1] - 5.0f * p1[1] + 4.0f * p2[1] - p3[1]) * t2 +
                       (-p0[1] + 3.0f * p1[1] - 3.0f * p2[1] + p3[1]) * t3);
        outZ = 0.5f * (2.0f * p1[2] + (-p0[2] + p2[2]) * t + (2.0f * p0[2] - 5.0f * p1[2] + 4.0f * p2[2] - p3[2]) * t2 +
                       (-p0[2] + 3.0f * p1[2] - 3.0f * p2[2] + p3[2]) * t3);
    }

    void SplineGenerator::Initialize([[maybe_unused]] EntityID entity)
    {
        t = 0.0f;
        completed = false;
    }

    bool SplineGenerator::Update([[maybe_unused]] EntityID entity, [[maybe_unused]] float deltaTime)
    {
        if (completed)
        {
            return false;
        }
        if (controlPoints.size() < 2)
        {
            completed = true;
            return false;
        }
        return true; // Movement applied by MovementSystem::Update
    }

    void SplineGenerator::Finalize([[maybe_unused]] EntityID entity) {}

    void SplineGenerator::Reset([[maybe_unused]] EntityID entity)
    {
        t = 0.0f;
        completed = false;
    }

    // =============================================================================
    // WaypointGenerator
    // =============================================================================

    void WaypointGenerator::Initialize([[maybe_unused]] EntityID entity)
    {
        completed = false;
    }

    bool WaypointGenerator::Update([[maybe_unused]] EntityID entity, [[maybe_unused]] float deltaTime)
    {
        return !completed;
    }

    void WaypointGenerator::Finalize([[maybe_unused]] EntityID entity) {}
    void WaypointGenerator::Reset([[maybe_unused]] EntityID entity)
    {
        completed = false;
    }

    // =============================================================================
    // MotionController
    // =============================================================================

    void MotionController::SetGenerator(std::unique_ptr<IMovementGenerator> generator)
    {
        if (!generator)
        {
            return;
        }

        auto slot = static_cast<int>(generator->GetSlot());
        if (slot < 0 || slot >= kMovementSlotCount)
        {
            SPARK_LOG_WARN(Spark::LogCategory::AI, "MotionController: invalid movement slot %d", slot);
            return;
        }

        // Finalize the outgoing generator if one exists
        if (m_slots[slot])
        {
            m_slots[slot]->Finalize(0);
        }

        SPARK_LOG_DEBUG(Spark::LogCategory::AI, "MotionController: assigned generator type %d to slot %d",
                        static_cast<int>(generator->GetType()), slot);

        EntityID entity = 0; // Entity ID provided at Update time; use 0 for init
        generator->Initialize(entity);
        m_slots[slot] = std::move(generator);
    }

    void MotionController::ClearSlot(MovementSlot slot)
    {
        auto idx = static_cast<int>(slot);
        if (idx >= 0 && idx < kMovementSlotCount && m_slots[idx])
        {
            m_slots[idx]->Finalize(0);
            m_slots[idx].reset();
        }
    }

    void MotionController::ClearAll()
    {
        for (int i = 0; i < kMovementSlotCount; ++i)
        {
            if (m_slots[i])
            {
                m_slots[i]->Finalize(0);
                m_slots[i].reset();
            }
        }
    }

    IMovementGenerator* MotionController::GetActiveGenerator() const
    {
        // Highest-priority slot with a generator wins
        for (int i = kMovementSlotCount - 1; i >= 0; --i)
        {
            if (m_slots[i])
            {
                return m_slots[i].get();
            }
        }
        return nullptr;
    }

    MovementType MotionController::GetActiveMovementType() const
    {
        auto* gen = GetActiveGenerator();
        return gen ? gen->GetType() : MovementType::Idle;
    }

    void MotionController::Update(EntityID entity, float deltaTime)
    {
        if (!std::isfinite(deltaTime) || deltaTime <= 0.0f)
        {
            return;
        }
        auto* gen = GetActiveGenerator();
        if (!gen)
        {
            return;
        }

        bool keepRunning = gen->Update(entity, deltaTime);
        if (!keepRunning)
        {
            auto slot = static_cast<int>(gen->GetSlot());
            SPARK_LOG_DEBUG(Spark::LogCategory::AI, "MotionController: movement type %d completed for entity %u",
                            static_cast<int>(gen->GetType()), static_cast<uint32_t>(entity));
            m_slots[slot]->Finalize(entity);
            m_slots[slot].reset();
        }
    }

    bool MotionController::HasMovement(MovementSlot slot) const
    {
        auto idx = static_cast<int>(slot);
        return idx >= 0 && idx < kMovementSlotCount && m_slots[idx] != nullptr;
    }

    // =============================================================================
    // MovementSystem — Singleton
    // =============================================================================

    MovementSystem& MovementSystem::GetInstance()
    {
        static MovementSystem instance;
        return instance;
    }

    void MovementSystem::Initialize()
    {
        m_initialized = true;
        SPARK_LOG_INFO(Spark::LogCategory::AI, "MovementSystem: initialized");
    }

    void MovementSystem::Update(World& world, float deltaTime)
    {
        if (!m_initialized || !std::isfinite(deltaTime) || deltaTime <= 0.0f)
        {
            return;
        }

        // Tick every entity that has a MotionController registered
        for (auto& [entityId, controller] : m_controllers)
        {
            SPARK_GUARDED_UPDATE("AI:MotionController", "AI", { controller.Update(entityId, deltaTime); });

            // Apply movement from the active generator to the entity's Transform
            auto* gen = controller.GetActiveGenerator();
            if (!gen)
                continue;

            auto entId = static_cast<entt::entity>(entityId);
            auto* transform = world.GetComponent<Transform>(entId);
            if (!transform || !SteeringDetail::IsFinite(transform->position))
            {
                continue;
            }

            const auto faceDirection = [transform](float dx, float dz)
            {
                if (std::isfinite(dx) && std::isfinite(dz) && (std::abs(dx) > 0.01f || std::abs(dz) > 0.01f))
                {
                    transform->rotation.y = std::atan2(dx, dz) * MathUtils::RAD_TO_DEG;
                }
            };
            float speed = kDefaultMoveSpeed;

            switch (gen->GetType())
            {
            case MovementType::RandomWander:
            {
                auto* wander = Spark::CheckedCast<RandomWanderGenerator*>(gen);
                if (!wander->originCaptured)
                {
                    wander->originX = transform->position.x;
                    wander->originY = transform->position.y;
                    wander->originZ = transform->position.z;
                    wander->originCaptured = true;
                }
                if (!wander->hasTarget)
                    break;
                float dxBefore = wander->targetX - transform->position.x;
                float dzBefore = wander->targetZ - transform->position.z;
                faceDirection(dxBefore, dzBefore);
                float step = speed * deltaTime;
                float remaining = MoveToward(transform->position.x, transform->position.y, transform->position.z,
                                             wander->targetX, wander->targetY, wander->targetZ, step);
                if (remaining < kArrivalThreshold)
                {
                    wander->reachedTarget = true;
                }
                break;
            }

            case MovementType::Chase:
            {
                auto* chase = Spark::CheckedCast<ChaseGenerator*>(gen);
                auto* targetTf = world.GetComponent<Transform>(static_cast<entt::entity>(chase->target));
                if (!targetTf || !SteeringDetail::IsFinite(targetTf->position))
                {
                    break;
                }
                float dist = Distance3D(transform->position.x, transform->position.y, transform->position.z,
                                        targetTf->position.x, targetTf->position.y, targetTf->position.z);
                if (dist > chase->minDist)
                {
                    float step = speed * deltaTime;
                    MoveToward(transform->position.x, transform->position.y, transform->position.z,
                               targetTf->position.x, targetTf->position.y, targetTf->position.z, step);
                }
                // Face the target
                float dx = targetTf->position.x - transform->position.x;
                float dz = targetTf->position.z - transform->position.z;
                faceDirection(dx, dz);
                break;
            }

            case MovementType::Follow:
            {
                auto* follow = Spark::CheckedCast<FollowGenerator*>(gen);
                auto* targetTf = world.GetComponent<Transform>(static_cast<entt::entity>(follow->target));
                if (!targetTf || !SteeringDetail::IsFinite(targetTf->position))
                {
                    break;
                }
                // Compute offset position behind target at desired distance
                float angleRad = follow->angle * MathUtils::DEG_TO_RAD;
                float followX = targetTf->position.x - std::sin(angleRad) * follow->distance;
                float followY = targetTf->position.y;
                float followZ = targetTf->position.z - std::cos(angleRad) * follow->distance;
                float step = speed * deltaTime;
                MoveToward(transform->position.x, transform->position.y, transform->position.z, followX, followY,
                           followZ, step);
                // Face the target
                float dx = targetTf->position.x - transform->position.x;
                float dz = targetTf->position.z - transform->position.z;
                faceDirection(dx, dz);
                break;
            }

            case MovementType::Flee:
            {
                auto* flee = Spark::CheckedCast<FleeGenerator*>(gen);
                auto* threatTf = world.GetComponent<Transform>(static_cast<entt::entity>(flee->threatEntity));
                if (!threatTf || !SteeringDetail::IsFinite(threatTf->position) || !std::isfinite(flee->fleeDistance) ||
                    flee->fleeDistance <= 0.0f)
                {
                    break;
                }
                const auto& position = transform->position;
                const auto& threat = threatTf->position;
                const float dist = Distance3D(position.x, position.y, position.z, threat.x, threat.y, threat.z);
                if (dist < flee->fleeDistance)
                {
                    const float direction = entityId < flee->threatEntity ? -1.0f : 1.0f;
                    const auto escape = SteeringBehaviors::Flee(position, threat, speed, {direction, 0, 0});
                    const XMFLOAT3 next{position.x + escape.x * deltaTime, position.y + escape.y * deltaTime,
                                        position.z + escape.z * deltaTime};
                    if (SteeringDetail::IsFinite(next))
                    {
                        transform->position = next;
                    }
                }
                const float dx = position.x - threat.x;
                const float dz = position.z - threat.z;
                faceDirection(dx, dz);
                break;
            }

            case MovementType::Point:
            {
                auto* point = Spark::CheckedCast<PointGenerator*>(gen);
                float dx = point->targetX - transform->position.x;
                float dz = point->targetZ - transform->position.z;
                faceDirection(dx, dz);
                float step = point->speed * deltaTime;
                float remaining = MoveToward(transform->position.x, transform->position.y, transform->position.z,
                                             point->targetX, point->targetY, point->targetZ, step);
                if (remaining < kArrivalThreshold)
                {
                    point->completed = true;
                }
                break;
            }

            case MovementType::Patrol:
            {
                auto* patrol = Spark::CheckedCast<PatrolGenerator*>(gen);
                if (patrol->waypoints.empty() || patrol->currentIndex < 0 ||
                    static_cast<size_t>(patrol->currentIndex) >= patrol->waypoints.size())
                {
                    break;
                }
                const size_t idx = static_cast<size_t>(patrol->currentIndex);
                const auto& wp = patrol->waypoints[idx];
                float dx = wp[0] - transform->position.x;
                float dz = wp[2] - transform->position.z;
                faceDirection(dx, dz);
                float step = patrol->speed * deltaTime;
                float remaining = MoveToward(transform->position.x, transform->position.y, transform->position.z, wp[0],
                                             wp[1], wp[2], step);
                // Advance to next waypoint if arrived
                if (remaining < kArrivalThreshold)
                {
                    patrol->currentIndex++;
                    if (patrol->currentIndex >= static_cast<int>(patrol->waypoints.size()))
                    {
                        if (patrol->loop)
                        {
                            patrol->currentIndex = 0;
                        }
                        else
                        {
                            patrol->currentIndex = static_cast<int>(patrol->waypoints.size()) - 1;
                            patrol->completed = true;
                        }
                    }
                }
                break;
            }

            case MovementType::Home:
            {
                auto* home = Spark::CheckedCast<HomeGenerator*>(gen);
                float dx = home->homeX - transform->position.x;
                float dz = home->homeZ - transform->position.z;
                faceDirection(dx, dz);
                float step = home->speed * deltaTime;
                float remaining = MoveToward(transform->position.x, transform->position.y, transform->position.z,
                                             home->homeX, home->homeY, home->homeZ, step);
                if (remaining < kArrivalThreshold)
                {
                    home->completed = true;
                }
                break;
            }

            case MovementType::Charge:
            {
                auto* charge = Spark::CheckedCast<ChargeGenerator*>(gen);
                auto* targetTf = world.GetComponent<Transform>(static_cast<entt::entity>(charge->target));
                if (!targetTf || !SteeringDetail::IsFinite(targetTf->position))
                {
                    break;
                }
                float dist = Distance3D(transform->position.x, transform->position.y, transform->position.z,
                                        targetTf->position.x, targetTf->position.y, targetTf->position.z);
                if (dist > charge->arrivalDist)
                {
                    float step = charge->speed * deltaTime;
                    MoveToward(transform->position.x, transform->position.y, transform->position.z,
                               targetTf->position.x, targetTf->position.y, targetTf->position.z, step);
                }
                else
                {
                    // Arrived — mark as expired so generator completes
                    charge->elapsed = charge->duration;
                }
                // Face the charge target
                float dx = targetTf->position.x - transform->position.x;
                float dz = targetTf->position.z - transform->position.z;
                faceDirection(dx, dz);
                break;
            }

            case MovementType::Spline:
            {
                auto* spline = Spark::CheckedCast<SplineGenerator*>(gen);
                if (!std::isfinite(spline->speed) || spline->speed <= 0.0f || !std::isfinite(spline->t) ||
                    spline->t < 0.0f || spline->t > 1.0f ||
                    !std::all_of(spline->controlPoints.begin(), spline->controlPoints.end(), [](const auto& point)
                                 { return SteeringDetail::IsFinite({point[0], point[1], point[2]}); }))
                {
                    break;
                }
                int numPts = static_cast<int>(spline->controlPoints.size());
                if (numPts < 2)
                    break;

                // Advance t based on speed and approximate arc length
                int segments = numPts - 1;
                float segLen = 1.0f / static_cast<float>(segments);
                float step = (spline->speed * deltaTime) / (static_cast<float>(segments) * 2.0f); // approximate
                if (!std::isfinite(step))
                {
                    break;
                }
                spline->t += step;

                if (spline->t >= 1.0f)
                {
                    if (spline->loop)
                    {
                        spline->t = std::fmod(spline->t, 1.0f);
                    }
                    else
                    {
                        spline->t = 1.0f;
                        spline->completed = true;
                        // Snap to last point
                        const auto& last = spline->controlPoints.back();
                        transform->position.x = last[0];
                        transform->position.y = last[1];
                        transform->position.z = last[2];
                        break;
                    }
                }

                // Determine which segment we're in
                float globalT = spline->t * static_cast<float>(segments);
                int seg = static_cast<int>(globalT);
                if (seg >= segments)
                    seg = segments - 1;
                float localT = globalT - static_cast<float>(seg);

                // Catmull-Rom needs 4 control points; clamp at boundaries
                int i0 = (std::max)(seg - 1, 0);
                int i1 = seg;
                int i2 = (std::min)(seg + 1, numPts - 1);
                int i3 = (std::min)(seg + 2, numPts - 1);

                float newX, newY, newZ;
                CatmullRom(spline->controlPoints[i0], spline->controlPoints[i1], spline->controlPoints[i2],
                           spline->controlPoints[i3], localT, newX, newY, newZ);

                if (!SteeringDetail::IsFinite({newX, newY, newZ}))
                {
                    break;
                }
                // Face movement direction
                float dx = newX - transform->position.x;
                float dz = newZ - transform->position.z;
                faceDirection(dx, dz);

                transform->position.x = newX;
                transform->position.y = newY;
                transform->position.z = newZ;
                (void)segLen;
                break;
            }

            case MovementType::Waypoint:
            {
                auto* wp = Spark::CheckedCast<WaypointGenerator*>(gen);
                float dx = wp->targetX - transform->position.x;
                float dz = wp->targetZ - transform->position.z;
                faceDirection(dx, dz);
                float step = wp->speed * deltaTime;
                float remaining = MoveToward(transform->position.x, transform->position.y, transform->position.z,
                                             wp->targetX, wp->targetY, wp->targetZ, step);
                if (remaining < std::max(0.001f, wp->arrivalThreshold))
                {
                    wp->completed = true;
                }
                break;
            }

            case MovementType::Idle:
            case MovementType::Count:
                break;
            }
        }
    }

    void MovementSystem::Shutdown()
    {
        SPARK_LOG_INFO(Spark::LogCategory::AI, "MovementSystem: shutting down (%zu controllers)", m_controllers.size());
        for (auto& [entityId, controller] : m_controllers)
        {
            controller.ClearAll();
        }
        m_controllers.clear();
        m_initialized = false;
    }

    // =============================================================================
    // Movement Commands
    // =============================================================================

    void MovementSystem::MoveIdle(EntityID entity)
    {
        auto& ctrl = GetOrCreateController(entity);
        ctrl.SetGenerator(std::make_unique<IdleGenerator>());
    }

    void MovementSystem::MoveChase(EntityID entity, EntityID target, float minDist, float maxDist)
    {
        auto gen = std::make_unique<ChaseGenerator>();
        gen->target = target;
        gen->minDist = minDist;
        gen->maxDist = maxDist;
        GetOrCreateController(entity).SetGenerator(std::move(gen));
    }

    void MovementSystem::MoveFollow(EntityID entity, EntityID target, float distance, float angle)
    {
        auto gen = std::make_unique<FollowGenerator>();
        gen->target = target;
        gen->distance = distance;
        gen->angle = angle;
        GetOrCreateController(entity).SetGenerator(std::move(gen));
    }

    void MovementSystem::MoveFlee(EntityID entity, EntityID threat, float distance, float duration)
    {
        auto gen = std::make_unique<FleeGenerator>();
        gen->threatEntity = threat;
        gen->fleeDistance = distance;
        gen->duration = duration;
        GetOrCreateController(entity).SetGenerator(std::move(gen));
    }

    void MovementSystem::MovePoint(EntityID entity, float x, float y, float z, float speed)
    {
        auto gen = std::make_unique<PointGenerator>();
        gen->targetX = x;
        gen->targetY = y;
        gen->targetZ = z;
        gen->speed = speed;
        GetOrCreateController(entity).SetGenerator(std::move(gen));
    }

    void MovementSystem::MovePatrol(EntityID entity, const std::vector<std::array<float, 3>>& waypoints, bool loop)
    {
        auto gen = std::make_unique<PatrolGenerator>();
        gen->waypoints = waypoints;
        gen->loop = loop;
        GetOrCreateController(entity).SetGenerator(std::move(gen));
    }

    void MovementSystem::MoveHome(EntityID entity, float x, float y, float z)
    {
        auto gen = std::make_unique<HomeGenerator>();
        gen->homeX = x;
        gen->homeY = y;
        gen->homeZ = z;
        GetOrCreateController(entity).SetGenerator(std::move(gen));
    }

    void MovementSystem::MoveRandomWander(EntityID entity, float radius, float waitTime)
    {
        auto gen = std::make_unique<RandomWanderGenerator>();
        gen->radius = radius;
        gen->waitTime = waitTime;
        GetOrCreateController(entity).SetGenerator(std::move(gen));
    }

    void MovementSystem::MoveCharge(EntityID entity, EntityID target, float speed, float duration)
    {
        auto gen = std::make_unique<ChargeGenerator>();
        gen->target = target;
        gen->speed = speed;
        gen->duration = duration;
        GetOrCreateController(entity).SetGenerator(std::move(gen));
    }

    void MovementSystem::MoveSpline(EntityID entity, const std::vector<std::array<float, 3>>& controlPoints,
                                    float speed, bool loop)
    {
        auto gen = std::make_unique<SplineGenerator>();
        gen->controlPoints = controlPoints;
        gen->speed = speed;
        gen->loop = loop;
        GetOrCreateController(entity).SetGenerator(std::move(gen));
    }

    void MovementSystem::MoveWaypoint(EntityID entity, float x, float y, float z, float speed)
    {
        auto gen = std::make_unique<WaypointGenerator>();
        gen->targetX = x;
        gen->targetY = y;
        gen->targetZ = z;
        gen->speed = speed;
        GetOrCreateController(entity).SetGenerator(std::move(gen));
    }

    void MovementSystem::StopMovement(EntityID entity, MovementSlot slot)
    {
        auto it = m_controllers.find(entity);
        if (it != m_controllers.end())
        {
            it->second.ClearSlot(slot);
        }
    }

    void MovementSystem::StopAllMovement(EntityID entity)
    {
        auto it = m_controllers.find(entity);
        if (it != m_controllers.end())
        {
            it->second.ClearAll();
        }
    }

    MovementType MovementSystem::GetMovementType(EntityID entity) const
    {
        auto it = m_controllers.find(entity);
        if (it == m_controllers.end())
        {
            return MovementType::Idle;
        }
        return it->second.GetActiveMovementType();
    }

    MotionController& MovementSystem::GetOrCreateController(EntityID entity)
    {
        return m_controllers[entity];
    }

} // namespace Spark::AI
