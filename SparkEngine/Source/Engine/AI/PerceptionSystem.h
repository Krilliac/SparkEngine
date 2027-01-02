/**
 * @file PerceptionSystem.h
 * @brief AI perception system for sight, hearing, and memory
 * @author Spark Engine Team
 * @date 2025
 *
 * Provides sensory utilities and an ECS-compatible perception component:
 * - Vision cone check (field-of-view + range test)
 * - Hearing radius check (point-in-sphere)
 * - Perception memory system with confidence decay
 * - PerceptionComponent struct for integration with the ECS
 *
 * All functions are header-only inline implementations.
 */

#pragma once
#include "../../Core/Platform.h"

#ifdef SPARK_PLATFORM_WINDOWS
#include "../../Utils/Octree.h"
#endif // SPARK_PLATFORM_WINDOWS

#ifdef SPARK_PLATFORM_WINDOWS
#include "Core/Platform.h"
#endif // SPARK_PLATFORM_WINDOWS

#include <algorithm>
#include <vector>
#include <unordered_map>
#include <cmath>
#include <cstdint>


namespace Spark::AI
{
    /// Pure, allocation-free validation shared by perception entry points.
    inline bool IsFinitePerceptionPosition(const XMFLOAT3& value)
    {
        return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
    }


    // ============================================================================
    // Perception Memory
    // ============================================================================

    /// Records what an AI agent remembers about a perceived stimulus.
    ///
    /// Each time the agent detects a target (by sight or sound), a
    /// PerceptionMemory entry is created or updated. Over time the confidence
    /// decays, representing the agent gradually losing track of the stimulus.
    struct PerceptionMemory
    {
        XMFLOAT3 lastSeenPosition{0.0f, 0.0f, 0.0f}; ///< Last known position of the stimulus
        float lastSeenTime = 0.0f;                   ///< World time when the stimulus was last detected
        float confidence = 0.0f;                     ///< 0..1 confidence that the memory is still valid

        /// Update this memory with a fresh observation
        /// @param position      Observed position of the stimulus
        /// @param currentTime   Current world time
        inline void Update(const XMFLOAT3& position, float currentTime)
        {
            if (!IsFinitePerceptionPosition(position) || !std::isfinite(currentTime))
            {
                confidence = 0.0f;
                return;
            }
            lastSeenPosition = position;
            lastSeenTime = currentTime;
            confidence = 1.0f;
        }

        /// Decay confidence over time. Call once per frame with the current time.
        /// @param currentTime  Current world time
        /// @param decayRate    Confidence units lost per second (e.g. 0.1 = full decay in 10s)
        inline void Decay(float currentTime, float decayRate)
        {
            if (!std::isfinite(currentTime) || !std::isfinite(lastSeenTime) || !std::isfinite(decayRate) ||
                decayRate < 0.0f || !IsFinitePerceptionPosition(lastSeenPosition))
            {
                confidence = 0.0f;
                return;
            }
            const double elapsed = std::max(0.0, static_cast<double>(currentTime) - lastSeenTime);
            confidence = static_cast<float>(std::max(0.0, 1.0 - elapsed * decayRate));
        }

        /// Whether this memory is still considered valid
        /// @param minConfidence  Minimum confidence threshold
        /// @return True if confidence is at or above the threshold
        inline bool IsValid(float minConfidence = 0.05f) const
        {
            return IsFinitePerceptionPosition(lastSeenPosition) && std::isfinite(lastSeenTime) &&
                   std::isfinite(confidence) && std::isfinite(minConfidence) && confidence >= minConfidence;
        }
    };

    // ============================================================================
    // ECS Perception Component
    // ============================================================================

    /// Unique identifier type for perceived entities.
    /// Uses uint32_t to stay lightweight and ECS-friendly. Map to your
    /// actual EntityID type at integration time.
    using PerceptionEntityID = uint32_t;

    /// ECS component that gives an entity the ability to perceive others.
    ///
    /// Attach this to any entity that needs sight and hearing. The
    /// PerceptionSystem processes these components each frame, updating
    /// the memories map based on what the entity can currently see and hear.
    struct PerceptionComponent
    {
        // --- Sight ---
        float sightRange = 30.0f; ///< Maximum distance the entity can see
        float sightFOV = 120.0f;  ///< Field of view in degrees (full cone angle)

        // --- Hearing ---
        float hearingRange = 20.0f; ///< Maximum distance the entity can hear

        // --- Memory ---
        float memoryDecayRate = 0.1f; ///< Confidence loss per second (0.1 = 10s to full decay)
        float minConfidence = 0.05f;  ///< Memories below this confidence are pruned

        /// Active memories of perceived entities, keyed by their entity ID.
        std::unordered_map<PerceptionEntityID, PerceptionMemory> memories;

        // -----------------------------------------------------------------
        // Convenience methods that operate on this component's memory store
        // -----------------------------------------------------------------

        /// Record a fresh observation for an entity
        inline void Remember(PerceptionEntityID entityId, const XMFLOAT3& position, float currentTime)
        {
            if (!IsFinitePerceptionPosition(position) || !std::isfinite(currentTime))
            {
                return;
            }
            memories[entityId].Update(position, currentTime);
        }

        /// Decay all memories and prune those that have faded away
        inline void DecayAndPrune(float currentTime)
        {
            auto it = memories.begin();
            while (it != memories.end())
            {
                it->second.Decay(currentTime, memoryDecayRate);
                if (!it->second.IsValid(minConfidence))
                {
                    it = memories.erase(it);
                }
                else
                {
                    ++it;
                }
            }
        }

        /// Retrieve memory of a specific entity, or nullptr if forgotten
        inline const PerceptionMemory* GetMemory(PerceptionEntityID entityId) const
        {
            auto it = memories.find(entityId);
            if (it != memories.end())
            {
                return &it->second;
            }
            return nullptr;
        }

        /// Get the entity we are most confident about
        inline PerceptionEntityID GetMostConfidentTarget() const
        {
            PerceptionEntityID best = 0;
            float bestConf = -1.0f;
            for (const auto& [id, mem] : memories)
            {
                if (mem.confidence > bestConf)
                {
                    bestConf = mem.confidence;
                    best = id;
                }
            }
            return (bestConf > 0.0f) ? best : 0;
        }

        /// Forget everything
        inline void ClearMemories() { memories.clear(); }
    };

    // ============================================================================
    // Perception Checks
    // ============================================================================

    namespace Perception
    {

        /// Internal helpers
        namespace Detail
        {

            inline float LengthSq(const XMFLOAT3& v)
            {
                return v.x * v.x + v.y * v.y + v.z * v.z;
            }

            inline float Length(const XMFLOAT3& v)
            {
                return std::sqrt(LengthSq(v));
            }

            inline XMFLOAT3 Sub(const XMFLOAT3& a, const XMFLOAT3& b)
            {
                return XMFLOAT3(a.x - b.x, a.y - b.y, a.z - b.z);
            }

            inline float Dot(const XMFLOAT3& a, const XMFLOAT3& b)
            {
                return a.x * b.x + a.y * b.y + a.z * b.z;
            }

            inline XMFLOAT3 Normalize(const XMFLOAT3& v)
            {
                float len = Length(v);
                if (!IsFinitePerceptionPosition(v) || !std::isfinite(len) || len < 1e-6f)
                {
                    return XMFLOAT3(0.0f, 0.0f, 0.0f);
                }
                float inv = 1.0f / len;
                return XMFLOAT3(v.x * inv, v.y * inv, v.z * inv);
            }

        } // namespace Detail

        /// Vision cone check: determine whether an observer can see a target.
        ///
        /// Tests two conditions:
        /// 1. The target is within maxRange of the observer.
        /// 2. The angle between the observer's forward direction and the
        ///    direction to the target is within half the field-of-view cone.
        ///
        /// This is a pure geometric test -- it does not perform ray-casting for
        /// occlusion. For line-of-sight occlusion checks, combine this with a
        /// physics raycast in your game code.
        ///
        /// @param observerPos      Position of the observer
        /// @param observerForward  Unit forward vector of the observer (must be normalized)
        /// @param targetPos        Position of the target to check
        /// @param fovDegrees       Full cone angle of the observer's field of view, in degrees
        /// @param maxRange         Maximum sight distance
        /// @return True if the target is within the vision cone and range
        inline bool CanSee(const XMFLOAT3& observerPos, const XMFLOAT3& observerForward, const XMFLOAT3& targetPos,
                           float fovDegrees, float maxRange)
        {
            if (!IsFinitePerceptionPosition(observerPos) || !IsFinitePerceptionPosition(observerForward) ||
                !IsFinitePerceptionPosition(targetPos) || !std::isfinite(maxRange) || maxRange <= 0.0f ||
                !std::isfinite(fovDegrees) || fovDegrees <= 0.0f || fovDegrees > 360.0f)
            {
                return false;
            }

            // Double intermediates keep finite float endpoints from overflowing on subtraction or squaring.
            const double dx = static_cast<double>(targetPos.x) - observerPos.x;
            const double dy = static_cast<double>(targetPos.y) - observerPos.y;
            const double dz = static_cast<double>(targetPos.z) - observerPos.z;
            const double distance = std::sqrt(dx * dx + dy * dy + dz * dz);
            const double forwardLength = std::sqrt(static_cast<double>(observerForward.x) * observerForward.x +
                                                   static_cast<double>(observerForward.y) * observerForward.y +
                                                   static_cast<double>(observerForward.z) * observerForward.z);
            if (distance > maxRange || forwardLength < 1e-6)
            {
                return false;
            }
            if (distance < 1e-6 || fovDegrees == 360.0f)
            {
                return true;
            }
            const double dot =
                (observerForward.x * dx + observerForward.y * dy + observerForward.z * dz) / (distance * forwardLength);
            const double halfFOVRad = static_cast<double>(fovDegrees) * (XM_PI / 360.0);
            return std::clamp(dot, -1.0, 1.0) >= std::cos(halfFOVRad);
        }

        /// Hearing check: determine whether a listener can hear a sound.
        ///
        /// Performs a simple sphere-intersection test. The sound is audible if
        /// the listener is within the sound's emission radius.
        ///
        /// @param listenerPos  Position of the listener
        /// @param soundPos     Origin of the sound
        /// @param soundRadius  Maximum distance at which the sound is audible
        /// @return True if the listener is within the sound's audible radius
        inline bool CanHear(const XMFLOAT3& listenerPos, const XMFLOAT3& soundPos, float soundRadius)
        {
            if (!IsFinitePerceptionPosition(listenerPos) || !IsFinitePerceptionPosition(soundPos) ||
                !std::isfinite(soundRadius) || soundRadius <= 0.0f)
            {
                return false;
            }
            const double dx = static_cast<double>(listenerPos.x) - soundPos.x;
            const double dy = static_cast<double>(listenerPos.y) - soundPos.y;
            const double dz = static_cast<double>(listenerPos.z) - soundPos.z;
            return dx * dx + dy * dy + dz * dz <= static_cast<double>(soundRadius) * soundRadius;
        }

        /// Extended hearing check that also returns an attenuation factor.
        ///
        /// @param listenerPos   Position of the listener
        /// @param soundPos      Origin of the sound
        /// @param soundRadius   Maximum distance at which the sound is audible
        /// @param[out] loudness Normalized loudness at the listener position (1.0 at source, 0.0 at radius)
        /// @return True if the sound is audible
        inline bool CanHearWithLoudness(const XMFLOAT3& listenerPos, const XMFLOAT3& soundPos, float soundRadius,
                                        float& loudness)
        {
            loudness = 0.0f;
            if (!CanHear(listenerPos, soundPos, soundRadius))
            {
                return false;
            }
            const double dx = static_cast<double>(listenerPos.x) - soundPos.x;
            const double dy = static_cast<double>(listenerPos.y) - soundPos.y;
            const double dz = static_cast<double>(listenerPos.z) - soundPos.z;
            loudness = static_cast<float>(std::max(0.0, 1.0 - std::sqrt(dx * dx + dy * dy + dz * dz) / soundRadius));
            return true;
        }

        /// Process perception for a single entity, updating its PerceptionComponent.
        ///
        /// This is a helper that performs both sight and hearing checks against
        /// a set of potential targets and updates the component's memory map.
        /// Intended to be called once per frame per perceiving entity.
        ///
        /// @param component         The perceiver's PerceptionComponent (modified in place)
        /// @param observerPos       Position of the perceiving entity
        /// @param observerForward   Normalized forward direction of the perceiver
        /// @param currentTime       Current world time (seconds)
        /// @param targetIds         Entity IDs of potential targets
        /// @param targetPositions   Positions of potential targets (parallel with targetIds)
        /// @param soundPositions    Positions of active sounds this frame (optional)
        /// @param soundRadii        Radii of active sounds (parallel with soundPositions)
        /// @param soundSourceIds    Entity IDs that produced each sound (parallel with soundPositions)
        inline void UpdatePerception(PerceptionComponent& component, const XMFLOAT3& observerPos,
                                     const XMFLOAT3& observerForward, float currentTime,
                                     const std::vector<PerceptionEntityID>& targetIds,
                                     const std::vector<XMFLOAT3>& targetPositions,
                                     const std::vector<XMFLOAT3>& soundPositions = {},
                                     const std::vector<float>& soundRadii = {},
                                     const std::vector<PerceptionEntityID>& soundSourceIds = {})
        {
            if (!IsFinitePerceptionPosition(observerPos) || !std::isfinite(currentTime))
            {
                return;
            }
            // --- Sight checks ---
            for (size_t i = 0; i < targetIds.size() && i < targetPositions.size(); ++i)
            {
                if (CanSee(observerPos, observerForward, targetPositions[i], component.sightFOV, component.sightRange))
                {
                    component.Remember(targetIds[i], targetPositions[i], currentTime);
                }
            }

            // --- Hearing checks ---
            size_t soundCount = soundPositions.size();
            if (soundRadii.size() < soundCount)
            {
                soundCount = soundRadii.size();
            }
            if (soundSourceIds.size() < soundCount)
            {
                soundCount = soundSourceIds.size();
            }

            for (size_t i = 0; i < soundCount; ++i)
            {
                if (std::isfinite(component.hearingRange) && std::isfinite(soundRadii[i]) &&
                    CanHear(observerPos, soundPositions[i], std::min(soundRadii[i], component.hearingRange)))
                {
                    // We record the sound origin as the perceived position
                    component.Remember(soundSourceIds[i], soundPositions[i], currentTime);
                }
            }

            // --- Memory decay and pruning ---
            component.DecayAndPrune(currentTime);
        }

#ifdef SPARK_PLATFORM_WINDOWS
        // ====================================================================
        // Octree-accelerated spatial index for perception queries
        // ====================================================================

        /// @brief Spatial index that uses an Octree to accelerate perception queries.
        ///
        /// Rebuild the index each frame from all potential target positions, then
        /// call `UpdatePerceptionSpatial()` per agent to query the octree instead
        /// of iterating over every target (O(N) per agent -> O(log N) per agent).
        ///
        /// Thread-safe for concurrent reads after `Rebuild()` completes.
        class SpatialPerceptionIndex
        {
          public:
            /// Construct with world bounds. Choose bounds large enough to contain
            /// all entities that could ever be perceived.
            SpatialPerceptionIndex(const DirectX::XMFLOAT3& worldMin, const DirectX::XMFLOAT3& worldMax)
                : m_octree(worldMin, worldMax, 6 /* maxDepth */, 8 /* maxPerNode */, 2.0f /* looseness */)
            {
            }

            /// Default constructor with generous world bounds (1000 m cube).
            SpatialPerceptionIndex()
                : m_octree(DirectX::XMFLOAT3{-500.0f, -500.0f, -500.0f}, DirectX::XMFLOAT3{500.0f, 500.0f, 500.0f})
            {
            }

            /// Rebuild the octree from a set of entity positions.
            /// Call once per frame before any perception queries.
            ///
            /// @param ids        Entity IDs of potential targets.
            /// @param positions  World positions parallel with @p ids.
            /// @param halfExtent Half-size used to create a point-like AABB for each entity.
            void Rebuild(const std::vector<PerceptionEntityID>& ids, const std::vector<DirectX::XMFLOAT3>& positions,
                         float halfExtent = 0.5f)
            {
                m_octree.Clear();
                m_positions.clear();

                if (!std::isfinite(halfExtent) || halfExtent < 0.0f)
                {
                    return;
                }
                size_t count = (ids.size() < positions.size()) ? ids.size() : positions.size();
                for (size_t i = 0; i < count; ++i)
                {
                    if (!IsFinitePerceptionPosition(positions[i]))
                    {
                        continue;
                    }
                    Graphics::AABB aabb;
                    aabb.min = {positions[i].x - halfExtent, positions[i].y - halfExtent, positions[i].z - halfExtent};
                    aabb.max = {positions[i].x + halfExtent, positions[i].y + halfExtent, positions[i].z + halfExtent};
                    if (!IsFinitePerceptionPosition(aabb.min) || !IsFinitePerceptionPosition(aabb.max))
                    {
                        continue;
                    }
                    m_octree.Insert(ids[i], aabb);
                    m_positions[ids[i]] = positions[i];
                }
            }

            /// Query entities within a sphere (used for hearing range checks).
            std::vector<PerceptionEntityID> QuerySphere(const DirectX::XMFLOAT3& center, float radius) const
            {
                if (!IsFinitePerceptionPosition(center) || !std::isfinite(radius) || radius <= 0.0f)
                {
                    return {};
                }
                return m_octree.QuerySphere(center, radius);
            }

            /// Look up the stored position for an entity.
            /// @return True if found, with position written to @p outPos.
            bool GetPosition(PerceptionEntityID id, DirectX::XMFLOAT3& outPos) const
            {
                auto it = m_positions.find(id);
                if (it != m_positions.end())
                {
                    outPos = it->second;
                    return true;
                }
                return false;
            }

          private:
            Spark::Octree<PerceptionEntityID> m_octree;
            std::unordered_map<PerceptionEntityID, DirectX::XMFLOAT3> m_positions;
        };

        /// Octree-accelerated perception update for a single entity.
        ///
        /// Uses the spatial index to find nearby entities via sphere query
        /// (hearing range as the outer radius), then applies vision-cone
        /// filtering on the candidates. This replaces the O(N^2) loop with
        /// O(N * log N) total work when called once per agent.
        ///
        /// @param component         The perceiver's PerceptionComponent (modified in place).
        /// @param observerPos       Position of the perceiving entity.
        /// @param observerForward   Normalized forward direction of the perceiver.
        /// @param currentTime       Current world time (seconds).
        /// @param spatialIndex      Pre-built octree spatial index for the current frame.
        inline void UpdatePerceptionSpatial(PerceptionComponent& component, const DirectX::XMFLOAT3& observerPos,
                                            const DirectX::XMFLOAT3& observerForward, float currentTime,
                                            const SpatialPerceptionIndex& spatialIndex)
        {
            if (!IsFinitePerceptionPosition(observerPos) || !std::isfinite(currentTime))
            {
                return;
            }
            // Use the larger of sight range and hearing range as the query radius
            // to capture all potentially perceivable entities in one query.
            const float queryRadius = std::max(std::isfinite(component.sightRange) ? component.sightRange : 0.0f,
                                               std::isfinite(component.hearingRange) ? component.hearingRange : 0.0f);

            // Broad-phase: query the octree for entities within the query sphere
            auto candidates = spatialIndex.QuerySphere(observerPos, queryRadius);

            for (const auto& candidateId : candidates)
            {
                DirectX::XMFLOAT3 targetPos{};
                if (!spatialIndex.GetPosition(candidateId, targetPos))
                {
                    continue;
                }

                // Hearing check (sphere test — candidate is already within queryRadius,
                // but we need to verify against the actual hearing range)
                bool heard = CanHear(observerPos, targetPos, component.hearingRange);

                // Vision cone check
                bool seen = CanSee(observerPos, observerForward, targetPos, component.sightFOV, component.sightRange);

                if (seen || heard)
                {
                    component.Remember(candidateId, targetPos, currentTime);
                }
            }

            // Decay and prune stale memories
            component.DecayAndPrune(currentTime);
        }
#endif // SPARK_PLATFORM_WINDOWS

    } // namespace Perception

} // namespace Spark::AI
