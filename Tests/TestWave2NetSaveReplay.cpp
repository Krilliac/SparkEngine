/**
 * @file TestWave2NetSaveReplay.cpp
 * @brief Wave-2 regression tests for Networking, SaveSystem, and ReplaySystem hardening.
 *
 * Covers S1-CRIT-01..03, S1-HIGH-01..04, S1-HIGH-06, S1-HIGH-08..09, P0-3, P1-7.3..4,
 * and AU-MED-39..40 directly against the production headers and implementations.
 */

#ifdef ENABLE_NETWORKING
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#endif
#endif

#include "TestFramework.h"

#include "Engine/ECS/Components.h"
#include "Engine/Networking/DatablockRegistry.h"
#include "Engine/Networking/DeltaSnapshotManager.h"
#include "Engine/Networking/NetworkManager.h"
#include "Engine/Replay/ReplaySystem.h"
#include "Engine/SaveSystem/FreezeSystem.h"
#include "Engine/SaveSystem/SaveSystem.h"

#ifdef ENABLE_NETWORKING
#include "Engine/Networking/AreaHandoffDispatcher.h"
#include "Engine/Networking/DedicatedServer.h"
#include "Engine/Networking/UDPTransport.h"
#include "Fixtures/SecureTestPeer.h"
#endif

#ifdef SendMessage
#undef SendMessage
#endif

#include <atomic>
#include <chrono>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <future>
#include <limits>
#include <stdexcept>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace
{
    std::string MakeWave2TempDir(const char* tag)
    {
        const auto dir = std::filesystem::temp_directory_path() /
                         (std::string("spark_w2_net_save_replay_") + tag + "_" +
                          std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
        std::filesystem::create_directories(dir, ec);
        return dir.string();
    }

    struct DummyFreezable final : public Spark::IFreezable
    {
        int32_t value = 0;
        const char* GetFreezeTag() const override { return "Dummy"; }
        bool Freeze(Spark::FreezeBuffer& buffer) override { return buffer.Freeze(value); }
    };

#ifdef ENABLE_NETWORKING
    class Wave2MockRuntime final : public Spark::Net::INetworkRuntime
    {
      public:
        bool Initialize() override { return true; }
        bool StartServer(uint16_t, int, const Spark::Net::NetworkEndpointPolicy&, bool) override { return true; }
        void StopServer() override {}
        void Shutdown() override {}
        void Update(float) override {}
        void SendToClient(Spark::Net::ClientID, const Spark::Net::NetworkMessage&) override {}
        void SendToAll(const Spark::Net::NetworkMessage& msg) override { sentAll.push_back(msg); }
        void SendToAllExcept(Spark::Net::ClientID, const Spark::Net::NetworkMessage&) override {}
        void RegisterHandler(Spark::Net::MessageType type, MessageHandler handler) override
        {
            handlers[static_cast<uint16_t>(type)] = std::move(handler);
        }
        void ClearHandlers() override { handlers.clear(); }
        std::unordered_map<Spark::Net::ClientID, Spark::Net::ClientInfo> GetClients() const override { return clients; }
        Spark::Net::NetworkStats GetStats() const override { return stats; }
        void KickClient(Spark::Net::ClientID client, const std::string& reason) override
        {
            kicked.emplace_back(client, reason);
            clients.erase(client);
        }

        void Dispatch(const Spark::Net::NetworkMessage& msg)
        {
            const auto it = handlers.find(static_cast<uint16_t>(msg.type));
            if (it != handlers.end())
                it->second(msg);
        }

        Spark::Net::NetworkStats stats{};
        std::unordered_map<Spark::Net::ClientID, Spark::Net::ClientInfo> clients;
        std::unordered_map<uint16_t, MessageHandler> handlers;
        std::vector<Spark::Net::NetworkMessage> sentAll;
        std::vector<std::pair<Spark::Net::ClientID, std::string>> kicked;
    };

    class ReentrantHandoffParticipant final : public Spark::Net::IAreaHandoffParticipant
    {
      public:
        explicit ReentrantHandoffParticipant(Spark::Net::AreaHandoffDispatcher& dispatcher, bool throwOnCommit = false)
            : m_dispatcher(dispatcher), m_throwOnCommit(throwOnCommit)
        {
        }

        Spark::Net::HandoffResult Prepare(const Spark::Net::HandoffRequest&) override
        {
            // Calling IsReady() and SetParticipant() re-entrantly on the game thread
            // must never deadlock on m_mutex.
            observedReady = m_dispatcher.IsReady();
            m_dispatcher.SetParticipant(this);
            return Spark::Net::HandoffResult::Applied;
        }
        Spark::Net::HandoffResult Transfer(const Spark::Net::HandoffRequest&) override
        {
            return Spark::Net::HandoffResult::Applied;
        }
        Spark::Net::HandoffResult Commit(const Spark::Net::HandoffRequest&) override
        {
            if (m_throwOnCommit)
                throw std::runtime_error("simulated participant failure");
            return Spark::Net::HandoffResult::Applied;
        }
        Spark::Net::HandoffResult Acknowledge(const Spark::Net::HandoffRequest&) override
        {
            return Spark::Net::HandoffResult::Applied;
        }
        Spark::Net::HandoffResult Abort(const Spark::Net::HandoffRequest&) override
        {
            return Spark::Net::HandoffResult::Applied;
        }

        bool observedReady = false;

      private:
        Spark::Net::AreaHandoffDispatcher& m_dispatcher;
        bool m_throwOnCommit = false;
    };
#endif // ENABLE_NETWORKING
} // namespace

// ============================================================================
// 1. [S1-CRIT-01] DatablockRegistry fail-closed deserialization & state preservation
// ============================================================================

TEST(Wave2NetSaveReplay_DatablockRegistryRejectsMaliciousCountAndPreservesState)
{
    using namespace Spark::Net;
    auto& reg = DatablockRegistry::Get();
    reg.Clear();

    const DatablockID sentinelId = reg.Register("weapon.sentinel", {{"damage", 42.0f}, {"mag", int32_t(30)}});
    ASSERT_NE(sentinelId, INVALID_DATABLOCK);
    ASSERT_EQ(reg.Count(), size_t{1});

    // 4-byte payload claiming 0xFFFFFFFF datablocks must fail closed immediately
    // without wiping live entries or spinning 4.29B iterations.
    const std::vector<uint8_t> malicious = {0xFF, 0xFF, 0xFF, 0xFF};
    const auto start = std::chrono::steady_clock::now();
    const bool ok = reg.DeserializeAll(malicious);
    const auto elapsedMs =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();

    EXPECT_FALSE(ok);
    EXPECT_LT(elapsedMs, 5);
    EXPECT_EQ(reg.Count(), size_t{1});
    const Datablock* sentinel = reg.Find("weapon.sentinel");
    ASSERT_NE(sentinel, nullptr);
    EXPECT_NEAR(sentinel->GetFloat("damage"), 42.0f, 0.001f);
    EXPECT_EQ(sentinel->GetInt("mag"), 30);

    // Truncated valid payload must also fail closed and keep live state intact.
    auto valid = reg.SerializeAll();
    ASSERT_TRUE(valid.size() > size_t{8});
    std::vector<uint8_t> truncated(valid.begin(), valid.end() - 3);
    EXPECT_FALSE(reg.DeserializeAll(truncated));
    EXPECT_EQ(reg.Count(), size_t{1});

    // Unknown type tag must fail closed.
    std::vector<uint8_t> badTag = valid;
    // Construct a minimal 1-datablock payload with an invalid property type tag (0x7F).
    badTag.clear();
    // count = 1
    badTag.insert(badTag.end(), {1, 0, 0, 0});
    // id = 1
    badTag.insert(badTag.end(), {1, 0, 0, 0});
    // name = "x" (len=1)
    badTag.insert(badTag.end(), {1, 0, 'x'});
    // propCount = 1
    badTag.insert(badTag.end(), {1, 0});
    // key = "k" (len=1)
    badTag.insert(badTag.end(), {1, 0, 'k'});
    // invalid tag = 0x7F
    badTag.push_back(0x7F);
    EXPECT_FALSE(reg.DeserializeAll(badTag));
    EXPECT_EQ(reg.Count(), size_t{1});

    // Oversized string (> UINT16_MAX) is clamped by WriteString so serialization remains self-consistent.
    reg.Clear();
    const std::string huge(70000, 'A');
    reg.Register("huge.str", {{"blob", huge}});
    const auto encoded = reg.SerializeAll();
    reg.Clear();
    EXPECT_TRUE(reg.DeserializeAll(encoded));
    const Datablock* restored = reg.Find("huge.str");
    ASSERT_NE(restored, nullptr);
    EXPECT_EQ(restored->GetString("blob").size(), static_cast<size_t>(65535));

    reg.Clear();
}

// ============================================================================
// 2. [S1-CRIT-03] FreezeBuffer wrap-safe bounds & ThawAll checks
// ============================================================================

TEST(Wave2NetSaveReplay_FreezeBufferWrapSafeBoundsAndThawAll)
{
    // Wrap-around check: advance readPos to 4, then pass UINT64_MAX (or SIZE_MAX - 1)
    // to FreezeLegacy so m_readPos + savedSize would wrap modulo 2^64.
    Spark::FreezeBuffer writer(Spark::FreezeBuffer::Mode::Write);
    int32_t header = 1234;
    int32_t tail = 5678;
    ASSERT_TRUE(writer.Freeze(header));
    ASSERT_TRUE(writer.Freeze(tail));

    {
        Spark::FreezeBuffer reader(Spark::FreezeBuffer::Mode::Read, writer.GetData());
        int32_t readHeader = 0;
        ASSERT_TRUE(reader.Freeze(readHeader));
        EXPECT_EQ(readHeader, 1234);

        uint64_t dummy = 0;
        EXPECT_FALSE(reader.FreezeLegacy(dummy, (std::numeric_limits<size_t>::max)()));
        EXPECT_TRUE(reader.HasError());
    }

    {
        Spark::FreezeBuffer reader(Spark::FreezeBuffer::Mode::Read, writer.GetData());
        int32_t readHeader = 0;
        ASSERT_TRUE(reader.Freeze(readHeader));

        uint64_t dummy = 0;
        EXPECT_FALSE(reader.FreezeLegacy(dummy, (std::numeric_limits<size_t>::max)() - 1));
        EXPECT_TRUE(reader.HasError());
    }

    // Oversized tag length (> kMaxTagLength) and oversized string length (> kMaxStringLength) fail closed.
    {
        Spark::FreezeBuffer badTagWriter(Spark::FreezeBuffer::Mode::Write);
        uint32_t hugeLen = Spark::FreezeBuffer::kMaxTagLength + 1;
        badTagWriter.Freeze(hugeLen);
        Spark::FreezeBuffer reader(Spark::FreezeBuffer::Mode::Read, badTagWriter.GetData());
        EXPECT_FALSE(reader.FreezeTag("Small"));
        EXPECT_TRUE(reader.HasError());
    }
    {
        Spark::FreezeBuffer badStrWriter(Spark::FreezeBuffer::Mode::Write);
        uint32_t hugeLen = Spark::FreezeBuffer::kMaxStringLength + 1;
        badStrWriter.Freeze(hugeLen);
        Spark::FreezeBuffer reader(Spark::FreezeBuffer::Mode::Read, badStrWriter.GetData());
        std::string out;
        EXPECT_FALSE(reader.FreezeString(out));
        EXPECT_TRUE(reader.HasError());
    }

    // ThawAll must fail closed on empty/truncated buffers (even with 0 subsystems or version=0).
    auto& freeze = Spark::FreezeSystem::GetInstance();
    freeze.Shutdown();
    freeze.Initialize();
    freeze.SetSaveVersion(0);
    EXPECT_FALSE(freeze.ThawAll({}));
    EXPECT_FALSE(freeze.ThawAll({0x00, 0x00}));
    freeze.SetSaveVersion(1);

    DummyFreezable dummySub;
    dummySub.value = 99;
    freeze.RegisterSubsystem(&dummySub);
    const auto frozen = freeze.FreezeAll();
    dummySub.value = 0;
    EXPECT_TRUE(freeze.ThawAll(frozen));
    EXPECT_EQ(dummySub.value, 99);
    freeze.Shutdown();
}

// ============================================================================
// 3 & 4. [P0-3] & [S1-HIGH-03] DeltaSnapshotManager baseline integrity
// ============================================================================

TEST(Wave2NetSaveReplay_DeltaSnapshotPreservesSiblingEntityDeltas)
{
    using namespace Spark::Net;
    auto& dm = DeltaSnapshotManager::GetInstance();
    dm.Shutdown();

    constexpr uint32_t connId = 42;
    constexpr uint32_t entityA = 100;
    constexpr uint32_t entityB = 200;
    dm.RegisterConnection(connId);

    FieldSnapshot fieldA;
    fieldA.fieldIndex = 0;
    fieldA.serializedValue = {0x11, 0x22};
    FieldSnapshot fieldB;
    fieldB.fieldIndex = 0;
    fieldB.serializedValue = {0x33, 0x44};

    dm.RecordEntityState(entityA, {fieldA});
    dm.RecordEntityState(entityB, {fieldB});

    const auto pktA = dm.BuildDeltaPacket(connId, entityA); // seq 1
    const auto pktB = dm.BuildDeltaPacket(connId, entityB); // seq 2
    ASSERT_TRUE(pktA.size() >= sizeof(uint32_t) * 2);
    ASSERT_TRUE(pktB.size() >= sizeof(uint32_t) * 2);

    uint32_t seqA = 0;
    uint32_t seqB = 0;
    std::memcpy(&seqA, pktA.data() + sizeof(uint32_t), sizeof(seqA));
    std::memcpy(&seqB, pktB.data() + sizeof(uint32_t), sizeof(seqB));
    EXPECT_EQ(seqA, uint32_t{1});
    EXPECT_EQ(seqB, uint32_t{2});
    EXPECT_EQ(dm.GetPendingDeltaCount(connId), size_t{2});

    // ACKing Entity B (seq 2) must NOT erase Entity A's unmerged pending delta (seq 1).
    dm.AcknowledgeSequence(connId, seqB);
    EXPECT_EQ(dm.GetPendingDeltaCount(connId), size_t{1});
    EXPECT_TRUE(dm.BuildDeltaPacket(connId, entityB).empty());

    // Entity A's seq 1 must still be ackable and advance Entity A's baseline.
    dm.AcknowledgeSequence(connId, seqA);
    EXPECT_EQ(dm.GetPendingDeltaCount(connId), size_t{0});
    EXPECT_TRUE(dm.BuildDeltaPacket(connId, entityA).empty());

    dm.Shutdown();
}

TEST(Wave2NetSaveReplay_DeltaSnapshotRejectsStaleAckAndHandles256Fields)
{
    using namespace Spark::Net;
    auto& dm = DeltaSnapshotManager::GetInstance();
    dm.Shutdown();

    constexpr uint32_t connId = 43;
    constexpr uint32_t entityId = 300;
    dm.RegisterConnection(connId);

    // Build 256 fields to verify uint16_t fieldCount never wraps 256 -> 0.
    std::vector<FieldSnapshot> fields;
    fields.reserve(256);
    for (uint32_t i = 0; i < 256; ++i)
    {
        FieldSnapshot fs;
        fs.fieldIndex = static_cast<uint8_t>(i);
        fs.serializedValue = {static_cast<uint8_t>(i), static_cast<uint8_t>(i ^ 0x5Au)};
        fields.push_back(std::move(fs));
    }
    dm.RecordEntityState(entityId, fields);
    const auto pkt = dm.BuildDeltaPacket(connId, entityId);
    ASSERT_TRUE(pkt.size() >= sizeof(uint32_t) * 2 + sizeof(uint16_t));

    uint32_t seq1 = 0;
    uint16_t fieldCount = 0;
    std::memcpy(&seq1, pkt.data() + sizeof(uint32_t), sizeof(seq1));
    std::memcpy(&fieldCount, pkt.data() + sizeof(uint32_t) * 2, sizeof(fieldCount));
    EXPECT_EQ(fieldCount, uint16_t{256});

    // Verify rawBytes equality catches forced-hash collisions.
    dm.AcknowledgeSequence(connId, seq1);
    EXPECT_TRUE(dm.BuildDeltaPacket(connId, entityId).empty());

    // Force an explicit non-zero matching hash on both baseline and mutated state:
    FieldSnapshot baseColliding;
    baseColliding.fieldIndex = 0;
    baseColliding.serializedValue = {0x01, 0x02};
    baseColliding.valueHash = 0x12345678ULL;
    dm.RecordEntityState(entityId, {baseColliding});
    const auto basePkt = dm.BuildDeltaPacket(connId, entityId);
    ASSERT_TRUE(basePkt.size() >= sizeof(uint32_t) * 2);
    uint32_t baseSeq = 0;
    std::memcpy(&baseSeq, basePkt.data() + sizeof(uint32_t), sizeof(baseSeq));
    dm.AcknowledgeSequence(connId, baseSeq);
    EXPECT_TRUE(dm.BuildDeltaPacket(connId, entityId).empty());

    FieldSnapshot mutatedSameHash;
    mutatedSameHash.fieldIndex = 0;
    mutatedSameHash.serializedValue = {0x99, 0x88};
    mutatedSameHash.valueHash = 0x12345678ULL; // same hash, different bytes!
    dm.RecordEntityState(entityId, {mutatedSameHash});
    const auto diffPkt = dm.BuildDeltaPacket(connId, entityId);
    EXPECT_FALSE(diffPkt.empty());

    // Out-of-order / stale ACK must never regress the baseline.
    uint32_t newerSeq = 0;
    std::memcpy(&newerSeq, diffPkt.data() + sizeof(uint32_t), sizeof(newerSeq));
    dm.AcknowledgeSequence(connId, newerSeq);
    EXPECT_TRUE(dm.BuildDeltaPacket(connId, entityId).empty());
    dm.AcknowledgeSequence(connId, baseSeq); // stale ACK
    EXPECT_TRUE(dm.BuildDeltaPacket(connId, entityId).empty());

    dm.Shutdown();
}

// ============================================================================
// 5. [S1-HIGH-02] NetworkReplication framed property value skipping
// ============================================================================

TEST(Wave2NetSaveReplay_NetworkReplicationFramedPropertiesSkipUnknown)
{
    using namespace Spark::Net;
    auto& nm = NetworkManager::GetInstance();
    nm.Shutdown();
    ASSERT_TRUE(nm.Initialize());

    float srcHealth = 87.5f;
    std::string srcUnknownPayload = "server_only_extra_field_payload";
    int32_t srcAmmo = 24;

    ReplicatedEntity src;
    src.ownerID = 1;
    src.entityType = "Soldier";
    src.position = {10.0f, 20.0f, 30.0f};
    src.rotation = {0.0f, 90.0f, 0.0f};
    src.velocity = {1.0f, 0.0f, -2.0f};
    src.properties.push_back(
        {"health", ReplicatedProperty::Type::Float, [&](NetBuffer& b) { b.WriteFloat(srcHealth); }, nullptr, true});
    src.properties.push_back({"unknownExtra", ReplicatedProperty::Type::String,
                              [&](NetBuffer& b) { b.WriteString(srcUnknownPayload); }, nullptr, true});
    src.properties.push_back({"ammo", ReplicatedProperty::Type::Int,
                              [&](NetBuffer& b) { b.WriteUint32(static_cast<uint32_t>(srcAmmo)); }, nullptr, true});

    const uint32_t netID = nm.RegisterReplicatedEntity(src);
    NetBuffer serialized;
    nm.SerializeEntityState(netID, serialized);
    ASSERT_TRUE(serialized.GetSize() > size_t{0});

    // Recreate receiver with the same netID but WITHOUT "unknownExtra" registered.
    nm.UnregisterReplicatedEntity(netID);
    float dstHealth = 0.0f;
    int32_t dstAmmo = 0;
    ReplicatedEntity dst;
    dst.ownerID = 1;
    dst.entityType = "Soldier";
    dst.properties.push_back(
        {"health", ReplicatedProperty::Type::Float, nullptr, [&](NetBuffer& b) { dstHealth = b.ReadFloat(); }, false});
    dst.properties.push_back({"ammo", ReplicatedProperty::Type::Int, nullptr,
                              [&](NetBuffer& b) { dstAmmo = static_cast<int32_t>(b.ReadUint32()); }, false});
    const uint32_t dstID = nm.RegisterReplicatedEntity(dst);

    // Patch the first 4 bytes to target dstID and deserialize.
    std::vector<uint8_t> bytes = serialized.GetData();
    std::memcpy(bytes.data(), &dstID, sizeof(dstID));
    NetBuffer inKnown;
    inKnown.WriteBytes(bytes.data(), bytes.size());
    nm.DeserializeEntityState(inKnown);

    EXPECT_FALSE(inKnown.HasError());
    EXPECT_EQ(inKnown.RemainingBytes(), size_t{0});
    EXPECT_NEAR(dstHealth, 87.5f, 0.001f);
    EXPECT_EQ(dstAmmo, 24);

    // Unknown entity placeholder path with 3 framed properties must skip all value bytes cleanly.
    const uint32_t placeholderID = 987654u;
    std::memcpy(bytes.data(), &placeholderID, sizeof(placeholderID));
    NetBuffer inPlaceholder;
    inPlaceholder.WriteBytes(bytes.data(), bytes.size());
    nm.DeserializeEntityState(inPlaceholder);
    EXPECT_FALSE(inPlaceholder.HasError());
    EXPECT_EQ(inPlaceholder.RemainingBytes(), size_t{0});
    EXPECT_TRUE(nm.GetReplicatedEntitySnapshot(placeholderID).has_value());

    // Truncated framed property payload must NOT create a placeholder.
    const uint32_t badPlaceholderID = 987655u;
    std::memcpy(bytes.data(), &badPlaceholderID, sizeof(badPlaceholderID));
    bytes.resize(bytes.size() - 5);
    NetBuffer inTruncated;
    inTruncated.WriteBytes(bytes.data(), bytes.size());
    nm.DeserializeEntityState(inTruncated);
    EXPECT_FALSE(nm.GetReplicatedEntitySnapshot(badPlaceholderID).has_value());

    nm.Shutdown();
}

// ============================================================================
// 6 & 7. [S1-HIGH-06] AreaHandoffDispatcher & [S1-HIGH-09] UDPTransport
// ============================================================================

#ifdef ENABLE_NETWORKING
TEST(Wave2NetSaveReplay_AreaHandoffReentrantCallbackAndExceptionSafety)
{
    using namespace Spark::Net;
    AreaHandoffDispatcher dispatcher;
    ReentrantHandoffParticipant participant(dispatcher, /*throwOnCommit=*/true);
    dispatcher.SetParticipant(&participant);

    HandoffRequest req;
    req.sessionId = "w2-reentrant";
    req.epoch = 1;
    req.sourceArea = 1;
    req.targetArea = 2;

    // Re-entrant Prepare calling IsReady() and SetParticipant() must not deadlock.
    auto prepareFut = std::async(std::launch::async, [&] { return dispatcher.Submit(HandoffPhase::Prepare, req); });
    while (prepareFut.wait_for(std::chrono::milliseconds(1)) != std::future_status::ready)
    {
        dispatcher.Pump();
    }
    EXPECT_EQ(static_cast<int>(prepareFut.get()), static_cast<int>(HandoffResult::Applied));
    EXPECT_TRUE(participant.observedReady);

    // Throwing Commit callback must catch exception, wake submitter promptly, and return Unavailable.
    const auto t0 = std::chrono::steady_clock::now();
    auto commitFut = std::async(std::launch::async, [&] { return dispatcher.Submit(HandoffPhase::Commit, req); });
    while (commitFut.wait_for(std::chrono::milliseconds(1)) != std::future_status::ready)
    {
        dispatcher.Pump();
    }
    const auto elapsedMs =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    EXPECT_EQ(static_cast<int>(commitFut.get()), static_cast<int>(HandoffResult::Unavailable));
    EXPECT_LT(elapsedMs, 1500);

    dispatcher.Stop();
}

TEST(Wave2NetSaveReplay_UDPTransportWinsockAndBoundsGuards)
{
    using namespace Spark::Net;

#ifdef SPARK_PLATFORM_WINDOWS
    // Concurrent WinsockScope init/teardown must serialize safely without WSANOTINITIALISED races.
    std::atomic<int> okCount{0};
    std::vector<std::thread> threads;
    for (int i = 0; i < 4; ++i)
    {
        threads.emplace_back(
            [&]
            {
                WinsockScope scope;
                if (scope.Ok())
                    okCount.fetch_add(1, std::memory_order_relaxed);
            });
    }
    for (auto& t : threads)
        t.join();
    EXPECT_EQ(okCount.load(), 4);
#endif

    UDPTransport transport(NetworkEndpointPolicy::Loopback());
    ASSERT_TRUE(transport.Initialize(0));

    uint8_t byte = 0x42;
    std::string fromAddr;
    uint16_t fromPort = 0;

    EXPECT_FALSE(transport.Send(nullptr, 4, "127.0.0.1", 12345));
    EXPECT_FALSE(transport.Send(&byte, static_cast<size_t>(INT_MAX) + 1u, "127.0.0.1", 12345));
    EXPECT_EQ(transport.Receive(nullptr, 16, fromAddr, fromPort), -1);
    EXPECT_EQ(transport.Receive(&byte, static_cast<size_t>(INT_MAX) + 1u, fromAddr, fromPort), -1);

    transport.Shutdown();
}

// ============================================================================
// 8, 9 & 10. [S1-HIGH-04] & [AU-MED-40] DedicatedServer bans, tick rate & mutex safety
// ============================================================================

TEST(Wave2NetSaveReplay_DedicatedServerBanPersistsAcrossReconnectIdBump)
{
    using namespace Spark::Net;
    Wave2MockRuntime runtime;
    DedicatedServer server(runtime);

    ServerConfig config;
    config.enableLanBroadcast = false;
    config.enableLogging = false;
    config.mapRotation = {"arena"};
    config.endpointPolicy = NetworkEndpointPolicy::Loopback();

    int admittedCount = 0;
    ServerCallbacks cbs;
    cbs.onClientConnected = [&](ClientID, const std::string&) { ++admittedCount; };
    server.SetCallbacks(cbs);

    ASSERT_TRUE(server.InitializeOnly(config));

    // Admit initial client id=10 at IP 192.168.1.50.
    ClientInfo c10;
    c10.id = 10;
    c10.name = "Cheater";
    c10.address = "192.168.1.50";
    c10.state = ConnectionState::Connected;
    runtime.clients[10] = c10;

    NetworkMessage connect10;
    connect10.type = MessageType::Connect;
    connect10.senderID = 10;
    runtime.Dispatch(connect10);
    EXPECT_EQ(admittedCount, 1);

    // Ban id=10 -> captures IP and identity, then kicks.
    server.BanPlayer(10, "aimbot");
    ASSERT_EQ(runtime.kicked.size(), size_t{1});

    // Reconnect from same IP with a brand-new ClientID (id+1 = 11) and different display name.
    ClientInfo c11;
    c11.id = 11;
    c11.name = "AltAccount";
    c11.address = "192.168.1.50";
    c11.state = ConnectionState::Connected;
    runtime.clients[11] = c11;

    NetworkMessage connect11;
    connect11.type = MessageType::Connect;
    connect11.senderID = 11;
    runtime.Dispatch(connect11);
    EXPECT_EQ(admittedCount, 1); // Rejected!
    EXPECT_EQ(runtime.kicked.size(), size_t{2});
    EXPECT_EQ(runtime.kicked.back().first, ClientID{11});

    // Reconnect from a different IP with the banned identity "Cheater" is also rejected.
    ClientInfo c12;
    c12.id = 12;
    c12.name = "Cheater";
    c12.address = "192.168.1.99";
    c12.state = ConnectionState::Connected;
    runtime.clients[12] = c12;

    NetworkMessage connect12;
    connect12.type = MessageType::Connect;
    connect12.senderID = 12;
    runtime.Dispatch(connect12);
    EXPECT_EQ(admittedCount, 1); // Rejected!
    EXPECT_EQ(runtime.kicked.size(), size_t{3});

    // Positive control: unrelated peer is admitted cleanly.
    ClientInfo c13;
    c13.id = 13;
    c13.name = "FairPlayer";
    c13.address = "192.168.1.51";
    c13.state = ConnectionState::Connected;
    runtime.clients[13] = c13;

    NetworkMessage connect13;
    connect13.type = MessageType::Connect;
    connect13.senderID = 13;
    runtime.Dispatch(connect13);
    EXPECT_EQ(admittedCount, 2);

    server.Stop();
}

TEST(Wave2NetSaveReplay_DedicatedServerTickRateAndConcurrentStateSafety)
{
    using namespace Spark::Net;
    Wave2MockRuntime runtime;
    DedicatedServer server(runtime);

    // Non-positive or NaN tickRate must be rejected before startup.
    ServerConfig badConfig;
    badConfig.enableLanBroadcast = false;
    badConfig.enableLogging = false;
    badConfig.endpointPolicy = NetworkEndpointPolicy::Loopback();
    badConfig.tickRate = 0.0f;
    EXPECT_FALSE(server.InitializeOnly(badConfig));
    badConfig.tickRate = std::numeric_limits<float>::quiet_NaN();
    EXPECT_FALSE(server.InitializeOnly(badConfig));

    ServerConfig config;
    config.enableLanBroadcast = false;
    config.enableLogging = false;
    config.endpointPolicy = NetworkEndpointPolicy::Loopback();
    config.tickRate = 60.0f;
    config.mapRotation = {"map_alpha", "map_beta"};
    ASSERT_TRUE(server.InitializeOnly(config));
    server.StartMatch();

    // Tick at 60 Hz frame period: currentTickRate must reflect ~60 Hz (not 1000/workMs = 20000+ Hz).
    for (int i = 0; i < 10; ++i)
        server.Tick(1.0f / 60.0f);
    const float measuredRate = server.GetStats().currentTickRate;
    EXPECT_GT(measuredRate, 30.0f);
    EXPECT_LT(measuredRate, 120.0f);

    // Concurrent reads of match state / map / status while ticking and mutating maps.
    std::atomic<bool> stopReader{false};
    std::thread reader(
        [&]
        {
            while (!stopReader.load(std::memory_order_acquire))
            {
                const std::string map = server.GetCurrentMap();
                const bool active = server.IsMatchInProgress();
                const float rem = server.GetMatchTimeRemaining();
                const auto stats = server.GetStats();
                (void)map;
                (void)active;
                (void)rem;
                (void)stats;
            }
        });

    for (int i = 0; i < 20; ++i)
    {
        server.Tick(0.016f);
        if (i == 5)
            server.ChangeMap("map_beta");
        if (i == 10)
            (void)server.ExecuteRcon("map map_alpha");
        if (i == 15)
            server.EndMatch();
    }

    stopReader.store(true, std::memory_order_release);
    reader.join();
    EXPECT_FALSE(server.GetCurrentMap().empty());
    server.Stop();
}

// ============================================================================
// 11. [S1-CRIT-02] & [S1-HIGH-01] NetworkConnection pre-handshake DoS & reject safety
// ============================================================================

TEST(Wave2NetSaveReplay_NetworkConnectionRejectSafetyAndSecuringEviction)
{
    using namespace Spark::Net;
    using namespace SparkTestFixtures;

    InstallTestNetworkSecurity();
    auto& server = NetworkManager::GetInstance();
    server.Shutdown();
    ASSERT_TRUE(server.Initialize());
    ASSERT_TRUE(server.StartServer(0, /*maxClients=*/1, NetworkEndpointPolicy::Loopback()));

    // 1. Rejected Connect (wrong version) sends Unreliable ConnectRejected and leaves
    //    no poisoned PeerState or leaked slot.
    {
        SecureRawClient badClient;
        ASSERT_TRUE(badClient.Socket().IsReady());
        ClientHandshake hs;
        auto badHello = hs.Begin(static_cast<uint16_t>(NETWORK_PROTOCOL_VERSION + 1));
        ASSERT_TRUE(badHello.has_value());
        badClient.Socket().SendTo(server.GetBoundPort(), HandshakeFrame(BuildWire(MessageType::Connect, *badHello)));
        auto rejected = badClient.AwaitType(server, MessageType::ConnectRejected);
        ASSERT_TRUE(rejected.has_value());
        EXPECT_EQ(static_cast<int>(rejected->channel), static_cast<int>(ChannelType::Unreliable));
        EXPECT_TRUE(server.GetClientSlots().empty());
    }

    // 2. Attacker occupies the only Securing slot without sending ClientFinished.
    SecureRawClient staller;
    ASSERT_TRUE(staller.Socket().IsReady());
    ASSERT_TRUE(staller.Socket().SendTo(server.GetBoundPort(), staller.BeginConnect()));
    ASSERT_TRUE(staller.AwaitType(server, MessageType::ConnectAccepted).has_value());
    EXPECT_EQ(server.GetClientSlots().size(), size_t{1});
    EXPECT_TRUE(server.GetClients().empty());

    // 3. Legitimate client connects while Connected (0) < maxClients (1): server MUST evict
    //    the stale Securing slot instead of starving the legitimate player with ServerFull.
    SecureRawClient honest;
    ASSERT_TRUE(honest.Connect(server, "HonestPlayer"));
    EXPECT_EQ(server.GetClients().size(), size_t{1});

    // 4. Now that 1 real Connected player occupies maxClients=1, a new peer gets ServerFull.
    {
        SecureRawClient overflow;
        ASSERT_TRUE(overflow.Socket().IsReady());
        ASSERT_TRUE(overflow.Socket().SendTo(server.GetBoundPort(), overflow.BeginConnect()));
        auto rejected = overflow.AwaitType(server, MessageType::ConnectRejected);
        ASSERT_TRUE(rejected.has_value());
        NetBuffer rejectBuf;
        rejectBuf.WriteBytes(rejected->payload.data(), rejected->payload.size());
        (void)rejectBuf.ReadString();
        const auto reason = static_cast<ConnectRejectReason>(rejectBuf.ReadUint8());
        EXPECT_FALSE(rejectBuf.HasError());
        EXPECT_EQ(static_cast<int>(reason), static_cast<int>(ConnectRejectReason::ServerFull));
    }
    server.Shutdown();

    // 5. Securing handshake expires after kSecuringHandshakeTimeout (3s), not 10s.
    ASSERT_TRUE(server.Initialize());
    ASSERT_TRUE(server.StartServer(0, /*maxClients=*/2, NetworkEndpointPolicy::Loopback()));
    SecureRawClient ghost;
    ASSERT_TRUE(ghost.Socket().IsReady());
    ASSERT_TRUE(ghost.Socket().SendTo(server.GetBoundPort(), ghost.BeginConnect()));
    ASSERT_TRUE(ghost.AwaitType(server, MessageType::ConnectAccepted).has_value());
    ASSERT_EQ(server.GetClientSlots().size(), size_t{1});
    server.Update(NetworkManager::kSecuringHandshakeTimeout + 0.5f);
    EXPECT_TRUE(server.GetClientSlots().empty());

    server.Shutdown();
}
#endif // ENABLE_NETWORKING

// ============================================================================
// 12 & 13. [S1-HIGH-08] & [P1-7.4] ReplaySystem NaN guards, FindFrameIndex & interpolation
// ============================================================================

TEST(Wave2NetSaveReplay_ReplaySystemNaNGuardsAndActiveFrameLookup)
{
    Spark::ReplaySystem replay;
    EXPECT_FALSE(replay.GetCurrentFrameCopy().has_value());

    replay.SetRecordInterval(0.5f);
    replay.SetRecordInterval(std::numeric_limits<float>::quiet_NaN());
    replay.SetRecordInterval(0.0f);
    replay.SetRecordInterval(-2.0f);

    replay.StartRecording();
    Spark::ReplayEntityState e0;
    e0.entityId = 1;
    e0.position = {0.0f, 0.0f, 0.0f};
    Spark::ReplayEntityState e1;
    e1.entityId = 1;
    e1.position = {10.0f, 0.0f, 0.0f};
    Spark::ReplayEntityState e2;
    e2.entityId = 1;
    e2.position = {20.0f, 0.0f, 0.0f};

    replay.RecordFrame({e0}, 0.0f);
    replay.RecordFrame({e1}, 1.0f);
    replay.RecordFrame({e2}, 2.0f);
    replay.StopRecording();
    ASSERT_EQ(replay.GetFrameCount(), size_t{3});

    // SeekTo(0.4f) must select active frame <= 0.4f (frame 0 at t=0.0f), NOT future frame 1.
    replay.SeekTo(0.4f);
    const auto activeCopy = replay.GetCurrentFrameCopy();
    ASSERT_TRUE(activeCopy.has_value());
    EXPECT_EQ(activeCopy->frameNumber, uint32_t{0});
    EXPECT_NEAR(activeCopy->timestamp, 0.0f, 0.001f);

    // Non-finite inputs must be rejected without poisoning playback time or speed.
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    replay.SeekTo(nan);
    replay.SeekTo(inf);
    EXPECT_TRUE(std::isfinite(replay.GetPlaybackTime()));
    EXPECT_NEAR(replay.GetPlaybackTime(), 0.4f, 0.001f);

    replay.SetPlaybackSpeed(1.5f);
    replay.SetPlaybackSpeed(nan);
    replay.SetPlaybackSpeed(inf);
    EXPECT_NEAR(replay.GetPlaybackSpeed(), 1.5f, 0.001f);

    replay.StartKillCam(nan, 1);
    EXPECT_FALSE(replay.IsKillCamActive());
    EXPECT_NEAR(replay.GetPlaybackTime(), 0.4f, 0.001f);
}

TEST(Wave2NetSaveReplay_ReplaySystemInterpolatesMidpointLerpAndSlerp)
{
    Spark::ReplaySystem replay;
    replay.SetRecordInterval(0.1f);
    replay.StartRecording();

    constexpr float kHalfAngle = 0.78539816339f; // pi/4 => 90 deg around Y
    Spark::ReplayEntityState a;
    a.entityId = 7;
    a.position = {0.0f, 0.0f, 0.0f};
    a.velocity = {2.0f, 0.0f, 0.0f};
    a.rotation = {0.0f, 0.0f, 0.0f, 1.0f};
    a.health = 100.0f;

    // Negate target quaternion (-q represents the same 90 deg Y rotation) to verify shortest-arc Slerp.
    Spark::ReplayEntityState b;
    b.entityId = 7;
    b.position = {10.0f, 4.0f, -6.0f};
    b.velocity = {6.0f, 4.0f, 0.0f};
    b.rotation = {0.0f, -std::sin(kHalfAngle), 0.0f, -std::cos(kHalfAngle)};
    b.health = 50.0f;

    replay.RecordFrame({a}, 0.0f);
    replay.RecordFrame({b}, 1.0f);
    replay.StopRecording();

    EXPECT_FALSE(replay.SampleInterpolatedFrame(std::numeric_limits<float>::quiet_NaN()).has_value());

    const auto mid = replay.SampleInterpolatedFrame(0.5f);
    ASSERT_TRUE(mid.has_value());
    ASSERT_EQ(mid->entities.size(), size_t{1});

    const auto& ent = mid->entities[0];
    EXPECT_NEAR(ent.position.x, 5.0f, 0.01f);
    EXPECT_NEAR(ent.position.y, 2.0f, 0.01f);
    EXPECT_NEAR(ent.position.z, -3.0f, 0.01f);
    EXPECT_NEAR(ent.velocity.x, 4.0f, 0.01f);
    EXPECT_NEAR(ent.velocity.y, 2.0f, 0.01f);
    EXPECT_NEAR(ent.health, 75.0f, 0.01f);

    // Midpoint of 0 deg -> 90 deg around Y via shortest arc is 45 deg (half-angle = 22.5 deg).
    const float expectedW = std::cos(kHalfAngle * 0.5f);
    const float expectedY = std::sin(kHalfAngle * 0.5f);
    const float quatLen = std::sqrt(ent.rotation.x * ent.rotation.x + ent.rotation.y * ent.rotation.y +
                                    ent.rotation.z * ent.rotation.z + ent.rotation.w * ent.rotation.w);
    EXPECT_NEAR(quatLen, 1.0f, 0.001f);
    EXPECT_NEAR(std::abs(ent.rotation.w), expectedW, 0.01f);
    EXPECT_NEAR(std::abs(ent.rotation.y), expectedY, 0.01f);
}

// ============================================================================
// 14. [P1-7.3] SaveSystem deterministic sorted + escaped TagComponent round-trip
// ============================================================================

TEST(Wave2NetSaveReplay_SaveSystemDeterministicEscapedTagsRoundTrip)
{
    const std::string dir = MakeWave2TempDir("tags");
    auto& saveSys = Spark::SaveSystem::GetInstance();
    ASSERT_TRUE(saveSys.Initialize(dir));

    // Invalid slot names must never probe ".bak" in the working directory.
    EXPECT_FALSE(saveSys.SaveExists("../escape"));
    EXPECT_FALSE(saveSys.SaveExists(""));

    World worldA;
    const EntityID entA = worldA.CreateEntity("tagged");
    auto& tagsA = worldA.AddComponent<TagComponent>(entA);
    tagsA.AddTag("z,comma");
    tagsA.AddTag("a\\slash");
    tagsA.AddTag("mid");
    tagsA.AddTag("combo\\,both");

    World worldB;
    const EntityID entB = worldB.CreateEntity("tagged");
    auto& tagsB = worldB.AddComponent<TagComponent>(entB);
    tagsB.AddTag("combo\\,both");
    tagsB.AddTag("mid");
    tagsB.AddTag("a\\slash");
    tagsB.AddTag("z,comma");

    Spark::SaveMetadata meta;
    meta.saveName = "TagDeterminism";
    const auto dataA = saveSys.SerializeWorld(worldA, meta);
    const auto dataB = saveSys.SerializeWorld(worldB, meta);

    ASSERT_EQ(dataA.entities.size(), size_t{1});
    ASSERT_EQ(dataB.entities.size(), size_t{1});
    std::string serializedTagsA;
    std::string serializedTagsB;
    for (const auto& comp : dataA.entities[0].components)
        if (comp.typeName == "TagComponent")
            serializedTagsA = comp.properties.at("tags");
    for (const auto& comp : dataB.entities[0].components)
        if (comp.typeName == "TagComponent")
            serializedTagsB = comp.properties.at("tags");
    EXPECT_FALSE(serializedTagsA.empty());
    EXPECT_EQ(serializedTagsA, serializedTagsB);

    ASSERT_TRUE(saveSys.Save("tag_slot", worldA, meta));

    World loaded;
    ASSERT_TRUE(saveSys.Load("tag_slot", loaded));
    EntityID loadedEntity = entt::null;
    size_t taggedCount = 0;
    for (EntityID e : loaded.GetEntitiesWith<TagComponent>())
    {
        loadedEntity = e;
        ++taggedCount;
    }
    ASSERT_EQ(taggedCount, size_t{1});
    const auto* loadedTags = loaded.GetComponent<TagComponent>(loadedEntity);
    ASSERT_NE(loadedTags, nullptr);
    EXPECT_EQ(loadedTags->tags.size(), size_t{4});
    EXPECT_TRUE(loadedTags->HasTag("z,comma"));
    EXPECT_TRUE(loadedTags->HasTag("a\\slash"));
    EXPECT_TRUE(loadedTags->HasTag("mid"));
    EXPECT_TRUE(loadedTags->HasTag("combo\\,both"));

    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

// ============================================================================
// 15. [AU-CRIT-08] ReplaySystem atomic SaveToFile / LoadFromFile round-trip
// ============================================================================

TEST(Wave2NetSaveReplay_ReplaySystemAtomicSaveAndLoadRoundTrip)
{
    const std::string dir = MakeWave2TempDir("replay_io");
    const std::string replayPath = (std::filesystem::path(dir) / "match.replay").string();

    Spark::ReplaySystem writer;
    writer.SetMetadata("Arena01", "Deathmatch");
    writer.SetRecordInterval(0.1f);
    writer.StartRecording();

    Spark::ReplayEntityState aliveEnt;
    aliveEnt.entityId = 1;
    aliveEnt.position = {1.0f, 2.0f, 3.0f};
    aliveEnt.rotation = {0.0f, 0.0f, 0.0f, 1.0f};
    aliveEnt.health = 100.0f;
    aliveEnt.flags = Spark::ReplayFlags::Alive;

    Spark::ReplayEntityState deadEnt = aliveEnt;
    deadEnt.health = 0.0f;
    deadEnt.flags = 0u; // Alive cleared when dead

    writer.RecordFrame({aliveEnt}, 0.0f);
    writer.RecordFrame({deadEnt}, 0.5f);
    writer.StopRecording();

    ASSERT_TRUE(writer.SaveToFile(replayPath));

    Spark::ReplaySystem reader;
    ASSERT_TRUE(reader.LoadFromFile(replayPath));
    EXPECT_EQ(reader.GetFrameCount(), size_t{2});
    reader.SeekTo(0.5f);
    const auto copy = reader.GetCurrentFrameCopy();
    ASSERT_TRUE(copy.has_value());
    ASSERT_EQ(copy->entities.size(), size_t{1});
    EXPECT_EQ(copy->entities[0].flags & Spark::ReplayFlags::Alive, uint32_t{0});

    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}
