/**
 * @file EntityReplicator.cpp
 * @brief Implementation of dirty-tracked entity replication
 */

#include "EntityReplicator.h"
#include "../../Utils/Validate.h"

#include <bit>
#include <cstring>
#include <limits>

namespace Spark::Net
{

    // ============================================================================
    // Registration
    // ============================================================================

    void EntityReplicator::RegisterEntity(NetworkEntityID entityID, const ReplicatedFieldSet& fieldSet,
                                          FieldSerializer serializer, FieldDeserializer deserializer)
    {
        ReplicatedEntityEntry entry;
        entry.entityID = entityID;
        entry.fieldSet = fieldSet;
        entry.serializer = std::move(serializer);
        entry.deserializer = std::move(deserializer);

        m_entities[entityID] = std::move(entry);
        SPARK_LOG_DEBUG(Spark::LogCategory::Network, "EntityReplicator: registered entity %u (%u fields)", entityID,
                        fieldSet.GetFieldCount());
    }

    void EntityReplicator::UnregisterEntity(NetworkEntityID entityID)
    {
        SPARK_LOG_DEBUG(Spark::LogCategory::Network, "EntityReplicator: unregistered entity %u", entityID);
        m_entities.erase(entityID);
    }

    bool EntityReplicator::IsEntityRegistered(NetworkEntityID entityID) const
    {
        return m_entities.contains(entityID);
    }

    ReplicatedFieldSet* EntityReplicator::GetFieldSet(NetworkEntityID entityID)
    {
        auto it = m_entities.find(entityID);
        if (it == m_entities.end())
        {
            return nullptr;
        }
        return &it->second.fieldSet;
    }

    // ============================================================================
    // Packet Construction
    // ============================================================================

    bool EntityReplicator::WriteCreatePacket(NetworkEntityID entityID, std::vector<uint8_t>& buffer) const
    {
        auto it = m_entities.find(entityID);
        if (it == m_entities.end() || !it->second.serializer)
        {
            SPARK_LOG_WARN(Spark::LogCategory::Network, "WriteCreatePacket: entity %u not found or has no serializer",
                           entityID);
            return false;
        }

        const auto& entry = it->second;
        const uint8_t fieldCount = entry.fieldSet.GetFieldCount();
        if (fieldCount > MAX_REPLICATED_FIELDS)
        {
            SPARK_LOG_WARN(Spark::LogCategory::Network,
                           "WriteCreatePacket: entity %u has invalid field count %u (max %u)", entityID, fieldCount,
                           MAX_REPLICATED_FIELDS);
            return false;
        }

        constexpr size_t kHeaderSize = sizeof(uint32_t) + sizeof(uint8_t);
        if (buffer.size() > (std::numeric_limits<size_t>::max() - kHeaderSize))
        {
            SPARK_LOG_WARN(Spark::LogCategory::Network,
                           "WriteCreatePacket: buffer size overflow while writing header for entity %u", entityID);
            return false;
        }

        // Header: entityID + fieldCount
        const auto headerOffset = buffer.size();
        buffer.resize(headerOffset + kHeaderSize);
        std::memcpy(buffer.data() + headerOffset, &entityID, sizeof(uint32_t));
        buffer[headerOffset + sizeof(uint32_t)] = fieldCount;

        // Serialize every field (full state for new observers)
        for (uint8_t i = 0; i < fieldCount; ++i)
        {
            entry.serializer(i, buffer);
        }

        return true;
    }

    bool EntityReplicator::WriteUpdatePacket(NetworkEntityID entityID, std::vector<uint8_t>& buffer,
                                             FieldVisibility observerVisibility) const
    {
        auto it = m_entities.find(entityID);
        if (it == m_entities.end() || !it->second.serializer)
        {
            SPARK_LOG_WARN(Spark::LogCategory::Network, "WriteUpdatePacket: entity %u not found or has no serializer",
                           entityID);
            return false;
        }

        const auto& entry = it->second;
        const uint8_t fieldCount = entry.fieldSet.GetFieldCount();
        if (fieldCount > MAX_REPLICATED_FIELDS)
        {
            SPARK_LOG_WARN(Spark::LogCategory::Network,
                           "WriteUpdatePacket: entity %u has invalid field count %u (max %u)", entityID, fieldCount,
                           MAX_REPLICATED_FIELDS);
            return false;
        }

        // Build a combined visibility mask
        uint64_t visibleMask = entry.fieldSet.GetVisibilityMask(FieldVisibility::Public);
        if (observerVisibility != FieldVisibility::Public)
        {
            visibleMask |= entry.fieldSet.GetVisibilityMask(observerVisibility);
        }

        uint64_t dirtyMask = entry.fieldSet.GetDirtyMask() & visibleMask;
        if (fieldCount < MAX_REPLICATED_FIELDS)
        {
            dirtyMask &= ((1ULL << fieldCount) - 1ULL);
        }
        if (dirtyMask == 0)
        {
            return false; // Nothing to send for this observer
        }

        constexpr size_t kHeaderSize = sizeof(uint32_t) + sizeof(uint64_t);
        if (buffer.size() > (std::numeric_limits<size_t>::max() - kHeaderSize))
        {
            SPARK_LOG_WARN(Spark::LogCategory::Network,
                           "WriteUpdatePacket: buffer size overflow while writing header for entity %u", entityID);
            return false;
        }

        // Header: entityID + filtered dirty mask
        const auto headerOffset = buffer.size();
        buffer.resize(headerOffset + kHeaderSize);
        std::memcpy(buffer.data() + headerOffset, &entityID, sizeof(uint32_t));
        std::memcpy(buffer.data() + headerOffset + sizeof(uint32_t), &dirtyMask, sizeof(uint64_t));

        // Serialize only dirty+visible fields
        for (uint8_t i = 0; i < fieldCount; ++i)
        {
            if ((dirtyMask >> i) & 1ULL)
            {
                entry.serializer(i, buffer);
            }
        }

        return true;
    }

    // ============================================================================
    // Incoming Data
    // ============================================================================

    bool EntityReplicator::ProcessIncoming(const std::vector<uint8_t>& buffer, size_t& offset)
    {
        constexpr size_t headerBytes = sizeof(uint32_t) + sizeof(uint64_t);
        if (offset > buffer.size() || buffer.size() - offset < headerBytes)
        {
            return false;
        }

        size_t cursor = offset;
        uint32_t entityID = 0;
        std::memcpy(&entityID, buffer.data() + cursor, sizeof(entityID));
        cursor += sizeof(entityID);

        uint64_t dirtyMask = 0;
        std::memcpy(&dirtyMask, buffer.data() + cursor, sizeof(dirtyMask));
        cursor += sizeof(dirtyMask);

        auto it = m_entities.find(entityID);
        if (it == m_entities.end() || !it->second.deserializer)
        {
            return false;
        }

        auto& entry = it->second;
        const uint8_t fieldCount = entry.fieldSet.GetFieldCount();
        size_t fieldsLeft = static_cast<size_t>(std::popcount(dirtyMask));
        if (fieldCount > MAX_REPLICATED_FIELDS || (fieldCount < MAX_REPLICATED_FIELDS && (dirtyMask >> fieldCount)) ||
            fieldsLeft > buffer.size() - cursor)
        {
            return false;
        }

        for (uint8_t i = 0; i < fieldCount; ++i)
        {
            if ((dirtyMask >> i) & 1ULL)
            {
                // A successful callback consumes at least one byte. Preserve that
                // minimum for every remaining field, even if a callback overreports.
                --fieldsLeft;
                const size_t bytesRead = entry.deserializer(i, buffer, cursor);
                if (bytesRead == 0 || bytesRead > buffer.size() - cursor - fieldsLeft)
                {
                    return false;
                }
                cursor += bytesRead;
            }
        }

        offset = cursor;
        return true;
    }

    // ============================================================================
    // Dirty Management
    // ============================================================================

    std::vector<NetworkEntityID> EntityReplicator::GatherDirtyEntities() const
    {
        std::vector<NetworkEntityID> dirtyIDs;
        dirtyIDs.reserve(m_entities.size());

        for (const auto& [id, entry] : m_entities)
        {
            if (entry.fieldSet.IsAnyDirty())
            {
                dirtyIDs.push_back(id);
            }
        }

        return dirtyIDs;
    }

    void EntityReplicator::FlushDirty()
    {
        for (auto& [id, entry] : m_entities)
        {
            entry.fieldSet.ClearAllDirty();
        }
    }

    void EntityReplicator::FlushDirty(NetworkEntityID entityID)
    {
        auto it = m_entities.find(entityID);
        if (it != m_entities.end())
        {
            it->second.fieldSet.ClearAllDirty();
        }
    }

    size_t EntityReplicator::GetEntityCount() const
    {
        return m_entities.size();
    }

} // namespace Spark::Net
