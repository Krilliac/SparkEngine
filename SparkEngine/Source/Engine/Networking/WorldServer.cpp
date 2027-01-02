/**
 * @file WorldServer.cpp
 * @brief World server coordinator implementation
 */

#include "WorldServer.h"
#include "ConnectionScopeFilter.h"

#ifdef ENABLE_NETWORKING

#include "../../Core/FaultIsolation.h"
#include "../../Utils/LogMacros.h"
#include "../../Utils/Validate.h"

#include <algorithm>
#include <cstdio>
#include <cmath>
#include <cstring>
#include <limits>
#include <sstream>
#include <utility>

namespace Spark::Net
{

    // ============================================================================
    // Construction / Destruction
    // ============================================================================

    WorldServer::WorldServer() = default;

    WorldServer::~WorldServer()
    {
        try
        {
            Stop();
        }
        catch (...)
        {
            std::fputs("World server teardown failed during destruction.\n", stderr);
        }
    }

    // ============================================================================
    // Lifecycle
    // ============================================================================

    bool WorldServer::Start(const WorldServerConfig& config)
    {
        SPARK_TRACE_ENTER(Spark::LogCategory::Network);
        if (m_running.load(std::memory_order_acquire))
        {
            SPARK_LOG_WARN("WorldServer", "Already running.");
            return false;
        }

        if (!std::isfinite(config.tickRate) || config.tickRate < 1.0f)
        {
            SPARK_LOG_ERROR("WorldServer", "tickRate must be finite and at least 1 Hz.");
            return false;
        }

        m_config = config;
        m_startTime = std::chrono::steady_clock::now();
        {
            std::lock_guard<std::mutex> statsLock(m_statsMutex);
            m_stats = {};
        }
        m_running.store(true, std::memory_order_release);

        m_tickThread = std::thread(&WorldServer::TickLoop, this);

        Log("World server '" + config.worldName + "' started on port " + std::to_string(config.port) + ".");
        return true;
    }

    void WorldServer::Stop()
    {
        // A failed trace sink must not prevent the worker threads from joining.
        try
        {
            SPARK_TRACE_ENTER(Spark::LogCategory::Network);
        }
        catch (...)
        {
            std::fputs("World server shutdown trace failed.\n", stderr);
        }
        const bool wasRunning = m_running.exchange(false, std::memory_order_acq_rel);
        if (m_tickThread.joinable())
        {
            m_tickThread.join();
        }

        {
            std::lock_guard<std::mutex> lock(m_areaMutex);
            m_areas.clear();
            std::lock_guard<std::mutex> statsLock(m_statsMutex);
            m_stats.activeAreas = 0;
        }
        {
            std::lock_guard<std::mutex> lock(m_playerMutex);
            for (const auto& entry : m_playerSessions)
            {
                ConnectionScopeFilter::GetInstance().RemoveConnection(entry.first);
            }
            m_playerSessions.clear();
            std::lock_guard<std::mutex> statsLock(m_statsMutex);
            m_stats.totalPlayers = 0;
        }

        {
            std::lock_guard lock(m_messageMutex);
            m_worldMessageQueue = {};
            m_outboundBroadcastQueue = {};
        }
        if (wasRunning)
        {
            Log("World server stopped.");
        }
    }

    void WorldServer::Tick(float deltaTime)
    {
        SPARK_TRACE_ENTER(Spark::LogCategory::Network);
        if (!std::isfinite(deltaTime) || deltaTime < 0.0f)
        {
            return;
        }
        SPARK_GUARDED_UPDATE("World:Outbound", "Network", { ProcessOutboundBroadcasts(); });
        SPARK_GUARDED_UPDATE("World:Messages", "Network", { ProcessWorldMessages(deltaTime); });
        SPARK_GUARDED_UPDATE("World:Heartbeats", "Network", { ProcessAreaHeartbeats(); });
        SPARK_GUARDED_UPDATE("World:Sessions", "Network", { UpdatePlayerSessions(deltaTime); });
        SPARK_GUARDED_UPDATE("World:Migration", "Network", { ProcessEntityMigrations(); });

        // Load balancing
        if (m_config.enableLoadBalancing)
        {
            m_loadBalanceTimer += deltaTime;
            if (m_loadBalanceTimer >= m_config.loadBalanceInterval)
            {
                m_loadBalanceTimer = 0.0f;
                PerformLoadBalancing();
            }
        }

        auto now = std::chrono::steady_clock::now();
        const float uptimeSeconds = std::chrono::duration<float>(now - m_startTime).count();
        {
            std::lock_guard<std::mutex> statsLock(m_statsMutex);
            m_stats.uptimeSeconds = uptimeSeconds;
        }
    }

    bool WorldServer::SetAreaOnline(AreaID areaId, bool online)
    {
        std::string areaName;
        bool changed = false;
        {
            std::lock_guard<std::mutex> lock(m_areaMutex);
            const auto found = m_areas.find(areaId);
            if (found == m_areas.end())
            {
                return false;
            }
            AreaRegistration& area = found->second;
            if (online)
            {
                area.lastHeartbeat = std::chrono::steady_clock::now();
            }
            changed = area.isOnline != online;
            area.isOnline = online;
            areaName = area.areaName;
            const uint32_t activeAreas = static_cast<uint32_t>(
                std::ranges::count_if(m_areas, [](const auto& entry) { return entry.second.isOnline; }));
            std::lock_guard<std::mutex> statsLock(m_statsMutex);
            m_stats.activeAreas = activeAreas;
        }
        if (changed)
        {
            Log("Area '" + areaName + (online ? "' is online." : "' is offline."));
        }
        return true;
    }

    // ============================================================================
    // Area Management
    // ============================================================================

    AreaID WorldServer::RegisterAreaServer(const AreaServerConfig& config)
    {
        AreaID id = INVALID_AREA;
        {
            std::lock_guard<std::mutex> lock(m_areaMutex);

            id = AllocateAreaID();
            if (id == INVALID_AREA)
            {
                return INVALID_AREA;
            }
            AreaRegistration reg;
            reg.areaId = id;
            reg.areaName = config.areaName;
            reg.port = config.port;
            reg.interServerPort = config.interServerPort;
            reg.maxClients = config.maxClients;
            reg.isOnline = true;
            reg.lastHeartbeat = std::chrono::steady_clock::now();

            m_areas[id] = std::move(reg);
            std::lock_guard<std::mutex> statsLock(m_statsMutex);
            m_stats.activeAreas = static_cast<uint32_t>(m_areas.size());
        }

        Log("Registered area server '" + config.areaName + "' (ID=" + std::to_string(id) + ").");
        return id;
    }

    void WorldServer::UnregisterAreaServer(AreaID areaId)
    {
        std::string removedAreaName;
        {
            std::lock_guard<std::mutex> lock(m_areaMutex);
            auto it = m_areas.find(areaId);
            if (it == m_areas.end())
            {
                return;
            }

            removedAreaName = it->second.areaName;
            m_areas.erase(it);
            std::lock_guard<std::mutex> statsLock(m_statsMutex);
            m_stats.activeAreas = static_cast<uint32_t>(m_areas.size());
        }

        Log("Unregistered area server '" + removedAreaName + "'.");
    }

    std::optional<AreaRegistration> WorldServer::GetAreaInfoSnapshot(AreaID areaId) const
    {
        std::lock_guard<std::mutex> lock(m_areaMutex);
        auto it = m_areas.find(areaId);
        if (it == m_areas.end())
        {
            return std::nullopt;
        }
        return it->second;
    }

    std::vector<AreaRegistration> WorldServer::GetAllAreas() const
    {
        std::lock_guard<std::mutex> lock(m_areaMutex);
        std::vector<AreaRegistration> result;
        result.reserve(m_areas.size());
        for (const auto& [id, reg] : m_areas)
        {
            result.push_back(reg);
        }
        return result;
    }

    AreaID WorldServer::GetAreaForPosition(const XMFLOAT3& position) const
    {
        // Validate that position values are finite
        if (!std::isfinite(position.x) || !std::isfinite(position.y) || !std::isfinite(position.z))
        {
            SPARK_LOG_ERROR("WorldServer", "GetAreaForPosition called with non-finite position (%.2f, %.2f, %.2f).",
                            position.x, position.y, position.z);
            return INVALID_AREA;
        }

        AreaID nearestArea = INVALID_AREA;
        {
            std::lock_guard<std::mutex> lock(m_areaMutex);

            // First pass: find an online area whose bounds contain the position
            for (const auto& [id, reg] : m_areas)
            {
                if (!reg.isOnline)
                {
                    continue;
                }

                float minX = reg.areaPosition.x;
                float minY = reg.areaPosition.y;
                float minZ = reg.areaPosition.z;
                float maxX = minX + reg.areaSize.x;
                float maxY = minY + reg.areaSize.y;
                float maxZ = minZ + reg.areaSize.z;

                if (position.x >= minX && position.x <= maxX && position.y >= minY && position.y <= maxY &&
                    position.z >= minZ && position.z <= maxZ)
                {
                    return id;
                }
            }

            // Second pass: fall back to the nearest online area by center distance
            double nearestDistSq = (std::numeric_limits<double>::max)();

            for (const auto& [id, reg] : m_areas)
            {
                if (!reg.isOnline)
                {
                    continue;
                }

                const double centerX = reg.areaPosition.x + reg.areaSize.x * 0.5;
                const double centerY = reg.areaPosition.y + reg.areaSize.y * 0.5;
                const double centerZ = reg.areaPosition.z + reg.areaSize.z * 0.5;
                const double dx = position.x - centerX;
                const double dy = position.y - centerY;
                const double dz = position.z - centerZ;
                const double distSq = dx * dx + dy * dy + dz * dz;

                if (distSq < nearestDistSq)
                {
                    nearestDistSq = distSq;
                    nearestArea = id;
                }
            }
        }

        if (nearestArea == INVALID_AREA)
        {
            SPARK_LOG_WARN("WorldServer", "No online area found for position (%.2f, %.2f, %.2f).", position.x,
                           position.y, position.z);
        }
        else
        {
            SPARK_LOG_INFO("WorldServer",
                           "Position (%.2f, %.2f, %.2f) not within any area bounds; "
                           "falling back to nearest area %u.",
                           position.x, position.y, position.z, nearestArea);
        }
        return nearestArea;
    }

    // ============================================================================
    // Player Management
    // ============================================================================

    AreaID WorldServer::HandlePlayerConnect(ClientID clientId, const std::string& playerName,
                                            const XMFLOAT3& spawnPosition)
    {
        SPARK_TRACE_ENTER(Spark::LogCategory::Network);
        SPARK_WARN_IF(Spark::LogCategory::Network, playerName.empty(),
                      "HandlePlayerConnect called with empty playerName");
        AreaID targetArea = GetAreaForPosition(spawnPosition);
        if (targetArea == INVALID_AREA)
        {
            Log("No area available for player '" + playerName + "' at spawn position.");
            return INVALID_AREA;
        }
        return HandlePlayerConnectToArea(clientId, playerName, spawnPosition, targetArea) ? targetArea : INVALID_AREA;
    }

    bool WorldServer::HandlePlayerConnectToArea(ClientID clientId, const std::string& playerName,
                                                const XMFLOAT3& spawnPosition, AreaID targetArea)
    {
        if (!std::isfinite(spawnPosition.x) || !std::isfinite(spawnPosition.y) || !std::isfinite(spawnPosition.z))
        {
            return false;
        }
        uint32_t playerCount = 0;
        {
            std::scoped_lock lock(m_areaMutex, m_playerMutex);
            const auto found = m_areas.find(targetArea);
            if (found == m_areas.end() || !found->second.isOnline)
            {
                Log("Area " + std::to_string(targetArea) + " is not an online area; player '" + playerName +
                    "' was not connected.");
                return false;
            }
            if (clientId == INVALID_CLIENT ||
                (!m_playerSessions.contains(clientId) &&
                 (m_config.maxTotalClients <= 0 ||
                  m_playerSessions.size() >= static_cast<size_t>(m_config.maxTotalClients))))
            {
                return false;
            }
            PlayerSession session;
            session.clientId = clientId;
            session.playerName = playerName;
            session.currentArea = targetArea;
            session.lastKnownPosition = spawnPosition;
            m_playerSessions[clientId] = session;
            playerCount = static_cast<uint32_t>(m_playerSessions.size());
            std::lock_guard<std::mutex> statsLock(m_statsMutex);
            m_stats.totalPlayers = playerCount;
            m_stats.peakPlayers = std::max(m_stats.peakPlayers, playerCount);
        }

        Log("Player '" + playerName + "' connected, assigned to area " + std::to_string(targetArea) + ".");
        return true;
    }

    void WorldServer::HandlePlayerDisconnect(ClientID clientId)
    {
        std::string disconnectedPlayerName;
        {
            std::scoped_lock lock(m_playerMutex, m_messageMutex);
            if (clientId != INVALID_CLIENT)
            {
                std::erase_if(m_outboundBroadcastQueue,
                              [clientId](const auto& item) { return item.targetClient == clientId; });
            }
            auto it = m_playerSessions.find(clientId);
            if (it != m_playerSessions.end())
            {
                disconnectedPlayerName = it->second.playerName;
                m_playerSessions.erase(it);
            }
            ConnectionScopeFilter::GetInstance().RemoveConnection(clientId);
            std::lock_guard<std::mutex> statsLock(m_statsMutex);
            m_stats.totalPlayers = static_cast<uint32_t>(m_playerSessions.size());
        }

        if (!disconnectedPlayerName.empty())
        {
            Log("Player '" + disconnectedPlayerName + "' disconnected.");
        }
    }

    bool WorldServer::UpdatePlayerPosition(ClientID clientId, const XMFLOAT3& position, float interestRadius)
    {
        if (!std::isfinite(position.x) || !std::isfinite(position.y) || !std::isfinite(position.z) ||
            !std::isfinite(interestRadius) || interestRadius < 0.0f)
        {
            return false;
        }
        // Serialize scope publication with disconnect and Stop. The filter has
        // its own leaf lock, so there is no call back into the manager under m_playerMutex.
        std::lock_guard lock(m_playerMutex);
        auto it = m_playerSessions.find(clientId);
        if (it == m_playerSessions.end())
        {
            return false;
        }
        it->second.lastKnownPosition = position;
        ConnectionScope scope;
        scope.areaId = it->second.currentArea == INVALID_AREA ? 0u : static_cast<uint32_t>(it->second.currentArea);
        scope.position = position;
        scope.radius = interestRadius;
        ConnectionScopeFilter::GetInstance().SetScope(clientId, scope);
        return true;
    }

    bool WorldServer::TransferPlayer(ClientID clientId, AreaID targetArea)
    {
        std::string playerName;
        AreaID currentArea = INVALID_AREA;
        bool alreadyTransferring = false;
        {
            // Keep availability stable until transfer state is published.
            std::scoped_lock lock(m_areaMutex, m_playerMutex);
            auto area = m_areas.find(targetArea);
            if (area == m_areas.end() || !area->second.isOnline)
            {
                return false;
            }
            auto it = m_playerSessions.find(clientId);
            if (it == m_playerSessions.end())
            {
                return false;
            }

            auto& session = it->second;
            playerName = session.playerName;
            currentArea = session.currentArea;
            alreadyTransferring = session.isTransferring;
            if (!alreadyTransferring)
            {
                session.pendingArea = targetArea;
                session.isTransferring = true;
            }
        }

        if (alreadyTransferring)
        {
            Log("Player '" + playerName + "' is already transferring.");
            return false;
        }

        {
            std::lock_guard<std::mutex> statsLock(m_statsMutex);
            ++m_stats.totalAreaTransfers;
        }

        Log("Transferring player '" + playerName + "' from area " + std::to_string(currentArea) + " to area " +
            std::to_string(targetArea) + ".");
        return true;
    }

    std::optional<PlayerSession> WorldServer::GetPlayerSessionSnapshot(ClientID clientId) const
    {
        std::lock_guard<std::mutex> lock(m_playerMutex);
        auto it = m_playerSessions.find(clientId);
        if (it == m_playerSessions.end())
        {
            return std::nullopt;
        }
        return it->second;
    }

    uint32_t WorldServer::GetTotalPlayerCount() const
    {
        std::lock_guard<std::mutex> lock(m_playerMutex);
        return static_cast<uint32_t>(m_playerSessions.size());
    }

    // ============================================================================
    // Load Balancing
    // ============================================================================

    void WorldServer::PerformLoadBalancing()
    {
        const std::vector<AreaRegistration> areas = GetAllAreas();
        if (areas.empty())
        {
            return;
        }

        // Calculate average load
        float totalLoad = 0.0f;
        for (const auto& reg : areas)
        {
            totalLoad += reg.cpuLoad;
        }
        const float averageAreaLoad = totalLoad / static_cast<float>(areas.size());
        uint32_t loadBalanceEvent = 0;
        {
            std::lock_guard<std::mutex> statsLock(m_statsMutex);
            m_stats.averageAreaLoad = averageAreaLoad;
            loadBalanceEvent = ++m_stats.loadBalanceEvents;
        }

        // Identify overloaded and underloaded areas
        std::vector<AreaRegistration> overloaded;
        std::vector<AreaRegistration> underloaded;

        for (const auto& reg : areas)
        {
            if (!reg.isOnline)
            {
                continue;
            }

            if (reg.cpuLoad > LOAD_BALANCE_OVERLOAD_THRESHOLD)
            {
                overloaded.push_back(reg);
                SPARK_LOG_WARN("WorldServer", "Area '%s' (ID=%u) is overloaded: CPU=%.1f%%.", reg.areaName.c_str(),
                               reg.areaId, reg.cpuLoad * 100.0f);
            }
            else if (reg.cpuLoad < LOAD_BALANCE_UNDERLOAD_THRESHOLD)
            {
                underloaded.push_back(reg);
                SPARK_LOG_INFO("WorldServer", "Area '%s' (ID=%u) is underloaded: CPU=%.1f%%.", reg.areaName.c_str(),
                               reg.areaId, reg.cpuLoad * 100.0f);
            }
        }

        // Plan migrations from overloaded to underloaded areas
        if (!overloaded.empty() && !underloaded.empty())
        {
            size_t migrationCount = std::min(overloaded.size(), underloaded.size());
            for (size_t i = 0; i < migrationCount; ++i)
            {
                const auto& srcReg = overloaded[i];
                const auto& dstReg = underloaded[i];
                SPARK_LOG_INFO("WorldServer",
                               "Load balance: would migrate work from '%s' (CPU=%.1f%%) "
                               "to '%s' (CPU=%.1f%%).",
                               srcReg.areaName.c_str(), srcReg.cpuLoad * 100.0f, dstReg.areaName.c_str(),
                               dstReg.cpuLoad * 100.0f);
            }
        }
        else if (!overloaded.empty())
        {
            SPARK_LOG_WARN("WorldServer", "Load balance: %zu overloaded area(s) but no underloaded targets available.",
                           overloaded.size());
        }

        SPARK_LOG_INFO("WorldServer", "Load balance pass #%u complete: avg=%.1f%%, overloaded=%zu, underloaded=%zu.",
                       loadBalanceEvent, averageAreaLoad * 100.0f, overloaded.size(), underloaded.size());
    }

    // ============================================================================
    // Broadcast
    // ============================================================================

    void WorldServer::BroadcastToAllAreas(const NetworkMessage& msg)
    {
        if (msg.payload.empty() && msg.type == MessageType::UserDefined)
        {
            SPARK_LOG_WARN("WorldServer", "BroadcastToAllAreas called with empty user-defined message; ignoring.");
            return;
        }

        uint32_t queuedCount = 0;
        {
            std::scoped_lock lock(m_areaMutex, m_messageMutex);
            for (const auto& [id, reg] : m_areas)
            {
                if (reg.isOnline && m_outboundBroadcastQueue.size() < kMaxOutboundBroadcasts)
                {
                    m_outboundBroadcastQueue.push_back({id, INVALID_CLIENT, msg});
                    ++queuedCount;
                }
            }
        }

        SPARK_LOG_INFO("WorldServer", "Broadcast message (type=%u) queued for %u online area(s).",
                       static_cast<unsigned>(msg.type), queuedCount);
    }

    void WorldServer::BroadcastToAllPlayers(const NetworkMessage& msg)
    {
        if (msg.payload.empty() && msg.type == MessageType::UserDefined)
        {
            SPARK_LOG_WARN("WorldServer", "BroadcastToAllPlayers called with empty user-defined message; ignoring.");
            return;
        }

        uint32_t queuedCount = 0;
        {
            std::scoped_lock lock(m_playerMutex, m_areaMutex, m_messageMutex);
            for (const auto& [clientId, session] : m_playerSessions)
            {
                auto area = m_areas.find(session.currentArea);
                if (area != m_areas.end() && area->second.isOnline &&
                    m_outboundBroadcastQueue.size() < kMaxOutboundBroadcasts)
                {
                    m_outboundBroadcastQueue.push_back({session.currentArea, clientId, msg});
                    ++queuedCount;
                }
            }
        }

        SPARK_LOG_INFO("WorldServer", "Broadcast message (type=%u) routed to %u player(s) across their area servers.",
                       static_cast<unsigned>(msg.type), queuedCount);
    }

    void WorldServer::SetBroadcastDelivery(BroadcastDelivery delivery)
    {
        std::lock_guard<std::mutex> lock(m_messageMutex);
        m_broadcastDelivery = std::move(delivery);
    }

    std::vector<WorldServer::OutboundBroadcast> WorldServer::DrainOutboundBroadcasts()
    {
        std::lock_guard<std::mutex> lock(m_messageMutex);
        std::vector<OutboundBroadcast> deliveries;
        deliveries.reserve(m_outboundBroadcastQueue.size());
        while (!m_outboundBroadcastQueue.empty())
        {
            deliveries.push_back(std::move(m_outboundBroadcastQueue.front()));
            m_outboundBroadcastQueue.pop_front();
        }
        return deliveries;
    }

    void WorldServer::ProcessOutboundBroadcasts()
    {
        BroadcastDelivery delivery;
        std::deque<OutboundBroadcast> deliveries;
        {
            std::lock_guard<std::mutex> lock(m_messageMutex);
            delivery = m_broadcastDelivery;
            if (!delivery)
            {
                return; // Explicit transport pumps consume via DrainOutboundBroadcasts().
            }
            deliveries.swap(m_outboundBroadcastQueue);
        }
        while (!deliveries.empty())
        {
            SPARK_GUARDED_UPDATE("World:BroadcastDelivery", "Network", { delivery(deliveries.front()); });
            deliveries.pop_front();
        }
    }

    // ============================================================================
    // Console
    // ============================================================================

    std::string WorldServer::Console_GetStatus() const
    {
        const WorldServerStats stats = GetStats();
        std::ostringstream oss;
        oss << "WorldServer '" << m_config.worldName << "': " << (m_running.load() ? "Running" : "Stopped")
            << " | Areas: " << stats.activeAreas << " | Players: " << stats.totalPlayers
            << " (peak: " << stats.peakPlayers << ")" << " | Transfers: " << stats.totalAreaTransfers
            << " | Avg load: " << static_cast<int>(stats.averageAreaLoad * 100) << "%"
            << " | Uptime: " << stats.uptimeSeconds << "s";
        return oss.str();
    }

    // ============================================================================
    // Internal
    // ============================================================================

    void WorldServer::TickLoop()
    {
        auto targetTickDuration = std::chrono::microseconds(static_cast<int64_t>(1000000.0f / m_config.tickRate));

        while (m_running.load(std::memory_order_acquire))
        {
            auto tickStart = std::chrono::steady_clock::now();

            float deltaTime = 1.0f / m_config.tickRate;
            Tick(deltaTime);

            auto tickEnd = std::chrono::steady_clock::now();
            auto tickDuration = tickEnd - tickStart;

            if (tickDuration < targetTickDuration)
            {
                std::this_thread::sleep_for(targetTickDuration - tickDuration);
            }
        }
    }

    void WorldServer::ProcessWorldMessages(float deltaTime)
    {
        std::queue<NetworkMessage> localQueue;
        {
            std::lock_guard<std::mutex> lock(m_messageMutex);
            std::swap(localQueue, m_worldMessageQueue);
        }

        uint32_t processedCount = 0;

        while (!localQueue.empty())
        {
            NetworkMessage msg = std::move(localQueue.front());
            localQueue.pop();

            switch (msg.type)
            {
            case MessageType::Connect:
            {
                // Route connection request — use sender as client ID,
                // spawn at origin if no position data is available.
                XMFLOAT3 spawnPos{0.0f, 0.0f, 0.0f};
                HandlePlayerConnect(msg.senderID, "Player_" + std::to_string(msg.senderID), spawnPos);
                break;
            }
            case MessageType::Disconnect:
            {
                HandlePlayerDisconnect(msg.senderID);
                break;
            }
            case MessageType::GameStateSync:
            {
                // Area transfer request — extract target area from first 4 bytes of payload
                if (msg.payload.size() >= sizeof(AreaID))
                {
                    AreaID targetArea = 0;
                    std::memcpy(&targetArea, msg.payload.data(), sizeof(AreaID));
                    TransferPlayer(msg.senderID, targetArea);
                }
                else
                {
                    SPARK_LOG_WARN("WorldServer", "Area transfer request from client %u has insufficient payload.",
                                   msg.senderID);
                }
                break;
            }
            case MessageType::Heartbeat:
            {
                (void)SetAreaOnline(static_cast<AreaID>(msg.senderID), true);
                break;
            }
            default:
                // Unhandled message type — log at debug level
                break;
            }

            ++processedCount;
        }

        uint32_t totalMessagesProcessed = 0;
        {
            std::lock_guard<std::mutex> statsLock(m_statsMutex);
            m_stats.totalMessagesProcessed += processedCount;
            totalMessagesProcessed = m_stats.totalMessagesProcessed;
        }

        // Periodic logging of message processing stats (every 10 seconds)
        m_messageLogTimer += deltaTime;
        if (m_messageLogTimer >= 10.0f)
        {
            m_messageLogTimer = 0.0f;
            if (totalMessagesProcessed > 0)
            {
                SPARK_LOG_INFO("WorldServer", "Message stats: %u total processed, %u this interval.",
                               totalMessagesProcessed, processedCount);
            }
        }
    }

    void WorldServer::ProcessAreaHeartbeats()
    {
        std::vector<std::string> timedOutAreaNames;
        uint32_t activeAreas = 0;
        {
            std::lock_guard<std::mutex> lock(m_areaMutex);
            const auto now = std::chrono::steady_clock::now();

            for (auto& [id, reg] : m_areas)
            {
                const float elapsed = std::chrono::duration<float>(now - reg.lastHeartbeat).count();
                if (elapsed > 30.0f && reg.isOnline)
                {
                    reg.isOnline = false;
                    timedOutAreaNames.push_back(reg.areaName);
                }
            }
            activeAreas = static_cast<uint32_t>(
                std::ranges::count_if(m_areas, [](const auto& entry) { return entry.second.isOnline; }));
            std::lock_guard<std::mutex> statsLock(m_statsMutex);
            m_stats.activeAreas = activeAreas;
        }

        for (const std::string& areaName : timedOutAreaNames)
        {
            Log("Area '" + areaName + "' heartbeat timeout — marked offline.");
        }
    }

    void WorldServer::UpdatePlayerSessions(float deltaTime)
    {
        std::lock_guard<std::mutex> lock(m_playerMutex);
        for (auto& [clientId, session] : m_playerSessions)
        {
            const double elapsed = static_cast<double>(session.sessionDuration) + deltaTime;
            constexpr double maxDuration = (std::numeric_limits<float>::max)();
            session.sessionDuration = static_cast<float>((std::min)(elapsed, maxDuration));

            // Complete pending transfers
            if (session.isTransferring && session.pendingArea != INVALID_AREA)
            {
                session.currentArea = session.pendingArea;
                session.pendingArea = INVALID_AREA;
                session.isTransferring = false;
            }
        }
    }

    void WorldServer::ProcessEntityMigrations()
    {
        const std::vector<AreaRegistration> areas = GetAllAreas();
        if (areas.size() < 2)
        {
            // No migrations possible with fewer than two areas
            return;
        }

        // Check all registered areas for potential pending entity migrations.
        // In a full implementation each AreaServer would maintain a pending-migration
        // queue; here we inspect area loads and log what would happen.
        struct PlannedMigration
        {
            AreaRegistration source;
            AreaRegistration destination;
            uint32_t totalMigrations = 0;
        };
        std::vector<PlannedMigration> migrations;

        for (const auto& srcReg : areas)
        {
            if (!srcReg.isOnline)
            {
                continue;
            }

            // Conceptual check: an area with high client count relative to max
            // may have entities that should migrate to a neighbouring area.
            if (srcReg.currentClients <= 0 || srcReg.currentClients < static_cast<int>(srcReg.maxClients * 0.9f))
            {
                continue;
            }

            // Find a neighbouring online area with capacity
            for (const auto& dstReg : areas)
            {
                if (dstReg.areaId == srcReg.areaId || !dstReg.isOnline)
                {
                    continue;
                }

                if (dstReg.currentClients >= dstReg.maxClients)
                {
                    continue;
                }

                migrations.push_back({srcReg, dstReg, 0});

                // Only migrate to the first suitable target per source area
                break;
            }
        }

        {
            std::lock_guard<std::mutex> statsLock(m_statsMutex);
            for (PlannedMigration& migration : migrations)
            {
                migration.totalMigrations = ++m_stats.totalEntityMigrations;
            }
        }

        for (const PlannedMigration& migration : migrations)
        {
            const auto& srcReg = migration.source;
            const auto& dstReg = migration.destination;
            SPARK_LOG_INFO("WorldServer",
                           "Entity migration: would route entities from area '%s' (ID=%u, clients=%d/%d) "
                           "to area '%s' (ID=%u, clients=%d/%d).",
                           srcReg.areaName.c_str(), srcReg.areaId, srcReg.currentClients, srcReg.maxClients,
                           dstReg.areaName.c_str(), dstReg.areaId, dstReg.currentClients, dstReg.maxClients);
            SPARK_LOG_INFO("WorldServer",
                           "Entity migration confirmed (conceptual): area '%s' -> '%s'. Total migrations: %u.",
                           srcReg.areaName.c_str(), dstReg.areaName.c_str(), migration.totalMigrations);
        }
    }

    void WorldServer::Log(const std::string& message)
    {
        std::lock_guard<std::mutex> lock(m_logMutex);
        SPARK_LOG_INFO("WorldServer", "%s", message.c_str());
    }

    AreaID WorldServer::AllocateAreaID()
    {
        // Zero is reserved. After wrap, skip registrations that are still live.
        if (m_areas.size() >= (std::numeric_limits<AreaID>::max)())
        {
            return INVALID_AREA;
        }
        while (m_nextAreaId == INVALID_AREA || m_areas.contains(m_nextAreaId))
        {
            ++m_nextAreaId;
        }
        return m_nextAreaId++;
    }

} // namespace Spark::Net

#endif // ENABLE_NETWORKING
