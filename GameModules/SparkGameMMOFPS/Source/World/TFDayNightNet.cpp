/**
 * @file TFDayNightNet.cpp
 * @brief TFDayNight wire plumbing: the reliable TF_TimeOfDay broadcast on the
 *        frozen 0x5478 id, client mirror handler lifecycle, the reliable
 *        server->client send helper and the late-joiner burst / leaver sweep
 *        poll. Split from TFDayNight.cpp (same class, split per the repo
 *        file-size rules — mirrors the TFAlertSystem split).
 */
#include "World/TFDayNight.h"

#include <Spark/ModuleLog.h>

#ifdef ENABLE_NETWORKING
#include <Spark/NativeNetwork.h>
#endif

#include <algorithm>
#include <cstring>

namespace Terrafront
{

    // ---------------------------------------------------------------------------
    // Wire
    // ---------------------------------------------------------------------------

    void TFDayNight::BroadcastTime()
    {
#ifdef ENABLE_NETWORKING
        using Spark::Net::NativeNetwork;
        auto& nm = NativeNetwork::GlobalManager();
        if (NativeNetwork::InstanceGetRole(nm) == Spark::Net::NativeNetworkRole::Server)
        {
            TF_TimeOfDay msg{};
            msg.dayFrac = m_dayFrac;
            msg.rate = kTFDayRatePerSec;
            for (const auto& client : NativeNetwork::InstanceGetClients(nm))
            {
                if (client.state == Spark::Net::ConnectionState::Connected)
                    SendWire(client.id, msg);
            }
        }
#endif
        // Listen host / standalone local player: visuals read the server clock
        // directly through GetView — no loopback mirror write needed.
    }

#ifdef ENABLE_NETWORKING

    bool TFDayNight::ClientNetActive() const
    {
        using Spark::Net::NativeNetwork;
        auto& nm = NativeNetwork::GlobalManager();
        return m_ctx->role == NetRole::Client &&
               NativeNetwork::InstanceGetRole(nm) == Spark::Net::NativeNetworkRole::Client &&
               NativeNetwork::InstanceGetConnectionState(nm) == Spark::Net::ConnectionState::Connected;
    }

    void TFDayNight::EnsureClientHandlers()
    {
        using Spark::Net::MessageType;
        using Spark::Net::NativeNetwork;
        using Spark::Net::NetworkMessage;
        auto& nm = NativeNetwork::GlobalManager();
        NativeNetwork::InstanceRegisterHandler(nm, static_cast<MessageType>(kTFMsgTimeOfDay),
                                               [this](const NetworkMessage& m)
                                               {
                                                   if (m.payload.size() != sizeof(TF_TimeOfDay))
                                                   {
                                                       ++m_badPackets;
                                                       return;
                                                   }
                                                   TF_TimeOfDay msg{};
                                                   std::memcpy(&msg, m.payload.data(), sizeof(msg));
                                                   msg.dayFrac = WrapFrac(msg.dayFrac);
                                                   msg.rate = std::clamp(msg.rate, 0.0f, 1.0f); // sanity: <= 1 day/sec
                                                   m_mirror = msg;
                                                   m_mirrorValid = true;
                                                   ++m_syncsRx;
                                               });
        m_clientHandlers = true;
        Spark::ModuleLog::Info("[TF] time-of-day mirror handler registered");
    }

    void TFDayNight::ReleaseClientHandlers()
    {
        // Remove (never replace) this observer. An empty placeholder lambda is itself code in this module
        // image: it outlived unload, and during hot reload it overwrote the replacement module's handler.
        // Inside the module's teardown scope NetworkManager leaves a slot the replacement already owns
        // untouched.
        using Spark::Net::NativeNetwork;
        auto& nm = NativeNetwork::GlobalManager();
        NativeNetwork::InstanceUnregisterHandler(nm, static_cast<Spark::Net::MessageType>(kTFMsgTimeOfDay));
        m_clientHandlers = false;
    }

    void TFDayNight::SendWire(PlayerId target, const TF_TimeOfDay& msg)
    {
        using Spark::Net::NativeNetwork;
        auto& nm = NativeNetwork::GlobalManager();
        if (NativeNetwork::InstanceGetRole(nm) != Spark::Net::NativeNetworkRole::Server)
            return;
        Spark::Net::NetworkMessage out;
        out.type = static_cast<Spark::Net::MessageType>(kTFMsgTimeOfDay);
        out.channel = Spark::Net::ChannelType::Reliable;
        out.payload.resize(sizeof(msg));
        std::memcpy(out.payload.data(), &msg, sizeof(msg));
        NativeNetwork::InstanceSendToClient(nm, target, out);
        ++m_syncsSent;
    }

    void TFDayNight::PollJoins()
    {
        using Spark::Net::NativeNetwork;
        auto& nm = NativeNetwork::GlobalManager();
        if (NativeNetwork::InstanceGetRole(nm) != Spark::Net::NativeNetworkRole::Server)
            return;

        const auto clients = NativeNetwork::InstanceGetClients(nm);

        // Late-joiner burst: unlike alerts, EVERY fresh client needs the clock
        // immediately (the mirror default is only the boot time).
        for (const auto& client : clients)
        {
            if (client.state != Spark::Net::ConnectionState::Connected || m_knownClients.contains(client.id))
                continue;
            m_knownClients.insert(client.id);
            TF_TimeOfDay msg{};
            msg.dayFrac = m_dayFrac;
            msg.rate = kTFDayRatePerSec;
            SendWire(client.id, msg);
        }

        // Leaver sweep: recycled-PlayerId hygiene.
        std::erase_if(m_knownClients,
                      [&clients](PlayerId id)
                      {
                          return !std::any_of(clients.begin(), clients.end(),
                                              [id](const Spark::Net::NativeClientInfo& c) { return c.id == id; });
                      });
    }

#endif // ENABLE_NETWORKING

} // namespace Terrafront
