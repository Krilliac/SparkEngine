/**
 * @file TFPingSystem.cpp
 * @brief Squad-scoped tactical pings (W11) — server validation + squad
 *        rebroadcast and the client mirror. The billboarded diamond world
 *        markers live in TFPingSystemFx.cpp.
 *
 * See TFPingSystem.h for the full lane design. Wire convention: C->S
 * TF_PingPlace rides TFServerSim::RouteClientMessage (wiring snippet in the
 * wave report); S->C TF_PingState is sent per squad member by this system with
 * a direct local-mirror call for the listen-host/standalone player.
 */
#include "Game/TFPingSystem.h"

#include "Game/TFAbilitySystem.h"
#include "Game/TFPlayerSystem.h"
#include "Game/TFSquadSystem.h"
#include "Game/TFWeaponMath.h"
#include "Net/TFClientNet.h"
#include "Net/TFServerSim.h"

#include <Spark/Mesh.h> // complete type for the m_quad unique_ptr teardown
#include "Spark/IEngineContext.h"
#include <Spark/ModuleLog.h>

#ifdef ENABLE_NETWORKING
#include <Spark/NativeNetwork.h>
#endif

#ifdef SPARK_HAS_IMGUI
#include <imgui.h>
#endif

#include <algorithm>
#include <cmath>
#include <cstring>

namespace Terrafront
{

    TFPingSystem::TFPingSystem() = default;
    TFPingSystem::~TFPingSystem() = default;

    // ---------------------------------------------------------------------------
    // Lifecycle
    // ---------------------------------------------------------------------------

    bool TFPingSystem::Initialize(TFGameContext& ctx, TFEventBus& events)
    {
        m_ctx = &ctx;
        m_events = &events;
        m_initialized = true;
        Spark::ModuleLog::Info("[TF] TFPingSystem initialized");
        return true;
    }

    void TFPingSystem::Shutdown()
    {
        if (!m_initialized)
            return;

#ifdef ENABLE_NETWORKING
        if (m_clientHandlers)
            ReleaseClientHandlers();
#endif
        m_live.clear();
        m_nextPingAt.clear();
        m_clientPings.clear();
        m_quad.reset();
        m_initialized = false;
    }

    void TFPingSystem::Update(float deltaTime)
    {
        m_clock += deltaTime;
        if (!m_initialized || !m_ctx)
            return;

#ifdef ENABLE_NETWORKING
        // Client mirror handler lifecycle (TFAbilitySystem pattern: registered
        // after link-up so the real handler wins the per-type slot).
        const bool clientUp = ClientNetActive();
        if (clientUp && !m_clientHandlers)
            EnsureClientHandlers();
        else if (!clientUp && m_clientHandlers)
        {
            ReleaseClientHandlers();
            m_clientPings.clear();
        }
#endif

        // Expiry is comms bookkeeping, not simulation — the Update tick is
        // precise enough and needs no Main.cpp FixedUpdate wiring.
        if (m_ctx->IsAuthority())
            ServerSweepExpired();

        if (m_ctx->HasLocalPlayer())
            ClientAdvance(deltaTime);
    }

    void TFPingSystem::FixedUpdate(float fixedDeltaTime)
    {
        (void)fixedDeltaTime; // comms-only system; nothing simulates on the fixed tick
    }

    double TFPingSystem::NowSec() const
    {
        if (m_ctx && m_ctx->IsAuthority() && m_ctx->serverSim)
            return m_ctx->serverSim->ServerTime();
        return m_clock;
    }

    // ---------------------------------------------------------------------------
    // Server: placement validation + squad broadcast
    // ---------------------------------------------------------------------------

    void TFPingSystem::ServerHandlePingMsgRaw(PlayerId sender, const void* data, size_t size)
    {
        if (!m_ctx || !m_ctx->IsAuthority())
            return;
        if (size != sizeof(TF_PingPlace) || !data)
        {
            ++m_badPackets;
            return;
        }
        TF_PingPlace msg{};
        std::memcpy(&msg, data, sizeof(msg));
        if (msg.type >= static_cast<uint8_t>(TFPingType::COUNT) || !std::isfinite(msg.posX) ||
            !std::isfinite(msg.posY) || !std::isfinite(msg.posZ))
        {
            ++m_badPackets;
            return;
        }
        const float pos[3] = {msg.posX, msg.posY, msg.posZ};
        ServerTryPlace(sender, static_cast<TFPingType>(msg.type), pos, msg.targetEntity);
    }

    bool TFPingSystem::ServerTryPlace(PlayerId sender, TFPingType type, const float pos[3], EntityId targetEntity)
    {
        if (!m_ctx || !m_ctx->IsAuthority() || !m_ctx->players || sender == kInvalidPlayer)
            return false;

        PawnInfo me{};
        if (!m_ctx->players->GetPawnByPlayer(sender, me) || !me.alive)
        {
            ++m_rejected;
            return false;
        }

        const double now = NowSec();
        const auto rlIt = m_nextPingAt.find(sender);
        if (rlIt != m_nextPingAt.end() && now < rlIt->second)
        {
            ++m_rejected;
            return false;
        }

        ServerPing p;
        p.owner = sender;
        p.faction = me.faction;
        p.type = type;

        switch (type)
        {
        case TFPingType::Enemy:
        {
            // Anchor to the SERVER's view of the named pawn — never client data.
            PawnInfo target{};
            if (targetEntity == 0 || !m_ctx->players->GetPawnByEntity(targetEntity, target) || !target.alive ||
                target.faction == me.faction || target.faction == FactionId::None)
            {
                ++m_rejected;
                return false;
            }
            // A ping may never out a cloaked Ghost (TFNameplates parity).
            if (m_ctx->abilities && m_ctx->abilities->IsPawnVeiled(targetEntity))
            {
                ++m_rejected;
                return false;
            }
            if (std::sqrt(WeaponMath::Dist2(target.pos, me.pos)) > kTFPingMaxRangeM + kTFPingRangeSlackM)
            {
                ++m_rejected;
                return false;
            }
            p.pos[0] = target.pos[0];
            p.pos[1] = target.pos[1];
            p.pos[2] = target.pos[2];
            break;
        }
        case TFPingType::NeedSupport:
            // Always the placer's own pawn; the payload position is ignored.
            p.pos[0] = me.pos[0];
            p.pos[1] = me.pos[1];
            p.pos[2] = me.pos[2];
            break;
        default: // Location
            if (std::sqrt(WeaponMath::Dist2(pos, me.pos)) > kTFPingMaxRangeM + kTFPingRangeSlackM)
            {
                ++m_rejected;
                return false;
            }
            p.pos[0] = pos[0];
            p.pos[1] = pos[1];
            p.pos[2] = pos[2];
            break;
        }

        // Live cap per player: replace the oldest (modern-FPS convention).
        uint32_t mine = 0;
        size_t oldest = m_live.size();
        double oldestAt = 1.0e18;
        for (size_t i = 0; i < m_live.size(); ++i)
        {
            if (m_live[i].owner != sender)
                continue;
            ++mine;
            if (m_live[i].placedAt < oldestAt)
            {
                oldestAt = m_live[i].placedAt;
                oldest = i;
            }
        }
        if (mine >= kTFMaxLivePingsPerPlayer && oldest < m_live.size())
            ServerRemovePing(oldest);

        p.id = m_nextPingId++;
        if (m_nextPingId == 0)
            m_nextPingId = 1;
        p.squad = m_ctx->squads ? m_ctx->squads->SquadOf(sender) : kInvalidSquad;
        p.placedAt = now;
        p.expiresAt = now + (type == TFPingType::Enemy ? kTFPingEnemyLifetimeSec : kTFPingLifetimeSec);

        m_nextPingAt[sender] = now + kTFPingIntervalSec;
        ++m_placed;
        m_live.push_back(p);
        BroadcastState(p, /*op*/ 0);
        return true;
    }

    void TFPingSystem::ServerSweepExpired()
    {
        const double now = NowSec();
        for (size_t i = 0; i < m_live.size();)
        {
            if (m_live[i].expiresAt <= now)
            {
                ++m_expired;
                ServerRemovePing(i); // erases; do not advance
            }
            else
            {
                ++i;
            }
        }
    }

    void TFPingSystem::ServerRemovePing(size_t index)
    {
        if (index >= m_live.size())
            return;
        BroadcastState(m_live[index], /*op*/ 1);
        m_live.erase(m_live.begin() + static_cast<std::ptrdiff_t>(index));
    }

    void TFPingSystem::BroadcastState(const ServerPing& ping, uint8_t op)
    {
        TF_PingState msg{};
        msg.pingId = ping.id;
        msg.op = op;
        msg.type = static_cast<uint8_t>(ping.type);
        msg.owner = ping.owner;
        msg.posX = ping.pos[0];
        msg.posY = ping.pos[1];
        msg.posZ = ping.pos[2];
        msg.lifeSec = op == 0 ? static_cast<float>(std::max(0.0, ping.expiresAt - NowSec())) : 0.0f;
        msg.ownerFaction = static_cast<uint8_t>(ping.faction);

        ForEachRecipient(ping.owner, ping.squad, [&](PlayerId target) { SendStateTo(target, msg); });
    }

    void TFPingSystem::ForEachRecipient(PlayerId owner, SquadId squad, const std::function<void(PlayerId)>& fn) const
    {
        // Membership is evaluated at event time against the server registry
        // (kInvalidSquad == solo: owner only). The candidate set is the local
        // host player (never a socket client) plus every connected client.
        const auto visible = [&](PlayerId p)
        {
            if (p == owner)
                return true;
            return squad != kInvalidSquad && m_ctx->squads && m_ctx->squads->SquadOf(p) == squad;
        };

        if (m_ctx->HasLocalPlayer() && m_ctx->role != NetRole::Client && m_ctx->localPlayer != kInvalidPlayer &&
            visible(m_ctx->localPlayer))
        {
            fn(m_ctx->localPlayer);
        }

#ifdef ENABLE_NETWORKING
        auto& nm = Spark::Net::NativeNetwork::GlobalManager();
        if (Spark::Net::NativeNetwork::InstanceGetRole(nm) != Spark::Net::NativeNetworkRole::Server)
            return;
        for (const auto& info : Spark::Net::NativeNetwork::InstanceGetClients(nm))
        {
            const auto id = info.id;
            if (info.state == Spark::Net::ConnectionState::Connected && visible(id))
                fn(id);
        }
#endif
    }

    void TFPingSystem::SendStateTo(PlayerId target, const TF_PingState& msg)
    {
        // Listen host / standalone: the local player is not a network client —
        // feed the mirror directly (TFSquadSystem::SendEchoTo pattern).
        if (m_ctx && m_ctx->HasLocalPlayer() && target == m_ctx->localPlayer && m_ctx->role != NetRole::Client)
        {
            ClientHandleState(msg);
            return;
        }
#ifdef ENABLE_NETWORKING
        auto& nm = Spark::Net::NativeNetwork::GlobalManager();
        if (Spark::Net::NativeNetwork::InstanceGetRole(nm) == Spark::Net::NativeNetworkRole::None)
            return;
        Spark::Net::NetworkMessage net;
        net.type = static_cast<Spark::Net::MessageType>(kTFMsgPingState);
        net.channel = Spark::Net::ChannelType::Reliable;
        net.payload.resize(sizeof(msg));
        std::memcpy(net.payload.data(), &msg, sizeof(msg));
        Spark::Net::NativeNetwork::InstanceSendToClient(nm, target, net);
#else
        (void)target;
#endif
    }

    // ---------------------------------------------------------------------------
    // Client: request routing + mirror store
    // ---------------------------------------------------------------------------

    void TFPingSystem::UiRequestPing(TFPingType type, const float pos[3], EntityId targetEntity)
    {
        if (!m_ctx || m_ctx->localPlayer == kInvalidPlayer || type >= TFPingType::COUNT || !pos)
            return;
        if (m_ctx->IsAuthority())
        {
            // Mirror the RouteClientMessage enter-world gate for the direct
            // authority path (TFGrenadeSystem::SendThrow defense-in-depth).
#ifdef ENABLE_NETWORKING
            if (!m_ctx->serverSim || !m_ctx->serverSim->IsEnteredWorld(m_ctx->localPlayer))
                return;
#endif
            ServerTryPlace(m_ctx->localPlayer, type, pos, targetEntity);
        }
        else if (m_ctx->clientNet)
        {
            TF_PingPlace req{};
            req.type = static_cast<uint8_t>(type);
            req.posX = pos[0];
            req.posY = pos[1];
            req.posZ = pos[2];
            req.targetEntity = targetEntity;
            m_ctx->clientNet->SendMsg(static_cast<TFMsg>(kTFMsgPingPlace), &req, sizeof(req));
        }
    }

    void TFPingSystem::ClientHandleState(const TF_PingState& msg)
    {
        if (msg.op != 0)
        {
            m_clientPings.erase(msg.pingId);
            return;
        }
        if (msg.type >= static_cast<uint8_t>(TFPingType::COUNT) || !std::isfinite(msg.posX) ||
            !std::isfinite(msg.posY) || !std::isfinite(msg.posZ) || !std::isfinite(msg.lifeSec))
        {
            ++m_badPackets;
            return;
        }
        ClientPing& p = m_clientPings[msg.pingId];
        p.type = static_cast<TFPingType>(msg.type);
        p.faction = msg.ownerFaction < static_cast<uint8_t>(FactionId::COUNT) ? static_cast<FactionId>(msg.ownerFaction)
                                                                              : FactionId::None;
        p.owner = msg.owner;
        p.pos[0] = msg.posX;
        p.pos[1] = msg.posY;
        p.pos[2] = msg.posZ;
        p.lifeLeft = std::clamp(msg.lifeSec, 0.0f, kTFPingLifetimeSec);
        p.age = 0.0f;
    }

    void TFPingSystem::ClientAdvance(float dt)
    {
        if (dt <= 0.0f || m_clientPings.empty())
            return;
        for (auto& [id, p] : m_clientPings)
        {
            (void)id;
            p.age += dt;
            p.lifeLeft -= dt;
        }
        // Local lifetime is the safety net for a lost remove packet.
        std::erase_if(m_clientPings, [](const auto& kv) { return kv.second.lifeLeft <= 0.0f; });
    }

    void TFPingSystem::ForEachActivePing(const std::function<void(const TFPingView&)>& fn) const
    {
        for (const auto& [id, p] : m_clientPings)
        {
            TFPingView v{};
            v.pingId = id;
            v.type = p.type;
            v.faction = p.faction;
            v.owner = p.owner;
            v.pos[0] = p.pos[0];
            v.pos[1] = p.pos[1];
            v.pos[2] = p.pos[2];
            v.lifeLeft = p.lifeLeft;
            v.age = p.age;
            fn(v);
        }
    }

    // ---------------------------------------------------------------------------
    // Net handlers (pure clients; TFAbilitySystem lifecycle pattern)
    // ---------------------------------------------------------------------------

#ifdef ENABLE_NETWORKING

    bool TFPingSystem::ClientNetActive() const
    {
        auto& nm = Spark::Net::NativeNetwork::GlobalManager();
        return m_ctx->role == NetRole::Client &&
               Spark::Net::NativeNetwork::InstanceGetRole(nm) == Spark::Net::NativeNetworkRole::Client &&
               Spark::Net::NativeNetwork::InstanceGetConnectionState(nm) == Spark::Net::ConnectionState::Connected;
    }

    void TFPingSystem::EnsureClientHandlers()
    {
        using Spark::Net::MessageType;
        using Spark::Net::NetworkMessage;
        auto& nm = Spark::Net::NativeNetwork::GlobalManager();
        Spark::Net::NativeNetwork::InstanceRegisterHandler(nm, static_cast<MessageType>(kTFMsgPingState),
                                                           [this](const NetworkMessage& m)
                                                           {
                                                               if (m.payload.size() != sizeof(TF_PingState))
                                                               {
                                                                   ++m_badPackets;
                                                                   return;
                                                               }
                                                               TF_PingState msg{};
                                                               std::memcpy(&msg, m.payload.data(), sizeof(msg));
                                                               ClientHandleState(msg);
                                                           });
        m_clientHandlers = true;
        Spark::ModuleLog::Info("[TF] ping mirror handler registered");
    }

    void TFPingSystem::ReleaseClientHandlers()
    {
        // Remove (never replace) this observer. An empty placeholder lambda is itself code in this module
        // image: it outlived unload, and during hot reload it overwrote the replacement module's handler.
        // Inside the module's teardown scope NetworkManager leaves a slot the replacement already owns
        // untouched.
        auto& nm = Spark::Net::NativeNetwork::GlobalManager();
        Spark::Net::NativeNetwork::InstanceUnregisterHandler(nm, static_cast<Spark::Net::MessageType>(kTFMsgPingState));
        m_clientHandlers = false;
    }

#endif // ENABLE_NETWORKING

    // ---------------------------------------------------------------------------
    // Debug UI
    // ---------------------------------------------------------------------------

    void TFPingSystem::RenderDebugUI()
    {
#ifdef SPARK_HAS_IMGUI
        if (!ImGui::CollapsingHeader("TF Pings"))
            return;
        ImGui::Text("server live : %zu", m_live.size());
        ImGui::Text("placed      : %u ok, %u rejected", m_placed, m_rejected);
        ImGui::Text("expired     : %u", m_expired);
        ImGui::Text("client view : %zu markers", m_clientPings.size());
        ImGui::Text("bad packets : %u", m_badPackets);
#endif
    }

} // namespace Terrafront
