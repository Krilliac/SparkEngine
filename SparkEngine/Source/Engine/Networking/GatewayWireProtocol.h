#pragma once

#include "NetworkWireLimits.h"

#include <array>
#include <cstdint>

namespace Spark::Net
{
    // Little-endian UDP message prefix, including legacy unframed messages.
    inline constexpr uint32_t NETWORK_PACKET_MAGIC = 0x5350524B;
    inline constexpr std::array<uint8_t, 4> NETWORK_PACKET_MAGIC_BYTES{
        static_cast<uint8_t>(NETWORK_PACKET_MAGIC), static_cast<uint8_t>(NETWORK_PACKET_MAGIC >> 8),
        static_cast<uint8_t>(NETWORK_PACKET_MAGIC >> 16), static_cast<uint8_t>(NETWORK_PACKET_MAGIC >> 24)};

    /// Magic that opens every Connect payload ("SPNH", Spark network handshake). A Connect
    /// without it predates protocol negotiation and is rejected as ProtocolMissing.
    inline constexpr uint32_t NETWORK_HANDSHAKE_MAGIC = 0x484E5053;

    /// Session protocol version carried in Connect (inside the ClientHello, so it is bound into
    /// the signed handshake transcript) and echoed in ConnectAccepted. Peers must match exactly;
    /// bump it on every incompatible wire change (docs/specs/networking-wire-format.md).
    /// Version 2 (NET-100): every datagram is framed, and everything but the handshake is sealed.
    /// Version 3: a ReliableOrdered message carries its own ordered-stream sequence after the fixed
    /// header, so ordered delivery no longer shares the per-peer reliability/ACK sequence.
    inline constexpr uint16_t NETWORK_PROTOCOL_VERSION = 3;

    /// Outer frame kind, the first byte of every v2 datagram (NET-100).
    /// Handshake frames carry only Connect, ConnectAccepted and ConnectRejected in plaintext;
    /// every other message travels in a Sealed frame: [0x02][SecureChannel packet], whose
    /// plaintext is the serialized message and whose associated data is the frame-kind byte.
    inline constexpr uint8_t NETWORK_FRAME_HANDSHAKE = 0x01;
    inline constexpr uint8_t NETWORK_FRAME_SEALED = 0x02;
} // namespace Spark::Net
