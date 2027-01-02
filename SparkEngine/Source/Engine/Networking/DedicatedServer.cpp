/**
 * @file DedicatedServer.cpp
 * @brief Dedicated game server implementation
 *
 * Full implementation of the headless dedicated server with tick loop,
 * map rotation, trusted local administration, LAN discovery, and match state management.
 *
 * All socket-level code is guarded by ENABLE_NETWORKING.
 */

#include "DedicatedServer.h"
#include "NetworkBindPolicy.h"
#include "UDPTransport.h"
#include "../Security/MemoryIntegrity.h"

#ifdef ENABLE_NETWORKING

// Windows headers may redefine SendMessage after our includes.
#ifdef SendMessage
#undef SendMessage
#endif

#include "../../Core/FaultIsolation.h"
#include "../../Utils/ContainerUtils.h"
#include "../../Utils/LogMacros.h"
#include "../../Utils/Validate.h"

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstring>
#include <format>
#include <fstream>
#include <iomanip>
#include <limits>
#include <sstream>
#include <utility>

namespace Spark::Net
{
    namespace
    {
        INetworkRuntime& GetDefaultNetworkRuntime()
        {
            static NetworkManagerRuntimeAdapter runtimeAdapter(NetworkManager::GetInstance());
            return runtimeAdapter;
        }
    } // namespace

    // ============================================================================
    // Constructor / Destructor
    // ============================================================================

    DedicatedServer::DedicatedServer() : DedicatedServer(GetDefaultNetworkRuntime()) {}

    DedicatedServer::DedicatedServer(INetworkRuntime& networkRuntime)
        : DedicatedServer(networkRuntime, []() { return ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP); })
    {
    }

    DedicatedServer::DedicatedServer(INetworkRuntime& networkRuntime, LanBroadcastSocketFactory lanSocketFactory)
        : m_lanSocketFactory(std::move(lanSocketFactory)), m_networkRuntime(&networkRuntime)
    {
        if (!m_lanSocketFactory)
        {
            m_lanSocketFactory = []() { return ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP); };
        }
    }

    DedicatedServer::~DedicatedServer()
    {
        if (m_running.load(std::memory_order_acquire))
        {
            Stop();
        }
    }

    // ============================================================================
    // Lifecycle
    // ============================================================================

    bool DedicatedServer::InitializeOnly(const ServerConfig& config)
    {
        SPARK_TRACE_ENTER(Spark::LogCategory::Network);
        if (m_running.load(std::memory_order_acquire))
        {
            return false;
        }

        m_config = config;

        {
            std::lock_guard<std::mutex> lock(m_stateMutex);
            m_stats = ServerStats{};
            m_currentRound = 1;
            m_matchInProgress = false;
            m_matchTimeRemaining = 0.0f;
            m_stateSyncTimer = 0.0f;
            m_hasLastTickStart = false;
        }

        if (!std::isfinite(m_config.tickRate) || m_config.tickRate < 1.0f)
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Network,
                            "Refusing dedicated-server startup: tickRate %.3f must be finite and >= 1.0 Hz",
                            m_config.tickRate);
            Log("ERROR: Refusing dedicated-server startup: invalid tickRate");
            return false;
        }

        if (!m_config.endpointPolicy.IsValid())
        {
            const std::string reason{NetworkEndpointPolicyErrorText(m_config.endpointPolicy.Error())};
            SPARK_LOG_ERROR(Spark::LogCategory::Network, "Refusing dedicated-server startup: %s", reason.c_str());
            Log("ERROR: Refusing dedicated-server startup: " + reason);
            return false;
        }

        if (m_config.maxClients < 1 || m_config.maxClients > MAX_SERVER_CLIENTS)
        {
            const std::string reason = "maxClients " + std::to_string(m_config.maxClients) + " outside [1, " +
                                       std::to_string(MAX_SERVER_CLIENTS) + "]";
            SPARK_LOG_ERROR(Spark::LogCategory::Network, "Refusing dedicated-server startup: %s", reason.c_str());
            Log("ERROR: Refusing dedicated-server startup: " + reason);
            return false;
        }

        if (!m_networkRuntime->Initialize())
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Network, "Failed to initialize NetworkManager");
            Log("ERROR: Failed to initialize NetworkManager");
            return false;
        }

        if (!m_networkRuntime->StartServer(m_config.port, m_config.maxClients, m_config.endpointPolicy,
                                           m_config.enableLanBroadcast))
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Network, "Failed to start server on port %d", m_config.port);
            Log("ERROR: Failed to start server on port " + std::to_string(m_config.port));
            m_networkRuntime->Shutdown();
            return false;
        }

        RegisterBuiltInRconCommands();
        RegisterNetworkHandlers();

        // Set initial map
        {
            std::lock_guard<std::mutex> lock(m_stateMutex);
            if (!m_config.mapRotation.empty())
            {
                m_currentMapIndex = 0;
                m_currentMap = m_config.mapRotation[0];
            }
            else
            {
                m_currentMapIndex = 0;
                m_currentMap = "default";
            }
            m_stats.currentMap = m_currentMap;
            m_stats.currentMapIndex = m_currentMapIndex;
        }

        m_startTime = std::chrono::steady_clock::now();
        m_running.store(true, std::memory_order_release);

        SPARK_LOG_INFO(Spark::LogCategory::Network, "Server '%s' initialized on port %d (max clients: %d)",
                       m_config.serverName.c_str(), m_config.port, m_config.maxClients);
        Log("Server '" + m_config.serverName + "' initialized on port " + std::to_string(m_config.port));
        return true;
    }

    bool DedicatedServer::Start(const ServerConfig& config)
    {
        SPARK_TRACE_ENTER(Spark::LogCategory::Network);
        if (!InitializeOnly(config))
        {
            return false;
        }

        // Start LAN broadcast if enabled
        if (m_config.enableLanBroadcast)
        {
            StartLanBroadcast();
        }

        // Auto-start the first match
        StartMatch();

        // Launch the tick loop thread
        m_tickThread = std::thread(&DedicatedServer::TickLoop, this);

        if (m_callbacks.onServerStarted)
        {
            m_callbacks.onServerStarted();
        }

        SPARK_LOG_INFO(Spark::LogCategory::Network, "Server started — tick rate: %d Hz, LAN broadcast: %s",
                       static_cast<int>(m_config.tickRate), m_config.enableLanBroadcast ? "ON" : "OFF");
        Log("Server started — tick rate: " + std::to_string(static_cast<int>(m_config.tickRate)) + " Hz");
        return true;
    }

    void DedicatedServer::Stop()
    {
        SPARK_TRACE_ENTER(Spark::LogCategory::Network);
        if (!m_running.load(std::memory_order_acquire))
        {
            return;
        }

        const ServerStats stoppingStats = GetStats();
        SPARK_LOG_INFO(Spark::LogCategory::Network, "Server shutting down (uptime: %.0fs, total connections: %u)",
                       stoppingStats.uptimeSeconds, stoppingStats.totalConnectionsServed);
        Log("Server shutting down...");

        // Stop the tick thread before touching the network runtime — NetworkManager::Update
        // is not thread-safe, so the shutdown flush below must run single-threaded.
        m_running.store(false, std::memory_order_release);

        // Join tick thread
        if (m_tickThread.joinable())
        {
            m_tickThread.join();
        }

        // Stop LAN broadcast
        StopLanBroadcast();

        // Signal all clients
        NetworkMessage shutdownMsg;
        shutdownMsg.type = MessageType::Disconnect;
        shutdownMsg.channel = ChannelType::Reliable;
        NetBuffer buf;
        buf.WriteString("Server shutting down");
        shutdownMsg.payload = buf.GetData();
        m_networkRuntime->SendToAll(shutdownMsg);

        // Give the message a chance to be flushed
        m_networkRuntime->Update(0.0f);

        // Join LAN broadcast thread
        if (m_lanBroadcastThread.joinable())
        {
            m_lanBroadcastThread.join();
        }

        ClearNetworkHandlers();
        m_networkRuntime->StopServer();
        m_networkRuntime->Shutdown();

        if (m_callbacks.onServerStopped)
        {
            m_callbacks.onServerStopped();
        }

        const ServerStats stoppedStats = GetStats();
        Log("Server stopped. Uptime: " + std::to_string(static_cast<int>(stoppedStats.uptimeSeconds)) + "s");
    }

    void DedicatedServer::Tick(float deltaTime)
    {
        if (!m_running.load(std::memory_order_acquire) || !std::isfinite(deltaTime) || deltaTime < 0.0f)
        {
            return;
        }

        auto tickStart = std::chrono::steady_clock::now();

        SPARK_GUARDED_UPDATE("Server:Network", "Network", { m_networkRuntime->Update(deltaTime); });

        SPARK_GUARDED_UPDATE("Server:Messages", "Network", { ProcessServerMessages(deltaTime); });
        SPARK_GUARDED_UPDATE("Server:MatchState", "Network", { UpdateMatchState(deltaTime); });

        auto now = std::chrono::steady_clock::now();
        float tickMs = std::chrono::duration<float, std::milli>(now - tickStart).count();
        const auto& netStats = m_networkRuntime->GetStats();
        const uint32_t playerCount = GetPlayerCount();

        // Update stats under the same mutex used by LAN broadcast snapshots.
        {
            std::lock_guard<std::mutex> lock(m_stateMutex);
            float periodSec = 0.0f;
            if (m_hasLastTickStart)
            {
                const float wallPeriodSec = std::chrono::duration<float>(tickStart - m_lastTickStart).count();
                // Measure full tick-to-tick frame period (including sleep), while still honoring
                // explicit synthetic deltaTime when Tick() is driven in a tight external loop.
                periodSec = (deltaTime > 0.0f && std::isfinite(deltaTime)) ? (std::max)(wallPeriodSec, deltaTime)
                                                                           : wallPeriodSec;
            }
            else if (deltaTime > 0.0f && std::isfinite(deltaTime))
            {
                periodSec = deltaTime;
            }
            m_lastTickStart = tickStart;
            m_hasLastTickStart = true;

            m_stats.totalTicksProcessed++;
            m_stats.uptimeSeconds = std::chrono::duration<float>(now - m_startTime).count();
            if (tickMs > m_stats.peakTickMs)
            {
                m_stats.peakTickMs = tickMs;
            }

            const float alpha = 0.05f;
            m_stats.averageTickMs = m_stats.averageTickMs * (1.0f - alpha) + tickMs * alpha;
            if (periodSec > 0.0f && std::isfinite(periodSec))
            {
                constexpr double maxRate = (std::numeric_limits<float>::max)();
                const float instantRate = static_cast<float>((std::min)(1.0 / periodSec, maxRate));
                const float rateAlpha = 0.2f;
                m_stats.currentTickRate =
                    (m_stats.totalTicksProcessed <= 1)
                        ? instantRate
                        : (m_stats.currentTickRate * (1.0f - rateAlpha) + instantRate * rateAlpha);
            }
            else
            {
                m_stats.currentTickRate = m_config.tickRate;
            }
            m_stats.totalBytesIn = netStats.bytesReceived;
            m_stats.totalBytesOut = netStats.bytesSent;
            m_stats.currentPlayers = playerCount;
            m_stats.netIncomingQueueDepth = netStats.incomingQueueDepth;
            m_stats.netOutgoingQueueDepth = netStats.outgoingQueueDepth;
            m_stats.netIncomingQueuePeak = netStats.incomingQueuePeak;
            m_stats.netOutgoingQueuePeak = netStats.outgoingQueuePeak;
        }
    }

    // ============================================================================
    // Tick Loop (background thread)
    // ============================================================================

    void DedicatedServer::TickLoop()
    {
        const auto tickInterval = std::chrono::duration<double>(1.0 / m_config.tickRate);
        auto previousTime = std::chrono::steady_clock::now();
        bool firstTick = true;

        while (m_running.load(std::memory_order_acquire))
        {
            auto currentTime = std::chrono::steady_clock::now();
            const float deltaTime = firstTick ? static_cast<float>(tickInterval.count())
                                              : std::chrono::duration<float>(currentTime - previousTime).count();
            firstTick = false;
            previousTime = currentTime;

            Tick(deltaTime);

            // Sleep until next tick
            auto elapsed = std::chrono::steady_clock::now() - currentTime;
            auto sleepTime = tickInterval - elapsed;
            if (sleepTime > std::chrono::duration<double>::zero())
            {
                std::this_thread::sleep_for(sleepTime);
            }
        }
    }

    // ============================================================================
    // Server Message Processing
    // ============================================================================

    void DedicatedServer::ProcessServerMessages(float /*deltaTime*/)
    {
        // NetworkManager dispatches to registered handlers already.
        // This method is reserved for future server-specific per-tick logic
        // such as anti-cheat validation or rate-limit enforcement.
    }

    void DedicatedServer::RegisterNetworkHandlers()
    {
        m_networkRuntime->RegisterHandler(
            MessageType::Connect,
            [this](const NetworkMessage& msg)
            {
                const auto clients = m_networkRuntime->GetClients();
                const auto clientIt = clients.find(msg.senderID);
                const std::string peerAddress = (clientIt != clients.end()) ? clientIt->second.address : std::string();
                const std::string peerName = (clientIt != clients.end()) ? clientIt->second.name : std::string();

                if (IsBanned(msg.senderID, peerAddress, peerName))
                {
                    SPARK_LOG_WARN(Spark::LogCategory::Network, "Rejected banned client %u (addr='%s')", msg.senderID,
                                   peerAddress.c_str());
                    m_networkRuntime->KickClient(msg.senderID, "You are banned from this server");
                    return;
                }

                SPARK_LOG_INFO(Spark::LogCategory::Network, "Client %u connected", msg.senderID);

                uint32_t playerCount = GetPlayerCount();
                {
                    std::lock_guard<std::mutex> lock(m_stateMutex);
                    m_stats.totalConnectionsServed++;
                    if (playerCount > m_stats.peakPlayers)
                    {
                        m_stats.peakPlayers = playerCount;
                    }
                    m_stats.currentPlayers = playerCount;
                }

                if (m_callbacks.onClientConnected)
                {
                    const std::string name = (clientIt != clients.end()) ? clientIt->second.name : "Unknown";
                    m_callbacks.onClientConnected(msg.senderID, name);
                }

                Log("Client " + std::to_string(msg.senderID) + " connected");
            });

        m_networkRuntime->RegisterHandler(MessageType::Disconnect,
                                          [this](const NetworkMessage& msg)
                                          {
                                              const uint32_t playerCount = GetPlayerCount();
                                              {
                                                  std::lock_guard<std::mutex> lock(m_stateMutex);
                                                  m_stats.currentPlayers = playerCount;
                                              }
                                              SPARK_LOG_INFO(Spark::LogCategory::Network, "Client %u disconnected",
                                                             msg.senderID);
                                              if (m_callbacks.onClientDisconnected)
                                              {
                                                  m_callbacks.onClientDisconnected(msg.senderID, "Disconnected");
                                              }
                                              Log("Client " + std::to_string(msg.senderID) + " disconnected");
                                          });

        m_networkRuntime->RegisterHandler(
            MessageType::ChatMessage,
            [this](const NetworkMessage& msg)
            {
                if (msg.payload.empty())
                {
                    return;
                }
                if (m_callbacks.onAuthorizeChat && !m_callbacks.onAuthorizeChat(msg.senderID))
                {
                    return;
                }

                NetBuffer buf;
                buf.WriteBytes(msg.payload.data(), msg.payload.size());
                std::string chatText = buf.ReadString();

                // Chat is never an administration transport. In particular, a
                // leading slash must never reach privileged commands. ExecuteRcon is
                // a trusted in-process API only: remote administration is
                // permanently unavailable in stable-v1 (OD-05).
                NetworkMessage broadcast;
                broadcast.type = MessageType::ChatMessage;
                broadcast.channel = ChannelType::Reliable;
                broadcast.payload = msg.payload;
                m_networkRuntime->SendToAllExcept(msg.senderID, broadcast);

                if (m_callbacks.onChatMessage)
                {
                    m_callbacks.onChatMessage(chatText);
                }
                // The server log also carries the administration audit trail.
                // Remote text is escaped into one bounded field so a client
                // cannot end its record and forge an audit line.
                Log("Chat: client=" + std::to_string(msg.senderID) + " bytes=" + std::to_string(chatText.size()) +
                    " text=\"" + EscapeRemoteTextForLog(chatText) + "\"");
            });
    }

    void DedicatedServer::ClearNetworkHandlers()
    {
        m_networkRuntime->ClearHandlers();
    }

    // ============================================================================
    // Match State
    // ============================================================================

    void DedicatedServer::StartMatch()
    {
        std::string currentMap;
        float matchTimeRemaining = 0.0f;
        {
            std::lock_guard<std::mutex> lock(m_stateMutex);
            m_matchInProgress = true;
            m_matchTimeRemaining = m_config.timeLimitMinutes * 60.0f;
            m_currentRound = 1;
            m_stateSyncTimer = 0.0f;
            m_stats.matchTimeRemaining = m_matchTimeRemaining;
            m_stats.currentRound = m_currentRound;
            currentMap = m_currentMap;
            matchTimeRemaining = m_matchTimeRemaining;
        }

        // Broadcast match start to all clients
        NetworkMessage msg;
        msg.type = MessageType::MatchStart;
        msg.channel = ChannelType::Reliable;
        NetBuffer buf;
        buf.WriteString(currentMap);
        buf.WriteUint8(static_cast<uint8_t>(m_config.gameMode));
        buf.WriteFloat(matchTimeRemaining);
        buf.WriteUint32(static_cast<uint32_t>(m_config.scoreLimit));
        msg.payload = buf.GetData();
        m_networkRuntime->SendToAll(msg);

        SPARK_LOG_INFO(Spark::LogCategory::Network, "Match started on map '%s' (mode: %d, time limit: %.0fs)",
                       currentMap.c_str(), static_cast<int>(m_config.gameMode), matchTimeRemaining);
        Log("Match started on map '" + currentMap + "'");
    }

    void DedicatedServer::EndMatch()
    {
        std::string currentMap;
        int endedRound = 1;
        bool advanceRound = false;
        {
            std::lock_guard<std::mutex> lock(m_stateMutex);
            if (!m_matchInProgress)
            {
                return;
            }
            m_matchInProgress = false;
            currentMap = m_currentMap;
            endedRound = m_currentRound;
            advanceRound = (m_currentRound < m_config.roundCount);
            if (advanceRound)
            {
                m_currentRound++;
                m_stats.currentRound = m_currentRound;
            }
        }

        // Broadcast match end
        NetworkMessage msg;
        msg.type = MessageType::MatchEnd;
        msg.channel = ChannelType::Reliable;
        NetBuffer buf;
        buf.WriteString(currentMap);
        buf.WriteUint32(static_cast<uint32_t>(endedRound));
        msg.payload = buf.GetData();
        m_networkRuntime->SendToAll(msg);

        Log("Match ended on map '" + currentMap + "'");

        // Advance round or map
        if (advanceRound)
        {
            StartMatch();
        }
        else
        {
            // Rotate to next map
            RotateToNextMap();
            {
                std::lock_guard<std::mutex> lock(m_stateMutex);
                m_currentRound = 1;
                m_stats.currentRound = m_currentRound;
            }
            StartMatch();
        }
    }

    void DedicatedServer::UpdateMatchState(float deltaTime)
    {
        bool matchExpired = false;
        bool shouldSync = false;
        float matchTimeRemaining = 0.0f;
        int currentRound = 1;
        uint32_t currentPlayers = 0;

        {
            std::lock_guard<std::mutex> lock(m_stateMutex);
            if (!m_matchInProgress)
            {
                return;
            }

            m_matchTimeRemaining -= deltaTime;
            if (m_matchTimeRemaining <= 0.0f)
            {
                m_matchTimeRemaining = 0.0f;
                matchExpired = true;
            }
            m_stats.matchTimeRemaining = m_matchTimeRemaining;

            m_stateSyncTimer += deltaTime;
            if (m_stateSyncTimer >= 5.0f)
            {
                m_stateSyncTimer = 0.0f;
                shouldSync = true;
                matchTimeRemaining = m_matchTimeRemaining;
                currentRound = m_currentRound;
                currentPlayers = m_stats.currentPlayers;
            }
        }

        if (matchExpired)
        {
            EndMatch();
            return;
        }

        // Periodically sync game state to clients
        if (shouldSync)
        {
            NetworkMessage msg;
            msg.type = MessageType::GameStateSync;
            msg.channel = ChannelType::Unreliable;
            NetBuffer buf;
            buf.WriteFloat(matchTimeRemaining);
            buf.WriteUint32(static_cast<uint32_t>(currentRound));
            buf.WriteUint32(currentPlayers);
            msg.payload = buf.GetData();
            m_networkRuntime->SendToAll(msg);
        }
    }

    // ============================================================================
    // Map Management
    // ============================================================================

    void DedicatedServer::ChangeMap(const std::string& mapName)
    {
        SPARK_VALIDATE_NOT_EMPTY(Spark::LogCategory::Network, mapName);
        if (IsMatchInProgress())
        {
            EndMatch();
        }

        {
            std::lock_guard<std::mutex> lock(m_stateMutex);
            m_currentMap = mapName;
            m_stats.currentMap = m_currentMap;

            // Update rotation index if this map is in the list
            for (size_t i = 0; i < m_config.mapRotation.size(); ++i)
            {
                if (m_config.mapRotation[i] == mapName)
                {
                    m_currentMapIndex = static_cast<int>(i);
                    m_stats.currentMapIndex = m_currentMapIndex;
                    break;
                }
            }
        }

        if (m_callbacks.onMapChanged)
        {
            m_callbacks.onMapChanged(mapName);
        }

        SPARK_LOG_INFO(Spark::LogCategory::Network, "Map changed to '%s'", mapName.c_str());
        Log("Map changed to '" + mapName + "'");
        StartMatch();
    }

    void DedicatedServer::RotateToNextMap()
    {
        std::string nextMap;
        {
            std::lock_guard<std::mutex> lock(m_stateMutex);
            if (m_config.mapRotation.empty())
            {
                return;
            }

            if (m_config.randomizeMapOrder)
            {
                // Simple pseudo-random: use tick count as seed
                int idx = static_cast<int>(m_stats.totalTicksProcessed % m_config.mapRotation.size());
                m_currentMapIndex = idx;
            }
            else
            {
                m_currentMapIndex = (m_currentMapIndex + 1) % static_cast<int>(m_config.mapRotation.size());
            }

            m_currentMap = m_config.mapRotation[static_cast<size_t>(m_currentMapIndex)];
            m_stats.currentMap = m_currentMap;
            m_stats.currentMapIndex = m_currentMapIndex;
            nextMap = m_currentMap;
        }

        if (m_callbacks.onMapChanged)
        {
            m_callbacks.onMapChanged(nextMap);
        }

        Log("Map rotated to '" + nextMap + "'");
    }

    // ============================================================================
    // Player Management
    // ============================================================================

    void DedicatedServer::KickPlayer(ClientID id, const std::string& reason)
    {
        SPARK_WARN_IF(Spark::LogCategory::Network, reason.empty(), "KickPlayer called with empty reason");
        m_networkRuntime->KickClient(id, reason);
        const uint32_t playerCount = GetPlayerCount();
        {
            std::lock_guard<std::mutex> lock(m_stateMutex);
            m_stats.currentPlayers = playerCount;
        }
        Log("Kicked client " + std::to_string(id) + ": " + reason);
    }

    void DedicatedServer::BanPlayer(ClientID id, const std::string& reason)
    {
        std::string peerAddress;
        std::string peerIdentity;
        {
            const auto clients = m_networkRuntime->GetClients();
            const auto it = clients.find(id);
            if (it != clients.end())
            {
                peerAddress = it->second.address;
                peerIdentity = it->second.name;
            }
        }
        {
            std::lock_guard<std::mutex> lock(m_banMutex);
            if (!Spark::ContainerUtils::Contains(m_bannedClients, id))
            {
                m_bannedClients.push_back(id);
            }
            if (!peerAddress.empty())
            {
                m_bannedAddresses.insert(peerAddress);
            }
            if (!peerIdentity.empty())
            {
                m_bannedIdentities.insert(peerIdentity);
            }
        }
        KickPlayer(id, "Banned: " + reason);
        Log("Banned client " + std::to_string(id) + ": " + reason);
    }

    void DedicatedServer::BanAddress(const std::string& address, const std::string& reason)
    {
        if (address.empty())
        {
            return;
        }
        {
            std::lock_guard<std::mutex> lock(m_banMutex);
            m_bannedAddresses.insert(address);
        }
        // Kick any currently connected clients matching this IP address.
        const auto clients = m_networkRuntime->GetClients();
        for (const auto& [id, info] : clients)
        {
            if (info.address == address)
            {
                KickPlayer(id, "Banned: " + reason);
            }
        }
        Log("Banned address " + address + ": " + reason);
    }

    void DedicatedServer::BanIdentity(const std::string& identity, const std::string& reason)
    {
        if (identity.empty())
        {
            return;
        }
        {
            std::lock_guard<std::mutex> lock(m_banMutex);
            m_bannedIdentities.insert(identity);
        }
        const auto clients = m_networkRuntime->GetClients();
        for (const auto& [id, info] : clients)
        {
            if (info.name == identity)
            {
                KickPlayer(id, "Banned: " + reason);
            }
        }
        Log("Banned identity " + EscapeRemoteTextForLog(identity) + ": " + reason);
    }

    bool DedicatedServer::IsBanned(ClientID id, const std::string& address, const std::string& identity) const
    {
        std::lock_guard<std::mutex> lock(m_banMutex);
        if (id != INVALID_CLIENT && Spark::ContainerUtils::Contains(m_bannedClients, id))
        {
            return true;
        }
        if (!address.empty() && m_bannedAddresses.contains(address))
        {
            return true;
        }
        if (!identity.empty() && m_bannedIdentities.contains(identity))
        {
            return true;
        }
        return false;
    }

    std::vector<ClientInfo> DedicatedServer::GetConnectedClients() const
    {
        std::vector<ClientInfo> result;
        const auto& clients = m_networkRuntime->GetClients();
        result.reserve(clients.size());
        for (const auto& [id, info] : clients)
        {
            result.push_back(info);
        }
        return result;
    }

    uint32_t DedicatedServer::GetPlayerCount() const
    {
        return static_cast<uint32_t>(m_networkRuntime->GetClients().size());
    }

    // ============================================================================
    // Trusted local administration (legacy RCON API names)
    // ============================================================================

    void DedicatedServer::RegisterRconCommand(const std::string& name, const std::string& description,
                                              std::function<std::string(const std::vector<std::string>&)> handler)
    {
        std::lock_guard<std::mutex> lock(m_rconMutex);
        m_rconCommands.push_back({name, description, std::move(handler)});
    }

    std::vector<RconCommand> DedicatedServer::GetRconCommands() const
    {
        std::lock_guard<std::mutex> lock(m_rconMutex);
        return m_rconCommands;
    }

    std::string DedicatedServer::ExecuteRcon(const std::string& commandLine)
    {
        std::string cmdName;
        std::vector<std::string> args;
        ParseRconCommandLine(commandLine, cmdName, args);

        std::function<std::string(const std::vector<std::string>&)> handler;
        {
            std::lock_guard<std::mutex> lock(m_rconMutex);
            for (const auto& cmd : m_rconCommands)
            {
                if (cmd.name == cmdName && cmd.handler)
                {
                    handler = cmd.handler;
                    break;
                }
            }
        }

        // Handlers may query or register RCON commands (the built-in help
        // handler does exactly that), so never invoke one while holding the
        // registry mutex.
        if (handler)
        {
            // Arguments and response bodies may contain reusable secrets. Only
            // retain a bounded, log-safe identifier for a registered command.
            const std::string auditName =
                !cmdName.empty() && cmdName.size() <= 64 &&
                        cmdName.find_first_not_of(
                            "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.-") == std::string::npos
                    ? cmdName
                    : "<redacted>";
            std::string response;
            try
            {
                response = handler(args);
            }
            catch (...)
            {
                // The exception text may echo arguments, so it is neither
                // logged nor returned; the attempt itself is still audited.
                SPARK_LOG_WARN(Spark::LogCategory::Network, "RCON: command=%s disposition=failed", auditName.c_str());
                Log("RCON: command=" + auditName + " disposition=failed");
                return "Command failed: " + auditName;
            }
            // Record the audit line before host callbacks run so a throwing
            // callback cannot erase the record of a dispatched command.
            Log("RCON: command=" + auditName + " disposition=dispatched");
            if (m_callbacks.onRconCommand)
            {
                m_callbacks.onRconCommand(commandLine, response);
            }
            return response;
        }

        std::string err = "Unknown command: " + cmdName;
        SPARK_LOG_WARN(Spark::LogCategory::Network, "RCON: command=<unknown> disposition=unknown_command");
        Log("RCON: command=<unknown> disposition=unknown_command");
        return err;
    }

    void DedicatedServer::RegisterBuiltInRconCommands()
    {
        RegisterRconCommand("help", "List available commands",
                            [this](const std::vector<std::string>&)
                            {
                                std::lock_guard<std::mutex> lock(m_rconMutex);
                                std::ostringstream oss;
                                oss << "Available commands:\n";
                                for (const auto& cmd : m_rconCommands)
                                {
                                    oss << "  " << cmd.name << " — " << cmd.description << "\n";
                                }
                                return oss.str();
                            });

        RegisterRconCommand("status", "Show server status",
                            [this](const std::vector<std::string>&) { return Console_GetStatus(); });

        RegisterRconCommand("kick", "Kick a player: kick <id> [reason]",
                            [this](const std::vector<std::string>& args)
                            {
                                if (args.empty())
                                {
                                    return std::string("Usage: kick <clientID> [reason]");
                                }
                                try
                                {
                                    ClientID id = static_cast<ClientID>(std::stoul(args[0]));
                                    std::string reason = (args.size() > 1) ? args[1] : "Kicked by admin";
                                    KickPlayer(id, reason);
                                    return std::format("Kicked client {}", id);
                                }
                                catch (const std::exception&)
                                {
                                    return std::format("Invalid client ID: {}", args[0]);
                                }
                            });

        RegisterRconCommand("ban", "Ban a player: ban <id> [reason]",
                            [this](const std::vector<std::string>& args)
                            {
                                if (args.empty())
                                {
                                    return std::string("Usage: ban <clientID> [reason]");
                                }
                                try
                                {
                                    ClientID id = static_cast<ClientID>(std::stoul(args[0]));
                                    std::string reason = (args.size() > 1) ? args[1] : "Banned by admin";
                                    BanPlayer(id, reason);
                                    return std::format("Banned client {}", id);
                                }
                                catch (const std::exception&)
                                {
                                    return std::format("Invalid client ID: {}", args[0]);
                                }
                            });

        RegisterRconCommand("map", "Change map: map <name>",
                            [this](const std::vector<std::string>& args)
                            {
                                if (args.empty())
                                {
                                    return std::format("Current map: {}", GetCurrentMap());
                                }
                                ChangeMap(args[0]);
                                return std::format("Changing map to {}", args[0]);
                            });

        RegisterRconCommand("say", "Broadcast server message: say <text>",
                            [this](const std::vector<std::string>& args)
                            {
                                if (args.empty())
                                {
                                    return std::string("Usage: say <message>");
                                }
                                std::string text;
                                for (size_t i = 0; i < args.size(); ++i)
                                {
                                    if (i > 0)
                                    {
                                        text += " ";
                                    }
                                    text += args[i];
                                }
                                NetworkMessage msg;
                                msg.type = MessageType::ChatMessage;
                                msg.channel = ChannelType::Reliable;
                                NetBuffer buf;
                                buf.WriteString("[SERVER] " + text);
                                msg.payload = buf.GetData();
                                m_networkRuntime->SendToAll(msg);
                                return std::format("Broadcast: {}", text);
                            });

        RegisterRconCommand("players", "List connected players",
                            [this](const std::vector<std::string>&)
                            {
                                auto clients = GetConnectedClients();
                                std::ostringstream oss;
                                oss << "Connected players (" << clients.size() << "):\n";
                                for (const auto& c : clients)
                                {
                                    oss << "  [" << c.id << "] " << c.name << " | Ping: " << c.stats.ping << "ms\n";
                                }
                                return oss.str();
                            });

        RegisterRconCommand("endmatch", "End the current match",
                            [this](const std::vector<std::string>&)
                            {
                                EndMatch();
                                return std::string("Match ended");
                            });

        RegisterRconCommand("nextmap", "Skip to the next map in rotation",
                            [this](const std::vector<std::string>&)
                            {
                                RotateToNextMap();
                                StartMatch();
                                return std::format("Rotated to map: {}", GetCurrentMap());
                            });

        // Shutdown is intentionally not a command handler. ExecuteRcon may run
        // on the server tick thread, where Stop() would attempt to join itself.
        // The owning host must request shutdown and call Stop() from its control
        // thread after command dispatch returns.
    }

    void DedicatedServer::ParseRconCommandLine(const std::string& commandLine, std::string& outName,
                                               std::vector<std::string>& outArgs)
    {
        std::istringstream stream(commandLine);
        stream >> outName;
        std::string arg;
        while (stream >> arg)
        {
            outArgs.push_back(arg);
        }
    }

    // ============================================================================
    // LAN Discovery
    // ============================================================================

    LanBroadcastSnapshot DedicatedServer::GetLanBroadcastSnapshot() const
    {
        std::lock_guard<std::mutex> lock(m_stateMutex);
        LanBroadcastSnapshot snapshot;
        snapshot.server.serverName = m_config.serverName;
        snapshot.server.mapName = m_currentMap;
        snapshot.server.gameMode = m_config.gameMode;
        snapshot.server.port = m_config.port;
        snapshot.server.currentPlayers = static_cast<int>(m_stats.currentPlayers);
        snapshot.server.maxPlayers = m_config.maxClients;
        snapshot.broadcastPort = m_config.lanBroadcastPort;
        snapshot.intervalSeconds = m_lanBroadcastInterval;
        return snapshot;
    }

    ServerStats DedicatedServer::GetStats() const
    {
        std::lock_guard<std::mutex> lock(m_stateMutex);
        return m_stats;
    }

    void DedicatedServer::StartLanBroadcast()
    {
        std::lock_guard<std::mutex> lifecycleLock(m_lanBroadcastLifecycleMutex);
        // The captured ServerConfig is the sole authority for advertisement.
        // A direct method call must not widen a disabled server policy.
        if (!m_config.enableLanBroadcast || !m_config.endpointPolicy.IsValid())
        {
            return;
        }
        if (m_lanBroadcastActive.load(std::memory_order_acquire))
        {
            return;
        }

        // A worker that failed during socket setup has exited but remains
        // joinable until reclaimed. Join it before replacing the thread object.
        if (m_lanBroadcastThread.joinable())
        {
            m_lanBroadcastThread.join();
        }

        m_lanBroadcastActive.store(true, std::memory_order_release);

        try
        {
            m_lanBroadcastThread = std::thread(
                [this]()
                {
                    struct ActiveReset
                    {
                        std::atomic<bool>& active;
                        ~ActiveReset() { active.store(false, std::memory_order_release); }
                    } activeReset{m_lanBroadcastActive};

                    // Create a UDP socket for broadcasting.
                    const SOCKET broadcastSocket = m_lanSocketFactory();
                    if (broadcastSocket == INVALID_SOCKET)
                    {
                        return;
                    }

                    sockaddr_in localAddress{};
                    localAddress.sin_family = AF_INET;
                    localAddress.sin_port = 0;
                    localAddress.sin_addr.s_addr = htonl(m_config.endpointPolicy.BindAddress());
                    if (::bind(broadcastSocket, reinterpret_cast<const sockaddr*>(&localAddress),
                               sizeof(localAddress)) == SOCKET_ERROR)
                    {
#ifdef SPARK_PLATFORM_WINDOWS
                        closesocket(broadcastSocket);
#else
                        close(broadcastSocket);
#endif
                        return;
                    }

                    // A loopback policy uses local unicast discovery. Private-LAN
                    // discovery uses a broadcast from the one explicitly bound
                    // interface; the socket is never allowed to choose an interface.
                    if (m_config.endpointPolicy.PeerScope() == NetworkPeerScope::PrivateLan)
                    {
                        int broadcastEnable = 1;
                        if (setsockopt(broadcastSocket, SOL_SOCKET, SO_BROADCAST,
                                       reinterpret_cast<const char*>(&broadcastEnable),
                                       sizeof(broadcastEnable)) == SOCKET_ERROR)
                        {
#ifdef SPARK_PLATFORM_WINDOWS
                            closesocket(broadcastSocket);
#else
                            close(broadcastSocket);
#endif
                            return;
                        }
                    }

                    sockaddr_in broadcastAddr{};
                    broadcastAddr.sin_family = AF_INET;
                    broadcastAddr.sin_addr.s_addr =
                        m_config.endpointPolicy.PeerScope() == NetworkPeerScope::LoopbackOnly
                            ? htonl(m_config.endpointPolicy.BindAddress())
                            : htonl(m_config.endpointPolicy.BroadcastAddress());

                    while (m_lanBroadcastActive.load(std::memory_order_acquire))
                    {
                        const LanBroadcastSnapshot snapshot = GetLanBroadcastSnapshot();
                        broadcastAddr.sin_port = htons(snapshot.broadcastPort);

                        // Serialize the immutable snapshot; no server-owned state is
                        // read after the state mutex is released.
                        NetBuffer buf;
                        buf.WriteUint32(0x5350524B); // "SPRK"
                        buf.WriteString(snapshot.server.serverName);
                        buf.WriteString(snapshot.server.mapName);
                        buf.WriteUint8(static_cast<uint8_t>(snapshot.server.gameMode));
                        buf.WriteUint16(snapshot.server.port);
                        buf.WriteUint32(static_cast<uint32_t>(snapshot.server.currentPlayers));
                        buf.WriteUint32(static_cast<uint32_t>(snapshot.server.maxPlayers));

                        const auto& data = buf.GetData();
                        sendto(broadcastSocket, reinterpret_cast<const char*>(data.data()),
                               static_cast<int>(data.size()), 0, reinterpret_cast<const sockaddr*>(&broadcastAddr),
                               sizeof(broadcastAddr));

                        // Sleep between broadcasts
                        const auto sleepTime = std::chrono::duration<float>(snapshot.intervalSeconds);
                        const auto endTime = std::chrono::steady_clock::now() + sleepTime;
                        while (std::chrono::steady_clock::now() < endTime &&
                               m_lanBroadcastActive.load(std::memory_order_acquire))
                        {
                            std::this_thread::sleep_for(std::chrono::milliseconds(100));
                        }
                    }

#ifdef SPARK_PLATFORM_WINDOWS
                    closesocket(broadcastSocket);
#else
                    close(broadcastSocket);
#endif
                });
        }
        catch (...)
        {
            m_lanBroadcastActive.store(false, std::memory_order_release);
            throw;
        }
    }

    void DedicatedServer::StopLanBroadcast()
    {
        std::lock_guard<std::mutex> lifecycleLock(m_lanBroadcastLifecycleMutex);
        m_lanBroadcastActive.store(false, std::memory_order_release);
        if (m_lanBroadcastThread.joinable())
        {
            m_lanBroadcastThread.join();
        }
    }

    std::vector<ServerBroadcastInfo> DedicatedServer::DiscoverLanServers(uint16_t broadcastPort, int timeoutMs,
                                                                         const NetworkEndpointPolicy& endpointPolicy)
    {
        std::vector<ServerBroadcastInfo> servers;
        if (!endpointPolicy.IsValid())
        {
            return servers;
        }
        if (timeoutMs < 0)
        {
            timeoutMs = 0;
        }

#ifdef SPARK_PLATFORM_WINDOWS
        WinsockScope winsock;
        if (!winsock.Ok())
        {
            return servers;
        }
#endif

        SOCKET listenSocket = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (listenSocket == INVALID_SOCKET)
        {
            return servers;
        }

        // Allow address reuse
        int reuseAddr = 1;
        setsockopt(listenSocket, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&reuseAddr),
                   sizeof(reuseAddr));

        // Bind to broadcast port
        sockaddr_in bindAddr{};
        bindAddr.sin_family = AF_INET;
        bindAddr.sin_port = htons(broadcastPort);
        bindAddr.sin_addr.s_addr = htonl(endpointPolicy.DiscoveryReceiveBindAddress());

        if (::bind(listenSocket, reinterpret_cast<const sockaddr*>(&bindAddr), sizeof(bindAddr)) == SOCKET_ERROR)
        {
#ifdef SPARK_PLATFORM_WINDOWS
            closesocket(listenSocket);
#else
            close(listenSocket);
#endif
            return servers;
        }

        // Set non-blocking
#ifdef SPARK_PLATFORM_WINDOWS
        u_long nonBlocking = 1;
        ioctlsocket(listenSocket, FIONBIO, &nonBlocking);
#else
        int flags = fcntl(listenSocket, F_GETFL, 0);
        fcntl(listenSocket, F_SETFL, flags | O_NONBLOCK);
#endif

        auto startTime = std::chrono::steady_clock::now();
        auto timeout = std::chrono::milliseconds(timeoutMs);

        while (std::chrono::steady_clock::now() - startTime < timeout)
        {
            uint8_t recvBuf[1024];
            sockaddr_in senderAddr{};
            socklen_t senderLen = sizeof(senderAddr);

            int received = recvfrom(listenSocket, reinterpret_cast<char*>(recvBuf), sizeof(recvBuf), 0,
                                    reinterpret_cast<sockaddr*>(&senderAddr), &senderLen);

            if (received > 0)
            {
                if (senderAddr.sin_family != AF_INET ||
                    !endpointPolicy.AllowsPeerAddress(ntohl(senderAddr.sin_addr.s_addr)))
                {
                    continue;
                }

                NetBuffer buf;
                buf.WriteBytes(recvBuf, static_cast<size_t>(received));

                uint32_t magic = buf.ReadUint32();
                if (magic != 0x5350524B) // "SPRK"
                {
                    continue;
                }

                ServerBroadcastInfo info;
                info.serverName = buf.ReadString();
                info.mapName = buf.ReadString();
                const uint8_t rawGameMode = buf.ReadUint8();
                info.port = buf.ReadUint16();
                const uint32_t rawCurrentPlayers = buf.ReadUint32();
                const uint32_t rawMaxPlayers = buf.ReadUint32();

                const auto isPrintableBounded = [](const std::string& s)
                {
                    if (s.size() > 128)
                    {
                        return false;
                    }
                    for (unsigned char c : s)
                    {
                        if (c < 0x20 || c >= 0x7F)
                        {
                            return false;
                        }
                    }
                    return true;
                };

                if (!buf.HasError() && rawGameMode <= static_cast<uint8_t>(GameModeType::Custom) &&
                    rawMaxPlayers <= static_cast<uint32_t>(MAX_SERVER_CLIENTS) && rawCurrentPlayers <= rawMaxPlayers &&
                    isPrintableBounded(info.serverName) && isPrintableBounded(info.mapName))
                {
                    info.gameMode = static_cast<GameModeType>(rawGameMode);
                    info.currentPlayers = static_cast<int>(rawCurrentPlayers);
                    info.maxPlayers = static_cast<int>(rawMaxPlayers);
                    servers.push_back(std::move(info));
                }
            }
            else
            {
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
            }
        }

#ifdef SPARK_PLATFORM_WINDOWS
        closesocket(listenSocket);
#else
        close(listenSocket);
#endif
        return servers;
    }

    // ============================================================================
    // Console / Logging
    // ============================================================================

    std::string DedicatedServer::Console_GetStatus() const
    {
        ServerStats stats;
        std::string currentMap;
        bool matchInProgress = false;
        float matchTimeRemaining = 0.0f;
        int currentRound = 1;
        {
            std::lock_guard<std::mutex> lock(m_stateMutex);
            stats = m_stats;
            currentMap = m_currentMap;
            matchInProgress = m_matchInProgress;
            matchTimeRemaining = m_matchTimeRemaining;
            currentRound = m_currentRound;
        }
        std::ostringstream oss;
        oss << "=== Dedicated Server Status ===\n";
        oss << "Name:       " << m_config.serverName << "\n";
        oss << "Running:    " << (m_running.load(std::memory_order_acquire) ? "YES" : "NO") << "\n";
        oss << "Port:       " << m_config.port << "\n";
        oss << "Bind:       " << FormatIPv4Address(m_config.endpointPolicy.BindAddress()) << "\n";
        oss << "Players:    " << stats.currentPlayers << "/" << m_config.maxClients << " (peak: " << stats.peakPlayers
            << ")\n";
        oss << "Map:        " << currentMap << "\n";
        oss << "Game Mode:  " << static_cast<int>(m_config.gameMode) << "\n";
        oss << "Match:      " << (matchInProgress ? "In Progress" : "Not Active") << "\n";
        if (matchInProgress)
        {
            int mins = static_cast<int>(matchTimeRemaining) / 60;
            int secs = static_cast<int>(matchTimeRemaining) % 60;
            oss << "Time Left:  " << mins << ":" << std::setw(2) << std::setfill('0') << secs << "\n";
            oss << "Round:      " << currentRound << "/" << m_config.roundCount << "\n";
        }
        oss << "Tick Rate:  " << std::fixed << std::setprecision(1) << stats.currentTickRate << " Hz\n";
        oss << "Avg Tick:   " << std::fixed << std::setprecision(2) << stats.averageTickMs << " ms\n";
        oss << "Peak Tick:  " << std::fixed << std::setprecision(2) << stats.peakTickMs << " ms\n";
        oss << "Uptime:     " << static_cast<int>(stats.uptimeSeconds) << "s\n";
        oss << "Total Ticks:" << stats.totalTicksProcessed << "\n";
        oss << "Connections:" << stats.totalConnectionsServed << "\n";
        oss << "LAN Bcast:  " << (m_lanBroadcastActive.load(std::memory_order_acquire) ? "ON" : "OFF") << "\n";
        oss << "Admin Cmds: LOCAL API ONLY\n";
        return oss.str();
    }

    std::string DedicatedServer::EscapeRemoteTextForLog(std::string_view text)
    {
        static constexpr char kHexDigits[] = "0123456789ABCDEF";
        const std::size_t copied = std::min(text.size(), kMaxLoggedRemoteTextBytes);

        std::string escaped;
        escaped.reserve(copied + 16);
        for (std::size_t i = 0; i < copied; ++i)
        {
            const auto byte = static_cast<unsigned char>(text[i]);
            switch (byte)
            {
            case '\\':
                escaped += "\\\\";
                break;
            case '"':
                escaped += "\\\"";
                break;
            case '\n':
                escaped += "\\n";
                break;
            case '\r':
                escaped += "\\r";
                break;
            case '\t':
                escaped += "\\t";
                break;
            default:
                if (byte < 0x20 || byte >= 0x7F)
                {
                    escaped += "\\x";
                    escaped += kHexDigits[(byte >> 4) & 0x0F];
                    escaped += kHexDigits[byte & 0x0F];
                }
                else
                {
                    escaped += static_cast<char>(byte);
                }
                break;
            }
        }

        if (text.size() > copied)
        {
            escaped += "...[truncated]";
        }
        return escaped;
    }

    void DedicatedServer::Log(const std::string& message)
    {
        // Timestamp
        auto now = std::chrono::system_clock::now();
        auto timeT = std::chrono::system_clock::to_time_t(now);
        std::tm timeInfo{};
#ifdef SPARK_PLATFORM_WINDOWS
        localtime_s(&timeInfo, &timeT);
#else
        localtime_r(&timeT, &timeInfo);
#endif

        std::ostringstream oss;
        oss << "[" << std::put_time(&timeInfo, "%H:%M:%S") << "] " << message;
        std::string formatted = oss.str();

        {
            std::lock_guard<std::mutex> lock(m_logMutex);
            if (m_config.enableLogging && !m_config.logFilePath.empty())
            {
                std::ofstream logFile(m_config.logFilePath, std::ios::app);
                if (logFile.is_open())
                {
                    logFile << formatted << "\n";
                }
            }
        }

        if (m_callbacks.onLogMessage)
        {
            m_callbacks.onLogMessage(formatted);
        }
    }

} // namespace Spark::Net

#endif // ENABLE_NETWORKING
