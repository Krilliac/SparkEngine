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
#include <functional>
#include <string>

namespace Spark::Net
{
    struct NativeHit
    {
        bool hit;
        uint32_t entityID;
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
    };
} // namespace Spark::Net
