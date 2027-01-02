/**
 * @file ParallelSystemExecutor.h
 * @brief Parallel ECS system execution via the JobSystem (R2.1 — Architecture Analysis)
 *
 * Analyzes component read/write sets per system and runs non-conflicting
 * systems in parallel using the engine's JobSystem thread pool.
 *
 * ## Execution Strategy
 * Systems declare their component access patterns. The executor groups
 * systems into parallel batches where no two systems in the same batch
 * write to the same component type. Systems within a batch run concurrently
 * on the JobSystem thread pool.
 *
 * ## Usage
 * @code
 *   ParallelSystemExecutor executor;
 *   executor.DeclareAccess<PhysicsUpdateSystem>({typeid(Transform)}, {typeid(RigidBodyComponent)});
 *   executor.DeclareAccess<AIUpdateSystem>({typeid(Transform)}, {typeid(AIComponent)});
 *   executor.DeclareAccess<AudioUpdateSystem>({typeid(Transform)}, {}); // read-only
 *
 *   // Builds parallel batches automatically
 *   executor.BuildSchedule();
 *
 *   // Per frame
 *   executor.Execute(world, deltaTime);
 * @endcode
 *
 * @threadsafety The executor itself is not thread-safe. Call from main thread only.
 *               Individual system Update() calls may run on worker threads.
 */

#pragma once

#include "ECSystems.h"
#include "../../../Core/FaultIsolation.h"
#include "../../../Utils/JobSystem.h"
#include <cmath>
#include <functional>
#include <typeindex>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <string>
#include <future>

namespace Spark::ECS
{

    /**
     * @brief Component access declaration for a system.
     */
    struct SystemAccessDecl
    {
        ISystem* system = nullptr;                  ///< The system
        std::unordered_set<std::type_index> reads;  ///< Component types read
        std::unordered_set<std::type_index> writes; ///< Component types written
    };

    /**
     * @brief A batch of systems that can run in parallel (no write conflicts).
     */
    struct SystemBatch
    {
        std::vector<ISystem*> systems;
        std::unordered_set<std::type_index> allWrites; ///< Union of all writes in this batch
    };

    /**
     * @brief Executes ECS systems in parallel where safe, serial where required.
     *
     * The executor analyzes declared component access patterns and groups
     * non-conflicting systems into parallel batches. Batches are executed
     * sequentially, but systems within a batch run concurrently.
     */
    class ParallelSystemExecutor
    {
      public:
        ParallelSystemExecutor() = default;
        ParallelSystemExecutor(const ParallelSystemExecutor&) = delete;
        ParallelSystemExecutor& operator=(const ParallelSystemExecutor&) = delete;
        ParallelSystemExecutor(ParallelSystemExecutor&&) noexcept = default;
        ParallelSystemExecutor& operator=(ParallelSystemExecutor&&) noexcept = default;

        /**
         * @brief Declare the component access pattern for a system.
         *
         * Rejects null pointers and duplicate registrations for the same system so
         * a system can never be scheduled twice or race against itself.
         *
         * @param system  The system to declare access for.
         * @param reads   Set of component type_index values the system reads.
         * @param writes  Set of component type_index values the system writes.
         * @return true if newly registered, false if null or duplicate.
         */
        bool DeclareAccess(ISystem* system, std::unordered_set<std::type_index> reads,
                           std::unordered_set<std::type_index> writes)
        {
            if (!system)
            {
                return false;
            }
            for (const auto& existing : m_declarations)
            {
                if (existing.system == system)
                {
                    return false;
                }
            }
            SystemAccessDecl decl;
            decl.system = system;
            decl.reads = std::move(reads);
            decl.writes = std::move(writes);
            m_declarations.push_back(std::move(decl));
            m_scheduleDirty = true;
            return true;
        }

        /**
         * @brief Convenience template for declaring access (automatically registers component pool warmers).
         *
         * @code
         *   executor.DeclareReads<Transform, MeshRenderer>(renderSystem);
         *   executor.DeclareWrites<Transform>(physicsSystem);
         * @endcode
         */
        template <typename... ReadComponents> void DeclareReads(ISystem* system)
        {
            if (!system)
                return;
            auto& decl = FindOrCreateDecl(system);
            (decl.reads.insert(std::type_index(typeid(ReadComponents))), ...);
            (RegisterPoolWarmer<ReadComponents>(), ...);
            m_scheduleDirty = true;
        }

        template <typename... WriteComponents> void DeclareWrites(ISystem* system)
        {
            if (!system)
                return;
            auto& decl = FindOrCreateDecl(system);
            (decl.writes.insert(std::type_index(typeid(WriteComponents))), ...);
            (RegisterPoolWarmer<WriteComponents>(), ...);
            m_scheduleDirty = true;
        }

        /**
         * @brief Register a custom component type so its EnTT storage pool is assured on the main thread
         *        before parallel batches dispatch (S4-HIGH-06).
         */
        template <typename Component> void RegisterPoolWarmer()
        {
            const std::type_index key(typeid(Component));
            m_poolWarmers.try_emplace(key, [](entt::registry& reg) { (void)reg.view<Component>(); });
        }

        /**
         * @brief Pre-warm / assure all declared component storage pools on the main thread
         *        so concurrent worker `registry.view<...>()` calls never race on lazy `registry.pools`
         *        hash-map insertion (S4-HIGH-06).
         */
        void PrewarmPools(World& world) const
        {
            auto& reg = world.GetRegistry();

            // Assure all component types registered via DeclareReads/DeclareWrites/RegisterPoolWarmer
            for (const auto& [typeIdx, warmer] : m_poolWarmers)
            {
                if (warmer)
                {
                    warmer(reg);
                }
            }

            // Assure standard engine component types referenced via raw type_index DeclareAccess
            auto warmStandardType = [&reg](const std::type_index& ti)
            {
                if (ti == std::type_index(typeid(Transform)))
                    (void)reg.view<Transform>();
                else if (ti == std::type_index(typeid(MeshRenderer)))
                    (void)reg.view<MeshRenderer>();
                else if (ti == std::type_index(typeid(RigidBodyComponent)))
                    (void)reg.view<RigidBodyComponent>();
                else if (ti == std::type_index(typeid(ColliderComponent)))
                    (void)reg.view<ColliderComponent>();
                else if (ti == std::type_index(typeid(AudioSourceComponent)))
                    (void)reg.view<AudioSourceComponent>();
                else if (ti == std::type_index(typeid(LightComponent)))
                    (void)reg.view<LightComponent>();
                else if (ti == std::type_index(typeid(AnimationController)))
                    (void)reg.view<AnimationController>();
                else if (ti == std::type_index(typeid(::AIComponent)))
                    (void)reg.view<::AIComponent>();
                else if (ti == std::type_index(typeid(HealthComponent)))
                    (void)reg.view<HealthComponent>();
                else if (ti == std::type_index(typeid(ActiveComponent)))
                    (void)reg.view<ActiveComponent>();
                else if (ti == std::type_index(typeid(TagComponent)))
                    (void)reg.view<TagComponent>();
                else if (ti == std::type_index(typeid(Script)))
                    (void)reg.view<Script>();
                else if (ti == std::type_index(typeid(Camera)))
                    (void)reg.view<Camera>();
                else if (ti == std::type_index(typeid(ParticleEmitterComponent)))
                    (void)reg.view<ParticleEmitterComponent>();
                else if (ti == std::type_index(typeid(DecalComponent)))
                    (void)reg.view<DecalComponent>();
                else if (ti == std::type_index(typeid(ProjectileComponent)))
                    (void)reg.view<ProjectileComponent>();
                else if (ti == std::type_index(typeid(SplineComponent)))
                    (void)reg.view<SplineComponent>();
                else if (ti == std::type_index(typeid(SplineFollowerComponent)))
                    (void)reg.view<SplineFollowerComponent>();
                else if (ti == std::type_index(typeid(AbilityComponent)))
                    (void)reg.view<AbilityComponent>();
            };

            for (const auto& decl : m_declarations)
            {
                for (const auto& ti : decl.reads)
                    warmStandardType(ti);
                for (const auto& ti : decl.writes)
                    warmStandardType(ti);
            }
        }

        /**
         * @brief Build the parallel execution schedule from declared access patterns.
         *
         * Groups systems into batches where no two systems in the same batch
         * write to the same component type, and no system reads a component
         * that another system in the same batch writes.
         */
        void BuildSchedule()
        {
            m_batches.clear();

            for (auto& decl : m_declarations)
            {
                bool placed = false;

                // Try to place in an existing batch
                for (auto& batch : m_batches)
                {
                    if (CanAddToBatch(batch, decl))
                    {
                        batch.systems.push_back(decl.system);
                        batch.allWrites.insert(decl.writes.begin(), decl.writes.end());
                        placed = true;
                        break;
                    }
                }

                // Create a new batch if no existing batch works
                if (!placed)
                {
                    SystemBatch newBatch;
                    newBatch.systems.push_back(decl.system);
                    newBatch.allWrites = decl.writes;
                    m_batches.push_back(std::move(newBatch));
                }
            }

            m_scheduleDirty = false;
        }

        /**
         * @brief Execute all systems using the parallel schedule.
         *
         * Batches execute sequentially. Systems within a batch execute
         * in parallel on the JobSystem thread pool.
         *
         * @param world      The ECS World.
         * @param deltaTime  Frame time in seconds.
         */
        void Execute(World& world, float deltaTime)
        {
            if (!std::isfinite(deltaTime) || deltaTime < 0.0f)
            {
                deltaTime = 0.0f;
            }

            if (m_scheduleDirty)
            {
                BuildSchedule();
            }

            // Pre-warm all declared component pools on the main thread before any
            // parallel worker touches registry.view<...>() (S4-HIGH-06).
            PrewarmPools(world);

            auto& jobs = Spark::JobSystem::Get();

            for (auto& batch : m_batches)
            {
                if (batch.systems.size() == 1)
                {
                    // Single system in batch — run directly
                    if (batch.systems[0]->IsEnabled())
                    {
                        SPARK_GUARDED_UPDATE("ECS:BatchSystem", "ECS", { batch.systems[0]->Update(world, deltaTime); });
                    }
                }
                else
                {
                    // Multiple systems — run in parallel (reuse persistent buffer to avoid per-frame alloc)
                    m_batchFutures.clear();
                    if (m_batchFutures.capacity() < batch.systems.size())
                    {
                        m_batchFutures.reserve(batch.systems.size());
                    }

                    for (auto* system : batch.systems)
                    {
                        if (system->IsEnabled())
                        {
                            m_batchFutures.push_back(jobs.Submit(
                                [system, &world, deltaTime]() {
                                    SPARK_GUARDED_UPDATE("ECS:BatchSystem", "ECS",
                                                         { system->Update(world, deltaTime); });
                                }));
                        }
                    }

                    // Wait for all systems in this batch to complete
                    for (auto& f : m_batchFutures)
                    {
                        f.get();
                    }
                    m_batchFutures.clear();
                }
            }
        }

        /**
         * @brief Declare access by system name and component name strings.
         *
         * Convenience overload for static configuration and documentation.
         * String-based declarations are stored for analysis; batching uses
         * the pointer-based DeclareAccess overload at runtime.
         */
        void DeclareAccess(const std::string& systemName, std::initializer_list<std::string> writes,
                           std::initializer_list<std::string> reads)
        {
            StringAccessDecl decl;
            decl.systemName = systemName;
            decl.writes.insert(writes.begin(), writes.end());
            decl.reads.insert(reads.begin(), reads.end());
            m_stringDeclarations.push_back(std::move(decl));
        }

        /**
         * @brief Get the number of parallel batches in the schedule.
         */
        size_t GetBatchCount() const { return m_batches.size(); }

        /**
         * @brief Get the number of registered systems.
         */
        size_t GetRegisteredSystemCount() const { return m_declarations.size(); }

        /**
         * @brief Get debug information about the schedule.
         */
        std::string Console_GetScheduleInfo() const
        {
            std::string result = "Parallel System Schedule:\n";
            for (size_t i = 0; i < m_batches.size(); ++i)
            {
                result +=
                    "  Batch " + std::to_string(i) + " (" + std::to_string(m_batches[i].systems.size()) + " systems):";
                for (const auto* sys : m_batches[i].systems)
                {
                    result += " ";
                    result += sys->GetName();
                }
                result += "\n";
            }
            return result;
        }

      private:
        SystemAccessDecl& FindOrCreateDecl(ISystem* system)
        {
            for (auto& decl : m_declarations)
            {
                if (decl.system == system)
                    return decl;
            }
            SystemAccessDecl newDecl;
            newDecl.system = system;
            m_declarations.push_back(std::move(newDecl));
            return m_declarations.back();
        }

        /**
         * @brief Check if a system can be added to a batch without conflicts.
         *
         * A system conflicts with a batch if:
         * - It writes a component that another system in the batch writes (write-write)
         * - It writes a component that another system in the batch reads (write-read)
         * - It reads a component that another system in the batch writes (read-write)
         */
        bool CanAddToBatch(const SystemBatch& batch, const SystemAccessDecl& decl) const
        {
            // Check write-write conflicts
            for (const auto& writeType : decl.writes)
            {
                if (batch.allWrites.count(writeType) > 0)
                    return false;
            }

            // Check if new system's writes conflict with existing reads
            for (const auto& existingDecl : m_declarations)
            {
                bool inBatch = false;
                for (const auto* sys : batch.systems)
                {
                    if (sys == existingDecl.system)
                    {
                        inBatch = true;
                        break;
                    }
                }
                if (!inBatch)
                    continue;

                // Check new writes vs existing reads
                for (const auto& writeType : decl.writes)
                {
                    if (existingDecl.reads.count(writeType) > 0)
                        return false;
                }

                // Check existing writes vs new reads
                for (const auto& existingWrite : existingDecl.writes)
                {
                    if (decl.reads.count(existingWrite) > 0)
                        return false;
                }
            }

            return true;
        }

        /**
         * @brief String-based access declaration for documentation and analysis.
         */
        struct StringAccessDecl
        {
            std::string systemName;
            std::unordered_set<std::string> writes;
            std::unordered_set<std::string> reads;
        };

        std::vector<SystemAccessDecl> m_declarations;
        std::vector<SystemBatch> m_batches;
        std::vector<StringAccessDecl> m_stringDeclarations;
        std::unordered_map<std::type_index, std::function<void(entt::registry&)>> m_poolWarmers;
        std::vector<std::future<void>> m_batchFutures;
        bool m_scheduleDirty = true;
    };

} // namespace Spark::ECS
