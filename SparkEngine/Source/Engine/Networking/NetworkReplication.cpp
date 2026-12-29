/**
 * @file NetworkReplication.cpp
 * @brief Entity replication methods for NetworkManager
 *
 * Extracted from NetworkManager.cpp — implements entity registration,
 * property dirty-tracking, serialization/deserialization, and replication updates.
 */

#include "NetworkManager.h"
#include "ConnectionScopeFilter.h"
#include "DeltaSnapshotManager.h"
#include "../../Utils/Assert.h"
#include "../../Utils/Validate.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

#ifdef SendMessage
#undef SendMessage
#endif

using namespace DirectX;
namespace Spark::Net
{

    namespace
    {
        bool IsFiniteVector(const XMFLOAT3& value) noexcept
        {
            return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
        }

        // Serializes an entity's state without touching m_replicatedEntities.
        // Each property value is length-framed with a uint16_t byte count so
        // unknown properties and unknown-entity placeholders skip cleanly
        // without desyncing the stream. Callers that hold m_replicationMutex
        // use this directly; locking wrappers must not call SerializeEntityState
        // while holding the mutex (non-recursive).
        void SerializeEntityStateUnlocked(uint32_t networkID, const ReplicatedEntity& entity, NetBuffer& outBuffer,
                                          const std::vector<bool>* includePropertyMask = nullptr)
        {
            outBuffer.WriteUint32(networkID);
            outBuffer.WriteVector3(entity.position);
            outBuffer.WriteVector3(entity.rotation);
            outBuffer.WriteVector3(entity.velocity);

            struct FramedProperty
            {
                std::string name;
                uint8_t type = 0;
                std::vector<uint8_t> valueBytes;
            };

            std::vector<FramedProperty> framedProps;
            framedProps.reserve(entity.properties.size());
            constexpr size_t kMaxPropCount = static_cast<size_t>((std::numeric_limits<uint16_t>::max)());
            constexpr size_t kMaxValueBytes = static_cast<size_t>((std::numeric_limits<uint16_t>::max)());

            for (size_t i = 0; i < entity.properties.size() && framedProps.size() < kMaxPropCount; ++i)
            {
                const auto& prop = entity.properties[i];
                const bool shouldInclude = includePropertyMask
                                               ? (i < includePropertyMask->size() && (*includePropertyMask)[i])
                                               : (prop.dirty || entity.needsFullSync);
                if (!shouldInclude)
                    continue;

                NetBuffer valueBuf;
                if (prop.serialize)
                {
                    prop.serialize(valueBuf);
                }
                const auto& bytes = valueBuf.GetData();
                if (bytes.size() > kMaxValueBytes)
                {
                    SPARK_LOG_WARN(Spark::LogCategory::Network,
                                   "SerializeEntityStateUnlocked: property '%s' on netID=%u exceeds uint16 frame limit "
                                   "(%zu bytes); skipping",
                                   prop.name.c_str(), networkID, bytes.size());
                    continue;
                }

                FramedProperty fp;
                fp.name = prop.name;
                fp.type = static_cast<uint8_t>(prop.type);
                fp.valueBytes = bytes;
                framedProps.push_back(std::move(fp));
            }

            outBuffer.WriteUint16(static_cast<uint16_t>(framedProps.size()));
            for (const auto& fp : framedProps)
            {
                outBuffer.WriteString(fp.name);
                outBuffer.WriteUint8(fp.type);
                outBuffer.WriteUint16(static_cast<uint16_t>(fp.valueBytes.size()));
                if (!fp.valueBytes.empty())
                {
                    outBuffer.WriteBytes(fp.valueBytes.data(), fp.valueBytes.size());
                }
            }
        }

        // Extract sequence and changed field-index mask from a DeltaSnapshotManager packet:
        // [uint32 entityId][uint32 sequence][uint16 fieldCount]{ [uint8 fieldIndex][uint16 dataSize][data...] }...
        bool ParseDeltaRecordHeader(const std::vector<uint8_t>& deltaRecord, size_t propertyCount,
                                    uint32_t& outSequence, std::vector<bool>& outIncludeMask)
        {
            constexpr size_t kHeaderBytes = sizeof(uint32_t) + sizeof(uint32_t) + sizeof(uint16_t);
            if (deltaRecord.size() < kHeaderBytes)
                return false;

            std::memcpy(&outSequence, deltaRecord.data() + sizeof(uint32_t), sizeof(outSequence));
            uint16_t fieldCount = 0;
            std::memcpy(&fieldCount, deltaRecord.data() + 2 * sizeof(uint32_t), sizeof(fieldCount));

            constexpr size_t fieldHeader = sizeof(uint8_t) + sizeof(uint16_t);
            if (fieldCount > (deltaRecord.size() - kHeaderBytes) / fieldHeader)
            {
                return false;
            }
            outIncludeMask.assign(propertyCount, false);
            size_t offset = kHeaderBytes;
            for (uint16_t i = 0; i < fieldCount; ++i)
            {
                if (deltaRecord.size() - offset < fieldHeader)
                {
                    return false;
                }
                const uint8_t fieldIndex = deltaRecord[offset];
                offset += sizeof(uint8_t);
                uint16_t dataSize = 0;
                std::memcpy(&dataSize, deltaRecord.data() + offset, sizeof(dataSize));
                offset += sizeof(uint16_t);
                if (dataSize > deltaRecord.size() - offset)
                    return false;
                offset += dataSize;
                if (fieldIndex < outIncludeMask.size())
                {
                    outIncludeMask[fieldIndex] = true;
                }
            }
            return offset == deltaRecord.size();
        }
    } // namespace

    // --------------------------------------------------------------------------
    // Entity Replication
    // --------------------------------------------------------------------------

    uint32_t NetworkManager::RegisterReplicatedEntity(const ReplicatedEntity& entity)
    {
        std::lock_guard<std::recursive_mutex> apiLock(m_apiMutex);
        uint32_t netID = m_nextNetworkID.fetch_add(1, std::memory_order_relaxed);

        // Read role first (respects lock order: m_stateMutex before m_replicationMutex)
        NetworkRole role = GetRole();

        {
            std::lock_guard<std::mutex> lock(m_replicationMutex);
            m_replicatedEntities[netID] = entity;
            m_replicatedEntities[netID].networkID = netID;
            m_replicatedEntities[netID].needsFullSync = true;
            ++m_replicationMutationEpoch;
        }
        SPARK_LOG_INFO(Spark::LogCategory::Network, "Entity registered: netID=%u type='%s' owner=%u", netID,
                       entity.entityType.c_str(), entity.ownerID);

        // Notify clients about the new entity (server only)
        if (role == NetworkRole::Server)
        {
            NetworkMessage msg;
            msg.type = MessageType::EntitySpawn;
            msg.channel = ChannelType::Reliable;

            NetBuffer buf;
            buf.WriteUint32(netID);
            buf.WriteUint32(entity.ownerID);
            buf.WriteString(entity.entityType);
            buf.WriteVector3(entity.position);
            buf.WriteVector3(entity.rotation);
            msg.payload = buf.GetData();
            SendToAll(msg);
        }

        return netID;
    }

    void NetworkManager::UnregisterReplicatedEntity(uint32_t networkID)
    {
        std::lock_guard<std::recursive_mutex> apiLock(m_apiMutex);
        // Read role before replication lock (respects lock order)
        NetworkRole role = GetRole();

        {
            std::lock_guard<std::mutex> lock(m_replicationMutex);
            auto it = m_replicatedEntities.find(networkID);
            if (it == m_replicatedEntities.end())
                return;

            SPARK_LOG_INFO(Spark::LogCategory::Network, "Entity unregistered: netID=%u", networkID);
            m_replicatedEntities.erase(it);
            ++m_replicationMutationEpoch;
        }

        // Notify clients after releasing m_replicationMutex to avoid
        // holding it during network I/O (SendToAll acquires m_queueMutex).
        if (role == NetworkRole::Server)
        {
            NetworkMessage msg;
            msg.type = MessageType::EntityDestroy;
            msg.channel = ChannelType::Reliable;

            NetBuffer buf;
            buf.WriteUint32(networkID);
            msg.payload = buf.GetData();
            SendToAll(msg);
        }
    }

    void NetworkManager::MarkPropertyDirty(uint32_t networkID, const std::string& propertyName)
    {
        std::lock_guard<std::recursive_mutex> apiLock(m_apiMutex);
        std::lock_guard<std::mutex> lock(m_replicationMutex);
        auto it = m_replicatedEntities.find(networkID);
        if (it == m_replicatedEntities.end())
            return;
        for (auto& prop : it->second.properties)
        {
            if (prop.name == propertyName)
            {
                prop.dirty = true;
                ++m_replicationMutationEpoch;
                break;
            }
        }
    }

    std::optional<ReplicatedEntity> NetworkManager::GetReplicatedEntitySnapshot(uint32_t networkID) const
    {
        std::lock_guard<std::recursive_mutex> apiLock(m_apiMutex);
        std::lock_guard<std::mutex> lock(m_replicationMutex);
        auto it = m_replicatedEntities.find(networkID);
        if (it == m_replicatedEntities.end())
            return std::nullopt;
        return it->second;
    }

    bool NetworkManager::UpdateReplicatedEntity(uint32_t networkID, const ReplicatedEntityUpdate& update)
    {
        std::lock_guard<std::recursive_mutex> apiLock(m_apiMutex);
        std::lock_guard<std::mutex> lock(m_replicationMutex);
        auto it = m_replicatedEntities.find(networkID);
        if (it == m_replicatedEntities.end())
            return false;

        auto& entity = it->second;
        if (update.position)
            entity.position = *update.position;
        if (update.rotation)
            entity.rotation = *update.rotation;
        if (update.velocity)
            entity.velocity = *update.velocity;
        if (update.areaId)
            entity.areaId = *update.areaId;
        if (update.needsFullSync)
            entity.needsFullSync = *update.needsFullSync;
        ++m_replicationMutationEpoch;
        return true;
    }

    void NetworkManager::SendFullEntitySync(ClientID targetClient)
    {
        std::unique_lock<std::recursive_mutex> apiLock(m_apiMutex);
        const uint64_t lifecycleEpoch = m_lifecycleEpoch;
        if (GetRole() != NetworkRole::Server)
            return;

        // A rejected/pending endpoint is never entitled to an entity walk. This
        // guard also keeps accidental callers from turning rejection traffic
        // into O(connects * replicated-entities) CPU amplification.
        {
            std::lock_guard<std::mutex> clientsLock(m_clientsMutex);
            const auto target = m_clients.find(targetClient);
            if (target == m_clients.end() || target->second.state != ConnectionState::Connected)
            {
                return; // unknown, or still Securing (NET-100): no entity walk before admission
            }
        }

        ++m_stats.fullEntitySyncs;

        auto& scopeFilter = ConnectionScopeFilter::GetInstance();
        std::vector<ReplicatedEntity> entities;
        {
            std::lock_guard<std::mutex> lock(m_replicationMutex);
            entities.reserve(m_replicatedEntities.size());
            for (const auto& [netID, entity] : m_replicatedEntities)
                entities.push_back(entity);
        }
        SPARK_LOG_DEBUG(Spark::LogCategory::Network, "Sending full entity sync to client %u (%zu entities)",
                        targetClient, entities.size());
        for (const auto& entity : entities)
        {
            const uint32_t netID = entity.networkID;
            // Per-connection interest filter: skip entities outside the client's scope.
            // If no scope is set for this client, IsEntityInScope returns true (see-all default).
            if (!scopeFilter.IsEntityInScope(targetClient, entity.position, entity.areaId, entity.teamMask,
                                             entity.visibilityMask))
            {
                continue;
            }

            // Send spawn message
            NetworkMessage spawnMsg;
            spawnMsg.type = MessageType::EntitySpawn;
            spawnMsg.channel = ChannelType::Reliable;

            NetBuffer spawnBuf;
            spawnBuf.WriteUint32(netID);
            spawnBuf.WriteUint32(entity.ownerID);
            spawnBuf.WriteString(entity.entityType);
            spawnBuf.WriteVector3(entity.position);
            spawnBuf.WriteVector3(entity.rotation);
            spawnMsg.payload = spawnBuf.GetData();
            SendToClient(targetClient, spawnMsg);

            // Send state update with properties
            NetworkMessage stateMsg;
            stateMsg.type = MessageType::EntityStateUpdate;
            stateMsg.channel = ChannelType::Reliable;

            NetBuffer stateBuf;
            apiLock.unlock();
            try
            {
                // Property serializers are application callbacks. The entity is
                // a value snapshot, so no manager lock is needed while they run.
                SerializeEntityStateUnlocked(netID, entity, stateBuf);
            }
            catch (...)
            {
                apiLock.lock();
                throw;
            }
            apiLock.lock();
            if (m_lifecycleEpoch != lifecycleEpoch)
                return;
            stateMsg.payload = stateBuf.GetData();
            SendToClient(targetClient, stateMsg);
        }
    }

    void NetworkManager::SerializeEntityState(uint32_t networkID, NetBuffer& outBuffer) const
    {
        std::unique_lock<std::recursive_mutex> apiLock(m_apiMutex);
        ReplicatedEntity entity;
        {
            std::lock_guard<std::mutex> lock(m_replicationMutex);
            auto it = m_replicatedEntities.find(networkID);
            if (it == m_replicatedEntities.end())
                return;
            entity = it->second;
        }

        apiLock.unlock();
        SerializeEntityStateUnlocked(networkID, entity, outBuffer);
    }

    void NetworkManager::DeserializeEntityState(NetBuffer& inBuffer)
    {
        TryDeserializeEntityState(inBuffer, false);
    }

    bool NetworkManager::TryDeserializeEntityState(NetBuffer& inBuffer, bool exactFrame)
    {
        std::unique_lock<std::recursive_mutex> apiLock(m_apiMutex);
        const uint64_t lifecycleEpoch = m_lifecycleEpoch;
        if (exactFrame && !IsNetworkPayloadSizeValid(inBuffer.RemainingBytes()))
        {
            return false;
        }
        uint32_t networkID = inBuffer.ReadUint32();
        if (inBuffer.HasError())
        {
            SPARK_LOG_WARN(Spark::LogCategory::Network, "DeserializeEntityState: malformed packet (no networkID)");
            return false;
        }

        // Validate the whole transform before touching any entity: a truncated
        // packet must not zero an entity and a NaN/Inf must never reach
        // interpolation, physics or rendering.
        const XMFLOAT3 position = inBuffer.ReadVector3();
        const XMFLOAT3 rotation = inBuffer.ReadVector3();
        const XMFLOAT3 velocity = inBuffer.ReadVector3();
        if (inBuffer.HasError())
        {
            SPARK_LOG_WARN(Spark::LogCategory::Network, "DeserializeEntityState: truncated transform for netID=%u",
                           networkID);
            return false;
        }
        if (!IsFiniteVector(position) || !IsFiniteVector(rotation) || !IsFiniteVector(velocity))
        {
            SPARK_LOG_WARN(Spark::LogCategory::Network, "DeserializeEntityState: non-finite transform for netID=%u",
                           networkID);
            return false;
        }

        // Parse and validate every length-framed property BEFORE committing any
        // placeholder creation or entity mutation so truncated/corrupt streams
        // never partially mutate state or desync subsequent fields.
        const uint16_t propCount = inBuffer.ReadUint16();
        if (inBuffer.HasError())
        {
            SPARK_LOG_WARN(Spark::LogCategory::Network, "DeserializeEntityState: truncated packet for netID=%u",
                           networkID);
            return false;
        }

        // Every property needs a name length, a type and a value length,
        // even when both the name and the value are empty.
        constexpr size_t minPropertyBytes = 2 * sizeof(uint16_t) + sizeof(uint8_t);
        if (propCount > inBuffer.RemainingBytes() / minPropertyBytes ||
            propCount > MAX_NETWORK_MESSAGE_PAYLOAD_SIZE / minPropertyBytes)
        {
            return false;
        }

        struct ParsedProperty
        {
            std::string name;
            uint8_t type = 0;
            std::vector<uint8_t> valueBytes;
        };

        std::vector<ParsedProperty> parsedProperties;
        parsedProperties.reserve((std::min)(static_cast<size_t>(propCount), size_t{64}));
        for (uint16_t i = 0; i < propCount; ++i)
        {
            ParsedProperty prop;
            prop.name = inBuffer.ReadString();
            prop.type = inBuffer.ReadUint8();
            const uint16_t valueLen = inBuffer.ReadUint16();
            if (inBuffer.HasError() || prop.type > static_cast<uint8_t>(ReplicatedProperty::Type::Bool) ||
                static_cast<size_t>(valueLen) > inBuffer.RemainingBytes())
            {
                SPARK_LOG_WARN(Spark::LogCategory::Network,
                               "DeserializeEntityState: truncated/malformed property %u/%u for netID=%u", i, propCount,
                               networkID);
                return false;
            }
            if (valueLen > 0)
            {
                prop.valueBytes.resize(valueLen);
                inBuffer.ReadBytes(prop.valueBytes.data(), valueLen);
                if (inBuffer.HasError())
                {
                    SPARK_LOG_WARN(Spark::LogCategory::Network,
                                   "DeserializeEntityState: read error on property %u/%u for netID=%u", i, propCount,
                                   networkID);
                    return false;
                }
            }
            parsedProperties.push_back(std::move(prop));
        }
        if (inBuffer.HasError() || (exactFrame && inBuffer.RemainingBytes() != 0))
        {
            return false;
        }

        {
            std::lock_guard<std::mutex> lock(m_replicationMutex);
            auto it = m_replicatedEntities.find(networkID);
            if (it == m_replicatedEntities.end())
            {
                // Entity not known locally -- create a placeholder, but never past the
                // cap: every unique ID would otherwise add a permanent map entry.
                if (m_replicatedEntities.size() >= kMaxReplicatedEntities)
                {
                    m_droppedIncomingMessages.fetch_add(1, std::memory_order_relaxed);
                    SPARK_LOG_DEBUG(Spark::LogCategory::Network,
                                    "Dropping state for unknown entity netID=%u: %zu entities tracked (cap %zu)",
                                    networkID, m_replicatedEntities.size(), kMaxReplicatedEntities);
                    return false;
                }
                // Trace, not Debug: one line per unknown entity, and a peer controls how many arrive.
                SPARK_LOG_TRACE(Spark::LogCategory::Network, "Creating placeholder for unknown entity netID=%u",
                                networkID);
                ReplicatedEntity placeholder;
                placeholder.networkID = networkID;
                placeholder.position = position;
                placeholder.rotation = rotation;
                placeholder.velocity = velocity;
                placeholder.lastUpdateTime = m_serverTime;
                m_replicatedEntities[networkID] = std::move(placeholder);
                ++m_replicationMutationEpoch;
                return true;
            }

            auto& entity = it->second;
            entity.position = position;
            entity.rotation = rotation;
            entity.velocity = velocity;
            entity.lastUpdateTime = m_serverTime;
            ++m_replicationMutationEpoch;
        }

        for (const auto& parsed : parsedProperties)
        {
            std::function<void(NetBuffer&)> deserialize;
            {
                std::lock_guard<std::mutex> lock(m_replicationMutex);
                auto entityIt = m_replicatedEntities.find(networkID);
                if (entityIt != m_replicatedEntities.end())
                {
                    for (const auto& prop : entityIt->second.properties)
                    {
                        if (prop.name == parsed.name && prop.deserialize)
                        {
                            deserialize = prop.deserialize;
                            break;
                        }
                    }
                }
            }
            if (deserialize)
            {
                NetBuffer valueBuf;
                if (!parsed.valueBytes.empty())
                {
                    valueBuf.WriteBytes(parsed.valueBytes.data(), parsed.valueBytes.size());
                }
                apiLock.unlock();
                try
                {
                    deserialize(valueBuf);
                }
                catch (...)
                {
                    apiLock.lock();
                    throw;
                }
                apiLock.lock();
                if (m_lifecycleEpoch != lifecycleEpoch || valueBuf.HasError())
                {
                    return false;
                }
            }
        }
        return true;
    }

    // --------------------------------------------------------------------------
    // UpdateReplication
    // --------------------------------------------------------------------------

    bool NetworkManager::UpdateReplication(float deltaTime, uint64_t lifecycleEpoch)
    {
        std::unique_lock<std::recursive_mutex> apiLock(m_apiMutex);
        if (GetRole() != NetworkRole::Server)
            return true;

        m_replicationTimer += deltaTime;
        if (m_replicationTimer < m_replicationInterval)
            return true;
        m_replicationTimer = 0.0f;

        auto& deltaManager = DeltaSnapshotManager::GetInstance();
        auto& scopeFilter = ConnectionScopeFilter::GetInstance();

        // Work from value snapshots so application serializers can run with no
        // NetworkManager/container lock held. A callback is then free to wait
        // for another thread using any public networking API.
        std::vector<ReplicatedEntity> entities;
        {
            std::lock_guard<std::mutex> replicationLock(m_replicationMutex);
            entities.reserve(m_replicatedEntities.size());
            for (const auto& [netID, entity] : m_replicatedEntities)
                entities.push_back(entity);
        }

        for (const auto& entity : entities)
        {
            const uint32_t netID = entity.networkID;
            bool hasDirty = entity.needsFullSync;
            if (!hasDirty)
            {
                for (const auto& prop : entity.properties)
                {
                    if (prop.dirty)
                    {
                        hasDirty = true;
                        break;
                    }
                }
            }

            const uint64_t mutationEpochBeforeCallbacks = m_replicationMutationEpoch;
            if (hasDirty)
            {
                // Record the complete current property set into DeltaSnapshotManager so
                // per-connection baselines never lose unacknowledged updates when a UDP
                // packet drops or when an out-of-scope client later enters scope.
                std::vector<FieldSnapshot> fieldSnapshots;
                const size_t trackedPropCount = (std::min)(entity.properties.size(), size_t{256});
                fieldSnapshots.reserve(trackedPropCount);

                for (size_t i = 0; i < trackedPropCount; ++i)
                {
                    const auto& prop = entity.properties[i];
                    FieldSnapshot fs;
                    fs.fieldIndex = static_cast<uint8_t>(i);
                    if (prop.serialize)
                    {
                        // Property serializers are application callbacks: run
                        // them with the API lock completely released.
                        NetBuffer fieldBuf;
                        apiLock.unlock();
                        try
                        {
                            prop.serialize(fieldBuf);
                        }
                        catch (...)
                        {
                            apiLock.lock();
                            throw;
                        }
                        apiLock.lock();
                        if (m_lifecycleEpoch != lifecycleEpoch)
                            return false;
                        fs.serializedValue = fieldBuf.GetData();
                    }
                    fieldSnapshots.push_back(std::move(fs));
                }

                deltaManager.RecordEntityState(netID, fieldSnapshots);
            }

            // Snapshot admitted (Connected) clients once so we can apply per-connection
            // interest filtering and per-connection delta baselines.
            const std::vector<ClientID> connectedClients = GetConnectedClientIDs();

            if (entity.needsFullSync)
            {
                NetBuffer serializedState;
                apiLock.unlock();
                try
                {
                    SerializeEntityStateUnlocked(netID, entity, serializedState);
                }
                catch (...)
                {
                    apiLock.lock();
                    throw;
                }
                apiLock.lock();
                if (m_lifecycleEpoch != lifecycleEpoch)
                    return false;
                const std::vector<uint8_t> payload = serializedState.GetData();

                for (ClientID clientId : connectedClients)
                {
                    if (!scopeFilter.IsEntityInScope(clientId, entity.position, entity.areaId, entity.teamMask,
                                                     entity.visibilityMask))
                    {
                        continue;
                    }
                    NetworkMessage msg;
                    msg.type = MessageType::EntityStateUpdate;
                    msg.channel = ChannelType::Reliable;
                    msg.payload = payload;
                    SendToClient(clientId, msg);
                }
            }
            else if (hasDirty || !entity.properties.empty())
            {
                // Per-connection delta sync: compare each in-scope client's acknowledged
                // baseline against the current recorded state so clients that missed a
                // dropped unreliable packet or were out-of-scope when prop.dirty cleared
                // still converge without permanent update loss.
                for (ClientID clientId : connectedClients)
                {
                    if (!scopeFilter.IsEntityInScope(clientId, entity.position, entity.areaId, entity.teamMask,
                                                     entity.visibilityMask))
                    {
                        continue;
                    }

                    uint32_t deltaSequence = 0;
                    std::vector<bool> includeMask;
                    const std::vector<uint8_t> deltaRecord = deltaManager.BuildDeltaPacket(clientId, netID);
                    const bool hasDelta =
                        !deltaRecord.empty() &&
                        ParseDeltaRecordHeader(deltaRecord, entity.properties.size(), deltaSequence, includeMask);

                    if (!hasDelta && !hasDirty)
                    {
                        continue;
                    }

                    NetBuffer clientStateBuf;
                    const std::vector<bool>* maskPtr = hasDelta ? &includeMask : nullptr;
                    apiLock.unlock();
                    try
                    {
                        SerializeEntityStateUnlocked(netID, entity, clientStateBuf, maskPtr);
                    }
                    catch (...)
                    {
                        apiLock.lock();
                        throw;
                    }
                    apiLock.lock();
                    if (m_lifecycleEpoch != lifecycleEpoch)
                        return false;

                    NetworkMessage msg;
                    msg.type = MessageType::EntityStateUpdate;
                    msg.channel = ChannelType::Unreliable;
                    msg.sequence = hasDelta ? deltaSequence : 0u;
                    msg.payload = clientStateBuf.GetData();
                    SendToClient(clientId, msg);
                }
            }

            if (hasDirty && m_replicationMutationEpoch == mutationEpochBeforeCallbacks)
            {
                std::lock_guard<std::mutex> replicationLock(m_replicationMutex);
                auto live = m_replicatedEntities.find(netID);
                if (live != m_replicatedEntities.end())
                {
                    live->second.needsFullSync = false;
                    for (auto& prop : live->second.properties)
                        prop.dirty = false;
                }
            }
        }
        return true;
    }

    // --------------------------------------------------------------------------
    // Per-connection interest management
    // --------------------------------------------------------------------------

    void NetworkManager::SetClientScope(ClientID client, const XMFLOAT3& position, float radius, uint32_t areaId,
                                        uint32_t teamMask, uint32_t visibilityMask)
    {
        std::lock_guard<std::recursive_mutex> apiLock(m_apiMutex);
        ConnectionScope scope;
        scope.areaId = areaId;
        scope.position = position;
        scope.radius = radius;
        scope.teamMask = teamMask;
        scope.visibilityMask = visibilityMask;
        ConnectionScopeFilter::GetInstance().SetScope(static_cast<uint32_t>(client), scope);
    }

    void NetworkManager::ClearClientScope(ClientID client)
    {
        std::lock_guard<std::recursive_mutex> apiLock(m_apiMutex);
        ConnectionScopeFilter::GetInstance().RemoveConnection(static_cast<uint32_t>(client));
    }

} // namespace Spark::Net
