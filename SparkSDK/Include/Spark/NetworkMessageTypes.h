/**
 * @file NetworkMessageTypes.h
 * @brief Canonical message identifiers shared with game-module protocol declarations.
 *
 * Value-only identifiers with no owned resources or thread affinity. The values
 * are the existing runtime identifiers; transport implementation remains in the host.
 */
#pragma once

#include <cstdint>

namespace Spark::Net
{
    enum class MessageType : uint16_t
    {
        // Connection
        Connect = 1,
        ConnectAccepted,
        ConnectRejected,
        Disconnect,
        Heartbeat,

        // Reliability
        Ack, ///< Acknowledges receipt of reliable messages (carries sequence + bitfield)

        // Replication
        EntitySpawn,
        EntityDestroy,
        EntityStateUpdate,
        EntityRPC,

        // Input
        ClientInput,
        InputAck,

        // Game
        ChatMessage,
        GameStateSync,
        MatchStart,
        MatchEnd,
        PlayerRespawn,
        ScoreUpdate,

        // Delta replication acknowledgement — client echo of the last applied
        // delta sequence. Deltas number their own per-connection sequence space
        // (DeltaSnapshotManager), distinct from the reliable-channel sequences
        // acknowledged by MessageType::Ack; the two must never be mixed.
        DeltaAck,

        // NET-100: first sealed client message; carries the player name and completes admission.
        ClientFinished,

        // Custom
        UserDefined = 1000
    };
} // namespace Spark::Net
