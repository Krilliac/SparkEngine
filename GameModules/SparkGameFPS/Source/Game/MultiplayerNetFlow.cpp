/**
 * @file MultiplayerNetFlow.cpp
 * @brief FPSMultiplayerSystem NetworkManager message flow: handlers, input and snapshot codecs, net diagnostics
 */

#include "MultiplayerSystem.h"
#include <Spark/NativeNetwork.h>
#include "Core/FPSLog.h"

#include <algorithm>
#include <cmath>
#include <string>

namespace SparkFPS
{

    namespace
    {
        constexpr size_t kSnapshotHeaderSize = sizeof(uint32_t) + sizeof(uint16_t);
        constexpr size_t kSnapshotScoreSize = 4 * sizeof(uint32_t);
        constexpr size_t kSnapshotRecordSize = NetworkPlayerState::SerializedSize + kSnapshotScoreSize;
    } // namespace

    // ============================================================================
    // Snapshot Broadcast
    // ============================================================================

    void FPSMultiplayerSystem::SendStateSnapshot()
    {
        ++m_stateSequence;
        for (auto& [id, state] : m_playerStates)
        {
            state.sequenceNumber = m_stateSequence;
            auto inputIt = m_lastInputByPlayer.find(id);
            if (inputIt != m_lastInputByPlayer.end())
            {
                state.acknowledgedInputSequence = inputIt->second.sequenceNumber;
            }
            auto& history = m_remoteSnapshots[id];
            history.push_back(state);
            while (history.size() > kMaxSnapshotHistory)
            {
                history.pop_front();
            }
        }

        if (m_playerStates.size() > kMaxPlayers)
        {
            FPS_LOG_ERROR("FPSMultiplayerSystem: {} players exceed the {}-player batch", m_playerStates.size(),
                          kMaxPlayers);
            return;
        }

        std::vector<uint8_t> payload;
        payload.reserve(kSnapshotHeaderSize + m_playerStates.size() * kSnapshotRecordSize);
        Detail::WriteU32(payload, m_stateSequence);
        const auto count = static_cast<uint16_t>(m_playerStates.size());
        payload.push_back(static_cast<uint8_t>(count));
        payload.push_back(static_cast<uint8_t>(count >> 8));
        for (const auto& [id, state] : m_playerStates)
        {
            const std::vector<uint8_t> record = state.Serialize();
            payload.insert(payload.end(), record.begin(), record.end());
            const auto scoreIt = m_scores.find(id);
            const bool scored = scoreIt != m_scores.end();
            Detail::WriteU32(payload, scored ? scoreIt->second.kills : 0);
            Detail::WriteU32(payload, scored ? scoreIt->second.deaths : 0);
            Detail::WriteU32(payload, scored ? scoreIt->second.assists : 0);
            Detail::WriteU32(payload, scored ? static_cast<uint32_t>(scoreIt->second.score) : 0);
        }

        Spark::Net::NetworkMessage message;
        message.type = static_cast<Spark::Net::MessageType>(FPSMessageType::StateSnapshot);
        message.channel = Spark::Net::ChannelType::Unreliable;
        message.payload = std::move(payload);
        Spark::Net::NativeNetwork::SendToAll(message);
    }

    // ============================================================================
    // NetworkManager Message Flow
    // ============================================================================

    void FPSMultiplayerSystem::RegisterNetworkHandlers()
    {
        using Spark::Net::MessageType;
        using Spark::Net::NetworkMessage;

        // NetworkManager surfaces each admitted client once as a Connect event whose
        // senderID is the id it assigned.
        Spark::Net::NativeNetwork::RegisterHandler(MessageType::Connect,
                                                   [this](const NetworkMessage& message)
                                                   {
                                                       if (m_isServer && m_isActive &&
                                                           message.senderID != Spark::Net::INVALID_CLIENT &&
                                                           !m_playerStates.contains(message.senderID))
                                                       {
                                                           OnPlayerJoined(message.senderID);
                                                       }
                                                   });
        Spark::Net::NativeNetwork::RegisterHandler(MessageType::Disconnect, [this](const NetworkMessage& message)
                                                   { HandlePeerDisconnected(message.senderID); });
        Spark::Net::NativeNetwork::SetTimeoutHandler([this](Spark::Net::ClientID clientId)
                                                     { HandlePeerDisconnected(clientId); });
        Spark::Net::NativeNetwork::RegisterHandler(static_cast<MessageType>(FPSMessageType::PlayerInput),
                                                   [this](const NetworkMessage& message)
                                                   { HandleInputMessage(message); });
        Spark::Net::NativeNetwork::RegisterHandler(static_cast<MessageType>(FPSMessageType::StateSnapshot),
                                                   [this](const NetworkMessage& message)
                                                   { HandleSnapshotMessage(message); });
    }

    void FPSMultiplayerSystem::UnregisterNetworkHandlers()
    {
        using Spark::Net::MessageType;

        // Every observer above captures `this` and lives in this module image, and the
        // NetworkManager can outlive both (StopServer/Disconnect do not clear observers).
        // Remove them, and the timeout handler, when the session ends. NetworkManager
        // invokes copies, so this is safe from inside one of these callbacks.
        Spark::Net::NativeNetwork::SetTimeoutHandler(nullptr);
        Spark::Net::NativeNetwork::UnregisterHandler(MessageType::Connect);
        Spark::Net::NativeNetwork::UnregisterHandler(MessageType::Disconnect);
        Spark::Net::NativeNetwork::UnregisterHandler(static_cast<MessageType>(FPSMessageType::PlayerInput));
        Spark::Net::NativeNetwork::UnregisterHandler(static_cast<MessageType>(FPSMessageType::StateSnapshot));
    }

    void FPSMultiplayerSystem::HandlePeerDisconnected(uint32_t clientId)
    {
        if (!m_isActive)
        {
            return;
        }

        if (m_isServer)
        {
            // The host's own player is never removed by a peer event.
            if (clientId != m_localClientId && m_playerStates.contains(clientId))
            {
                OnPlayerLeft(clientId);
            }
            return;
        }

        // A client hears Disconnect only from its server endpoint: the session is over.
        FPS_CONSOLE("[FPSMultiplayer] Server closed the session", "INFO");
        Disconnect();
    }

    void FPSMultiplayerSystem::HandleInputMessage(const Spark::Net::NetworkMessage& message)
    {
        if (!m_isServer || !m_isActive)
        {
            return;
        }

        // senderID is stamped by NetworkManager from the admitted endpoint, never read off the wire.
        const uint32_t clientId = message.senderID;
        if (clientId == m_localClientId || !m_playerStates.contains(clientId))
        {
            return;
        }
        if (message.payload.size() != PlayerInput::SerializedSize)
        {
            return;
        }

        const auto budgetIt = m_inputBudget.find(clientId);
        if (budgetIt == m_inputBudget.end() || budgetIt->second + kInputBudgetEpsilon < kInputStep)
        {
            return;
        }

        // ApplyClientInput rejects non-finite, replayed and zero-sequence input; only an applied
        // input spends one step of the player's budget.
        const PlayerInput input = PlayerInput::Deserialize(message.payload.data(), message.payload.size());
        if (ApplyClientInput(clientId, input, kInputStep))
        {
            budgetIt->second = (std::max)(0.0f, budgetIt->second - kInputStep);
        }
    }

    void FPSMultiplayerSystem::HandleSnapshotMessage(const Spark::Net::NetworkMessage& message)
    {
        if (m_isServer || !m_isActive || m_localClientId == Spark::Net::INVALID_CLIENT)
        {
            return;
        }

        const std::vector<uint8_t>& payload = message.payload;
        uint32_t batch = 0;
        std::vector<NetworkPlayerState>& decodedStates = m_snapshotStates;
        std::vector<PlayerScore>& decodedScores = m_snapshotScores;
        if (!DecodeSnapshotBatch(payload.data(), payload.size(), batch, decodedStates, decodedScores))
        {
            return;
        }
        if (batch <= m_lastSnapshotBatch)
        {
            return;
        }
        m_lastSnapshotBatch = batch;

        for (size_t index = 0; index < decodedStates.size(); ++index)
        {
            const NetworkPlayerState& state = decodedStates[index];
            OnStateSnapshotReceived(state);

            auto [scoreIt, inserted] = m_scores.try_emplace(state.clientId);
            PlayerScore& score = scoreIt->second;
            if (inserted)
            {
                score.playerName = "Player_" + std::to_string(state.clientId);
            }
            score.clientId = state.clientId;
            score.kills = decodedScores[index].kills;
            score.deaths = decodedScores[index].deaths;
            score.assists = decodedScores[index].assists;
            score.score = decodedScores[index].score;
        }

        // The batch lists every player in the session; a remote player missing from it left.
        auto inBatch = [&](uint32_t clientId)
        {
            for (const NetworkPlayerState& state : decodedStates)
            {
                if (state.clientId == clientId)
                {
                    return true;
                }
            }
            return false;
        };
        for (auto it = m_playerStates.begin(); it != m_playerStates.end();)
        {
            if (it->first != m_localClientId && !inBatch(it->first))
            {
                const uint32_t departed = it->first;
                ++it;
                OnPlayerLeft(departed);
            }
            else
            {
                ++it;
            }
        }
        for (auto it = m_remoteSnapshots.begin(); it != m_remoteSnapshots.end();)
        {
            if (it->first != m_localClientId && !inBatch(it->first))
            {
                it = m_remoteSnapshots.erase(it);
            }
            else
            {
                ++it;
            }
        }
        for (auto it = m_scores.begin(); it != m_scores.end();)
        {
            if (it->first != m_localClientId && !inBatch(it->first))
            {
                it = m_scores.erase(it);
            }
            else
            {
                ++it;
            }
        }
    }

    // ============================================================================
    // Diagnostics
    // ============================================================================

    std::string FPSMultiplayerSystem::Console_GetStatus() const
    {
        std::string status = "FPSMultiplayer: ";
        if (!m_isActive)
        {
            status += "Inactive";
            return status;
        }

        if (m_isServer)
        {
            status += "Server";
        }
        else if (IsConnected())
        {
            status += "Client (connected, id " + std::to_string(m_localClientId) + ")";
        }
        else
        {
            status += "Client (connecting)";
        }
        status += " | Players: " + std::to_string(m_playerStates.size());
        status += " | Projectiles: " + std::to_string(m_projectiles.size());
        status += " | Tick: " + std::to_string(m_tickRate) + "Hz";
        status += " | Seq: " + std::to_string(m_stateSequence);
        const auto metrics = GetDebugMetrics();
        status += " | RTT: " +
                  (metrics.rttMeasured ? std::to_string(static_cast<int>(metrics.rttMs)) + "ms" : std::string("n/a"));
        status +=
            " | Loss: " + (metrics.lossMeasured ? std::to_string(static_cast<int>(metrics.packetLossPercent)) + "%"
                                                : std::string("n/a"));
        status += " | Corrections: " + std::to_string(metrics.correctionCount);
        return status;
    }

    FPSMultiplayerSystem::MultiplayerDebugMetrics FPSMultiplayerSystem::GetDebugMetrics() const
    {
        MultiplayerDebugMetrics out;
        out.correctionCount = m_correctionCount;
        // Only a connected client has a link to measure. NetworkManager's stats read 0 before the first
        // RTT sample and on a host, and a 0 must not be shown as a 0 ms / 0 % measurement.
        if (m_isServer || !IsConnected())
        {
            return out;
        }
        const auto& stats = Spark::Net::NativeNetwork::GetStats();
        out.rttMeasured = stats.ping > 0.0f;
        if (out.rttMeasured)
        {
            out.rttMs = stats.ping;
        }
        out.lossMeasured = stats.packetsReceived > 0;
        if (out.lossMeasured)
        {
            out.packetLossPercent = stats.packetLoss * 100.0f;
        }
        return out;
    }

} // namespace SparkFPS
