/**
 * @file MMOWorldSetup.cpp
 * @brief MMO world area definitions and server topology configuration
 */

#include "MMOWorldSetup.h"
#include "MMOClientStateCodec.h"
#include "Engine/ECS/Components.h"
#include "Utils/SparkConsole.h"
#include "Utils/LogMacros.h"

#ifdef ENABLE_NETWORKING
#include "Engine/Networking/WorldServer.h"
#include "Engine/Networking/AreaServer.h"
#include "Engine/Networking/NetworkManager.h"
#endif

#include "Engine/Streaming/SeamlessAreaManager.h"
#include "Engine/World/WorldOriginSystem.h"

#ifdef SPARK_HAS_IMGUI
#include <imgui.h>
#endif

#include <algorithm>
#include <atomic>
#include <cmath>
#include <iterator>
#include <optional>
#include <string_view>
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

        SPARK_LOG_INFO(Spark::LogCategory::Game, "Initializing MMO world setup");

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

        SPARK_LOG_INFO(Spark::LogCategory::Game, "MMO world: %zu areas defined", m_areas.size());
        auto& console = Spark::SimpleConsole::GetInstance();
        console.LogInfo("[MMO World] Defined " + std::to_string(m_areas.size()) + " world areas");
    }

    void MMOWorldSetup::RegisterAreasWithStreaming()
    {
        // Resolve streaming through the injected engine context when available.
        // Module DLLs statically link the engine, so the per-image GetInstance()
        // static here is a DIFFERENT object from the host exe's manager — areas
        // registered into it would never be streamed by the host's update loop.
        // Fall back to the local singleton only when the host has not registered
        // a manager with the context (standalone/test runs).
        auto* streamingMgr = m_context ? m_context->GetAreaStreaming() : nullptr;
        if (!streamingMgr)
        {
            streamingMgr = &Spark::Streaming::SeamlessAreaManager::GetInstance();
        }

        for (const auto& area : m_areas)
        {
            // Skip instanced areas — they are loaded on-demand, not streamed
            if (area.isInstanced)
            {
                continue;
            }

            Spark::Streaming::AreaDefinition def{};
            def.areaId = area.areaId;
            def.name = area.name;
            def.boundsMin = {area.boundsMinX, area.boundsMinY, area.boundsMinZ};
            def.boundsMax = {area.boundsMaxX, area.boundsMaxY, area.boundsMaxZ};
            def.scenePath = area.sceneFile;
            def.priority = area.isInstanced ? 0 : 1;

            streamingMgr->RegisterArea(def);
        }

        auto& console = Spark::SimpleConsole::GetInstance();
        console.LogInfo("[MMO World] Registered streaming areas with SeamlessAreaManager");
    }

    void MMOWorldSetup::ConfigureWorldServer()
    {
#ifdef ENABLE_NETWORKING
        auto& console = Spark::SimpleConsole::GetInstance();

        // A client/editor module must not bind authoritative world-server ports.
        // Dedicated/headless hosts own the WorldServer topology.
        if (!m_context || !m_context->IsHeadless())
        {
            console.LogInfo("[MMO World] Client mode - dedicated WorldServer topology deferred");
            return;
        }

        // Configure the WorldServer to coordinate all area servers
        Spark::Net::WorldServerConfig worldConfig{};
        worldConfig.worldName = "SparkMMO Demo World";
        worldConfig.port = 27020;
        worldConfig.interServerPort = 27021;
        worldConfig.maxTotalClients = 500;
        worldConfig.tickRate = 10.0f;
        worldConfig.enableLoadBalancing = true;
        worldConfig.loadBalanceInterval = 30.0f;

        m_worldServer = std::make_unique<Spark::Net::WorldServer>();
        if (m_worldServer->Start(worldConfig))
        {
            console.LogInfo("[MMO World] WorldServer started on port " + std::to_string(worldConfig.port));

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

                m_worldServer->RegisterAreaServer(areaConfig);
                console.LogInfo("[MMO World] Registered area: " + area.name + " (port " +
                                std::to_string(areaConfig.port) + ")");
            }
        }
        else
        {
            console.LogWarning("[MMO World] WorldServer start failed (networking may be disabled)");
        }
#else
        auto& console = Spark::SimpleConsole::GetInstance();
        console.LogInfo("[MMO World] Networking disabled — WorldServer skipped (define ENABLE_NETWORKING)");
#endif
    }

    void MMOWorldSetup::ConfigureOriginRebasing()
    {
        // Large MMO worlds need origin rebasing to prevent floating-point jitter
        // at extreme distances. Set a 5km threshold.
        auto& originSystem = m_originSystem;
        originSystem.SetRebasingThreshold(5000.0f);
        originSystem.SetEnabled(true);

        SPARK_LOG_DEBUG(Spark::LogCategory::Game, "Origin rebasing enabled (threshold: 5000m)");
        auto& console = Spark::SimpleConsole::GetInstance();
        console.LogInfo("[MMO World] Origin rebasing enabled (threshold: 5000m)");
    }

    void MMOWorldSetup::Update(float deltaTime)
    {
        if (!m_initialized)
        {
            return;
        }

        if (deltaTime <= 0.0f)
        {
            return;
        }

        m_worldTime += deltaTime;

        // Update seamless area streaming based on player position.
        // When the host has registered its SeamlessAreaManager with the engine
        // context, the host lifecycle already steps it every frame — stepping it
        // here as well would double-advance streaming. Only step the per-image
        // fallback instance (standalone runs with no context-registered manager).
        if (!m_context || !m_context->GetAreaStreaming())
        {
            Spark::Streaming::SeamlessAreaManager::GetInstance().Update(deltaTime);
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

        const bool serverAlreadyRunning = nm->GetRole() == Spark::Net::NetworkRole::Server;
        if (!serverAlreadyRunning && !nm->IsInitialized())
        {
            if (!nm->Initialize())
            {
                return false;
            }
        }

        if (!serverAlreadyRunning &&
            (!nm->UseDefaultSecurityConfig(Spark::Net::NetworkRole::Server) || !nm->StartServer(port, 128)))
        {
            return false;
        }

        // Chat routing remains owned by MMOChatSystem. Clients author their own
        // player movement, so the server consumes their EntityStateUpdate as a
        // state *request*: it is validated and bound to the sender's server-owned
        // entity, then republished by normal replication. It is never relayed
        // verbatim (that let any peer forge state for entities it does not own and
        // fanned each datagram out to every other client). The client role is
        // handled by NetworkManager's protocol handler (deserialize + delta ack).
        nm->RegisterHandler(Spark::Net::MessageType::EntityStateUpdate,
                            [this, nm](const Spark::Net::NetworkMessage& msg)
                            {
                                if (nm->GetRole() == Spark::Net::NetworkRole::Server && !m_sessionGateRequired)
                                {
                                    (void)ApplyClientStateRequest(*nm, msg);
                                }
                            });
        m_serverPlayerEntities.clear();

        m_networkServerRunning = true;
        m_networkOwnedByModule = !serverAlreadyRunning;
        m_knownClients.clear();

        auto& console = Spark::SimpleConsole::GetInstance();
        console.LogInfo("[MMO World] Network server started on port " + std::to_string(port));
        return true;
    }

    uint32_t MMOWorldSetup::ApplyClientStateRequest(Spark::Net::NetworkManager& network,
                                                    const Spark::Net::NetworkMessage& message)
    {
        const Spark::Net::ClientID sender = message.senderID;
        if (m_sessionGateRequired || network.GetRole() != Spark::Net::NetworkRole::Server ||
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

        uint32_t networkId = 0;
        if (const auto owned = m_serverPlayerEntities.find(sender); owned != m_serverPlayerEntities.end())
        {
            const auto snapshot = network.GetReplicatedEntitySnapshot(owned->second);
            if (snapshot && snapshot->ownerID == sender)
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
            Spark::Net::ReplicatedEntity entity;
            entity.ownerID = sender;
            entity.entityType = "MMOPlayer";
            entity.position = position;
            entity.rotation = rotation;
            entity.velocity = velocity;
            networkId = network.RegisterReplicatedEntity(entity);
            m_serverPlayerEntities[sender] = networkId;
            return networkId;
        }

        Spark::Net::ReplicatedEntityUpdate update;
        update.position = position;
        update.rotation = rotation;
        update.velocity = velocity;
        update.needsFullSync = true;
        return network.UpdateReplicatedEntity(networkId, update) ? networkId : 0;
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

        nm->Update(deltaTime);
        // Only admitted players exist for the WorldServer. A slot still Securing (NET-100:
        // handshake answered, no ClientFinished yet) has no name and may be a spoofed
        // Connect; it is "not present" for both the join and the leave diff below.
        auto clients = nm->GetClients();
        std::erase_if(clients,
                      [](const auto& entry) { return entry.second.state != Spark::Net::ConnectionState::Connected; });

        // NetworkManager already removed a departed client's owned entities; forget
        // the mapping so the table stays bounded by the admitted clients.
        for (auto owned = m_serverPlayerEntities.begin(); owned != m_serverPlayerEntities.end();)
        {
            owned = clients.contains(owned->first) ? std::next(owned) : m_serverPlayerEntities.erase(owned);
        }

        // Detect new client connections and bridge to WorldServer
        if (m_worldServer && m_worldServer->IsRunning() && !m_sessionGateRequired)
        {
            // Detect new connections
            for (const auto& [clientId, info] : clients)
            {
                if (m_knownClients.find(clientId) == m_knownClients.end())
                {
                    m_knownClients[clientId] = true;
                    m_worldServer->HandlePlayerConnect(clientId, info.name, {0.0f, 0.0f, 0.0f});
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
                m_worldServer->HandlePlayerDisconnect(clientId);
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
            nm->UnregisterHandler(Spark::Net::MessageType::EntityStateUpdate);
            if (m_networkOwnedByModule)
            {
                nm->StopServer();
            }
        }
        m_knownClients.clear();
        m_serverPlayerEntities.clear();
        m_networkServerRunning = false;
        m_networkOwnedByModule = false;

        auto& console = Spark::SimpleConsole::GetInstance();
        console.LogInfo("[MMO World] Network server stopped");
    }

#endif // ENABLE_NETWORKING

    void MMOWorldSetup::Shutdown()
    {
        ClearShowcaseHub();

#ifdef ENABLE_NETWORKING
        StopNetworkServer();
        if (m_worldServer)
        {
            m_worldServer->Stop();
            m_worldServer.reset();
        }
        m_knownClients.clear();
        m_serverPlayerEntities.clear();
#endif

        if (m_context || m_initialized)
        {
            auto* streamingMgr = m_context ? m_context->GetAreaStreaming() : nullptr;
            if (!streamingMgr)
            {
                streamingMgr = &Spark::Streaming::SeamlessAreaManager::GetInstance();
            }
            for (const auto& area : m_areas)
            {
                if (!area.isInstanced)
                {
                    streamingMgr->UnregisterArea(area.areaId);
                }
            }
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

        auto& originSystem = m_originSystem;
        const auto& stats = originSystem.GetStats();
        status += "Origin Rebases: " + std::to_string(stats.totalRebases) + "\n";
        status += "Max Distance: " + std::to_string(stats.maxDistanceFromOrigin) + "m\n";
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

        struct MMOShowcaseAliveSentinel
        {
            std::shared_ptr<bool> alive;

            explicit MMOShowcaseAliveSentinel(std::shared_ptr<bool> flag) : alive(std::move(flag)) {}

            ~MMOShowcaseAliveSentinel()
            {
                if (alive)
                {
                    *alive = false;
                }
            }
        };

        struct MMOShowcaseOwnerTag
        {
            uint64_t nonce = 0;
        };

        struct MMOShowcaseWorldProbe
        {
            std::shared_ptr<MMOShowcaseAliveSentinel> sentinel;
        };

        uint64_t NextMmoShowcaseNonce()
        {
            static std::atomic<uint64_t> s_nextNonce{0};
            return ++s_nextNonce;
        }

        bool IsOwnedMmoShowcaseEntity(::World& world, uint32_t rawId, uint64_t nonce)
        {
            if (rawId == UINT32_MAX || nonce == 0)
            {
                return false;
            }
            const auto entity = static_cast<EntityID>(rawId);
            auto& reg = world.GetRegistry();
            if (!reg.valid(entity))
            {
                return false;
            }
            const auto* tag = reg.try_get<MMOShowcaseOwnerTag>(entity);
            return tag != nullptr && tag->nonce == nonce;
        }

        std::string MmoModelAsset(std::string_view folder, std::string_view stem)
        {
            std::string path("Assets/");
            path += "Models/";
            if (!folder.empty())
            {
                path.append(folder);
                path.push_back('/');
            }
            path.append(stem);
            path += ".obj";
            return path;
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
        m_showcaseNonce = NextMmoShowcaseNonce();
        m_showcaseWorldAlive = std::make_shared<bool>(true);
        auto sentinel = std::make_shared<MMOShowcaseAliveSentinel>(m_showcaseWorldAlive);

        auto tagOwnedEntity = [&](EntityID entity)
        {
            world->AddComponent<MMOShowcaseOwnerTag>(entity, MMOShowcaseOwnerTag{m_showcaseNonce});
            world->AddComponent<MMOShowcaseWorldProbe>(entity, MMOShowcaseWorldProbe{sentinel});
        };

        auto spawnProp = [&](const char* name, const std::string& meshPath, const DirectX::XMFLOAT3& pos,
                             const DirectX::XMFLOAT3& rotDeg, const DirectX::XMFLOAT3& scale,
                             const DirectX::XMFLOAT4& tint, float emissive = 0.0f) -> uint32_t
        {
            const EntityID entity = world->CreateEntity(name);
            world->AddComponent<Transform>(entity, Transform{pos, rotDeg, scale});
            MeshRenderer& mr = world->AddComponent<MeshRenderer>(entity);
            mr.meshPath = meshPath;
            mr.baseColorTint = tint;
            mr.emissive = emissive;
            mr.visible = true;
            mr.worldMatrixDirty = true;
            tagOwnedEntity(entity);
            const auto rawId = static_cast<uint32_t>(entity);
            m_showcaseEntities.push_back(rawId);
            return rawId;
        };

        // 1. Main camera: elevated civic plaza overlook framing the fountain, guild hall, portal gate, stalls, and heroes
        //    (created only if the host/editor World does not already own a primary Camera).
        bool hasForeignMainCamera = false;
        {
            auto existingCameras = world->GetRegistry().view<Camera>();
            for (const auto existingEntity : existingCameras)
            {
                if (!existingCameras.get<Camera>(existingEntity).isMainCamera)
                {
                    continue;
                }
                const auto* tag = world->GetRegistry().try_get<MMOShowcaseOwnerTag>(existingEntity);
                if (tag != nullptr && tag->nonce == m_showcaseNonce)
                {
                    continue;
                }
                hasForeignMainCamera = true;
                break;
            }
        }

        if (!hasForeignMainCamera)
        {
            constexpr float kEyeX = 0.0f;
            constexpr float kEyeY = 15.0f;
            constexpr float kEyeZ = -28.0f;
            constexpr float kTargetX = 0.0f;
            constexpr float kTargetY = 2.5f;
            constexpr float kTargetZ = 4.0f;
            float pitchDeg = 0.0f;
            float yawDeg = 0.0f;
            ComputeLookAtEulerDegrees(kEyeX, kEyeY, kEyeZ, kTargetX, kTargetY, kTargetZ, pitchDeg, yawDeg);

            const EntityID camEntity = world->CreateEntity("MMO_MainCamera");
            world->AddComponent<Transform>(
                camEntity, Transform{{kEyeX, kEyeY, kEyeZ}, {pitchDeg, yawDeg, 0.0f}, {1.0f, 1.0f, 1.0f}});
            Camera& cam = world->AddComponent<Camera>(camEntity);
            cam.fov = 60.0f;
            cam.nearPlane = 0.2f;
            cam.farPlane = 800.0f;
            cam.isMainCamera = true;
            tagOwnedEntity(camEntity);
            m_showcaseCameraEntity = static_cast<uint32_t>(camEntity);
            m_showcaseOwnsCamera = true;
            m_showcaseEntities.push_back(m_showcaseCameraEntity);
        }

        // 2. Ground stone plaza & surrounding meadow courtyard (Assets/Models/Plane.obj).
        const std::string planeMesh = MmoModelAsset("", "Plane");
        m_showcaseMeadowEntity = spawnProp("MMO_CourtyardMeadow", planeMesh, {0.0f, -0.06f, 4.0f}, {0.0f, 0.0f, 0.0f},
                                           {200.0f, 1.0f, 200.0f}, AreaMeadowTint(1));
        m_showcasePlazaEntity = spawnProp("MMO_TownSquarePlaza", planeMesh, {0.0f, -0.02f, 4.0f}, {0.0f, 0.0f, 0.0f},
                                          {44.0f, 1.0f, 44.0f}, AreaPlazaTint(1));

        // 3. Central Town Fountain (local Y in [-1, 1] -> pos.y = scale.y places base on plaza).
        spawnProp("MMO_CentralFountain", MmoModelAsset("MMO", "fountain"), {0.0f, 1.4f, 2.0f}, {0.0f, 0.0f, 0.0f},
                  {1.8f, 1.4f, 1.8f}, {0.58f, 0.76f, 0.92f, 1.0f}, 0.12f);

        // 4. Grand Guild Hall flanked by faction banners and stone pillars.
        spawnProp("MMO_GrandGuildHall", MmoModelAsset("MMO", "guild_hall"), {0.0f, 4.25f, 24.0f}, {0.0f, 180.0f, 0.0f},
                  {13.0f, 8.5f, 9.0f}, {0.82f, 0.72f, 0.54f, 1.0f});
        const std::string bannerMesh = MmoModelAsset("MMO", "banner");
        spawnProp("MMO_GuildBanner_Valor", bannerMesh, {-5.2f, 1.9f, 18.8f}, {0.0f, 180.0f, 0.0f}, {1.2f, 3.8f, 1.2f},
                  {0.86f, 0.24f, 0.26f, 1.0f});
        spawnProp("MMO_GuildBanner_Aether", bannerMesh, {5.2f, 1.9f, 18.8f}, {0.0f, 180.0f, 0.0f}, {1.2f, 3.8f, 1.2f},
                  {0.24f, 0.54f, 0.92f, 1.0f});
        const std::string pillarMesh = MmoModelAsset("MMO", "pillar");
        spawnProp("MMO_PlazaPillar_NW", pillarMesh, {-7.6f, 2.25f, 19.0f}, {0.0f, 0.0f, 0.0f}, {1.4f, 1.5f, 1.4f},
                  {0.74f, 0.73f, 0.70f, 1.0f});
        spawnProp("MMO_PlazaPillar_NE", pillarMesh, {7.6f, 2.25f, 19.0f}, {0.0f, 0.0f, 0.0f}, {1.4f, 1.5f, 1.4f},
                  {0.74f, 0.73f, 0.70f, 1.0f});
        spawnProp("MMO_PlazaPillar_SW", pillarMesh, {-11.5f, 2.25f, -6.0f}, {0.0f, 0.0f, 0.0f}, {1.3f, 1.4f, 1.3f},
                  {0.70f, 0.70f, 0.68f, 1.0f});
        spawnProp("MMO_PlazaPillar_SE", pillarMesh, {11.5f, 2.25f, -6.0f}, {0.0f, 0.0f, 0.0f}, {1.3f, 1.4f, 1.3f},
                  {0.70f, 0.70f, 0.68f, 1.0f});

        // 5. Arcane Portal Gate (Kit portal_ring + stone gate archway).
        m_showcasePortalRingEntity =
            spawnProp("MMO_ArcanePortalRing", "Assets/Models/MMO/Kit/portal_ring.obj", {13.5f, 0.0f, 13.5f},
                      {0.0f, -135.0f, 0.0f}, {1.25f, 1.25f, 1.25f}, {0.46f, 0.74f, 1.0f, 1.0f}, 0.55f);
        spawnProp("MMO_ArcanePortalGate", MmoModelAsset("MMO", "gate"), {14.6f, 3.0f, 14.6f}, {0.0f, -135.0f, 0.0f},
                  {6.0f, 6.0f, 1.8f}, {0.54f, 0.68f, 0.94f, 1.0f}, 0.20f);

        // 6. Blacksmith Forge & Anvil (east craft quarter).
        spawnProp("MMO_BlacksmithForge", MmoModelAsset("MMO", "forge"), {14.5f, 2.1f, 1.5f}, {0.0f, -90.0f, 0.0f},
                  {4.8f, 4.2f, 4.5f}, {0.92f, 0.48f, 0.22f, 1.0f}, 0.28f);
        spawnProp("MMO_BlacksmithAnvil", MmoModelAsset("MMO", "anvil"), {11.2f, 0.55f, 1.5f}, {0.0f, -75.0f, 0.0f},
                  {1.3f, 1.1f, 0.9f}, {0.50f, 0.46f, 0.45f, 1.0f});

        // 7. Alchemy Shop & Cauldron (west craft quarter).
        spawnProp("MMO_AlchemyShop", MmoModelAsset("MMO", "alchemy_shop"), {-14.5f, 2.2f, 2.0f}, {0.0f, 90.0f, 0.0f},
                  {4.8f, 4.4f, 4.5f}, {0.62f, 0.48f, 0.76f, 1.0f});
        spawnProp("MMO_AlchemyCauldron", MmoModelAsset("MMO", "cauldron"), {-11.0f, 0.52f, 2.4f}, {0.0f, 20.0f, 0.0f},
                  {1.3f, 1.3f, 1.3f}, {0.28f, 0.84f, 0.58f, 1.0f}, 0.35f);

        // 8. Market Stalls, Vendor Stall, and Quest Board.
        spawnProp("MMO_VendorStall", "Assets/Models/MMO/Kit/vendor_stall.obj", {-9.5f, 0.0f, 9.5f},
                  {0.0f, 140.0f, 0.0f}, {1.1f, 1.1f, 1.1f}, {0.92f, 0.78f, 0.44f, 1.0f});
        const std::string marketStallMesh = MmoModelAsset("MMO", "market_stall");
        spawnProp("MMO_MarketStall_Arms", marketStallMesh, {9.5f, 1.4f, 8.8f}, {0.0f, -140.0f, 0.0f},
                  {3.2f, 2.8f, 2.4f}, {0.84f, 0.56f, 0.34f, 1.0f});
        spawnProp("MMO_MarketStall_Provisions", marketStallMesh, {-8.8f, 1.4f, -5.2f}, {0.0f, 40.0f, 0.0f},
                  {3.2f, 2.8f, 2.4f}, {0.78f, 0.38f, 0.40f, 1.0f});
        spawnProp("MMO_QuestBoard", "Assets/Models/MMO/Kit/quest_board.obj", {4.8f, 0.0f, 6.2f}, {0.0f, 155.0f, 0.0f},
                  {1.1f, 1.1f, 1.1f}, {0.88f, 0.78f, 0.58f, 1.0f});

        // 9. Plaza Torches, Perimeter Pine Trees, and Boulders.
        const std::string torchMesh = MmoModelAsset("MMO", "torch");
        spawnProp("MMO_PlazaTorch_SW", torchMesh, {-4.6f, 1.2f, -2.5f}, {0.0f, 0.0f, 0.0f}, {2.2f, 2.4f, 2.2f},
                  {1.0f, 0.72f, 0.28f, 1.0f}, 0.65f);
        spawnProp("MMO_PlazaTorch_SE", torchMesh, {4.6f, 1.2f, -2.5f}, {0.0f, 0.0f, 0.0f}, {2.2f, 2.4f, 2.2f},
                  {1.0f, 0.72f, 0.28f, 1.0f}, 0.65f);
        spawnProp("MMO_PlazaTorch_NW", torchMesh, {-4.2f, 1.2f, 15.2f}, {0.0f, 0.0f, 0.0f}, {2.2f, 2.4f, 2.2f},
                  {1.0f, 0.72f, 0.28f, 1.0f}, 0.65f);
        spawnProp("MMO_PlazaTorch_NE", torchMesh, {4.2f, 1.2f, 15.2f}, {0.0f, 0.0f, 0.0f}, {2.2f, 2.4f, 2.2f},
                  {1.0f, 0.72f, 0.28f, 1.0f}, 0.65f);

        const std::string pineMesh = MmoModelAsset("MMO", "tree_pine");
        spawnProp("MMO_Pine_NW", pineMesh, {-21.0f, -0.02f, 19.0f}, {0.0f, 15.0f, 0.0f}, {1.9f, 2.1f, 1.9f},
                  {0.20f, 0.52f, 0.26f, 1.0f});
        spawnProp("MMO_Pine_NE", pineMesh, {21.5f, -0.02f, 20.0f}, {0.0f, -30.0f, 0.0f}, {2.0f, 2.3f, 2.0f},
                  {0.23f, 0.56f, 0.28f, 1.0f});
        spawnProp("MMO_Pine_SW", pineMesh, {-22.0f, -0.02f, -8.0f}, {0.0f, 50.0f, 0.0f}, {1.7f, 1.9f, 1.7f},
                  {0.22f, 0.50f, 0.25f, 1.0f});
        spawnProp("MMO_Pine_SE", pineMesh, {22.0f, -0.02f, -7.5f}, {0.0f, -65.0f, 0.0f}, {1.8f, 2.0f, 1.8f},
                  {0.19f, 0.48f, 0.24f, 1.0f});

        const std::string rockMesh = MmoModelAsset("MMO", "rock_large");
        spawnProp("MMO_Rock_West", rockMesh, {-19.0f, 0.9f, 15.5f}, {0.0f, 25.0f, 0.0f}, {2.8f, 1.8f, 2.4f},
                  {0.52f, 0.54f, 0.58f, 1.0f});
        spawnProp("MMO_Rock_East", rockMesh, {19.5f, 0.85f, -5.5f}, {0.0f, -40.0f, 0.0f}, {2.6f, 1.7f, 2.2f},
                  {0.49f, 0.51f, 0.55f, 1.0f});

        // 10. NPC Vendors, Guild Guards, and Class-Colored Adventurer Characters (Assets/Models/character.obj).
        const std::string charMesh = MmoModelAsset("", "character");
        m_showcaseLocalHeroEntity = spawnProp("MMO_Hero_LocalChampion", charMesh, {0.0f, 0.02f, -3.5f},
                                              {0.0f, 0.0f, 0.0f}, {1.15f, 1.15f, 1.15f}, {0.24f, 0.58f, 0.96f, 1.0f});
        spawnProp("MMO_NPC_MasterBlacksmith", charMesh, {10.2f, 0.02f, 2.3f}, {0.0f, -100.0f, 0.0f},
                  {1.12f, 1.12f, 1.12f}, {0.88f, 0.46f, 0.20f, 1.0f});
        spawnProp("MMO_NPC_ArchAlchemist", charMesh, {-10.0f, 0.02f, 3.2f}, {0.0f, 110.0f, 0.0f}, {1.05f, 1.08f, 1.05f},
                  {0.68f, 0.36f, 0.88f, 1.0f});
        spawnProp("MMO_NPC_Quartermaster", charMesh, {-8.2f, 0.02f, 8.3f}, {0.0f, 140.0f, 0.0f}, {1.08f, 1.08f, 1.08f},
                  {0.94f, 0.78f, 0.26f, 1.0f});
        spawnProp("MMO_NPC_GuildGuard_Left", charMesh, {-3.0f, 0.02f, 17.5f}, {0.0f, 180.0f, 0.0f},
                  {1.15f, 1.18f, 1.15f}, {0.76f, 0.80f, 0.88f, 1.0f});
        spawnProp("MMO_NPC_GuildGuard_Right", charMesh, {3.0f, 0.02f, 17.5f}, {0.0f, 180.0f, 0.0f},
                  {1.15f, 1.18f, 1.15f}, {0.76f, 0.80f, 0.88f, 1.0f});
        spawnProp("MMO_Adventurer_Mage", charMesh, {10.8f, 0.02f, 11.2f}, {0.0f, 45.0f, 0.0f}, {1.05f, 1.05f, 1.05f},
                  {0.26f, 0.84f, 0.92f, 1.0f});
        spawnProp("MMO_Adventurer_Ranger", charMesh, {3.8f, 0.02f, 4.6f}, {0.0f, 25.0f, 0.0f}, {1.06f, 1.06f, 1.06f},
                  {0.28f, 0.78f, 0.40f, 1.0f});
        spawnProp("MMO_Adventurer_Warrior", charMesh, {-3.4f, 0.02f, 1.4f}, {0.0f, 65.0f, 0.0f}, {1.14f, 1.14f, 1.14f},
                  {0.88f, 0.26f, 0.28f, 1.0f});

        m_showcaseBuilt = true;
    }

    void MMOWorldSetup::SyncShowcaseHub(uint32_t activeAreaId, bool inWorldView, float localPlayerX, float localPlayerY,
                                        float localPlayerZ, bool hasLocalPlayer)
    {
        if (!m_context || m_context->IsHeadless())
        {
            return;
        }
        ::World* world = m_context->GetWorld();
        if (!world)
        {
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
            !m_showcaseOwnsCamera ||
            (worldAlive && IsOwnedMmoShowcaseEntity(*world, m_showcaseCameraEntity, m_showcaseNonce) &&
             world->GetComponent<Camera>(static_cast<EntityID>(m_showcaseCameraEntity)) != nullptr);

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
            if (auto* meadowMr = world->GetComponent<MeshRenderer>(static_cast<EntityID>(m_showcaseMeadowEntity)))
            {
                meadowMr->baseColorTint = AreaMeadowTint(activeAreaId);
            }
        }
        if (IsOwnedMmoShowcaseEntity(*world, m_showcasePlazaEntity, m_showcaseNonce))
        {
            if (auto* plazaMr = world->GetComponent<MeshRenderer>(static_cast<EntityID>(m_showcasePlazaEntity)))
            {
                plazaMr->baseColorTint = AreaPlazaTint(activeAreaId);
            }
        }

        if (IsOwnedMmoShowcaseEntity(*world, m_showcasePortalRingEntity, m_showcaseNonce))
        {
            if (auto* portalMr = world->GetComponent<MeshRenderer>(static_cast<EntityID>(m_showcasePortalRingEntity)))
            {
                portalMr->emissive = 0.48f + 0.16f * std::sin(m_worldTime * 2.2f);
            }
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
            if (auto* heroTr = world->GetComponent<Transform>(static_cast<EntityID>(m_showcaseLocalHeroEntity)))
            {
                const float idleBob = 0.025f * std::sin(m_worldTime * 2.4f);
                heroTr->position = {heroX, heroY + idleBob, heroZ};
                if (auto* heroMr = world->GetComponent<MeshRenderer>(static_cast<EntityID>(m_showcaseLocalHeroEntity)))
                {
                    heroMr->worldMatrixDirty = true;
                }
            }
        }

        if (m_showcaseOwnsCamera && IsOwnedMmoShowcaseEntity(*world, m_showcaseCameraEntity, m_showcaseNonce))
        {
            if (auto* camTr = world->GetComponent<Transform>(static_cast<EntityID>(m_showcaseCameraEntity)))
            {
                float eyeX = 0.0f;
                float eyeY = 15.0f;
                float eyeZ = -28.0f;
                float targetX = 0.0f;
                float targetY = 2.5f;
                float targetZ = 4.0f;

                if (inWorldView && hasLocalPlayer)
                {
                    eyeX = heroX;
                    eyeY = heroY + 13.5f;
                    eyeZ = heroZ - 22.0f;
                    targetX = heroX;
                    targetY = heroY + 2.0f;
                    targetZ = heroZ + 3.5f;
                }
                else if (m_worldTime > 0.0f)
                {
                    const float phase = m_worldTime * 0.18f;
                    eyeX = 4.5f * std::sin(phase);
                    eyeY = 15.0f + 0.5f * std::sin(m_worldTime * 0.27f);
                    eyeZ = -28.0f + 2.0f * (1.0f - std::cos(phase));
                }

                float pitchDeg = 0.0f;
                float yawDeg = 0.0f;
                ComputeLookAtEulerDegrees(eyeX, eyeY, eyeZ, targetX, targetY, targetZ, pitchDeg, yawDeg);
                camTr->position = {eyeX, eyeY, eyeZ};
                camTr->rotation = {pitchDeg, yawDeg, 0.0f};
            }
        }
    }

    void MMOWorldSetup::ClearShowcaseHub()
    {
        if (m_showcaseWorld != nullptr && m_showcaseWorldAlive && *m_showcaseWorldAlive && m_showcaseNonce != 0)
        {
            auto& reg = m_showcaseWorld->GetRegistry();
            for (const uint32_t rawId : m_showcaseEntities)
            {
                const auto entity = static_cast<EntityID>(rawId);
                if (!reg.valid(entity))
                {
                    continue;
                }
                const auto* tag = reg.try_get<MMOShowcaseOwnerTag>(entity);
                if (tag != nullptr && tag->nonce == m_showcaseNonce)
                {
                    m_showcaseWorld->DestroyEntity(entity);
                }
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
