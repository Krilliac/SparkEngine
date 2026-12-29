/**
 * @file MMOWorldSetup.h
 * @brief Configures the MMO world: area definitions, server topology, streaming
 * @author Spark Engine Team
 * @date 2026
 *
 * Demonstrates how a game module sets up the WorldServer/AreaServer
 * architecture with multiple world areas, seamless streaming boundaries,
 * and world origin rebasing for large-world support.
 *
 * World layout (showcase):
 *   - TownSquare (safe zone, social hub, area 1)
 *   - Wilderness  (open-world PvE, area 2)
 *   - Dungeon     (instanced PvE, area 3)
 *   - Battleground (PvP zone, area 4)
 */

#pragma once

#include "Spark/IEngineContext.h"
#include "Engine/World/WorldOriginSystem.h"
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#ifdef ENABLE_NETWORKING
#include "Engine/Networking/WorldServer.h"
#endif

namespace MMO
{

    /// @brief Describes a single world area for the MMO demo
    struct MMOAreaInfo
    {
        uint32_t areaId = 0;
        std::string name;
        /// Source-root-relative scene path with exact on-disk case (e.g. Assets/Scenes/MMO/town_square.scene).
        /// The scene's JSON "areaId" header must equal areaId.
        std::string sceneFile;
        float boundsMinX = 0.0f;
        float boundsMinY = 0.0f;
        float boundsMinZ = 0.0f;
        float boundsMaxX = 0.0f;
        float boundsMaxY = 0.0f;
        float boundsMaxZ = 0.0f;
        int maxPlayers = 64;
        bool isPvPEnabled = false;
        bool isInstanced = false;
        std::string description;

        bool Contains(float x, float y, float z) const
        {
            return x >= boundsMinX && x <= boundsMaxX && y >= boundsMinY && y <= boundsMaxY && z >= boundsMinZ &&
                   z <= boundsMaxZ;
        }
    };

    /**
     * @brief Sets up the MMO world topology and wires engine subsystems
     *
     * On Initialize:
     * 1. Defines world areas (town, wilderness, dungeon, battleground)
     * 2. Registers areas with SeamlessAreaManager for predictive streaming
     * 3. Configures AreaServer instances via WorldServer (when networking enabled)
     * 4. Sets up WorldOriginSystem rebasing threshold for large worlds
     * 5. Configures the SpatialGrid for efficient entity queries
     */
    class MMOWorldSetup
    {
      public:
        MMOWorldSetup() = default;
        ~MMOWorldSetup();

        bool Initialize(Spark::IEngineContext* context);
        void Update(float deltaTime);
        void Shutdown();

        void RenderDebugUI();

#ifdef ENABLE_NETWORKING
        /// Start NetworkManager as a dedicated server and wire all handlers
        bool StartNetworkServer(uint16_t port);

        /// Process one server tick: NM update + client tracking + WorldServer bridging
        void ServerTick(float deltaTime);

        /// Stop the network server
        void StopNetworkServer();

        /// Get the WorldServer instance (for tests)
        Spark::Net::WorldServer* GetWorldServer() const { return m_worldServer.get(); }

        /// Require the MMO session gate to admit clients before world services observe them.
        void SetSessionGateRequired(bool required) { m_sessionGateRequired = required; }

        /**
         * @brief Apply one client-authored player state request (server role only).
         *
         * The payload is the EntityStateUpdate layout MMOPlayerSystem sends: networkId,
         * position, rotation, velocity, and a zero property count, with nothing trailing,
         * decoded and bounds-checked by DecodeClientStateRequest (MMOClientStateCodec.h).
         * The client-chosen networkId is ignored. The state lands on the one replicated
         * entity this server owns for message.senderID (created on first request), and
         * normal server replication republishes it; nothing is relayed verbatim.
         *
         * Accepted state: position within 1000 km of the origin, rotation within one turn
         * (Euler degrees), speed at most 100 m/s, all finite. Movement stays client-authored:
         * the client also performs its own teleports (travel, respawn), so there is no
         * per-request displacement bound. Volume needs no extra limit here: each request is
         * O(1), the latest one per sender wins, and the transport bounds the queued datagrams.
         *
         * Thread affinity: game thread (NetworkManager handler dispatch).
         *
         * @return The sender's authoritative network ID, or 0 when the request is rejected
         *         (not a server, unattributed sender, malformed, non-finite or implausible).
         */
        uint32_t ApplyClientStateRequest(Spark::Net::NetworkManager& network,
                                         const Spark::Net::NetworkMessage& message);
#endif

        size_t GetAreaCount() const { return m_areas.size(); }
        const std::vector<MMOAreaInfo>& GetAreas() const { return m_areas; }
        const MMOAreaInfo* GetArea(uint32_t areaId) const;
        uint32_t FindAreaId(float x, float y, float z, uint32_t fallbackAreaId = 0) const;
        std::string GetWorldStatusString() const;
        std::string GetAreaListString() const;

        /// Compute exact left-handed Euler angles (degrees) for a camera at eye looking at target.
        static void ComputeLookAtEulerDegrees(float eyeX, float eyeY, float eyeZ, float targetX, float targetY,
                                              float targetZ, float& outPitchDeg, float& outYawDeg);

        /// Stage or update the live 3D Shardhaven TownSquare hub + MMO_MainCamera in IEngineContext::GetWorld().
        /// No-op when headless or when no ECS World is attached; never called implicitly by Initialize().
        void SyncShowcaseHub(uint32_t activeAreaId = 1, bool inWorldView = false, float localPlayerX = 0.0f,
                             float localPlayerY = 0.0f, float localPlayerZ = 0.0f, bool hasLocalPlayer = false);

        /// Destroy 100% of showcase entities owned in the tracked ECS World without touching any foreign World.
        void ClearShowcaseHub();

        bool HasShowcaseHub() const { return m_showcaseBuilt; }
        size_t GetShowcaseEntityCount() const { return m_showcaseEntities.size(); }
        uint32_t GetShowcaseCameraEntity() const { return m_showcaseCameraEntity; }

      private:
        void DefineWorldAreas();
        void RegisterAreasWithStreaming();
        void ConfigureWorldServer();
        void ConfigureOriginRebasing();
        void BuildShowcaseHub(::World* world);

        Spark::IEngineContext* m_context{nullptr};
        std::vector<MMOAreaInfo> m_areas;
        Spark::World::WorldOriginSystem m_originSystem;
#ifdef ENABLE_NETWORKING
        std::unique_ptr<Spark::Net::WorldServer> m_worldServer;
        std::unordered_map<Spark::Net::ClientID, bool> m_knownClients; ///< Clients we've seen (for delta detection)
        /// Server-owned player entity per admitted client (entries for departed clients are pruned in ServerTick).
        std::unordered_map<Spark::Net::ClientID, uint32_t> m_serverPlayerEntities;
        bool m_networkServerRunning{false};
        bool m_networkOwnedByModule{false};
#endif
        ::World* m_showcaseWorld{nullptr};
        std::shared_ptr<bool> m_showcaseWorldAlive;
        uint64_t m_showcaseNonce{0};
        std::vector<uint32_t> m_showcaseEntities;
        uint32_t m_showcaseCameraEntity{UINT32_MAX};
        uint32_t m_showcaseMeadowEntity{UINT32_MAX};
        uint32_t m_showcasePlazaEntity{UINT32_MAX};
        uint32_t m_showcasePortalRingEntity{UINT32_MAX};
        uint32_t m_showcaseLocalHeroEntity{UINT32_MAX};
        bool m_showcaseOwnsCamera{false};
        bool m_showcaseBuilt{false};
        bool m_sessionGateRequired{false};
        float m_worldTime{0.0f};
        bool m_initialized{false};
    };

} // namespace MMO
