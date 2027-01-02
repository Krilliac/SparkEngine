/**
 * @file NetworkReliable.cpp
 * @brief Reliable channel logic for NetworkManager
 *
 * Extracted from NetworkManager.cpp — implements ACK handling, duplicate
 * detection, sequence tracking, ordered delivery, and bounded receive history.
 *
 * All reliability state is keyed per peer (PeerState): every client numbers
 * its reliable stream independently from 1, so the server must track dedup,
 * ACK bitfields, ordered delivery, and unacked/retransmit maps per client.
 * A client has a single implicit peer — the server — keyed by SERVER_PEER.
 */

#include "NetworkManager.h"
#include "../../Utils/Validate.h"
#include <bit>
#include <cstring>

#ifdef SendMessage
#undef SendMessage
#endif

using namespace DirectX;
namespace Spark::Net
{

    // --------------------------------------------------------------------------
    // Peer resolution
    // --------------------------------------------------------------------------

    ClientID NetworkManager::GetIncomingPeerKey(const NetworkMessage& msg) const
    {
        // Server: senderID is trusted — ProcessIncoming stamps it from the
        // address→client table, not from the wire. Client: single server peer.
        return (GetRole() == NetworkRole::Server) ? msg.senderID : SERVER_PEER;
    }

    // --------------------------------------------------------------------------
    // ACK processing
    // --------------------------------------------------------------------------

    void NetworkManager::HandleAck(const NetworkMessage& msg)
    {
        // ACK payload: [4 bytes ackSequence] [4 bytes ackBitfield]
        auto found = m_peers.find(GetIncomingPeerKey(msg));
        if (msg.payload.size() != 8 || found == m_peers.end())
        {
            return;
        }
        uint32_t ackSeq = 0;
        uint32_t ackBits = 0;
        std::memcpy(&ackSeq, msg.payload.data(), 4);
        std::memcpy(&ackBits, msg.payload.data() + 4, 4);
        if constexpr (std::endian::native == std::endian::big)
        {
            ackSeq = std::byteswap(ackSeq);
            ackBits = std::byteswap(ackBits);
        }
        if (ackSeq == 0)
        {
            return;
        }
        PeerState& peer = found->second;

        // Compute RTT from the ACKed sequence's original send time (only if not retransmitted)
        auto origIt = peer.reliableOriginalSendTime.find(ackSeq);
        auto retryIt = peer.retransmitCounts.find(ackSeq);
        if (origIt != peer.reliableOriginalSendTime.end())
        {
            // Only use first-send samples for RTT (Karn's algorithm: skip retransmitted)
            if (retryIt == peer.retransmitCounts.end() || retryIt->second == 0)
            {
                float sampleRTT = m_serverTime - origIt->second;
                if (sampleRTT > 0.0f && sampleRTT < m_connectionTimeout)
                {
                    UpdateRTTEstimate(sampleRTT);
                }
            }
        }

        // Remove the acknowledged sequence from this peer's unack map
        SPARK_LOG_DEBUG(Spark::LogCategory::Network, "ACK received: seq=%u, bitfield=0x%08X", ackSeq, ackBits);
        peer.unacknowledgedMessages.erase(ackSeq);
        peer.reliableOriginalSendTime.erase(ackSeq);
        peer.retransmitCounts.erase(ackSeq);

        // Process bitfield: bit N means (ackSeq - 1 - N) is also acknowledged
        for (uint32_t bit = 0; bit < 32; ++bit)
        {
            if (ackBits & (1u << bit))
            {
                SequenceNumber ackedSeq = ackSeq - 1 - bit;
                if (ackedSeq > 0)
                {
                    peer.unacknowledgedMessages.erase(ackedSeq);
                    peer.reliableOriginalSendTime.erase(ackedSeq);
                    peer.retransmitCounts.erase(ackedSeq);
                }
            }
        }
    }

    void NetworkManager::SendPeerAck(ClientID peerKey, SequenceNumber sequence, uint32_t bits)
    {
        if constexpr (std::endian::native == std::endian::big)
        {
            sequence = std::byteswap(sequence);
            bits = std::byteswap(bits);
        }
        NetworkMessage ack;
        ack.type = MessageType::Ack;
        ack.channel = ChannelType::Unreliable;
        ack.senderID = m_localClientID;
        ack.payload.resize(8);
        std::memcpy(ack.payload.data(), &sequence, 4);
        std::memcpy(ack.payload.data() + 4, &bits, 4);
        if (GetRole() != NetworkRole::Server)
        {
            SendMessage(ack);
        }
        else if (peerKey != INVALID_CLIENT)
        {
            SendToClient(peerKey, ack);
        }
    }

    void NetworkManager::SendAckPacket()
    {
        for (const auto& [key, peer] : m_peers)
        {
            if (peer.remoteSequenceHighest == 0)
            {
                continue;
            }

            // Use the same receive history as dedup. A jump of exactly 32 still
            // acknowledges the previous high at bit 31. Zero occupies a gap at wrap.
            uint32_t bits = 0;
            for (uint32_t bit = 0; bit < 32; ++bit)
            {
                if (peer.receivedSequences[bit + 1])
                {
                    bits |= 1u << bit;
                }
            }
            SendPeerAck(key, peer.remoteSequenceHighest, bits);
        }
    }

    bool NetworkManager::AcceptReliableMessage(ClientID peerKey, const NetworkMessage& msg)
    {
        const auto reject = [this]
        {
            m_droppedIncomingMessages.fetch_add(1, std::memory_order_relaxed);
            return false;
        };
        const bool ordered = msg.channel == ChannelType::ReliableOrdered;
        if (ordered && (msg.orderedSequence == 0 || msg.sequence == 0))
        {
            return reject();
        }
        if (msg.sequence == 0)
        {
            return true; // Untracked control traffic.
        }

        PeerState& peer = GetPeerState(peerKey);
        const auto highest = peer.remoteSequenceHighest;
        const bool advances = highest == 0 || IsSequenceNewer(msg.sequence, highest);
        const uint32_t distance = advances ? msg.sequence - highest : highest - msg.sequence;
        if (distance >= kReliableWindow)
        {
            return reject();
        }
        if (!advances && peer.receivedSequences[distance])
        {
            // A lost ACK can cause a retry long after the periodic 32-bit mask
            // moved on. Acknowledge exactly this copy without rewinding the mask.
            SendPeerAck(peerKey, msg.sequence, 0);
            return false;
        }

        bool deliver = true;
        if (ordered)
        {
            const auto expected = peer.expectedOrderedSequence;
            deliver = msg.orderedSequence == expected;
            if (deliver)
            {
                peer.expectedOrderedSequence = NextReliableSequence(expected);
            }
            else if (!IsSequenceNewer(expected, msg.orderedSequence))
            {
                // Never acknowledge a rejected gap. A retransmit can fill it later.
                if (!InOrderedWindow(msg.orderedSequence, expected, static_cast<uint32_t>(kOrderedWindow)))
                {
                    return reject();
                }
                if (!peer.orderedBuffer.contains(msg.orderedSequence))
                {
                    if (!CanBufferReliableMessage(peer.orderedBuffer.size(), peer.orderedBytes, msg.payload.size()))
                    {
                        return reject();
                    }
                    peer.orderedBuffer.emplace(msg.orderedSequence, msg);
                    peer.orderedBytes += msg.payload.size();
                }
                // A second reliability sequence for a buffered position must
                // never replace the first accepted payload.
            }
        }

        if (advances)
        {
            peer.receivedSequences <<= distance;
            peer.remoteSequenceHighest = msg.sequence;
        }
        peer.receivedSequences.set(advances ? 0 : distance);
        if (!advances && distance > 32)
        {
            SendPeerAck(peerKey, msg.sequence, 0);
        }
        return deliver;
    }

    bool NetworkManager::PopNextOrderedMessage(ClientID peerKey, NetworkMessage& outMessage)
    {
        // Re-resolve on every call: the previously dispatched handler may have
        // mutated m_peers (for example, a Disconnect handler erasing this peer).
        auto peerIt = m_peers.find(peerKey);
        if (peerIt == m_peers.end())
        {
            return false;
        }

        PeerState& peer = peerIt->second;
        auto it = peer.orderedBuffer.find(peer.expectedOrderedSequence);
        if (it == peer.orderedBuffer.end())
        {
            return false;
        }

        peer.orderedBytes -= it->second.payload.size();
        outMessage = std::move(it->second);
        peer.orderedBuffer.erase(it);
        peer.expectedOrderedSequence = NextReliableSequence(peer.expectedOrderedSequence);
        return true;
    }

} // namespace Spark::Net
