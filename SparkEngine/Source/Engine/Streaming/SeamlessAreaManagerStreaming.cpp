/**
 * @file SeamlessAreaManagerStreaming.cpp
 * @brief Prediction and streaming logic for SeamlessAreaManager
 *
 * Uses player velocity and camera direction to predict future position,
 * then pre-loads areas along the predicted path. Areas beyond the unload
 * radius are released to free memory.
 */

#include "SeamlessAreaManager.h"
#include "AreaAssetLoader.h"
#include "../../Core/FaultIsolation.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace Spark::Streaming
{

    // ========================================================================
    // Prediction
    // ========================================================================

    XMFLOAT3 SeamlessAreaManager::PredictFuturePosition() const
    {
        std::lock_guard<std::mutex> lock(m_playerMutex);

        // Extrapolate using velocity * lookahead, biased toward camera direction
        double vx = m_playerVelocity.x;
        double vy = m_playerVelocity.y;
        double vz = m_playerVelocity.z;

        const double speed = std::hypot(vx, vy, vz);

        // If the player is nearly stationary, predict along camera direction
        // with a small default speed to still pre-load what they're looking at
        constexpr float MIN_SPEED = 0.5f;
        constexpr float CAMERA_BIAS_SPEED = 5.0f;
        if (speed < MIN_SPEED)
        {
            vx = static_cast<double>(m_cameraDirection.x) * CAMERA_BIAS_SPEED;
            vy = static_cast<double>(m_cameraDirection.y) * CAMERA_BIAS_SPEED;
            vz = static_cast<double>(m_cameraDirection.z) * CAMERA_BIAS_SPEED;
        }

        const auto predict = [this](float position, double velocity)
        {
            const double value = static_cast<double>(position) + velocity * m_config.lookaheadTime;
            const double limit = std::numeric_limits<float>::max();
            return static_cast<float>(std::clamp(value, -limit, limit));
        };
        return XMFLOAT3{predict(m_playerPosition.x, vx), predict(m_playerPosition.y, vy),
                        predict(m_playerPosition.z, vz)};
    }

    float SeamlessAreaManager::DistanceToArea(const XMFLOAT3& point, const AreaDefinition& area) const
    {
        // Signed distance from point to AABB (0 if inside)
        const double dx = std::max(0.0, std::max(static_cast<double>(area.boundsMin.x) - point.x,
                                                 static_cast<double>(point.x) - area.boundsMax.x));
        const double dy = std::max(0.0, std::max(static_cast<double>(area.boundsMin.y) - point.y,
                                                 static_cast<double>(point.y) - area.boundsMax.y));
        const double dz = std::max(0.0, std::max(static_cast<double>(area.boundsMin.z) - point.z,
                                                 static_cast<double>(point.z) - area.boundsMax.z));
        return static_cast<float>(
            std::min(std::hypot(dx, dy, dz), static_cast<double>(std::numeric_limits<float>::max())));
    }

    SeamlessAreaManager::DirectionalSnapshot SeamlessAreaManager::SnapshotPlayerDirection() const
    {
        DirectionalSnapshot snap{};
        std::lock_guard<std::mutex> lock(m_playerMutex);
        snap.position = m_playerPosition;
        const double speed =
            std::hypot(static_cast<double>(m_playerVelocity.x), static_cast<double>(m_playerVelocity.y),
                       static_cast<double>(m_playerVelocity.z));
        if (speed > 0.5)
        {
            snap.direction = {static_cast<float>(m_playerVelocity.x / speed),
                              static_cast<float>(m_playerVelocity.y / speed),
                              static_cast<float>(m_playerVelocity.z / speed)};
        }
        else
        {
            const double length =
                std::hypot(static_cast<double>(m_cameraDirection.x), static_cast<double>(m_cameraDirection.y),
                           static_cast<double>(m_cameraDirection.z));
            if (length > 0.0)
            {
                snap.direction = {static_cast<float>(m_cameraDirection.x / length),
                                  static_cast<float>(m_cameraDirection.y / length),
                                  static_cast<float>(m_cameraDirection.z / length)};
            }
        }
        snap.valid =
            speed > 0.5 || m_cameraDirection.x != 0.0f || m_cameraDirection.y != 0.0f || m_cameraDirection.z != 0.0f;
        return snap;
    }

    float SeamlessAreaManager::DirectionalEffectiveDistance(float rawDistance, const AreaDefinition& area,
                                                            const DirectionalSnapshot& snap) const
    {
        if (m_config.directionalBias <= 0.0f || rawDistance <= 0.0f || !snap.valid)
        {
            return rawDistance;
        }

        // Vector from player to area centre
        const double cx = 0.5 * (static_cast<double>(area.boundsMin.x) + area.boundsMax.x);
        const double cy = 0.5 * (static_cast<double>(area.boundsMin.y) + area.boundsMax.y);
        const double cz = 0.5 * (static_cast<double>(area.boundsMin.z) + area.boundsMax.z);
        const double vx = cx - snap.position.x;
        const double vy = cy - snap.position.y;
        const double vz = cz - snap.position.z;
        const double vlen = std::hypot(vx, vy, vz);
        if (vlen < 1e-4f)
        {
            return rawDistance;
        }

        const float dot =
            static_cast<float>((snap.direction.x * vx + snap.direction.y * vy + snap.direction.z * vz) / vlen);
        if (dot < m_config.directionalDotThreshold)
        {
            return rawDistance;
        }

        // Map dot in [threshold, 1] to bias in [0, directionalBias].
        const float t =
            (dot - m_config.directionalDotThreshold) / std::max(1e-4f, 1.0f - m_config.directionalDotThreshold);
        const float reduction = std::clamp(m_config.directionalBias * t, 0.0f, 0.95f);
        return rawDistance * (1.0f - reduction);
    }

    AreaID SeamlessAreaManager::FindContainingArea(const XMFLOAT3& point) const
    {
        for (const auto& [id, area] : m_areas)
        {
            const auto& min = area.definition.boundsMin;
            const auto& max = area.definition.boundsMax;
            if (point.x >= min.x && point.x <= max.x && point.y >= min.y && point.y <= max.y && point.z >= min.z &&
                point.z <= max.z)
            {
                return id;
            }
        }
        return INVALID_AREA_ID;
    }

    // ========================================================================
    // Streaming Logic
    // ========================================================================

    void SeamlessAreaManager::UpdateAreaDistances()
    {
        XMFLOAT3 playerPos{};
        XMFLOAT3 playerVel{};
        {
            std::lock_guard<std::mutex> lock(m_playerMutex);
            playerPos = m_playerPosition;
            playerVel = m_playerVelocity;
        }

        const double speed = std::hypot(static_cast<double>(playerVel.x), static_cast<double>(playerVel.y),
                                        static_cast<double>(playerVel.z));

        for (auto& [id, area] : m_areas)
        {
            area.distanceToPlayer = DistanceToArea(playerPos, area.definition);

            // Estimate time until the player enters this area
            if (area.distanceToPlayer <= 0.0f)
            {
                area.predictedArrivalTime = 0.0f; // Already inside
            }
            else if (speed > 0.1f)
            {
                area.predictedArrivalTime = static_cast<float>(
                    std::min(area.distanceToPlayer / speed, static_cast<double>(std::numeric_limits<float>::max())));
            }
            else
            {
                area.predictedArrivalTime = std::numeric_limits<float>::max();
            }
        }
    }

    void SeamlessAreaManager::ProcessLoadQueue()
    {
        const uint64_t generation = m_lifecycleGeneration;
        XMFLOAT3 predicted = PredictFuturePosition();

        // Snapshot player direction once for this tick. SetPlayerState() may run
        // on other threads, so we must not let live state mutate during sort —
        // doing so would break std::sort's strict-weak-ordering guarantee.
        const DirectionalSnapshot snap = SnapshotPlayerDirection();

        // Build a sorted list of areas that should be loaded, paired with their
        // pre-computed sort key (priority + biased distance).
        struct Candidate
        {
            AreaID id;
            int priority;
            float effectiveDistance;
        };
        std::vector<Candidate> candidates;
        candidates.reserve(m_areas.size());

        for (auto& [id, area] : m_areas)
        {
            if (area.state != AreaState::Unloaded)
            {
                continue;
            }

            // Check if within load radius from either current or predicted position.
            // Areas along the movement direction get a reduced effective distance
            // so they preload even if slightly beyond the raw radius.
            float distCurrent = area.distanceToPlayer;
            float distPredicted = DistanceToArea(predicted, area.definition);
            float biased = DirectionalEffectiveDistance(std::min(distCurrent, distPredicted), area.definition, snap);

            if (m_failedAreaIds.contains(id))
            {
                if (biased > m_config.unloadRadius)
                {
                    m_failedAreaIds.erase(id);
                }
                else
                {
                    continue;
                }
            }

            if (biased <= m_config.loadRadius)
            {
                candidates.push_back({id, area.definition.priority,
                                      DirectionalEffectiveDistance(area.distanceToPlayer, area.definition, snap)});
            }
        }

        // Sort by priority (descending), then by precomputed distance (ascending).
        // Comparator is now a pure function of the Candidate struct — strict weak
        // ordering holds regardless of concurrent SetPlayerState() calls.
        std::sort(candidates.begin(), candidates.end(),
                  [](const Candidate& a, const Candidate& b)
                  {
                      if (a.priority != b.priority)
                      {
                          return a.priority > b.priority;
                      }
                      if (a.effectiveDistance != b.effectiveDistance)
                      {
                          return a.effectiveDistance < b.effectiveDistance;
                      }
                      return a.id < b.id;
                  });

        m_loadQueue.clear();
        m_loadQueue.reserve(candidates.size());
        for (const Candidate& c : candidates)
        {
            m_loadQueue.push_back(c.id);
        }

        // Start loading up to the concurrent limit
        // Candidates are local so callbacks can unregister areas or shut down safely.
        for (const Candidate& candidate : candidates)
        {
            if (!m_initialized || generation != m_lifecycleGeneration ||
                m_activeLoadCount >= m_config.maxConcurrentLoads)
            {
                break;
            }

            const AreaID id = candidate.id;
            auto areaIt = m_areas.find(id);
            if (areaIt == m_areas.end())
            {
                continue;
            }
            auto& area = areaIt->second;
            ++m_activeLoadCount;
            TransitionAreaState(area, AreaState::Loading);
            areaIt = m_areas.find(id);
            if (!m_initialized || generation != m_lifecycleGeneration || areaIt == m_areas.end() ||
                areaIt->second.state != AreaState::Loading)
            {
                continue;
            }

            // Submit async load via AreaAssetLoader — callback fires when done
            m_assetLoader.BeginAreaLoad(id,
                                        [this, generation](AreaID loadedId)
                                        {
                                            if (!m_initialized || generation != m_lifecycleGeneration)
                                            {
                                                return;
                                            }
                                            auto it = m_areas.find(loadedId);
                                            if (it != m_areas.end() && it->second.state == AreaState::Loading)
                                            {
                                                if (m_activeLoadCount > 0)
                                                {
                                                    --m_activeLoadCount;
                                                }
                                                if (m_assetLoader.DidAreaLoadFail(loadedId))
                                                {
                                                    m_failedAreaIds.insert(loadedId);
                                                    m_assetLoader.BeginAreaUnload(loadedId, {});
                                                    TransitionAreaState(it->second, AreaState::Unloaded);
                                                }
                                                else
                                                {
                                                    m_failedAreaIds.erase(loadedId);
                                                    m_loadedAreaIds.push_back(loadedId);
                                                    TransitionAreaState(it->second, AreaState::Loaded);
                                                }
                                            }
                                        });
        }
    }

    void SeamlessAreaManager::ProcessUnloadQueue()
    {
        const uint64_t generation = m_lifecycleGeneration;
        const XMFLOAT3 predicted = PredictFuturePosition();
        const DirectionalSnapshot snap = SnapshotPlayerDirection();
        const auto loadedIds = m_loadedAreaIds;
        // Unload areas that are beyond the unload radius
        for (AreaID id : loadedIds)
        {
            if (!m_initialized || generation != m_lifecycleGeneration)
            {
                return;
            }
            auto areaIt = m_areas.find(id);
            if (areaIt == m_areas.end())
            {
                std::erase(m_loadedAreaIds, id);
                continue;
            }

            auto& area = areaIt->second;
            // Match the load metric so a forward preload cannot unload in the
            // same tick solely because its raw distance exceeds the outer radius.
            const float distance = DirectionalEffectiveDistance(
                std::min(area.distanceToPlayer, DistanceToArea(predicted, area.definition)), area.definition, snap);
            if (distance > m_config.unloadRadius && id != m_currentAreaId)
            {
                std::erase(m_loadedAreaIds, id);
                m_assetLoader.BeginAreaUnload(id, {});
                TransitionAreaState(area, AreaState::Unloading);
                areaIt = m_areas.find(id);
                if (m_initialized && generation == m_lifecycleGeneration && areaIt != m_areas.end() &&
                    areaIt->second.state == AreaState::Unloading)
                {
                    TransitionAreaState(areaIt->second, AreaState::Unloaded);
                }
            }
        }
    }

    void SeamlessAreaManager::TransitionAreaState(ManagedArea& area, AreaState newState)
    {
        area.state = newState;
        const AreaID id = area.definition.areaId;
        const uint64_t generation = m_lifecycleGeneration;
        // Callbacks may unregister this area, add callbacks, or reset the world.
        const auto callbacks = m_stateCallbacks;
        for (const auto& callback : callbacks)
        {
            if (generation != m_lifecycleGeneration)
            {
                return;
            }
            SPARK_GUARDED_UPDATE("SeamlessArea:StateCallback", "Streaming", { callback(id, newState); });
        }
    }

} // namespace Spark::Streaming
