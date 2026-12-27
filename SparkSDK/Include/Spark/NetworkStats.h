/**
 * @file NetworkStats.h
 * @brief Read-only statistics snapshot returned by the host network service.
 */
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace Spark::Net
{
    struct NetworkStats
    {
        float ping = 0.0f;            ///< Round-trip time in ms
        float jitter = 0.0f;          ///< Ping variance in ms
        float packetLoss = 0.0f;      ///< 0.0 - 1.0
        uint64_t bytesSent = 0;       ///< Total bytes transmitted since connection.
        uint64_t bytesReceived = 0;   ///< Total bytes received since connection.
        uint32_t packetsSent = 0;     ///< Total UDP packets sent.
        uint32_t packetsReceived = 0; ///< Total UDP packets received.
        uint32_t packetsDropped = 0;  ///< Packets detected as lost (sequence gaps).
        uint32_t correctionCount = 0; ///< Number of client prediction corrections observed.
        uint32_t fullEntitySyncs = 0; ///< Initial full snapshots sent to admitted clients.
        float bandwidthUp = 0.0f;     ///< KB/s
        float bandwidthDown = 0.0f;   ///< KB/s

        /// NET-100: sealed frames dropped by SecureChannel::Open, indexed by OpenResult
        /// (Malformed, UnsupportedVersion, UnknownKeyEpoch, AuthenticationFailed, Replayed; [0] unused).
        std::array<uint32_t, 6> securityDrops{};
        uint64_t sealedFramesSent = 0;           ///< Successfully sent keyed non-handshake frames
        uint64_t sealedFramesReceived = 0;       ///< Authenticated and decoded non-handshake frames
        uint32_t plaintextFramesDropped = 0;     ///< Unframed, unknown-kind or out-of-state plaintext frames refused
        uint32_t unsealedSendsRefused = 0;       ///< Outgoing non-handshake messages with no SecureChannel to seal them
        uint32_t keyRotations = 0;               ///< Send-key rotations performed
        uint32_t handshakeFailures = 0;          ///< Handshakes refused or abandoned (either role)
        uint32_t handshakeResponsesComputed = 0; ///< Server: ClientHellos that reached RespondToClientHello
        uint32_t connectsRateLimited = 0;        ///< Server: unadmitted Connects dropped by ConnectRateLimiter
        uint32_t unadmittedSendsRefused = 0;     ///< Server: non-handshake sends refused to a non-Connected slot

        /// OPS-110: message-queue occupancy, read live by NetworkManager::GetStats (never part of a
        /// diagnostics snapshot). Depths are the queue sizes when the stats were read; peaks are the
        /// largest size since Initialize. Unreliable traffic is capped at kMaxQueuedMessages but
        /// reliable traffic is not, so a peak that keeps rising across a soak is unbounded growth.
        std::size_t incomingQueueDepth = 0;
        std::size_t outgoingQueueDepth = 0;
        std::size_t incomingQueuePeak = 0;
        std::size_t outgoingQueuePeak = 0;
    };
} // namespace Spark::Net
