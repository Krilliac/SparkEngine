/**
 * @file NativeNetwork.h
 * @brief Engine-linked access to the existing game-thread transport.
 *
 * StartServer and Connect initialize the manager and require its default
 * security configuration for the selected role before opening a session.
 * Callbacks are synchronous. Unregister them before unloading module code.
 */
#pragma once

#include <Spark/NetworkMessage.h>
#include <Spark/NetworkStats.h>
#include <Spark/AreaServerTypes.h>
#include <Spark/IAreaSimulation.h>
#include <Spark/NetworkBindPolicy.h>
#include <cstdint>
#include <optional>
#include <vector>
#include <functional>
#include <string>

namespace Spark::Net
{
    struct NativeHit
    {
        bool hit;
        uint32_t entityID;
    };

    class NetworkManager;
    class WorldServer;
    class AreaServer;

    enum class NativeNetworkRole
    {
        None,
        Server,
        Client
    };

    struct NativeClientInfo
    {
        ClientID id = INVALID_CLIENT;
        std::string name;
        ConnectionState state = ConnectionState::Disconnected;
        NetworkStats stats{};
    };

    struct NativeDiscoveryConfiguration
    {
        bool allowAdvertisement = false;
        NetworkEndpointPolicy endpointPolicy{};
    };

    struct NativeInstabilitySettings
    {
        float latencyMs = 0.0f;
        float jitterMs = 0.0f;
        float packetLossPercent = 0.0f;
        float reorderPercent = 0.0f;
        float duplicatePercent = 0.0f;
        float reorderHoldMs = 40.0f;
        uint64_t seed = 0;
        bool enabled = false;
    };

    struct NativeReplicatedEntityInfo
    {
        uint32_t networkID = 0;
        ClientID ownerID = INVALID_CLIENT;
        std::string entityType;
        XMFLOAT3 position{0.0f, 0.0f, 0.0f};
        XMFLOAT3 rotation{0.0f, 0.0f, 0.0f};
        XMFLOAT3 velocity{0.0f, 0.0f, 0.0f};
        uint32_t areaId = 0;
    };

    struct NativeWorldServerConfig
    {
        std::string worldName = "SparkWorld";
        uint16_t port = 27020;
        uint16_t interServerPort = 27021;
        int maxTotalClients = 1000;
        float tickRate = 10.0f;
        bool enableLoadBalancing = true;
        float loadBalanceInterval = 30.0f;
        std::string logFilePath = "world_server.log";
    };

    inline constexpr std::size_t NativeNoStringFields = static_cast<std::size_t>(-1);

    struct NativeMessageSchema
    {
        std::size_t minPayloadSize = 0;
        std::size_t maxPayloadSize = 4096;
        bool requiresAuth = false;
        bool allowedFromClient = true;
        bool allowedFromServer = true;
        std::size_t stringFieldOffset = NativeNoStringFields;
    };

    class NativeNetwork
    {
      public:
        static bool StartServer(uint16_t port, int maxClients);
        static bool Connect(const std::string& address, uint16_t port, const std::string& playerName);
        static void StopServer();
        static void Disconnect();
        static void Shutdown();
        static void Update(float deltaTime);
        static ConnectionState GetConnectionState();
        static ClientID GetLocalClientID();
        static std::string GetLastConnectionError();
        static NetworkStats GetStats();
        static std::string Console_GetStatus();
        static void RegisterHandler(MessageType type, std::function<void(const NetworkMessage&)> handler);
        static void UnregisterHandler(MessageType type);
        static void SetTimeoutHandler(std::function<void(ClientID)> handler);
        static void Send(const NetworkMessage& message);
        static void SendToAll(const NetworkMessage& message);
        static void SetPredictionCorrectionCount(uint32_t count);
        static void RecordSnapshot(const HistorySnapshot& snapshot);
        static float GetServerTime();
        static float GetEstimatedRTT();
        static NativeHit ValidateHit(float timestamp, float halfRTT, const XMFLOAT3& origin, const XMFLOAT3& direction);

        static NetworkManager& GlobalManager();
        static bool InstanceInitialize(NetworkManager& net);
        static bool InstanceUseDefaultSecurityConfig(NetworkManager& net, NativeNetworkRole role);
        static bool InstanceStartServer(NetworkManager& net, uint16_t port, int maxClients = 32);
        static bool InstanceConnect(NetworkManager& net, const std::string& address, uint16_t port,
                                    const std::string& playerName = "Player");
        static void InstanceStopServer(NetworkManager& net);
        static void InstanceDisconnect(NetworkManager& net);
        static void InstanceShutdown(NetworkManager& net);
        static void InstanceUpdate(NetworkManager& net, float deltaTime);
        static NativeNetworkRole InstanceGetRole(const NetworkManager& net);
        static ConnectionState InstanceGetConnectionState(const NetworkManager& net);
        static ClientID InstanceGetLocalClientID(const NetworkManager& net);
        static std::string InstanceGetLastConnectionError(const NetworkManager& net);
        static NetworkStats InstanceGetStats(const NetworkManager& net);
        static std::vector<NativeClientInfo> InstanceGetClients(const NetworkManager& net);
        static void InstanceKickClient(NetworkManager& net, ClientID client, const std::string& reason = "");
        static bool InstanceIsClientLoopback(const NetworkManager& net, ClientID client);
        static void InstanceRegisterHandler(NetworkManager& net, MessageType type,
                                            std::function<void(const NetworkMessage&)> handler);
        static void InstanceRegisterSensitiveHandler(NetworkManager& net, MessageType type,
                                                     std::function<void(const NetworkMessage&)> handler);
        static void InstanceRegisterMessageSchema(NetworkManager& net, MessageType type,
                                                  const NativeMessageSchema& schema);
        static void InstanceUnregisterHandler(NetworkManager& net, MessageType type);
        static void InstanceClearHandlers(NetworkManager& net);
        static void InstanceSendMessage(NetworkManager& net, const NetworkMessage& message);
        static void InstanceSendToClient(NetworkManager& net, ClientID client, const NetworkMessage& message);
        static void InstanceSendToAll(NetworkManager& net, const NetworkMessage& message);
        static void InstanceSendToAllExcept(NetworkManager& net, ClientID excludeClient, const NetworkMessage& message);
        static void InstanceBroadcastMessage(NetworkManager& net, const NetworkMessage& message);
        static uint32_t InstanceRegisterReplicatedEntity(NetworkManager& net, ClientID ownerID,
                                                         const std::string& entityType,
                                                         const XMFLOAT3& initialPosition = {0.0f, 0.0f, 0.0f});
        static void InstanceUnregisterReplicatedEntity(NetworkManager& net, uint32_t networkID);
        static void InstanceUpdateReplicatedEntity(NetworkManager& net, uint32_t networkID, const XMFLOAT3* position,
                                                   const XMFLOAT3* rotation, const XMFLOAT3* velocity,
                                                   const uint32_t* areaId = nullptr);
        /// Live snapshots for IDs registered or successfully updated via this bridge.
        static std::vector<NativeReplicatedEntityInfo> InstanceGetReplicatedEntities(const NetworkManager& net);
        static NativeDiscoveryConfiguration GetDiscoveryConfiguration();
        static NativeDiscoveryConfiguration InstanceGetDiscoveryConfiguration(const NetworkManager& net);
        static NativeInstabilitySettings GetInstabilitySettings();

        // WorldServer & AreaServer lifecycle bridges
        static WorldServer* CreateWorldServer();
        static void DestroyWorldServer(WorldServer* server);
        static bool WorldServerStart(WorldServer* server, const NativeWorldServerConfig& config);
        static void WorldServerStop(WorldServer* server);
        static bool WorldServerIsRunning(const WorldServer* server);
        static AreaID WorldServerRegisterAreaServer(WorldServer* server, const AreaServerConfig& config);
        static AreaID WorldServerHandlePlayerConnect(WorldServer* server, ClientID clientId,
                                                     const std::string& playerName, const XMFLOAT3& spawnPosition);
        static bool WorldServerHandlePlayerConnectToArea(WorldServer* server, ClientID clientId,
                                                         const std::string& playerName, AreaID targetArea,
                                                         const XMFLOAT3& spawnPosition);
        static void WorldServerHandlePlayerDisconnect(WorldServer* server, ClientID clientId);
        static bool WorldServerTransferPlayer(WorldServer* server, ClientID clientId, AreaID targetAreaId);
        static std::size_t WorldServerGetTotalPlayerCount(const WorldServer* server);

        static AreaServer* CreateAreaServer();
        static void DestroyAreaServer(AreaServer* server);
        static bool AreaServerStart(AreaServer* server, const AreaServerConfig& config);
        static void AreaServerStop(AreaServer* server);
        static bool AreaServerIsRunning(const AreaServer* server);
        static void AreaServerSetSimulation(AreaServer* server, IAreaSimulation* simulation);
    };
} // namespace Spark::Net
