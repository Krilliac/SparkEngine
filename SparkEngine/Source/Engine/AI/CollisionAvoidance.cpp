/**
 * @file CollisionAvoidance.cpp
 * @brief Implementation of the simplified ORCA collision avoidance system
 */

#include <numbers>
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

    static bool IsFiniteAvoidanceVector(const XMFLOAT3& value)
    {
        return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
    }

    static float Length2D(float x, float z)
    {
        return std::hypot(x, z);
    }

    /// Clamp a 2D velocity vector to a maximum magnitude
    static void ClampSpeed(float& vx, float& vz, float maxSpeed)
    {
        if (!std::isfinite(vx) || !std::isfinite(vz) || !std::isfinite(maxSpeed) || maxSpeed < 0.0f)
        {
            vx = 0.0f;
            vz = 0.0f;
            return;
        }
        const double speed = std::hypot(static_cast<double>(vx), static_cast<double>(vz));
        if (speed > maxSpeed)
        {
            const double scale = maxSpeed / speed;
            vx = static_cast<float>(vx * scale);
            vz = static_cast<float>(vz * scale);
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
        if (!m_initialized || !std::isfinite(radius) || radius <= 0.0f || !std::isfinite(maxSpeed) || maxSpeed < 0.0f)
        {
            return;
        }

        AvoidanceAgent agent{};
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
            it->second.preferredVelocity = IsFiniteAvoidanceVector(velocity) ? velocity : XMFLOAT3{0.0f, 0.0f, 0.0f};
        }
    }

    void CollisionAvoidanceSystem::UpdateAgentState(uint32_t entityID, const XMFLOAT3& position,
                                                    const XMFLOAT3& currentVelocity)
    {
        auto it = m_agents.find(entityID);
        if (it != m_agents.end() && IsFiniteAvoidanceVector(position) && IsFiniteAvoidanceVector(currentVelocity))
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

        if (!m_initialized || m_agents.empty() || !std::isfinite(deltaTime) || deltaTime < 0.0f)
        {
            return results;
        }

        // Const solves share no writable system state. Each calling thread owns its reusable scratch,
        // with capacity growing only to the largest crowd solved on that thread. Registration and
        // state updates remain game-thread operations and must finish before concurrent const solves.
        struct CellEntry
        {
            uint64_t key = 0;
            size_t index = 0;
        };
        thread_local std::vector<const AvoidanceAgent*> agentList;
        thread_local std::vector<CellEntry> spatialCells;
        agentList.clear();
        spatialCells.clear();
        agentList.reserve(m_agents.size());
        spatialCells.reserve(m_agents.size());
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
            constexpr auto kMinCell = static_cast<double>(std::numeric_limits<int32_t>::min() + 1);
            constexpr auto kMaxCell = static_cast<double>(std::numeric_limits<int32_t>::max() - 1);
            return static_cast<int32_t>(std::clamp(scaled, kMinCell, kMaxCell));
        };
        auto packCell = [](int32_t cx, int32_t cz) -> uint64_t
        { return (static_cast<uint64_t>(static_cast<uint32_t>(cx)) << 32) | static_cast<uint32_t>(cz); };

        // Sorting flat cells avoids allocating one bucket vector per occupied cell every frame.
        for (size_t i = 0; i < agentList.size(); ++i)
        {
            const auto& a = *agentList[i];
            const int32_t cx = quantizeCell(a.position.x);
            const int32_t cz = quantizeCell(a.position.z);
            spatialCells.push_back({packCell(cx, cz), i});
        }

        std::sort(spatialCells.begin(), spatialCells.end(), [](const CellEntry& a, const CellEntry& b)
                  { return a.key < b.key || (a.key == b.key && a.index < b.index); });

        const float timeHorizon = (deltaTime > 0.0f) ? std::clamp(deltaTime, 1.0f / 30.0f, 0.1f) * 30.0f : 2.0f;
        const float interactionRangeSq = kInteractionRange * kInteractionRange;

        // For each agent, accumulate avoidance adjustments from agents in the 3x3 cell neighborhood
        for (size_t i = 0; i < agentList.size(); ++i)
        {
            const auto& self = *agentList[i];

            float safeVx = self.preferredVelocity.x;
            float safeVz = self.preferredVelocity.z;
            ClampSpeed(safeVx, safeVz, self.maxSpeed);

            const int32_t baseCx = quantizeCell(self.position.x);
            const int32_t baseCz = quantizeCell(self.position.z);

            for (int32_t dcx = -1; dcx <= 1; ++dcx)
            {
                for (int32_t dcz = -1; dcz <= 1; ++dcz)
                {
                    const uint64_t key = packCell(baseCx + dcx, baseCz + dcz);
                    auto cellIt =
                        std::lower_bound(spatialCells.begin(), spatialCells.end(), key,
                                         [](const CellEntry& cell, uint64_t value) { return cell.key < value; });
                    for (; cellIt != spatialCells.end() && cellIt->key == key; ++cellIt)
                    {
                        const size_t j = cellIt->index;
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
                            const uint32_t first = std::min(self.entityID, other.entityID);
                            const uint32_t second = std::max(self.entityID, other.entityID);
                            const float angle = static_cast<float>((first ^ (second * 2654435761u)) & 0xFFu) *
                                                (std::numbers::pi_v<float> / 128.0f);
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

                        if (distToVo <= 0.0001f)
                        {
                            // At the VO center, use the pair's opposite lateral axes.
                            const float push = scaledRadius * 0.5f;
                            safeVx -= (relPosZ / dist) * push;
                            safeVz += (relPosX / dist) * push;
                        }
                        else if (distToVo < scaledRadius)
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
            float safeVy = self.preferredVelocity.y;
            const double speed =
                std::hypot(static_cast<double>(safeVx), static_cast<double>(safeVy), static_cast<double>(safeVz));
            if (speed > self.maxSpeed)
            {
                const double scale = self.maxSpeed / speed;
                safeVx = static_cast<float>(safeVx * scale);
                safeVy = static_cast<float>(safeVy * scale);
                safeVz = static_cast<float>(safeVz * scale);
            }

            AvoidanceResult result{};
            result.entityID = self.entityID;
            result.safeVelocity = {safeVx, safeVy, safeVz};
            results.push_back(result);
        }

        agentList.clear();
        spatialCells.clear();
        return results;
    }

} // namespace Spark::AI
