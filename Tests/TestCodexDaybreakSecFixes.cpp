#include "TestFramework.h"
#ifdef SPARK_TEST_HAS_NETWORKING
#ifdef _WIN32
#include <winsock2.h>
#endif
#endif
#include "Engine/Networking/NetworkWireLimits.h"
#include "../GameModules/SparkGameMMO/Source/Chat/MMOChatSystem.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

TEST(CodexDaybreakSec_ReliableBudgetBoundaries)
{
    using namespace Spark::Net;
    EXPECT_TRUE(CanBufferReliableMessage(0, 0, 1));
    EXPECT_TRUE(CanBufferReliableMessage(MAX_UNACKED_RELIABLE_MESSAGES - 1, MAX_UNACKED_RELIABLE_BYTES - 1, 1));
    EXPECT_FALSE(CanBufferReliableMessage(MAX_UNACKED_RELIABLE_MESSAGES, 0, 0));
    EXPECT_FALSE(CanBufferReliableMessage(0, MAX_UNACKED_RELIABLE_BYTES, 1));
    EXPECT_FALSE(CanBufferReliableMessage(0, 0, MAX_UNACKED_RELIABLE_BYTES + 1));
}

TEST(CodexDaybreakSec_MMOChatSenderPolicy)
{
    MMO::MMOChatSystem chat;
    EXPECT_TRUE(chat.AllowsSender(7));
    chat.SetSenderAdmissionPolicy([](uint32_t id) { return id == 7; });
    EXPECT_TRUE(chat.AllowsSender(7));
    EXPECT_FALSE(chat.AllowsSender(8));
    chat.SetSenderAdmissionPolicy({});
    EXPECT_TRUE(chat.AllowsSender(8));
}

#ifdef SPARK_TEST_HAS_NETWORKING
#include "Engine/Networking/DedicatedServer.h"
#include "Engine/Networking/NetworkManager.h"

#include <unordered_map>

namespace
{
    class DaybreakChatRuntime final : public Spark::Net::INetworkRuntime
    {
      public:
        bool Initialize() override { return true; }
        bool StartServer(uint16_t, int, const Spark::Net::NetworkEndpointPolicy&, bool) override { return true; }
        void StopServer() override {}
        void Shutdown() override {}
        void Update(float) override {}
        void SendToClient(Spark::Net::ClientID, const Spark::Net::NetworkMessage&) override {}
        void SendToAll(const Spark::Net::NetworkMessage&) override {}
        void SendToAllExcept(Spark::Net::ClientID, const Spark::Net::NetworkMessage&) override { ++relays; }
        void RegisterHandler(Spark::Net::MessageType type, MessageHandler handler) override
        {
            handlers[static_cast<uint16_t>(type)] = std::move(handler);
        }
        void ClearHandlers() override { handlers.clear(); }
        std::unordered_map<Spark::Net::ClientID, Spark::Net::ClientInfo> GetClients() const override { return {}; }
        Spark::Net::NetworkStats GetStats() const override { return {}; }
        void KickClient(Spark::Net::ClientID, const std::string&) override {}

        int relays = 0;
        std::unordered_map<uint16_t, MessageHandler> handlers;
    };
} // namespace

TEST(CodexDaybreakSec_DedicatedServerChatAdmission)
{
    using namespace Spark::Net;
    DaybreakChatRuntime runtime;
    DedicatedServer server(runtime);
    ServerConfig config;
    config.enableLanBroadcast = false;
    config.enableLogging = false;
    config.mapRotation = {"arena"};
    config.endpointPolicy = NetworkEndpointPolicy::Loopback();
    int callbacks = 0;
    ServerCallbacks policy;
    policy.onAuthorizeChat = [](ClientID id) { return id == 7; };
    policy.onChatMessage = [&callbacks](const std::string&) { ++callbacks; };
    server.SetCallbacks(policy);
    ASSERT_TRUE(server.InitializeOnly(config));

    NetworkMessage chat;
    chat.type = MessageType::ChatMessage;
    chat.channel = ChannelType::Reliable;
    NetBuffer text;
    text.WriteString("hello");
    chat.payload = text.GetData();
    const auto handler = runtime.handlers.find(static_cast<uint16_t>(MessageType::ChatMessage));
    ASSERT_TRUE(handler != runtime.handlers.end());
    chat.senderID = 8;
    handler->second(chat);
    EXPECT_EQ(runtime.relays, 0);
    EXPECT_EQ(callbacks, 0);
    chat.senderID = 7;
    handler->second(chat);
    EXPECT_EQ(runtime.relays, 1);
    EXPECT_EQ(callbacks, 1);
    policy.onAuthorizeChat = {};
    server.SetCallbacks(policy);
    chat.senderID = 8;
    handler->second(chat);
    EXPECT_EQ(runtime.relays, 2);
    EXPECT_EQ(callbacks, 2);
    server.Stop();
}

TEST(CodexDaybreakSec_ReliableCountCeilingInNetworkManager)
{
    using namespace Spark::Net;
    auto& network = NetworkManager::GetInstance();
    network.Shutdown();
    ASSERT_TRUE(network.Initialize());
    NetworkMessage message;
    message.type = MessageType::UserDefined;
    message.channel = ChannelType::Reliable;
    for (std::size_t i = 0; i < MAX_UNACKED_RELIABLE_MESSAGES + 1; ++i)
        network.SendMessage(message);
    const auto stats = network.GetStats();
    EXPECT_EQ(stats.outgoingQueueDepth, MAX_UNACKED_RELIABLE_MESSAGES);
    EXPECT_TRUE(stats.packetsDropped >= 1);
    network.Shutdown();
}

TEST(CodexDaybreakSec_ReliableByteCeilingInNetworkManager)
{
    using namespace Spark::Net;
    auto& network = NetworkManager::GetInstance();
    network.Shutdown();
    ASSERT_TRUE(network.Initialize());
    NetworkMessage message;
    message.type = MessageType::UserDefined;
    message.channel = ChannelType::Reliable;
    message.payload.resize(MAX_NETWORK_MESSAGE_PAYLOAD_SIZE, 0x42);
    const std::size_t admitted = MAX_UNACKED_RELIABLE_BYTES / message.payload.size();
    for (std::size_t i = 0; i < admitted + 1; ++i)
        network.SendMessage(message);
    const auto stats = network.GetStats();
    EXPECT_EQ(stats.outgoingQueueDepth, admitted);
    EXPECT_TRUE(stats.packetsDropped >= 1);
    network.Shutdown();
}
#endif
