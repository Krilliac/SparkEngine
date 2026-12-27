/**
 * @file NetworkMessage.h
 * @brief Native message and snapshot values shared with the host transport.
 * The engine supplies the out-of-line message lifecycle operations.
 */
#pragma once

#if defined(_WIN32)
#include <DirectXMath.h>
#else
#include <Spark/Detail/PlatformDirectXMathStubs.h>
#endif
#include <Spark/NetworkClientId.h>
#include <Spark/NetworkMessageTypes.h>
#include <vector>

namespace Spark::Net
{
    using DirectX::XMFLOAT3;
    using SequenceNumber = uint32_t;

    enum class ChannelType
    {
        Unreliable,     ///< Fire and forget (movement, position updates)
        Reliable,       ///< Guaranteed delivery with ordering (chat, state changes)
        ReliableOrdered ///< Guaranteed delivery in order (important game events)
    };

    enum class ConnectionState
    {
        Disconnected,
        Connecting,
        Connected,
        Disconnecting,
        Securing ///< Server-side: handshake answered, waiting for the client's sealed ClientFinished
    };

    struct NetworkMessage
    {
        NetworkMessage() = default;
        NetworkMessage(const NetworkMessage&) = default;
        NetworkMessage(NetworkMessage&& other) noexcept;
        NetworkMessage& operator=(const NetworkMessage& other);
        NetworkMessage& operator=(NetworkMessage&& other) noexcept;
        ~NetworkMessage();

        /** Promptly overwrite an owned sensitive payload and revoke its sensitive marker. */
        void ClearSensitivePayload() noexcept;

        MessageType type = MessageType::UserDefined;   ///< What kind of network event this message represents.
        ChannelType channel = ChannelType::Unreliable; ///< Delivery guarantee (reliable ordered, unreliable, etc.).
        ClientID senderID = INVALID_CLIENT; ///< Client that originated this message (INVALID on server-sent).
        SequenceNumber sequence = 0;        ///< Reliability/ACK sequence (Reliable and ReliableOrdered); 0 = untracked.
        /// Ordered-stream sequence (ReliableOrdered only, on the wire after the fixed header). Each
        /// peer and direction numbers its ordered stream from 1, independently of @ref sequence;
        /// 0 = deliver without ordering.
        SequenceNumber orderedSequence = 0;
        std::vector<uint8_t> payload; ///< Raw serialized message body.
        float timestamp = 0.0f;       ///< Server time when the message was created (seconds).
        bool sensitive = false;       ///< Sensitive-payload ownership marker; never serialized onto the network.
        bool localOnly =
            false; ///< Refuse transmission to non-loopback destinations; never serialized onto the network.
        uint64_t ownerLifecycleEpoch = 0; ///< Owning connection lifecycle; process-local and never serialized.
    };

    struct HistorySnapshot
    {
        float timestamp; ///< Server time this snapshot was recorded.
        struct EntityState
        {
            uint32_t networkID; ///< Network ID of the entity in this state.
            XMFLOAT3 position;  ///< World-space position at snapshot time.
            XMFLOAT3 rotation;  ///< Euler rotation at snapshot time.
            XMFLOAT3 boundsMin; ///< AABB minimum for hitbox rewinding.
            XMFLOAT3 boundsMax; ///< AABB maximum for hitbox rewinding.
        };
        std::vector<EntityState> entities; ///< All entity states captured this frame.
    };
} // namespace Spark::Net
