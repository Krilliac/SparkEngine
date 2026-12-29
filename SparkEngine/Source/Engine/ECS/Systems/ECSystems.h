/**
 * @file ECSystems.h
 * @brief ECS system definitions that process component data each frame
 * @author Spark Engine Team
 * @date 2025
 *
 * @details
 * This file implements the "Systems" layer of the Entity Component System pattern.
 * Systems hold the **logic**; they query specific component combinations from the
 * World and update them. Components (see Components.h) are pure data.
 *
 * ## ECS design principle
 * ```
 * Entity  = unique ID (a number)
 * Component = plain data struct  (Transform, RigidBodyComponent, etc.)
 * System  = logic class that iterates entities with specific components
 * ```
 *
 * By separating data from logic:
 * - Components are cache-friendly (SoA layout via EnTT).
 * - Systems can be enabled/disabled without modifying entity data.
 * - New behavior is added by creating a new system, not modifying existing objects.
 *
 * ## System execution order
 * The `SystemManager::UpdateAll()` processes systems in the order they were added.
 * The recommended order for correctness is:
 *
 * 1. **PhysicsUpdateSystem** – Runs physics simulation step, writes results to Transform.
 * 2. **AnimationUpdateSystem** – Evaluates skeleton animation, produces bone matrices.
 * 3. **AIUpdateSystem** – Reads Transform, runs behavior trees, writes velocity/target.
 * 4. **AudioUpdateSystem** – Reads Transform, updates 3D audio source positions.
 * 5. **LifecycleSystem** – Latches each new death (`HealthComponent::deathProcessed`).
 * 6. **RenderSystem** – Reads Transform + MeshRenderer, submits draw calls to GPU.
 *
 * ## Usage
 * @code
 *   SystemManager sysManager;
 *
 *   // Register systems in execution order
 *   sysManager.AddSystem<PhysicsUpdateSystem>(physicsSystem);
 *   sysManager.AddSystem<AnimationUpdateSystem>();
 *   sysManager.AddSystem<AIUpdateSystem>();
 *   sysManager.AddSystem<AudioUpdateSystem>(audioEngine);
 *   sysManager.AddSystem<LifecycleSystem>();
 *   sysManager.AddSystem<RenderSystem>(graphicsEngine);
 *
 *   // Per-frame update
 *   sysManager.UpdateAll(world, deltaTime);
 * @endcode
 *
 * @note All systems operate on the same World instance. Systems communicate
 *       indirectly through shared components, never by calling each other directly.
 */

#pragma once

#include "ECSystemTypes.h"
#include "../Components.h"
#include "../../../Core/Contracts.h"
#include "../../../Core/NonNull.h"
#include "../../../Utils/Assert.h"
#include "../../../Utils/DeferredDeletion.h"
#include "../../../Utils/Validate.h"
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

// Forward declarations for engine subsystems that systems depend on.
// Full headers are included in the .cpp implementations.
class GraphicsEngine;    ///< Rendering backend (DirectX 11)
class PhysicsBody;       ///< Rigid body wrapper owned by PhysicsSystem
class PhysicsSystem;     ///< Bullet Physics simulation world
class AudioEngine;       ///< XAudio2 audio backend
class AngelScriptEngine; ///< AngelScript VM and entity callback dispatcher

namespace Spark::ECS
{

    // =============================================================================
    // Render System
    // =============================================================================

    /**
 * @class RenderSystem
 * @brief Submits renderable entities (MeshRenderer + Transform) to the GraphicsEngine.
 *
 * The RenderSystem queries all entities that have both a `MeshRenderer` and a `Transform`
 * component. For each such entity it builds a world matrix from the Transform and issues
 * a draw call to the `GraphicsEngine`.
 *
 * ### Culling
 * The system respects `MeshRenderer::visible = false` — invisible entities are skipped
 * without removing their components. This allows objects to be toggled without any
 * allocation overhead.
 *
 * ### Shadow pass
 * `MeshRenderer::castShadows` is forwarded to the graphics engine's shadow map render
 * pass. The shadow pass is a separate draw call issued by the engine before the main pass.
 *
 * ### Dependency
 * Must be initialized with a valid `GraphicsEngine*`. The graphics engine must have
 * already completed `BeginFrame()` before this system's `Update()` is called.
 *
 * @note This system reads Transform and MeshRenderer but does NOT write to them.
 *       It is safe to run after physics and animation systems have updated transforms.
 */
    class RenderSystem : public ISystem
    {
      public:
        /**
     * @brief Construct the RenderSystem with a reference to the graphics engine.
     *
     * @param graphics  Non-owning pointer to the active GraphicsEngine. Must not be null.
     *                  The engine must remain alive for the lifetime of this system.
     */
        RenderSystem(Spark::NonNull<GraphicsEngine*> graphics) : m_graphics(graphics) {}

        /**
     * @brief Iterate all (MeshRenderer, Transform) entities and submit draw calls.
     *
     * For each visible entity:
     * 1. Reads the Transform to build a world matrix.
     * 2. Resolves the mesh and material via the AssetPipeline.
     * 3. Sets per-object constant buffer data.
     * 4. Issues `GraphicsEngine::DrawMesh()` for the main render pass.
     * 5. Issues a separate shadow-map draw if `castShadows == true`.
     *
     * @param world      The ECS World to query.
     * @param deltaTime  Unused by the render system but required by the interface.
     */
        void Update(World& world, float deltaTime) override;

        const char* GetName() const override { return "RenderSystem"; }

        /**
     * @brief Return the number of entities submitted for rendering in the last frame.
     *
     * Useful for monitoring scene complexity and render budget. A high count may
     * indicate that culling or LOD systems should be enabled.
     *
     * @return  Count of entities rendered (visible + having a mesh) in the last Update() call.
     */
        int GetRenderedEntityCount() const { return m_renderedCount; }

      private:
        /** @brief Non-owning reference to the graphics engine used to issue draw calls. */
        GraphicsEngine* m_graphics;

        /** @brief Entities submitted for rendering in the most recent Update() call. */
        int m_renderedCount = 0;
    };

    // =============================================================================
    // Physics Update System
    // =============================================================================

    /**
 * @class PhysicsUpdateSystem
 * @brief Synchronizes ECS Transform components with Bullet Physics rigid body simulation.
 *
 * This system bridges the ECS world and the PhysicsSystem. It operates in two phases:
 *
 * **Phase 1 – Pre-simulate write-back:**
 * For Kinematic rigid bodies, reads the ECS Transform (which may have been modified
 * by animation or script) and writes the new position/rotation into the Bullet
 * rigid body so it influences other Dynamic bodies.
 *
 * **Phase 2 – Post-simulate read-back:**
 * After `PhysicsSystem::Update()` runs the simulation step, reads the new
 * position/rotation from each Dynamic rigid body back into the ECS Transform
 * component so that downstream systems (RenderSystem, AudioUpdateSystem) see
 * the correct positions.
 *
 * ### Execution order
 * Must run **before** RenderSystem and AudioUpdateSystem so they see up-to-date
 * transform data. Should run **after** any script or animation systems that may
 * set a Kinematic body's target position.
 *
 * @note Static bodies (PhysicsBodyType::Static) are never written back to Transform
 *       since they never move. Their Transform is only written once at creation time.
 */
    class PhysicsUpdateSystem : public ISystem
    {
      public:
        /**
     * @brief Construct with a reference to the physics simulation.
     *
     * @param physics  Non-owning pointer to the PhysicsSystem. Must not be null.
     *                 The physics system must remain alive for the lifetime of this object.
     */
        explicit PhysicsUpdateSystem(Spark::NonNull<PhysicsSystem*> physics, float fixedTimestep = 1.0f / 60.0f)
            : m_physics(physics), m_fixedTimestep(fixedTimestep)
        {
            SPARK_EXPECTS(fixedTimestep > 0.0f);
        }

        /**
     * @brief Sync transforms using fixed-timestep accumulator (R2.2).
     *
     * Accumulates deltaTime and steps physics in fixed increments.
     * Computes interpolation alpha for smooth rendering between steps.
     */
        void Update(World& world, float deltaTime) override;

        /**
         * @brief Pre-simulation sync: auto-creates missing PhysicsBody instances and pushes
         *        Kinematic ECS Transform state into the physics engine before stepping.
         */
        void SyncBeforeStep(World& world);

        /**
         * @brief Post-simulation sync: pulls simulated Dynamic PhysicsBody transforms and
         *        velocities back into ECS components after stepping.
         */
        void SyncAfterStep(World& world);

        const char* GetName() const override { return "PhysicsUpdateSystem"; }

        float GetInterpolationAlpha() const { return m_interpolationAlpha; }
        float GetFixedTimestep() const { return m_fixedTimestep; }
        size_t GetLiveBodiesScratchCapacity() const noexcept { return m_liveBodiesScratch.capacity(); }
        size_t GetDirtyStackScratchCapacity() const noexcept { return m_dirtyStackScratch.capacity(); }

      private:
        struct DirtyVisitedSlot
        {
            EntityID entity = entt::null;
            uint32_t stamp = 0;
        };

        void RefreshLiveBodiesScratch();
        bool IsLiveBody(const PhysicsBody* body) const noexcept;
        bool SyncBeforeStepInternal(World& world);
        void SyncAfterStepInternal(World& world, bool refreshLiveBodies);
        void MarkWorldMatrixDirtyHierarchy(entt::registry& registry, EntityID root);

        PhysicsSystem* m_physics;
        float m_fixedTimestep = 1.0f / 60.0f;
        float m_accumulator = 0.0f;
        float m_maxAccumulator = 0.25f;
        float m_interpolationAlpha = 0.0f;
        std::vector<const PhysicsBody*> m_liveBodiesScratch;
        std::vector<EntityID> m_dirtyStackScratch;
        std::vector<EntityID> m_dirtyVisitedScratch;
        std::vector<DirtyVisitedSlot> m_dirtyVisitedTable;
        uint32_t m_dirtyVisitStamp = 0;
    };

    // =============================================================================
    // Audio Update System
    // =============================================================================

    /**
 * @class AudioUpdateSystem
 * @brief Updates 3D audio source positions from entity Transform components.
 *
 * The AudioUpdateSystem synchronizes the spatial position and velocity of
 * AudioSourceComponent audio sources with the world positions of their entities.
 * This allows sounds attached to moving enemies, vehicles, or projectiles to
 * automatically follow the entity in 3D space.
 *
 * ### Per-frame behavior
 * For each entity with both `AudioSourceComponent` and `Transform`:
 * 1. Reads the entity's world-space position from Transform.
 * 2. Computes per-frame velocity from position delta for Doppler effects.
 * 3. Writes position and velocity to the underlying `AudioSource` via the AudioEngine.
 *
 * ### Script sound cues
 * Afterwards it drains every `ScriptAudioCues` queue that the script
 * `playSound()` binding filled since the last tick: each cue starts as a one-shot
 * through AudioEngine::PlaySound3D (at the position the entity had when the
 * script asked) or AudioEngine::PlaySound (entity without a Transform), using
 * the entity's AudioSourceComponent volume, pitch and rolloff when it has one.
 * A cue AudioEngine refuses (sound not loaded, no device, no free voice) is
 * counted in `ScriptAudioCues::dropped` and never retried; the queue is always
 * emptied, keeping its capacity.
 *
 * ### Contract
 * Game thread only (the Audio phase, after scripts ran). Allocates nothing
 * per frame beyond what AudioEngine does to start a voice.
 *
 * ### Listener position
 * The 3D audio listener (typically the camera / player head) must be updated
 * separately via `AudioEngine::Console_SetListenerPosition()` or by the Player
 * system each frame.
 *
 * @note Only entities with `AudioSourceComponent::is3D == true` benefit from this
 *       system. 2D sources are unaffected by position changes.
 */
    class AudioUpdateSystem : public ISystem
    {
      public:
        /**
     * @brief Construct with a reference to the audio engine.
     *
     * @param audio  Non-owning pointer to the AudioEngine. Must not be null.
     */
        AudioUpdateSystem(Spark::NonNull<AudioEngine*> audio) : m_audio(audio) {}

        /**
     * @brief Sync 3D audio source positions from entity transforms.
     *
     * Iterates all entities with AudioSourceComponent + Transform.
     * Writes world position and computed velocity to the AudioEngine, then
     * starts and clears the script sound cues queued since the last tick.
     *
     * @param world      The ECS World to query.
     * @param deltaTime  Frame time used to compute position-delta velocity (seconds).
     */
        void Update(World& world, float deltaTime) override;

        const char* GetName() const override { return "AudioUpdateSystem"; }

      private:
        /** @brief Start and clear every pending script playSound() cue (see "Script sound cues"). */
        void DrainScriptAudioCues(World& world);

        /** @brief Non-owning pointer to the XAudio2-based audio engine. */
        AudioEngine* m_audio;
    };

    // =============================================================================
    // Lifecycle System
    // =============================================================================

    /**
 * @class LifecycleSystem
 * @brief Latches each entity death exactly once.
 *
 * Every frame the system visits each `HealthComponent` and, for an entity whose
 * `isDead` flag is set but whose death has not been seen yet, sets
 * `HealthComponent::deathProcessed`. The latch lets invariant checks
 * (`InvalidStateDetector`, module authority checks) tell a fresh death from one
 * that has already been observed.
 *
 * The system does not handle deaths. Loot, score, despawn and the
 * `EntityKilledEvent` belong to the gameplay system that applied the lethal
 * damage (for example `AbilitySystem`, which publishes `EntityKilledEvent` on the
 * EventBus); republishing from here would deliver every kill twice.
 *
 * Code that brings an entity back to life must clear both flags, through
 * `HealthComponent::Revive()` or `HealthComponent::SetHealth()`, so that a later
 * death is latched again.
 *
 * - Thread affinity: game thread (runs in `Phase::Gameplay`).
 * - Ownership: owned by the `SystemManager`; holds no per-entity state.
 * - Allocation: none per frame.
 */
    class LifecycleSystem : public ISystem
    {
      public:
        /**
     * @brief Latch `deathProcessed` on every entity that died since the last update.
     *
     * @param world      The ECS World to query.
     * @param deltaTime  Frame time (seconds). Unused.
     */
        void Update(World& world, float deltaTime) override;

        const char* GetName() const override { return "LifecycleSystem"; }
    };

    /**
     * @class ScriptRuntimeSystem
     * @brief Dispatches ECS Script components through the engine AngelScript VM.
     *
     * Runs on the game thread in the Lifecycle phase. Each attached script
     * instance receives Start exactly once (hot reload keeps that; detach and
     * re-attach makes a new instance) and Update once per phase tick. The system
     * owns no script instances; AngelScriptEngine owns those resources and is
     * held here as a non-owning pointer from EngineContext.
     * Linear in attached components/instances. The entity snapshot retains its
     * high-water capacity; allocation occurs only when the entity count grows.
     */
    class ScriptRuntimeSystem : public ISystem
    {
      public:
        explicit ScriptRuntimeSystem(AngelScriptEngine* scriptEngine) : m_scriptEngine(scriptEngine) {}

        void Update(World& world, float deltaTime) override;

        const char* GetName() const override { return "ScriptRuntimeSystem"; }

      private:
        AngelScriptEngine* m_scriptEngine = nullptr;
        std::vector<EntityID> m_entities;
    };

    // =============================================================================
    // Animation Update System
    // =============================================================================

    /**
 * @class AnimationUpdateSystem
 * @brief Advances animation playback time (bookkeeping only) — it does NOT evaluate skeletons.
 *
 * Each frame, for every entity with a `Transform` and an `AnimationController`:
 * 1. Skips the entity when `AnimationController::playing` is false.
 * 2. Advances playback time: `currentTime += deltaTime * playbackSpeed`.
 * 3. Handles completion once `duration > 0` and `currentTime >= duration`: if
 *    `loop` is set it wraps `currentTime` with `fmod`; otherwise it clamps
 *    `currentTime` to `duration` and clears `playing` (the clip has finished).
 * 4. Recomputes `normalizedTime = currentTime / duration` (progress in [0,1])
 *    for blend weights and gameplay synchronization.
 *
 * ### Execution order
 * Runs in the Animation phase — after PhysicsUpdateSystem and before RenderSystem.
 *
 * @note This system performs ONLY lightweight playback-time bookkeeping. All real
 *       skeletal work — clip sampling, layer blending, IK, and skinning-matrix
 *       computation — lives in the animation subsystem under `Engine/Animation/`,
 *       not here. Other systems and that subsystem read the timing values this
 *       system maintains.
 */
    class AnimationUpdateSystem : public ISystem
    {
      public:
        /**
     * @brief Advance animation playback time for all playing animated entities.
     *
     * Queries all entities with Transform + AnimationController and advances each
     * controller's `currentTime`/`normalizedTime`, handling loop wrap and non-looping
     * completion. Does not sample clips, blend layers, solve IK, or touch the GPU.
     *
     * @param world      The ECS World to query.
     * @param deltaTime  Frame time in seconds used to advance animation playback.
     */
        void Update(World& world, float deltaTime) override;

        const char* GetName() const override { return "AnimationUpdateSystem"; }
    };

    // =============================================================================
    // AI Update System
    // =============================================================================

    /**
 * @class AIUpdateSystem
 * @brief Processes AI agent perception, behavior trees, and pathfinding each frame.
 *
 * The AIUpdateSystem iterates all entities with an `AIComponent` and performs:
 *
 * 1. **Perception update** – Updates line-of-sight and hearing checks.
 *    Writes observation data to the agent's behavior tree Blackboard
 *    (e.g. `"enemyVisible"`, `"targetPos"`, `"distToTarget"`).
 *
 * 2. **Behavior tree tick** – Calls `BehaviorTree::Tick(deltaTime)` on each
 *    agent's behavior tree instance. Behavior nodes read/write the Blackboard
 *    and update `AIComponent::state`.
 *
 * 3. **Pathfinding** – If the behavior tree requests a new path (via Blackboard
 *    key `"newPathRequested"`), queries the NavMeshQuery to compute a path and
 *    stores it in `AIComponent::currentPath`.
 *
 * 4. **Movement** – Advances the agent along `AIComponent::currentPath` by
 *    modifying its Transform at `AIComponent::config.moveSpeed` m/s. This direct
 *    Transform movement is applied only to agents that are NOT backed by a
 *    Dynamic `RigidBodyComponent`. A Dynamic body is authority-owned by the
 *    physics simulation (PhysicsUpdateSystem overwrites its Transform each frame),
 *    so path-following such an agent by writing Transform would fight the solver;
 *    those agents are skipped here and must be driven through physics forces.
 *    Kinematic and bodyless agents move correctly via the Transform write.
 *
 * ### Execution order
 * Should run AFTER PhysicsUpdateSystem (so it sees up-to-date positions) and
 * BEFORE RenderSystem and AudioUpdateSystem (so they see the correct positions
 * after AI movement).
 *
 * @note The AIUpdateSystem respects `AIComponent::state == State::Dead` — dead
 *       agents are skipped entirely, avoiding unnecessary behavior tree ticks.
 */
    class AIUpdateSystem : public ISystem
    {
      public:
        /**
     * @brief Process all AI agents for one simulation frame.
     *
     * Iterates entities with AIComponent, runs perception, ticks behavior trees,
     * queries pathfinding, and applies movement.
     *
     * @param world      The ECS World to query.
     * @param deltaTime  Frame time in seconds for speed-independent AI updates.
     */
        void Update(World& world, float deltaTime) override;

        const char* GetName() const override { return "AIUpdateSystem"; }
    };

    // =============================================================================
    // Particle Update System
    // =============================================================================

    /**
     * @class ParticleUpdateSystem
     * @brief Starts auto-play emitters and counts active emitters — it does NOT simulate particles.
     *
     * The ParticleUpdateSystem iterates all entities with a `ParticleEmitterComponent`
     * and `Transform` and performs only lightweight emitter bookkeeping each frame:
     *
     * 1. **Auto-play** – When `autoPlay` is set and the emitter is not yet playing,
     *    flips `isPlaying` to true so emission starts on the first frame.
     * 2. **Gating** – Skips emitters that are not playing, and skips entities whose
     *    `ActiveComponent::active` is false.
     * 3. **Counting** – Tallies the number of playing, active emitters into
     *    `GetActiveEmitterCount()` for profiling.
     *
     * ### Execution order
     * Should run AFTER PhysicsUpdateSystem and AnimationUpdateSystem (so emitters
     * attached to animated meshes use up-to-date positions) and BEFORE RenderSystem.
     *
     * @note This system does NOT spawn, advance, or cull particles. Actual particle
     *       emission, simulation, and lifetime culling are owned by the underlying
     *       `ParticleSystem` (see `Graphics/`), reached through the emitter's handle.
     */
    class ParticleUpdateSystem : public ISystem
    {
      public:
        /**
         * @brief Advance emitter playback state and count active emitters for one frame.
         *
         * Iterates entities with ParticleEmitterComponent + Transform, starts auto-play
         * emitters, skips not-playing/inactive ones, and tallies the active emitter count.
         * Actual particle simulation happens in the underlying particle system, not here.
         *
         * @param world      The ECS World to query.
         * @param deltaTime  Frame time in seconds (unused by the emitter bookkeeping).
         */
        void Update(World& world, float deltaTime) override;

        const char* GetName() const override { return "ParticleUpdateSystem"; }

        /**
         * @brief Get the number of active emitter entities.
         * @return Count of entities with playing particle emitters.
         */
        int GetActiveEmitterCount() const { return m_activeEmitterCount; }

      private:
        int m_activeEmitterCount = 0;
    };

    // =============================================================================
    // Decal System
    // =============================================================================

    /**
     * @class DecalSystem
     * @brief Manages projected decal lifetimes and fade-out.
     *
     * The DecalSystem iterates all entities with a `DecalComponent` and:
     *
     * 1. **Lifetime countdown** – Decrements `remainingLifetime` each frame.
     * 2. **Fade-out** – Computes opacity based on remaining lifetime and fade duration.
     * 3. **Cleanup** – Marks expired decals for destruction (lifetime <= 0 and not permanent).
     *
     * ### Execution order
     * Should run BEFORE RenderSystem so that faded/expired decals are removed
     * before the render pass.
     *
     * @note Decals with `lifetime == 0` are permanent and never expire.
     */
    class DecalSystem : public ISystem
    {
      public:
        /**
         * @brief Callback invoked when a decal expires.
         * @param entityID The EntityID of the expired decal entity.
         */
        using DecalExpiredCallback = std::function<void(EntityID)>;

        /**
         * @brief Update all decal lifetimes and mark expired decals.
         *
         * @param world      The ECS World to query.
         * @param deltaTime  Frame time in seconds.
         */
        void Update(World& world, float deltaTime) override;

        const char* GetName() const override { return "DecalSystem"; }

        /**
         * @brief Register a callback for when decals expire.
         * @param cb Callback receiving the EntityID of the expired decal.
         */
        void SetExpiredCallback(DecalExpiredCallback cb) { m_onExpired = cb; }

        /**
         * @brief Get the number of active (non-expired) decals.
         * @return Active decal count.
         */
        int GetActiveDecalCount() const { return m_activeDecalCount; }

      private:
        DecalExpiredCallback m_onExpired;
        int m_activeDecalCount = 0;

        /// Persistent deferred queue — avoids heap allocation every frame.
        Spark::DeferredQueue<entt::entity> m_expiredDecals;
    };

    // =============================================================================
    // Projectile System
    // =============================================================================

    /**
     * @class ProjectileSystem
     * @brief Advances projectile movement, applies gravity, and detects expiration.
     *
     * The ProjectileSystem iterates all entities with `ProjectileComponent` and
     * `Transform` and:
     *
     * 1. **Movement** – Advances position along the projectile's direction vector,
     *    applying gravity for ballistic projectiles.
     * 2. **Distance/age tracking** – Accumulates distance traveled and age.
     * 3. **Expiration** – Marks projectiles that exceed max range or lifetime.
     *
     * ### Execution order
     * Should run AFTER PhysicsUpdateSystem (for collision detection integration)
     * and BEFORE RenderSystem.
     *
     * @note Hitscan projectiles resolve instantly on spawn and are typically
     *       destroyed on the same frame. Ballistic projectiles persist across frames.
     */
    class ProjectileSystem : public ISystem
    {
      public:
        /**
         * @brief Callback invoked when a projectile expires or impacts.
         * @param entityID The EntityID of the projectile entity.
         */
        using ProjectileExpiredCallback = std::function<void(EntityID)>;

        /**
         * @brief Update all projectile positions and check for expiration.
         *
         * @param world      The ECS World to query.
         * @param deltaTime  Frame time in seconds.
         */
        void Update(World& world, float deltaTime) override;

        const char* GetName() const override { return "ProjectileSystem"; }

        /**
         * @brief Register a callback for when projectiles expire.
         * @param cb Callback receiving the EntityID of the expired projectile.
         */
        void SetExpiredCallback(ProjectileExpiredCallback cb) { m_onExpired = cb; }

        /**
         * @brief Get the number of active projectiles.
         * @return Active projectile count.
         */
        int GetActiveProjectileCount() const { return m_activeProjectileCount; }

      private:
        ProjectileExpiredCallback m_onExpired;
        int m_activeProjectileCount = 0;

        /// Persistent deferred queue — avoids heap allocation every frame.
        Spark::DeferredQueue<entt::entity> m_expiredProjectiles;
    };

    // =============================================================================
    // Spline Follower System
    // =============================================================================

    /**
     * @class SplineFollowerSystem
     * @brief Advances entities along their referenced spline paths each frame.
     *
     * For each entity with SplineFollowerComponent and Transform:
     * 1. Reads the referenced SplineComponent from the spline entity.
     * 2. Advances currentDistance by speed * deltaTime.
     * 3. Evaluates the spline at the new distance.
     * 4. Writes the new position (and optionally rotation) to Transform.
     *
     * ### Execution order
     * Should run AFTER PhysicsUpdateSystem and AnimationUpdateSystem, and BEFORE
     * AIUpdateSystem, so that spline-following entities are positioned before AI
     * reads their transforms.
     *
     * Physics -> Animation -> **SplineFollower** -> AI -> Audio -> Lifecycle -> Render
     */
    class SplineFollowerSystem : public ISystem
    {
      public:
        /**
         * @brief Advance all spline followers for one simulation frame.
         *
         * Iterates entities with SplineFollowerComponent + Transform, looks up
         * each follower's referenced SplineComponent, advances distance, and
         * writes position/rotation to Transform.
         *
         * @param world      The ECS World to query.
         * @param deltaTime  Frame time in seconds.
         */
        void Update(World& world, float deltaTime) override;

        const char* GetName() const override { return "SplineFollowerSystem"; }

        /**
         * @brief Get the number of actively following entities from the last frame.
         * @return Active follower count.
         */
        int GetActiveFollowerCount() const { return m_activeFollowerCount; }

      private:
        int m_activeFollowerCount = 0;
    };

    // =============================================================================
    // Ability Update System
    // =============================================================================

    /**
     * @class AbilityUpdateSystem
     * @brief Ticks AbilityComponent cooldowns each frame.
     *
     * Iterates entities with `AbilityComponent` and calls `Update(deltaTime)` to
     * advance all ability cooldowns (primary, secondary, sprint). This ensures
     * cooldowns are properly tracked by the engine regardless of game logic.
     *
     * ### Execution order
     * Should run during the Gameplay phase, after physics and animation.
     */
    class AbilityUpdateSystem : public ISystem
    {
      public:
        void Update(World& world, float deltaTime) override;
        const char* GetName() const override { return "AbilityUpdateSystem"; }

        int GetActiveAbilityCount() const { return m_activeCount; }

      private:
        int m_activeCount = 0;
    };

    // =============================================================================
    // System Manager
    // =============================================================================

    /**
 * @class SystemManager
 * @brief Owns, orders, and updates all ECS systems.
 *
 * SystemManager is the single point of control for the ECS update loop. Systems
 * are added via `AddSystem<T>()` and stored in a `std::vector<unique_ptr<ISystem>>`
 * preserving insertion order. `UpdateAll()` calls each enabled system in order
 * each frame.
 *
 * ### Ownership
 * The SystemManager exclusively owns all systems via `unique_ptr`. Systems are
 * destroyed when the SystemManager is destroyed.
 *
 * ### Thread safety
 * `AddSystem` and `UpdateAll` must be called from the same thread. Individual
 * system `Update()` implementations may launch background tasks but must not
 * call SystemManager methods from those tasks.
 *
 * @code
 *   SystemManager mgr;
 *   mgr.AddSystem<PhysicsUpdateSystem>(physicsPtr);
 *   mgr.AddSystem<RenderSystem>(graphicsPtr);
 *
 *   // Per-frame in the game loop:
 *   mgr.UpdateAll(world, deltaTime);
 *
 *   // Disable AI during cutscenes:
 *   mgr.GetSystem("AIUpdateSystem")->SetEnabled(false);
 * @endcode
 */
    class SystemManager
    {
      public:
        SystemManager() = default;
        ~SystemManager() = default;

        /**
     * @brief Construct and register a system of type T.
     *
     * Systems are executed in the order they are added. Constructor arguments for
     * T are forwarded via perfect forwarding.
     *
     * @tparam T     System type to create (must inherit from ISystem).
     * @tparam Args  Constructor argument types, deduced automatically.
     * @param  args  Arguments forwarded to T's constructor.
     * @return       Non-owning pointer to the newly created system (owned by this manager).
     *
     * @code
     *   auto* render = mgr.AddSystem<RenderSystem>(graphicsEngine);
     *   render->SetEnabled(false);  // disable initially
     * @endcode
     */
        template <typename T, typename... Args> T* AddSystem(Args&&... args)
        {
            auto system = std::make_unique<T>(std::forward<Args>(args)...);
            T* ptr = system.get();
            SPARK_LOG_INFO(Spark::LogCategory::ECS, "SystemManager: registering system '%s' (index=%zu)",
                           ptr->GetName(), m_systems.size());
            m_systems.push_back(std::move(system));
            return ptr;
        }

        /**
     * @brief Update all enabled systems in registration order.
     *
     * Iterates the internal system list and calls `Update(world, deltaTime)` on
     * each system that returns `IsEnabled() == true`. Disabled systems are skipped
     * entirely (their `Update()` is never called).
     *
     * @param world      The ECS World shared by all systems.
     * @param deltaTime  Frame time in seconds passed to every system.
     */
        void UpdateAll(World& world, float deltaTime)
        {
            SPARK_WARN_IF(Spark::LogCategory::ECS, !std::isfinite(deltaTime) || deltaTime < 0.0f,
                          "SystemManager::UpdateAll called with invalid or negative deltaTime");
            if (!std::isfinite(deltaTime) || deltaTime < 0.0f)
            {
                deltaTime = 0.0f;
            }
            SPARK_WARN_IF(Spark::LogCategory::ECS, deltaTime > 1.0f,
                          "SystemManager::UpdateAll called with deltaTime > 1s — possible frame hang");
            for (auto& system : m_systems)
            {
                if (system->IsEnabled())
                {
                    system->Update(world, deltaTime);
                }
            }
        }

        /**
     * @brief Find a system by its name.
     *
     * Performs a linear search comparing `GetName()` to the supplied string.
     * Used for runtime configuration (enable/disable, console access).
     *
     * @param name  The exact string returned by the system's `GetName()` method.
     * @return      Non-owning pointer to the matching system, or `nullptr` if not found.
     *
     * @code
     *   auto* ai = mgr.GetSystem("AIUpdateSystem");
     *   if (ai) ai->SetEnabled(false);  // pause AI during cutscene
     * @endcode
     */
        ISystem* GetSystem(std::string_view name)
        {
            for (auto& system : m_systems)
            {
                if (name == system->GetName())
                    return system.get();
            }
            return nullptr;
        }

        const ISystem* GetSystem(std::string_view name) const
        {
            for (const auto& system : m_systems)
            {
                if (name == system->GetName())
                    return system.get();
            }
            return nullptr;
        }

        /**
     * @brief Return the total number of registered systems (enabled and disabled).
     * @return  Count of systems registered with this manager.
     */
        size_t GetSystemCount() const { return m_systems.size(); }

        /**
     * @brief List all registered systems and their enabled state (console integration).
     *
     * @return  Newline-separated string of "SystemName: enabled/disabled" entries.
     */
        std::string Console_ListSystems() const;

      private:
        /**
     * @brief Ordered collection of all registered systems.
     *
     * Unique ownership via `unique_ptr`; systems are processed in insertion order.
     */
        std::vector<std::unique_ptr<ISystem>> m_systems;
    };

} // namespace Spark::ECS
