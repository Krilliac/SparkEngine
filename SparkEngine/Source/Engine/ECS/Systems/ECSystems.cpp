/**
 * @file ECSystems.cpp
 * @brief ECS system implementations — the runtime logic that processes components each frame.
 *
 * Systems run in a fixed order defined by SystemManager registration in SparkEngine.cpp:
 *   Physics -> Animation -> AI -> Audio -> Lifecycle -> Render
 *
 * This order matters:
 * - Physics runs first so transforms reflect the latest simulation state.
 * - Animation runs after physics so procedural animation can override physics poses.
 * - AI runs after animation so behavior trees see up-to-date world state.
 * - Audio runs after AI/physics so 3D positions and Doppler are accurate.
 * - Lifecycle runs near the end so death processing sees the final frame state.
 * - Render runs last to submit draw commands with fully resolved transforms.
 */
#include "ECSystems.h"
#include "../../../Core/EngineContext.h"
#include "../../../Core/Platform.h"
#include "Graphics/GraphicsEngine.h"
#include "Physics/PhysicsSystem.h"
#include "Audio/AudioEngine.h"
#include "Engine/AI/AISystem.h"
#include "Engine/AI/BehaviorTree.h"
#include "Engine/ECS/Components/FPSComponents.h"
#include "Engine/ECS/Components/GameplayComponents.h"
#include "Engine/ECS/Components/PhysicsComponents.h"
#include "Engine/Scripting/AngelScriptEngine.h"
#include "../../../Utils/DeferredDeletion.h"
#include "Utils/Cooldown.h"
#include "Utils/DebugHookManager.h"
#include "Utils/MathUtils.h"
#include "Utils/Validate.h"
#include <algorithm>
#include <chrono>
#include <sstream>
#include <cmath>
#include <cstddef>
#include <functional>
#include <memory>
#include <unordered_map>

using namespace DirectX;
namespace Spark::ECS
{

    namespace
    {
        float SanitizeDeltaTime(float deltaTime) noexcept
        {
            return (std::isfinite(deltaTime) && deltaTime > 0.0f) ? deltaTime : 0.0f;
        }
    } // namespace

    // ============================================================================
    // RenderSystem
    // ============================================================================

    void RenderSystem::Update(World& world, float deltaTime)
    {
        SPARK_TRACE_ENTER(Spark::LogCategory::ECS);
        SPARK_DEBUG_HOOK_SYSTEM(SystemPreUpdate, "ECS.Render", 0.0);
        deltaTime = SanitizeDeltaTime(deltaTime);
        (void)deltaTime;
        auto ecsSysStart = std::chrono::high_resolution_clock::now();
        m_renderedCount = 0;
        SPARK_VALIDATE_NOT_NULL(Spark::LogCategory::Graphics, m_graphics);

        const auto& registry = world.GetRegistry();
        auto view = world.GetEntitiesWith<Transform, MeshRenderer>();
        for (auto entity : view)
        {
            auto& transform = view.get<Transform>(entity);
            auto& renderer = view.get<MeshRenderer>(entity);

            if (!renderer.visible)
            {
                continue;
            }

            // Skip inactive entities — use registry.try_get to avoid a second hash lookup
            // through World::GetComponent, since we already hold the registry reference.
            auto* active = registry.try_get<ActiveComponent>(entity);
            if (active && !active->active)
            {
                continue;
            }

            // Log visibility state changes could go here, but mesh submission
            // is per-frame work — only the rendered count is meaningful at INFO level.

            // Compute the world matrix, walking the parent hierarchy if present.
            // Cache it on the component so other systems (physics debug draw, culling)
            // can read the matrix without recomputing it.
            XMMATRIX worldMtx = transform.GetWorldMatrix(registry);
            XMStoreFloat4x4(&renderer.cachedWorldMatrix, worldMtx);
            renderer.worldMatrixDirty = false; // Signal to other systems that the cached matrix is current

            // Submit draw call to GraphicsEngine
            m_graphics->SubmitMeshForRendering(renderer.meshPath, renderer.materialPath, worldMtx,
                                               renderer.castShadows);

            m_renderedCount++;
        }

        auto ecsSysEnd = std::chrono::high_resolution_clock::now();
        double ecsMs = std::chrono::duration<double, std::milli>(ecsSysEnd - ecsSysStart).count();
        SPARK_DEBUG_HOOK_SYSTEM(SystemPostUpdate, "ECS.Render", ecsMs);
    }

    // ============================================================================
    // PhysicsUpdateSystem
    // ============================================================================

    namespace
    {
        // Only auto-created bodies belong to the registry. A borrowed component handle may name a
        // gameplay-owned body, or even a different body reusing a previously released address.
        struct AutoCreatedBodies
        {
            std::unordered_map<entt::entity, std::weak_ptr<PhysicsBody>> bodies;

            static void Remove(const std::weak_ptr<PhysicsBody>& tracked)
            {
                // ECS mutation and physics shutdown are serialized on the game thread. Both backends
                // detach surviving wrappers on removal/shutdown, even if another shared_ptr keeps one alive.
                if (auto body = tracked.lock())
                {
                    if (auto* owner = body->GetOwningSystem())
                    {
                        owner->RemoveBody(body);
                    }
                }
            }

            ~AutoCreatedBodies()
            {
                // Registry destruction need not publish per-component destroy signals.
                for (const auto& entry : bodies)
                {
                    Remove(entry.second);
                }
            }
        };

        void OnRigidBodyDestroyed(entt::registry& registry, entt::entity entity)
        {
            auto& tracked = registry.ctx().get<AutoCreatedBodies>().bodies;
            if (auto entry = tracked.extract(entity); !entry.empty())
            {
                AutoCreatedBodies::Remove(entry.mapped());
            }
        }

        XMFLOAT3 EulerDegreesToRadians(const XMFLOAT3& degrees) noexcept
        {
            return {XMConvertToRadians(degrees.x), XMConvertToRadians(degrees.y), XMConvertToRadians(degrees.z)};
        }

        XMFLOAT3 EulerRadiansToDegrees(const XMFLOAT3& radians) noexcept
        {
            return {XMConvertToDegrees(radians.x), XMConvertToDegrees(radians.y), XMConvertToDegrees(radians.z)};
        }

        bool IsFiniteFloat3(const XMFLOAT3& v) noexcept
        {
            return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
        }
    } // namespace

    void PhysicsUpdateSystem::RefreshLiveBodiesScratch()
    {
        m_liveBodiesScratch.clear();
        const auto& bodies = m_physics->GetBodies();
        if (m_liveBodiesScratch.capacity() < bodies.size())
        {
            m_liveBodiesScratch.reserve(bodies.size());
        }
        for (const auto& body : bodies)
        {
            if (body && body->GetOwningSystem() == m_physics && body->GetJoltBodyID() != 0xFFFFFFFFu)
            {
                m_liveBodiesScratch.push_back(body.get());
            }
        }
        std::sort(m_liveBodiesScratch.begin(), m_liveBodiesScratch.end(), std::less<const PhysicsBody*>{});
    }

    bool PhysicsUpdateSystem::IsLiveBody(const PhysicsBody* body) const noexcept
    {
        if (!body)
        {
            return false;
        }
        return std::binary_search(m_liveBodiesScratch.begin(), m_liveBodiesScratch.end(), body,
                                  std::less<const PhysicsBody*>{});
    }

    void PhysicsUpdateSystem::MarkWorldMatrixDirtyHierarchy(entt::registry& registry, EntityID root)
    {
        if (auto* mesh = registry.try_get<MeshRenderer>(root))
        {
            mesh->worldMatrixDirty = true;
        }

        const auto* rootTransform = registry.try_get<Transform>(root);
        if (!rootTransform || rootTransform->children.empty())
        {
            return;
        }

        constexpr size_t kSmallHierarchyLimit = 16;
        constexpr size_t kInitialTableSize = 64;

        auto hashEntity = [](EntityID id, size_t mask) noexcept -> size_t
        {
            const uint64_t raw = static_cast<uint64_t>(entt::to_integral(id));
            return static_cast<size_t>((raw * 11400714819323198485ull) >> 32) & mask;
        };

        auto beginStampedTable = [&](size_t expectedNodes)
        {
            ++m_dirtyVisitStamp;
            if (m_dirtyVisitStamp == 0u)
            {
                m_dirtyVisitStamp = 1u;
                for (auto& slot : m_dirtyVisitedTable)
                {
                    slot.stamp = 0u;
                }
            }

            size_t requiredSize = kInitialTableSize;
            while (requiredSize < expectedNodes * 2u)
            {
                requiredSize *= 2u;
            }
            if (m_dirtyVisitedTable.size() < requiredSize)
            {
                m_dirtyVisitedTable.assign(requiredSize, DirtyVisitedSlot{});
            }
        };

        auto growStampedTable = [&]()
        {
            const size_t oldSize = m_dirtyVisitedTable.size();
            const size_t newSize = (oldSize < kInitialTableSize) ? kInitialTableSize : (oldSize * 2u);
            const size_t newMask = newSize - 1u;
            std::vector<DirtyVisitedSlot> grown(newSize);
            const uint32_t activeStamp = m_dirtyVisitStamp;
            for (const auto& slot : m_dirtyVisitedTable)
            {
                if (slot.stamp != activeStamp)
                {
                    continue;
                }
                size_t idx = hashEntity(slot.entity, newMask);
                while (grown[idx].stamp == activeStamp)
                {
                    idx = (idx + 1u) & newMask;
                }
                grown[idx] = slot;
            }
            m_dirtyVisitedTable.swap(grown);
        };

        size_t tableVisitedCount = 0;
        auto tableInsert = [&](EntityID id) -> bool
        {
            if (m_dirtyVisitedTable.empty() || (tableVisitedCount + 1u) * 2u >= m_dirtyVisitedTable.size())
            {
                growStampedTable();
            }
            const size_t mask = m_dirtyVisitedTable.size() - 1u;
            const uint32_t activeStamp = m_dirtyVisitStamp;
            size_t idx = hashEntity(id, mask);
            while (m_dirtyVisitedTable[idx].stamp == activeStamp)
            {
                if (m_dirtyVisitedTable[idx].entity == id)
                {
                    return false;
                }
                idx = (idx + 1u) & mask;
            }
            m_dirtyVisitedTable[idx] = DirtyVisitedSlot{id, activeStamp};
            ++tableVisitedCount;
            return true;
        };

        auto tableContains = [&](EntityID id) -> bool
        {
            if (m_dirtyVisitedTable.empty())
            {
                return false;
            }
            const size_t mask = m_dirtyVisitedTable.size() - 1u;
            const uint32_t activeStamp = m_dirtyVisitStamp;
            size_t idx = hashEntity(id, mask);
            while (m_dirtyVisitedTable[idx].stamp == activeStamp)
            {
                if (m_dirtyVisitedTable[idx].entity == id)
                {
                    return true;
                }
                idx = (idx + 1u) & mask;
            }
            return false;
        };

        m_dirtyStackScratch.clear();
        m_dirtyVisitedScratch.clear();

        bool useStampedTable = (rootTransform->children.size() >= kSmallHierarchyLimit);
        if (useStampedTable)
        {
            beginStampedTable(rootTransform->children.size() + 1u);
            tableInsert(root);
        }
        else
        {
            m_dirtyVisitedScratch.push_back(root);
        }

        auto isVisited = [&](EntityID id) -> bool
        {
            if (useStampedTable)
            {
                return tableContains(id);
            }
            return std::find(m_dirtyVisitedScratch.begin(), m_dirtyVisitedScratch.end(), id) !=
                   m_dirtyVisitedScratch.end();
        };

        auto markVisited = [&](EntityID id) -> bool
        {
            if (useStampedTable)
            {
                return tableInsert(id);
            }
            if (std::find(m_dirtyVisitedScratch.begin(), m_dirtyVisitedScratch.end(), id) !=
                m_dirtyVisitedScratch.end())
            {
                return false;
            }
            if (m_dirtyVisitedScratch.size() >= kSmallHierarchyLimit)
            {
                beginStampedTable(m_dirtyVisitedScratch.size() + m_dirtyStackScratch.size() + 1u);
                for (const EntityID seen : m_dirtyVisitedScratch)
                {
                    tableInsert(seen);
                }
                useStampedTable = true;
                return tableInsert(id);
            }
            m_dirtyVisitedScratch.push_back(id);
            return true;
        };

        m_dirtyStackScratch.insert(m_dirtyStackScratch.end(), rootTransform->children.begin(),
                                   rootTransform->children.end());
        while (!m_dirtyStackScratch.empty())
        {
            const EntityID child = m_dirtyStackScratch.back();
            m_dirtyStackScratch.pop_back();
            if (!markVisited(child) || !registry.valid(child))
            {
                continue;
            }
            if (auto* childMesh = registry.try_get<MeshRenderer>(child))
            {
                childMesh->worldMatrixDirty = true;
            }
            if (const auto* childTransform = registry.try_get<Transform>(child))
            {
                for (const EntityID grandchild : childTransform->children)
                {
                    if (!isVisited(grandchild))
                    {
                        m_dirtyStackScratch.push_back(grandchild);
                    }
                }
            }
        }
    }

    void PhysicsUpdateSystem::SyncBeforeStep(World& world)
    {
        (void)SyncBeforeStepInternal(world);
    }

    bool PhysicsUpdateSystem::SyncBeforeStepInternal(World& world)
    {
        SPARK_VALIDATE_NOT_NULL_RET(Spark::LogCategory::Physics, m_physics, false);

        auto& registry = world.GetRegistry();
        auto* tracked = registry.ctx().find<AutoCreatedBodies>();
        if (!tracked)
        {
            tracked = &registry.ctx().emplace<AutoCreatedBodies>();
            registry.on_destroy<RigidBodyComponent>().connect<&OnRigidBodyDestroyed>();
        }

        RefreshLiveBodiesScratch();
        bool mutatedBodies = false;
        auto view = world.GetEntitiesWith<Transform, RigidBodyComponent>();
        for (auto entity : view)
        {
            auto& transform = view.get<Transform>(entity);
            auto& rb = view.get<RigidBodyComponent>(entity);

            // Detect and clear handles pointing to bodies removed from PhysicsSystem.
            // Never dereference physBody before confirming membership in m_liveBodiesScratch.
            if (rb.physicsBodyHandle)
            {
                auto* physBody = rb.physicsBodyHandle.As<PhysicsBody>();
                if (!IsLiveBody(physBody))
                {
                    rb.physicsBodyHandle = nullptr;
                    continue;
                }
            }

            // Auto-create physics body if one doesn't exist yet
            if (!rb.physicsBodyHandle)
            {
                SPARK_LOG_INFO(Spark::LogCategory::Physics,
                               "PhysicsUpdateSystem: auto-creating physics body for entity %u",
                               static_cast<uint32_t>(entity));
                PhysicsBodyDesc desc;
                desc.position = IsFiniteFloat3(transform.position) ? transform.position : XMFLOAT3{0.0f, 0.0f, 0.0f};
                // Transform stores Euler angles in degrees; PhysicsBodyDesc / Jolt sEulerAngles expects radians.
                desc.rotation = IsFiniteFloat3(transform.rotation) ? EulerDegreesToRadians(transform.rotation)
                                                                   : XMFLOAT3{0.0f, 0.0f, 0.0f};
                desc.linearVelocity =
                    IsFiniteFloat3(rb.linearVelocity) ? rb.linearVelocity : XMFLOAT3{0.0f, 0.0f, 0.0f};
                desc.angularVelocity =
                    IsFiniteFloat3(rb.angularVelocity) ? rb.angularVelocity : XMFLOAT3{0.0f, 0.0f, 0.0f};
                desc.mass = (rb.type == RigidBodyComponent::Type::Dynamic) ? rb.mass : 0.0f;
                desc.material.friction = rb.friction;
                desc.material.restitution = rb.restitution;
                desc.material.linearDamping = rb.linearDamping;
                desc.material.angularDamping = rb.angularDamping;
                desc.gravityFactor = std::isfinite(rb.gravityFactor) ? rb.gravityFactor : 1.0f;
                desc.motionQuality = (rb.motionQuality == RigidBodyComponent::MotionQuality::LinearCast)
                                         ? MotionQuality::LinearCast
                                         : MotionQuality::Discrete;
                desc.isTrigger = rb.isTrigger;
                desc.isKinematic = (rb.type == RigidBodyComponent::Type::Kinematic);
                desc.entityId = static_cast<uint32_t>(entity);

                switch (rb.type)
                {
                case RigidBodyComponent::Type::Static:
                    desc.type = PhysicsBodyType::Static;
                    break;
                case RigidBodyComponent::Type::Kinematic:
                    desc.type = PhysicsBodyType::Kinematic;
                    break;
                case RigidBodyComponent::Type::Dynamic:
                default:
                    desc.type = PhysicsBodyType::Dynamic;
                    break;
                }

                // Use ColliderComponent shape if present, otherwise default box
                auto* collider = registry.try_get<ColliderComponent>(entity);
                if (collider)
                {
                    desc.shape.localOffset = collider->offset;
                    switch (collider->shape)
                    {
                    case ColliderComponent::Shape::Sphere:
                        desc.shape.type = CollisionShapeType::Sphere;
                        desc.shape.radius = collider->radius;
                        break;
                    case ColliderComponent::Shape::Capsule:
                        desc.shape.type = CollisionShapeType::Capsule;
                        desc.shape.radius = collider->radius;
                        desc.shape.height = collider->height;
                        break;
                    case ColliderComponent::Shape::Box:
                    default:
                        desc.shape.type = CollisionShapeType::Box;
                        desc.shape.dimensions = collider->halfExtents;
                        break;
                    }
                }
                else
                {
                    desc.shape.type = CollisionShapeType::Box;
                    desc.shape.dimensions = {0.5f, 0.5f, 0.5f};
                }

                auto body = m_physics->CreateBody(desc);
                if (body)
                {
                    // A component can be reset in place without an on_destroy notification.
                    auto& previous = tracked->bodies[entity];
                    const PhysicsBody* removedPrevPtr = nullptr;
                    if (auto prevLocked = previous.lock())
                    {
                        removedPrevPtr = prevLocked.get();
                    }
                    AutoCreatedBodies::Remove(previous);
                    if (removedPrevPtr != nullptr)
                    {
                        auto it = std::lower_bound(m_liveBodiesScratch.begin(), m_liveBodiesScratch.end(),
                                                   removedPrevPtr, std::less<const PhysicsBody*>{});
                        if (it != m_liveBodiesScratch.end() && *it == removedPrevPtr)
                        {
                            m_liveBodiesScratch.erase(it);
                        }
                    }
                    previous = body;
                    rb.physicsBodyHandle = Spark::PhysicsHandle(body.get());
                    mutatedBodies = true;
                }
                continue;
            }

            if (rb.type == RigidBodyComponent::Type::Kinematic)
            {
                if (auto* physBody = rb.physicsBodyHandle.As<PhysicsBody>())
                {
                    // Kinematic bodies are authority-owned by game code:
                    // push the ECS Transform (Euler degrees) into the physics engine (Euler radians)
                    // before stepping so collisions with dynamic bodies use the current frame target.
                    if (IsFiniteFloat3(transform.position))
                    {
                        physBody->SetPosition(transform.position);
                    }
                    if (IsFiniteFloat3(transform.rotation))
                    {
                        physBody->SetRotation(EulerDegreesToRadians(transform.rotation));
                    }
                }
            }
        }
        return mutatedBodies;
    }

    void PhysicsUpdateSystem::SyncAfterStep(World& world)
    {
        SyncAfterStepInternal(world, true);
    }

    void PhysicsUpdateSystem::SyncAfterStepInternal(World& world, bool refreshLiveBodies)
    {
        SPARK_VALIDATE_NOT_NULL(Spark::LogCategory::Physics, m_physics);

        if (refreshLiveBodies)
        {
            RefreshLiveBodiesScratch();
        }
        auto& registry = world.GetRegistry();
        auto view = world.GetEntitiesWith<Transform, RigidBodyComponent>();
        for (auto entity : view)
        {
            auto& rb = view.get<RigidBodyComponent>(entity);
            if (!rb.physicsBodyHandle)
            {
                continue;
            }

            auto* physBody = rb.physicsBodyHandle.As<PhysicsBody>();
            if (!IsLiveBody(physBody))
            {
                rb.physicsBodyHandle = nullptr;
                continue;
            }

            if (rb.type != RigidBodyComponent::Type::Dynamic)
            {
                continue;
            }

            auto& transform = view.get<Transform>(entity);
            // Dynamic bodies are authority-owned by the physics engine:
            // read the simulated position and Euler-radian rotation back into the ECS Transform (Euler degrees).
            const XMFLOAT3 simulatedPosition = physBody->GetPosition();
            const XMFLOAT3 simulatedRotationDeg = EulerRadiansToDegrees(physBody->GetRotation());

            bool poseUpdated = false;
            if (IsFiniteFloat3(simulatedPosition) &&
                (transform.position.x != simulatedPosition.x || transform.position.y != simulatedPosition.y ||
                 transform.position.z != simulatedPosition.z))
            {
                transform.position = simulatedPosition;
                poseUpdated = true;
            }
            if (IsFiniteFloat3(simulatedRotationDeg) &&
                (transform.rotation.x != simulatedRotationDeg.x || transform.rotation.y != simulatedRotationDeg.y ||
                 transform.rotation.z != simulatedRotationDeg.z))
            {
                transform.rotation = simulatedRotationDeg;
                poseUpdated = true;
            }

            if (poseUpdated)
            {
                MarkWorldMatrixDirtyHierarchy(registry, entity);
            }

            // Cache velocity so gameplay code (damage, knockback) can read it
            // without querying the physics engine directly.
            rb.linearVelocity = physBody->GetLinearVelocity();
            rb.angularVelocity = physBody->GetAngularVelocity();
        }
    }

    void PhysicsUpdateSystem::Update(World& world, float deltaTime)
    {
        SPARK_TRACE_ENTER(Spark::LogCategory::Physics);
        SPARK_DEBUG_HOOK_SYSTEM(SystemPreUpdate, "ECS.Physics", 0.0);
        SPARK_VALIDATE_NOT_NULL(Spark::LogCategory::Physics, m_physics);
        SPARK_WARN_IF(Spark::LogCategory::Physics, !std::isfinite(deltaTime) || deltaTime < 0.0f,
                      "Invalid or negative deltaTime in PhysicsUpdate");
        deltaTime = SanitizeDeltaTime(deltaTime);
        SPARK_WARN_IF(Spark::LogCategory::Physics, deltaTime > 0.1f,
                      "Large deltaTime in PhysicsUpdate — possible frame spike");

        const bool mutatedBodies = SyncBeforeStepInternal(world);
        SyncAfterStepInternal(world, mutatedBodies);

        SPARK_DEBUG_HOOK_SYSTEM(SystemPostUpdate, "ECS.Physics", 0.0);
    }

    // ============================================================================
    // AudioUpdateSystem
    // ============================================================================

    void AudioUpdateSystem::Update(World& world, float deltaTime)
    {
        SPARK_TRACE_ENTER(Spark::LogCategory::Audio);
        SPARK_DEBUG_HOOK_SYSTEM(SystemPreUpdate, "ECS.Audio", 0.0);
        SPARK_VALIDATE_NOT_NULL(Spark::LogCategory::Audio, m_audio);
        SPARK_WARN_IF(Spark::LogCategory::Audio, !std::isfinite(deltaTime) || deltaTime < 0.0f,
                      "Invalid or negative deltaTime in AudioUpdate");
        deltaTime = SanitizeDeltaTime(deltaTime);

        const auto& registry = world.GetRegistry();
        auto view = world.GetEntitiesWith<Transform, AudioSourceComponent>();
        for (auto entity : view)
        {
            auto& transform = view.get<Transform>(entity);
            auto& audio = view.get<AudioSourceComponent>(entity);

            // Resolve world-space position so child audio emitters parented to moving
            // vehicles, weapons, or bones spatialize at their true world coordinates.
            XMFLOAT3 worldPos = transform.position;
            if (transform.parent != entt::null)
            {
                XMMATRIX worldMtx = transform.GetWorldMatrix(registry);
                XMStoreFloat3(&worldPos, worldMtx.r[3]);
            }

            // Drop a handle whose pooled slot has been recycled for someone else.
            // The bound generation is kept: it records that this component has
            // already played once, so playOnAwake does not restart a finished cue.
            auto* source = audio.audioSourceHandle.As<AudioSource>();
            if (audio.audioSourceHandle && !m_audio->IsSourceLive(source, audio.audioSourceGeneration))
            {
                audio.audioSourceHandle = nullptr;
                audio.isPlaying = false;
                source = nullptr;
            }

            // Bind an authored component to a live source exactly once (a pooled
            // source's Generation is >= 1 after its first acquire, so 0 means
            // "never bound").
            if (!audio.audioSourceHandle && audio.audioSourceGeneration == 0 && audio.playOnAwake &&
                !audio.soundName.empty())
            {
                source = audio.is3D
                             ? m_audio->PlaySound3D(audio.soundName, worldPos, audio.volume, audio.pitch, audio.loop)
                             : m_audio->PlaySound(audio.soundName, audio.volume, audio.pitch, audio.loop);
                if (source)
                {
                    if (audio.is3D)
                    {
                        source->MinDistance = audio.minDistance;
                        source->MaxDistance = audio.maxDistance;
                    }
                    audio.audioSourceHandle = Spark::AudioHandle(source);
                    audio.audioSourceGeneration = source->Generation;
                    audio.isPlaying = true;
                    audio.previousPosition = worldPos;
                }
            }

            if (!audio.is3D || !source)
                continue;

            // XAudio2 uses source velocity relative to the listener to compute
            // Doppler frequency shift. We derive velocity from the position delta
            // rather than reading physics velocity, because non-physics entities
            // (e.g. scripted movers) also need accurate Doppler.
            //
            // Guard against spurious spikes: on the entity's first update the stored
            // previousPosition is still its default {0,0,0}, so an entity spawned away
            // from the origin would yield velocity = position/dt (e.g. 6250 m/s), and a
            // teleport (AI/spline systems snapping the transform) produces the same
            // artifact. Any derived speed beyond the speed of sound is physically
            // implausible for a Doppler source and drives X3DAudio into degenerate
            // pitch shifts, so we treat it as a discontinuity and leave Velocity zero.
            if (deltaTime > 1e-6f && IsFiniteFloat3(worldPos) && IsFiniteFloat3(audio.previousPosition))
            {
                const float vx = (worldPos.x - audio.previousPosition.x) / deltaTime;
                const float vy = (worldPos.y - audio.previousPosition.y) / deltaTime;
                const float vz = (worldPos.z - audio.previousPosition.z) / deltaTime;

                // Speed of sound (~343 m/s at 20 C). Beyond this, X3DAudio Doppler is
                // undefined, so a jump this large is a first-frame/teleport discontinuity.
                constexpr float kMaxDopplerSpeed = 343.0f;
                if (vx * vx + vy * vy + vz * vz <= kMaxDopplerSpeed * kMaxDopplerSpeed)
                {
                    source->Velocity.x = vx;
                    source->Velocity.y = vy;
                    source->Velocity.z = vz;
                }
                else
                {
                    source->Velocity.x = 0.0f;
                    source->Velocity.y = 0.0f;
                    source->Velocity.z = 0.0f;
                }
            }

            // Update 3D position and store for next frame's velocity derivation
            source->Position = worldPos;
            audio.previousPosition = worldPos;
        }

        DrainScriptAudioCues(world);
        SPARK_DEBUG_HOOK_SYSTEM(SystemPostUpdate, "ECS.Audio", 0.0);
    }

    void AudioUpdateSystem::DrainScriptAudioCues(World& world)
    {
        auto view = world.GetEntitiesWith<ScriptAudioCues>();
        for (auto entity : view)
        {
            auto& cues = view.get<ScriptAudioCues>(entity);
            if (cues.pending.empty())
            {
                continue;
            }

            // An authored AudioSourceComponent supplies the entity's mix and rolloff; otherwise play at unity.
            const AudioSourceComponent* authored = world.GetRegistry().try_get<AudioSourceComponent>(entity);
            const float volume = authored ? authored->volume : 1.0f;
            const float pitch = authored ? authored->pitch : 1.0f;

            for (const auto& cue : cues.pending)
            {
                // Check the name first: AudioEngine logs a console error for every unknown-sound request.
                AudioSource* source = nullptr;
                if (m_audio->GetSound(cue.soundName))
                {
                    source = cue.positional ? m_audio->PlaySound3D(cue.soundName, cue.position, volume, pitch, false)
                                            : m_audio->PlaySound(cue.soundName, volume, pitch, false);
                }
                if (!source)
                {
                    // Unknown sound, no audio device, or no free voice: the request is counted, never retried.
                    ++cues.dropped;
                    SPARK_LOG_ONCE(Spark::LogLevel::Warn, Spark::LogCategory::Audio,
                                   "AudioUpdateSystem: script sound '%s' on entity %u could not be played "
                                   "(not loaded, no audio device, or no free voice).",
                                   cue.soundName.c_str(), static_cast<uint32_t>(entity));
                    continue;
                }
                if (cue.positional && authored)
                {
                    source->MinDistance = authored->minDistance;
                    source->MaxDistance = authored->maxDistance;
                }
                ++cues.played;
            }
            cues.pending.clear();
        }
    }

    // ============================================================================
    // LifecycleSystem
    // ============================================================================

    void LifecycleSystem::Update(World& world, float deltaTime)
    {
        SPARK_TRACE_ENTER(Spark::LogCategory::ECS);
        deltaTime = SanitizeDeltaTime(deltaTime);
        (void)deltaTime;
        // Only the latch lives here: the gameplay system that dealt the lethal damage owns the
        // death response and the EntityKilledEvent (see the class documentation).
        std::size_t newDeaths = 0;
        auto healthView = world.GetEntitiesWith<HealthComponent>();
        for (auto entity : healthView)
        {
            auto& health = healthView.get<HealthComponent>(entity);
            if (health.isDead && !health.deathProcessed)
            {
                health.deathProcessed = true;
                ++newDeaths;
            }
        }

        if (newDeaths > 0)
        {
            SPARK_LOG_INFO(Spark::LogCategory::ECS, "LifecycleSystem: %zu entities died this frame", newDeaths);
        }
    }

    // ============================================================================
    // ScriptRuntimeSystem
    // ============================================================================

    void ScriptRuntimeSystem::Update(World& world, float deltaTime)
    {
        SPARK_WARN_IF(Spark::LogCategory::ECS, !std::isfinite(deltaTime) || deltaTime < 0.0f,
                      "Invalid or negative deltaTime in ScriptRuntimeSystem");
        deltaTime = SanitizeDeltaTime(deltaTime);
        if (m_scriptEngine == nullptr)
        {
            return;
        }

        AngelScriptEngine::BindWorld(&world);
        m_scriptEngine->PruneInvalidScripts(world);
        auto view = world.GetEntitiesWith<Script>();
        m_entities.clear();
        for (const EntityID entity : view)
        {
            m_entities.push_back(entity);
        }

        for (const EntityID entity : m_entities)
        {
            if (!world.GetRegistry().valid(entity))
            {
                continue;
            }

            Script* script = world.GetRegistry().try_get<Script>(entity);
            if (script == nullptr || !script->enabled)
            {
                continue;
            }

            const uint64_t generation = m_scriptEngine->GetScriptGeneration(entity);
            if (generation == 0)
            {
                continue;
            }
            // The VM's per-instance flag is the truth (it survives hot reload); the
            // component mirrors it for code that reads the ECS.
            script->started = m_scriptEngine->IsScriptStarted(entity);
            if (!script->started)
            {
                // Latch before calling user code. Start can publish an event that
                // destroys/replaces the component or attaches another instance.
                script->started = true;
                m_scriptEngine->CallStart(entity);
                if (!world.GetRegistry().valid(entity) || m_scriptEngine->GetScriptGeneration(entity) != generation)
                {
                    continue;
                }
                script = world.GetRegistry().try_get<Script>(entity);
                if (script == nullptr)
                {
                    continue;
                }
            }

            if (script->enabled)
            {
                m_scriptEngine->CallUpdate(entity, deltaTime);
            }
        }
    }

    // ============================================================================
    // AnimationUpdateSystem
    // ============================================================================

    void AnimationUpdateSystem::Update(World& world, float deltaTime)
    {
        SPARK_TRACE_ENTER(Spark::LogCategory::Animation);
        SPARK_DEBUG_HOOK_SYSTEM(SystemPreUpdate, "ECS.Animation", 0.0);
        SPARK_WARN_IF(Spark::LogCategory::Animation, !std::isfinite(deltaTime) || deltaTime < 0.0f,
                      "Invalid or negative deltaTime in AnimationUpdate");
        deltaTime = SanitizeDeltaTime(deltaTime);

        auto view = world.GetEntitiesWith<Transform, AnimationController>();
        for (auto entity : view)
        {
            auto& anim = view.get<AnimationController>(entity);
            if (!anim.playing)
            {
                continue;
            }

            if (!std::isfinite(anim.currentTime))
            {
                anim.currentTime = 0.0f;
            }

            // Advance animation time only when playbackSpeed is finite
            if (std::isfinite(anim.playbackSpeed))
            {
                const float nextTime = anim.currentTime + deltaTime * anim.playbackSpeed;
                if (std::isfinite(nextTime))
                {
                    anim.currentTime = nextTime;
                }
            }

            // Handle animation looping and completion (supports forward and reverse playbackSpeed)
            if (std::isfinite(anim.duration) && anim.duration > 0.0f)
            {
                if (anim.currentTime >= anim.duration)
                {
                    if (anim.loop)
                    {
                        anim.currentTime = std::fmod(anim.currentTime, anim.duration);
                    }
                    else
                    {
                        anim.currentTime = anim.duration;
                        anim.playing = false;
                        SPARK_LOG_DEBUG(Spark::LogCategory::Animation,
                                        "AnimationUpdateSystem: animation completed for entity %u",
                                        static_cast<uint32_t>(entity));
                    }
                }
                else if (anim.currentTime < 0.0f)
                {
                    if (anim.loop)
                    {
                        anim.currentTime = anim.duration + std::fmod(anim.currentTime, anim.duration);
                        if (anim.currentTime >= anim.duration)
                        {
                            anim.currentTime = 0.0f;
                        }
                    }
                    else
                    {
                        anim.currentTime = 0.0f;
                        anim.playing = false;
                    }
                }

                // Compute normalized progress [0,1] for blend weights and gameplay sync
                anim.normalizedTime = anim.currentTime / anim.duration;
            }
            else if (!std::isfinite(anim.normalizedTime))
            {
                anim.normalizedTime = 0.0f;
            }
        }
        SPARK_DEBUG_HOOK_SYSTEM(SystemPostUpdate, "ECS.Animation", 0.0);
    }

    // ============================================================================
    // AIUpdateSystem
    // ============================================================================

    void AIUpdateSystem::Update(World& world, float deltaTime)
    {
        SPARK_TRACE_ENTER(Spark::LogCategory::AI);
        SPARK_DEBUG_HOOK_SYSTEM(SystemPreUpdate, "ECS.AI", 0.0);
        SPARK_WARN_IF(Spark::LogCategory::AI, !std::isfinite(deltaTime) || deltaTime < 0.0f,
                      "Invalid or negative deltaTime in AIUpdate");
        deltaTime = SanitizeDeltaTime(deltaTime);

        auto& registry = world.GetRegistry();
        auto view = world.GetEntitiesWith<Transform, AIComponent>();
        for (auto entity : view)
        {
            auto& transform = view.get<Transform>(entity);
            auto& ai = view.get<AIComponent>(entity);

            // Skip dead agents — check both explicit Dead state and HealthComponent::isDead
            if (ai.state == AIComponent::State::Dead)
            {
                continue;
            }

            auto* health = registry.try_get<HealthComponent>(entity);
            if (health && health->isDead)
            {
                SPARK_LOG_INFO(Spark::LogCategory::AI, "AIUpdateSystem: entity %u transitioned to Dead state",
                               static_cast<uint32_t>(entity));
                ai.state = AIComponent::State::Dead;
                continue;
            }

            // Advance cooldown timers
            ai.attackCooldown.Update(deltaTime);
            ai.perceptionCooldown.Update(deltaTime);

            // Lazily instantiate behaviorTreeName via registered AISystem when handle is empty (AU-HIGH-16)
            if (!ai.behaviorTreeHandle && !ai.behaviorTreeName.empty())
            {
                if (auto* ctx = EngineContext::Get())
                {
                    if (auto* aiSys = ctx->GetAI())
                    {
                        if (auto* instance = aiSys->CreateBehaviorInstance(ai.behaviorTreeName))
                        {
                            ai.behaviorTreeHandle = Spark::BehaviorTreeHandle(static_cast<void*>(instance));
                        }
                    }
                }
            }

            // Tick behavior tree if one is assigned
            if (ai.behaviorTreeHandle)
            {
                if (auto* bt = ai.behaviorTreeHandle.As<Spark::AI::BehaviorTree>())
                {
                    bt->Tick(deltaTime);
                }
            }

            // Update perception timers and prune destroyed target references
            if (ai.targetEntity != entt::null)
            {
                if (!registry.valid(ai.targetEntity))
                {
                    ai.targetEntity = entt::null;
                }
                else
                {
                    if (!std::isfinite(ai.timeSinceLastSeen))
                    {
                        ai.timeSinceLastSeen = 0.0f;
                    }
                    ai.timeSinceLastSeen += deltaTime;
                }
            }
            if (ai.state == AIComponent::State::Alert)
            {
                if (!std::isfinite(ai.alertTimer))
                {
                    ai.alertTimer = 0.0f;
                }
                ai.alertTimer += deltaTime;
            }

            // Path following.
            // Direct Transform writes are only valid for agents that are NOT backed by a
            // Dynamic rigid body. A Dynamic body is authority-owned by the physics engine:
            // PhysicsUpdateSystem overwrites its Transform from the simulation every frame,
            // and Physics runs before AI in the frame order, so a Transform write here would
            // be immediately stomped next frame and the two systems would fight (stutter / no
            // movement). Kinematic and bodyless agents are safe — for a Kinematic body
            // PhysicsUpdateSystem reads the Transform *into* the body, and AI runs after it.
            const auto* pathRigidBody = registry.try_get<RigidBodyComponent>(entity);
            const bool dynamicBody = pathRigidBody && pathRigidBody->type == RigidBodyComponent::Type::Dynamic;
            if (!dynamicBody && !ai.currentPath.empty() && ai.currentPathIndex < ai.currentPath.size())
            {
                const auto& target = ai.currentPath[ai.currentPathIndex];
                if (!IsFiniteFloat3(target) || !IsFiniteFloat3(transform.position))
                {
                    continue;
                }
                float dx = target.x - transform.position.x;
                float dy = target.y - transform.position.y;
                float dz = target.z - transform.position.z;
                float xzDistSq = dx * dx + dz * dz;
                float distSq3D = xzDistSq + dy * dy;

                // 0.25 = 0.5m squared; waypoint is "reached" when agent is within 0.5m.
                if (xzDistSq < 0.25f && std::abs(dy) < 0.5f)
                {
                    ai.currentPathIndex++;
                    if (ai.currentPathIndex >= ai.currentPath.size())
                    {
                        ai.currentPath.clear();
                        ai.currentPathIndex = 0;
                    }
                }
                else if (std::isfinite(distSq3D) && distSq3D > 1e-8f)
                {
                    float dist = std::sqrt(distSq3D);
                    float moveSpeed =
                        (std::isfinite(ai.config.moveSpeed) && ai.config.moveSpeed > 0.0f) ? ai.config.moveSpeed : 0.0f;
                    // Clamp step distance to remaining waypoint distance to prevent overshoot oscillation
                    float step = std::min(moveSpeed * deltaTime, dist);
                    float invDist = 1.0f / dist;
                    transform.position.x += dx * invDist * step;
                    transform.position.y += dy * invDist * step;
                    transform.position.z += dz * invDist * step;
                    if (xzDistSq > 1e-8f && step > 0.0f)
                    {
                        transform.rotation.y = std::atan2(dx, dz) * MathUtils::RAD_TO_DEG;
                    }
                }
            }
        }
        SPARK_DEBUG_HOOK_SYSTEM(SystemPostUpdate, "ECS.AI", 0.0);
    }

    // ============================================================================
    // SplineFollowerSystem
    // ============================================================================

    void SplineFollowerSystem::Update(World& world, float deltaTime)
    {
        SPARK_TRACE_ENTER(Spark::LogCategory::ECS);
        SPARK_WARN_IF(Spark::LogCategory::ECS, !std::isfinite(deltaTime) || deltaTime < 0.0f,
                      "Invalid or negative deltaTime in SplineFollowerSystem");
        deltaTime = SanitizeDeltaTime(deltaTime);
        m_activeFollowerCount = 0;

        auto& registry = world.GetRegistry();
        auto view = world.GetEntitiesWith<Transform, SplineFollowerComponent>();
        for (auto entity : view)
        {
            auto& transform = view.get<Transform>(entity);
            auto& follower = view.get<SplineFollowerComponent>(entity);

            if (!follower.playing || follower.finished)
            {
                continue;
            }

            // Look up the referenced spline entity (validate before try_get to prevent EnTT assert/UB)
            if (follower.splineEntity == entt::null)
            {
                continue;
            }
            if (!registry.valid(follower.splineEntity))
            {
                follower.splineEntity = entt::null;
                continue;
            }
            auto* splineComp = registry.try_get<SplineComponent>(follower.splineEntity);
            if (!splineComp)
            {
                continue;
            }

            const SplinePath& path = splineComp->path;
            float totalLength = path.GetTotalLength();
            if (!std::isfinite(totalLength) || totalLength <= 0.0f)
            {
                continue;
            }

            if (!std::isfinite(follower.currentDistance))
            {
                follower.currentDistance = 0.0f;
            }

            // Advance distance only when speed and product are finite
            if (std::isfinite(follower.speed))
            {
                const float delta = follower.speed * deltaTime;
                if (std::isfinite(delta))
                {
                    const float nextDistance =
                        follower.reverse ? (follower.currentDistance - delta) : (follower.currentDistance + delta);
                    if (std::isfinite(nextDistance))
                    {
                        follower.currentDistance = nextDistance;
                    }
                }
            }

            // Handle loop modes
            switch (follower.loopMode)
            {
            case SplineLoopMode::Once:
                if (follower.currentDistance >= totalLength)
                {
                    follower.currentDistance = totalLength;
                    follower.finished = true;
                }
                else if (follower.currentDistance < 0.0f)
                {
                    follower.currentDistance = 0.0f;
                    follower.finished = true;
                }
                break;

            case SplineLoopMode::Loop:
                if (follower.currentDistance >= totalLength)
                {
                    follower.currentDistance = std::fmod(follower.currentDistance, totalLength);
                }
                else if (follower.currentDistance < 0.0f)
                {
                    follower.currentDistance = totalLength + std::fmod(follower.currentDistance, totalLength);
                    if (follower.currentDistance >= totalLength)
                    {
                        follower.currentDistance = 0.0f;
                    }
                }
                break;

            case SplineLoopMode::PingPong:
                if (follower.currentDistance >= totalLength)
                {
                    follower.currentDistance = totalLength;
                    follower.reverse = true;
                }
                else if (follower.currentDistance <= 0.0f)
                {
                    follower.currentDistance = 0.0f;
                    follower.reverse = false;
                }
                break;
            }

            // Evaluate position
            XMFLOAT3 position = path.GetPointAtDistance(follower.currentDistance);
            if (IsFiniteFloat3(position))
            {
                transform.position = position;
            }

            // Orient to path tangent
            if (follower.orientToPath)
            {
                XMFLOAT3 tangent = path.GetTangentAtDistance(follower.currentDistance);
                if (IsFiniteFloat3(tangent))
                {
                    float xzLenSq = tangent.x * tangent.x + tangent.z * tangent.z;
                    float tangentLenSq = xzLenSq + tangent.y * tangent.y;
                    if (tangentLenSq > 0.0001f * 0.0001f)
                    {
                        float xzLen = std::sqrt(xzLenSq);
                        float yaw = std::atan2(tangent.x, tangent.z) * MathUtils::RAD_TO_DEG;
                        float pitch = std::atan2(-tangent.y, xzLen) * MathUtils::RAD_TO_DEG;
                        transform.rotation.x = pitch;
                        transform.rotation.y = yaw;
                    }
                }
            }

            m_activeFollowerCount++;
        }
    }

    // ============================================================================
    // ParticleUpdateSystem
    // ============================================================================

    void ParticleUpdateSystem::Update(World& world, float deltaTime)
    {
        SPARK_TRACE_ENTER(Spark::LogCategory::ECS);
        deltaTime = SanitizeDeltaTime(deltaTime);
        (void)deltaTime;
        m_activeEmitterCount = 0;

        const auto& registry = world.GetRegistry();
        auto view = world.GetEntitiesWith<Transform, ParticleEmitterComponent>();
        for (auto entity : view)
        {
            auto& emitter = view.get<ParticleEmitterComponent>(entity);

            // Auto-play on first frame
            if (emitter.autoPlay && !emitter.isPlaying)
            {
                emitter.isPlaying = true;
            }

            if (!emitter.isPlaying)
            {
                continue;
            }

            // Skip inactive entities — direct registry access avoids World wrapper overhead
            auto* active = registry.try_get<ActiveComponent>(entity);
            if (active && !active->active)
            {
                continue;
            }

            m_activeEmitterCount++;

            // Particle count is managed by the underlying particle system via
            // the emitter handle. Here we track active emitters for profiling.
        }
    }

    // ============================================================================
    // DecalSystem
    // ============================================================================

    void DecalSystem::Update(World& world, float deltaTime)
    {
        SPARK_TRACE_ENTER(Spark::LogCategory::ECS);
        SPARK_WARN_IF(Spark::LogCategory::ECS, !std::isfinite(deltaTime) || deltaTime < 0.0f,
                      "Invalid or negative deltaTime in DecalSystem");
        deltaTime = SanitizeDeltaTime(deltaTime);
        m_activeDecalCount = 0;

        auto view = world.GetEntitiesWith<Transform, DecalComponent>();
        for (auto entity : view)
        {
            auto& decal = view.get<DecalComponent>(entity);

            // Permanent decals (lifetime <= 0) never expire
            if (!std::isfinite(decal.lifetime) || decal.lifetime <= 0.0f)
            {
                m_activeDecalCount++;
                continue;
            }

            if (!std::isfinite(decal.remainingLifetime))
            {
                decal.remainingLifetime = 0.0f;
            }

            // Count down remaining lifetime
            decal.remainingLifetime -= deltaTime;

            if (decal.remainingLifetime <= 0.0f)
            {
                decal.remainingLifetime = 0.0f;
                m_expiredDecals.MarkForDeletion(entity);
            }
            else
            {
                m_activeDecalCount++;
            }
        }

        // Fire expired callbacks (persistent queue avoids per-frame allocation)
        if (m_onExpired)
        {
            m_expiredDecals.Flush([&](entt::entity& e) { m_onExpired(e); });
        }
        else
        {
            m_expiredDecals.FlushAll();
        }
    }

    // ============================================================================
    // ProjectileSystem
    // ============================================================================

    void ProjectileSystem::Update(World& world, float deltaTime)
    {
        SPARK_TRACE_ENTER(Spark::LogCategory::ECS);
        SPARK_WARN_IF(Spark::LogCategory::ECS, !std::isfinite(deltaTime) || deltaTime < 0.0f,
                      "Invalid or negative deltaTime in ProjectileSystem");
        deltaTime = SanitizeDeltaTime(deltaTime);
        m_activeProjectileCount = 0;

        auto view = world.GetEntitiesWith<Transform, ProjectileComponent>();
        for (auto entity : view)
        {
            auto& transform = view.get<Transform>(entity);
            auto& proj = view.get<ProjectileComponent>(entity);

            // Skip hitscan — they resolve instantly on the frame they're fired
            if (proj.movementType == ProjectileComponent::MovementType::Hitscan)
            {
                continue;
            }

            if (!std::isfinite(proj.age))
            {
                proj.age = 0.0f;
            }
            if (!std::isfinite(proj.distanceTraveled))
            {
                proj.distanceTraveled = 0.0f;
            }

            // Advance age
            proj.age += deltaTime;

            // Integrate true world-space velocity (v = normalized(direction) * speed)
            // under gravity rather than subtracting m/s^2 directly from a unit direction
            // vector (which previously exaggerated gravity drop by a factor of `speed`).
            const float safeSpeed = (std::isfinite(proj.speed) && proj.speed >= 0.0f) ? proj.speed : 0.0f;
            const float safeGravityScale = std::isfinite(proj.gravityScale) ? proj.gravityScale : 0.0f;
            float vx = 0.0f;
            float vy = 0.0f;
            float vz = 0.0f;
            if (IsFiniteFloat3(proj.direction) && safeSpeed > 0.0f)
            {
                float dirLenSq = proj.direction.x * proj.direction.x + proj.direction.y * proj.direction.y +
                                 proj.direction.z * proj.direction.z;
                if (std::isfinite(dirLenSq) && dirLenSq > 0.0001f * 0.0001f)
                {
                    float invDirLen = 1.0f / std::sqrt(dirLenSq);
                    vx = proj.direction.x * invDirLen * safeSpeed;
                    vy = proj.direction.y * invDirLen * safeSpeed;
                    vz = proj.direction.z * invDirLen * safeSpeed;
                }
            }

            constexpr float kGravity = 9.81f;
            vy -= kGravity * safeGravityScale * deltaTime;

            float velSq = vx * vx + vy * vy + vz * vz;
            if (std::isfinite(velSq) && velSq > 0.0001f * 0.0001f)
            {
                float newSpeed = std::sqrt(velSq);
                float invSpeed = 1.0f / newSpeed;
                proj.direction.x = vx * invSpeed;
                proj.direction.y = vy * invSpeed;
                proj.direction.z = vz * invSpeed;
                proj.speed = newSpeed;

                if (deltaTime > 0.0f)
                {
                    transform.position.x += vx * deltaTime;
                    transform.position.y += vy * deltaTime;
                    transform.position.z += vz * deltaTime;
                    proj.distanceTraveled += newSpeed * deltaTime;
                }

                float xzLenSq = proj.direction.x * proj.direction.x + proj.direction.z * proj.direction.z;
                float xzLen = std::sqrt(xzLenSq);
                transform.rotation.y = std::atan2(proj.direction.x, proj.direction.z) * MathUtils::RAD_TO_DEG;
                transform.rotation.x = std::atan2(-proj.direction.y, xzLen) * MathUtils::RAD_TO_DEG;
            }

            // Check expiration
            if (proj.IsExpired())
            {
                m_expiredProjectiles.MarkForDeletion(entity);
            }
            else
            {
                m_activeProjectileCount++;
            }
        }

        // Fire expired callbacks (persistent queue avoids per-frame allocation)
        if (m_onExpired)
        {
            m_expiredProjectiles.Flush([&](entt::entity& e) { m_onExpired(e); });
        }
        else
        {
            m_expiredProjectiles.FlushAll();
        }
    }

    // ============================================================================
    // AbilityUpdateSystem
    // ============================================================================

    void AbilityUpdateSystem::Update(World& world, float deltaTime)
    {
        SPARK_WARN_IF(Spark::LogCategory::ECS, !std::isfinite(deltaTime) || deltaTime < 0.0f,
                      "Invalid or negative deltaTime in AbilityUpdateSystem");
        deltaTime = SanitizeDeltaTime(deltaTime);
        m_activeCount = 0;

        auto view = world.GetRegistry().view<AbilityComponent>();
        for (auto entity : view)
        {
            auto& ability = view.get<AbilityComponent>(entity);
            ability.Update(deltaTime);
            ++m_activeCount;
        }
    }

    // ============================================================================
    // SystemManager Console Integration
    // ============================================================================

    std::string SystemManager::Console_ListSystems() const
    {
        std::ostringstream ss;
        ss << "=== ECS Systems (" << m_systems.size() << ") ===\n";
        for (const auto& system : m_systems)
        {
            ss << "  " << system->GetName() << " [" << (system->IsEnabled() ? "ENABLED" : "DISABLED") << "]\n";
        }
        return ss.str();
    }

} // namespace Spark::ECS
