/**
 * @file AreaServer.h
 * @brief Area-based server process for scalable multiplayer worlds
 * @author Spark Engine Team
 * @date 2026
 *
 * Inspired by HeroEngine's Area Server architecture, each AreaServer manages
 * a single world area — running its own ECS, physics, AI, and scripting
 * simulation. Multiple AreaServer instances are coordinated by a WorldServer,
 * enabling the engine to support large persistent worlds and MMO-scale
 * multiplayer beyond the single-process DedicatedServer model.
 *
 * Key features:
 * - **Self-contained simulation**: Each area server runs a full game loop
 *   (physics, AI, ECS, scripting) for its area's entities.
 * - **Entity migration**: Entities crossing area boundaries are serialized
 *   and transferred to the adjacent AreaServer.
 * - **Dynamic load balancing**: The WorldServer can reassign areas to
 *   different physical machines based on CPU/memory load.
 * - **Cross-area messaging**: AreaServers can send messages to each other
 *   for interactions spanning area boundaries (e.g., projectiles, voice).
 *
 * ## Relationship to existing systems
 * - Extends `DedicatedServer` concepts but is scoped to a single area
 * - Uses `NetworkManager` for communication with clients and other servers
 * - Integrates with `SeamlessAreaManager` for area definitions
 *
 * All networking code is guarded by ENABLE_NETWORKING.
 */

#pragma once

#include "../../Core/Platform.h"
#include "NetworkManager.h"
#include "AreaServerTypes.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <mutex>
#include <queue>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#ifdef ENABLE_NETWORKING

namespace Spark::Net
{

    class IAreaSimulation;

    // ============================================================================
    // Area Server
    // ============================================================================

    /**
     * @brief Manages a single world area's simulation and client connections
     *
     * An AreaServer is a lightweight server process that runs a complete game
     * simulation for one area of the world. It handles:
     * - Client connections for players in the area
     * - Entity simulation (physics, AI, scripting)
     * - Entity migration to/from adjacent area servers
     * - Cross-area messaging for border interactions
     */
    class AreaServer
    {
      public:
        AreaServer();
        ~AreaServer();

        // Non-copyable
        AreaServer(const AreaServer&) = delete;
        AreaServer& operator=(const AreaServer&) = delete;

        // -- Lifecycle --

        /**
         * @brief Start the area server with the given configuration
         * @return true on success
         */
        bool Start(const AreaServerConfig& config);

        /**
         * @brief Stop the area server gracefully
         */
        void Stop();

        /**
         * @brief Run a single simulation tick (for external driving)
         */
        void Tick(float deltaTime);

        /**
         * @brief Check if the area server is running
         */
        bool IsRunning() const { return m_running.load(std::memory_order_acquire); }

        // -- Simulation Plug-in --

        /**
         * @brief Attach a game-supplied authoritative simulation to this area.
         *
         * The built-in UpdateSimulation() only performs placeholder velocity
         * integration; game modules supply real per-area simulation by
         * implementing IAreaSimulation and attaching it here. The simulation
         * is invoked once per tick, after the built-in velocity integration.
         *
         * @param sim Non-owning pointer; pass nullptr to detach. The caller
         *        must keep the simulation alive until it is detached or the
         *        server is stopped.
         *
         * Threading contract: IAreaSimulation::OnAreaTick() is called on the
         * AreaServer tick thread — the thread spawned by Start(), or whichever
         * thread drives Tick() externally. SetSimulation() itself may be
         * called from any thread (the pointer is published atomically), but
         * after detaching, an OnAreaTick() already in flight on the tick
         * thread may still complete — do not destroy the simulation object
         * until the server is stopped or a subsequent tick has been observed.
         */
        void SetSimulation(IAreaSimulation* sim) { m_simulation.store(sim, std::memory_order_release); }

        // -- Entity Migration --

        /**
         * @brief Accept a migrating entity from another area server
         * @param entity Serialized entity data
         * @return true if the entity was accepted
         */
        bool AcceptMigratingEntity(const MigratingEntity& entity);

        /**
         * @brief Migrate an entity out to another area server
         * @param networkID Entity network ID
         * @param targetAreaId Target area server ID
         * @return true if migration was initiated
         */
        bool MigrateEntityOut(uint32_t networkID, AreaID targetAreaId);

        /**
         * @brief Get a snapshot copy of entities pending migration.
         *
         * Returns a copy taken under m_migrationMutex, so it is safe to call while
         * the tick thread is producing migrations. For consume-and-hand-off, prefer
         * DrainPendingMigrations() — peek-then-clear can lose migrations enqueued
         * between the two calls.
         */
        std::vector<MigratingEntity> GetPendingMigrations() const
        {
            std::lock_guard<std::mutex> lock(m_migrationMutex);
            return m_pendingMigrations;
        }

        /**
         * @brief Atomically remove and return all entities pending migration.
         *
         * Swaps the internal pending list out under m_migrationMutex and returns it
         * by value, so a coordinator thread can process migrations without racing
         * the tick thread that produces them (MigrateEntityOut / CheckEntityBoundaries).
         */
        std::vector<MigratingEntity> DrainPendingMigrations()
        {
            std::lock_guard<std::mutex> lock(m_migrationMutex);
            std::vector<MigratingEntity> drained;
            drained.swap(m_pendingMigrations);
            return drained;
        }

        /**
         * @brief Clear pending migrations after they've been processed
         */
        void ClearPendingMigrations()
        {
            std::lock_guard<std::mutex> lock(m_migrationMutex);
            m_pendingMigrations.clear();
        }

        // -- Cross-Area Communication --

        /**
         * @brief Send a message to another area server
         * @param targetAreaId Target area ID
         * @param msg Message to send
         */
        void SendCrossAreaMessage(AreaID targetAreaId, const NetworkMessage& msg);

        /**
         * @brief Register handler for cross-area messages
         */
        using CrossAreaHandler = std::function<void(AreaID sourceArea, const NetworkMessage&)>;
        void RegisterCrossAreaHandler(MessageType type, CrossAreaHandler handler);

        /// Transport ingress for an authenticated, already admitted client. Thread-safe, no allocation.
        /// Call for every inbound message, including heartbeat packets. Unknown clients are rejected.
        bool ReceiveClientMessage(const NetworkMessage& msg);
        [[nodiscard]] std::optional<std::chrono::steady_clock::time_point> GetLastHeartbeatTime(ClientID id) const;

        /// Bind an owned callback invoked on the tick thread with the destination area and message.
        /// Calls run without the queue mutex, so reentrant sends are safe. Detach before destroying its captures.
        void SetCrossAreaSender(CrossAreaHandler sender);

        /// Atomically consume queued remote deliveries when the coordinator owns transport pumping.
        /// Returns owned messages. Thread-safe and allocates up to kMaxCrossAreaQueue entries.
        std::vector<std::pair<AreaID, NetworkMessage>> DrainCrossAreaMessages();
        static constexpr size_t kMaxCrossAreaQueue = 4096;

        // -- Queries --

        /// Register a client as present in this area
        void AddClient(ClientID clientId);

        /// Remove a client from this area
        void RemoveClient(ClientID clientId);

        /// Get count of connected clients
        uint32_t GetClientCount() const;

        const AreaServerConfig& GetConfig() const { return m_config; }
        AreaServerStats GetStats() const
        {
            std::lock_guard<std::mutex> lock(m_statsMutex);
            return m_stats;
        }
        AreaID GetAreaID() const { return m_config.areaId; }
        const std::string& GetAreaName() const { return m_config.areaName; }

        /// Console status string
        std::string Console_GetStatus() const;

      private:
        void TickLoop();
        void ProcessClientMessages(float deltaTime);
        void ProcessCrossAreaMessages();
        void UpdateSimulation(float deltaTime);
        void CheckEntityBoundaries();

        /// Build a MigratingEntity snapshot from a tracked entity's data, stamping
        /// the current server time and serializing position/velocity/type. Caller
        /// must already hold m_migrationMutex.
        MigratingEntity BuildMigration(uint32_t networkID, const MigratingEntity& tracked) const;

        AreaServerConfig m_config;
        AreaServerStats m_stats;

        /// Game-supplied simulation hook (non-owning; see SetSimulation()).
        std::atomic<IAreaSimulation*> m_simulation{nullptr};
        mutable std::mutex m_statsMutex; ///< Guards m_stats (written by tick thread, read elsewhere)
        std::atomic<bool> m_running{false};
        std::thread m_tickThread;
        std::chrono::steady_clock::time_point m_startTime;

        // Entity migration
        std::vector<MigratingEntity> m_pendingMigrations;
        mutable std::mutex m_migrationMutex;
        /// Upper bound on m_pendingMigrations: producers drop (rather than enqueue)
        /// once this many migrations are already buffered, so a never-drained queue
        /// cannot exhaust memory on the tick thread.
        static constexpr size_t kMaxPendingMigrations = 4096;

        // Cross-area messaging
        std::unordered_map<uint16_t, CrossAreaHandler> m_crossAreaHandlers;
        CrossAreaHandler m_crossAreaSender;
        std::queue<std::pair<AreaID, NetworkMessage>> m_crossAreaMessageQueue;
        mutable std::mutex m_crossAreaMutex;

        // Entity tracking
        std::unordered_map<uint32_t, MigratingEntity> m_trackedEntities;

        // Client tracking for heartbeat timeouts
        struct ClientRecord
        {
            ClientID clientId = INVALID_CLIENT;
            std::chrono::steady_clock::time_point lastHeartbeatTime;
        };
        std::unordered_map<ClientID, ClientRecord> m_connectedClients;
        mutable std::mutex m_clientMutex;

        // Area bounds (axis-aligned bounding box)
        XMFLOAT3 m_boundsMin{-500.0f, -500.0f, -500.0f};
        XMFLOAT3 m_boundsMax{500.0f, 500.0f, 500.0f};

        // Rate-limited logging
        float m_lastStatusLogTime = 0.0f;
        static constexpr float STATUS_LOG_INTERVAL = 10.0f;

        // Heartbeat timeout
        static constexpr float HEARTBEAT_TIMEOUT = 30.0f;
    };

} // namespace Spark::Net

#endif // ENABLE_NETWORKING
