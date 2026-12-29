/**
 * @file CollisionAvoidance.cpp
 * @brief Implementation of the simplified ORCA collision avoidance system
 */

#include "CollisionAvoidance.h"
#include "../../Utils/Validate.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace Spark::AI
{

    // =========================================================================
    // Helpers
    // =========================================================================

    static float Dot2D(float ax, float az, float bx, float bz)
    {
        return ax * bx + az * bz;
    }

    static float Length2D(float x, float z)
    {
        return std::sqrt(x * x + z * z);
    }

    /// Clamp a 2D velocity vector to a maximum magnitude
    static void ClampSpeed(float& vx, float& vz, float maxSpeed)
    {
        float speed = Length2D(vx, vz);
        if (speed > maxSpeed && speed > 0.0001f)
        {
            float scale = maxSpeed / speed;
            vx *= scale;
            vz *= scale;
        }
    }

    // =========================================================================
    // Lifecycle
    // =========================================================================

    void CollisionAvoidanceSystem::Initialize()
    {
        SPARK_LOG_INFO(Spark::LogCategory::AI, "CollisionAvoidanceSystem::Initialize");
        m_agents.clear();
        m_initialized = true;
    }

    void CollisionAvoidanceSystem::Shutdown()
    {
        m_agents.clear();
        m_initialized = false;
    }

    // =========================================================================
    // Agent Registration
    // =========================================================================

    void CollisionAvoidanceSystem::RegisterAgent(uint32_t entityID, float radius, float maxSpeed)
    {
        if (!m_initialized)
        {
            return;
        }

        AvoidanceAgent agent;
        agent.entityID = entityID;
        agent.radius = radius;
        agent.maxSpeed = maxSpeed;
        m_agents[entityID] = agent;

        SPARK_LOG_DEBUG(Spark::LogCategory::AI, "CollisionAvoidance: registered agent %u (radius=%.2f, maxSpeed=%.2f)",
                        entityID, radius, maxSpeed);
    }

    void CollisionAvoidanceSystem::UnregisterAgent(uint32_t entityID)
    {
        SPARK_LOG_DEBUG(Spark::LogCategory::AI, "CollisionAvoidance: unregistered agent %u", entityID);
        m_agents.erase(entityID);
    }

    void CollisionAvoidanceSystem::SetPreferredVelocity(uint32_t entityID, const XMFLOAT3& velocity)
    {
        auto it = m_agents.find(entityID);
        if (it != m_agents.end())
        {
            it->second.preferredVelocity = velocity;
        }
    }

    void CollisionAvoidanceSystem::UpdateAgentState(uint32_t entityID, const XMFLOAT3& position,
                                                    const XMFLOAT3& currentVelocity)
    {
        auto it = m_agents.find(entityID);
        if (it != m_agents.end())
        {
            it->second.position = position;
            it->second.velocity = currentVelocity;
        }
    }

    bool CollisionAvoidanceSystem::HasAgent(uint32_t entityID) const
    {
        return m_agents.contains(entityID);
    }

    // =========================================================================
    // ORCA Solver
    // =========================================================================

    std::vector<AvoidanceResult> CollisionAvoidanceSystem::Solve(float deltaTime) const
    {
        std::vector<AvoidanceResult> results;
        results.reserve(m_agents.size());

        if (!m_initialized || m_agents.empty())
        {
            return results;
        }

        // Collect agents into a flat deterministic list and index into a 2D spatial hash grid
        // of cell size kInteractionRange so crowd avoidance scales in O(N) instead of O(N^2).
        std::vector<const AvoidanceAgent*> agentList;
        agentList.reserve(m_agents.size());
        for (const auto& [id, agent] : m_agents)
        {
            (void)id;
            agentList.push_back(&agent);
        }
        std::sort(agentList.begin(), agentList.end(),
                  [](const AvoidanceAgent* a, const AvoidanceAgent* b) { return a->entityID < b->entityID; });

        const float invCellSize = 1.0f / std::max(0.1f, kInteractionRange);
        auto quantizeCell = [invCellSize](float coord) noexcept -> int32_t
        {
            const double scaled = std::floor(static_cast<double>(coord) * static_cast<double>(invCellSize));
            if (!std::isfinite(scaled))
            {
                return 0;
            }
            constexpr double kMinCell = static_cast<double>(std::numeric_limits<int32_t>::min() + 1);
            constexpr double kMaxCell = static_cast<double>(std::numeric_limits<int32_t>::max() - 1);
            return static_cast<int32_t>(std::clamp(scaled, kMinCell, kMaxCell));
        };
        auto packCell = [](int32_t cx, int32_t cz) -> uint64_t
        { return (static_cast<uint64_t>(static_cast<uint32_t>(cx)) << 32) | static_cast<uint32_t>(cz); };

        std::unordered_map<uint64_t, std::vector<size_t>> spatialBuckets;
        spatialBuckets.reserve(agentList.size());
        for (size_t i = 0; i < agentList.size(); ++i)
        {
            const auto& a = *agentList[i];
            const int32_t cx = quantizeCell(a.position.x);
            const int32_t cz = quantizeCell(a.position.z);
            spatialBuckets[packCell(cx, cz)].push_back(i);
        }

        const float timeHorizon = (deltaTime > 0.0f) ? std::clamp(deltaTime * 30.0f, 1.0f, 3.0f) : 2.0f;
        const float interactionRangeSq = kInteractionRange * kInteractionRange;

        // For each agent, accumulate avoidance adjustments from agents in the 3x3 cell neighborhood
        for (size_t i = 0; i < agentList.size(); ++i)
        {
            const auto& self = *agentList[i];

            float safeVx = self.preferredVelocity.x;
            float safeVz = self.preferredVelocity.z;

            const int32_t baseCx = quantizeCell(self.position.x);
            const int32_t baseCz = quantizeCell(self.position.z);

            for (int32_t dcx = -1; dcx <= 1; ++dcx)
            {
                for (int32_t dcz = -1; dcz <= 1; ++dcz)
                {
                    auto bucketIt = spatialBuckets.find(packCell(baseCx + dcx, baseCz + dcz));
                    if (bucketIt == spatialBuckets.end())
                    {
                        continue;
                    }

                    for (size_t j : bucketIt->second)
                    {
                        if (i == j)
                        {
                            continue;
                        }

                        const auto& other = *agentList[j];

                        float relPosX = other.position.x - self.position.x;
                        float relPosZ = other.position.z - self.position.z;
                        float distSq = relPosX * relPosX + relPosZ * relPosZ;

                        if (distSq > interactionRangeSq)
                        {
                            continue;
                        }

                        float combinedRadius = self.radius + other.radius;
                        float dist = std::sqrt(distSq);

                        // Exact or near-zero overlap (e.g. co-spawned agents): deterministic opposite push
                        if (dist <= 0.0001f)
                        {
                            const float angle =
                                static_cast<float>((self.entityID ^ (other.entityID * 2654435761u)) & 0xFFu) *
                                (3.14159265f / 128.0f);
                            const float sign = (self.entityID < other.entityID) ? -1.0f : 1.0f;
                            const float pushStrength = combinedRadius * 2.0f;
                            safeVx += sign * std::cos(angle) * pushStrength;
                            safeVz += sign * std::sin(angle) * pushStrength;
                            continue;
                        }

                        // If agents are overlapping, push directly apart
                        if (dist < combinedRadius)
                        {
                            float pushStrength = (combinedRadius - dist) * 2.0f;
                            float invDist = 1.0f / dist;
                            safeVx -= relPosX * invDist * pushStrength;
                            safeVz -= relPosZ * invDist * pushStrength;
                            continue;
                        }

                        // Simplified ORCA: compute the velocity obstacle from other agent.
                        float relVelX = self.preferredVelocity.x - other.velocity.x;
                        float relVelZ = self.preferredVelocity.z - other.velocity.z;

                        float scaledRelPosX = relPosX / timeHorizon;
                        float scaledRelPosZ = relPosZ / timeHorizon;
                        float scaledRadius = combinedRadius / timeHorizon;

                        float toVoX = relVelX - scaledRelPosX;
                        float toVoZ = relVelZ - scaledRelPosZ;
                        float distToVo = Length2D(toVoX, toVoZ);

                        if (distToVo < scaledRadius && distToVo > 0.0001f)
                        {
                            float penetration = scaledRadius - distToVo;
                            float invDistVo = 1.0f / distToVo;
                            safeVx += toVoX * invDistVo * penetration * 0.5f;
                            safeVz += toVoZ * invDistVo * penetration * 0.5f;
                        }
                    }
                }
            }

            // Clamp to max speed
            ClampSpeed(safeVx, safeVz, self.maxSpeed);

            AvoidanceResult result;
            result.entityID = self.entityID;
            result.safeVelocity = {safeVx, self.preferredVelocity.y, safeVz};
            results.push_back(result);
        }

        return results;
    }

} // namespace Spark::AI
