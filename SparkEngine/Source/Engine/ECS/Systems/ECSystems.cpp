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
#include <chrono>
#include <sstream>
#include <cmath>
#include <cstddef>
#include <memory>
#include <unordered_map>
#include <unordered_set>

using namespace DirectX;
namespace Spark::ECS
{

    // ============================================================================
    // RenderSystem
    // ============================================================================

    void RenderSystem::Update(World& world, float deltaTime)
    {
        SPARK_TRACE_ENTER(Spark::LogCategory::ECS);
        SPARK_DEBUG_HOOK_SYSTEM(SystemPreUpdate, "ECS.Render", 0.0);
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
                continue;

            // Skip inactive entities — use registry.try_get to avoid a second hash lookup
            // through World::GetComponent, since we already hold the registry reference.
            auto* active = registry.try_get<ActiveComponent>(entity);
            if (active && !active->active)
                continue;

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

        std::unordered_set<const PhysicsBody*> BuildLivePhysicsBodySet(const PhysicsSystem& physics)
        {
            const auto& bodies = physics.GetBodies();
            std::unordered_set<const PhysicsBody*> live;
            live.reserve(bodies.size());
            for (const auto& body : bodies)
            {
                if (body && body->GetOwningSystem() == &physics && body->GetJoltBodyID() != 0xFFFFFFFFu)
                {
                    live.insert(body.get());
                }
            }
            return live;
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

        void MarkWorldMatrixDirtyHierarchy(entt::registry& registry, EntityID root)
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

            std::unordered_set<EntityID> visited;
            visited.reserve(rootTransform->children.size() + 1);
            visited.insert(root);
            std::vector<EntityID> stack = rootTransform->children;
            while (!stack.empty())
            {
                const EntityID child = stack.back();
                stack.pop_back();
                if (!visited.insert(child).second || !registry.valid(child))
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
                        if (visited.find(grandchild) == visited.end())
                        {
                            stack.push_back(grandchild);
                        }
                    }
                }
            }
        }
    } // namespace

    void PhysicsUpdateSystem::SyncBeforeStep(World& world)
    {
        SPARK_VALIDATE_NOT_NULL(Spark::LogCategory::Physics, m_physics);

        auto& registry = world.GetRegistry();
        auto* tracked = registry.ctx().find<AutoCreatedBodies>();
        if (!tracked)
        {
            tracked = &registry.ctx().emplace<AutoCreatedBodies>();
            registry.on_destroy<RigidBodyComponent>().connect<&OnRigidBodyDestroyed>();
        }

        const auto liveBodies = BuildLivePhysicsBodySet(*m_physics);
        auto view = world.GetEntitiesWith<Transform, RigidBodyComponent>();
        for (auto entity : view)
        {
            auto& transform = view.get<Transform>(entity);
            auto& rb = view.get<RigidBodyComponent>(entity);

            // Detect and clear handles pointing to bodies removed from PhysicsSystem
            if (rb.physicsBodyHandle)
            {
                auto* physBody = rb.physicsBodyHandle.As<PhysicsBody>();
                if (!physBody || liveBodies.find(physBody) == liveBodies.end())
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
                auto* collider = world.GetRegistry().try_get<ColliderComponent>(entity);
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
                    AutoCreatedBodies::Remove(previous);
                    previous = body;
                    rb.physicsBodyHandle = Spark::PhysicsHandle(body.get());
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
    }

    void PhysicsUpdateSystem::SyncAfterStep(World& world)
    {
        SPARK_VALIDATE_NOT_NULL(Spark::LogCategory::Physics, m_physics);

        const auto liveBodies = BuildLivePhysicsBodySet(*m_physics);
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
            if (!physBody || liveBodies.find(physBody) == liveBodies.end())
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
        SPARK_WARN_IF(Spark::LogCategory::Physics, deltaTime > 0.1f,
                      "Large deltaTime in PhysicsUpdate — possible frame spike");

        SyncBeforeStep(world);
        SyncAfterStep(world);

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
            if (deltaTime > 1e-6f)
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

    void LifecycleSystem::Update(World& world, float /*deltaTime*/)
    {
        SPARK_TRACE_ENTER(Spark::LogCategory::ECS);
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
        SPARK_WARN_IF(Spark::LogCategory::Animation, deltaTime < 0.0f, "Negative deltaTime in AnimationUpdate");
        auto view = world.GetEntitiesWith<Transform, AnimationController>();
        for (auto entity : view)
        {
            auto& anim = view.get<AnimationController>(entity);
            if (!anim.playing)
                continue;

            // Advance animation time
            anim.currentTime += deltaTime * anim.playbackSpeed;

            // Handle animation looping and completion (supports forward and reverse playbackSpeed)
            if (anim.duration > 0.0f)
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
                            anim.currentTime = 0.0f;
                    }
                    else
                    {
                        anim.currentTime = 0.0f;
                        anim.playing = false;
                    }
                }
            }

            // Compute normalized progress [0,1] for blend weights and gameplay sync
            if (anim.duration > 0.0f)
            {
                anim.normalizedTime = anim.currentTime / anim.duration;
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
        SPARK_WARN_IF(Spark::LogCategory::AI, deltaTime < 0.0f, "Negative deltaTime in AIUpdate");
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

            auto* health = world.GetRegistry().try_get<HealthComponent>(entity);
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

            // Update perception timers
            if (ai.targetEntity != entt::null)
            {
                ai.timeSinceLastSeen += deltaTime;
            }
            if (ai.state == AIComponent::State::Alert)
            {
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
            const auto* pathRigidBody = world.GetRegistry().try_get<RigidBodyComponent>(entity);
            const bool dynamicBody = pathRigidBody && pathRigidBody->type == RigidBodyComponent::Type::Dynamic;
            if (!dynamicBody && !ai.currentPath.empty() && ai.currentPathIndex < ai.currentPath.size())
            {
                const auto& target = ai.currentPath[ai.currentPathIndex];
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
                else if (distSq3D > 1e-8f)
                {
                    float dist = std::sqrt(distSq3D);
                    // Clamp step distance to remaining waypoint distance to prevent overshoot oscillation
                    float step = std::min(std::max(0.0f, ai.config.moveSpeed * deltaTime), dist);
                    float invDist = 1.0f / dist;
                    transform.position.x += dx * invDist * step;
                    transform.position.y += dy * invDist * step;
                    transform.position.z += dz * invDist * step;
                    if (xzDistSq > 1e-8f)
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
        m_activeFollowerCount = 0;

        auto view = world.GetEntitiesWith<Transform, SplineFollowerComponent>();
        for (auto entity : view)
        {
            auto& transform = view.get<Transform>(entity);
            auto& follower = view.get<SplineFollowerComponent>(entity);

            if (!follower.playing || follower.finished)
                continue;

            // Look up the referenced spline entity
            if (follower.splineEntity == entt::null)
                continue;
            auto* splineComp = world.GetRegistry().try_get<SplineComponent>(follower.splineEntity);
            if (!splineComp)
                continue;

            const SplinePath& path = splineComp->path;
            float totalLength = path.GetTotalLength();
            if (totalLength <= 0.0f)
                continue;

            // Advance distance
            float delta = follower.speed * deltaTime;
            if (follower.reverse)
                follower.currentDistance -= delta;
            else
                follower.currentDistance += delta;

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
                    follower.currentDistance = std::fmod(follower.currentDistance, totalLength);
                else if (follower.currentDistance < 0.0f)
                    follower.currentDistance = totalLength + std::fmod(follower.currentDistance, totalLength);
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
            transform.position = position;

            // Orient to path tangent
            if (follower.orientToPath)
            {
                XMFLOAT3 tangent = path.GetTangentAtDistance(follower.currentDistance);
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

            m_activeFollowerCount++;
        }
    }

    // ============================================================================
    // ParticleUpdateSystem
    // ============================================================================

    void ParticleUpdateSystem::Update(World& world, float deltaTime)
    {
        SPARK_TRACE_ENTER(Spark::LogCategory::ECS);
        m_activeEmitterCount = 0;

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
                continue;

            // Skip inactive entities — direct registry access avoids World wrapper overhead
            auto* active = world.GetRegistry().try_get<ActiveComponent>(entity);
            if (active && !active->active)
                continue;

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
        m_activeDecalCount = 0;

        auto view = world.GetEntitiesWith<Transform, DecalComponent>();
        for (auto entity : view)
        {
            auto& decal = view.get<DecalComponent>(entity);

            // Permanent decals (lifetime == 0) never expire
            if (decal.lifetime <= 0.0f)
            {
                m_activeDecalCount++;
                continue;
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
        SPARK_WARN_IF(Spark::LogCategory::ECS, deltaTime < 0.0f, "Negative deltaTime in ProjectileSystem");
        m_activeProjectileCount = 0;

        auto view = world.GetEntitiesWith<Transform, ProjectileComponent>();
        for (auto entity : view)
        {
            auto& transform = view.get<Transform>(entity);
            auto& proj = view.get<ProjectileComponent>(entity);

            // Skip hitscan — they resolve instantly on the frame they're fired
            if (proj.movementType == ProjectileComponent::MovementType::Hitscan)
                continue;

            // Advance age
            proj.age += deltaTime;

            // Integrate true world-space velocity (v = normalized(direction) * speed)
            // under gravity rather than subtracting m/s^2 directly from a unit direction
            // vector (which previously exaggerated gravity drop by a factor of `speed`).
            float dirLenSq = proj.direction.x * proj.direction.x + proj.direction.y * proj.direction.y +
                             proj.direction.z * proj.direction.z;
            float vx = 0.0f;
            float vy = 0.0f;
            float vz = 0.0f;
            if (dirLenSq > 0.0001f * 0.0001f)
            {
                float invDirLen = 1.0f / std::sqrt(dirLenSq);
                vx = proj.direction.x * invDirLen * proj.speed;
                vy = proj.direction.y * invDirLen * proj.speed;
                vz = proj.direction.z * invDirLen * proj.speed;
            }

            constexpr float kGravity = 9.81f;
            vy -= kGravity * proj.gravityScale * deltaTime;

            float velSq = vx * vx + vy * vy + vz * vz;
            if (velSq > 0.0001f * 0.0001f)
            {
                float newSpeed = std::sqrt(velSq);
                float invSpeed = 1.0f / newSpeed;
                proj.direction.x = vx * invSpeed;
                proj.direction.y = vy * invSpeed;
                proj.direction.z = vz * invSpeed;
                proj.speed = newSpeed;

                transform.position.x += vx * deltaTime;
                transform.position.y += vy * deltaTime;
                transform.position.z += vz * deltaTime;
                proj.distanceTraveled += newSpeed * deltaTime;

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
