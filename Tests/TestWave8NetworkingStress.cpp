// Deterministic in-memory tests of the production transport. No socket polling or sleeps.
#include "TestFramework.h"
#include "TestWarnings.h"
#include "Engine/Networking/NetworkManager.h"
#include "Engine/Networking/ConnectionScopeFilter.h"
#include "Engine/Networking/DeltaSnapshotManager.h"
#include "Engine/Networking/InstabilitySimulator.h"
#include "Engine/Networking/SecureHandshake.h"
#include "Engine/Networking/SubTickInput.h"
#include "Utils/ScopeGuard.h"
#ifdef ENABLE_NETWORKING
#include "Engine/Networking/AreaServer.h"
#include "Engine/Networking/WorldServer.h"
#endif

#include <array>
#include <limits>

namespace Spark::Net
{
    // The manager owns no worker thread. Tests inject after ingress and use Update
    // for actual ordered dispatch, or inspect outgoing ACKs before the socket flush.
    struct Wave8NetworkingAccess
    {
        static auto& Peer(NetworkManager& nm, ClientID id = 0) { return nm.GetPeerState(id); }
        static auto& Delta(uint32_t id) { return DeltaSnapshotManager::GetInstance().m_connections.at(id); }
        static size_t Connections() { return DeltaSnapshotManager::GetInstance().m_connections.size(); }
        static auto& Sends(NetworkManager& nm) { return nm.m_outgoingQueue; }
        static void Inject(NetworkManager& nm, NetworkMessage msg) { nm.m_incomingQueue.push_back(std::move(msg)); }
        static void Emit(NetworkManager& nm) { nm.SendAckPacket(); }
        static void Ack(NetworkManager& nm, const NetworkMessage& msg) { nm.HandleAck(msg); }
        static bool Receive(NetworkManager& nm, const NetworkMessage& msg)
        {
            return nm.AcceptReliableMessage(nm.GetIncomingPeerKey(msg), msg);
        }
        static bool Apply(NetworkManager& nm, NetBuffer& buf) { return nm.TryDeserializeEntityState(buf, true); }

        static auto RestoreConfig(NetworkManager& nm)
        {
#ifdef ENABLE_NETWORKING
            const auto address = nm.m_serverAddress;
#endif
            return Spark::MakeScopeExit(
                [&nm, policy = nm.m_endpointPolicy, limit = nm.m_maxClients,
#ifdef ENABLE_NETWORKING
                 address,
#endif
                 config = nm.GetSecurityConfig()]
                {
                    nm.Shutdown();
                    nm.m_endpointPolicy = policy;
                    nm.m_maxClients = limit;
#ifdef ENABLE_NETWORKING
                    nm.m_serverAddress = address;
#endif
                    nm.SetSecurityConfig(config);
                    InstabilitySimulator::GetInstance().Shutdown();
                });
        }

        static void Server(NetworkManager& nm)
        {
            nm.m_role = NetworkRole::Server;
            nm.m_connectionState = ConnectionState::Connected;
            nm.m_endpointPolicy = NetworkEndpointPolicy::Loopback();
            nm.m_maxClients = 32;
        }

        static bool Admit(NetworkManager& nm, ClientID id)
        {
            auto& slot = nm.m_clients[id];
            slot.id = id;
            slot.state = ConnectionState::Securing;
            NetworkMessage finished;
            finished.type = MessageType::ClientFinished;
            finished.payload = {1, 0, 'A'};
            return nm.PromoteSecuringClient(id, finished);
        }

        static void QueueSync(NetworkManager& nm, ClientID id)
        {
            nm.m_pendingFullSyncs.push_back(id);
            InstabilitySimulator::GetInstance().QueuePacket({42}, 5000.0f, false, 1, nm.m_lifecycleEpoch, id);
        }

        static bool Empty(NetworkManager& nm)
        {
#ifdef ENABLE_NETWORKING
            if (!nm.m_clientAddresses.empty())
            {
                return false;
            }
#endif
            return nm.m_clients.empty() && nm.m_peers.empty() && nm.m_secureChannels.empty() &&
                   nm.m_pendingAccepts.empty() && nm.m_pendingFullSyncs.empty() && nm.m_incomingQueue.empty() &&
                   nm.m_outgoingQueue.empty() && !nm.m_clientHandshake;
        }

        static void SendInputsAcrossWrap(NetworkManager& nm)
        {
            nm.m_role = NetworkRole::Client;
            nm.m_connectionState = ConnectionState::Connected;
#ifdef ENABLE_NETWORKING
            nm.m_serverAddress.sin_family = AF_INET;
            nm.m_serverAddress.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
#endif
            nm.m_endpointPolicy = NetworkEndpointPolicy::Loopback();
            nm.m_inputSequence = 0xFFFFFFFCu;
            for (unsigned i = 0; i < 10; ++i)
            {
                nm.SendClientInput({});
            }
        }

        static auto& Limiter(NetworkManager& nm) { return nm.m_connectLimiter; }
#ifdef ENABLE_NETWORKING
        static auto Encode(NetworkManager& nm, const NetworkMessage& msg) { return nm.SerializeMessage(msg); }
        static bool Decode(NetworkManager& nm, const std::vector<uint8_t>& data)
        {
            NetworkMessage msg;
            return nm.DeserializeMessage(data.data(), data.size(), msg);
        }
        static ClientID Hello(NetworkManager& nm, const NetworkMessage& hello, uint16_t port)
        {
            sockaddr_in endpoint{};
            endpoint.sin_family = AF_INET;
            endpoint.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            endpoint.sin_port = htons(port);
            return nm.HandleConnect(hello, endpoint);
        }
        // Exercise both directions of the actual handshake before promoting the
        // session that must survive the pending-slot pressure.
        static bool Finish(NetworkManager& nm, ClientID id, ClientHandshake& client, const ServerPublicKey& key)
        {
            const auto bytes = std::span(nm.m_pendingAccepts.at(id).accept.payload);
            auto channel =
                client.Finish(bytes.first(CONNECT_ACCEPT_PREFIX_SIZE), bytes.subspan(CONNECT_ACCEPT_PREFIX_SIZE), key);
            if (!channel)
            {
                return false;
            }
            NetworkMessage finished;
            finished.type = MessageType::ClientFinished;
            finished.channel = ChannelType::Reliable;
            finished.sequence = 1;
            finished.payload = {1, 0, 'A'};
            std::vector<uint8_t> sealed;
            std::vector<uint8_t> opened;
            constexpr std::array<uint8_t, 1> aad{NETWORK_FRAME_SEALED};
            return (*channel)->Seal(Encode(nm, finished), sealed, aad) &&
                   nm.m_secureChannels.at(id).channel->Open(sealed, opened, aad) == OpenResult::Ok &&
                   nm.DeserializeMessage(opened.data(), opened.size(), finished) &&
                   nm.PromoteSecuringClient(id, finished);
        }

        static size_t Pending(NetworkManager& nm) { return nm.m_pendingAccepts.size(); }

        static void BindAddress(NetworkManager& nm, ClientID id, uint16_t port)
        {
            sockaddr_in addr{};
            addr.sin_family = AF_INET;
            addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            addr.sin_port = htons(port);
            nm.m_clientAddresses[id] = addr;
        }

        static void ConfigureClientLoopback(NetworkManager& nm, uint16_t port)
        {
            nm.m_role = NetworkRole::Client;
            nm.m_connectionState = ConnectionState::Connected;
            nm.m_endpointPolicy = NetworkEndpointPolicy::Loopback();
            nm.m_serverAddress.sin_family = AF_INET;
            nm.m_serverAddress.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            nm.m_serverAddress.sin_port = htons(port);
        }

        static void QueueUnackedReliable(NetworkManager& nm, ClientID peerKey, SequenceNumber seq)
        {
            NetworkMessage msg;
            msg.type = MessageType::UserDefined;
            msg.channel = ChannelType::ReliableOrdered;
            msg.sequence = seq;
            msg.orderedSequence = 1;
            msg.timestamp = nm.m_serverTime;
            msg.ownerLifecycleEpoch = nm.m_lifecycleEpoch;
            msg.payload = {0x5Au};
            auto& peer = nm.m_peers[peerKey];
            peer.unacknowledgedMessages[seq] = std::move(msg);
            peer.reliableOriginalSendTime[seq] = nm.m_serverTime;
        }

        static int StepRetransmissionsUntilExhausted(NetworkManager& nm)
        {
            int steps = 0;
            const int limit = nm.m_maxReliableRetries + 1;
            for (int i = 0; i < limit; ++i)
            {
                nm.m_serverTime += nm.m_reliableRetransmitInterval * 9.0f;
                nm.HandleRetransmissions();
                ++steps;
            }
            return steps;
        }
#endif
    };
} // namespace Spark::Net

namespace
{
    using namespace Spark::Net;
    using Access = Wave8NetworkingAccess;

    auto Fresh(NetworkManager& nm)
    {
        nm.Shutdown();
        InstabilitySimulator::GetInstance().Shutdown();
        auto cleanup = Access::RestoreConfig(nm);
        ASSERT_TRUE(nm.Initialize());
        return cleanup;
    }

    NetworkMessage Ordered(uint32_t sequence, uint32_t position, ClientID sender = 1)
    {
        NetworkMessage msg;
        msg.senderID = sender;
        msg.channel = ChannelType::ReliableOrdered;
        msg.type = MessageType::UserDefined;
        msg.sequence = sequence;
        msg.orderedSequence = position;
        msg.payload = {static_cast<uint8_t>(position)};
        return msg;
    }

    NetBuffer Entity(uint16_t count)
    {
        NetBuffer buf;
        buf.WriteUint32(71);
        buf.WriteVector3({1, 2, 3});
        buf.WriteVector3({});
        buf.WriteVector3({});
        buf.WriteUint16(count);
        return buf;
    }

    NetworkMessage TakeAck(NetworkManager& nm)
    {
        auto& queue = Access::Sends(nm);
        ASSERT_FALSE(queue.empty());
        NetworkMessage ack = std::move(queue.front());
        queue.pop();
        ASSERT_TRUE(ack.type == MessageType::Ack);
        ASSERT_EQ(ack.payload.size(), size_t{8});
        return ack;
    }

    constexpr std::array<uint32_t, 9> wrapped{0xFFFFFFFCu, 0xFFFFFFFDu, 0xFFFFFFFEu, 0xFFFFFFFFu, 1, 2, 3, 4, 5};
} // namespace

TEST(Wave8NetworkingStress_Serial16WrapAndHalfRange)
{
    uint16_t previous = 0xFFFC;
    for (unsigned i = 1; i <= 9; ++i)
    {
        const auto current = static_cast<uint16_t>(0xFFFCu + i);
        EXPECT_TRUE(SeqGreaterThan16(current, previous));
        EXPECT_FALSE(SeqGreaterThan16(previous, current));
        previous = current;
    }
    EXPECT_FALSE(SeqGreaterThan16(0, 0x8000));
    EXPECT_FALSE(SeqGreaterThan16(0x8000, 0));
    EXPECT_FALSE(SeqGreaterThan16(1, 1));
}

TEST(Wave8NetworkingStress_Serial32WrapAndHalfRange)
{
    for (uint32_t i = 0xFFFFFFFCu; i != 5; ++i)
    {
        EXPECT_TRUE(SeqGreaterThan32(i + 1, i));
        EXPECT_FALSE(SeqGreaterThan32(i, i + 1));
    }
    EXPECT_FALSE(SeqGreaterThan32(0, 0x80000000u));
    EXPECT_FALSE(SeqGreaterThan32(0x80000000u, 0));
    EXPECT_FALSE(SeqGreaterThan32(1, 1));
}

TEST(Wave8NetworkingStress_ClientInputWireSequenceIncludesZero)
{
    auto& nm = NetworkManager::GetInstance();
    const auto cleanup = Fresh(nm);
    Access::SendInputsAcrossWrap(nm);
    auto& queue = Access::Sends(nm);
    ASSERT_EQ(queue.size(), size_t{10});
    for (uint32_t seq = 0xFFFFFFFCu; seq != 6; ++seq)
    {
        const auto& msg = queue.front();
        NetBuffer buf;
        buf.WriteBytes(msg.payload.data(), msg.payload.size());
        EXPECT_EQ(buf.ReadUint32(), seq);
        EXPECT_FALSE(buf.HasError());
        queue.pop();
    }
    nm.Disconnect();
    EXPECT_TRUE(Access::Empty(nm));
}

TEST(Wave8NetworkingStress_SubTickTieBreakAndAutoSequenceWrap)
{
    SubTickInputBuffer inputs;
    for (uint32_t seq : {0xFFFFFFFFu, 0xFFFFFFFEu, 0u, 2u})
    {
        SubTickInputSample sample{};
        sample.sequenceNumber = seq;
        sample.tickFraction = 0.5f;
        inputs.RecordInput(sample);
    }
    std::vector<uint32_t> order;
    inputs.ProcessInputsForTick(0, 0.1f, [&](const auto& s, float) { order.push_back(s.sequenceNumber); });
    EXPECT_TRUE((order == std::vector<uint32_t>{0xFFFFFFFEu, 0xFFFFFFFFu, 1, 2}));
}

TEST(Wave8NetworkingStress_DeltaBaselineSurvivesLatePreWrapAck)
{
    auto& delta = DeltaSnapshotManager::GetInstance();
    const auto cleanup = Spark::MakeScopeExit([&] { delta.Shutdown(); });
    delta.RegisterConnection(31);
    Access::Delta(31).nextSequence = wrapped.front();
    for (auto seq : wrapped)
    {
        delta.RecordEntityState(19, {{0, {static_cast<uint8_t>(seq)}}});
        ASSERT_FALSE(delta.BuildDeltaPacket(31, 19).empty());
        if (seq != UINT32_MAX)
        {
            delta.AcknowledgeSequence(31, seq);
            EXPECT_EQ(Access::Delta(31).lastAckedSequence, seq);
        }
    }
    delta.AcknowledgeSequence(31, UINT32_MAX);
    EXPECT_TRUE(delta.BuildDeltaPacket(31, 19).empty());
    EXPECT_EQ(delta.GetPendingDeltaCount(31), size_t{0});
}

TEST(Wave8NetworkingStress_OrderedWrapAndReverseBurst)
{
    std::vector<uint32_t> delivered;
    auto& nm = NetworkManager::GetInstance();
    const auto cleanup = Fresh(nm);
    Access::Server(nm);
    ASSERT_TRUE(Access::Admit(nm, 1));
    auto& peer = Access::Peer(nm, 1);
    peer.expectedOrderedSequence = wrapped.front();
    peer.remoteSequenceHighest = wrapped.front() - 1;
    nm.RegisterHandler(MessageType::UserDefined, [&](const auto& msg) { delivered.push_back(msg.orderedSequence); });
    for (auto it = wrapped.rbegin(); it != wrapped.rend(); ++it)
    {
        Access::Inject(nm, Ordered(*it, *it));
        Access::Inject(nm, Ordered(*it, *it));
    }
    nm.Update(0.01f);
    EXPECT_TRUE(std::ranges::equal(delivered, wrapped));
    EXPECT_EQ(peer.expectedOrderedSequence, 6u);
    EXPECT_TRUE(peer.orderedBuffer.empty());
    EXPECT_EQ(peer.orderedBytes, size_t{0});
}

TEST(Wave8NetworkingStress_WrappedAckRetiresOnlyReceivedMessages)
{
    auto& nm = NetworkManager::GetInstance();
    const auto cleanup = Fresh(nm);
    auto& peer = Access::Peer(nm);
    peer.remoteSequenceHighest = wrapped.front() - 1;
    peer.expectedOrderedSequence = wrapped.front();
    for (auto seq : wrapped)
    {
        auto msg = Ordered(seq, seq);
        peer.unacknowledgedMessages.emplace(seq, msg);
        peer.reliableOriginalSendTime.emplace(seq, 0.0f);
        peer.retransmitCounts.emplace(seq, 1);
        ASSERT_TRUE(Access::Receive(nm, msg));
    }
    Access::Emit(nm);
    const auto ack = TakeAck(nm);
    EXPECT_EQ(ack.payload[0], 5);
    EXPECT_EQ(ack.payload[4], 0xEF); // sequences 4..1, skipped zero, FFFFFFFF..FFFFFFFD
    EXPECT_EQ(ack.payload[5], 1);
    Access::Ack(nm, ack);
    EXPECT_TRUE(peer.unacknowledgedMessages.empty());
    EXPECT_TRUE(peer.reliableOriginalSendTime.empty());
    EXPECT_TRUE(peer.retransmitCounts.empty());
}

TEST(Wave8NetworkingStress_AckJumpExactly32SetsTopBit)
{
    auto& nm = NetworkManager::GetInstance();
    const auto cleanup = Fresh(nm);
    ASSERT_TRUE(Access::Receive(nm, Ordered(1, 1)));
    ASSERT_TRUE(Access::Receive(nm, Ordered(33, 2)));
    Access::Emit(nm);
    auto ack = TakeAck(nm);
    EXPECT_EQ(ack.payload[7], 0x80);
    auto& peer = Access::Peer(nm);
    peer.unacknowledgedMessages.emplace(1, Ordered(1, 1));
    peer.unacknowledgedMessages.emplace(2, Ordered(2, 2));
    Access::Ack(nm, ack);
    EXPECT_FALSE(peer.unacknowledgedMessages.contains(1));
    EXPECT_TRUE(peer.unacknowledgedMessages.contains(2));
}

TEST(Wave8NetworkingStress_OldDuplicateGetsIndividualAck)
{
    auto& nm = NetworkManager::GetInstance();
    const auto cleanup = Fresh(nm);
    const auto first = Ordered(1, 1);
    ASSERT_TRUE(Access::Receive(nm, first));
    ASSERT_TRUE(Access::Receive(nm, Ordered(40, 2)));
    Access::Emit(nm);
    auto& peer = Access::Peer(nm);
    peer.unacknowledgedMessages.emplace(1, first);
    Access::Ack(nm, TakeAck(nm));
    EXPECT_EQ(peer.unacknowledgedMessages.size(), size_t{1});
    EXPECT_FALSE(Access::Receive(nm, first));
    Access::Ack(nm, TakeAck(nm));
    EXPECT_TRUE(peer.unacknowledgedMessages.empty());
    EXPECT_EQ(peer.remoteSequenceHighest, 40u);
}

TEST(Wave8NetworkingStress_DuplicateQueuedPositionKeepsFirstPayload)
{
    auto& nm = NetworkManager::GetInstance();
    const auto cleanup = Fresh(nm);
    auto msg = Ordered(2, 2);
    EXPECT_FALSE(Access::Receive(nm, msg));
    EXPECT_FALSE(Access::Receive(nm, msg));
    EXPECT_EQ(TakeAck(nm).payload.front(), 2);
    msg.sequence = 3;
    msg.payload = {99};
    EXPECT_FALSE(Access::Receive(nm, msg));
    const auto& peer = Access::Peer(nm);
    ASSERT_EQ(peer.orderedBuffer.size(), size_t{1});
    EXPECT_EQ(peer.orderedBuffer.at(2).payload.front(), 2);
    EXPECT_EQ(peer.orderedBytes, size_t{1});
}

TEST(Wave8NetworkingStress_InterleavedPeersDispatchOnceEach)
{
    std::vector<uint32_t> delivered;
    auto& nm = NetworkManager::GetInstance();
    const auto cleanup = Fresh(nm);
    Access::Server(nm);
    ASSERT_TRUE(Access::Admit(nm, 1));
    ASSERT_TRUE(Access::Admit(nm, 2));
    nm.RegisterHandler(MessageType::UserDefined,
                       [&](const auto& msg) { delivered.push_back(10 * msg.senderID + msg.orderedSequence); });
    for (auto msg : {Ordered(2, 2, 1), Ordered(1, 1, 2), Ordered(2, 2, 1), Ordered(1, 1, 1), Ordered(1, 1, 2),
                     Ordered(2, 2, 2), Ordered(3, 1, 1)})
    {
        Access::Inject(nm, msg);
    }
    nm.Update(0.01f);
    EXPECT_TRUE((delivered == std::vector<uint32_t>{21, 11, 12, 22}));
}

TEST(Wave8NetworkingStress_FarGapsDoNotPoisonReceiveWindow)
{
    auto& nm = NetworkManager::GetInstance();
    const auto cleanup = Fresh(nm);
    ASSERT_TRUE(Access::Receive(nm, Ordered(1, 1)));
    for (uint32_t i = 0; i < 1000; ++i)
    {
        ASSERT_FALSE(Access::Receive(nm, Ordered(2, 100000 + i)));
        ASSERT_FALSE(Access::Receive(nm, Ordered(100000 + i, 2)));
    }
    EXPECT_FALSE(Access::Receive(nm, Ordered(2, 0x80000002u)));
    EXPECT_FALSE(Access::Receive(nm, Ordered(0x80000001u, 2)));
    const auto& peer = Access::Peer(nm);
    EXPECT_TRUE(peer.orderedBuffer.empty());
    EXPECT_EQ(peer.remoteSequenceHighest, 1u);
    EXPECT_TRUE(Access::Sends(nm).empty());
    EXPECT_TRUE(Access::Receive(nm, Ordered(2, 2)));
}

TEST(Wave8NetworkingStress_FullReorderWindowStillDrains)
{
    uint32_t delivered = 0;
    auto& nm = NetworkManager::GetInstance();
    const auto cleanup = Fresh(nm);
    Access::Server(nm);
    ASSERT_TRUE(Access::Admit(nm, 1));
    nm.RegisterHandler(MessageType::UserDefined,
                       [&](const auto& msg)
                       {
                           ++delivered;
                           EXPECT_EQ(msg.orderedSequence, delivered);
                       });
    constexpr uint32_t limit = NetworkManager::kOrderedWindow;
    for (uint32_t i = 2; i <= limit + 1; ++i)
    {
        ASSERT_FALSE(Access::Receive(nm, Ordered(i, i)));
    }
    const auto& peer = Access::Peer(nm, 1);
    ASSERT_EQ(peer.orderedBuffer.size(), size_t{limit});
    EXPECT_FALSE(Access::Receive(nm, Ordered(limit + 2, limit + 2)));
    EXPECT_EQ(peer.remoteSequenceHighest, limit + 1);
    Access::Inject(nm, Ordered(1, 1));
    Access::Inject(nm, Ordered(limit + 2, limit + 2));
    nm.Update(0.01f);
    EXPECT_EQ(delivered, limit + 2);
    EXPECT_EQ(peer.orderedBytes, size_t{0});
    EXPECT_TRUE(peer.orderedBuffer.empty());
}

TEST(Wave8NetworkingStress_ReorderByteBudgetAndRetry)
{
    auto& nm = NetworkManager::GetInstance();
    const auto cleanup = Fresh(nm);
    auto msg = Ordered(2, 2);
    constexpr size_t chunk = 32768;
    msg.payload.resize(chunk);
    const auto& peer = Access::Peer(nm);
    for (size_t i = 0; i < MAX_UNACKED_RELIABLE_BYTES / chunk; ++i)
    {
        ASSERT_FALSE(Access::Receive(nm, msg));
        ++msg.sequence;
        ++msg.orderedSequence;
    }
    EXPECT_EQ(peer.orderedBytes, MAX_UNACKED_RELIABLE_BYTES);
    EXPECT_FALSE(Access::Receive(nm, msg));
    EXPECT_EQ(peer.remoteSequenceHighest, msg.sequence - 1);
    EXPECT_EQ(peer.orderedBytes, MAX_UNACKED_RELIABLE_BYTES);
    EXPECT_TRUE(Access::Receive(nm, Ordered(1, 1)));
}

TEST(Wave8NetworkingStress_OversizeReadAfterCursorAdvanceIsSticky)
{
    NetBuffer buf;
    buf.WriteUint32(123);
    buf.ReadUint8();
    uint8_t untouched = 77;
    const auto huge = (std::numeric_limits<size_t>::max)();
    EXPECT_FALSE(buf.CanRead(huge));
    buf.ReadBytes(&untouched, huge);
    EXPECT_TRUE(buf.HasError());
    EXPECT_EQ(untouched, 77);
    EXPECT_EQ(buf.GetReadPosition(), size_t{1});
    EXPECT_EQ(buf.ReadUint8(), 0);
    EXPECT_FALSE(buf.CanRead(1));
}

TEST(Wave8NetworkingStress_TruncatedVectorNeverReturnsPartialCoordinates)
{
    NetBuffer buf;
    buf.WriteFloat(7);
    buf.WriteFloat(42);
    const auto value = buf.ReadVector3();
    EXPECT_TRUE(buf.HasError());
    EXPECT_EQ(value.x, 0.0f);
    EXPECT_EQ(value.y, 0.0f);
    EXPECT_EQ(buf.GetReadPosition(), size_t{0});
}

TEST(Wave8NetworkingStress_StringLengthMustFitBeforeAllocation)
{
    NetBuffer buf;
    buf.WriteUint16(UINT16_MAX);
    buf.WriteUint8('A');
    EXPECT_TRUE(buf.ReadString().empty());
    EXPECT_TRUE(buf.HasError());
    PacketValidator validator;
    EXPECT_FALSE(validator.ValidateStringFields(buf.GetData(), 0));
    EXPECT_FALSE(validator.ValidateStringFields(buf.GetData(), (std::numeric_limits<size_t>::max)()));
}

TEST(Wave8NetworkingStress_FixedAckSizesRejectTrailingData)
{
    PacketValidator validator;
    NetworkMessage msg;
    for (auto type : {MessageType::DeltaAck, MessageType::Ack})
    {
        msg.type = type;
        const size_t length = type == MessageType::Ack ? 8 : 4;
        msg.payload.resize(length - 1);
        EXPECT_FALSE(validator.ValidatePacket(msg, true, true).valid);
        msg.payload.push_back(0);
        EXPECT_TRUE(validator.ValidatePacket(msg, true, true).valid);
        msg.payload.push_back(0);
        EXPECT_FALSE(validator.ValidatePacket(msg, true, true).valid);
    }
}

TEST(Wave8NetworkingStress_FinishedAllowsExactlyOnePlayerName)
{
    PacketValidator validator;
    NetworkMessage msg;
    msg.type = MessageType::ClientFinished;
    msg.payload = {1, 0, 'A'};
    EXPECT_TRUE(validator.ValidatePacket(msg, true, true).valid);
    msg.payload.insert(msg.payload.end(), {1, 0, 'B'});
    EXPECT_FALSE(validator.ValidatePacket(msg, true, true).valid);
    msg.payload = {0xFF, 0xFF, 0xFF, 0x7F};
    EXPECT_FALSE(validator.ValidatePacket(msg, true, true).valid);
}

TEST(Wave8NetworkingStress_ImpossiblePropertyCountRejectsBeforeFirstProperty)
{
    auto& nm = NetworkManager::GetInstance();
    const auto cleanup = Fresh(nm);
    auto buf = Entity(UINT16_MAX);
    buf.WriteUint16(0x7FFF);
    EXPECT_FALSE(Access::Apply(nm, buf));
    EXPECT_EQ(buf.RemainingBytes(), size_t{2});
    EXPECT_FALSE(nm.GetReplicatedEntitySnapshot(71).has_value());
}

TEST(Wave8NetworkingStress_TruncatedPropertyDoesNotCommitTransform)
{
    auto& nm = NetworkManager::GetInstance();
    const auto cleanup = Fresh(nm);
    auto buf = Entity(1);
    buf.WriteString("x");
    buf.WriteUint8(0);
    buf.WriteUint16(UINT16_MAX);
    buf.WriteUint8(1);
    EXPECT_FALSE(Access::Apply(nm, buf));
    EXPECT_FALSE(nm.GetReplicatedEntitySnapshot(71).has_value());
}

TEST(Wave8NetworkingStress_ReplicationRejectsTrailingBytesBeforeCommit)
{
    auto& nm = NetworkManager::GetInstance();
    const auto cleanup = Fresh(nm);
    auto buf = Entity(0);
    buf.WriteUint32(0x7FFFFFFF);
    EXPECT_FALSE(Access::Apply(nm, buf));
    EXPECT_FALSE(nm.GetReplicatedEntitySnapshot(71).has_value());
    auto valid = Entity(0);
    EXPECT_TRUE(Access::Apply(nm, valid));
    EXPECT_TRUE(nm.GetReplicatedEntitySnapshot(71).has_value());
}

TEST(Wave8NetworkingStress_HandshakeRejectsWrongFrameSizes)
{
    ServerIdentity identity{};
    std::array<uint8_t, CONNECT_ACCEPT_PREFIX_SIZE> prefix{};
    std::array<uint8_t, CLIENT_HELLO_SIZE + 1> bytes{};
    for (size_t size = 0; size < CLIENT_HELLO_SIZE; ++size)
    {
        auto result = RespondToClientHello(std::span(bytes).first(size), prefix, identity);
        ASSERT_FALSE(result.has_value());
        EXPECT_TRUE(result.error() == HandshakeError::Malformed);
    }
    EXPECT_FALSE(RespondToClientHello(bytes, prefix, identity).has_value());
    ClientHandshake client;
    ASSERT_TRUE(client.Begin(NETWORK_PROTOCOL_VERSION).has_value());
    std::array<uint8_t, SERVER_HELLO_SIZE - 1> partial{};
    EXPECT_FALSE(client.Finish(prefix, partial, identity.publicKey).has_value());
}

TEST(Wave8NetworkingStress_SourceBudgetResistsChurnAndReclaimsIdleSlots)
{
    ConnectRateLimiter limiter;
    limiter.Configure({1.0f, 1.0f});
    for (uint32_t i = 1; i <= ConnectRateLimiter::MAX_TRACKED_SOURCES; ++i)
    {
        ASSERT_TRUE(limiter.Allow(i, 0.0f));
    }
    EXPECT_FALSE(limiter.Allow(9000, 0.0f));
    EXPECT_FALSE(limiter.Allow(1, 0.5f));
    EXPECT_EQ(limiter.TrackedSources(), ConnectRateLimiter::MAX_TRACKED_SOURCES);
    EXPECT_TRUE(limiter.Allow(9000, 1.0f));
    EXPECT_EQ(limiter.TrackedSources(), size_t{1});
    EXPECT_FALSE(limiter.Allow(9000, (std::numeric_limits<float>::quiet_NaN)()));
}

TEST(Wave8NetworkingStress_ManagerThousandKicksLeaveNoPeerState)
{
    auto& nm = NetworkManager::GetInstance();
    const auto cleanup = Fresh(nm);
    auto& delta = DeltaSnapshotManager::GetInstance();
    const auto deltaCleanup = Spark::MakeScopeExit([&] { delta.Shutdown(); });
    delta.Shutdown();
    const auto baseline = Access::Connections();
    ConnectionScopeFilter::GetInstance().Shutdown();
    const auto scopes = ConnectionScopeFilter::GetInstance().GetConnectionCount();
    Access::Server(nm);
    auto& simulator = InstabilitySimulator::GetInstance();
    simulator.SetSettings({.latencyMs = 50.0f, .seed = 11, .enabled = true});
    delta.RecordEntityState(71, {{0, {1}}});
    for (ClientID id = 1; id <= 1000; ++id)
    {
        ASSERT_TRUE(Access::Admit(nm, id));
        nm.SetClientScope(id, {}, 1);
        ASSERT_FALSE(delta.BuildDeltaPacket(id, 71).empty());
        ASSERT_FALSE(Access::Receive(nm, Ordered(2, 2, id)));
        Access::Peer(nm, id).unacknowledgedMessages.emplace(1, Ordered(1, 1, id));
        Access::Inject(nm, Ordered(1, 1, id));
        Access::QueueSync(nm, id);
        ASSERT_EQ(simulator.GetQueuedPacketCount(), size_t{1});
        nm.KickClient(id);
#ifndef ENABLE_NETWORKING
        // The in-process transport queues the terminal notification until its next pump.
        nm.Update(0.0f);
#endif
        ASSERT_TRUE(Access::Empty(nm));
        ASSERT_EQ(Access::Connections(), baseline);
        ASSERT_EQ(simulator.GetQueuedPacketCount(), size_t{0});
    }
    EXPECT_EQ(ConnectionScopeFilter::GetInstance().GetConnectionCount(), scopes);
    nm.StopServer();
    EXPECT_TRUE(Access::Empty(nm));
}

TEST(Wave8NetworkingStress_StopDropsPendingTrafficAndSourceBudgets)
{
    auto& nm = NetworkManager::GetInstance();
    const auto cleanup = Fresh(nm);
    Access::Server(nm);
    ASSERT_TRUE(Access::Admit(nm, 1));
    ASSERT_TRUE(Access::Limiter(nm).Allow(1, 0.0f));
    Access::Inject(nm, Ordered(1, 1));
    EXPECT_FALSE(Access::Receive(nm, Ordered(2, 2)));
    nm.StopServer();
    EXPECT_TRUE(Access::Empty(nm));
    EXPECT_EQ(Access::Limiter(nm).TrackedSources(), size_t{0});
}

TEST(Wave8NetworkingStress_PeerAckCannotRetireAnotherStream)
{
    auto& nm = NetworkManager::GetInstance();
    const auto cleanup = Fresh(nm);
    Access::Server(nm);
    ASSERT_TRUE(Access::Admit(nm, 1));
    ASSERT_TRUE(Access::Admit(nm, 2));
    for (ClientID id : {1u, 2u})
    {
        Access::Peer(nm, id).unacknowledgedMessages.emplace(1, Ordered(1, 1));
    }
    NetworkMessage ack;
    ack.type = MessageType::Ack;
    ack.senderID = 2;
    ack.payload = {1, 0, 0, 0, 0, 0, 0, 0};
    Access::Ack(nm, ack);
    EXPECT_TRUE(Access::Peer(nm, 1).unacknowledgedMessages.contains(1));
    EXPECT_TRUE(Access::Peer(nm, 2).unacknowledgedMessages.empty());
}

TEST(Wave8NetworkingStress_TimeoutAndDisconnectReleasePeerState)
{
    auto& nm = NetworkManager::GetInstance();
    const auto cleanup = Fresh(nm);
    Access::Server(nm);
    for (ClientID id : {1u, 2u})
    {
        ASSERT_TRUE(Access::Admit(nm, id));
        EXPECT_FALSE(Access::Receive(nm, Ordered(2, 2, id)));
    }
    NetworkMessage leave;
    leave.type = MessageType::Disconnect;
    leave.senderID = 1;
    leave.channel = ChannelType::Unreliable;
    Access::Inject(nm, leave);
    nm.Update(0.0f);
    EXPECT_FALSE(DeltaSnapshotManager::GetInstance().HasConnection(1));
    EXPECT_TRUE(DeltaSnapshotManager::GetInstance().HasConnection(2));
    nm.Update(60.0f);
    EXPECT_FALSE(DeltaSnapshotManager::GetInstance().HasConnection(2));
    EXPECT_TRUE(Access::Empty(nm));
}

#ifdef ENABLE_NETWORKING
TEST(Wave8NetworkingStress_SenderWrapRoundTripsThroughAckWindow)
{
    auto& nm = NetworkManager::GetInstance();
    const auto cleanup = Fresh(nm);
    auto& peer = Access::Peer(nm);
    peer.nextOutgoingSequence = wrapped.front();
    peer.nextOutgoingOrderedSequence = wrapped.front();
    peer.remoteSequenceHighest = wrapped.front() - 1;
    peer.expectedOrderedSequence = wrapped.front();
    for (auto seq : wrapped)
    {
        nm.SendMessage(Ordered(0, 0));
        ASSERT_FALSE(Access::Sends(nm).empty());
        auto sent = std::move(Access::Sends(nm).front());
        Access::Sends(nm).pop();
        ASSERT_EQ(sent.sequence, seq);
        ASSERT_EQ(sent.orderedSequence, seq);
        ASSERT_TRUE(Access::Receive(nm, sent));
    }
    ASSERT_EQ(peer.unacknowledgedMessages.size(), wrapped.size());
    Access::Emit(nm);
    Access::Ack(nm, TakeAck(nm));
    EXPECT_TRUE(peer.unacknowledgedMessages.empty());
    EXPECT_TRUE(peer.reliableOriginalSendTime.empty());
    EXPECT_EQ(peer.nextOutgoingSequence, 6u);
}

TEST(Wave8NetworkingStress_SenderWindowBackpressureDoesNotBurnSequence)
{
    auto& nm = NetworkManager::GetInstance();
    const auto cleanup = Fresh(nm);
    auto& peer = Access::Peer(nm);
    peer.unacknowledgedMessages.emplace(1, Ordered(1, 1));
    peer.nextOutgoingSequence = static_cast<uint32_t>(NetworkManager::kReliableWindow + 1);
    peer.nextOutgoingOrderedSequence = 2;
    nm.SendMessage(Ordered(0, 0));
    EXPECT_TRUE(Access::Sends(nm).empty());
    EXPECT_EQ(peer.nextOutgoingOrderedSequence, 2u);
    EXPECT_EQ(peer.nextOutgoingSequence, NetworkManager::kReliableWindow + 1);
    peer.unacknowledgedMessages.clear();
    nm.SendMessage(Ordered(0, 0));
    ASSERT_FALSE(Access::Sends(nm).empty());
    EXPECT_EQ(Access::Sends(nm).front().orderedSequence, 2u);
}

TEST(Wave8NetworkingStress_AllHeaderPrefixesRejected)
{
    auto& nm = NetworkManager::GetInstance();
    const auto cleanup = Fresh(nm);
    auto frame = Access::Encode(nm, Ordered(1, 1));
    ASSERT_TRUE(Access::Decode(nm, frame));
    while (!frame.empty())
    {
        frame.pop_back();
        ASSERT_FALSE(Access::Decode(nm, frame));
    }
}

TEST(Wave8NetworkingStress_DeclaredLengthCannotExceedDatagram)
{
    auto& nm = NetworkManager::GetInstance();
    const auto cleanup = Fresh(nm);
    auto frame = Access::Encode(nm, Ordered(1, 1));
    ASSERT_TRUE(frame.size() >= NETWORK_WIRE_HEADER_SIZE);
    constexpr size_t length = NETWORK_WIRE_HEADER_SIZE - sizeof(uint32_t);
    std::fill_n(frame.begin() + length, 4, uint8_t{0xFF});
    frame[length + 3] = 0x7F;
    EXPECT_FALSE(Access::Decode(nm, frame));
    frame.resize(MAX_UDP_WIRE_DATAGRAM_SIZE + 1);
    EXPECT_FALSE(Access::Decode(nm, frame));
}

TEST(Wave8NetworkingStress_OrderedZeroCannotBypassDeliveryWindow)
{
    auto& nm = NetworkManager::GetInstance();
    const auto cleanup = Fresh(nm);
    EXPECT_FALSE(Access::Decode(nm, Access::Encode(nm, Ordered(1, 0))));
    EXPECT_FALSE(Access::Decode(nm, Access::Encode(nm, Ordered(0, 1))));
}

TEST(Wave8NetworkingStress_PendingHellosEvictOldestAndExpire)
{
    auto& nm = NetworkManager::GetInstance();
    const auto cleanup = Fresh(nm);
    auto identity = GenerateServerIdentity();
    ASSERT_TRUE(identity.has_value());
    NetworkSecurityConfig config;
    config.identity = *identity;
    nm.SetSecurityConfig(config);
    Access::Server(nm);
    InstabilitySimulator::GetInstance().SetSettings({.latencyMs = 5000.0f, .seed = 42, .enabled = true});
    ClientHandshake client;
    auto bytes = client.Begin(NETWORK_PROTOCOL_VERSION);
    ASSERT_TRUE(bytes.has_value());
    NetworkMessage connect;
    connect.type = MessageType::Connect;
    connect.payload.assign(bytes->begin(), bytes->end());
    const auto established = Access::Hello(nm, connect, 4100);
    ASSERT_NE(established, INVALID_CLIENT);
    ASSERT_TRUE(Access::Finish(nm, established, client, identity->publicKey));
    ClientHandshake pending;
    auto pendingBytes = pending.Begin(NETWORK_PROTOCOL_VERSION);
    ASSERT_TRUE(pendingBytes.has_value());
    connect.payload.assign(pendingBytes->begin(), pendingBytes->end());
    const auto oldest = Access::Hello(nm, connect, 4101);
    ASSERT_NE(oldest, INVALID_CLIENT);
    for (uint16_t i = 0; i < NetworkManager::kMaxPendingHandshakes; ++i)
    {
        ASSERT_NE(Access::Hello(nm, connect, static_cast<uint16_t>(4200 + i)), INVALID_CLIENT);
        ASSERT_TRUE(nm.GetClients().contains(established));
        ASSERT_TRUE(Access::Pending(nm) <= NetworkManager::kMaxPendingHandshakes);
    }
    EXPECT_FALSE(nm.GetClientSlots().contains(oldest));
    EXPECT_EQ(Access::Pending(nm), NetworkManager::kMaxPendingHandshakes);
    EXPECT_TRUE(Access::Limiter(nm).Allow(1, 0.0f));
    nm.Update(NetworkManager::kSecuringHandshakeTimeout + 0.1f);
    EXPECT_EQ(Access::Pending(nm), size_t{0});
    EXPECT_EQ(Access::Limiter(nm).TrackedSources(), size_t{0});
    EXPECT_EQ(nm.GetClientSlots().size(), size_t{1});
    EXPECT_TRUE(nm.GetClients().contains(established));
    nm.StopServer();
    EXPECT_TRUE(Access::Empty(nm));
}

TEST(Wave8NetworkingStress_AreaChurnAndCapacity)
{
    AreaServer area;
    const auto cleanup = Spark::MakeScopeExit([&] { area.Stop(); });
    for (ClientID id = 1; id <= 1000; ++id)
    {
        area.AddClient(id);
        ASSERT_EQ(area.GetClientCount(), 1u);
        area.RemoveClient(id);
        ASSERT_EQ(area.GetClientCount(), 0u);
    }
    const auto limit = static_cast<ClientID>(area.GetConfig().maxClients);
    for (ClientID id = 1; id <= limit + 3; ++id)
    {
        area.AddClient(id);
    }
    EXPECT_EQ(area.GetClientCount(), limit);
    EXPECT_TRUE(area.GetLastHeartbeatTime(1).has_value());
    EXPECT_FALSE(area.GetLastHeartbeatTime(limit + 1).has_value());
    area.Stop();
    EXPECT_EQ(area.GetClientCount(), 0u);
    EXPECT_EQ(area.GetStats().clientCount, 0u);
}

TEST(Wave8NetworkingStress_WorldChurnClearsDeliveryAndScope)
{
    auto& nm = NetworkManager::GetInstance();
    const auto cleanup = Fresh(nm);
    WorldServer world;
    const auto stop = Spark::MakeScopeExit([&] { world.Stop(); });
    ConnectionScopeFilter::GetInstance().Shutdown();
    const auto scopes = ConnectionScopeFilter::GetInstance().GetConnectionCount();
    const auto area = world.RegisterAreaServer({});
    ASSERT_NE(area, INVALID_AREA);
    for (ClientID id = 1; id <= 1000; ++id)
    {
        ASSERT_TRUE(world.HandlePlayerConnectToArea(id, "guest", {}, area));
        ASSERT_TRUE(world.UpdatePlayerPosition(id, {}));
        world.BroadcastToAllPlayers(Ordered(1, 1));
        world.HandlePlayerDisconnect(id);
        ASSERT_EQ(world.GetTotalPlayerCount(), 0u);
        ASSERT_TRUE(world.DrainOutboundBroadcasts().empty());
    }
    ASSERT_TRUE(world.HandlePlayerConnectToArea(1, "guest", {}, area));
    ASSERT_TRUE(world.UpdatePlayerPosition(1, {}));
    EXPECT_EQ(ConnectionScopeFilter::GetInstance().GetConnectionCount(), scopes + 1);
    world.Stop();
    EXPECT_EQ(world.GetTotalPlayerCount(), 0u);
    EXPECT_EQ(world.GetStats().activeAreas, 0u);
    EXPECT_EQ(ConnectionScopeFilter::GetInstance().GetConnectionCount(), scopes);
}

TEST(Wave8NetworkingStress_ReliableRetryExhaustionEvictsDeadPeerAndClientSession)
{
    auto& nm = NetworkManager::GetInstance();
    const auto cleanup = Fresh(nm);

    // 1. Server side: dead peer 1 exhausts reliable retries and is evicted cleanly via RemoveClientState,
    //    while healthy peer 2 remains connected.
    Access::Server(nm);
    ASSERT_TRUE(Access::Admit(nm, 1));
    ASSERT_TRUE(Access::Admit(nm, 2));
    Access::BindAddress(nm, 1, 4501);
    Access::BindAddress(nm, 2, 4502);
    Access::QueueUnackedReliable(nm, 1, 1);
    EXPECT_GT(Access::StepRetransmissionsUntilExhausted(nm), 1);
    EXPECT_FALSE(nm.GetClients().contains(1));
    EXPECT_FALSE(nm.GetClientSlots().contains(1));
    EXPECT_TRUE(nm.GetClients().contains(2));

    // 2. Client side: exhausting reliable retries to an unresponsive server terminates the client session.
    nm.Shutdown();
    ASSERT_TRUE(nm.Initialize());
    Access::ConfigureClientLoopback(nm, 4599);
    Access::QueueUnackedReliable(nm, INVALID_CLIENT, 1);
    EXPECT_GT(Access::StepRetransmissionsUntilExhausted(nm), 1);
    EXPECT_TRUE(nm.GetConnectionState() == ConnectionState::Disconnected);
    EXPECT_FALSE(nm.GetLastConnectionError().empty());
}
#endif
