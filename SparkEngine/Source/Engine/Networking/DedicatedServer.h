/**
 * @file DedicatedServer.h
 * @brief Dedicated game server with full lifecycle management
 * @author Spark Engine Team
 * @date 2025
 *
 * Provides a standalone dedicated server implementation for hosting
 * multiplayer FPS matches without a rendering client. Supports:
 * - Headless server startup and tick loop
 * - Server configuration (max players, tick rate, maps, game modes)
 * - Map rotation with automatic level transitions
 * - Trusted in-process administration command dispatch (legacy RCON API names)
 * - LAN broadcast discovery so clients on the local network can find the server
 * - Graceful shutdown with client notification
 * - Server-side game state authority
 *
 * All networking code is guarded by ENABLE_NETWORKING.
 */

#pragma once

#include "../../Core/Platform.h"
#include "INetworkRuntime.h"
#include "NetworkManagerRuntimeAdapter.h"

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_set>
#include <vector>

#ifdef ENABLE_NETWORKING

// Windows headers may redefine SendMessage; keep our namespace clean.
#ifdef SendMessage
#undef SendMessage
#endif

namespace Spark::Net
{

    // ============================================================================
    // Server Configuration
    // ============================================================================

    /// @brief Game mode identifiers matching FPSToolsPanel definitions
    enum class GameModeType : uint8_t
    {
        Deathmatch = 0,
        TeamDeathmatch,
        CaptureTheFlag,
        Domination,
        SearchAndDestroy,
        FreeForAll,
        Custom
    };

    /// @brief Full server configuration used to launch a dedicated server
    struct ServerConfig
    {
        // Identity
        std::string serverName = "Spark Dedicated Server";
        std::string motd; ///< Message of the day shown on connect

        // Network
        uint16_t port = DEFAULT_PORT;
        int maxClients = 32;
        NetworkEndpointPolicy endpointPolicy = CaptureNetworkEndpointPolicy(); ///< Immutable socket/peer boundary.
        float tickRate = 60.0f;                                                ///< Server simulation ticks per second
        float clientTimeoutSeconds = 30.0f; ///< Kick after this many seconds of silence
        float heartbeatIntervalSeconds = 1.0f;

        // Game
        GameModeType gameMode = GameModeType::Deathmatch;
        std::string customGameModeName; ///< For GameModeType::Custom
        int scoreLimit = 50;
        float timeLimitMinutes = 15.0f;
        int roundCount = 1;
        bool friendlyFire = false;
        bool autoBalanceTeams = true;

        // Map rotation
        std::vector<std::string> mapRotation;
        bool randomizeMapOrder = false;

        // Administration is trusted in-process only (ExecuteRcon from host
        // code). Remote administration is permanently unavailable in stable-v1
        // (OD-05), so there is deliberately no RCON password or port field that
        // configuration could set. TestSEC100RemoteAdminUnavailableReal.cpp fails
        // the build if rconPassword, rconPort, enableRcon or
        // enableRemoteAdministration is added here.
        bool enableLogging = true;
        std::string logFilePath = "server.log";

        // LAN discovery
        bool enableLanBroadcast = false;
        uint16_t lanBroadcastPort = 27016; ///< UDP port for LAN discovery

        // Performance
        bool enableAntiCheat = false;
        float replicationRate = 20.0f; ///< Entity replication Hz
        int snapshotHistorySize = 64;  ///< Snapshots kept for lag compensation
    };

    // ============================================================================
    // Server Events
    // ============================================================================

    /// @brief Callbacks fired by the dedicated server during its lifecycle
    struct ServerCallbacks
    {
        std::function<void()> onServerStarted; ///< Fired after the server binds and begins listening.
        std::function<void()> onServerStopped; ///< Fired after the server shuts down cleanly.
        std::function<void(ClientID, const std::string&)>
            onClientConnected; ///< Fired when a client completes handshake (id, name).
        std::function<void(ClientID, const std::string&)>
            onClientDisconnected; ///< Fired when a client disconnects or times out (id, reason).
        std::function<void(const std::string&)> onMapChanged;  ///< Fired after a map change completes (new map name).
        std::function<void(const std::string&)> onChatMessage; ///< Fired on incoming chat (formatted message string).
        std::function<void(const std::string&, const std::string&)>
            onRconCommand; ///< Fired on trusted local admin command dispatch (command, response).
        std::function<void(const std::string&)> onLogMessage; ///< Fired on server log output (message).
        std::function<bool(ClientID)> onAuthorizeChat;        ///< Optional authenticated-session admission policy.
    };

    // ============================================================================
    // Server Statistics
    // ============================================================================

    /// @brief Aggregate server performance and match-state metrics.
    struct ServerStats
    {
        float uptimeSeconds = 0.0f;          ///< Seconds since the server started.
        uint64_t totalTicksProcessed = 0;    ///< Total simulation ticks completed.
        float averageTickMs = 0.0f;          ///< Rolling average tick duration (ms).
        float peakTickMs = 0.0f;             ///< Worst-case tick duration seen (ms).
        uint32_t currentPlayers = 0;         ///< Number of currently connected players.
        uint32_t peakPlayers = 0;            ///< High-water mark for simultaneous players.
        uint64_t totalBytesIn = 0;           ///< Cumulative inbound traffic (bytes).
        uint64_t totalBytesOut = 0;          ///< Cumulative outbound traffic (bytes).
        uint32_t totalConnectionsServed = 0; ///< Lifetime connection count (including disconnected).
        float currentTickRate = 0.0f;        ///< Actual ticks per second (may differ from target).

        // Network message queues at the end of the last tick (NetworkStats), for soak/queue-growth checks.
        size_t netIncomingQueueDepth = 0; ///< Incoming messages still queued.
        size_t netOutgoingQueueDepth = 0; ///< Outgoing messages still queued.
        size_t netIncomingQueuePeak = 0;  ///< Largest incoming queue since the network runtime initialized.
        size_t netOutgoingQueuePeak = 0;  ///< Largest outgoing queue since the network runtime initialized.

        // Match state
        std::string currentMap;          ///< Name of the active map (e.g. "de_dust2").
        int currentMapIndex = 0;         ///< Index into the map rotation list.
        float matchTimeRemaining = 0.0f; ///< Seconds remaining in the current match.
        int currentRound = 1;            ///< Current round number (1-based).
    };

    // ============================================================================
    // Administration Command (legacy RCON API name)
    // ============================================================================

    /// @brief A registered administration command (legacy RCON API name).
    struct RconCommand
    {
        std::string name;
        std::string description;
        std::function<std::string(const std::vector<std::string>&)> handler;
    };

    // ============================================================================
    // LAN Discovery
    // ============================================================================

    /// @brief Information broadcast on LAN for server discovery
    struct ServerBroadcastInfo
    {
        std::string serverName;
        std::string mapName;
        GameModeType gameMode = GameModeType::Deathmatch;
        uint16_t port = DEFAULT_PORT;
        int currentPlayers = 0;
        int maxPlayers = 32;
        float ping = 0.0f; ///< Filled in by the discovering client
    };

    /// @brief Immutable state consumed by one LAN broadcast iteration.
    struct LanBroadcastSnapshot
    {
        ServerBroadcastInfo server;
        uint16_t broadcastPort = 27016;
        float intervalSeconds = 3.0f;
    };

    using LanBroadcastSocketFactory = std::function<SOCKET()>;

    // ============================================================================
    // Dedicated Server
    // ============================================================================

    /// @brief Manages a headless dedicated game server
    ///
    /// The DedicatedServer wraps NetworkManager in server mode and adds:
    /// - Fixed-timestep tick loop (runs on a dedicated thread or externally driven)
    /// - Map rotation with automatic transitions
    /// - Trusted in-process administration command registration and dispatch
    /// - LAN broadcast for server discovery
    /// - Server-authoritative match state (score, timer, rounds)
    ///
    /// Thread safety: The server tick loop runs on its own thread when
    /// Start() is used. Trusted host code may dispatch admin commands, kick, and query
    /// methods from any thread — they are protected by internal mutexes.
    class DedicatedServer
    {
      public:
        DedicatedServer();
        explicit DedicatedServer(INetworkRuntime& networkRuntime);
        DedicatedServer(INetworkRuntime& networkRuntime, LanBroadcastSocketFactory lanSocketFactory);
        ~DedicatedServer();

        // Non-copyable
        DedicatedServer(const DedicatedServer&) = delete;
        DedicatedServer& operator=(const DedicatedServer&) = delete;

        // -- Lifecycle --

        /// @brief Start the server with the given configuration.
        /// Launches the tick loop on a background thread.
        /// @return true on success.
        bool Start(const ServerConfig& config);

        /// @brief Stop the server gracefully: notifies clients, flushes
        /// outgoing messages, then shuts down networking.
        void Stop();

        /// @brief Check whether the server is currently running.
        bool IsRunning() const { return m_running.load(std::memory_order_acquire); }

        /// @brief Run a single server tick. Used when driving the loop
        /// externally (e.g. from the editor PIE) instead of Start().
        /// @param deltaTime Seconds since last tick.
        void Tick(float deltaTime);

        /// @brief Initialize the server without starting the background
        /// tick loop. Pair with Tick() for external driving.
        bool InitializeOnly(const ServerConfig& config);

        // -- Map Management --

        /// @brief Load the next map in the rotation.
        void ChangeMap(const std::string& mapName);

        /// @brief Advance to the next map in the rotation list.
        void RotateToNextMap();

        /// @brief Get the name of the currently loaded map (thread-safe copy).
        std::string GetCurrentMap() const
        {
            std::lock_guard<std::mutex> lock(m_stateMutex);
            return m_currentMap;
        }

        // -- Match State --

        /// @brief Start a new match on the current map.
        void StartMatch();

        /// @brief End the current match (triggers score tally, map rotation).
        void EndMatch();

        /// @brief Check if a match is currently in progress (thread-safe).
        bool IsMatchInProgress() const
        {
            std::lock_guard<std::mutex> lock(m_stateMutex);
            return m_matchInProgress;
        }

        /// @brief Get remaining match time in seconds (thread-safe).
        float GetMatchTimeRemaining() const
        {
            std::lock_guard<std::mutex> lock(m_stateMutex);
            return m_matchTimeRemaining;
        }

        // -- Player Management --

        /// @brief Kick a player with an optional reason.
        void KickPlayer(ClientID id, const std::string& reason = "");

        /// @brief Ban a player by client ID, peer IP address, and identity (persists until server restart).
        void BanPlayer(ClientID id, const std::string& reason = "");

        /// @brief Ban a peer IP address directly (persists until server restart).
        void BanAddress(const std::string& address, const std::string& reason = "");

        /// @brief Ban a player identity/name directly (persists until server restart).
        void BanIdentity(const std::string& identity, const std::string& reason = "");

        /// @brief Check whether a client ID, peer address, or identity is currently banned.
        [[nodiscard]] bool IsBanned(ClientID id, const std::string& address = "",
                                    const std::string& identity = "") const;

        /// @brief Get information about all connected clients.
        std::vector<ClientInfo> GetConnectedClients() const;

        /// @brief Get the number of currently connected players.
        uint32_t GetPlayerCount() const;

        // -- Trusted local administration (legacy RCON API names) --

        /// @brief Register a trusted in-process administration command.
        void RegisterRconCommand(const std::string& name, const std::string& description,
                                 std::function<std::string(const std::vector<std::string>&)> handler);

        /// @brief Execute a trusted in-process RCON command string, e.g. "kick 3 cheating".
        /// Network chat is intentionally not an RCON transport, and no remote
        /// administration channel exists or will be added for stable-v1 (OD-05).
        /// Every call writes exactly one audit line, including when the handler
        /// throws; the exception text is never logged or returned.
        /// @return The command response text, or "Command failed: <name>" when the handler threw.
        std::string ExecuteRcon(const std::string& commandLine);

        /// @brief Snapshot of all registered administration commands, taken under the registry lock.
        std::vector<RconCommand> GetRconCommands() const;

        // -- LAN Discovery --

        /// @brief Start broadcasting only when the captured ServerConfig explicitly enables it.
        void StartLanBroadcast();

        /// @brief Stop LAN broadcasting.
        void StopLanBroadcast();

        /// @brief Whether the LAN broadcast worker is currently active.
        bool IsLanBroadcastActive() const { return m_lanBroadcastActive.load(std::memory_order_acquire); }

        /// @brief Capture all state needed to produce one broadcast packet.
        [[nodiscard]] LanBroadcastSnapshot GetLanBroadcastSnapshot() const;

        /// @brief Discover LAN servers (client-side static utility).
        /// @param broadcastPort Port to listen for server broadcasts.
        /// @param timeoutMs How long to listen.
        /// @return List of discovered servers.
        static std::vector<ServerBroadcastInfo> DiscoverLanServers(
            uint16_t broadcastPort = 27016, int timeoutMs = 2000,
            const NetworkEndpointPolicy& endpointPolicy = CaptureNetworkEndpointPolicy());

        // -- Configuration & Stats --

        const ServerConfig& GetConfig() const { return m_config; }
        /// @brief Capture an owned, internally consistent server statistics snapshot.
        [[nodiscard]] ServerStats GetStats() const;
        void SetCallbacks(const ServerCallbacks& callbacks) { m_callbacks = callbacks; }

        /// @brief Console integration: full server status string.
        std::string Console_GetStatus() const;

      private:
        // -- Internal --

        /// @brief The main server tick loop (runs on m_tickThread).
        void TickLoop();

        /// @brief Process server-specific incoming messages.
        void ProcessServerMessages(float deltaTime);

        /// @brief Update match timer, round transitions, score limits.
        void UpdateMatchState(float deltaTime);

        /// @brief Send a LAN broadcast packet (called periodically).
        void SendLanBroadcast();

        /// @brief Register built-in local admin commands (help, status, kick, ban, map, say).
        void RegisterBuiltInRconCommands();
        void RegisterNetworkHandlers();
        void ClearNetworkHandlers();

        /// @brief Log a message to file and callback.
        void Log(const std::string& message);

        /// @brief Maximum number of remote-supplied bytes copied into one server log record.
        static constexpr std::size_t kMaxLoggedRemoteTextBytes = 256;

        /// @brief Render untrusted remote text as a single, unambiguous log field.
        ///
        /// Remote chat reaches Log() after PacketValidator, which deliberately permits
        /// '\n' and '\r'. Written raw, a client could terminate its own record and
        /// forge a following line (for example a fake "RCON: ... disposition=dispatched"
        /// audit record). This escapes backslash, double quote, every byte below 0x20,
        /// 0x7F, and every byte >= 0x80 as \xHH (or \n, \r, \t), so the output is
        /// printable ASCII with no line terminators, and bounds the copied input to
        /// kMaxLoggedRemoteTextBytes, appending "...[truncated]" when it was longer.
        static std::string EscapeRemoteTextForLog(std::string_view text);

        /// @brief Parse an administration command string into name + arguments.
        static void ParseRconCommandLine(const std::string& commandLine, std::string& outName,
                                         std::vector<std::string>& outArgs);

        // State
        ServerConfig m_config;
        ServerCallbacks m_callbacks;
        ServerStats m_stats;
        mutable std::mutex m_stateMutex; ///< Protects statistics and state copied into external snapshots.
        std::atomic<bool> m_running{false};
        bool m_matchInProgress = false;
        float m_matchTimeRemaining = 0.0f;
        int m_currentRound = 1;
        std::string m_currentMap;
        int m_currentMapIndex = 0;
        float m_stateSyncTimer = 0.0f;

        // Tick loop
        std::thread m_tickThread;
        std::chrono::steady_clock::time_point m_startTime;
        std::chrono::steady_clock::time_point m_lastTickStart;
        bool m_hasLastTickStart = false;

        // Trusted local administration (legacy RCON API names)
        std::vector<RconCommand> m_rconCommands;
        mutable std::mutex m_rconMutex;

        // LAN broadcast
        std::atomic<bool> m_lanBroadcastActive{false};
        std::thread m_lanBroadcastThread;
        mutable std::mutex m_lanBroadcastLifecycleMutex; ///< Serializes start/stop and thread replacement.
        LanBroadcastSocketFactory m_lanSocketFactory;
        float m_lanBroadcastInterval = 3.0f; ///< Seconds between broadcasts

        // Bans (in-memory for the session: client IDs, peer IP addresses, and identities)
        std::vector<ClientID> m_bannedClients;
        std::unordered_set<std::string> m_bannedAddresses;
        std::unordered_set<std::string> m_bannedIdentities;
        mutable std::mutex m_banMutex;

        // Logging
        mutable std::mutex m_logMutex;
        INetworkRuntime* m_networkRuntime = nullptr;
    };

} // namespace Spark::Net

#endif // ENABLE_NETWORKING
