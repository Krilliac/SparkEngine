/**
 * @file SeamlessAreaManager.cpp
 * @brief Predictive asset streaming implementation
 *
 * Uses player velocity and camera direction to predict future position,
 * then pre-loads areas along the predicted path. Areas beyond the unload
 * radius are released to free memory.
 */

#include "SeamlessAreaManager.h"
#include "DirectStorageLoader.h"
#include "../../Core/FaultIsolation.h"
#include "../../Utils/DebugHookManager.h"
#include "../../Utils/LogMacros.h"
#include "../../Utils/SparkConsole.h"
#include "../../Utils/Validate.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <iterator>
#include <limits>
#include <utility>

namespace Spark::Streaming
{
    namespace
    {
        bool IsFinite(const XMFLOAT3& value)
        {
            return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
        }

        bool IsValidArea(const AreaDefinition& def)
        {
            return def.areaId != INVALID_AREA_ID && IsFinite(def.boundsMin) && IsFinite(def.boundsMax) &&
                   def.boundsMin.x <= def.boundsMax.x && def.boundsMin.y <= def.boundsMax.y &&
                   def.boundsMin.z <= def.boundsMax.z;
        }
    } // namespace

#if defined(_WIN32)
    SeamlessAreaManager& SeamlessAreaManager::GetInstance()
    {
        static SeamlessAreaManager instance;
        return instance;
    }
#endif

    // ========================================================================
    // Lifecycle
    // ========================================================================

    void SeamlessAreaManager::Initialize()
    {
        SPARK_DEBUG_HOOK_SYSTEM(SystemPreInit, "Streaming", 0.0);
        if (m_initialized)
        {
            SPARK_LOG_WARN(Spark::LogCategory::Scene, "SeamlessAreaManager already initialized");
            return;
        }
        SPARK_LOG_INFO(Spark::LogCategory::Scene, "SeamlessAreaManager::Initialize");
        ++m_lifecycleGeneration;

        // Module OnLoad can precede this stage. Registration already created
        // unloaded areas and seeded their manifests, history and rollback stacks.
        // Only transient scheduling state belongs to this initialization.
        m_loadedAreaIds.clear();
        m_loadQueue.clear();
        m_failedAreaIds.clear();
        m_currentAreaId = INVALID_AREA_ID;
        m_activeLoadCount = 0;
        m_timeSinceLastUpdate = 0.0f;

        // Initialize DirectStorageLoader for async I/O
        DirectStorageLoader::GetInstance().Initialize();

        // Initialize the asset loader bridge
        m_assetLoader.Initialize();

        m_initialized = true;

        Spark::SimpleConsole::GetInstance().LogInfo("[SeamlessAreaManager] Initialized");
        SPARK_DEBUG_HOOK_SYSTEM(SystemPostInit, "Streaming", 0.0);
    }

    void SeamlessAreaManager::Update(float dt)
    {
        SPARK_DEBUG_HOOK_SYSTEM(SystemPreUpdate, "Streaming", 0.0);
        if (!m_initialized || !std::isfinite(dt) || dt < 0.0f)
        {
            return;
        }

        // Poll async I/O completions every frame (not gated by updateInterval)
        const uint64_t generation = m_lifecycleGeneration;
        m_assetLoader.Update();
        if (!m_initialized || generation != m_lifecycleGeneration)
        {
            return;
        }

        m_timeSinceLastUpdate = static_cast<float>(
            std::min(static_cast<double>(m_timeSinceLastUpdate) + dt, static_cast<double>(m_config.updateInterval)));
        if (m_timeSinceLastUpdate < m_config.updateInterval)
        {
            SPARK_DEBUG_HOOK_SYSTEM(SystemPostUpdate, "Streaming", 0.0);
            return;
        }
        m_timeSinceLastUpdate = 0.0f;

        // Determine which area the player is currently in
        XMFLOAT3 playerPos{};
        {
            std::lock_guard<std::mutex> lock(m_playerMutex);
            playerPos = m_playerPosition;
        }
        m_currentAreaId = FindContainingArea(playerPos);

        // Update distances from player (and predicted position) to each area
        UpdateAreaDistances();

        // Queue areas that are within load range but not yet loaded
        ProcessLoadQueue();
        if (!m_initialized || generation != m_lifecycleGeneration)
        {
            return;
        }

        // Unload areas that are beyond the unload radius
        ProcessUnloadQueue();
        SPARK_DEBUG_HOOK_SYSTEM(SystemPostUpdate, "Streaming", 0.0);
    }

    void SeamlessAreaManager::Shutdown()
    {
        SPARK_DEBUG_HOOK_SYSTEM(SystemPreShutdown, "Streaming", 0.0);
        const bool wasInitialized = m_initialized;
        // Disable callbacks before retiring requests. Shutdown does not publish state
        // notifications that could re-enter the manager while its areas are erased.
        m_initialized = false;
        ++m_lifecycleGeneration;
        m_assetLoader.Shutdown();
        if (wasInitialized)
        {
            DirectStorageLoader::GetInstance().Shutdown();
        }

        m_areas.clear();
        m_moduleRegistrations.clear();
        m_loadedAreaIds.clear();
        m_loadQueue.clear();
        m_failedAreaIds.clear();
        m_registeredHistory.clear();
        m_stateCallbacks.clear();
        m_activeLoadCount = 0;
        m_currentAreaId = INVALID_AREA_ID;
        m_timeSinceLastUpdate = 0.0f;
        m_config = StreamingConfig{};
        {
            std::lock_guard<std::mutex> lock(m_playerMutex);
            m_playerPosition = {0, 0, 0};
            m_playerVelocity = {0, 0, 0};
            m_cameraDirection = {0, 0, 1};
        }

        Spark::SimpleConsole::GetInstance().LogInfo("[SeamlessAreaManager] Shutdown");
        SPARK_DEBUG_HOOK_SYSTEM(SystemPostShutdown, "Streaming", 0.0);
    }

    // ========================================================================
    // Area Registration
    // ========================================================================

    void SeamlessAreaManager::RegisterArea(const AreaDefinition& def)
    {
        if (!IsValidArea(def))
        {
            return;
        }
        auto existingIt = m_areas.find(def.areaId);
        if (existingIt != m_areas.end())
        {
            const bool wasLoading = (existingIt->second.state == AreaState::Loading);
            m_assetLoader.BeginAreaUnload(def.areaId, {});
            if (wasLoading && m_activeLoadCount > 0)
            {
                --m_activeLoadCount;
            }
            std::erase(m_loadedAreaIds, def.areaId);
            std::erase(m_loadQueue, def.areaId);
        }

        ManagedArea managed{};
        managed.definition = def;
        managed.state = AreaState::Unloaded;
        m_areas[def.areaId] = std::move(managed);
        m_failedAreaIds.erase(def.areaId);
        m_registeredHistory.insert(def.areaId);
    }

    void SeamlessAreaManager::RegisterArea(const AreaDefinition& def, SceneManifest manifest)
    {
        if (!IsValidArea(def))
        {
            return;
        }
        RegisterArea(def);
        m_assetLoader.SetManifest(def.areaId, std::move(manifest));
    }

    void SeamlessAreaManager::SetManifest(AreaID areaId, SceneManifest manifest)
    {
        m_failedAreaIds.erase(areaId);
        m_assetLoader.SetManifest(areaId, std::move(manifest));
    }

    SeamlessAreaManager::ScopedRegistrationOwner::ScopedRegistrationOwner(SeamlessAreaManager& manager,
                                                                          std::string owner)
        : m_manager(manager), m_previous(std::exchange(manager.m_registrationOwner, std::move(owner)))
    {
    }

    SeamlessAreaManager::ScopedRegistrationOwner::~ScopedRegistrationOwner()
    {
        m_manager.m_registrationOwner = std::move(m_previous);
    }

    bool SeamlessAreaManager::RegisterModuleArea(const AreaDefinition& def, SceneManifest manifest)
    {
        if (!IsValidArea(def))
        {
            return false;
        }
        m_moduleRegistrations[def.areaId].push_back({m_registrationOwner, def, manifest});
        RegisterArea(def, std::move(manifest));
        return true;
    }

    void SeamlessAreaManager::UnregisterModuleArea(AreaID areaId)
    {
        const auto it = m_moduleRegistrations.find(areaId);
        if (it == m_moduleRegistrations.end())
        {
            if (!m_registrationOwner.empty() && m_areas.contains(areaId))
            {
                SPARK_LOG_WARN(Spark::LogCategory::Scene, "Module '%s' does not own host area %u",
                               m_registrationOwner.c_str(), areaId);
                return;
            }
            UnregisterArea(areaId); // Preserve the normal unknown-area diagnostics.
            return;
        }

        auto& stack = it->second;
        const auto match = std::find_if(stack.rbegin(), stack.rend(), [this](const ModuleRegistration& registration)
                                        { return registration.owner == m_registrationOwner; });
        if (match == stack.rend())
        {
            SPARK_LOG_WARN(Spark::LogCategory::Scene, "No registration for area %u owned by '%s'", areaId,
                           m_registrationOwner.c_str());
            return;
        }

        if (match != stack.rbegin())
        {
            // Outgoing image unloaded after a successful replacement. The active
            // definition, manifest, retained handles and pending requests stay put.
            stack.erase(std::prev(match.base()));
            return;
        }
        if (stack.size() == 1)
        {
            UnregisterArea(areaId);
            return;
        }
        stack.pop_back();
        RegisterArea(stack.back().definition, stack.back().manifest);
    }

    void SeamlessAreaManager::UnregisterModuleAreasByOwner(const std::string& owner)
    {
        if (owner.empty())
        {
            return;
        }

        // Retire leftovers in one pass, never publishing an intermediate version
        // from the same image during cleanup of a failed or partial load.
        for (auto it = m_moduleRegistrations.begin(); it != m_moduleRegistrations.end();)
        {
            const AreaID id = it->first;
            auto& stack = it->second;
            ++it;
            const bool wasActive = !stack.empty() && stack.back().owner == owner;
            std::erase_if(stack, [&](const ModuleRegistration& registration) { return registration.owner == owner; });
            if (stack.empty())
            {
                UnregisterArea(id);
            }
            else if (wasActive)
            {
                RegisterArea(stack.back().definition, stack.back().manifest);
            }
        }
    }

    void SeamlessAreaManager::UnregisterArea(AreaID areaId)
    {
        // An unconditional removal must not leave a module snapshot that can revive this area.
        m_moduleRegistrations.erase(areaId);
        auto it = m_areas.find(areaId);
        if (it == m_areas.end())
        {
            m_assetLoader.RemoveManifest(areaId);
            bool wasEverRegistered = m_registeredHistory.contains(areaId);
            SPARK_LOG_WARN(Spark::LogCategory::Scene,
                           "[SeamlessAreaManager] UnregisterArea: area %u not found. Was it ever registered? %s",
                           areaId, wasEverRegistered ? "YES (previously unregistered)" : "NO (never registered)");
            return;
        }

        // RemoveManifest retires any retained handles, including pending loads.
        const bool wasLoading = (it->second.state == AreaState::Loading);
        if (wasLoading && m_activeLoadCount > 0)
        {
            --m_activeLoadCount;
        }
        // Drop the manifest regardless of load state — a registered-but-unloaded
        // area may still have one from RegisterArea(def, manifest).
        m_assetLoader.RemoveManifest(areaId);

        std::erase(m_loadQueue, areaId);
        m_failedAreaIds.erase(areaId);

        // Remove from loaded list if present
        std::erase(m_loadedAreaIds, areaId);
        if (m_currentAreaId == areaId)
        {
            m_currentAreaId = INVALID_AREA_ID;
        }

        m_areas.erase(it);
    }

    // ========================================================================
    // Player State
    // ========================================================================

    void SeamlessAreaManager::SetPlayerState(const XMFLOAT3& position, const XMFLOAT3& velocity,
                                             const XMFLOAT3& cameraDir)
    {
        if (!IsFinite(position) || !IsFinite(velocity) || !IsFinite(cameraDir))
        {
            return;
        }
        std::lock_guard<std::mutex> lock(m_playerMutex);
        m_playerPosition = position;
        m_playerVelocity = velocity;
        m_cameraDirection = cameraDir;
    }

    // ========================================================================
    // Queries
    // ========================================================================

    AreaState SeamlessAreaManager::GetAreaState(AreaID areaId) const
    {
        auto it = m_areas.find(areaId);
        if (it == m_areas.end())
        {
            return AreaState::Unloaded;
        }
        return it->second.state;
    }

    void SeamlessAreaManager::RegisterStateCallback(AreaStateChangedCallback callback)
    {
        if (callback)
        {
            m_stateCallbacks.push_back(std::move(callback));
        }
    }

    // Prediction and streaming logic (PredictFuturePosition, DistanceToArea,
    // SnapshotPlayerDirection, DirectionalEffectiveDistance, FindContainingArea,
    // UpdateAreaDistances, ProcessLoadQueue, ProcessUnloadQueue,
    // TransitionAreaState) live in SeamlessAreaManagerStreaming.cpp.

    // ========================================================================
    // Diagnostics
    // ========================================================================

    std::string SeamlessAreaManager::Console_GetStatus() const
    {
        std::string result = "SeamlessAreaManager:\n";
        result += std::format("  Areas registered: {}\n", m_areas.size());
        result += std::format("  Areas loaded: {}\n", m_loadedAreaIds.size());
        result += std::format("  Current area: {}\n", m_currentAreaId);

        XMFLOAT3 pos{};
        {
            std::lock_guard<std::mutex> lock(m_playerMutex);
            pos = m_playerPosition;
        }
        result += std::format("  Player position: ({:.1f}, {:.1f}, {:.1f})\n", pos.x, pos.y, pos.z);

        for (const auto& [id, area] : m_areas)
        {
            const char* stateStr = "Unloaded";
            switch (area.state)
            {
            case AreaState::Loading:
                stateStr = "Loading";
                break;
            case AreaState::Loaded:
                stateStr = "Loaded";
                break;
            case AreaState::Unloading:
                stateStr = "Unloading";
                break;
            default:
                break;
            }
            result += std::format("  [{}] {} — {} (dist={:.1f})\n", id, area.definition.name, stateStr,
                                  area.distanceToPlayer);
        }

        return result;
    }

} // namespace Spark::Streaming
