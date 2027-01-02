/**
 * @file TFWorldSetupNet.cpp
 * @brief TFWorldSetup networking boot (frozen API): StartHost/StartDedicated/
 *        Connect, the WorldServer + single-continent AreaServer bring-up,
 *        NetworkManager session bridging and teardown. Scene/terrain load
 *        lives in TFWorldSetup.cpp (same class, split per the repo file-size
 *        rules — mirrors the TFRegionSystem/-Net split).
 */
#include "World/TFWorldSetup.h"

#include "Net/TFServerSim.h"
#include "Net/TFClientNet.h"

#include <Spark/ModuleLog.h>
#include <Spark/NativeDiagnostics.h>

#ifdef ENABLE_NETWORKING
#include <Spark/AreaServerTypes.h>
#include <Spark/IAreaSimulation.h>
#include <Spark/NativeNetwork.h>
#endif

#include <algorithm>
#include <string>
#include <type_traits>

namespace Terrafront
{

    namespace
    {

#ifdef ENABLE_NETWORKING
        /// Attach TFServerSim to the AreaServer tick if (and only if) it implements
        /// Spark::Net::IAreaSimulation. Template so this file compiles even while the
        /// TFServerSim agent has not landed the interface yet; at final build time
        /// the true branch is taken (frozen contract, DESIGN.md §2).
        template <typename TSim> void AttachSimulation(Spark::Net::AreaServer* area, TSim* sim)
        {
            if constexpr (std::is_base_of_v<Spark::Net::IAreaSimulation, TSim>)
            {
                Spark::Net::NativeNetwork::AreaServerSetSimulation(area, sim);
                Spark::ModuleLog::Info("[TF] TFServerSim attached to AreaServer tick ({:.0f} Hz)", kServerTickHz);
            }
            else
            {
                (void)area;
                (void)sim;
                Spark::ModuleLog::Warn(
                    "[TF] TFServerSim does not implement IAreaSimulation; area tick hook not attached");
            }
        }
#endif // ENABLE_NETWORKING

    } // namespace

    // ---------------------------------------------------------------------------
    // Networking boot (frozen API)
    // ---------------------------------------------------------------------------

    bool TFWorldSetup::StartHost(uint16_t port)
    {
#ifdef ENABLE_NETWORKING
        return BootServer(port, NetRole::ListenHost);
#else
        (void)port;
        Spark::ModuleLog::Error("[TF] StartHost: built without ENABLE_NETWORKING");
        return false;
#endif
    }

    bool TFWorldSetup::StartDedicated(uint16_t port)
    {
#ifdef ENABLE_NETWORKING
        return BootServer(port, NetRole::DedicatedServer);
#else
        (void)port;
        Spark::ModuleLog::Error("[TF] StartDedicated: built without ENABLE_NETWORKING");
        return false;
#endif
    }

    bool TFWorldSetup::Connect(const std::string& ip, uint16_t port)
    {
#ifdef ENABLE_NETWORKING
        // Reconnect hygiene (multimap-plumbing W13 gap #2, docs/TERRAFRONT_MULTIMAP.md
        // §4 item 2): Connect() can be called a second time on an already-used
        // instance — TFTravelSystem::ClientRequestContinentHop does exactly this
        // for a continent hop. Without tearing down first, the OLD m_worldServer/
        // m_areaServer/m_knownClients survive (leaked + still ticking) and the new
        // NetworkManager::Connect races whatever socket state the previous session
        // left behind. StopNetworking() is the same reset Shutdown() already uses;
        // it does NOT touch scene/collision/camera (those stay owned by the
        // single-continent-per-process boot — see the design doc), only the
        // networking layer, so this is safe to run before every (re)connect.
        if (m_netBooted)
        {
            if (m_ctx->clientNet)
            {
                m_ctx->clientNet->Disconnect();
            }
            StopNetworking();
        }

        auto& nm = Spark::Net::NativeNetwork::GlobalManager();
        if (!Spark::Net::NativeNetwork::InstanceInitialize(nm))
        {
            Spark::ModuleLog::Error("[TF] Connect: NetworkManager init failed");
            return false;
        }
        if (!Spark::Net::NativeNetwork::InstanceUseDefaultSecurityConfig(nm, Spark::Net::NativeNetworkRole::Client) ||
            !Spark::Net::NativeNetwork::InstanceConnect(nm, ip, port, "TerrafrontPlayer"))
        {
            Spark::ModuleLog::Error("[TF] Connect to {}:{} failed", ip, port);
            return false;
        }
        m_netBooted = true;
        m_ctx->role = NetRole::Client;
        // TFClientNet observes the NetworkManager connection in its Update and
        // runs the TF handshake (WorldWelcome / FactionSelect / SpawnRequest).
        Spark::NativeDiagnostics::ConsoleLogInfo(m_ctx ? m_ctx->engine : nullptr,
                                                 "[TF] Connecting to " + ip + ":" + std::to_string(port));
        return true;
#else
        (void)ip;
        (void)port;
        Spark::ModuleLog::Error("[TF] Connect: built without ENABLE_NETWORKING");
        return false;
#endif
    }

#ifdef ENABLE_NETWORKING

    bool TFWorldSetup::BootServer(uint16_t port, NetRole role)
    {
        if (m_netBooted || m_worldServer || m_areaServer)
        {
            StopNetworking();
        }

        auto& nm = Spark::Net::NativeNetwork::GlobalManager();
        if (!Spark::Net::NativeNetwork::InstanceInitialize(nm))
        {
            Spark::ModuleLog::Error("[TF] BootServer: NetworkManager init failed");
            return false;
        }
        if (!Spark::Net::NativeNetwork::InstanceUseDefaultSecurityConfig(nm, Spark::Net::NativeNetworkRole::Server) ||
            !Spark::Net::NativeNetwork::InstanceStartServer(nm, port, static_cast<int>(kMaxPlayers)))
        {
            Spark::ModuleLog::Error("[TF] BootServer: StartServer on port {} failed", port);
            return false;
        }

        // WorldServer + ONE AreaServer covering the whole 4096m continent
        // (DESIGN.md §2 topology; region hexes are game logic, not areas).
        m_worldServer = Spark::Net::NativeNetwork::CreateWorldServer();
        Spark::Net::NativeWorldServerConfig wc{};
        wc.worldName = "TERRAFRONT " + std::string("Cindral Wastes");
        wc.port = static_cast<uint16_t>(port + 1);
        wc.interServerPort = static_cast<uint16_t>(port + 2);
        wc.maxTotalClients = static_cast<int>(kMaxPlayers);
        wc.tickRate = 10.0f;
        wc.enableLoadBalancing = false; // single area, nothing to balance
        if (!Spark::Net::NativeNetwork::WorldServerStart(m_worldServer, wc))
        {
            Spark::ModuleLog::Warn("[TF] WorldServer failed to start (continuing: NetworkManager carries gameplay)");
            Spark::Net::NativeNetwork::DestroyWorldServer(m_worldServer);
            m_worldServer = nullptr;
        }

        Spark::Net::AreaServerConfig ac{};
        ac.areaId = 1;
        ac.areaName = "CindralWastes";
        ac.scenePath = m_scenePath;
        ac.port = static_cast<uint16_t>(port + 3);
        ac.interServerPort = static_cast<uint16_t>(port + 4);
        ac.tickRate = kServerTickHz;
        ac.maxClients = static_cast<int>(kMaxPlayers);
        ac.enableAI = false;
        ac.enablePhysics = true;
        ac.enableScripting = false;
        if (m_worldServer)
        {
            Spark::Net::NativeNetwork::WorldServerRegisterAreaServer(m_worldServer, ac);
        }

        m_areaServer = Spark::Net::NativeNetwork::CreateAreaServer();
        if (Spark::Net::NativeNetwork::AreaServerStart(m_areaServer, ac))
        {
            if (m_ctx->serverSim)
            {
                AttachSimulation(m_areaServer, m_ctx->serverSim);
            }
        }
        else
        {
            Spark::ModuleLog::Warn("[TF] AreaServer failed to start");
            Spark::Net::NativeNetwork::DestroyAreaServer(m_areaServer);
            m_areaServer = nullptr;
        }

        m_knownClients.clear();
        m_netBooted = true;
        m_ctx->role = role;

        const char* roleName = (role == NetRole::DedicatedServer) ? "dedicated server" : "listen host";
        Spark::ModuleLog::Info("[TF] Serving Cindral Wastes as {} on port {}", roleName, port);
        Spark::NativeDiagnostics::ConsoleLogInfo(
            m_ctx ? m_ctx->engine : nullptr, "[TF] " + std::string(roleName) + " up on port " + std::to_string(port));
        return true;
    }

    void TFWorldSetup::BridgeWorldServerSessions()
    {
        if (!m_worldServer || !Spark::Net::NativeNetwork::WorldServerIsRunning(m_worldServer))
        {
            return;
        }

        auto& nm = Spark::Net::NativeNetwork::GlobalManager();
        const auto clients = Spark::Net::NativeNetwork::InstanceGetClients(nm);

        for (const auto& info : clients)
        {
            if (m_knownClients.insert(info.id).second)
            {
                Spark::Net::NativeNetwork::WorldServerHandlePlayerConnect(m_worldServer, info.id, info.name,
                                                                          {0.0f, 0.0f, 0.0f});
            }
        }
        for (auto it = m_knownClients.begin(); it != m_knownClients.end();)
        {
            const bool present =
                std::any_of(clients.begin(), clients.end(), [&](const auto& c) { return c.id == *it; });
            if (!present)
            {
                Spark::Net::NativeNetwork::WorldServerHandlePlayerDisconnect(m_worldServer, *it);
                it = m_knownClients.erase(it);
            }
            else
            {
                ++it;
            }
        }
    }

    void TFWorldSetup::StopNetworking()
    {
        if (m_areaServer)
        {
            Spark::Net::NativeNetwork::AreaServerStop(m_areaServer);
            Spark::Net::NativeNetwork::DestroyAreaServer(m_areaServer);
            m_areaServer = nullptr;
        }
        // The transport owns only sockets/queues. Terrafront owns authenticated
        // sessions and must drain them while player/progression/database systems
        // are still valid, before NetworkManager discards its client list and
        // handler table. This also resets handler registration for a same-process
        // stop -> host restart.
        if (m_ctx && m_ctx->serverSim)
        {
            m_ctx->serverSim->PrepareNetworkStop();
        }
        if (m_worldServer)
        {
            Spark::Net::NativeNetwork::WorldServerStop(m_worldServer);
            Spark::Net::NativeNetwork::DestroyWorldServer(m_worldServer);
            m_worldServer = nullptr;
        }
        if (m_netBooted)
        {
            auto& nm = Spark::Net::NativeNetwork::GlobalManager();
            if (Spark::Net::NativeNetwork::InstanceGetRole(nm) == Spark::Net::NativeNetworkRole::Server)
            {
                Spark::Net::NativeNetwork::InstanceStopServer(nm);
            }
            else
            {
                Spark::Net::NativeNetwork::InstanceDisconnect(nm);
            }
            Spark::Net::NativeNetwork::InstanceShutdown(nm);
            m_netBooted = false;
        }
        m_knownClients.clear();
        if (m_ctx)
        {
            m_ctx->role = NetRole::Standalone;
        }
    }

#endif // ENABLE_NETWORKING

} // namespace Terrafront
