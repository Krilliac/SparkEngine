/**
 * @file ProximityTriggerSystem.cpp
 * @brief Spatial trigger volume system implementation
 */

#include "ProximityTriggerSystem.h"
#include "../../Utils/ContainerUtils.h"
#include "../../Utils/Validate.h"

#include <cmath>

namespace Spark::World
{
    static bool IsFinitePosition(const XMFLOAT3& position)
    {
        return std::isfinite(position.x) && std::isfinite(position.y) && std::isfinite(position.z);
    }


    // ============================================================================
    // Initialization / Shutdown
    // ============================================================================

    void ProximityTriggerSystem::Initialize()
    {
        SPARK_LOG_INFO(Spark::LogCategory::Scene, "ProximityTriggerSystem::Initialize");
        m_triggers.clear();
        m_occupants.clear();
        m_nextID = 1;
    }

    void ProximityTriggerSystem::Shutdown()
    {
        SPARK_LOG_INFO(Spark::LogCategory::Scene, "ProximityTriggerSystem::Shutdown — clearing %zu triggers",
                       m_triggers.size());
        m_triggers.clear();
        m_occupants.clear();
        m_nextID = 1;
    }

    // ============================================================================
    // Trigger Creation / Removal
    // ============================================================================

    uint32_t ProximityTriggerSystem::CreateSphereTrigger(const XMFLOAT3& center, float radius, TriggerCallback onEnter,
                                                         TriggerCallback onExit)
    {
        if (!IsFinitePosition(center) || !std::isfinite(radius) || radius <= 0.0f)
        {
            return 0;
        }
        uint32_t id = m_nextID++;

        TriggerVolume trigger{};
        trigger.id = id;
        trigger.shape = TriggerShape::Sphere;
        trigger.center = center;
        trigger.radius = radius;
        trigger.onEnter = std::move(onEnter);
        trigger.onExit = std::move(onExit);

        m_triggers.emplace(id, std::move(trigger));
        m_occupants.emplace(id, std::unordered_set<uint32_t>{});

        SPARK_LOG_DEBUG(Spark::LogCategory::Scene, "CreateSphereTrigger id=%u center=(%.1f,%.1f,%.1f) radius=%.1f", id,
                        center.x, center.y, center.z, radius);
        return id;
    }

    uint32_t ProximityTriggerSystem::CreateAABBTrigger(const XMFLOAT3& center, const XMFLOAT3& halfExtents,
                                                       TriggerCallback onEnter, TriggerCallback onExit)
    {
        if (!IsFinitePosition(center) || !IsFinitePosition(halfExtents) || halfExtents.x < 0.0f ||
            halfExtents.y < 0.0f || halfExtents.z < 0.0f)
        {
            return 0;
        }
        uint32_t id = m_nextID++;

        TriggerVolume trigger{};
        trigger.id = id;
        trigger.shape = TriggerShape::AABB;
        trigger.center = center;
        trigger.halfExtents = halfExtents;
        trigger.onEnter = std::move(onEnter);
        trigger.onExit = std::move(onExit);

        m_triggers.emplace(id, std::move(trigger));
        m_occupants.emplace(id, std::unordered_set<uint32_t>{});

        SPARK_LOG_DEBUG(Spark::LogCategory::Scene,
                        "CreateAABBTrigger id=%u center=(%.1f,%.1f,%.1f) halfExtents=(%.1f,%.1f,%.1f)", id, center.x,
                        center.y, center.z, halfExtents.x, halfExtents.y, halfExtents.z);
        return id;
    }

    void ProximityTriggerSystem::RemoveTrigger(uint32_t triggerID)
    {
        m_triggers.erase(triggerID);
        m_occupants.erase(triggerID);
    }

    void ProximityTriggerSystem::EnableTrigger(uint32_t triggerID, bool enabled)
    {
        auto it = m_triggers.find(triggerID);
        if (it == m_triggers.end())
        {
            return;
        }

        it->second.enabled = enabled;

        // When disabling, snapshot callback and occupants before invoking so re-entrant
        // RemoveTrigger / EnableTrigger calls inside onExit never invalidate iterators (S4-HIGH-01).
        if (!enabled)
        {
            TriggerCallback onExit = it->second.onExit;
            std::vector<uint32_t> exitedOccupants;
            auto occIt = m_occupants.find(triggerID);
            if (occIt != m_occupants.end())
            {
                exitedOccupants.assign(occIt->second.begin(), occIt->second.end());
                occIt->second.clear();
            }

            if (onExit)
            {
                for (uint32_t entityID : exitedOccupants)
                {
                    onExit(triggerID, entityID);
                }
            }
        }
    }

    // ============================================================================
    // Per-frame Update
    // ============================================================================

    void ProximityTriggerSystem::Update(const std::vector<EntityPosition>& entityPositions)
    {
        // Callbacks are collected during the scan and fired afterwards: a callback
        // that calls RemoveTrigger/EnableTrigger (one-shot volumes do) would
        // otherwise mutate m_triggers while it is being iterated.
        struct PendingEvent
        {
            TriggerCallback callback;
            uint32_t triggerID = 0;
            uint32_t entityID = 0;
        };
        std::vector<PendingEvent> pending;

        for (auto& [triggerID, trigger] : m_triggers)
        {
            if (!trigger.enabled)
            {
                continue;
            }

            auto& currentOccupants = m_occupants[triggerID];

            // Build a set of entities currently inside this trigger
            std::unordered_set<uint32_t> nowInside;
            for (const auto& ep : entityPositions)
            {
                if (IsFinitePosition(ep.position) ? IsInsideTrigger(trigger, ep.position)
                                                  : currentOccupants.contains(ep.entityID))
                {
                    nowInside.insert(ep.entityID);
                }
            }

            // Detect entries: entities in nowInside but not in currentOccupants
            for (uint32_t entityID : nowInside)
            {
                if (!Spark::ContainerUtils::Contains(currentOccupants, entityID))
                {
                    SPARK_LOG_TRACE(Spark::LogCategory::Scene, "Trigger %u: entity %u entered", triggerID, entityID);
                    if (trigger.onEnter)
                    {
                        pending.push_back({trigger.onEnter, triggerID, entityID});
                    }
                }
            }

            // Detect exits: entities in currentOccupants but not in nowInside
            for (uint32_t entityID : currentOccupants)
            {
                if (!Spark::ContainerUtils::Contains(nowInside, entityID))
                {
                    SPARK_LOG_TRACE(Spark::LogCategory::Scene, "Trigger %u: entity %u exited", triggerID, entityID);
                    if (trigger.onExit)
                    {
                        pending.push_back({trigger.onExit, triggerID, entityID});
                    }
                }
            }

            // Update the occupant set
            currentOccupants = std::move(nowInside);
        }

        for (const auto& event : pending)
        {
            event.callback(event.triggerID, event.entityID);
        }
    }

    uint32_t ProximityTriggerSystem::GetActiveTriggerCount() const
    {
        uint32_t count = 0;
        for (const auto& [id, trigger] : m_triggers)
        {
            if (trigger.enabled)
            {
                ++count;
            }
        }
        return count;
    }

    // ============================================================================
    // Overlap Testing
    // ============================================================================

    bool ProximityTriggerSystem::IsInsideTrigger(const TriggerVolume& trigger, const XMFLOAT3& position)
    {
        switch (trigger.shape)
        {
        case TriggerShape::Sphere:
        {
            const double dx = static_cast<double>(position.x) - trigger.center.x;
            const double dy = static_cast<double>(position.y) - trigger.center.y;
            const double dz = static_cast<double>(position.z) - trigger.center.z;
            const double distSq = dx * dx + dy * dy + dz * dz;
            return distSq <= static_cast<double>(trigger.radius) * trigger.radius;
        }

        case TriggerShape::AABB:
        {
            float dx = std::abs(position.x - trigger.center.x);
            float dy = std::abs(position.y - trigger.center.y);
            float dz = std::abs(position.z - trigger.center.z);
            return dx <= trigger.halfExtents.x && dy <= trigger.halfExtents.y && dz <= trigger.halfExtents.z;
        }

        default:
            return false;
        }
    }

} // namespace Spark::World
