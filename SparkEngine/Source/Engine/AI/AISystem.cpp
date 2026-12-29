/**
 * @file AISystem.cpp
 * @brief AI system implementation — processes all AI agents each frame
 *
 * Integrates PerceptionSystem (vision cone + hearing), BehaviorTree ticking,
 * NavMesh pathfinding, and SteeringBehaviors for agent locomotion.
 */

#include "AISystem.h"
#include "CoverSystem.h"
#include "PerceptionSystem.h"
#include "SteeringBehaviors.h"
#include "../../Utils/JobSystem.h"
#include "../../Utils/Validate.h"
#include <sstream>
#include <cmath>
#include <numbers>

using namespace DirectX;
namespace Spark::AI
{
    // Named constants replacing magic numbers
    static constexpr float kTargetLostTimeout = 10.0f;    // seconds before losing a target
    static constexpr float kWaypointArrivalRadius = 0.5f; // metres to consider waypoint reached
    static constexpr float kMinMovementEpsilon = 0.001f;  // minimum distance to apply movement
    static constexpr float kPathStaleDistance = 5.0f;     // metres target must move before repath
    static constexpr float kObstacleAvoidRadius = 1.2f;   // agent obstacle avoidance radius
    static constexpr float kAlertSearchTimeout = 5.0f;    // seconds in alert before returning to patrol
    static constexpr float kVisionFOV = 120.0f;           // default field-of-view in degrees
    static constexpr float kHearingRadius = 20.0f;        // default hearing range in metres
    static constexpr float kFleeHealthThreshold = 0.2f;   // flee when below 20% health
    static constexpr float kCombatTransitionTime = 0.0f;  // alert-to-combat reaction threshold

    // ============================================================================
    // Helpers
    // ============================================================================

    static float DistanceSq(const XMFLOAT3& a, const XMFLOAT3& b)
    {
        float dx = a.x - b.x;
        float dy = a.y - b.y;
        float dz = a.z - b.z;
        return dx * dx + dy * dy + dz * dz;
    }

    static float Distance(const XMFLOAT3& a, const XMFLOAT3& b)
    {
        return std::sqrt(DistanceSq(a, b));
    }

    /// Compute the agent's forward direction from its Y rotation (degrees).
    /// The convention is: 0 degrees = +Z, 90 degrees = +X.
    static XMFLOAT3 ForwardFromYaw(float yawDegrees)
    {
        float yawRad = yawDegrees * (std::numbers::pi_v<float> / 180.0f);
        return {std::sin(yawRad), 0.0f, std::cos(yawRad)};
    }

    /// Smoothly interpolate an angle (degrees) toward a target angle.
    static float SmoothTurnToward(float currentYaw, float targetYaw, float turnSpeed, float deltaTime)
    {
        float diff = targetYaw - currentYaw;
        // Wrap to [-180, 180]
        while (diff > 180.0f)
            diff -= 360.0f;
        while (diff < -180.0f)
            diff += 360.0f;

        float maxTurn = turnSpeed * deltaTime;
        if (std::abs(diff) < maxTurn)
        {
            return targetYaw;
        }
        return currentYaw + (diff > 0.0f ? maxTurn : -maxTurn);
    }

    // ============================================================================
    // AISystem
    // ============================================================================

    AISystem::AISystem() = default;

    void AISystem::Update(World& world, float deltaTime)
    {
        SPARK_TRACE_ENTER(Spark::LogCategory::AI);
        SPARK_WARN_IF(Spark::LogCategory::AI, deltaTime < 0.0f, "Negative deltaTime in AISystem::Update");
        SPARK_WARN_IF(Spark::LogCategory::AI, deltaTime > 0.5f, "Large deltaTime (>0.5s) in AISystem::Update");

        m_elapsedTime += std::max(0.0f, deltaTime);

        auto& registry = world.GetRegistry();
        auto view = world.GetEntitiesWith<Transform, AIComponent>();

        // Snapshot alive non-AI target entities once into a contiguous SoA-friendly buffer
        // so parallel perception workers never touch EnTT sparse sets concurrently or re-scan all entities.
        m_perceptionTargets.clear();
        auto potentialTargets = world.GetEntitiesWith<Transform, HealthComponent>();
        for (auto targetEntity : potentialTargets)
        {
            const auto& targetHealth = potentialTargets.get<HealthComponent>(targetEntity);
            if (targetHealth.isDead || registry.all_of<AIComponent>(targetEntity))
                continue;
            const auto& targetTransform = potentialTargets.get<Transform>(targetEntity);
            m_perceptionTargets.push_back({targetEntity, targetTransform.position});
        }

        // Phase 1 (serial): Collect live agents, handle deaths and lazy initialization.
        // Lazy init touches shared state (m_behaviorInstances, NavMeshManager) so it
        // must run on the main thread.
        m_liveAgents.clear();

        for (auto entity : view)
        {
            auto& transform = view.get<Transform>(entity);
            auto& ai = view.get<AIComponent>(entity);

            // Skip dead agents
            if (ai.state == AIComponent::State::Dead)
                continue;

            auto* health = registry.try_get<HealthComponent>(entity);
            if (health && health->isDead)
            {
                ai.state = AIComponent::State::Dead;
                ai.currentPath.clear();
                ai.currentPathIndex = 0;
                continue;
            }

            // Lazily initialize behavior tree instance from template
            if (!ai.behaviorTreeHandle && !ai.behaviorTreeName.empty())
            {
                SPARK_LOG_DEBUG(Spark::LogCategory::AI, "AISystem: lazy-initializing behavior tree '%s' for entity %u",
                                ai.behaviorTreeName.c_str(), static_cast<uint32_t>(entity));
                BehaviorTree* instance = CreateBehaviorInstance(ai.behaviorTreeName);
                if (instance)
                {
                    ai.behaviorTreeHandle = Spark::BehaviorTreeHandle(static_cast<void*>(instance));
                }
                else
                {
                    SPARK_LOG_WARN(Spark::LogCategory::AI,
                                   "AISystem: failed to create behavior instance '%s' for entity %u",
                                   ai.behaviorTreeName.c_str(), static_cast<uint32_t>(entity));
                }
            }

            // Lazily initialize NavMeshQuery handle (ownership transferred to AIComponent;
            // cleaned up when component is removed via ECS lifecycle)
            if (!ai.navQueryHandle)
            {
                auto& mgr = NavMeshManager::GetInstance();
                auto query = mgr.CreateQuery("default");
                if (query)
                {
                    ai.navQueryHandle = Spark::NavQueryHandle(query.release());
                }
            }

            // Push health percent to blackboard for behavior tree decisions
            if (ai.behaviorTreeHandle && health)
            {
                auto* bt = ai.behaviorTreeHandle.As<BehaviorTree>();
                if (bt)
                {
                    float healthPct = health->maxHealth > 0.0f ? health->health / health->maxHealth : 1.0f;
                    bt->GetBlackboard().Set("healthPercent", healthPct);
                }
            }

            m_liveAgents.push_back({entity, transform.position});
        }

        const int agentCount = static_cast<int>(m_liveAgents.size());
        if (agentCount == 0)
            return;

        // Phase 2a (parallel): Perception and behavior-tree evaluation are per-agent
        // independent — each job reads only m_perceptionTargets and writes only its
        // own AIComponent + private Blackboard, so they carry no cross-agent data race.
        auto& jobSystem = Spark::JobSystem::Get();
        jobSystem.ParallelFor(
            0, agentCount,
            [&](int i)
            {
                auto entity = m_liveAgents[i].entity;
                auto& transform = view.get<Transform>(entity);
                auto& ai = view.get<AIComponent>(entity);

                UpdatePerception(world, entity, ai, transform, deltaTime);
                UpdateBehavior(ai, transform, deltaTime);
            },
            4 /* minBatchSize: amortize job overhead */);

        // Phase 2b (serial): Movement runs single-threaded against the pre-movement
        // m_liveAgents position snapshot so peer avoidance is deterministic and allocation-free.
        for (int i = 0; i < agentCount; ++i)
        {
            auto entity = m_liveAgents[i].entity;
            auto& transform = view.get<Transform>(entity);
            auto& ai = view.get<AIComponent>(entity);
            UpdateMovement(world, entity, ai, transform, deltaTime);
        }
    }

    void AISystem::RegisterBehavior(const std::string& name, std::unique_ptr<BehaviorTree> tree)
    {
        SPARK_VALIDATE_NOT_EMPTY(Spark::LogCategory::AI, name);
        SPARK_VALIDATE_NOT_NULL(Spark::LogCategory::AI, tree);
        SPARK_LOG_INFO(Spark::LogCategory::AI, "AISystem: registered behavior template '%s'", name.c_str());
        m_behaviorTemplates[name] = std::move(tree);
    }

    BehaviorTree* AISystem::CreateBehaviorInstance(const std::string& templateName)
    {
        SPARK_TRACE_ENTER(Spark::LogCategory::AI);
        auto it = m_behaviorTemplates.find(templateName);
        if (it == m_behaviorTemplates.end())
        {
            SPARK_LOG_WARN(Spark::LogCategory::AI,
                           "AISystem::CreateBehaviorInstance: no template named '%s' registered", templateName.c_str());
            return nullptr;
        }

        // Clone the template: create a new BehaviorTree with the same name.
        // The tree structure (root node hierarchy) is shared via the template's
        // design; each instance gets its own Blackboard for per-agent state.
        // In a full deep-copy system the root node tree would be duplicated too,
        // but since our BT nodes are stateless (state lives in the Blackboard),
        // sharing the template's structure via a fresh BehaviorTree with copied
        // blackboard entries is sufficient.
        auto instance = std::make_unique<BehaviorTree>(templateName + "_instance");

        // Copy blackboard defaults from the template
        const auto& templateBB = it->second->GetBlackboard();
        auto& instanceBB = instance->GetBlackboard();

        // Copy all known template blackboard keys
        // The Blackboard::Get is templated, so we copy standard AI keys
        instanceBB.Set("patrolCount", templateBB.Get<int>("patrolCount", 0));
        int patrolCount = templateBB.Get<int>("patrolCount", 0);
        for (int i = 0; i < patrolCount; ++i)
        {
            std::string key = "patrol_" + std::to_string(i);
            instanceBB.Set(key, templateBB.Get<XMFLOAT3>(key, XMFLOAT3{0, 0, 0}));
        }
        instanceBB.Set("guardPosition", templateBB.Get<XMFLOAT3>("guardPosition", XMFLOAT3{0, 0, 0}));
        instanceBB.Set("fleeDistance", templateBB.Get<float>("fleeDistance", 30.0f));
        instanceBB.Set("currentPatrolIndex", 0);

        // Deep-copy the template's node tree into the instance so the clone has a
        // real, independently-owned root (BTNode::Clone recurses through children).
        if (it->second->GetRoot())
        {
            instance->SetRoot(it->second->GetRoot()->Clone());
        }

        BehaviorTree* ptr = instance.get();
        m_behaviorInstances.push_back(std::move(instance));
        return ptr;
    }

    void AISystem::ClearBehaviors()
    {
        m_behaviorInstances.clear();
        m_behaviorTemplates.clear();
    }

    void AISystem::UpdatePerception(World& world, ::EntityID selfEntity, AIComponent& ai, const Transform& transform,
                                    float deltaTime)
    {
        // Compute agent forward direction from yaw rotation
        XMFLOAT3 agentForward = ForwardFromYaw(transform.rotation.y);

        // Scan pre-collected live target snapshot (early-out on squared distance before CanSee/CanHear sqrt)
        bool targetVisible = false;
        const float maxDetectRange = std::max(ai.config.detectionRange, kHearingRadius);
        float closestThreatDistSq = maxDetectRange * maxDetectRange;
        ::EntityID closestThreat = entt::null;
        XMFLOAT3 closestThreatPos{0, 0, 0};

        for (const auto& candidate : m_perceptionTargets)
        {
            if (candidate.entity == selfEntity)
                continue;

            float distSq = DistanceSq(transform.position, candidate.position);
            if (distSq >= closestThreatDistSq)
                continue;

            // Vision cone check using PerceptionSystem
            bool canSee = Perception::CanSee(transform.position, agentForward, candidate.position, kVisionFOV,
                                             ai.config.detectionRange);

            // Hearing check: detect targets within hearing range
            bool canHear = !canSee && Perception::CanHear(transform.position, candidate.position, kHearingRadius);

            if (canSee || canHear)
            {
                closestThreatDistSq = distSq;
                closestThreat = candidate.entity;
                closestThreatPos = candidate.position;
                targetVisible = canSee;
            }
        }

        // Update target tracking
        if (closestThreat != entt::null)
        {
            ai.targetEntity = closestThreat;
            ai.lastKnownTargetPos = closestThreatPos;

            if (targetVisible)
            {
                ai.timeSinceLastSeen = 0.0f;
            }
            else
            {
                ai.timeSinceLastSeen += deltaTime;
            }

            // State transitions based on perception
            if (targetVisible)
            {
                if (ai.state == AIComponent::State::Idle || ai.state == AIComponent::State::Patrolling)
                {
                    ai.alertTimer = ai.config.reactionTime;
                    ai.state = AIComponent::State::Alert;
                }
                else if (ai.state == AIComponent::State::Alert && ai.alertTimer <= kCombatTransitionTime)
                {
                    ai.state = AIComponent::State::Combat;
                }

                // Check for flee condition based on the agent's own health
                auto* agentHealth = world.GetComponent<HealthComponent>(selfEntity);
                if (agentHealth && agentHealth->maxHealth > 0.0f)
                {
                    float healthPct = agentHealth->health / agentHealth->maxHealth;
                    if (healthPct < kFleeHealthThreshold)
                    {
                        ai.state = AIComponent::State::Fleeing;
                    }
                }
            }
        }
        else if (ai.targetEntity != entt::null)
        {
            // Had a target but can no longer detect any threat
            ai.timeSinceLastSeen += deltaTime;

            if (ai.timeSinceLastSeen > kTargetLostTimeout)
            {
                ai.targetEntity = entt::null;
                ai.state = AIComponent::State::Patrolling;
                ai.currentPath.clear();
                ai.currentPathIndex = 0;
            }
            else if (ai.state == AIComponent::State::Combat)
            {
                // Switch to alert (searching) when target is lost during combat
                ai.state = AIComponent::State::Alert;
                ai.alertTimer = kAlertSearchTimeout;
            }
        }

        // Update alert timer for reaction time delay
        if (ai.state == AIComponent::State::Alert)
        {
            ai.alertTimer -= deltaTime;
            if (ai.alertTimer <= 0.0f)
            {
                if (ai.targetEntity != entt::null)
                {
                    ai.state = AIComponent::State::Combat;
                }
                else
                {
                    // Alert timed out with no target; return to patrol
                    ai.state = AIComponent::State::Patrolling;
                }
            }
        }
    }

    void AISystem::UpdateBehavior(AIComponent& ai, const Transform& transform, float deltaTime)
    {
        if (!ai.behaviorTreeHandle)
            return;

        auto* bt = ai.behaviorTreeHandle.As<BehaviorTree>();
        if (!bt)
            return;
        auto& bb = bt->GetBlackboard();

        const bool hasTarget = (ai.targetEntity != entt::null);
        const bool enemyVisible = hasTarget && (ai.timeSinceLastSeen <= 0.0001f);

        // Push AI state to blackboard (both canonical keys and BehaviorTree.h documented aliases)
        bb.Set("state", static_cast<int>(ai.state));
        bb.Set("selfPosition", transform.position);
        bb.Set("hasTarget", hasTarget);
        bb.Set("enemyVisible", enemyVisible);
        bb.Set("targetPosition", ai.lastKnownTargetPos);
        bb.Set("targetPos", ai.lastKnownTargetPos);
        bb.Set("timeSinceLastSeen", ai.timeSinceLastSeen);
        bb.Set("alertTimer", ai.alertTimer);

        // Compute true distance from the agent's current Transform position (not ai.moveTarget,
        // which equals lastKnownTargetPos during Combat and previously yielded 0.0f!).
        float targetDist = 999.0f;
        if (hasTarget)
        {
            targetDist = SteeringDetail::Length(SteeringDetail::Sub(ai.lastKnownTargetPos, transform.position));
        }
        bb.Set("targetDistance", targetDist);
        bb.Set("distToTarget", targetDist);

        // Compute distance from guard post relative to the agent's actual position
        XMFLOAT3 guardPos = bb.Get<XMFLOAT3>("guardPosition", XMFLOAT3{0, 0, 0});
        float distFromPost = SteeringDetail::Length(SteeringDetail::Sub(transform.position, guardPos));
        bb.Set("distFromPost", distFromPost);

        // Tick the behavior tree
        bt->Tick(deltaTime);

        // Read back any state changes the behavior tree made
        int newState = bb.Get<int>("requestedState", -1);
        if (newState >= 0)
        {
            ai.state = static_cast<AIComponent::State>(newState);
            bb.Set("requestedState", -1); // Clear the request
        }

        // Check if behavior tree requests a new path
        bool pathRequested = bb.Get<bool>("newPathRequested", false);
        if (pathRequested)
        {
            XMFLOAT3 pathGoal = bb.Get<XMFLOAT3>("pathGoal", ai.lastKnownTargetPos);
            ai.moveTarget = pathGoal;
            bb.Set("newPathRequested", false);
        }

        // Update move target based on current state
        switch (ai.state)
        {
        case AIComponent::State::Combat:
        case AIComponent::State::Alert:
            // Move toward last known target position
            if (ai.targetEntity != entt::null)
            {
                ai.moveTarget = ai.lastKnownTargetPos;
            }
            break;

        case AIComponent::State::Fleeing:
            // Flee direction is set by steering behaviors in UpdateMovement
            break;

        case AIComponent::State::Patrolling:
        {
            // Advance patrol waypoints
            int patrolCount = bb.Get<int>("patrolCount", 0);
            if (patrolCount > 0 && ai.currentPath.empty())
            {
                int patrolIdx = bb.Get<int>("currentPatrolIndex", 0);
                std::string key = "patrol_" + std::to_string(patrolIdx);
                XMFLOAT3 waypoint = bb.Get<XMFLOAT3>(key, XMFLOAT3{0, 0, 0});
                ai.moveTarget = waypoint;

                // Advance patrol index for next time
                patrolIdx = (patrolIdx + 1) % patrolCount;
                bb.Set("currentPatrolIndex", patrolIdx);
            }
            break;
        }

        case AIComponent::State::Idle:
        case AIComponent::State::Dead:
        default:
            break;
        }
    }

    void AISystem::UpdateMovement(World& world, ::EntityID entity, AIComponent& ai, Transform& transform,
                                  float deltaTime)
    {
        // Dead or idle agents don't move — clear physics velocity if present
        if (ai.state == AIComponent::State::Dead || ai.state == AIComponent::State::Idle)
        {
            auto* rb = world.GetComponent<RigidBodyComponent>(entity);
            if (rb)
            {
                rb->linearVelocity = {0.0f, rb->linearVelocity.y, 0.0f};
            }
            return;
        }

        // Determine the movement goal
        XMFLOAT3 moveGoal = ai.moveTarget;

        // Request a new path if we don't have one or the goal has changed significantly
        bool needNewPath = ai.currentPath.empty();
        if (!needNewPath && !ai.currentPath.empty())
        {
            XMFLOAT3 pathEnd = ai.currentPath.back();
            float goalShift = DistanceSq(pathEnd, moveGoal);
            if (goalShift > kPathStaleDistance * kPathStaleDistance)
            {
                needNewPath = true;
            }
        }

        // Query NavMesh for a new path if needed
        if (needNewPath && ai.navQueryHandle)
        {
            auto* navQuery = ai.navQueryHandle.As<NavMeshQuery>();
            if (!navQuery)
                return;
            PathRequest request;
            request.start = transform.position;
            request.end = moveGoal;
            request.agentRadius = 0.6f;

            PathResult result = navQuery->FindPathCached(request, m_elapsedTime);
            if (result.found && !result.path.empty())
            {
                ai.currentPath.clear();
                ai.currentPathIndex = 0;
                for (const auto& pathPoint : result.path)
                {
                    ai.currentPath.push_back(pathPoint.position);
                }
            }
            else
            {
                // No navmesh path found; fall back to direct movement
                ai.currentPath.clear();
                ai.currentPath.push_back(moveGoal);
                ai.currentPathIndex = 0;
            }
        }
        else if (needNewPath && !ai.navQueryHandle)
        {
            // No navmesh; use direct movement toward goal
            ai.currentPath.clear();
            ai.currentPath.push_back(moveGoal);
            ai.currentPathIndex = 0;
        }

        // Nothing to follow
        if (ai.currentPath.empty() || ai.currentPathIndex >= ai.currentPath.size())
            return;

        const auto& waypointTarget = ai.currentPath[ai.currentPathIndex];

        // Handle fleeing: override movement direction to go away from the threat
        XMFLOAT3 desiredVelocity;
        if (ai.state == AIComponent::State::Fleeing && ai.targetEntity != entt::null)
        {
            desiredVelocity = SteeringBehaviors::Flee(transform.position, ai.lastKnownTargetPos, ai.config.moveSpeed);
        }
        else
        {
            // Compute base desired velocity using Arrive behavior (decelerates near waypoint)
            float slowRadius = kWaypointArrivalRadius * 4.0f;
            desiredVelocity =
                SteeringBehaviors::Arrive(transform.position, waypointTarget, ai.config.moveSpeed, slowRadius);
        }

        // Apply obstacle avoidance using the pre-collected live agent snapshot
        // (reusable scratch buffer avoids per-agent heap allocations and sqrt on distant peers)
        m_nearbyObstaclesScratch.clear();
        constexpr float kMaxAvoidRange = kObstacleAvoidRadius * 4.0f;
        constexpr float kMaxAvoidRangeSq = kMaxAvoidRange * kMaxAvoidRange;
        for (const auto& peer : m_liveAgents)
        {
            if (peer.entity == entity)
                continue;

            float distSq = DistanceSq(peer.position, transform.position);
            if (distSq <= 1e-6f || distSq >= kMaxAvoidRangeSq)
                continue;

            m_nearbyObstaclesScratch.push_back({peer.position, 0.5f});
        }

        if (!m_nearbyObstaclesScratch.empty())
        {
            desiredVelocity = SteeringBehaviors::ObstacleAvoidance(transform.position, desiredVelocity,
                                                                   m_nearbyObstaclesScratch, kObstacleAvoidRadius);
        }

        // Truncate velocity to max speed
        desiredVelocity = SteeringDetail::Truncate(desiredVelocity, ai.config.moveSpeed);

        // Apply movement — prefer physics-driven velocity when a RigidBodyComponent
        // exists, otherwise fall back to direct transform manipulation.
        float speed = SteeringDetail::Length(desiredVelocity);
        if (speed > kMinMovementEpsilon)
        {
            // Physics-driven path: write to RigidBodyComponent::linearVelocity
            // and let the PhysicsUpdateSystem integrate position next frame.
            auto* rb = world.GetComponent<RigidBodyComponent>(entity);
            if (rb)
            {
                // Set the desired velocity on the rigid body; the physics system
                // will integrate position and handle collision resolution.
                rb->linearVelocity.x = desiredVelocity.x;
                rb->linearVelocity.y = 0.0f; // AI movement is horizontal
                rb->linearVelocity.z = desiredVelocity.z;
            }
            else
            {
                // No rigid body — fall back to direct transform update
                float moveX = desiredVelocity.x * deltaTime;
                float moveZ = desiredVelocity.z * deltaTime;
                transform.position.x += moveX;
                transform.position.z += moveZ;
            }

            // Smoothly rotate to face movement direction
            float targetYaw = std::atan2(desiredVelocity.x, desiredVelocity.z) * (180.0f / std::numbers::pi_v<float>);
            transform.rotation.y = SmoothTurnToward(transform.rotation.y, targetYaw, ai.config.turnSpeed, deltaTime);
        }

        // Check if we reached the current waypoint
        float dx = waypointTarget.x - transform.position.x;
        float dz = waypointTarget.z - transform.position.z;
        float distToWaypoint = dx * dx + dz * dz;

        if (distToWaypoint < kWaypointArrivalRadius * kWaypointArrivalRadius)
        {
            ai.currentPathIndex++;
            if (ai.currentPathIndex >= ai.currentPath.size())
            {
                ai.currentPath.clear();
                ai.currentPathIndex = 0;
            }
        }
    }

    std::string AISystem::Console_ListAgents(World& world) const
    {
        std::ostringstream ss;
        int count = 0;
        auto view = world.GetEntitiesWith<AIComponent>();
        for (auto entity : view)
        {
            count++;
            auto& ai = view.get<AIComponent>(entity);
            ss << "  Agent " << static_cast<uint32_t>(entity) << " [";
            switch (ai.state)
            {
            case AIComponent::State::Idle:
                ss << "Idle";
                break;
            case AIComponent::State::Patrolling:
                ss << "Patrolling";
                break;
            case AIComponent::State::Alert:
                ss << "Alert";
                break;
            case AIComponent::State::Combat:
                ss << "Combat";
                break;
            case AIComponent::State::Fleeing:
                ss << "Fleeing";
                break;
            case AIComponent::State::Dead:
                ss << "Dead";
                break;
            }
            ss << "] BT: " << ai.behaviorTreeName;
            if (ai.targetEntity != entt::null)
            {
                ss << " (target: " << static_cast<uint32_t>(ai.targetEntity) << ")";
            }
            ss << "\n";
        }
        ss << "Total: " << count << " agents\n";
        return ss.str();
    }

    std::string AISystem::Console_GetAgentInfo(World& world, ::EntityID entity) const
    {
        auto* ai = world.GetComponent<AIComponent>(entity);
        if (!ai)
            return "Entity has no AIComponent\n";

        std::ostringstream ss;
        ss << "=== AI Agent " << static_cast<uint32_t>(entity) << " ===\n";
        ss << "State: ";
        switch (ai->state)
        {
        case AIComponent::State::Idle:
            ss << "Idle";
            break;
        case AIComponent::State::Patrolling:
            ss << "Patrolling";
            break;
        case AIComponent::State::Alert:
            ss << "Alert";
            break;
        case AIComponent::State::Combat:
            ss << "Combat";
            break;
        case AIComponent::State::Fleeing:
            ss << "Fleeing";
            break;
        case AIComponent::State::Dead:
            ss << "Dead";
            break;
        }
        ss << "\n";
        ss << "Behavior: " << ai->behaviorTreeName << "\n";
        ss << "Detection Range: " << ai->config.detectionRange << "\n";
        ss << "Attack Range: " << ai->config.attackRange << "\n";
        ss << "Move Speed: " << ai->config.moveSpeed << "\n";
        ss << "Turn Speed: " << ai->config.turnSpeed << "\n";
        ss << "Accuracy: " << ai->config.accuracy << "\n";
        ss << "Reaction Time: " << ai->config.reactionTime << "\n";
        ss << "Path Points: " << ai->currentPath.size() << " (index: " << ai->currentPathIndex << ")\n";
        ss << "Has Target: " << (ai->targetEntity != entt::null ? "Yes" : "No") << "\n";
        if (ai->targetEntity != entt::null)
        {
            ss << "Target Entity: " << static_cast<uint32_t>(ai->targetEntity) << "\n";
            ss << "Last Known Pos: (" << ai->lastKnownTargetPos.x << ", " << ai->lastKnownTargetPos.y << ", "
               << ai->lastKnownTargetPos.z << ")\n";
            ss << "Time Since Seen: " << ai->timeSinceLastSeen << "s\n";
        }
        ss << "Has BT Instance: " << (ai->behaviorTreeHandle ? "Yes" : "No") << "\n";
        ss << "Has NavQuery: " << (ai->navQueryHandle ? "Yes" : "No") << "\n";
        return ss.str();
    }

    // ============================================================================
    // Pre-built FPS Behaviors
    // ============================================================================

    namespace FPSBehaviors
    {

        std::unique_ptr<BehaviorTree> CreatePatrolBehavior(const std::vector<XMFLOAT3>& patrolPoints)
        {
            auto tree = std::make_unique<BehaviorTree>("PatrolBehavior");
            auto root = std::make_unique<SelectorNode>("Root");

            // Combat sub-tree: if enemy detected, engage
            auto combatSeq = std::make_unique<SequenceNode>("CombatSequence");
            combatSeq->AddChild(std::make_unique<ConditionNode>("HasTarget", [](const Blackboard& bb)
                                                                { return bb.Get<bool>("hasTarget", false); }));
            combatSeq->AddChild(std::make_unique<ActionNode>(
                "EngageTarget",
                [](float dt, Blackboard& bb)
                {
                    // Request combat state
                    bb.Set("requestedState", static_cast<int>(AIComponent::State::Combat));
                    // Request path to target
                    bb.Set("newPathRequested", true);
                    bb.Set("pathGoal", bb.Get<XMFLOAT3>("targetPosition", XMFLOAT3{0, 0, 0}));
                    return NodeStatus::Running;
                }));

            // Patrol sub-tree: walk between waypoints
            auto patrolSeq = std::make_unique<SequenceNode>("PatrolSequence");
            patrolSeq->AddChild(std::make_unique<ActionNode>(
                "MoveToWaypoint",
                [](float dt, Blackboard& bb)
                {
                    bb.Set("requestedState", static_cast<int>(AIComponent::State::Patrolling));
                    int patrolCount = bb.Get<int>("patrolCount", 0);
                    if (patrolCount <= 0)
                        return NodeStatus::Failure;

                    int idx = bb.Get<int>("currentPatrolIndex", 0);
                    std::string key = "patrol_" + std::to_string(idx);
                    XMFLOAT3 waypoint = bb.Get<XMFLOAT3>(key, XMFLOAT3{0, 0, 0});
                    bb.Set("newPathRequested", true);
                    bb.Set("pathGoal", waypoint);
                    return NodeStatus::Running;
                }));
            patrolSeq->AddChild(std::make_unique<WaitNode>(2.0f));

            root->AddChild(std::move(combatSeq));
            root->AddChild(std::move(patrolSeq));
            tree->SetRoot(std::move(root));

            // Store patrol points in blackboard
            for (size_t i = 0; i < patrolPoints.size(); ++i)
            {
                tree->GetBlackboard().Set("patrol_" + std::to_string(i), patrolPoints[i]);
            }
            tree->GetBlackboard().Set("patrolCount", static_cast<int>(patrolPoints.size()));
            tree->GetBlackboard().Set("currentPatrolIndex", 0);

            return tree;
        }

        std::unique_ptr<BehaviorTree> CreateCombatBehavior(const AIAgentConfig& config)
        {
            auto tree = std::make_unique<BehaviorTree>("CombatBehavior");
            auto root = std::make_unique<SelectorNode>("Root");

            // Flee if low health
            auto fleeSeq = std::make_unique<SequenceNode>("FleeSequence");
            fleeSeq->AddChild(std::make_unique<ConditionNode>(
                "LowHealth",
                [](const Blackboard& bb) { return bb.Get<float>("healthPercent", 1.0f) < kFleeHealthThreshold; }));
            fleeSeq->AddChild(std::make_unique<ActionNode>("Flee",
                                                           [](float dt, Blackboard& bb)
                                                           {
                                                               bb.Set("requestedState",
                                                                      static_cast<int>(AIComponent::State::Fleeing));
                                                               return NodeStatus::Running;
                                                           }));

            // Take cover if under fire (queries CoverSystem, with tactical retreat fallback)
            auto coverSeq = std::make_unique<SequenceNode>("CoverSequence");
            coverSeq->AddChild(std::make_unique<ConditionNode>("UnderFire", [](const Blackboard& bb)
                                                               { return bb.Get<bool>("underFire", false); }));
            coverSeq->AddChild(std::make_unique<ActionNode>(
                "FindCover",
                [](float /*dt*/, Blackboard& bb)
                {
                    bb.Set("requestedState", static_cast<int>(AIComponent::State::Alert));
                    const XMFLOAT3 selfPos = bb.Get<XMFLOAT3>("selfPosition", XMFLOAT3{0, 0, 0});
                    const XMFLOAT3 threatPos = bb.Get<XMFLOAT3>("targetPosition", selfPos);
                    const auto covers = CoverSystem::GetInstance().FindCoverFromThreat(selfPos, threatPos, 25.0f, 1);
                    if (!covers.empty() && covers[0] != nullptr)
                    {
                        bb.Set("pathGoal", covers[0]->position);
                    }
                    else
                    {
                        XMFLOAT3 away = SteeringDetail::Sub(selfPos, threatPos);
                        away.y = 0.0f;
                        float len = SteeringDetail::Length(away);
                        XMFLOAT3 retreatDir =
                            (len > 1e-4f) ? XMFLOAT3{away.x / len, 0.0f, away.z / len} : XMFLOAT3{0.0f, 0.0f, -1.0f};
                        bb.Set("pathGoal",
                               XMFLOAT3{selfPos.x + retreatDir.x * 8.0f, selfPos.y, selfPos.z + retreatDir.z * 8.0f});
                    }
                    bb.Set("newPathRequested", true);
                    return NodeStatus::Running;
                }));

            // Attack if in range
            auto attackSeq = std::make_unique<SequenceNode>("AttackSequence");
            attackSeq->AddChild(std::make_unique<ConditionNode>(
                "InAttackRange", [attackRange = config.attackRange](const Blackboard& bb)
                { return bb.Get<float>("targetDistance", 999.0f) < attackRange; }));
            attackSeq->AddChild(std::make_unique<ActionNode>("Attack",
                                                             [](float dt, Blackboard& bb)
                                                             {
                                                                 bb.Set("requestedState",
                                                                        static_cast<int>(AIComponent::State::Combat));
                                                                 return NodeStatus::Running;
                                                             }));

            // Chase target
            auto chaseAction = std::make_unique<ActionNode>(
                "ChaseTarget",
                [](float dt, Blackboard& bb)
                {
                    bb.Set("requestedState", static_cast<int>(AIComponent::State::Combat));
                    bb.Set("newPathRequested", true);
                    bb.Set("pathGoal", bb.Get<XMFLOAT3>("targetPosition", XMFLOAT3{0, 0, 0}));
                    return NodeStatus::Running;
                });

            root->AddChild(std::move(fleeSeq));
            root->AddChild(std::move(coverSeq));
            root->AddChild(std::move(attackSeq));
            root->AddChild(std::move(chaseAction));

            tree->SetRoot(std::move(root));
            return tree;
        }

        std::unique_ptr<BehaviorTree> CreateGuardBehavior(const XMFLOAT3& guardPosition, float guardRadius)
        {
            auto tree = std::make_unique<BehaviorTree>("GuardBehavior");
            auto root = std::make_unique<SelectorNode>("Root");

            // Combat if enemy in range
            auto combatSeq = std::make_unique<SequenceNode>("CombatSequence");
            combatSeq->AddChild(std::make_unique<ConditionNode>("EnemyDetected", [](const Blackboard& bb)
                                                                { return bb.Get<bool>("hasTarget", false); }));
            combatSeq->AddChild(std::make_unique<ActionNode>(
                "Engage",
                [](float dt, Blackboard& bb)
                {
                    bb.Set("requestedState", static_cast<int>(AIComponent::State::Combat));
                    bb.Set("newPathRequested", true);
                    bb.Set("pathGoal", bb.Get<XMFLOAT3>("targetPosition", XMFLOAT3{0, 0, 0}));
                    return NodeStatus::Running;
                }));

            // Return to guard position if far
            auto returnSeq = std::make_unique<SequenceNode>("ReturnToPost");
            returnSeq->AddChild(
                std::make_unique<ConditionNode>("FarFromPost", [guardRadius](const Blackboard& bb)
                                                { return bb.Get<float>("distFromPost", 0.0f) > guardRadius; }));
            returnSeq->AddChild(std::make_unique<ActionNode>(
                "MoveToPost",
                [](float dt, Blackboard& bb)
                {
                    bb.Set("requestedState", static_cast<int>(AIComponent::State::Patrolling));
                    bb.Set("newPathRequested", true);
                    bb.Set("pathGoal", bb.Get<XMFLOAT3>("guardPosition", XMFLOAT3{0, 0, 0}));
                    return NodeStatus::Running;
                }));

            // Idle at post
            auto idle =
                std::make_unique<ActionNode>("Idle",
                                             [](float dt, Blackboard& bb)
                                             {
                                                 bb.Set("requestedState", static_cast<int>(AIComponent::State::Idle));
                                                 return NodeStatus::Running;
                                             });

            root->AddChild(std::move(combatSeq));
            root->AddChild(std::move(returnSeq));
            root->AddChild(std::move(idle));

            tree->SetRoot(std::move(root));
            tree->GetBlackboard().Set("guardPosition", guardPosition);
            return tree;
        }

        std::unique_ptr<BehaviorTree> CreateFleeBehavior(float fleeDistance)
        {
            auto tree = std::make_unique<BehaviorTree>("FleeBehavior");

            auto root = std::make_unique<SelectorNode>("FleeRoot");
            auto safeSeq = std::make_unique<SequenceNode>("SafeIdleSequence");
            safeSeq->AddChild(std::make_unique<ConditionNode>(
                "ReachedSafeDistance",
                [](const Blackboard& bb)
                {
                    const float desired = bb.Get<float>("fleeDistance", 30.0f);
                    return !bb.Get<bool>("hasTarget", false) || bb.Get<float>("targetDistance", 999.0f) >= desired;
                }));
            safeSeq->AddChild(std::make_unique<ActionNode>("SafeIdle",
                                                           [](float /*dt*/, Blackboard& bb)
                                                           {
                                                               bb.Set("requestedState",
                                                                      static_cast<int>(AIComponent::State::Idle));
                                                               return NodeStatus::Success;
                                                           }));

            auto runAway = std::make_unique<ActionNode>("RunAway",
                                                        [](float /*dt*/, Blackboard& bb)
                                                        {
                                                            bb.Set("requestedState",
                                                                   static_cast<int>(AIComponent::State::Fleeing));
                                                            return NodeStatus::Running;
                                                        });

            root->AddChild(std::move(safeSeq));
            root->AddChild(std::move(runAway));
            tree->SetRoot(std::move(root));
            tree->GetBlackboard().Set("fleeDistance", fleeDistance);
            return tree;
        }

    } // namespace FPSBehaviors

} // namespace Spark::AI
