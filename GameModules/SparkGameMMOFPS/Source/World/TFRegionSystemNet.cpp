/**
 * @file TFRegionSystemNet.cpp
 * @brief TFRegionSystem wire + persistence: TF_RegionState/TF_CaptureTick
 *        broadcasts, late-join full bursts, the client mirror handlers, and
 *        the leased, temp-file-replaced terrafront_territory.<continent-key>.json save. Core
 *        capture loop lives in TFRegionSystem.cpp (same class, split per the
 *        repo file-size rules — mirrors the TFReplication/-Client split).
 */
#include "World/TFRegionSystem.h"

#include "Data/TFDataTables.h"
#include "Persistence/TFSavePaths.h"
#include "Persistence/TFWorldSave.h"

#include <Spark/JsonUtils.h>
#include <Spark/ModuleLog.h>

#ifdef ENABLE_NETWORKING
#include "Net/TFServerSim.h"
#include <Spark/NativeNetwork.h>
#endif

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>

namespace Terrafront
{

    // ---------------------------------------------------------------------------
    // Persistence (authority only; shared Terrafront save root, tmp+rename atomic)
    // ---------------------------------------------------------------------------

    std::filesystem::path TFRegionSystem::SavePath() const
    {
        if (!m_ctx || !m_ctx->data || !m_ctx->data->IsLoaded())
        {
            return {};
        }
        return SavePaths::ContinentFile("terrafront_territory", m_ctx->data->GetContinent().key);
    }

    bool TFRegionSystem::LoadPersisted()
    {
        using Spark::Json::Value;
        using WorldSave::ReadStatus;
        const ContinentDef& continent = m_ctx->data->GetContinent();
        const std::filesystem::path path = SavePath();
        if (path.empty() || !SavePaths::IsValidContinentKey(continent.key))
        {
            m_persistBlocked = true;
            Spark::ModuleLog::Error("[TF] territory persistence refused: invalid continent key");
            return false;
        }

        // The territory file is single-writer. Take the lease before anything is read or migrated, so a
        // second authority for this continent can neither load a snapshot it would later overwrite nor
        // report a successful save.
        std::string detail;
        if (!WorldSave::AcquireWriterLease(m_saveLease, path, detail))
        {
            m_persistBlocked = true;
            Spark::ModuleLog::Error("[TF] territory save {}: {}; writes latched off", SavePaths::Utf8ForLog(path),
                                    detail);
            return false;
        }

        Value root;
        ReadStatus status = WorldSave::ReadJson(path, continent.key, continent.name, false, root, detail);
        bool migratingLegacy = false;
        std::filesystem::path source = path;
        if (status == ReadStatus::Missing)
        {
            const std::filesystem::path candidates[] = {SavePaths::File("terrafront_territory.json"),
                                                        SavePaths::LegacyExecutableFile("terrafront_territory.json")};
            for (const std::filesystem::path& candidate : candidates)
            {
                if (candidate.empty() || candidate == path || candidate == source)
                {
                    continue;
                }
                Value legacyRoot;
                std::string legacyDetail;
                const ReadStatus legacyStatus =
                    WorldSave::ReadJson(candidate, continent.key, continent.name, true, legacyRoot, legacyDetail);
                if (legacyStatus == ReadStatus::Loaded)
                {
                    root = std::move(legacyRoot);
                    source = candidate;
                    status = ReadStatus::Loaded;
                    migratingLegacy = true;
                    break;
                }
                if (legacyStatus != ReadStatus::Missing && legacyStatus != ReadStatus::WrongContinent)
                {
                    Spark::ModuleLog::Warn("[TF] legacy territory save {} was not migrated ({}); original preserved",
                                           SavePaths::Utf8ForLog(candidate), legacyDetail);
                }
            }
        }

        if (status == ReadStatus::Missing)
        {
            Spark::ModuleLog::Info("[TF] no matching territory save at {} — seeding defaults",
                                   SavePaths::Utf8ForLog(path));
            return false;
        }
        if (status == ReadStatus::WrongContinent)
        {
            m_persistBlocked = true;
            Spark::ModuleLog::Error("[TF] qualified territory save {} belongs to another continent; writes latched off",
                                    SavePaths::Utf8ForLog(path));
            return false;
        }
        if (status != ReadStatus::Loaded)
        {
            m_persistBlocked = true;
            Spark::ModuleLog::Error("[TF] territory save {} is unreadable/corrupt ({}); writes latched off",
                                    SavePaths::Utf8ForLog(path), detail);
            return false;
        }

        // A newer schema and an invalid document are both refused: a qualified save latches writes off so
        // it is never overwritten; a legacy-location candidate is only left in place (the qualified file
        // does not exist yet).
        WorldSave::TerritoryDecode decoded;
        const WorldSave::TerritoryDecodeResult result =
            m_state.size() == continent.regions.size()
                ? WorldSave::DecodeTerritory(root, continent.regions, migratingLegacy, decoded, detail)
                : WorldSave::TerritoryDecodeResult::Invalid;
        if (result == WorldSave::TerritoryDecodeResult::NewerSchema ||
            result == WorldSave::TerritoryDecodeResult::Invalid)
        {
            m_persistBlocked = !migratingLegacy;
            Spark::ModuleLog::Error("[TF] territory save {} refused ({}); {}", SavePaths::Utf8ForLog(source), detail,
                                    migratingLegacy ? "legacy preserved" : "writes latched off");
            return false;
        }

        for (size_t i = 0; i < m_state.size(); ++i)
        {
            m_state[i].owner = decoded.owners[i];
            m_state[i].capturing = FactionId::None;
            m_state[i].progress = 0.0f;
            m_state[i].contested = false;
        }

        m_domActive = decoded.dominion.active;
        m_domFaction = static_cast<FactionId>(decoded.dominion.faction);
        m_domEndsAt = m_time + decoded.dominion.remainingSec;

        if (result == WorldSave::TerritoryDecodeResult::Migrate)
        {
            m_dirty = true;
            if (!PersistNow())
            {
                m_persistBlocked = true;
                Spark::ModuleLog::Error(
                    "[TF] territory schema/location migration from {} could not be committed; writes latched off",
                    SavePaths::Utf8ForLog(source));
                return false;
            }
        }

        m_dirty = false;
        Spark::ModuleLog::Info("[TF] territory restored from {} (hash 0x{:08X}{})", SavePaths::Utf8ForLog(source),
                               TerritoryHash(), m_domActive ? ", dominion hold" : "");
        return true;
    }

    bool TFRegionSystem::PersistNow()
    {
        if (!m_ctx || !m_ctx->IsAuthority() || m_state.empty() || m_persistBlocked || !m_ctx->data ||
            !m_ctx->data->IsLoaded())
        {
            return false;
        }

        using Spark::Json::Value;
        Value root = Value::MakeObject();
        root["version"] = Value(static_cast<int>(WorldSave::kTerritorySchemaVersion));
        root["continentKey"] = Value(m_ctx->data->GetContinent().key);
        root["continent"] =
            Value(m_ctx->data && m_ctx->data->IsLoaded() ? m_ctx->data->GetContinent().name : std::string());
        root["regionCount"] = Value(static_cast<int>(m_state.size()));
        Value owners = Value::MakeArray();
        for (const RegionState& st : m_state)
        {
            owners.PushBack(Value(static_cast<int>(st.owner)));
        }
        root["owners"] = owners;
        Value dom = Value::MakeObject();
        dom["active"] = Value(m_domActive);
        dom["faction"] = Value(static_cast<int>(m_domFaction));
        dom["remainingSec"] = Value(m_domActive ? std::max(0.0, m_domEndsAt - m_time) : 0.0);
        root["dominion"] = dom;

        const std::filesystem::path path = SavePath();
        std::string detail;
        if (!WorldSave::WriteJson(m_saveLease, path, root, detail))
        {
            Spark::ModuleLog::Error("[TF] territory save failed for {} ({})", SavePaths::Utf8ForLog(path), detail);
            return false;
        }

        m_dirty = false;
        return true;
    }

#ifdef ENABLE_NETWORKING

    // ---------------------------------------------------------------------------
    // Server side
    // ---------------------------------------------------------------------------

    bool TFRegionSystem::ServerNetActive() const
    {
        auto& nm = Spark::Net::NativeNetwork::GlobalManager();
        return Spark::Net::NativeNetwork::InstanceGetRole(nm) == Spark::Net::NativeNetworkRole::Server && m_ctx &&
               m_ctx->IsAuthority();
    }

    bool TFRegionSystem::ClientNetActive() const
    {
        auto& nm = Spark::Net::NativeNetwork::GlobalManager();
        return m_ctx && m_ctx->role == NetRole::Client &&
               Spark::Net::NativeNetwork::InstanceGetRole(nm) == Spark::Net::NativeNetworkRole::Client &&
               Spark::Net::NativeNetwork::InstanceGetConnectionState(nm) == Spark::Net::ConnectionState::Connected;
    }

    void TFRegionSystem::ServerPollNewClients()
    {
        // NetworkManager exposes no join callback registry; diff GetClients()
        // like TFServerSim/TFReplication do.
        auto& nm = Spark::Net::NativeNetwork::GlobalManager();
        const auto clients = Spark::Net::NativeNetwork::InstanceGetClients(nm);

        for (const auto& info : clients)
        {
            const auto id = info.id;
            if (info.state != Spark::Net::ConnectionState::Connected || m_knownClients.contains(id))
            {
                continue;
            }
            if (m_ctx->serverSim && !m_ctx->serverSim->IsEnteredWorld(id))
            {
                continue;
            }
            m_knownClients.insert(id);
            SendFullStateTo(id);
            Spark::ModuleLog::Info("[TF] regions: client {} joined — {} region states sent", id, m_state.size());
        }

        for (auto it = m_knownClients.begin(); it != m_knownClients.end();)
        {
            const bool stillPresent =
                std::any_of(clients.begin(), clients.end(), [&](const auto& c) { return c.id == *it; });
            if (!stillPresent || (m_ctx->serverSim && !m_ctx->serverSim->IsEnteredWorld(*it)))
            {
                it = m_knownClients.erase(it);
            }
            else
            {
                ++it;
            }
        }
    }

    void TFRegionSystem::SendFullStateTo(PlayerId target)
    {
        for (size_t i = 0; i < m_state.size(); ++i)
        {
            SendRegionState(target, i, /*reliable*/ true);
        }
    }

    void TFRegionSystem::SendRegionState(PlayerId target, size_t idx, bool reliable)
    {
        if (!ServerNetActive() || idx >= m_state.size())
        {
            return;
        }
        const RegionState& st = m_state[idx];

        TF_RegionState msg{};
        msg.regionId = static_cast<uint16_t>(idx);
        msg.owner = static_cast<uint8_t>(st.owner);
        msg.contested = st.contested ? 1 : 0;
        msg.captureProgress = st.progress;
        msg.capturingFaction = static_cast<uint8_t>(st.capturing);
        for (uint32_t k = 0; k < kMaxCapturePoints; ++k)
        {
            msg.pointOwners[k] = static_cast<uint8_t>(st.owner); // W2: region-level model
        }
        SendNet(target, static_cast<uint16_t>(TFMsg::RegionState), &msg, sizeof(msg), reliable);
    }

    void TFRegionSystem::SendCaptureTick(size_t idx)
    {
        if (!ServerNetActive() || idx >= m_state.size())
        {
            return;
        }
        const RegionState& st = m_state[idx];

        TF_CaptureTick msg{};
        msg.regionId = static_cast<uint16_t>(idx);
        msg.capturingFaction = static_cast<uint8_t>(st.capturing);
        msg.contested = st.contested ? 1 : 0;
        msg.progress = st.progress;
        SendNet(kInvalidPlayer, static_cast<uint16_t>(TFMsg::CaptureTick), &msg, sizeof(msg), /*reliable*/ false);
        ++m_ticksSent;
    }

    void TFRegionSystem::SendNet(PlayerId target, uint16_t msgId, const void* payload, size_t size, bool reliable)
    {
        auto& nm = Spark::Net::NativeNetwork::GlobalManager();
        if (Spark::Net::NativeNetwork::InstanceGetRole(nm) == Spark::Net::NativeNetworkRole::None)
        {
            return;
        }
        Spark::Net::NetworkMessage msg;
        msg.type = static_cast<Spark::Net::MessageType>(msgId);
        msg.channel = reliable ? Spark::Net::ChannelType::Reliable : Spark::Net::ChannelType::Unreliable;
        msg.payload.resize(size);
        if (size > 0 && payload)
        {
            std::memcpy(msg.payload.data(), payload, size);
        }
        if (target == kInvalidPlayer)
        {
            if (m_ctx && m_ctx->serverSim)
            {
                for (const auto& info : Spark::Net::NativeNetwork::InstanceGetClients(nm))
                {
                    if (info.state == Spark::Net::ConnectionState::Connected &&
                        m_ctx->serverSim->IsEnteredWorld(info.id))
                    {
                        Spark::Net::NativeNetwork::InstanceSendToClient(nm, info.id, msg);
                    }
                }
                return;
            }
            Spark::Net::NativeNetwork::InstanceSendToAll(nm, msg);
        }
        else
        {
            Spark::Net::NativeNetwork::InstanceSendToClient(nm, target, msg);
        }
    }

    // ---------------------------------------------------------------------------
    // Client mirror
    // ---------------------------------------------------------------------------

    void TFRegionSystem::EnsureClientHandlers()
    {
        using Spark::Net::MessageType;
        using Spark::Net::NetworkMessage;
        auto& nm = Spark::Net::NativeNetwork::GlobalManager();

        Spark::Net::NativeNetwork::InstanceRegisterHandler(
            nm, static_cast<MessageType>(static_cast<uint16_t>(TFMsg::RegionState)),
            [this](const NetworkMessage& m) { OnNetRegionState(m.payload.data(), m.payload.size()); });
        Spark::Net::NativeNetwork::InstanceRegisterHandler(
            nm, static_cast<MessageType>(static_cast<uint16_t>(TFMsg::CaptureTick)),
            [this](const NetworkMessage& m) { OnNetCaptureTick(m.payload.data(), m.payload.size()); });

        m_clientHandlers = true;
        Spark::ModuleLog::Info("[TF] region mirror handlers registered");
    }

    void TFRegionSystem::ReleaseClientHandlers()
    {
        // Remove (never replace) these observers. An empty placeholder lambda is itself code in this module
        // image: it outlived unload, and during hot reload it overwrote the replacement module's handler.
        // Inside the module's teardown scope NetworkManager leaves a slot the replacement already owns
        // untouched.
        using Spark::Net::MessageType;
        auto& nm = Spark::Net::NativeNetwork::GlobalManager();
        for (TFMsg id : {TFMsg::RegionState, TFMsg::CaptureTick})
        {
            Spark::Net::NativeNetwork::InstanceUnregisterHandler(nm,
                                                                 static_cast<MessageType>(static_cast<uint16_t>(id)));
        }
        m_clientHandlers = false;
    }

    void TFRegionSystem::OnNetRegionState(const void* data, size_t size)
    {
        if (size != sizeof(TF_RegionState))
        {
            ++m_badPackets;
            return;
        }
        TF_RegionState msg;
        std::memcpy(&msg, data, sizeof(msg));
        if (msg.regionId >= m_state.size())
        {
            ++m_badPackets;
            return;
        }

        RegionState& st = m_state[msg.regionId];
        const FactionId oldOwner = st.owner;
        const bool oldContested = st.contested;

        const auto owner = static_cast<FactionId>(msg.owner);
        const auto capturing = static_cast<FactionId>(msg.capturingFaction);
        st.owner = owner < FactionId::COUNT ? owner : FactionId::None;
        st.capturing = capturing < FactionId::COUNT ? capturing : FactionId::None;
        st.progress = std::clamp(msg.captureProgress, 0.0f, 1.0f);
        st.contested = msg.contested != 0;
        st.lastNetAt = m_time; // tf_capture_debug: replicated-progress age
        ++m_stateRx;

        // Mirror-side notifications so UI systems (map/HUD) can react without
        // touching the wire themselves.
        if (m_events && st.owner != oldOwner)
        {
            m_events->Fire(EvRegionCaptured{msg.regionId, st.owner, oldOwner});
        }
        if (m_events && st.contested != oldContested)
        {
            m_events->Fire(EvRegionContested{msg.regionId, st.contested});
        }
    }

    void TFRegionSystem::OnNetCaptureTick(const void* data, size_t size)
    {
        if (size != sizeof(TF_CaptureTick))
        {
            ++m_badPackets;
            return;
        }
        TF_CaptureTick msg;
        std::memcpy(&msg, data, sizeof(msg));
        if (msg.regionId >= m_state.size())
        {
            ++m_badPackets;
            return;
        }

        RegionState& st = m_state[msg.regionId];
        const bool oldContested = st.contested;
        const auto capturing = static_cast<FactionId>(msg.capturingFaction);
        st.capturing = capturing < FactionId::COUNT ? capturing : FactionId::None;
        st.progress = std::clamp(msg.progress, 0.0f, 1.0f);
        st.contested = msg.contested != 0;
        st.lastNetAt = m_time; // tf_capture_debug: replicated-progress age
        ++m_tickRx;

        if (m_events && st.contested != oldContested)
        {
            m_events->Fire(EvRegionContested{msg.regionId, st.contested});
        }
    }

#endif // ENABLE_NETWORKING

} // namespace Terrafront
