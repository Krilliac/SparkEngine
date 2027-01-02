/**
 * @file EngineSdkNetwork.cpp
 * @brief Native SDK binding to the game's existing NetworkManager.
 */
#include "Engine/Networking/NetworkManager.h"
#include "Engine/Networking/AreaServer.h"
#include "Engine/Networking/WorldServer.h"
#include "Engine/Networking/InstabilitySimulator.h"
#include <Spark/NativeNetwork.h>
#include <utility>
#include <mutex>
#include <unordered_map>
#include <unordered_set>

namespace Spark::Net
{
    namespace
    {
        // Tracks IDs registered or successfully updated through these bridges only.
        // NetworkManager has no public enumeration API. Always retrieve values from
        // its authoritative snapshot API, so removed entities never escape as stale data.
        // The index owns no managers. All index access is mutex protected and no
        // NetworkManager operation runs with the index lock held.
        struct BridgeEntityIndex
        {
            std::mutex mutex;
            std::unordered_map<const NetworkManager*, std::unordered_set<uint32_t>> ids;
        };

        BridgeEntityIndex& EntityIndex()
        {
            static BridgeEntityIndex index;
            return index;
        }

        void ClearBridgeEntities(const NetworkManager& net)
        {
            auto& index = EntityIndex();
            std::lock_guard lock(index.mutex);
            index.ids.erase(&net);
        }

        void TrackBridgeEntity(const NetworkManager& net, uint32_t id)
        {
            if (id == 0)
            {
                return;
            }
            auto& index = EntityIndex();
            std::lock_guard lock(index.mutex);
            index.ids[&net].insert(id);
        }
    } // namespace

    bool NativeNetwork::StartServer(uint16_t port, int maxClients)
    {
        auto& network = NetworkManager::GetInstance();
        return network.Initialize() && network.UseDefaultSecurityConfig(NetworkRole::Server) &&
               network.StartServer(port, maxClients);
    }

    bool NativeNetwork::Connect(const std::string& address, uint16_t port, const std::string& playerName)
    {
        auto& network = NetworkManager::GetInstance();
        return network.Initialize() && network.UseDefaultSecurityConfig(NetworkRole::Client) &&
               network.Connect(address, port, playerName);
    }

    void NativeNetwork::StopServer()
    {
        InstanceStopServer(GlobalManager());
    }
    void NativeNetwork::Disconnect()
    {
        InstanceDisconnect(GlobalManager());
    }
    void NativeNetwork::Shutdown()
    {
        InstanceShutdown(GlobalManager());
    }
    void NativeNetwork::Update(float deltaTime)
    {
        NetworkManager::GetInstance().Update(deltaTime);
    }
    ConnectionState NativeNetwork::GetConnectionState()
    {
        return NetworkManager::GetInstance().GetConnectionState();
    }
    ClientID NativeNetwork::GetLocalClientID()
    {
        return NetworkManager::GetInstance().GetLocalClientID();
    }
    std::string NativeNetwork::GetLastConnectionError()
    {
        return NetworkManager::GetInstance().GetLastConnectionError();
    }
    NetworkStats NativeNetwork::GetStats()
    {
        return NetworkManager::GetInstance().GetStats();
    }
    std::string NativeNetwork::Console_GetStatus()
    {
        return NetworkManager::GetInstance().Console_GetStatus();
    }

    void NativeNetwork::RegisterHandler(MessageType type, std::function<void(const NetworkMessage&)> handler)
    {
        NetworkManager::GetInstance().RegisterHandler(type, std::move(handler));
    }
    void NativeNetwork::UnregisterHandler(MessageType type)
    {
        NetworkManager::GetInstance().UnregisterHandler(type);
    }
    void NativeNetwork::SetTimeoutHandler(std::function<void(ClientID)> handler)
    {
        NetworkManager::GetInstance().SetTimeoutHandler(std::move(handler));
    }
    void NativeNetwork::Send(const NetworkMessage& message)
    {
        NetworkManager::GetInstance().SendMessage(message);
    }
    void NativeNetwork::SendToAll(const NetworkMessage& message)
    {
        NetworkManager::GetInstance().SendToAll(message);
    }
    void NativeNetwork::SetPredictionCorrectionCount(uint32_t count)
    {
        NetworkManager::GetInstance().SetPredictionCorrectionCount(count);
    }
    void NativeNetwork::RecordSnapshot(const HistorySnapshot& snapshot)
    {
        NetworkManager::GetInstance().GetLagCompensator().RecordSnapshot(snapshot);
    }
    float NativeNetwork::GetServerTime()
    {
        return NetworkManager::GetInstance().GetServerTime();
    }
    float NativeNetwork::GetEstimatedRTT()
    {
        return NetworkManager::GetInstance().GetEstimatedRTT();
    }
    NativeHit NativeNetwork::ValidateHit(float timestamp, float halfRTT, const XMFLOAT3& origin,
                                         const XMFLOAT3& direction)
    {
        const auto result = NetworkManager::GetInstance().ValidateHit(timestamp, halfRTT, origin, direction);
        return {result.hit, result.entityID};
    }


    NetworkManager& NativeNetwork::GlobalManager()
    {
        return NetworkManager::GetInstance();
    }

    bool NativeNetwork::InstanceInitialize(NetworkManager& net)
    {
        const bool wasInitialized = net.IsInitialized();
        const bool initialized = net.Initialize();
        if (initialized && !wasInitialized)
        {
            ClearBridgeEntities(net);
        }
        return initialized;
    }

    bool NativeNetwork::InstanceUseDefaultSecurityConfig(NetworkManager& net, NativeNetworkRole role)
    {
        switch (role)
        {
        case NativeNetworkRole::Server:
            return net.UseDefaultSecurityConfig(NetworkRole::Server);
        case NativeNetworkRole::Client:
            return net.UseDefaultSecurityConfig(NetworkRole::Client);
        default:
            return false;
        }
    }

    bool NativeNetwork::InstanceStartServer(NetworkManager& net, uint16_t port, int maxClients)
    {
        return net.StartServer(port, maxClients);
    }

    bool NativeNetwork::InstanceConnect(NetworkManager& net, const std::string& address, uint16_t port,
                                        const std::string& playerName)
    {
        return net.Connect(address, port, playerName);
    }

    void NativeNetwork::InstanceStopServer(NetworkManager& net)
    {
        const bool wasServer = net.GetRole() == NetworkRole::Server;
        net.StopServer();
        if (wasServer)
        {
            ClearBridgeEntities(net);
        }
    }

    void NativeNetwork::InstanceDisconnect(NetworkManager& net)
    {
        const bool wasConnected = net.GetConnectionState() != ConnectionState::Disconnected;
        net.Disconnect();
        if (wasConnected)
        {
            ClearBridgeEntities(net);
        }
    }

    void NativeNetwork::InstanceShutdown(NetworkManager& net)
    {
        net.Shutdown();
        ClearBridgeEntities(net);
    }

    void NativeNetwork::InstanceUpdate(NetworkManager& net, float deltaTime)
    {
        net.Update(deltaTime);
    }

    NativeNetworkRole NativeNetwork::InstanceGetRole(const NetworkManager& net)
    {
        switch (net.GetRole())
        {
        case NetworkRole::Server:
            return NativeNetworkRole::Server;
        case NetworkRole::Client:
            return NativeNetworkRole::Client;
        default:
            return NativeNetworkRole::None;
        }
    }

    ConnectionState NativeNetwork::InstanceGetConnectionState(const NetworkManager& net)
    {
        return net.GetConnectionState();
    }

    ClientID NativeNetwork::InstanceGetLocalClientID(const NetworkManager& net)
    {
        return net.GetLocalClientID();
    }

    std::string NativeNetwork::InstanceGetLastConnectionError(const NetworkManager& net)
    {
        return net.GetLastConnectionError();
    }

    NetworkStats NativeNetwork::InstanceGetStats(const NetworkManager& net)
    {
        return net.GetStats();
    }

    std::vector<NativeClientInfo> NativeNetwork::InstanceGetClients(const NetworkManager& net)
    {
        const auto clients = net.GetClients();
        std::vector<NativeClientInfo> result;
        result.reserve(clients.size());
        for (const auto& [id, client] : clients)
        {
            result.push_back({id, client.name, client.state, client.stats});
        }
        return result;
    }

    void NativeNetwork::InstanceKickClient(NetworkManager& net, ClientID client, const std::string& reason)
    {
        net.KickClient(client, reason);
    }

    bool NativeNetwork::InstanceIsClientLoopback(const NetworkManager& net, ClientID client)
    {
        return net.IsClientLoopback(client);
    }

    void NativeNetwork::InstanceRegisterHandler(NetworkManager& net, MessageType type,
                                                std::function<void(const NetworkMessage&)> handler)
    {
        net.RegisterHandler(type, std::move(handler));
    }

    void NativeNetwork::InstanceRegisterSensitiveHandler(NetworkManager& net, MessageType type,
                                                         std::function<void(const NetworkMessage&)> handler)
    {
        net.RegisterSensitiveHandler(type, std::move(handler));
    }

    void NativeNetwork::InstanceRegisterMessageSchema(NetworkManager& net, MessageType type,
                                                      const NativeMessageSchema& schema)
    {
        MessageSchema internalSchema{};
        internalSchema.minPayloadSize = schema.minPayloadSize;
        internalSchema.maxPayloadSize = schema.maxPayloadSize;
        internalSchema.requiresAuth = schema.requiresAuth;
        internalSchema.allowedFromClient = schema.allowedFromClient;
        internalSchema.allowedFromServer = schema.allowedFromServer;
        internalSchema.stringFieldOffset = schema.stringFieldOffset;
        net.GetPacketValidator().RegisterSchema(type, internalSchema);
    }

    void NativeNetwork::InstanceUnregisterHandler(NetworkManager& net, MessageType type)
    {
        net.UnregisterHandler(type);
    }

    void NativeNetwork::InstanceClearHandlers(NetworkManager& net)
    {
        net.ClearHandlers();
    }

    void NativeNetwork::InstanceSendMessage(NetworkManager& net, const NetworkMessage& message)
    {
        net.SendMessage(message);
    }

    void NativeNetwork::InstanceSendToAll(NetworkManager& net, const NetworkMessage& message)
    {
        net.SendToAll(message);
    }

    void NativeNetwork::InstanceBroadcastMessage(NetworkManager& net, const NetworkMessage& message)
    {
        net.BroadcastMessage(message);
    }

    void NativeNetwork::InstanceSendToClient(NetworkManager& net, ClientID client, const NetworkMessage& message)
    {
        net.SendToClient(client, message);
    }

    void NativeNetwork::InstanceSendToAllExcept(NetworkManager& net, ClientID excludeClient,
                                                const NetworkMessage& message)
    {
        net.SendToAllExcept(excludeClient, message);
    }

    uint32_t NativeNetwork::InstanceRegisterReplicatedEntity(NetworkManager& net, ClientID ownerID,
                                                             const std::string& entityType,
                                                             const XMFLOAT3& initialPosition)
    {
        ReplicatedEntity entity;
        entity.ownerID = ownerID;
        entity.entityType = entityType;
        entity.position = initialPosition;
        const uint32_t id = net.RegisterReplicatedEntity(entity);
        TrackBridgeEntity(net, id);
        return id;
    }

    void NativeNetwork::InstanceUnregisterReplicatedEntity(NetworkManager& net, uint32_t networkID)
    {
        net.UnregisterReplicatedEntity(networkID);
        auto& index = EntityIndex();
        std::lock_guard lock(index.mutex);
        if (auto found = index.ids.find(&net); found != index.ids.end())
        {
            found->second.erase(networkID);
            if (found->second.empty())
            {
                index.ids.erase(found);
            }
        }
    }

    void NativeNetwork::InstanceUpdateReplicatedEntity(NetworkManager& net, uint32_t networkID,
                                                       const XMFLOAT3* position, const XMFLOAT3* rotation,
                                                       const XMFLOAT3* velocity, const uint32_t* areaId)
    {
        ReplicatedEntityUpdate update;
        if (position)
        {
            update.position = *position;
        }
        if (rotation)
        {
            update.rotation = *rotation;
        }
        if (velocity)
        {
            update.velocity = *velocity;
        }
        if (areaId)
        {
            update.areaId = *areaId;
        }
        if (net.UpdateReplicatedEntity(networkID, update))
        {
            TrackBridgeEntity(net, networkID);
        }
    }

    std::vector<NativeReplicatedEntityInfo> NativeNetwork::InstanceGetReplicatedEntities(const NetworkManager& net)
    {
        std::vector<uint32_t> ids;
        {
            auto& index = EntityIndex();
            std::lock_guard lock(index.mutex);
            const auto found = index.ids.find(&net);
            if (found == index.ids.end())
            {
                return {};
            }
            ids.assign(found->second.begin(), found->second.end());
        }

        std::vector<NativeReplicatedEntityInfo> result;
        result.reserve(ids.size());
        for (uint32_t id : ids)
        {
            if (const auto entity = net.GetReplicatedEntitySnapshot(id))
            {
                result.push_back({entity->networkID, entity->ownerID, entity->entityType, entity->position,
                                  entity->rotation, entity->velocity, entity->areaId});
            }
        }
        return result;
    }

    NativeDiscoveryConfiguration NativeNetwork::GetDiscoveryConfiguration()
    {
        return InstanceGetDiscoveryConfiguration(GlobalManager());
    }

    NativeDiscoveryConfiguration NativeNetwork::InstanceGetDiscoveryConfiguration(const NetworkManager& net)
    {
        const auto config = net.GetDiscoveryConfiguration();
        return {config.allowAdvertisement, config.endpointPolicy};
    }

    NativeInstabilitySettings NativeNetwork::GetInstabilitySettings()
    {
        const auto settings = InstabilitySimulator::GetInstance().GetSettings();
        return {settings.latencyMs,      settings.jitterMs,         settings.packetLossPercent,
                settings.reorderPercent, settings.duplicatePercent, settings.reorderHoldMs,
                settings.seed,           settings.enabled};
    }

    WorldServer* NativeNetwork::CreateWorldServer()
    {
#ifdef ENABLE_NETWORKING
        return new WorldServer();
#else
        return nullptr;
#endif
    }

    void NativeNetwork::DestroyWorldServer(WorldServer* server)
    {
#ifdef ENABLE_NETWORKING
        delete server;
#else
        (void)server;
#endif
    }

    bool NativeNetwork::WorldServerStart(WorldServer* server, const NativeWorldServerConfig& config)
    {
#ifdef ENABLE_NETWORKING
        if (!server)
        {
            return false;
        }
        WorldServerConfig native;
        native.worldName = config.worldName;
        native.port = config.port;
        native.interServerPort = config.interServerPort;
        native.maxTotalClients = config.maxTotalClients;
        native.tickRate = config.tickRate;
        native.enableLoadBalancing = config.enableLoadBalancing;
        native.loadBalanceInterval = config.loadBalanceInterval;
        native.logFilePath = config.logFilePath;
        return server->Start(native);
#else
        (void)server;
        (void)config;
        return false;
#endif
    }

    void NativeNetwork::WorldServerStop(WorldServer* server)
    {
#ifdef ENABLE_NETWORKING
        if (server)
        {
            server->Stop();
        }
#else
        (void)server;
#endif
    }

    bool NativeNetwork::WorldServerIsRunning(const WorldServer* server)
    {
#ifdef ENABLE_NETWORKING
        return server && server->IsRunning();
#else
        (void)server;
        return false;
#endif
    }

    AreaID NativeNetwork::WorldServerRegisterAreaServer(WorldServer* server, const AreaServerConfig& config)
    {
#ifdef ENABLE_NETWORKING
        return server ? server->RegisterAreaServer(config) : INVALID_AREA;
#else
        (void)server;
        (void)config;
        return INVALID_AREA;
#endif
    }

    AreaID NativeNetwork::WorldServerHandlePlayerConnect(WorldServer* server, ClientID clientId,
                                                         const std::string& playerName, const XMFLOAT3& spawnPosition)
    {
#ifdef ENABLE_NETWORKING
        return server ? server->HandlePlayerConnect(clientId, playerName, spawnPosition) : INVALID_AREA;
#else
        (void)server;
        (void)clientId;
        (void)playerName;
        (void)spawnPosition;
        return INVALID_AREA;
#endif
    }

    bool NativeNetwork::WorldServerHandlePlayerConnectToArea(WorldServer* server, ClientID clientId,
                                                             const std::string& playerName, AreaID targetArea,
                                                             const XMFLOAT3& spawnPosition)
    {
#ifdef ENABLE_NETWORKING
        return server && server->HandlePlayerConnectToArea(clientId, playerName, spawnPosition, targetArea);
#else
        (void)server;
        (void)clientId;
        (void)playerName;
        (void)targetArea;
        (void)spawnPosition;
        return false;
#endif
    }

    void NativeNetwork::WorldServerHandlePlayerDisconnect(WorldServer* server, ClientID clientId)
    {
#ifdef ENABLE_NETWORKING
        if (server)
        {
            server->HandlePlayerDisconnect(clientId);
        }
#else
        (void)server;
        (void)clientId;
#endif
    }

    bool NativeNetwork::WorldServerTransferPlayer(WorldServer* server, ClientID clientId, AreaID targetAreaId)
    {
#ifdef ENABLE_NETWORKING
        return server && server->TransferPlayer(clientId, targetAreaId);
#else
        (void)server;
        (void)clientId;
        (void)targetAreaId;
        return false;
#endif
    }

    std::size_t NativeNetwork::WorldServerGetTotalPlayerCount(const WorldServer* server)
    {
#ifdef ENABLE_NETWORKING
        return server ? server->GetTotalPlayerCount() : 0;
#else
        (void)server;
        return 0;
#endif
    }

    AreaServer* NativeNetwork::CreateAreaServer()
    {
#ifdef ENABLE_NETWORKING
        return new AreaServer();
#else
        return nullptr;
#endif
    }

    void NativeNetwork::DestroyAreaServer(AreaServer* server)
    {
#ifdef ENABLE_NETWORKING
        delete server;
#else
        (void)server;
#endif
    }

    bool NativeNetwork::AreaServerStart(AreaServer* server, const AreaServerConfig& config)
    {
#ifdef ENABLE_NETWORKING
        return server && server->Start(config);
#else
        (void)server;
        (void)config;
        return false;
#endif
    }

    void NativeNetwork::AreaServerStop(AreaServer* server)
    {
#ifdef ENABLE_NETWORKING
        if (server)
        {
            server->Stop();
        }
#else
        (void)server;
#endif
    }

    bool NativeNetwork::AreaServerIsRunning(const AreaServer* server)
    {
#ifdef ENABLE_NETWORKING
        return server && server->IsRunning();
#else
        (void)server;
        return false;
#endif
    }

    void NativeNetwork::AreaServerSetSimulation(AreaServer* server, IAreaSimulation* simulation)
    {
#ifdef ENABLE_NETWORKING
        if (server)
        {
            server->SetSimulation(simulation);
        }
#else
        (void)server;
        (void)simulation;
#endif
    }

} // namespace Spark::Net
