/**
 * @file DeltaSnapshotManager.cpp
 * @brief Implementation of per-connection delta snapshot tracking
 */

#include "DeltaSnapshotManager.h"
#include "NetworkSequence.h"
#include "NetworkWireLimits.h"
#include "../../Utils/Validate.h"

#include <algorithm>
#include <bitset>
#include <cstring>
#include <format>
#include <iterator>
#include <limits>

namespace Spark::Net
{
    // ========================================================================
    // FNV-1a Hash
    // ========================================================================

    uint64_t DeltaSnapshotManager::ComputeHash(const uint8_t* data, size_t size)
    {
        constexpr uint64_t FNV_OFFSET_BASIS = 14695981039346656037ULL;
        constexpr uint64_t FNV_PRIME = 1099511628211ULL;

        uint64_t hash = FNV_OFFSET_BASIS;
        for (size_t i = 0; i < size; ++i)
        {
            hash ^= static_cast<uint64_t>(data[i]);
            hash *= FNV_PRIME;
        }
        return hash;
    }

    // ========================================================================
    // Connection Lifecycle
    // ========================================================================

    void DeltaSnapshotManager::RegisterConnection(uint32_t connectionId)
    {
        std::lock_guard lock(m_mutex);

        // (Re)registration always starts from an empty baseline: a connection ID
        // reused after an unclean teardown must never inherit a previous peer's
        // acknowledged fields or pending deltas.
        ConnectionState state;
        state.connectionId = connectionId;
        m_connections[connectionId] = std::move(state);
        SPARK_LOG_DEBUG(Spark::LogCategory::Network, "DeltaSnapshotManager: registered connection %u", connectionId);
    }

    bool DeltaSnapshotManager::HasConnection(uint32_t connectionId) const
    {
        std::lock_guard lock(m_mutex);
        return m_connections.contains(connectionId);
    }

    void DeltaSnapshotManager::UnregisterConnection(uint32_t connectionId)
    {
        std::lock_guard lock(m_mutex);
        m_connections.erase(connectionId);
        SPARK_LOG_DEBUG(Spark::LogCategory::Network, "DeltaSnapshotManager: unregistered connection %u", connectionId);
    }

    // ========================================================================
    // State Recording
    // ========================================================================

    bool DeltaSnapshotManager::RecordEntityState(uint32_t entityId, const std::vector<FieldSnapshot>& fields)
    {
        std::lock_guard lock(m_mutex);

        // A field index is a byte. Ambiguous or unencodable snapshots must not
        // replace the previous complete record or produce a partial baseline.
        std::bitset<256> seen;
        if (fields.size() > seen.size())
        {
            return false;
        }
        for (const auto& field : fields)
        {
            if (seen.test(field.fieldIndex) || field.serializedValue.size() > (std::numeric_limits<uint16_t>::max)())
            {
                return false;
            }
            seen.set(field.fieldIndex);
        }

        // Store a copy with hashes precomputed
        auto& stored = m_currentEntityStates[entityId];
        stored.clear();
        stored.reserve(fields.size());

        for (const auto& field : fields)
        {
            FieldSnapshot snapshot;
            snapshot.fieldIndex = field.fieldIndex;
            snapshot.serializedValue = field.serializedValue;
            snapshot.initialized = true;

            // Compute hash from raw bytes so empty payloads and hash-0 values remain distinct.
            snapshot.valueHash = (field.valueHash != 0)
                                     ? field.valueHash
                                     : ComputeHash(field.serializedValue.data(), field.serializedValue.size());

            stored.push_back(std::move(snapshot));
        }
        return true;
    }

    // ========================================================================
    // Delta Building
    // ========================================================================

    /// @brief Helper to write a value into a byte buffer in little-endian order
    template <typename T> static void WriteToBuffer(std::vector<uint8_t>& buffer, const T& value)
    {
        static_assert(std::is_trivially_copyable_v<T>);
        const auto offset = buffer.size();
        buffer.resize(offset + sizeof(T));
        std::memcpy(buffer.data() + offset, &value, sizeof(T));
    }

    std::vector<uint8_t> DeltaSnapshotManager::BuildDeltaPacket(uint32_t connectionId, uint32_t entityId)
    {
        std::lock_guard lock(m_mutex);

        // Find the connection
        auto connIt = m_connections.find(connectionId);
        if (connIt == m_connections.end())
        {
            return {};
        }

        // Find the current entity state
        auto entityIt = m_currentEntityStates.find(entityId);
        if (entityIt == m_currentEntityStates.end())
        {
            return {};
        }

        auto& conn = connIt->second;
        const auto& currentFields = entityIt->second;

        // Get the last-acked fields for this entity on this connection
        const std::vector<FieldSnapshot>* ackedFields = nullptr;
        auto ackedIt = conn.ackedEntityFields.find(entityId);
        if (ackedIt != conn.ackedEntityFields.end())
        {
            ackedFields = &ackedIt->second;
        }

        // Compare each current field against the acked state
        std::vector<const FieldSnapshot*> changedFields;
        changedFields.reserve(currentFields.size());

        for (const auto& current : currentFields)
        {
            bool changed = true;

            if (ackedFields != nullptr)
            {
                // Look for this field index in the acked set
                for (const auto& acked : *ackedFields)
                {
                    if (acked.fieldIndex == current.fieldIndex)
                    {
                        // Require initialized flag plus both hash and exact byte equality
                        // to prevent hash-0 sentinel or collision suppression.
                        if (acked.initialized && acked.valueHash == current.valueHash &&
                            acked.serializedValue == current.serializedValue)
                        {
                            changed = false;
                        }
                        break;
                    }
                }
            }

            if (changed)
            {
                changedFields.push_back(&current);
            }
        }

        // Nothing changed — no packet needed
        if (changedFields.empty())
        {
            return {};
        }

        size_t wireSize = 2 * sizeof(uint32_t) + sizeof(uint16_t);
        for (const auto* field : changedFields)
        {
            const size_t fieldBytes = sizeof(uint8_t) + sizeof(uint16_t) + field->serializedValue.size();
            if (fieldBytes > MAX_NETWORK_MESSAGE_PAYLOAD_SIZE - wireSize)
            {
                return {};
            }
            wireSize += fieldBytes;
        }

        // Assign a non-zero sequence number (0 is reserved for untracked updates).
        const uint32_t sequence = conn.nextSequence;
        conn.nextSequence = NextReliableSequence(conn.nextSequence);

        // Build the packet: [uint32 entityId][uint32 sequence][uint16 fieldCount]{...}
        std::vector<uint8_t> packet;
        packet.reserve(wireSize);

        WriteToBuffer(packet, entityId);
        WriteToBuffer(packet, sequence);

        const auto fieldCount = static_cast<uint16_t>(changedFields.size());
        WriteToBuffer(packet, fieldCount);

        for (const auto* field : changedFields)
        {
            WriteToBuffer(packet, field->fieldIndex);

            const auto dataSize = static_cast<uint16_t>(field->serializedValue.size());
            WriteToBuffer(packet, dataSize);

            if (!field->serializedValue.empty())
            {
                packet.insert(packet.end(), field->serializedValue.begin(), field->serializedValue.end());
            }
        }

        // Record as pending for acknowledgement tracking
        PendingDelta pending;
        pending.sequence = sequence;
        pending.entityId = entityId;
        pending.sentFields.reserve(changedFields.size());

        for (const auto* field : changedFields)
        {
            pending.sentFields.push_back(*field);
        }

        conn.pendingDeltas[sequence] = std::move(pending);

        // Bound per-connection memory: drop oldest pending entries (wrap-safe) when
        // a silent client never echoes DeltaAck.
        while (conn.pendingDeltas.size() > kMaxPendingDeltasPerConnection)
        {
            auto oldestIt = conn.pendingDeltas.begin();
            for (auto it = std::next(oldestIt); it != conn.pendingDeltas.end(); ++it)
            {
                if (sequence - it->first > sequence - oldestIt->first)
                {
                    oldestIt = it;
                }
            }
            conn.pendingDeltas.erase(oldestIt);
        }

        return packet;
    }

    bool DeltaSnapshotManager::GetPendingFields(uint32_t connectionId, uint32_t entityId, size_t propertyCount,
                                                const std::vector<uint8_t>& record, uint32_t& sequence,
                                                std::vector<FieldSnapshot>& fields) const
    {
        constexpr size_t headerBytes = 2 * sizeof(uint32_t) + sizeof(uint16_t);
        constexpr size_t fieldHeader = sizeof(uint8_t) + sizeof(uint16_t);
        if (record.size() < headerBytes || record.size() > MAX_NETWORK_MESSAGE_PAYLOAD_SIZE)
        {
            return false;
        }

        uint32_t id = 0;
        uint32_t seq = 0;
        uint16_t count = 0;
        std::memcpy(&id, record.data(), sizeof(id));
        std::memcpy(&seq, record.data() + sizeof(id), sizeof(seq));
        std::memcpy(&count, record.data() + sizeof(id) + sizeof(seq), sizeof(count));
        if (id != entityId || seq == 0 || count == 0 || count > propertyCount ||
            count > (record.size() - headerBytes) / fieldHeader)
        {
            return false;
        }

        std::lock_guard lock(m_mutex);
        const auto connection = m_connections.find(connectionId);
        if (connection == m_connections.end())
        {
            return false;
        }
        const auto& pending = connection->second.pendingDeltas;
        const auto it = pending.find(seq);
        if (it == pending.end() || it->second.entityId != id || it->second.sentFields.size() != count)
        {
            return false;
        }

        size_t offset = headerBytes;
        for (const auto& field : it->second.sentFields)
        {
            if (record.size() - offset < fieldHeader || record[offset] != field.fieldIndex ||
                field.fieldIndex >= propertyCount)
            {
                return false;
            }
            uint16_t length = 0;
            std::memcpy(&length, record.data() + offset + sizeof(uint8_t), sizeof(length));
            offset += fieldHeader;
            const auto& bytes = field.serializedValue;
            if (length != bytes.size() || length > record.size() - offset ||
                !std::equal(bytes.begin(), bytes.end(), record.data() + offset))
            {
                return false;
            }
            offset += length;
        }
        if (offset != record.size())
        {
            return false;
        }

        fields = it->second.sentFields;
        sequence = seq;
        return true;
    }

    // ========================================================================
    // Acknowledgement
    // ========================================================================

    void DeltaSnapshotManager::AcknowledgeSequence(uint32_t connectionId, uint32_t sequence)
    {
        std::lock_guard lock(m_mutex);

        auto connIt = m_connections.find(connectionId);
        if (connIt == m_connections.end())
        {
            return;
        }

        auto& conn = connIt->second;

        // Find the pending delta for this sequence
        auto pendingIt = conn.pendingDeltas.find(sequence);
        if (pendingIt == conn.pendingDeltas.end())
        {
            return;
        }

        const auto& pending = pendingIt->second;
        const uint32_t entityId = pending.entityId;

        // Ignore stale or out-of-order ACKs for this entity so its baseline never regresses.
        const auto lastEntityIt = conn.lastAckedSequenceByEntity.find(entityId);
        if (lastEntityIt != conn.lastAckedSequenceByEntity.end() && !SeqGreaterThan32(sequence, lastEntityIt->second))
        {
            conn.pendingDeltas.erase(pendingIt);
            return;
        }
        conn.lastAckedSequenceByEntity[entityId] = sequence;

        // Update the connection's overall highest acked sequence monotonically.
        if (conn.lastAckedSequence == 0 || SeqGreaterThan32(sequence, conn.lastAckedSequence))
        {
            conn.lastAckedSequence = sequence;
        }

        // Merge the acknowledged fields into the connection's acked entity state.
        // For each field in the pending delta, update (or insert) the acked snapshot.
        auto& ackedFields = conn.ackedEntityFields[entityId];

        for (const auto& sentField : pending.sentFields)
        {
            bool found = false;
            for (auto& acked : ackedFields)
            {
                if (acked.fieldIndex == sentField.fieldIndex)
                {
                    acked.serializedValue = sentField.serializedValue;
                    acked.valueHash = sentField.valueHash;
                    acked.initialized = true;
                    found = true;
                    break;
                }
            }

            if (!found)
            {
                FieldSnapshot copy = sentField;
                copy.initialized = true;
                ackedFields.push_back(std::move(copy));
            }
        }

        // Remove older pending deltas ONLY for this same entityId so sibling entities'
        // unmerged pending deltas on earlier sequences are preserved.
        std::erase_if(conn.pendingDeltas,
                      [entityId, sequence](const auto& pair) {
                          return pair.second.entityId == entityId &&
                                 (pair.first == sequence || !SeqGreaterThan32(pair.first, sequence));
                      });
    }

    // ========================================================================
    // Queries
    // ========================================================================

    size_t DeltaSnapshotManager::GetPendingDeltaCount(uint32_t connectionId) const
    {
        std::lock_guard lock(m_mutex);

        auto it = m_connections.find(connectionId);
        if (it == m_connections.end())
        {
            return 0;
        }
        return it->second.pendingDeltas.size();
    }

    std::string DeltaSnapshotManager::Console_GetStatus() const
    {
        std::lock_guard lock(m_mutex);

        std::string status;
        status += std::format("DeltaSnapshotManager: {} connections, {} entities tracked\n", m_connections.size(),
                              m_currentEntityStates.size());

        for (const auto& [connId, conn] : m_connections)
        {
            status += std::format("  Connection {}: lastAcked={}, pending={}, entities={}\n", connId,
                                  conn.lastAckedSequence, conn.pendingDeltas.size(), conn.ackedEntityFields.size());
        }

        return status;
    }

    // ========================================================================
    // Shutdown
    // ========================================================================

    void DeltaSnapshotManager::Shutdown()
    {
        std::lock_guard lock(m_mutex);
        m_connections.clear();
        m_currentEntityStates.clear();
    }

} // namespace Spark::Net
