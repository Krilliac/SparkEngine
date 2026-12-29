/**
 * @file DeltaSnapshotManager.cpp
 * @brief Implementation of per-connection delta snapshot tracking
 */

#include "DeltaSnapshotManager.h"
#include "../../Utils/Validate.h"

#include <algorithm>
#include <cstring>
#include <format>
#include <iterator>
#include <limits>

namespace Spark::Net
{
    namespace
    {
        /// Wrap-safe RFC 1982 serial comparison for 32-bit delta sequence numbers.
        constexpr bool IsDeltaSequenceNewer(uint32_t lhs, uint32_t rhs) noexcept
        {
            return lhs != rhs && static_cast<uint32_t>(lhs - rhs) < 0x80000000u;
        }
    } // namespace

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

    void DeltaSnapshotManager::RecordEntityState(uint32_t entityId, const std::vector<FieldSnapshot>& fields)
    {
        std::lock_guard lock(m_mutex);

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

        // Filter/cap fields to the uint16 wire field-count and data-size limits so counts
        // never wrap silently (e.g. 256 fields wrapping uint8_t to 0).
        constexpr size_t kMaxFieldsPerPacket = static_cast<size_t>((std::numeric_limits<uint16_t>::max)());
        constexpr size_t kMaxFieldBytes = static_cast<size_t>((std::numeric_limits<uint16_t>::max)());
        std::vector<const FieldSnapshot*> serializableFields;
        serializableFields.reserve((std::min)(changedFields.size(), kMaxFieldsPerPacket));
        for (const auto* field : changedFields)
        {
            if (serializableFields.size() >= kMaxFieldsPerPacket)
                break;
            if (field->serializedValue.size() > kMaxFieldBytes)
                continue;
            serializableFields.push_back(field);
        }

        if (serializableFields.empty())
        {
            return {};
        }

        // Assign a non-zero sequence number (0 is reserved for untracked updates).
        const uint32_t sequence = conn.nextSequence;
        conn.nextSequence = (conn.nextSequence == 0xFFFFFFFFu) ? 1u : (conn.nextSequence + 1u);

        // Build the packet: [uint32 entityId][uint32 sequence][uint16 fieldCount]{...}
        std::vector<uint8_t> packet;
        packet.reserve(64 + serializableFields.size() * 16);

        WriteToBuffer(packet, entityId);
        WriteToBuffer(packet, sequence);

        const auto fieldCount = static_cast<uint16_t>(serializableFields.size());
        WriteToBuffer(packet, fieldCount);

        for (const auto* field : serializableFields)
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
        pending.sentFields.reserve(serializableFields.size());

        for (const auto* field : serializableFields)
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
                if (IsDeltaSequenceNewer(oldestIt->first, it->first))
                {
                    oldestIt = it;
                }
            }
            conn.pendingDeltas.erase(oldestIt);
        }

        return packet;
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
        if (lastEntityIt != conn.lastAckedSequenceByEntity.end() &&
            !IsDeltaSequenceNewer(sequence, lastEntityIt->second))
        {
            conn.pendingDeltas.erase(pendingIt);
            return;
        }
        conn.lastAckedSequenceByEntity[entityId] = sequence;

        // Update the connection's overall highest acked sequence monotonically.
        if (conn.lastAckedSequence == 0 || IsDeltaSequenceNewer(sequence, conn.lastAckedSequence))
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
                      [entityId, sequence](const auto& pair)
                      {
                          return pair.second.entityId == entityId &&
                                 (pair.first == sequence || !IsDeltaSequenceNewer(pair.first, sequence));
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
