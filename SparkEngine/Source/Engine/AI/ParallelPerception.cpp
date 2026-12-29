/**
 * @file ParallelPerception.cpp
 * @brief Implementation of the parallelized, Octree-accelerated perception system
 * @author Spark Engine Team
 * @date 2026
 */

#include "ParallelPerception.h"
#include "../ECS/Components.h"
#include "AISystem.h"
#include "../../Utils/Validate.h"

#include <cmath>
#include <limits>
#include <numbers>
#include <algorithm>

namespace Spark::AI
{

    // =========================================================================
    // Initialization
    // =========================================================================

    void ParallelPerceptionSystem::Initialize(const DirectX::XMFLOAT3& worldMin, const DirectX::XMFLOAT3& worldMax,
                                              int octreeMaxDepth)
    {
        SPARK_TRACE_ENTER(Spark::LogCategory::AI);
        SPARK_LOG_INFO(Spark::LogCategory::AI, "ParallelPerceptionSystem::Initialize (octreeMaxDepth=%d).",
                       octreeMaxDepth);
        if (!IsFinitePerceptionPosition(worldMin) || !IsFinitePerceptionPosition(worldMax) ||
            worldMin.x >= worldMax.x || worldMin.y >= worldMax.y || worldMin.z >= worldMax.z)
        {
            m_initialized = false;
            m_lastAgentCount = 0;
#ifdef SPARK_PLATFORM_WINDOWS
            m_spatialIndex.reset();
#endif
            m_perceivableEntities.clear();
            m_agentJobs.clear();
            m_activeSounds.clear();
            return;
        }
        m_perceivableEntities.clear();
        m_agentJobs.clear();
        m_activeSounds.clear();
        m_lastAgentCount = 0;
        m_worldMin = worldMin;
        m_worldMax = worldMax;
        m_octreeMaxDepth = std::clamp(octreeMaxDepth, 1, 16);

#ifdef SPARK_PLATFORM_WINDOWS
        m_spatialIndex = std::make_unique<Octree<uint32_t>>(m_worldMin, m_worldMax, m_octreeMaxDepth);
#endif
        m_initialized = true;
    }

    // =========================================================================
    // Spatial Index
    // =========================================================================

    void ParallelPerceptionSystem::RebuildSpatialIndex(World& world)
    {
        SPARK_TRACE_ENTER(Spark::LogCategory::AI);
        if (!m_initialized)
        {
            SPARK_WARN_IF(Spark::LogCategory::AI, true, "RebuildSpatialIndex called before Initialize");
            return;
        }

        // Clear previous frame data
        m_perceivableEntities.clear();
        m_activeSounds.clear();

#ifdef SPARK_PLATFORM_WINDOWS
        m_spatialIndex->Clear();
#endif

        // Insert all entities that have a Transform into the spatial index.
        // Each entity gets a sequential index that maps into m_perceivableEntities.
        auto view = world.GetEntitiesWith<Transform>();
        for (auto entity : view)
        {
            const auto* transform = world.GetComponent<Transform>(entity);
            if (transform == nullptr || !IsFinitePerceptionPosition(transform->position))
            {
                continue;
            }

            auto index = static_cast<uint32_t>(m_perceivableEntities.size());

            PerceivableEntity pe{};
            pe.entityId = static_cast<EntityID>(entity);
            pe.position = transform->position;
            m_perceivableEntities.push_back(pe);

#ifdef SPARK_PLATFORM_WINDOWS
            // Create a small AABB around the entity position for Octree insertion.
            // Using a 0.5m half-extent as a reasonable default for point entities.
            constexpr float kHalfExtent = 0.5f;
            Graphics::AABB entityBounds{};
            entityBounds.min = {transform->position.x - kHalfExtent, transform->position.y - kHalfExtent,
                                transform->position.z - kHalfExtent};
            entityBounds.max = {transform->position.x + kHalfExtent, transform->position.y + kHalfExtent,
                                transform->position.z + kHalfExtent};

            m_spatialIndex->Insert(index, entityBounds);
#endif
        }
    }

    void ParallelPerceptionSystem::AddActiveSound(PerceptionEntityID sourceId, const DirectX::XMFLOAT3& position,
                                                  float radius)
    {
        if (!m_initialized || !IsFinitePerceptionPosition(position) || !std::isfinite(radius) || radius <= 0.0f)
        {
            return;
        }
        m_activeSounds.push_back({sourceId, position, radius});
    }

    size_t ParallelPerceptionSystem::GetSpatialEntityCount() const
    {
#ifdef SPARK_PLATFORM_WINDOWS
        if (m_spatialIndex)
        {
            return m_spatialIndex->Size();
        }
#endif
        return m_perceivableEntities.size();
    }

    // =========================================================================
    // Agent Data Gathering (main thread)
    // =========================================================================

    void ParallelPerceptionSystem::GatherAgentData(World& world)
    {
        size_t jobCount = 0;

        auto view = world.GetEntitiesWith<PerceptionComponent, Transform>();
        for (auto entity : view)
        {
            const auto* perception = world.GetComponent<PerceptionComponent>(entity);
            const auto* transform = world.GetComponent<Transform>(entity);
            if (perception == nullptr || transform == nullptr || !IsFinitePerceptionPosition(transform->position) ||
                !IsFinitePerceptionPosition(transform->rotation))
            {
                continue;
            }

            if (jobCount == m_agentJobs.size())
            {
                m_agentJobs.emplace_back();
            }
            auto& job = m_agentJobs[jobCount++];
            job.entityId = static_cast<EntityID>(entity);
            job.position = transform->position;
            job.forward = ComputeForwardFromRotation(transform->rotation);
            job.perception = *perception; // snapshot copy
        }
        m_agentJobs.resize(jobCount);
    }

    // =========================================================================
    // Forward Direction Computation
    // =========================================================================

    DirectX::XMFLOAT3 ParallelPerceptionSystem::ComputeForwardFromRotation(const DirectX::XMFLOAT3& rotation)
    {
        // rotation.x = pitch, rotation.y = yaw, rotation.z = roll
        // Forward vector from pitch and yaw (standard FPS convention)
        const float pitch = rotation.x * (std::numbers::pi_v<float> / 180.0f);
        const float yaw = rotation.y * (std::numbers::pi_v<float> / 180.0f);

        const float cosPitch = std::cos(pitch);
        DirectX::XMFLOAT3 forward{};
        forward.x = std::sin(yaw) * cosPitch;
        forward.y = -std::sin(pitch);
        forward.z = std::cos(yaw) * cosPitch;

        // Normalize (should already be unit length from trig, but guard against edge cases)
        const float len = std::sqrt(forward.x * forward.x + forward.y * forward.y + forward.z * forward.z);
        if (len > 1e-6f)
        {
            const float inv = 1.0f / len;
            forward.x *= inv;
            forward.y *= inv;
            forward.z *= inv;
        }
        else
        {
            forward = {0.0f, 0.0f, 1.0f};
        }

        return forward;
    }

    // =========================================================================
    // Brute-force spatial query helper (non-Windows fallback)
    // =========================================================================

#ifndef SPARK_PLATFORM_WINDOWS
    namespace
    {
        /**
         * @brief Brute-force sphere query over the perceivable entity list.
         *
         * Returns indices of entities within the given radius of the center.
         * Used on non-Windows platforms where the Octree is not available.
         */
        void BruteForceSphereQuery(const std::vector<PerceivableEntity>& entities, const DirectX::XMFLOAT3& center,
                                   float radius, std::vector<uint32_t>& results)
        {
            results.clear();
            const double radiusSq = static_cast<double>(radius) * radius;

            for (uint32_t i = 0; i < static_cast<uint32_t>(entities.size()); ++i)
            {
                const auto& pos = entities[i].position;
                const double dx = static_cast<double>(pos.x) - center.x;
                const double dy = static_cast<double>(pos.y) - center.y;
                const double dz = static_cast<double>(pos.z) - center.z;
                const double distSq = dx * dx + dy * dy + dz * dz;

                if (distSq <= radiusSq)
                {
                    results.push_back(i);
                }
            }
        }
    } // anonymous namespace
#endif

    // =========================================================================
    // Per-Agent Perception (worker thread safe)
    // =========================================================================

    void ParallelPerceptionSystem::ProcessAgentPerception(AgentPerceptionJob& job, float currentTime) const
    {
        if (!IsFinitePerceptionPosition(job.position) || !std::isfinite(currentTime))
        {
            return;
        }
        const float sightRange = (std::isfinite(job.perception.sightRange) && job.perception.sightRange > 0.0f)
                                     ? job.perception.sightRange
                                     : 0.0f;
        const float hearingRange = (std::isfinite(job.perception.hearingRange) && job.perception.hearingRange > 0.0f)
                                       ? job.perception.hearingRange
                                       : 0.0f;
        // Hearing uses the sound list below. Only sight needs a spatial broad phase.
        if (sightRange > 0.0f)
        {
            auto& nearbyIndices = job.nearbyIndices;
#ifdef SPARK_PLATFORM_WINDOWS
            // The visitor fills job-local storage. CanSee performs the exact distance and cone checks.
            const auto bound = [](float center, float delta)
            {
                constexpr double limit = std::numeric_limits<float>::max();
                return static_cast<float>(std::clamp(static_cast<double>(center) + delta, -limit, limit));
            };
            const auto& pos = job.position;
            Graphics::AABB box{};
            box.min = {bound(pos.x, -sightRange), bound(pos.y, -sightRange), bound(pos.z, -sightRange)};
            box.max = {bound(pos.x, sightRange), bound(pos.y, sightRange), bound(pos.z, sightRange)};
            nearbyIndices.clear();
            m_spatialIndex->ForEachInAABB(box, [&nearbyIndices](uint32_t index) { nearbyIndices.push_back(index); });
#else
            BruteForceSphereQuery(m_perceivableEntities, job.position, sightRange, nearbyIndices);
#endif
            for (uint32_t index : nearbyIndices)
            {
                if (index >= m_perceivableEntities.size())
                {
                    continue;
                }
                const auto& target = m_perceivableEntities[index];
                if (target.entityId != job.entityId &&
                    Perception::CanSee(job.position, job.forward, target.position, job.perception.sightFOV, sightRange))
                {
                    job.perception.Remember(target.entityId, target.position, currentTime);
                }
            }
        }

        if (hearingRange > 0.0f)
        {
            for (const auto& sound : m_activeSounds)
            {
                // Both the listener's range and the emitter's radius must admit the observation.
                if (Perception::CanHear(job.position, sound.position, std::min(sound.radius, hearingRange)))
                {
                    job.perception.Remember(sound.sourceId, sound.position, currentTime);
                }
            }
        }
        job.perception.DecayAndPrune(currentTime);
    }

    // =========================================================================
    // Main Update (main thread entry point)
    // =========================================================================

    void ParallelPerceptionSystem::UpdateAllAgents(World& world, float currentTime)
    {
        SPARK_TRACE_ENTER(Spark::LogCategory::AI);
        if (!m_initialized || !std::isfinite(currentTime))
        {
            return;
        }

        // Step 1: Gather agent data (main thread)
        GatherAgentData(world);

        m_lastAgentCount = static_cast<uint32_t>(m_agentJobs.size());

        if (m_agentJobs.empty())
        {
            return;
        }

        // Step 2: Dispatch parallel perception processing
        auto& jobSystem = JobSystem::Get();
        const int agentCount = static_cast<int>(m_agentJobs.size());

        if (jobSystem.IsInitialized() && agentCount >= m_minBatchSize)
        {
            // Parallel path: distribute agents across worker threads
            jobSystem.ParallelFor(
                0, agentCount, [this, currentTime](int i) { ProcessAgentPerception(m_agentJobs[i], currentTime); },
                m_minBatchSize);
        }
        else
        {
            // Sequential fallback for small counts or uninitialized job system
            for (int i = 0; i < agentCount; ++i)
            {
                ProcessAgentPerception(m_agentJobs[i], currentTime);
            }
        }

        // Step 3: Write results back to ECS (main thread)
        WriteBackResults(world);
    }

    // =========================================================================
    // Write-back (main thread)
    // =========================================================================

    void ParallelPerceptionSystem::WriteBackResults(World& world)
    {
        for (const auto& job : m_agentJobs)
        {
            auto* perception = world.GetComponent<PerceptionComponent>(static_cast<entt::entity>(job.entityId));
            if (perception != nullptr)
            {
                *perception = job.perception;
            }
        }
    }

} // namespace Spark::AI
