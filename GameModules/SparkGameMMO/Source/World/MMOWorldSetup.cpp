/**
 * @file MMOWorldSetup.cpp
 * @brief MMO world area definitions and server topology configuration
 */

#include "MMOWorldSetup.h"
#include "MMOLandmarks.h"
#include "Shardhaven.h"
#include "MMOClientStateCodec.h"

#include <Spark/AreaServerTypes.h>
#include <Spark/ModuleLog.h>
#include <Spark/NativeDiagnostics.h>
#include <Spark/NativeNetwork.h>

#ifdef SPARK_HAS_IMGUI
#include <imgui.h>
#endif

#include <algorithm>
#include <cmath>
#include <iterator>
#include <optional>
#include <utility>

namespace MMO
{
    MMOWorldSetup::~MMOWorldSetup()
    {
        Shutdown();
    }

    bool MMOWorldSetup::Initialize(Spark::IEngineContext* context)
    {
        if (!context)
        {
            return false;
        }
        if (m_initialized || m_context)
        {
            Shutdown();
        }

        m_context = context;
        m_worldTime = 0.0f;

        Spark::ModuleLog::Info(m_context, "Initializing MMO world setup");

        DefineWorldAreas();
        RegisterAreasWithStreaming();
        ConfigureWorldServer();
        ConfigureOriginRebasing();

        m_initialized = true;
        return true;
    }

    void MMOWorldSetup::DefineWorldAreas()
    {
        m_areas.clear();

        // NOTE: Area bounds and metadata are also defined in each area's scene file
        // (Assets/Scenes/MMO/*.scene) as JSON header fields (areaId, maxPlayers, pvpEnabled).
        // Area boundary volumes can be placed as [AreaBoundary] entities in the editor.
        // The code below defines the server-side authoritative area list.
        // Both approaches work — the scene files provide visual editor placement,
        // while this code provides the server topology.

        // Area 1: TownSquare — social hub, safe zone, vendors/NPCs
        // Editor: place AreaBoundary entity in town_square.scene with matching bounds
        MMOAreaInfo town{};
        town.areaId = 1;
        town.name = "TownSquare";
        town.sceneFile = "Assets/Scenes/MMO/town_square.scene";
        town.boundsMinX = -500.0f;
        town.boundsMinY = -50.0f;
        town.boundsMinZ = -500.0f;
        town.boundsMaxX = 500.0f;
        town.boundsMaxY = 200.0f;
        town.boundsMaxZ = 500.0f;
        town.maxPlayers = 128;
        town.isPvPEnabled = false;
        town.isInstanced = false;
        town.description = "Central hub - safe zone with vendors and quest givers";
        m_areas.push_back(town);

        // Area 2: Wilderness — open world PvE exploration
        // Editor: place AreaBoundary entity in wilderness.scene with matching bounds
        MMOAreaInfo wilderness{};
        wilderness.areaId = 2;
        wilderness.name = "Wilderness";
        wilderness.sceneFile = "Assets/Scenes/MMO/wilderness.scene";
        wilderness.boundsMinX = 500.0f;
        wilderness.boundsMinY = -100.0f;
        wilderness.boundsMinZ = -2000.0f;
        wilderness.boundsMaxX = 5000.0f;
        wilderness.boundsMaxY = 500.0f;
        wilderness.boundsMaxZ = 2000.0f;
        wilderness.maxPlayers = 200;
        wilderness.isPvPEnabled = false;
        wilderness.isInstanced = false;
        wilderness.description = "Open-world PvE zone with mob spawns and resource nodes";
        m_areas.push_back(wilderness);

        // Area 3: Dungeon — instanced PvE content
        // Editor: place AreaBoundary entity in shadow_crypt.scene with matching bounds
        MMOAreaInfo dungeon{};
        dungeon.areaId = 3;
        dungeon.name = "ShadowCrypt";
        dungeon.sceneFile = "Assets/Scenes/MMO/shadow_crypt.scene";
        dungeon.boundsMinX = -200.0f;
        dungeon.boundsMinY = -300.0f;
        dungeon.boundsMinZ = -200.0f;
        dungeon.boundsMaxX = 200.0f;
        dungeon.boundsMaxY = 0.0f;
        dungeon.boundsMaxZ = 200.0f;
        dungeon.maxPlayers = 5;
        dungeon.isPvPEnabled = false;
        dungeon.isInstanced = true;
        dungeon.description = "5-player instanced dungeon with boss encounters";
        m_areas.push_back(dungeon);

        // Area 4: Battleground — PvP arena
        // Editor: place AreaBoundary entity in battleground.scene with matching bounds
        MMOAreaInfo battleground{};
        battleground.areaId = 4;
        battleground.name = "Battleground";
        battleground.sceneFile = "Assets/Scenes/MMO/battleground.scene";
        battleground.boundsMinX = -1000.0f;
        battleground.boundsMinY = -50.0f;
        battleground.boundsMinZ = 2000.0f;
        battleground.boundsMaxX = 1000.0f;
        battleground.boundsMaxY = 300.0f;
        battleground.boundsMaxZ = 4000.0f;
        battleground.maxPlayers = 40;
        battleground.isPvPEnabled = true;
        battleground.isInstanced = true;
        battleground.description = "20v20 PvP battleground with capture points";
        m_areas.push_back(battleground);

        Spark::ModuleLog::Info(m_context, "MMO world: {} areas defined", m_areas.size());
        Spark::NativeDiagnostics::ConsoleLogInfo(m_context, "[MMO World] Defined " + std::to_string(m_areas.size()) +
                                                                " world areas");
    }

    void MMOWorldSetup::RegisterAreasWithStreaming()
    {
        // Resolve streaming through NativeDiagnostics so areas register into the
        // host context's SeamlessAreaManager (or the runtime's singleton fallback
        // during standalone/test runs).
        for (const auto& area : m_areas)
        {
            // Skip instanced areas — they are loaded on-demand, not streamed
            if (area.isInstanced)
            {
                continue;
            }

            const float boundsMin[3]{area.boundsMinX, area.boundsMinY, area.boundsMinZ};
            const float boundsMax[3]{area.boundsMaxX, area.boundsMaxY, area.boundsMaxZ};
            const int priority = area.isInstanced ? 0 : 1;
            (void)Spark::NativeDiagnostics::StreamingRegisterArea(
                m_context, area.areaId, area.name, boundsMin, boundsMax, priority, nullptr, 0, nullptr, 0, nullptr, 0);
        }

        Spark::NativeDiagnostics::ConsoleLogInfo(m_context,
                                                 "[MMO World] Registered streaming areas with SeamlessAreaManager");
    }

    void MMOWorldSetup::ConfigureWorldServer()
    {
#ifdef ENABLE_NETWORKING
        // A client/editor module must not bind authoritative world-server ports.
        // Dedicated/headless hosts own the WorldServer topology.
        if (!m_context || !m_context->IsHeadless())
        {
            Spark::NativeDiagnostics::ConsoleLogInfo(
                m_context, "[MMO World] Client mode - dedicated WorldServer topology deferred");
            return;
        }

        // Configure the WorldServer to coordinate all area servers
        Spark::Net::NativeWorldServerConfig worldConfig{};
        worldConfig.worldName = "SparkMMO Demo World";
        worldConfig.port = 27020;
        worldConfig.interServerPort = 27021;
        worldConfig.maxTotalClients = 500;
        worldConfig.tickRate = 10.0f;
        worldConfig.enableLoadBalancing = true;
        worldConfig.loadBalanceInterval = 30.0f;

        m_worldServer = Spark::Net::NativeNetwork::CreateWorldServer();
        if (m_worldServer && Spark::Net::NativeNetwork::WorldServerStart(m_worldServer, worldConfig))
        {
            Spark::NativeDiagnostics::ConsoleLogInfo(m_context, "[MMO World] WorldServer started on port " +
                                                                    std::to_string(worldConfig.port));

            // Register each area with the WorldServer
            uint16_t basePort = 27030;
            for (const auto& area : m_areas)
            {
                Spark::Net::AreaServerConfig areaConfig{};
                areaConfig.areaId = area.areaId;
                areaConfig.areaName = area.name;
                areaConfig.scenePath = area.sceneFile;
                areaConfig.port = basePort++;
                areaConfig.interServerPort = basePort++;
                areaConfig.tickRate = 60.0f;
                areaConfig.maxClients = area.maxPlayers;
                areaConfig.enableAI = !area.isPvPEnabled; // AI mobs in PvE areas
                areaConfig.enablePhysics = true;
                areaConfig.enableScripting = true;

                (void)Spark::Net::NativeNetwork::WorldServerRegisterAreaServer(m_worldServer, areaConfig);
                Spark::NativeDiagnostics::ConsoleLogInfo(m_context, "[MMO World] Registered area: " + area.name +
                                                                        " (port " + std::to_string(areaConfig.port) +
                                                                        ")");
            }
        }
        else
        {
            Spark::NativeDiagnostics::ConsoleLogWarning(
                m_context, "[MMO World] WorldServer start failed (networking may be disabled)");
        }
#else
        Spark::NativeDiagnostics::ConsoleLogInfo(
            m_context, "[MMO World] Networking disabled — WorldServer skipped (define ENABLE_NETWORKING)");
#endif
    }

    void MMOWorldSetup::ConfigureOriginRebasing()
    {
        // Large MMO worlds need origin rebasing to prevent floating-point jitter
        // at extreme distances. Set a 5km threshold.
        if (!m_originSystem)
        {
            m_originSystem = Spark::NativeDiagnostics::WorldOriginCreate();
        }
        Spark::NativeDiagnostics::WorldOriginSetThreshold(m_originSystem, 5000.0f);
        Spark::NativeDiagnostics::WorldOriginSetEnabled(m_originSystem, true);

        Spark::ModuleLog::Debug(m_context, "Origin rebasing enabled (threshold: 5000m)");
        Spark::NativeDiagnostics::ConsoleLogInfo(m_context, "[MMO World] Origin rebasing enabled (threshold: 5000m)");
    }

    void MMOWorldSetup::Update(float deltaTime)
    {
        if (!m_initialized)
        {
            return;
        }

        if (!std::isfinite(deltaTime) || deltaTime <= 0.0f)
        {
            return;
        }

        deltaTime = (std::min)(deltaTime, 0.25f);
        m_worldTime += deltaTime;

        // Only step the fallback streaming instance when the host has not registered
        // its SeamlessAreaManager with the engine context.
        if (!m_context || !m_context->GetAreaStreaming())
        {
            Spark::NativeDiagnostics::StreamingTickFallback(m_context, deltaTime);
        }
    }

#ifdef ENABLE_NETWORKING

    bool MMOWorldSetup::StartNetworkServer(uint16_t port)
    {
        // Networking is resolved through the injected engine context, not the global singleton
        auto* nm = m_context ? m_context->GetNetwork() : nullptr;
        if (!nm)
        {
            return false;
        }

        const bool serverAlreadyRunning =
            Spark::Net::NativeNetwork::InstanceGetRole(*nm) == Spark::Net::NativeNetworkRole::Server;
        if (!serverAlreadyRunning)
        {
            if (!Spark::Net::NativeNetwork::InstanceInitialize(*nm))
            {
                return false;
            }
            if (!Spark::Net::NativeNetwork::InstanceUseDefaultSecurityConfig(*nm,
                                                                             Spark::Net::NativeNetworkRole::Server) ||
                !Spark::Net::NativeNetwork::InstanceStartServer(*nm, port, 128))
            {
                return false;
            }
        }

        // Chat routing remains owned by MMOChatSystem. Clients author their own
        // player movement, so the server consumes their EntityStateUpdate as a
        // state *request*: it is validated and bound to the sender's server-owned
        // entity, then republished by normal replication.
        Spark::Net::NativeNetwork::InstanceRegisterHandler(*nm, Spark::Net::MessageType::EntityStateUpdate,
                                                           [this, nm](const Spark::Net::NetworkMessage& msg)
                                                           {
                                                               if (Spark::Net::NativeNetwork::InstanceGetRole(*nm) ==
                                                                       Spark::Net::NativeNetworkRole::Server &&
                                                                   !m_sessionGateRequired)
                                                               {
                                                                   (void)ApplyClientStateRequest(*nm, msg);
                                                               }
                                                           });
        m_serverPlayerEntities.clear();

        m_networkServerRunning = true;
        m_networkOwnedByModule = !serverAlreadyRunning;
        m_knownClients.clear();

        Spark::NativeDiagnostics::ConsoleLogInfo(m_context,
                                                 "[MMO World] Network server started on port " + std::to_string(port));
        return true;
    }

    uint32_t MMOWorldSetup::ApplyClientStateRequest(Spark::Net::NetworkManager& network,
                                                    const Spark::Net::NetworkMessage& message)
    {
        const Spark::Net::ClientID sender = message.senderID;
        if (m_sessionGateRequired ||
            Spark::Net::NativeNetwork::InstanceGetRole(network) != Spark::Net::NativeNetworkRole::Server ||
            sender == Spark::Net::INVALID_CLIENT)
        {
            return 0;
        }

        const std::optional<ClientStateRequest> request = DecodeClientStateRequest(message.payload);
        if (!request)
        {
            return 0;
        }
        const DirectX::XMFLOAT3& position = request->position;
        const DirectX::XMFLOAT3& rotation = request->rotation;
        const DirectX::XMFLOAT3& velocity = request->velocity;

        const auto replicated = Spark::Net::NativeNetwork::InstanceGetReplicatedEntities(network);
        uint32_t networkId = 0;
        if (const auto owned = m_serverPlayerEntities.find(sender); owned != m_serverPlayerEntities.end())
        {
            const auto snapshot = std::find_if(replicated.begin(), replicated.end(),
                                               [id = owned->second](const auto& info) { return info.networkID == id; });
            if (snapshot != replicated.end() && snapshot->ownerID == sender)
            {
                networkId = owned->second;
            }
            else
            {
                m_serverPlayerEntities.erase(owned);
            }
        }

        if (networkId == 0)
        {
            networkId =
                Spark::Net::NativeNetwork::InstanceRegisterReplicatedEntity(network, sender, "MMOPlayer", position);
            if (networkId == 0)
            {
                return 0;
            }
            Spark::Net::NativeNetwork::InstanceUpdateReplicatedEntity(network, networkId, &position, &rotation,
                                                                      &velocity, nullptr);
            m_serverPlayerEntities[sender] = networkId;
            return networkId;
        }

        Spark::Net::NativeNetwork::InstanceUpdateReplicatedEntity(network, networkId, &position, &rotation, &velocity,
                                                                  nullptr);
        return networkId;
    }

    void MMOWorldSetup::ServerTick(float deltaTime)
    {
        if (!m_networkServerRunning)
        {
            return;
        }

        if (!m_networkOwnedByModule)
        {
            return;
        }

        // Networking is resolved through the injected engine context, not the global singleton
        auto* nm = m_context ? m_context->GetNetwork() : nullptr;
        if (!nm)
        {
            return;
        }

        Spark::Net::NativeNetwork::InstanceUpdate(*nm, deltaTime);
        // Only admitted players exist for the WorldServer. A slot still Securing (NET-100:
        // handshake answered, no ClientFinished yet) has no name and may be a spoofed
        // Connect; it is "not present" for both the join and the leave diff below.
        auto clientList = Spark::Net::NativeNetwork::InstanceGetClients(*nm);
        std::unordered_map<Spark::Net::ClientID, Spark::Net::NativeClientInfo> clients;
        for (auto& entry : clientList)
        {
            if (entry.state == Spark::Net::ConnectionState::Connected)
            {
                clients.emplace(entry.id, std::move(entry));
            }
        }

        // NetworkManager already removed a departed client's owned entities; forget
        // the mapping so the table stays bounded by the admitted clients.
        for (auto owned = m_serverPlayerEntities.begin(); owned != m_serverPlayerEntities.end();)
        {
            owned = clients.contains(owned->first) ? std::next(owned) : m_serverPlayerEntities.erase(owned);
        }

        // Detect new client connections and bridge to WorldServer
        if (m_worldServer && Spark::Net::NativeNetwork::WorldServerIsRunning(m_worldServer) && !m_sessionGateRequired)
        {
            // Detect new connections
            for (const auto& [clientId, info] : clients)
            {
                if (m_knownClients.find(clientId) == m_knownClients.end())
                {
                    m_knownClients[clientId] = true;
                    (void)Spark::Net::NativeNetwork::WorldServerHandlePlayerConnect(m_worldServer, clientId, info.name,
                                                                                    {0.0f, 0.0f, 0.0f});
                }
            }

            // Detect disconnections
            std::vector<Spark::Net::ClientID> disconnected;
            for (const auto& [clientId, _] : m_knownClients)
            {
                if (clients.find(clientId) == clients.end())
                {
                    disconnected.push_back(clientId);
                }
            }
            for (auto clientId : disconnected)
            {
                m_knownClients.erase(clientId);
                Spark::Net::NativeNetwork::WorldServerHandlePlayerDisconnect(m_worldServer, clientId);
            }
        }
    }

    void MMOWorldSetup::StopNetworkServer()
    {
        if (!m_networkServerRunning)
        {
            return;
        }

        // Networking is resolved through the injected engine context, not the global singleton
        auto* nm = m_context ? m_context->GetNetwork() : nullptr;
        if (nm)
        {
            // The relay observer captures this object and lives in this module image; remove (never
            // replace) it with the server it serves, so no callback outlives this object or image.
            Spark::Net::NativeNetwork::InstanceUnregisterHandler(*nm, Spark::Net::MessageType::EntityStateUpdate);
            if (m_networkOwnedByModule)
            {
                Spark::Net::NativeNetwork::InstanceStopServer(*nm);
            }
        }
        m_knownClients.clear();
        m_serverPlayerEntities.clear();
        m_networkServerRunning = false;
        m_networkOwnedByModule = false;

        Spark::NativeDiagnostics::ConsoleLogInfo(m_context, "[MMO World] Network server stopped");
    }

#endif // ENABLE_NETWORKING

    void MMOWorldSetup::Shutdown()
    {
        ClearShowcaseHub();

#ifdef ENABLE_NETWORKING
        StopNetworkServer();
        if (m_worldServer)
        {
            Spark::Net::NativeNetwork::WorldServerStop(m_worldServer);
            Spark::Net::NativeNetwork::DestroyWorldServer(m_worldServer);
            m_worldServer = nullptr;
        }
        m_knownClients.clear();
        m_serverPlayerEntities.clear();
#endif

        if (m_context || m_initialized)
        {
            for (const auto& area : m_areas)
            {
                if (!area.isInstanced)
                {
                    Spark::NativeDiagnostics::StreamingUnregisterArea(m_context, area.areaId);
                }
            }
        }

        if (m_originSystem)
        {
            Spark::NativeDiagnostics::WorldOriginDestroy(m_originSystem);
            m_originSystem = nullptr;
        }

        m_areas.clear();
        m_worldTime = 0.0f;
        m_sessionGateRequired = false;
        m_context = nullptr;
        m_initialized = false;
    }

    void MMOWorldSetup::RenderDebugUI()
    {
#ifdef SPARK_HAS_IMGUI
        if (!ImGui::CollapsingHeader("MMO World"))
        {
            return;
        }

        ImGui::Text("World Time: %.1f s", m_worldTime);
        ImGui::Text("Areas: %zu", m_areas.size());
        ImGui::Separator();

        for (const auto& area : m_areas)
        {
            ImGui::PushID(static_cast<int>(area.areaId));
            if (ImGui::TreeNode(area.name.c_str()))
            {
                ImGui::Text("ID: %u", area.areaId);
                ImGui::Text("Max Players: %d", area.maxPlayers);
                ImGui::Text("PvP: %s", area.isPvPEnabled ? "Yes" : "No");
                ImGui::Text("Instanced: %s", area.isInstanced ? "Yes" : "No");
                ImGui::TextWrapped("Description: %s", area.description.c_str());
                ImGui::Text("Bounds: (%.0f,%.0f,%.0f) - (%.0f,%.0f,%.0f)", area.boundsMinX, area.boundsMinY,
                            area.boundsMinZ, area.boundsMaxX, area.boundsMaxY, area.boundsMaxZ);
                ImGui::TreePop();
            }
            ImGui::PopID();
        }
#endif
    }

    std::string MMOWorldSetup::GetWorldStatusString() const
    {
        std::string status;
        status += "World Time: " + std::to_string(m_worldTime) + "s\n";

        const Spark::NativeWorldOriginStats stats = m_originSystem
                                                        ? Spark::NativeDiagnostics::WorldOriginGetStats(m_originSystem)
                                                        : Spark::NativeWorldOriginStats{};
        status += "Origin Rebases: " + std::to_string(stats.totalRebases) + "\n";
        status += "Max Distance: " + std::to_string(stats.maxDistanceObserved) + "m\n";
        return status;
    }

    const MMOAreaInfo* MMOWorldSetup::GetArea(uint32_t areaId) const
    {
        for (const auto& area : m_areas)
        {
            if (area.areaId == areaId)
            {
                return &area;
            }
        }
        return nullptr;
    }

    uint32_t MMOWorldSetup::FindAreaId(float x, float y, float z, uint32_t fallbackAreaId) const
    {
        // Boundaries intentionally touch and instanced spaces can overlap the
        // outdoor map. Prefer the current area while it still contains the
        // player to prevent edge jitter and instant exits after explicit travel.
        if (const auto* currentArea = GetArea(fallbackAreaId); currentArea && currentArea->Contains(x, y, z))
        {
            return fallbackAreaId;
        }

        for (const auto& area : m_areas)
        {
            if (area.Contains(x, y, z))
            {
                return area.areaId;
            }
        }
        return fallbackAreaId;
    }

    std::string MMOWorldSetup::GetAreaListString() const
    {
        std::string list = "=== MMO World Areas ===\n";
        for (const auto& area : m_areas)
        {
            list += "[" + std::to_string(area.areaId) + "] " + area.name;
            if (area.isPvPEnabled)
            {
                list += " [PvP]";
            }
            if (area.isInstanced)
            {
                list += " [Instanced]";
            }
            list += " (max " + std::to_string(area.maxPlayers) + " players)\n";
            list += "    " + area.description + "\n";
        }
        return list;
    }

    namespace
    {
        constexpr float kRadToDeg = 57.29577951308232f;

        bool IsOwnedMmoShowcaseEntity(const ::World& world, uint32_t rawId, uint64_t nonce)
        {
            return rawId != UINT32_MAX && nonce != 0 &&
                   Spark::NativeDiagnostics::WorldIsOwnedByNonce(world, rawId, nonce);
        }

        DirectX::XMFLOAT4 AreaMeadowTint(uint32_t areaId)
        {
            switch (areaId)
            {
            case 1: // TownSquare — lush emerald courtyard meadow
                return {0.24f, 0.48f, 0.26f, 1.0f};
            case 2: // Wilderness — deep frontier pinewood moss
                return {0.19f, 0.41f, 0.21f, 1.0f};
            case 3: // ShadowCrypt — twilight obsidian floor
                return {0.18f, 0.19f, 0.27f, 1.0f};
            case 4: // Battleground — scorched iron-sand arena perimeter
                return {0.46f, 0.30f, 0.21f, 1.0f};
            default:
                return {0.24f, 0.48f, 0.26f, 1.0f};
            }
        }

        DirectX::XMFLOAT4 AreaPlazaTint(uint32_t areaId)
        {
            switch (areaId)
            {
            case 1: // TownSquare — carved civic granite
                return {0.42f, 0.43f, 0.47f, 1.0f};
            case 2: // Wilderness — weathered flagstone
                return {0.39f, 0.40f, 0.36f, 1.0f};
            case 3: // ShadowCrypt — runic slate stone
                return {0.27f, 0.28f, 0.35f, 1.0f};
            case 4: // Battleground — reinforced bastion stone
                return {0.44f, 0.37f, 0.34f, 1.0f};
            default:
                return {0.42f, 0.43f, 0.47f, 1.0f};
            }
        }
    } // namespace

    void MMOWorldSetup::ComputeLookAtEulerDegrees(float eyeX, float eyeY, float eyeZ, float targetX, float targetY,
                                                  float targetZ, float& outPitchDeg, float& outYawDeg)
    {
        const float dx = targetX - eyeX;
        const float dy = targetY - eyeY;
        const float dz = targetZ - eyeZ;
        const float horiz = std::hypot(dx, dz);
        outYawDeg = (horiz > 1.0e-6f) ? (std::atan2(dx, dz) * kRadToDeg) : 0.0f;
        outPitchDeg = std::atan2(-dy, horiz) * kRadToDeg;
    }

    void MMOWorldSetup::BuildShowcaseHub(::World* world)
    {
        if (!world)
        {
            return;
        }

        ClearShowcaseHub();
        m_showcaseWorld = world;
        m_showcaseWorldAlive = std::make_shared<bool>(true);
        m_showcaseNonce = reinterpret_cast<uintptr_t>(m_showcaseWorldAlive.get());
        const Spark::NativeWorldLifetimeToken lifetimeToken =
            Spark::NativeDiagnostics::WorldCreateLifetimeToken(m_showcaseWorldAlive);

        auto spawnProp = [&](const char* name, const std::string& meshPath, const DirectX::XMFLOAT3& pos,
                             const DirectX::XMFLOAT3& rotDeg, const DirectX::XMFLOAT3& scale,
                             const DirectX::XMFLOAT4& tint, float emissive = 0.0f, const char* material = "",
                             bool castShadows = true) -> uint32_t
        {
            const uint32_t rawId = Spark::NativeDiagnostics::WorldCreateEntity(*world, name);
            const float posArr[3]{pos.x, pos.y, pos.z};
            const float rotArr[3]{rotDeg.x, rotDeg.y, rotDeg.z};
            const float scaleArr[3]{scale.x, scale.y, scale.z};
            const float tintArr[4]{tint.x, tint.y, tint.z, tint.w};
            Spark::NativeDiagnostics::WorldSetTransform(*world, rawId, posArr, rotArr, scaleArr);
            Spark::NativeDiagnostics::WorldSetMeshProperties(*world, rawId, meshPath, material, tintArr, emissive, true,
                                                             castShadows);
            Spark::NativeDiagnostics::WorldAttachOwnerProbe(*world, rawId, m_showcaseNonce, lifetimeToken);
            m_showcaseEntities.push_back(rawId);
            return rawId;
        };

        // 1. Main camera: elevated civic plaza overlook framing the fountain, guild hall, portal gate, stalls, and heroes
        //    (created only if the host/editor World does not already own a primary Camera).
        const bool hasForeignMainCamera = Spark::NativeDiagnostics::WorldHasForeignMainCamera(*world, m_showcaseNonce);

        if (!hasForeignMainCamera)
        {
            m_showcaseCameraEntity = Spark::NativeDiagnostics::WorldCreateCameraEntity(
                *world, "MMO_MainCamera", MMOLandmarks::CameraPosition.data(), MMOLandmarks::CameraRotation.data(),
                MMOLandmarks::CameraFov, MMOLandmarks::CameraNear, MMOLandmarks::CameraFar, true);
            Spark::NativeDiagnostics::WorldAttachOwnerProbe(*world, m_showcaseCameraEntity, m_showcaseNonce,
                                                            lifetimeToken);
            m_showcaseOwnsCamera = true;
            m_showcaseEntities.push_back(m_showcaseCameraEntity);
        }

        // 2. Retain the biome anchors and top elevations of the original plaza and meadow.
        const std::string planeMesh = "Assets/Models/Plane.obj";
        m_showcaseMeadowEntity =
            spawnProp("MMO_CourtyardMeadow", "Assets/Models/MMO/Shardhaven/meadow.obj", {0, -0.06f, 4}, {}, {1, 1, 1},
                      AreaMeadowTint(1), 0.12f, "Assets/Materials/MMO/Shardhaven/meadow.json");
        m_showcasePlazaEntity =
            spawnProp("MMO_TownSquarePlaza", "Assets/Models/MMO/Shardhaven/plaza.obj", {0, -0.035f, 4}, {}, {1, 1, 1},
                      AreaPlazaTint(1), 0.16f, "Assets/Materials/MMO/Shardhaven/plaza.json");

        // The new geometry is world-aligned. Keep the nearest roofs beyond the hero's travel envelope.
        for (const auto& item : Shardhaven::Quayside)
        {
            spawnProp(item.name, item.path, {}, {}, {1, 1, 1}, {item.value, item.value, item.value, 1}, item.emissive,
                      item.material, item.castShadows);
        }

        // 3. Keep the rim clear of the TownSquare spawn at (0, 0). The mesh spans +/-1.5 m.
        spawnProp("MMO_CentralFountain", "Assets/Models/MMO/fountain.obj", {0, 1.12f, 2}, {}, {0.95f, 1.12f, 0.95f},
                  {0.58f, 0.76f, 0.92f, 1.0f}, 0.12f);

        // 4. Grand Guild Hall flanked by faction banners and stone pillars.
        spawnProp("MMO_GrandGuildHall", "Assets/Models/MMO/guild_hall.obj", {0.0f, 5.35f, 24.0f}, {0.0f, 180.0f, 0.0f},
                  {15.0f, 10.7f, 9.0f}, {0.82f, 0.72f, 0.54f, 1.0f});
        const std::string bannerMesh = "Assets/Models/MMO/banner.obj";
        spawnProp("MMO_GuildBanner_Valor", bannerMesh, {-5.2f, 1.9f, 18.8f}, {0.0f, 180.0f, 0.0f}, {1.2f, 3.8f, 1.2f},
                  {0.86f, 0.24f, 0.26f, 1.0f});
        spawnProp("MMO_GuildBanner_Aether", bannerMesh, {5.2f, 1.9f, 18.8f}, {0.0f, 180.0f, 0.0f}, {1.2f, 3.8f, 1.2f},
                  {0.24f, 0.54f, 0.92f, 1.0f});
        const std::string pillarMesh = "Assets/Models/MMO/pillar.obj";
        spawnProp("MMO_PlazaPillar_NW", pillarMesh, {-7.6f, 2.25f, 19.0f}, {0.0f, 0.0f, 0.0f}, {1.4f, 1.5f, 1.4f},
                  {0.74f, 0.73f, 0.70f, 1.0f});
        spawnProp("MMO_PlazaPillar_NE", pillarMesh, {7.6f, 2.25f, 19.0f}, {0.0f, 0.0f, 0.0f}, {1.4f, 1.5f, 1.4f},
                  {0.74f, 0.73f, 0.70f, 1.0f});
        spawnProp("MMO_PlazaPillar_SW", pillarMesh, {-11.5f, 2.10f, -6.0f}, {0.0f, 0.0f, 0.0f}, {1.3f, 1.4f, 1.3f},
                  {0.70f, 0.70f, 0.68f, 1.0f});
        spawnProp("MMO_PlazaPillar_SE", pillarMesh, {11.5f, 2.10f, -6.0f}, {0.0f, 0.0f, 0.0f}, {1.3f, 1.4f, 1.3f},
                  {0.70f, 0.70f, 0.68f, 1.0f});

        // Amber pools mark the processional route. The pair of cool dials leads
        // the eye past the fountain toward the guild guards and portal district.
        constexpr auto lamp = "Assets/Models/MMO/Kit/plaza_lamp.obj";
        constexpr auto dial = "Assets/Models/MMO/Kit/guild_waystone.obj";
        for (const int side : {-1, 1})
        {
            spawnProp(side < 0 ? "MMO_ProcessionalLamp_West" : "MMO_ProcessionalLamp_East", lamp,
                      {6.1f * side, 0, -9.8f}, {0, 24.0f * side, 0}, {1.27f, 1.27f, 1.27f}, {1, 0.83f, 0.57f, 1},
                      0.32f);
            spawnProp(side < 0 ? "MMO_ArcadeLamp_West" : "MMO_ArcadeLamp_East", lamp, {7.4f * side, 0, 4.3f},
                      {0, 18.0f * side, 0}, {1, 1, 1}, {1, 0.76f, 0.49f, 1}, 0.24f);
            spawnProp(side < 0 ? "MMO_GuildDial_West" : "MMO_GuildDial_East", dial, {4.9f * side, 0, 11.8f},
                      {0, -side * 158.0f, 0}, {1.32f, 1.32f, 1.32f}, {0.58f, 0.94f, 0.96f, 1}, 0.15f);
            spawnProp(side < 0 ? "MMO_CopperWalk_West" : "MMO_CopperWalk_East", planeMesh, {3.7f * side, -0.018f, 1},
                      {0, 0, 0}, {0.28f, 1, 30}, {0.76f, 0.54f, 0.29f, 1});
        }
        spawnProp("MMO_GuildCarpet", planeMesh, {0, -0.02f, 12.6f}, {0, 0, 0}, {4.8f, 1, 13.8f},
                  {0.14f, 0.4f, 0.39f, 1});

        // 5. Arcane Portal Gate (Kit portal_ring + stone gate archway).
        m_showcasePortalRingEntity =
            spawnProp("MMO_ArcanePortalRing", "Assets/Models/MMO/Kit/portal_ring.obj", {13.5f, 0.0f, 13.5f},
                      {0.0f, -135.0f, 0.0f}, {1.25f, 1.25f, 1.25f}, {0.46f, 0.74f, 1.0f, 1.0f}, 0.55f);
        spawnProp("MMO_ArcanePortalGate", "Assets/Models/MMO/gate.obj", {14.6f, 3.0f, 14.6f}, {0.0f, -135.0f, 0.0f},
                  {6.0f, 6.0f, 1.8f}, {0.54f, 0.68f, 0.94f, 1.0f}, 0.20f);

        // 6. Blacksmith Forge & Anvil (east craft quarter).
        spawnProp("MMO_BlacksmithForge", "Assets/Models/MMO/forge.obj", {14.5f, 2.1f, 1.5f}, {0.0f, -90.0f, 0.0f},
                  {4.8f, 4.2f, 4.5f}, {0.92f, 0.48f, 0.22f, 1.0f}, 0.28f);
        spawnProp("MMO_BlacksmithAnvil", "Assets/Models/MMO/anvil.obj", {11.2f, 0.55f, 1.5f}, {0.0f, -75.0f, 0.0f},
                  {1.3f, 1.1f, 0.9f}, {0.50f, 0.46f, 0.45f, 1.0f});

        // 7. Alchemy Shop & Cauldron (west craft quarter).
        spawnProp("MMO_AlchemyShop", "Assets/Models/MMO/alchemy_shop.obj", {-14.5f, 2.2f, 2.0f}, {0.0f, 90.0f, 0.0f},
                  {4.8f, 4.4f, 4.5f}, {0.62f, 0.48f, 0.76f, 1.0f});
        spawnProp("MMO_AlchemyCauldron", "Assets/Models/MMO/cauldron.obj", {-11.0f, 0.52f, 2.4f}, {0.0f, 20.0f, 0.0f},
                  {1.3f, 1.3f, 1.3f}, {0.28f, 0.84f, 0.58f, 1.0f}, 0.35f);

        // 8. Market Stalls, Vendor Stall, and Quest Board.
        spawnProp("MMO_VendorStall", "Assets/Models/MMO/Kit/vendor_stall.obj", {-9.5f, 0.0f, 9.5f},
                  {0.0f, 140.0f, 0.0f}, {1.1f, 1.1f, 1.1f}, {0.92f, 0.78f, 0.44f, 1.0f});
        const std::string marketStallMesh = "Assets/Models/MMO/market_stall.obj";
        spawnProp("MMO_MarketStall_Arms", marketStallMesh, {9.5f, 1.4f, 8.8f}, {0.0f, -140.0f, 0.0f},
                  {3.2f, 2.8f, 2.4f}, {0.84f, 0.56f, 0.34f, 1.0f});
        spawnProp("MMO_MarketStall_Provisions", marketStallMesh, {-8.8f, 1.4f, -5.2f}, {0.0f, 40.0f, 0.0f},
                  {3.2f, 2.8f, 2.4f}, {0.78f, 0.38f, 0.40f, 1.0f});
        spawnProp("MMO_QuestBoard", "Assets/Models/MMO/Kit/quest_board.obj", {4.8f, 0.0f, 6.2f}, {0.0f, 155.0f, 0.0f},
                  {1.1f, 1.1f, 1.1f}, {0.88f, 0.78f, 0.58f, 1.0f});

        // Two wagons have unloaded at dawn, leaving a staggered row of cargo and
        // a second canopy across from the provisions market.
        spawnProp("MMO_SilkMerchant", "Assets/Models/MMO/Kit/vendor_stall.obj", {8.5f, 0, -5.5f}, {0, -120, 0},
                  {1.3f, 1.3f, 1.3f}, {0.49f, 0.91f, 0.86f, 1});
        spawnProp("MMO_SilkDelivery", "Assets/Models/MMO/chest.obj", {6.4f, 0.47f, -5.9f}, {0, -37, 0},
                  {1.45f, 0.94f, 0.91f}, {0.92f, 0.66f, 0.35f, 1});
        spawnProp("MMO_SpiceDelivery", "Assets/Models/MMO/chest.obj", {-7.1f, 0.42f, -7.3f}, {0, 15, 0},
                  {1.25f, 0.84f, 0.88f}, {0.8f, 0.46f, 0.31f, 1});

        // 9. Plaza Torches, Perimeter Pine Trees, and Boulders.
        const std::string torchMesh = "Assets/Models/MMO/torch.obj";
        spawnProp("MMO_PlazaTorch_SW", torchMesh, {-4.6f, 1.2f, -2.5f}, {0.0f, 0.0f, 0.0f}, {2.2f, 2.4f, 2.2f},
                  {1.0f, 0.72f, 0.28f, 1.0f}, 0.65f);
        spawnProp("MMO_PlazaTorch_SE", torchMesh, {4.6f, 1.2f, -2.5f}, {0.0f, 0.0f, 0.0f}, {2.2f, 2.4f, 2.2f},
                  {1.0f, 0.72f, 0.28f, 1.0f}, 0.65f);
        spawnProp("MMO_PlazaTorch_NW", torchMesh, {-4.2f, 1.2f, 15.2f}, {0.0f, 0.0f, 0.0f}, {2.2f, 2.4f, 2.2f},
                  {1.0f, 0.72f, 0.28f, 1.0f}, 0.65f);
        spawnProp("MMO_PlazaTorch_NE", torchMesh, {4.2f, 1.2f, 15.2f}, {0.0f, 0.0f, 0.0f}, {2.2f, 2.4f, 2.2f},
                  {1.0f, 0.72f, 0.28f, 1.0f}, 0.65f);

        const std::string pineMesh = "Assets/Models/MMO/tree_pine.obj";
        spawnProp("MMO_Pine_NW", pineMesh, {-21.0f, -0.02f, 19.0f}, {0.0f, 15.0f, 0.0f}, {1.9f, 2.1f, 1.9f},
                  {0.20f, 0.52f, 0.26f, 1.0f});
        spawnProp("MMO_Pine_NE", pineMesh, {21.5f, -0.02f, 20.0f}, {0.0f, -30.0f, 0.0f}, {2.0f, 2.3f, 2.0f},
                  {0.23f, 0.56f, 0.28f, 1.0f});
        spawnProp("MMO_Pine_SW", pineMesh, {-22.0f, -0.02f, -8.0f}, {0.0f, 50.0f, 0.0f}, {1.7f, 1.9f, 1.7f},
                  {0.22f, 0.50f, 0.25f, 1.0f});
        spawnProp("MMO_Pine_SE", pineMesh, {22.0f, -0.02f, -7.5f}, {0.0f, -65.0f, 0.0f}, {1.8f, 2.0f, 1.8f},
                  {0.19f, 0.48f, 0.24f, 1.0f});

        for (int side : {-1, 1})
        {
            spawnProp(side < 0 ? "MMO_CypressWest" : "MMO_CypressEast", pineMesh, {10.2f * side, -0.025f, 24.0f},
                      {0, 26.0f * side, 0}, {2.2f, 3.4f, 2.2f}, {0.34f, 0.64f, 0.54f, 1});
            spawnProp(side < 0 ? "MMO_CopseWest" : "MMO_CopseEast", pineMesh, {14.0f * side, -0.025f, 26.0f},
                      {0, -17.0f * side, 0}, {2.7f, 2.5f, 2.7f}, {0.45f, 0.69f, 0.48f, 1});
        }
        const std::string rockMesh = "Assets/Models/MMO/rock_large.obj";
        spawnProp("MMO_Rock_West", rockMesh, {-19.0f, 0.9f, 15.5f}, {0.0f, 25.0f, 0.0f}, {2.8f, 1.8f, 2.4f},
                  {0.52f, 0.54f, 0.58f, 1.0f});
        spawnProp("MMO_Rock_East", rockMesh, {19.5f, 0.85f, -5.5f}, {0.0f, -40.0f, 0.0f}, {2.6f, 1.7f, 2.2f},
                  {0.49f, 0.51f, 0.55f, 1.0f});

        // Warm herald canopy opens onto the cool aether gate and mooring skyline.
        for (const auto& prop : MMOLandmarks::Showcase)
        {
            if (MMOLandmarks::IsValid(prop))
            {
                spawnProp(prop.name, prop.path, {prop.x, prop.y, prop.z}, {0, prop.yaw, 0},
                          {prop.scale, prop.scale, prop.scale}, {prop.r, prop.g, prop.b, 1}, prop.emissive);
            }
        }

        // 10. NPC Vendors, Guild Guards, and Class-Colored Adventurer Characters (Assets/Models/character.obj).
        // Static residents keep their class-coloured bodies. Attach matching guild accessories
        // at the same pose when the hub is created, with the same owner and teardown path.
        const auto dressResident = [&](const char* name, const char* attire, const DirectX::XMFLOAT3& pos,
                                       const DirectX::XMFLOAT3& rotDeg, const DirectX::XMFLOAT3& scale,
                                       const DirectX::XMFLOAT4& tint)
        {
            spawnProp(name, "Assets/Models/character.obj", pos, rotDeg, scale, tint);
            const std::string garment = std::string(name) + "_Attire";
            spawnProp(garment.c_str(), attire, pos, rotDeg, scale, {1, 1, 1, 1}, 0.09f);
        };
        m_showcaseLocalHeroEntity = spawnProp("MMO_Hero_LocalChampion", "Assets/Models/MMO/Shardhaven/courier.obj",
                                              {0.0f, 0.02f, -3.5f}, {}, {1, 1, 1}, {1, 1, 1, 1}, 0.14f);
        dressResident("MMO_NPC_MasterBlacksmith", "Assets/Models/MMO/Shardhaven/trader.obj", {10.2f, 0.02f, 2.3f},
                      {0.0f, -100.0f, 0.0f}, {1.12f, 1.12f, 1.12f}, {0.88f, 0.46f, 0.20f, 1.0f});
        dressResident("MMO_NPC_ArchAlchemist", "Assets/Models/MMO/Shardhaven/ranger.obj", {-10.0f, 0.02f, 3.2f},
                      {0.0f, 110.0f, 0.0f}, {1.05f, 1.08f, 1.05f}, {0.68f, 0.36f, 0.88f, 1.0f});
        dressResident("MMO_NPC_Quartermaster", "Assets/Models/MMO/Shardhaven/trader.obj", {-8.2f, 0.02f, 8.3f},
                      {0.0f, 140.0f, 0.0f}, {1.08f, 1.08f, 1.08f}, {0.94f, 0.78f, 0.26f, 1.0f});
        dressResident("MMO_NPC_GuildGuard_Left", "Assets/Models/MMO/Shardhaven/watch.obj", {-3.0f, 0.02f, 17.5f},
                      {0.0f, 180.0f, 0.0f}, {1.15f, 1.18f, 1.15f}, {0.76f, 0.80f, 0.88f, 1.0f});
        dressResident("MMO_NPC_GuildGuard_Right", "Assets/Models/MMO/Shardhaven/watch.obj", {3.0f, 0.02f, 17.5f},
                      {0.0f, 180.0f, 0.0f}, {1.15f, 1.18f, 1.15f}, {0.76f, 0.80f, 0.88f, 1.0f});
        dressResident("MMO_Adventurer_Mage", "Assets/Models/MMO/Shardhaven/ranger.obj", {10.8f, 0.02f, 11.2f},
                      {0.0f, 45.0f, 0.0f}, {1.05f, 1.05f, 1.05f}, {0.26f, 0.84f, 0.92f, 1.0f});
        dressResident("MMO_Adventurer_Ranger", "Assets/Models/MMO/Shardhaven/trader.obj", {3.8f, 0.02f, 4.6f},
                      {0.0f, 25.0f, 0.0f}, {1.06f, 1.06f, 1.06f}, {0.28f, 0.78f, 0.40f, 1.0f});
        dressResident("MMO_Adventurer_Warrior", "Assets/Models/MMO/Shardhaven/watch.obj", {-3.4f, 0.02f, 1.4f},
                      {0.0f, 65.0f, 0.0f}, {1.14f, 1.14f, 1.14f}, {0.88f, 0.26f, 0.28f, 1.0f});

        m_showcaseBuilt = true;
    }

    void MMOWorldSetup::SyncShowcaseHub(uint32_t activeAreaId, bool inWorldView, float localPlayerX, float localPlayerY,
                                        float localPlayerZ, bool hasLocalPlayer)
    {
        ::World* world = m_context && !m_context->IsHeadless() ? m_context->GetWorld() : nullptr;
        if (!world)
        {
            ClearShowcaseHub();
            return;
        }

        if (m_showcaseWorld != nullptr && m_showcaseWorld != world)
        {
            ClearShowcaseHub();
        }

        const bool worldAlive = (m_showcaseWorld == world) && m_showcaseWorldAlive && *m_showcaseWorldAlive;
        const bool anchorValid =
            worldAlive && IsOwnedMmoShowcaseEntity(*world, m_showcaseMeadowEntity, m_showcaseNonce);
        const bool cameraValid =
            (!m_showcaseOwnsCamera && Spark::NativeDiagnostics::WorldHasForeignMainCamera(*world, m_showcaseNonce)) ||
            (worldAlive && IsOwnedMmoShowcaseEntity(*world, m_showcaseCameraEntity, m_showcaseNonce) &&
             Spark::NativeDiagnostics::WorldHasCamera(*world, m_showcaseCameraEntity));

        if (!m_showcaseBuilt || !worldAlive || !anchorValid || !cameraValid)
        {
            BuildShowcaseHub(world);
        }
        if (!m_showcaseBuilt)
        {
            return;
        }

        if (IsOwnedMmoShowcaseEntity(*world, m_showcaseMeadowEntity, m_showcaseNonce))
        {
            const DirectX::XMFLOAT4 tint = AreaMeadowTint(activeAreaId);
            Spark::NativeDiagnostics::WorldSetMeshTint(*world, m_showcaseMeadowEntity, tint.x, tint.y, tint.z, tint.w);
        }
        if (IsOwnedMmoShowcaseEntity(*world, m_showcasePlazaEntity, m_showcaseNonce))
        {
            const DirectX::XMFLOAT4 tint = AreaPlazaTint(activeAreaId);
            Spark::NativeDiagnostics::WorldSetMeshTint(*world, m_showcasePlazaEntity, tint.x, tint.y, tint.z, tint.w);
        }

        if (IsOwnedMmoShowcaseEntity(*world, m_showcasePortalRingEntity, m_showcaseNonce))
        {
            Spark::NativeDiagnostics::WorldSetMeshEmissive(*world, m_showcasePortalRingEntity,
                                                           0.48f + 0.16f * std::sin(m_worldTime * 2.2f));
        }

        float heroX = 0.0f;
        float heroY = 0.02f;
        float heroZ = -3.5f;
        if (hasLocalPlayer && std::isfinite(localPlayerX) && std::isfinite(localPlayerY) && std::isfinite(localPlayerZ))
        {
            heroX = std::clamp(localPlayerX, -40.0f, 40.0f);
            heroY = std::clamp(localPlayerY - 0.98f, 0.02f, 25.0f);
            heroZ = std::clamp(localPlayerZ, -30.0f, 35.0f);
        }

        if (IsOwnedMmoShowcaseEntity(*world, m_showcaseLocalHeroEntity, m_showcaseNonce))
        {
            float curPos[3]{};
            float curRot[3]{};
            float curScale[3]{1.0f, 1.0f, 1.0f};
            if (Spark::NativeDiagnostics::WorldGetTransform(*world, m_showcaseLocalHeroEntity, curPos, curRot,
                                                            curScale))
            {
                const float idleBob = 0.025f * std::sin(m_worldTime * 2.4f);
                const float newPos[3]{heroX, heroY + idleBob, heroZ};
                Spark::NativeDiagnostics::WorldSetTransform(*world, m_showcaseLocalHeroEntity, newPos, curRot,
                                                            curScale);
            }
        }

        if (m_showcaseOwnsCamera && IsOwnedMmoShowcaseEntity(*world, m_showcaseCameraEntity, m_showcaseNonce))
        {
            float curPos[3]{};
            float curRot[3]{};
            float curScale[3]{1.0f, 1.0f, 1.0f};
            if (Spark::NativeDiagnostics::WorldGetTransform(*world, m_showcaseCameraEntity, curPos, curRot, curScale))
            {
                float eyeX = MMOLandmarks::CameraPosition[0];
                float eyeY = MMOLandmarks::CameraPosition[1];
                float eyeZ = MMOLandmarks::CameraPosition[2];
                float targetX = MMOLandmarks::CameraTarget[0];
                float targetY = MMOLandmarks::CameraTarget[1];
                float targetZ = MMOLandmarks::CameraTarget[2];

                if (inWorldView && hasLocalPlayer)
                {
                    const auto rig = Shardhaven::Follow(heroX, heroZ);
                    eyeX = heroX;
                    eyeY = heroY + rig.height;
                    eyeZ = heroZ - rig.distance;
                    targetX = heroX;
                    targetY = heroY + 2.0f;
                    targetZ = heroZ + 3.5f;
                }
                else if (m_worldTime > 0.0f)
                {
                    const float phase = m_worldTime * 0.36f;
                    eyeX = MMOLandmarks::CameraPosition[0] + 1.4f * std::sin(phase);
                    eyeY = MMOLandmarks::CameraPosition[1] + 0.4f * std::sin(m_worldTime * 0.23f);
                    eyeZ = MMOLandmarks::CameraPosition[2] - 4.0f * (1.0f - std::cos(phase));
                }

                float pitchDeg = 0.0f;
                float yawDeg = 0.0f;
                ComputeLookAtEulerDegrees(eyeX, eyeY, eyeZ, targetX, targetY, targetZ, pitchDeg, yawDeg);
                const float newPos[3]{eyeX, eyeY, eyeZ};
                const float newRot[3]{pitchDeg, yawDeg, 0.0f};
                Spark::NativeDiagnostics::WorldSetTransform(*world, m_showcaseCameraEntity, newPos, newRot, curScale);
            }
        }
    }

    void MMOWorldSetup::ClearShowcaseHub()
    {
        if (m_showcaseWorld != nullptr && m_showcaseWorldAlive && *m_showcaseWorldAlive && m_showcaseNonce != 0)
        {
            for (const uint32_t rawId : m_showcaseEntities)
            {
                (void)Spark::NativeDiagnostics::WorldDestroyOwnedByNonce(*m_showcaseWorld, rawId, m_showcaseNonce);
            }
        }
        m_showcaseWorld = nullptr;
        m_showcaseWorldAlive.reset();
        m_showcaseNonce = 0;
        m_showcaseEntities.clear();
        m_showcaseCameraEntity = UINT32_MAX;
        m_showcaseMeadowEntity = UINT32_MAX;
        m_showcasePlazaEntity = UINT32_MAX;
        m_showcasePortalRingEntity = UINT32_MAX;
        m_showcaseLocalHeroEntity = UINT32_MAX;
        m_showcaseOwnsCamera = false;
        m_showcaseBuilt = false;
    }

} // namespace MMO
