/**
 * @file TFVehicleNet.cpp
 * @brief W3 vehicles — server replication half of TFVehicleSystem on the
 *        0x54F8+ block (TFRepProtocol.h): the fixed-tick net driver for both
 *        roles, server create/update/destroy/seats broadcasting with dirty
 *        checks + late-join bursts, the C->S purchase handler, and the W8
 *        turret-aim channel (0x5448, TFVehicleSystem.h) 10 Hz-on-change /
 *        1 Hz-keepalive S->C send. The pure-client mirror store with
 *        interpolated OBJ visuals lives in TFVehicleNetMirror.cpp, server
 *        game logic in TFVehicleSystem.cpp, client UX in TFVehicleClient.cpp
 *        (same class, split per repo file-size rules); shared internals live
 *        in TFVehicleSystemInternal.h.
 */
#include "Game/TFVehicleSystem.h"

#include "Data/TFDataTables.h"
#include "Game/TFPlayerSystem.h"
#include "Game/TFVehicleSystemInternal.h"
#include "Net/TFRepProtocol.h"
#include "Net/TFServerSim.h"

#include "Spark/IEngineContext.h"
#include <Spark/ModuleLog.h>

#ifdef ENABLE_NETWORKING
#include <Spark/NativeNetwork.h>
#endif

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

namespace Terrafront
{

    using namespace VehicleDetail;

    namespace
    {

        uint16_t QuantHP(float v)
        {
            return static_cast<uint16_t>(std::lround(std::clamp(v, 0.0f, 65535.0f)));
        }

        int16_t QuantAngle(float rad)
        {
            return static_cast<int16_t>(std::lround(QuantAim::WrapPi(rad) * QuantAim::kScale));
        }

        // W8 turret aim quantizers: yaw [-pi, pi) -> uint16 full-turn; pitch to whole
        // degrees (int8 easily covers the clamped [-35, +10] deg range).
        uint16_t QuantYaw16(float rad)
        {
            const float w = QuantAim::WrapPi(rad); // [-pi, pi]
            const long q = std::lround((w + kPi) * (65535.0f / (2.0f * kPi)));
            return static_cast<uint16_t>(std::clamp(q, 0L, 65535L));
        }

        int8_t QuantPitchDeg(float rad)
        {
            return static_cast<int8_t>(std::lround(std::clamp(rad * kRadToDeg, -127.0f, 127.0f)));
        }

    } // namespace

    // ---------------------------------------------------------------------------
    // Fixed-tick driver (both roles; mirrors the TFReplication lazy-handler pattern)
    // ---------------------------------------------------------------------------

    void TFVehicleSystem::NetFixedUpdate(float fdt)
    {
#ifdef ENABLE_NETWORKING
        // Server side: purchase handler + join bursts + 20 Hz dirty broadcast.
        if (ServerNetActive())
        {
            if (!m_serverHandlers)
            {
                ServerEnsureNetHandlers();
            }
            ServerPollNewClients();

            m_updateAccum += fdt;
            if (m_updateAccum >= 1.0f / kReplicationHz)
            {
                m_updateAccum = 0.0f;
                ServerBroadcastUpdates();
                ServerBroadcastAim(); // W8: own 10 Hz / 1 Hz throttle inside
            }
        }
        else
        {
            if (m_serverHandlers)
            {
                ServerReleaseNetHandlers();
            }
            if (!m_knownClients.empty() || !m_lastSent.empty() || !m_lastAimSent.empty())
            {
                m_knownClients.clear();
                m_lastSent.clear();
                m_lastAimSent.clear();
            }
        }

        // Client side: mirror handlers while a client link is up.
        if (ClientNetActive())
        {
            if (!m_clientHandlers)
            {
                ClientEnsureHandlers();
            }
        }
        else if (m_clientHandlers)
        {
            ClientReleaseHandlers();
            ClientDropMirror();
        }
#else
        (void)fdt;
#endif
    }

#ifdef ENABLE_NETWORKING

    bool TFVehicleSystem::ServerNetActive() const
    {
        auto& nm = Spark::Net::NativeNetwork::GlobalManager();
        return Spark::Net::NativeNetwork::InstanceGetRole(nm) == Spark::Net::NativeNetworkRole::Server &&
               m_ctx->IsAuthority();
    }

    bool TFVehicleSystem::ClientNetActive() const
    {
        auto& nm = Spark::Net::NativeNetwork::GlobalManager();
        return Spark::Net::NativeNetwork::InstanceGetRole(nm) == Spark::Net::NativeNetworkRole::Client;
    }

    // ---------------------------------------------------------------------------
    // Server: handlers + broadcast
    // ---------------------------------------------------------------------------

    void TFVehicleSystem::ServerEnsureNetHandlers()
    {
        using Spark::Net::MessageType;
        using Spark::Net::NetworkMessage;
        auto& nm = Spark::Net::NativeNetwork::GlobalManager();

        // C->S purchase requests land here; seat/deploy ops route through
        // TFServerSim (frozen TFMsg ids) into ServerHandleSeatOp/AegisDeploy.
        Spark::Net::NativeNetwork::InstanceRegisterHandler(
            nm, static_cast<MessageType>(kTFVehMsg_Purchase),
            [this](const NetworkMessage& m) { OnNetPurchase(m.senderID, m.payload.data(), m.payload.size()); });
        m_serverHandlers = true;
        Spark::ModuleLog::Info("[TF] vehicle server net handlers registered");
    }

    void TFVehicleSystem::ServerReleaseNetHandlers()
    {
        // Remove (never replace) this observer. An empty placeholder lambda is itself code in this module
        // image: it outlived unload, and during hot reload it overwrote the replacement module's handler.
        // Inside the module's teardown scope NetworkManager leaves a slot the replacement already owns
        // untouched.
        auto& nm = Spark::Net::NativeNetwork::GlobalManager();
        Spark::Net::NativeNetwork::InstanceUnregisterHandler(nm,
                                                             static_cast<Spark::Net::MessageType>(kTFVehMsg_Purchase));
        m_serverHandlers = false;
    }

    void TFVehicleSystem::OnNetPurchase(PlayerId sender, const void* data, size_t size)
    {
        if (!m_ctx || !m_ctx->serverSim || !m_ctx->serverSim->IsEnteredWorld(sender))
        {
            ++m_badPackets;
            return;
        }
        if (size != sizeof(TF_VehPurchase) || sender == Spark::Net::INVALID_CLIENT)
        {
            ++m_badPackets;
            return;
        }
        TF_VehPurchase req;
        std::memcpy(&req, data, sizeof(req));
        if (req.vehId >= static_cast<uint8_t>(VehicleId::COUNT))
        {
            ++m_badPackets;
            return;
        }
        ServerPurchaseVehicle(sender, static_cast<VehicleId>(req.vehId));
    }

    void TFVehicleSystem::ServerPollNewClients()
    {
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
            const PlayerId joined = id;
            m_knownClients.insert(joined);
            // Late joiner: full vehicle set as reliable creates + seat tables
            // (+ current turret aim so rigs don't sit hull-forward for up to 1 s).
            for (const VehicleRec& v : m_vehicles)
            {
                ServerSendCreate(joined, v);
                ServerSendSeats(joined, v);
                if (TurretControllerSeat(DefOf(v.vehId)) >= 0)
                {
                    ServerSendAim(joined, v, true);
                }
            }
        }
        for (auto it = m_knownClients.begin(); it != m_knownClients.end();)
        {
            if (std::ranges::find(clients, *it, &Spark::Net::NativeClientInfo::id) == clients.end() ||
                (m_ctx->serverSim && !m_ctx->serverSim->IsEnteredWorld(*it)))
            {
                it = m_knownClients.erase(it);
            }
            else
            {
                ++it;
            }
        }
    }

    void TFVehicleSystem::ServerBroadcastUpdates()
    {
        struct DirtyVehicleRecord
        {
            PlayerId occupant = kInvalidPlayer;
            float pos[3]{0.0f, 0.0f, 0.0f};
            TF_RepVehicleUpdate rec{};
        };

        auto isVehicleRelevantTo = [this](PlayerId observer, PlayerId occupant, const float pos[3]) -> bool
        {
            if (!m_ctx || !m_ctx->serverSim)
            {
                return true;
            }
            if (occupant != kInvalidPlayer)
            {
                return m_ctx->serverSim->IsRelevantTo(observer, occupant);
            }
            if (!m_ctx->players)
            {
                return true;
            }
            PawnInfo obs{};
            if (!m_ctx->players->GetPawnByPlayer(observer, obs) || !obs.alive)
            {
                return true;
            }
            const float dx = obs.pos[0] - pos[0];
            const float dz = obs.pos[2] - pos[2];
            constexpr float r2 = TFServerSim::kInterestRadiusM * TFServerSim::kInterestRadiusM;
            return (dx * dx + dz * dz) <= r2;
        };

        std::vector<DirtyVehicleRecord> dirtyRecords;
        for (VehicleRec& v : m_vehicles)
        {
            // Reliable seat/deploy deltas ride their own message.
            if (v.seatsDirty)
            {
                v.seatsDirty = false;
                ServerSendSeats(kInvalidPlayer, v);
            }

            SentState now;
            now.pos = QuantPos::From(v.pos);
            now.yaw10k = QuantAngle(v.yaw);
            now.pitch10k = QuantAngle(v.pitch);
            now.roll10k = QuantAngle(v.roll);
            now.health = QuantHP(v.hp);
            now.deployed = v.deployed ? 1 : 0;

            auto it = m_lastSent.find(v.entity);
            if (it != m_lastSent.end() && it->second == now)
            {
                continue; // unchanged — zero bandwidth (pawn-channel rule)
            }
            m_lastSent[v.entity] = now;

            DirtyVehicleRecord entry{};
            for (uint8_t s = 0; s < v.seatCount && s < 8; ++s)
            {
                if (v.seats[s] != kInvalidPlayer)
                {
                    entry.occupant = v.seats[s];
                    break;
                }
            }
            entry.pos[0] = v.pos[0];
            entry.pos[1] = v.pos[1];
            entry.pos[2] = v.pos[2];
            entry.rec.entityId = v.entity;
            entry.rec.pos = now.pos;
            entry.rec.yaw10k = now.yaw10k;
            entry.rec.pitch10k = now.pitch10k;
            entry.rec.roll10k = now.roll10k;
            entry.rec.health = now.health;
            entry.rec.deployed = now.deployed;
            dirtyRecords.push_back(entry);
        }
        if (dirtyRecords.empty())
        {
            return;
        }

        const float serverTime = m_ctx->serverSim ? static_cast<float>(m_ctx->serverSim->ServerTime()) : 0.0f;
        if (m_ctx->serverSim)
        {
            auto& nm = Spark::Net::NativeNetwork::GlobalManager();
            std::vector<TF_RepVehicleUpdate> filtered;
            filtered.reserve(dirtyRecords.size());

            for (const auto& info : Spark::Net::NativeNetwork::InstanceGetClients(nm))
            {
                const auto clientId = info.id;
                if (info.state != Spark::Net::ConnectionState::Connected || !m_ctx->serverSim->IsEnteredWorld(clientId))
                {
                    continue;
                }

                filtered.clear();
                for (const DirtyVehicleRecord& entry : dirtyRecords)
                {
                    if (isVehicleRelevantTo(clientId, entry.occupant, entry.pos))
                    {
                        filtered.push_back(entry.rec);
                    }
                }
                if (filtered.empty())
                {
                    continue;
                }

                TF_RepUpdateHeader hdr{};
                hdr.serverTime = serverTime;
                hdr.entityCount = static_cast<uint16_t>(filtered.size());

                std::vector<uint8_t> payload(sizeof(hdr) + filtered.size() * sizeof(TF_RepVehicleUpdate));
                std::memcpy(payload.data(), &hdr, sizeof(hdr));
                std::memcpy(payload.data() + sizeof(hdr), filtered.data(),
                            filtered.size() * sizeof(TF_RepVehicleUpdate));
                SendNet(clientId, kTFRepMsg_VehUpdate, payload.data(), payload.size(), false);
            }
            return;
        }

        std::vector<TF_RepVehicleUpdate> records;
        records.reserve(dirtyRecords.size());
        for (const DirtyVehicleRecord& entry : dirtyRecords)
        {
            records.push_back(entry.rec);
        }

        TF_RepUpdateHeader hdr{};
        hdr.serverTime = serverTime;
        hdr.entityCount = static_cast<uint16_t>(records.size());

        std::vector<uint8_t> payload(sizeof(hdr) + records.size() * sizeof(TF_RepVehicleUpdate));
        std::memcpy(payload.data(), &hdr, sizeof(hdr));
        std::memcpy(payload.data() + sizeof(hdr), records.data(), records.size() * sizeof(TF_RepVehicleUpdate));
        SendNet(kInvalidPlayer, kTFRepMsg_VehUpdate, payload.data(), payload.size(), false);
    }

    // ---------------------------------------------------------------------------
    // W8 turret aim broadcast (0x5448): 10 Hz while the aim moves, 1 Hz keepalive.
    // Runs from ServerBroadcastUpdates' 20 Hz gate; the throttle below decides.
    // ---------------------------------------------------------------------------

    void TFVehicleSystem::ServerBroadcastAim()
    {
        const double now = m_ctx->serverSim ? m_ctx->serverSim->ServerTime() : m_clock;
        constexpr double kActivePeriodSec = 0.1; // 10 Hz while changing
        constexpr double kIdlePeriodSec = 1.0;   // 1 Hz keepalive

        for (const VehicleRec& v : m_vehicles)
        {
            if (TurretControllerSeat(DefOf(v.vehId)) < 0)
            {
                continue; // no armed seat -> nothing aims
            }

            const uint16_t yaw16 = QuantYaw16(v.aimYaw);
            const int8_t pitchDeg = QuantPitchDeg(v.aimPitch);
            AimSent& sent = m_lastAimSent[v.entity];
            const bool changed = yaw16 != sent.yaw16 || pitchDeg != sent.pitchDeg;
            const double since = now - sent.lastSend;
            if (!(changed && since >= kActivePeriodSec) && since < kIdlePeriodSec)
            {
                continue;
            }
            sent.yaw16 = yaw16;
            sent.pitchDeg = pitchDeg;
            sent.lastSend = now;
            if (m_ctx->serverSim)
            {
                PlayerId occupant = kInvalidPlayer;
                for (uint8_t s = 0; s < v.seatCount && s < 8; ++s)
                {
                    if (v.seats[s] != kInvalidPlayer)
                    {
                        occupant = v.seats[s];
                        break;
                    }
                }
                auto& nm = Spark::Net::NativeNetwork::GlobalManager();
                for (const auto& info : Spark::Net::NativeNetwork::InstanceGetClients(nm))
                {
                    const auto clientId = info.id;
                    if (info.state != Spark::Net::ConnectionState::Connected ||
                        !m_ctx->serverSim->IsEnteredWorld(clientId))
                    {
                        continue;
                    }
                    bool relevant = true;
                    if (occupant != kInvalidPlayer)
                    {
                        relevant = m_ctx->serverSim->IsRelevantTo(clientId, occupant);
                    }
                    else if (m_ctx->players)
                    {
                        PawnInfo obs{};
                        if (m_ctx->players->GetPawnByPlayer(clientId, obs) && obs.alive)
                        {
                            const float dx = obs.pos[0] - v.pos[0];
                            const float dz = obs.pos[2] - v.pos[2];
                            constexpr float r2 = TFServerSim::kInterestRadiusM * TFServerSim::kInterestRadiusM;
                            relevant = (dx * dx + dz * dz) <= r2;
                        }
                    }
                    if (relevant)
                    {
                        ServerSendAim(clientId, v, false);
                    }
                }
            }
            else
            {
                ServerSendAim(kInvalidPlayer, v, false);
            }
        }
    }

    void TFVehicleSystem::ServerSendAim(PlayerId target, const VehicleRec& v, bool reliable)
    {
        TF_RepVehicleAim a{};
        a.entityId = v.entity;
        a.yaw16 = QuantYaw16(v.aimYaw);
        a.pitchDeg = QuantPitchDeg(v.aimPitch);
        SendNet(target, kTFVehMsg_TurretAim, &a, sizeof(a), reliable);
    }

    void TFVehicleSystem::ServerSendCreate(PlayerId target, const VehicleRec& v)
    {
        TF_RepVehicleCreate c{};
        c.entityId = v.entity;
        c.vehId = static_cast<uint8_t>(v.vehId);
        c.faction = static_cast<uint8_t>(v.faction);
        c.deployed = v.deployed ? 1 : 0;
        c.posX = v.pos[0];
        c.posY = v.pos[1];
        c.posZ = v.pos[2];
        c.yaw = v.yaw;
        c.health = v.hp;
        c.maxHealth = v.maxHp;
        SendNet(target, kTFRepMsg_VehCreate, &c, sizeof(c), true);
    }

    void TFVehicleSystem::ServerSendSeats(PlayerId target, const VehicleRec& v)
    {
        TF_RepVehicleSeats s{};
        s.entityId = v.entity;
        for (int i = 0; i < 8; ++i)
        {
            s.seats[i] = v.seats[i];
        }
        s.seatCount = v.seatCount;
        s.deployed = v.deployed ? 1 : 0;
        SendNet(target, kTFRepMsg_VehSeats, &s, sizeof(s), true);
    }

    void TFVehicleSystem::ServerSendDestroy(EntityId vehicle)
    {
        TF_RepDestroy d{vehicle};
        SendNet(kInvalidPlayer, kTFRepMsg_VehDestroy, &d, sizeof(d), true);
    }

    void TFVehicleSystem::SendNet(PlayerId target, uint16_t msgId, const void* payload, size_t size, bool reliable)
    {
        auto& nm = Spark::Net::NativeNetwork::GlobalManager();
        Spark::Net::NetworkMessage msg;
        msg.type = static_cast<Spark::Net::MessageType>(msgId);
        msg.channel = reliable ? Spark::Net::ChannelType::Reliable : Spark::Net::ChannelType::Unreliable;
        msg.payload.resize(size);
        std::memcpy(msg.payload.data(), payload, size);
        if (target == kInvalidPlayer)
        {
            if (m_ctx && m_ctx->serverSim)
            {
                for (const auto& info : Spark::Net::NativeNetwork::InstanceGetClients(nm))
                {
                    const auto id = info.id;
                    if (info.state == Spark::Net::ConnectionState::Connected && m_ctx->serverSim->IsEnteredWorld(id))
                    {
                        Spark::Net::NativeNetwork::InstanceSendToClient(nm, id, msg);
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

#endif // ENABLE_NETWORKING

} // namespace Terrafront
