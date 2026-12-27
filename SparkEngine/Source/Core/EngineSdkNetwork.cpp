/**
 * @file EngineSdkNetwork.cpp
 * @brief Native SDK binding to the game's existing NetworkManager.
 */
#include "Engine/Networking/NetworkManager.h"
#include <Spark/NativeNetwork.h>
#include <utility>

namespace Spark::Net
{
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
        NetworkManager::GetInstance().StopServer();
    }
    void NativeNetwork::Disconnect()
    {
        NetworkManager::GetInstance().Disconnect();
    }
    void NativeNetwork::Shutdown()
    {
        NetworkManager::GetInstance().Shutdown();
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
} // namespace Spark::Net
