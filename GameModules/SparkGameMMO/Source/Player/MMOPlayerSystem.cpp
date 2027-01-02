/**
 * @file MMOPlayerSystem.cpp
 * @brief MMO player spawning, replication, prediction, and area migration
 */

#include "MMOPlayerSystem.h"
#include "Session/MMOSessionGate.h"
#include <Spark/ContainerUtils.h>
#include <Spark/ModuleLog.h>
#include <Spark/NativeDiagnostics.h>
#include <Spark/NativeInput.h>

#ifdef ENABLE_NETWORKING
#include <Spark/NativeNetwork.h>
#include "MMOEntityEventCodec.h"
#endif

#ifdef SPARK_HAS_IMGUI
#include <imgui.h>
#endif

#include <algorithm>
#include <cmath>
#include <cstring>
#include <sstream>

namespace MMO
{

    bool MMOPlayerSystem::Initialize(Spark::IEngineContext* context)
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

        SetupNetworkHandlers();

        // Connected peers create actors only after character admission. Keep the
        // demo actor for the offline interactive showcase.
        bool networkActive = false;
#ifdef ENABLE_NETWORKING
        if (auto* network = context->GetNetwork())
        {
            networkActive = Spark::Net::NativeNetwork::InstanceGetRole(*network) != Spark::Net::NativeNetworkRole::None;
        }
#endif
        if (!context->IsHeadless() && !networkActive)
        {
            SpawnLocalPlayer("Player", 1);
        }

        m_initialized = true;

        Spark::ModuleLog::Info(m_context, "MMO player system initialized");
        Spark::NativeDiagnostics::ConsoleLogInfo(m_context, "[MMO Player] Player system initialized");
        return true;
    }

    void MMOPlayerSystem::SetupNetworkHandlers()
    {
#ifdef ENABLE_NETWORKING
        // Resolve networking through the injected engine context, not the global
        // singleton — the module is handed its NetworkManager via Initialize(context).
        auto* netMgr = m_context ? m_context->GetNetwork() : nullptr;
        if (!netMgr)
        {
            return;
        }

        // EntitySpawn uses NetworkManager's canonical payload:
        // networkId, ownerId, entityType, position, rotation.
        Spark::Net::NativeNetwork::InstanceRegisterHandler(
            *netMgr, Spark::Net::MessageType::EntitySpawn,
            [this](const Spark::Net::NetworkMessage& netMsg)
            {
                const std::optional<EntitySpawnEvent> spawn = DecodeEntitySpawn(netMsg.payload);
                if (!spawn || spawn->entityType != "MMOPlayer" || spawn->clientId == m_localClientId)
                {
                    return;
                }

                const uint32_t clientId = spawn->clientId;
                if (!Spark::ContainerUtils::Contains(m_players, clientId))
                {
                    MMOPlayer player{};
                    player.clientId = clientId;
                    player.networkId = spawn->networkId;
                    player.name = "Player_" + std::to_string(clientId);
                    player.currentAreaId = 0;
                    player.posX = player.targetPosX = spawn->position.x;
                    player.posY = player.targetPosY = spawn->position.y;
                    player.posZ = player.targetPosZ = spawn->position.z;
                    m_players[clientId] = player;

                    Spark::NativeDiagnostics::ConsoleLogInfo(m_context,
                                                             "[MMO Player] Spawned remote player: " + player.name);
                }
            });

        // EntityDestroy carries a network entity ID, not a client ID.
        Spark::Net::NativeNetwork::InstanceRegisterHandler(*netMgr, Spark::Net::MessageType::EntityDestroy,
                                                           [this](const Spark::Net::NetworkMessage& netMsg)
                                                           {
                                                               const std::optional<uint32_t> networkId =
                                                                   DecodeEntityDestroy(netMsg.payload);
                                                               if (!networkId)
                                                               {
                                                                   return;
                                                               }
                                                               if (auto* player = FindPlayerByNetworkId(*networkId))
                                                               {
                                                                   RemovePlayer(player->clientId);
                                                               }
                                                           });

        // Do not replace NetworkManager's EntityStateUpdate handler here. It owns
        // canonical deserialization and delta acknowledgements; UpdateInterpolation
        // reads the resulting replicated entity snapshots instead.

        Spark::NativeDiagnostics::ConsoleLogInfo(m_context, "[MMO Player] Network handlers registered");
#endif
    }

    uint32_t MMOPlayerSystem::SpawnLocalPlayer(const std::string& name, uint32_t areaId)
    {
        uint32_t networkId = m_nextNetworkId++;
        m_localClientId = 1; // Local client always gets ID 1 in single-player demo

#ifdef ENABLE_NETWORKING
        auto* netMgr = m_context ? m_context->GetNetwork() : nullptr;
        if (netMgr && Spark::Net::NativeNetwork::InstanceGetRole(*netMgr) == Spark::Net::NativeNetworkRole::Client &&
            Spark::Net::NativeNetwork::InstanceGetLocalClientID(*netMgr) != Spark::Net::INVALID_CLIENT)
        {
            m_localClientId = Spark::Net::NativeNetwork::InstanceGetLocalClientID(*netMgr);
        }
#endif

        MMOPlayer player{};
        player.clientId = m_localClientId;
        player.networkId = networkId;
        player.name = name;
        player.currentAreaId = areaId;
        player.isLocalPlayer = true;

        // Spawn at area-appropriate position
        switch (areaId)
        {
        case 1: // TownSquare center
            player.posX = 0.0f;
            player.posY = 1.0f;
            player.posZ = 0.0f;
            break;
        case 2: // Wilderness entrance
            player.posX = 550.0f;
            player.posY = 1.0f;
            player.posZ = 0.0f;
            break;
        default:
            player.posX = 0.0f;
            player.posY = 1.0f;
            player.posZ = 0.0f;
            break;
        }
        player.targetPosX = player.posX;
        player.targetPosY = player.posY;
        player.targetPosZ = player.posZ;

        Spark::ModuleLog::Info(m_context, "Local player spawned: {} in area {}", name, areaId);
        m_players[m_localClientId] = player;

#ifdef ENABLE_NETWORKING
        // Register with NetworkManager for replication via the injected engine context
        if (netMgr)
        {
            const DirectX::XMFLOAT3 initialPos{player.posX, player.posY, player.posZ};
            networkId = Spark::Net::NativeNetwork::InstanceRegisterReplicatedEntity(*netMgr, m_localClientId,
                                                                                    "MMOPlayer", initialPos);
            if (networkId != 0)
            {
                Spark::Net::NativeNetwork::InstanceUpdateReplicatedEntity(*netMgr, networkId, &initialPos, nullptr,
                                                                          nullptr, &areaId);
            }
            m_players[m_localClientId].networkId = networkId;
        }
#endif

        m_localStateDirty = true;

        Spark::NativeDiagnostics::ConsoleLogInfo(m_context, "[MMO Player] Spawned local player '" + name +
                                                                "' in area " + std::to_string(areaId));
        return networkId;
    }

    void MMOPlayerSystem::RemovePlayer(uint32_t clientId)
    {
        auto it = m_players.find(clientId);
        if (it != m_players.end())
        {
#ifdef ENABLE_NETWORKING
            if (auto* netMgr = m_context ? m_context->GetNetwork() : nullptr;
                netMgr &&
                Spark::Net::NativeNetwork::InstanceGetRole(*netMgr) == Spark::Net::NativeNetworkRole::Server &&
                it->second.networkId != 0)
            {
                Spark::Net::NativeNetwork::InstanceUnregisterReplicatedEntity(*netMgr, it->second.networkId);
            }
#endif
            Spark::ModuleLog::Debug(m_context, "Player removed: {} (client {})", it->second.name, clientId);
            Spark::NativeDiagnostics::ConsoleLogInfo(m_context, "[MMO Player] Removed player: " + it->second.name);
            m_players.erase(it);
        }
    }

    MMOPlayer* MMOPlayerSystem::GetLocalPlayerMutable()
    {
        auto it = m_players.find(m_localClientId);
        return it != m_players.end() ? &it->second : nullptr;
    }

    const MMOPlayer* MMOPlayerSystem::GetLocalPlayer() const
    {
        auto it = m_players.find(m_localClientId);
        return it != m_players.end() ? &it->second : nullptr;
    }

    MMOPlayer* MMOPlayerSystem::FindPlayerByNetworkId(uint32_t networkId)
    {
        for (auto& [clientId, player] : m_players)
        {
            (void)clientId;
            if (player.networkId == networkId)
            {
                return &player;
            }
        }
        return nullptr;
    }

    void MMOPlayerSystem::IntegrateMovement(MMOPlayer& player, const MMOPlayerInput& input, float deltaTime)
    {
        if (!std::isfinite(deltaTime) || deltaTime <= 0.0f)
        {
            player.velocityX = player.velocityY = player.velocityZ = 0.0f;
            return;
        }

        const float safeDelta = std::clamp(deltaTime, 0.0f, 0.25f);
        float moveX = std::isfinite(input.moveX) ? std::clamp(input.moveX, -1.0f, 1.0f) : 0.0f;
        float moveZ = std::isfinite(input.moveZ) ? std::clamp(input.moveZ, -1.0f, 1.0f) : 0.0f;
        const float lengthSquared = moveX * moveX + moveZ * moveZ;
        if (lengthSquared > 1.0f)
        {
            const float inverseLength = 1.0f / std::sqrt(lengthSquared);
            moveX *= inverseLength;
            moveZ *= inverseLength;
        }

        const float speed = WALK_SPEED * (input.sprint ? SPRINT_MULTIPLIER : 1.0f);
        player.velocityX = moveX * speed;
        player.velocityY = 0.0f;
        player.velocityZ = moveZ * speed;
        player.posX += player.velocityX * safeDelta;
        player.posZ += player.velocityZ * safeDelta;
        player.targetPosX = player.posX;
        player.targetPosY = player.posY;
        player.targetPosZ = player.posZ;
    }

    bool MMOPlayerSystem::ApplyLocalInput(const MMOPlayerInput& input, float deltaTime)
    {
        auto* local = GetLocalPlayerMutable();
        if (!local || local->health <= 0.0f || deltaTime <= 0.0f)
        {
            return false;
        }

#ifdef ENABLE_NETWORKING
        auto* netMgr = m_context ? m_context->GetNetwork() : nullptr;
        if (m_sessionGate && netMgr &&
            Spark::Net::NativeNetwork::InstanceGetRole(*netMgr) == Spark::Net::NativeNetworkRole::Client)
        {
            SessionGateWire::Packet packet;
            packet.operation = SessionGateWire::Operation::Move;
            packet.characterId = local->characterId;
            packet.x = input.moveX;
            packet.z = input.moveZ;
            const float length = std::hypot(packet.x, packet.z);
            if (length > 1.0f)
            {
                packet.x /= length;
                packet.z /= length;
            }
            return m_sessionGate->Send(packet);
        }
#endif

        const float previousX = local->posX;
        const float previousZ = local->posZ;
        IntegrateMovement(*local, input, deltaTime);
        const bool moved = local->posX != previousX || local->posZ != previousZ;
        if (moved)
        {
            MarkLocalStateDirty();
        }
        return moved;
    }

    void MMOPlayerSystem::ProcessInput(float deltaTime)
    {
        auto* input = m_context ? m_context->GetInput() : nullptr;
        if (!input)
        {
            return;
        }

        const Spark::NativeInput nativeInput(*input);
        MMOPlayerInput movement;
        movement.moveX = (nativeInput.IsKeyDown('D') ? 1.0f : 0.0f) - (nativeInput.IsKeyDown('A') ? 1.0f : 0.0f);
        movement.moveZ = (nativeInput.IsKeyDown('W') ? 1.0f : 0.0f) - (nativeInput.IsKeyDown('S') ? 1.0f : 0.0f);
        movement.sprint = nativeInput.IsKeyDown(0x10); // Cross-platform virtual-key value for Shift.
        ApplyLocalInput(movement, deltaTime);
    }

    bool MMOPlayerSystem::TeleportLocalPlayer(uint32_t areaId, float x, float y, float z)
    {
        auto* local = GetLocalPlayerMutable();
        if (!local || areaId == 0 || !std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z))
        {
            return false;
        }

        const uint32_t oldAreaId = local->currentAreaId;
        local->currentAreaId = areaId;
        local->posX = local->targetPosX = x;
        local->posY = local->targetPosY = y;
        local->posZ = local->targetPosZ = z;
        local->velocityX = local->velocityY = local->velocityZ = 0.0f;
        MarkLocalStateDirty();
        if (oldAreaId != areaId && m_areaTransitionCallback)
        {
            m_areaTransitionCallback(oldAreaId, areaId);
        }
        return true;
    }

    bool MMOPlayerSystem::ConfigureLocalPlayer(const std::string& name, int level, float maxHealth, uint32_t areaId,
                                               float x, float y, float z)
    {
        auto* local = GetLocalPlayerMutable();
        if (!local || name.empty() || level < 1 || !std::isfinite(maxHealth) || maxHealth <= 0.0f)
        {
            return false;
        }

        local->name = name;
        local->level = level;
        local->maxHealth = maxHealth;
        local->health = maxHealth;
        return TeleportLocalPlayer(areaId, x, y, z);
    }

    bool MMOPlayerSystem::DamageLocalPlayer(float amount)
    {
        auto* local = GetLocalPlayerMutable();
        if (!local || !std::isfinite(amount) || amount <= 0.0f || local->health <= 0.0f)
        {
            return false;
        }
        local->health = std::max(0.0f, local->health - amount);
        MarkLocalStateDirty();
        return true;
    }

    bool MMOPlayerSystem::HealLocalPlayer(float amount)
    {
        auto* local = GetLocalPlayerMutable();
        if (!local || !std::isfinite(amount) || amount <= 0.0f || local->health <= 0.0f ||
            local->health >= local->maxHealth)
        {
            return false;
        }
        local->health = std::min(local->maxHealth, local->health + amount);
        MarkLocalStateDirty();
        return true;
    }

    bool MMOPlayerSystem::RespawnLocalPlayer(uint32_t areaId, float x, float y, float z)
    {
        auto* local = GetLocalPlayerMutable();
        if (!local || local->health > 0.0f)
        {
            return false;
        }
        local->health = local->maxHealth;
        return TeleportLocalPlayer(areaId, x, y, z);
    }

    void MMOPlayerSystem::MarkLocalStateDirty()
    {
        m_localStateDirty = true;
    }

    void MMOPlayerSystem::SyncLocalPlayerState()
    {
#ifdef ENABLE_NETWORKING
        auto* local = GetLocalPlayerMutable();
        auto* netMgr = m_context ? m_context->GetNetwork() : nullptr;
        if (!local || !netMgr)
        {
            return;
        }

        if (m_sessionGate &&
            Spark::Net::NativeNetwork::InstanceGetRole(*netMgr) == Spark::Net::NativeNetworkRole::Client)
        {
            return;
        }

        if (Spark::Net::NativeNetwork::InstanceGetRole(*netMgr) != Spark::Net::NativeNetworkRole::Client)
        {
            // Host/standalone: this process owns the replicated entity directly.
            const DirectX::XMFLOAT3 pos{local->posX, local->posY, local->posZ};
            const DirectX::XMFLOAT3 vel{local->velocityX, local->velocityY, local->velocityZ};
            const uint32_t areaId = local->currentAreaId;
            Spark::Net::NativeNetwork::InstanceUpdateReplicatedEntity(*netMgr, local->networkId, &pos, nullptr, &vel,
                                                                      &areaId);
        }
        else if (Spark::Net::NativeNetwork::InstanceGetConnectionState(*netMgr) ==
                 Spark::Net::ConnectionState::Connected)
        {
            // A client's replicated-entity map holds server-assigned IDs, so the
            // local player is never written there; its state goes to the server as a
            // request that MMOWorldSetup::ApplyClientStateRequest binds to the
            // sender's own server entity (the networkId below is informational).
            std::vector<uint8_t> payload;
            payload.reserve(42);
            const auto writeUint32 = [&payload](uint32_t v)
            {
                for (int i = 0; i < 4; ++i)
                {
                    payload.push_back(static_cast<uint8_t>((v >> (i * 8)) & 0xFFu));
                }
            };
            const auto writeFloat = [&writeUint32](float f)
            {
                uint32_t bits = 0;
                std::memcpy(&bits, &f, sizeof(float));
                writeUint32(bits);
            };
            const auto writeVec3 = [&writeFloat](float x, float y, float z)
            {
                writeFloat(x);
                writeFloat(y);
                writeFloat(z);
            };

            writeUint32(local->networkId);
            writeVec3(local->posX, local->posY, local->posZ);
            writeVec3(0.0f, 0.0f, 0.0f);
            writeVec3(local->velocityX, local->velocityY, local->velocityZ);
            payload.push_back(0); // propertyCount low byte
            payload.push_back(0); // propertyCount high byte

            Spark::Net::NetworkMessage message;
            message.type = Spark::Net::MessageType::EntityStateUpdate;
            message.channel = Spark::Net::ChannelType::Unreliable;
            message.payload = std::move(payload);
            Spark::Net::NativeNetwork::InstanceSendMessage(*netMgr, message);
        }
#endif
    }

    void MMOPlayerSystem::Update(float deltaTime)
    {
        if (!m_initialized)
        {
            return;
        }

        ProcessInput(deltaTime);
        UpdateInterpolation(deltaTime);
        CheckAreaBoundaries();
    }

    void MMOPlayerSystem::FixedUpdate(float fixedDeltaTime)
    {
        if (!m_initialized)
        {
            return;
        }

        UpdatePrediction(fixedDeltaTime);
    }

    void MMOPlayerSystem::UpdatePrediction(float fixedDeltaTime)
    {
#ifdef ENABLE_NETWORKING
        m_networkSendTimer += std::max(fixedDeltaTime, 0.0f);
        if (m_localStateDirty && m_networkSendTimer >= NETWORK_SEND_INTERVAL)
        {
            SyncLocalPlayerState();
            m_networkSendTimer = 0.0f;
            m_localStateDirty = false;
        }
#else
        (void)fixedDeltaTime;
#endif
    }

    void MMOPlayerSystem::UpdateInterpolation(float deltaTime)
    {
#ifdef ENABLE_NETWORKING
        auto* netMgr = m_context ? m_context->GetNetwork() : nullptr;
        if (m_sessionGate && netMgr &&
            Spark::Net::NativeNetwork::InstanceGetRole(*netMgr) == Spark::Net::NativeNetworkRole::Client)
        {
            return;
        }
        const float safeDelta = std::clamp(deltaTime, 0.0f, 0.25f);
        const float alpha = 1.0f - std::exp(-REMOTE_INTERPOLATION_RATE * safeDelta);

        const auto replicatedList = netMgr ? Spark::Net::NativeNetwork::InstanceGetReplicatedEntities(*netMgr)
                                           : std::vector<Spark::Net::NativeReplicatedEntityInfo>{};

        // Pull canonical snapshots deserialized by NetworkManager, then smooth
        // the visible MMO player state toward them.
        for (auto& [clientId, player] : m_players)
        {
            if (player.isLocalPlayer)
            {
                continue;
            }

            if (netMgr)
            {
                const auto it =
                    std::find_if(replicatedList.begin(), replicatedList.end(),
                                 [netId = player.networkId](const auto& info) { return info.networkID == netId; });
                if (it != replicatedList.end())
                {
                    player.targetPosX = it->position.x;
                    player.targetPosY = it->position.y;
                    player.targetPosZ = it->position.z;
                    player.currentAreaId = it->areaId;
                }
            }

            player.posX += (player.targetPosX - player.posX) * alpha;
            player.posY += (player.targetPosY - player.posY) * alpha;
            player.posZ += (player.targetPosZ - player.posZ) * alpha;
        }
#else
        (void)deltaTime;
#endif
    }

    void MMOPlayerSystem::CheckAreaBoundaries()
    {
        auto it = m_players.find(m_localClientId);
        if (it == m_players.end())
        {
            return;
        }

        auto& local = it->second;
        if (!m_areaResolver)
        {
            return;
        }

        const uint32_t newAreaId = m_areaResolver(local.posX, local.posY, local.posZ, local.currentAreaId);
        if (newAreaId == 0 || newAreaId == local.currentAreaId)
        {
            return;
        }

        const uint32_t oldAreaId = local.currentAreaId;
        local.currentAreaId = newAreaId;
        MarkLocalStateDirty();

        Spark::NativeDiagnostics::ConsoleLogInfo(m_context, "[MMO Player] Area transition " +
                                                                std::to_string(oldAreaId) + " -> " +
                                                                std::to_string(newAreaId));
        if (m_areaTransitionCallback)
        {
            m_areaTransitionCallback(oldAreaId, newAreaId);
        }
    }

    void MMOPlayerSystem::Render()
    {
        if (!m_initialized)
        {
            return;
        }

        // World meshes are rendered by the host scene/RHI. The module-owned
        // player presentation (status, health, nameplates) is drawn in OnImGui.
    }

    void MMOPlayerSystem::Shutdown()
    {
#ifdef ENABLE_NETWORKING
        if (auto* netMgr = m_context ? m_context->GetNetwork() : nullptr)
        {
            if (const auto* local = GetLocalPlayer(); local && local->networkId != 0)
            {
                Spark::Net::NativeNetwork::InstanceUnregisterReplicatedEntity(*netMgr, local->networkId);
            }

            // Remove (never replace) this system's observers. Replacing them with an empty
            // lambda left a callback compiled into this image behind after unload, and during
            // hot reload it overwrote the replacement's handlers. Inside the module's teardown
            // scope NetworkManager leaves a slot the replacement already owns untouched, and
            // ModuleManager removes anything this image still owns before unmapping it.
            Spark::Net::NativeNetwork::InstanceUnregisterHandler(*netMgr, Spark::Net::MessageType::EntitySpawn);
            Spark::Net::NativeNetwork::InstanceUnregisterHandler(*netMgr, Spark::Net::MessageType::EntityDestroy);
        }
#endif
        m_players.clear();
        m_context = nullptr;
        m_localClientId = 0;
        m_nextNetworkId = 1;
        m_networkSendTimer = 0.0f;
        m_localStateDirty = false;
        m_areaResolver = {};
        m_areaTransitionCallback = {};
        m_initialized = false;
    }

    void MMOPlayerSystem::RenderDebugUI()
    {
#ifdef SPARK_HAS_IMGUI
        if (!ImGui::CollapsingHeader("MMO Players"))
        {
            return;
        }

        ImGui::Text("Total Players: %zu", m_players.size());
        ImGui::Text("Local Client ID: %u", m_localClientId);
        ImGui::TextDisabled("Controls: WASD move, Shift sprint");
        ImGui::Separator();

        for (const auto& [clientId, player] : m_players)
        {
            ImGui::PushID(static_cast<int>(clientId));
            std::string label = player.name;
            if (player.isLocalPlayer)
            {
                label += " [LOCAL]";
            }

            if (ImGui::TreeNode(label.c_str()))
            {
                ImGui::Text("Client ID: %u", player.clientId);
                ImGui::Text("Network ID: %u", player.networkId);
                ImGui::Text("Area: %u", player.currentAreaId);
                ImGui::Text("Position: (%.1f, %.1f, %.1f)", player.posX, player.posY, player.posZ);
                ImGui::Text("Velocity: (%.1f, %.1f, %.1f)", player.velocityX, player.velocityY, player.velocityZ);
                ImGui::Text("Health: %.0f / %.0f", player.health, player.maxHealth);
                ImGui::Text("Level: %d", player.level);
                ImGui::TreePop();
            }
            ImGui::PopID();
        }
#endif
    }

    std::string MMOPlayerSystem::GetPlayerListString() const
    {
        std::string list = "=== MMO Players ===\n";
        for (const auto& [clientId, player] : m_players)
        {
            list += "[" + std::to_string(clientId) + "] " + player.name;
            list += " Lv." + std::to_string(player.level);
            list += " Area:" + std::to_string(player.currentAreaId);
            list += " HP:" + std::to_string(static_cast<int>(player.health));
            if (player.isLocalPlayer)
            {
                list += " *LOCAL*";
            }
            list += "\n";
        }
        return list;
    }

    std::string MMOPlayerSystem::GetLocalPlayerStatusString() const
    {
        const auto* player = GetLocalPlayer();
        if (!player)
        {
            return "Local player unavailable";
        }

        std::ostringstream status;
        status << player->name << " - Lv" << player->level << "\n";
        status << "Area: " << player->currentAreaId << "\n";
        status << "Position: (" << player->posX << ", " << player->posY << ", " << player->posZ << ")\n";
        status << "Health: " << player->health << "/" << player->maxHealth << "\n";
        status << "State: " << (player->health > 0.0f ? "Alive" : "Defeated") << "\n";
        return status.str();
    }

} // namespace MMO
