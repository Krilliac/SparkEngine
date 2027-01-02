/**
 * @file TFLanDiscovery.cpp
 * @brief W11 server-browser lane: lifecycle + LAN beacon broadcaster half
 *        (see header). The scanner half lives in TFLanDiscoveryScan.cpp; the
 *        shared WinSock/BSD socket shim lives in TFLanDiscoveryInternal.h.
 *
 * Raw UDP sockets (WinSock on Windows, BSD sockets elsewhere) consume the
 * active NetworkManager endpoint/advertisement snapshot and read GetClients()
 * for the advertised player count. They never mutate NetworkManager.
 */
#include "Game/TFLanDiscovery.h"

#include <Spark/NativeDiagnostics.h>
#include <Spark/ModuleLog.h>

#include "Data/TFDataTables.h"

#include "Game/TFLanDiscoveryInternal.h"

#ifdef ENABLE_NETWORKING
#include <Spark/NativeNetwork.h> // read-only: client count for the beacon

#ifdef SPARK_PLATFORM_WINDOWS
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif
#endif // ENABLE_NETWORKING

#include <Spark/StringUtils.h>
#include <algorithm>
#include <charconv>
#include <cstring>
#include <utility>

namespace Terrafront
{

    using namespace LanDetail;

#ifdef ENABLE_NETWORKING
    constexpr float kTargetRefreshSec = 30.0f;
#endif

    void TFLanDiscovery::RegisterConsoleCommands()
    {
        Spark::NativeDiagnostics::ConsoleRegisterCommand(
            m_ctx->engine, "tf_server_name",
            [](const std::vector<std::string>& args, void* data) -> std::string
            {
                auto& name = static_cast<TFLanDiscovery*>(data)->m_serverName;
                if (!args.empty())
                {
                    std::string value = args.front();
                    for (size_t i = 1; i < args.size(); ++i)
                    {
                        value += " " + args[i];
                    }
                    name = std::move(value);
                }
                return name;
            },
            this, "Public display name in the LAN beacon", "TERRAFRONT", "tf_server_name [name...]", false, this);

        Spark::NativeDiagnostics::ConsoleRegisterCommand(
            m_ctx->engine, "tf_lan_advertise",
            [](const std::vector<std::string>& args, void* data) -> std::string
            {
                auto& advertise = static_cast<TFLanDiscovery*>(data)->m_advertise;
                if (!args.empty())
                {
                    const auto value = Spark::StringUtils::ParseBool(args.front());
                    if (args.size() != 1 || !value)
                    {
                        return "usage: tf_lan_advertise [on|off]";
                    }
                    advertise = *value;
                }
                return advertise ? "on" : "off";
            },
            this, "Advertise while hosting if the network policy permits", "TERRAFRONT", "tf_lan_advertise [on|off]",
            false, this);

        Spark::NativeDiagnostics::ConsoleRegisterCommand(
            m_ctx->engine, "tf_lan_port",
            [](const std::vector<std::string>& args, void* data) -> std::string
            {
                auto& port = static_cast<TFLanDiscovery*>(data)->m_gamePort;
                if (!args.empty())
                {
                    uint16_t value = 0;
                    const auto& arg = args.front();
                    const auto end = arg.data() + arg.size();
                    const auto [ptr, error] = std::from_chars(arg.data(), end, value);
                    if (args.size() != 1 || error != std::errc{} || ptr != end || value == 0)
                    {
                        return "usage: tf_lan_port [1-65535]";
                    }
                    port = value;
                }
                return std::to_string(port);
            },
            this, "Game port advertised in the LAN beacon", "TERRAFRONT", "tf_lan_port [1-65535]", false, this);
    }

    TFLanDiscovery::TFLanDiscovery() = default;

    TFLanDiscovery::~TFLanDiscovery()
    {
        if (m_initialized)
        {
            Shutdown();
        }
    }

    bool TFLanDiscovery::Initialize(TFGameContext& ctx, TFEventBus& events)
    {
        (void)events; // no bus traffic: everything is polled off ctx.role
        m_ctx = &ctx;
        m_clock = 0.0;
        m_beaconTimer = 0.0f;
        m_targetRefreshTimer = 0.0f;
        m_beaconFailed = false;
        m_scanFailed = false;
        m_servers.clear();
        m_endpointPolicy = Spark::Net::NetworkEndpointPolicy{};
        m_allowAdvertisement = false;

#ifdef ENABLE_NETWORKING
#ifdef SPARK_PLATFORM_WINDOWS
        // Ref-counted by the OS; safe alongside NetworkManager's own WSAStartup.
        WSADATA wsaData{};
        m_wsaStarted = (WSAStartup(MAKEWORD(2, 2), &wsaData) == 0);
        if (!m_wsaStarted)
        {
            Spark::ModuleLog::Warn("[TF] lan: WSAStartup failed - LAN discovery disabled");
            m_beaconFailed = true;
            m_scanFailed = true;
        }
#endif
#else
        // No sockets in this build: latch both halves off quietly.
        m_beaconFailed = true;
        m_scanFailed = true;
#endif

        RegisterConsoleCommands();
        m_initialized = true;
        RefreshEndpointConfiguration();
        Spark::ModuleLog::Info("[TF] TFLanDiscovery initialized (beacon port {})",
                               static_cast<unsigned>(kTFLanBeaconPort));
        return true;
    }

    void TFLanDiscovery::Shutdown()
    {
        if (!m_initialized)
        {
            return;
        }
        for (const char* command : {"tf_server_name", "tf_lan_advertise", "tf_lan_port"})
        {
            Spark::NativeDiagnostics::ConsoleUnregisterCommand(m_ctx->engine, command, this);
        }
        StopBeacon();
        StopScanning();
        m_servers.clear();
#if defined(ENABLE_NETWORKING) && defined(SPARK_PLATFORM_WINDOWS)
        if (m_wsaStarted)
        {
            WSACleanup();
            m_wsaStarted = false;
        }
#endif
        m_initialized = false;
    }

    void TFLanDiscovery::Update(float deltaTime)
    {
        if (!m_initialized)
        {
            return;
        }

        RefreshEndpointConfiguration();
        m_clock += static_cast<double>(deltaTime);
        UpdateBeacon(deltaTime);
        UpdateScanner();

        // Expire entries that missed 3 consecutive beacons.
        std::erase_if(m_servers, [this](const TFLanServerEntry& e)
                      { return m_clock - e.lastSeen > static_cast<double>(kTFLanServerTtlSec); });
    }

    bool TFLanDiscovery::IsBeaconActive() const
    {
#ifdef ENABLE_NETWORKING
        return m_beaconSock != kInvalidSock;
#else
        return false;
#endif
    }

    bool TFLanDiscovery::IsScanning() const
    {
#ifdef ENABLE_NETWORKING
        return m_scanSock != kInvalidSock;
#else
        return false;
#endif
    }

    // -----------------------------------------------------------------------
    // Beacon (server side)
    // -----------------------------------------------------------------------

    void TFLanDiscovery::UpdateBeacon(float dt)
    {
#ifdef ENABLE_NETWORKING
        const NetRole role = m_ctx ? m_ctx->role : NetRole::Standalone;
        const bool hosting = (role == NetRole::ListenHost || role == NetRole::DedicatedServer);
        const bool want = hosting && m_allowAdvertisement && m_advertise && !m_beaconFailed;

        if (want && m_beaconSock == kInvalidSock)
        {
            StartBeacon();
        }
        else if (!want && m_beaconSock != kInvalidSock)
        {
            StopBeacon();
        }

        if (m_beaconSock == kInvalidSock)
        {
            return;
        }

        m_targetRefreshTimer += dt;
        if (m_targetRefreshTimer >= kTargetRefreshSec)
        {
            m_targetRefreshTimer = 0.0f;
            RefreshBroadcastTargets();
        }

        m_beaconTimer += dt;
        if (m_beaconTimer >= kTFLanBeaconIntervalSec)
        {
            m_beaconTimer = 0.0f;
            BroadcastBeacon();
        }
#else
        (void)dt;
#endif
    }

    void TFLanDiscovery::StartBeacon()
    {
#ifdef ENABLE_NETWORKING
        if (!m_allowAdvertisement || !m_endpointPolicy.IsValid())
        {
            m_beaconFailed = true;
            return;
        }
        const TFSockHandle s = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
#ifdef SPARK_PLATFORM_WINDOWS
        const bool created = (s != INVALID_SOCKET);
#else
        const bool created = (s >= 0);
#endif
        if (!created)
        {
            Spark::ModuleLog::Warn("[TF] lan: beacon socket() failed - LAN advertising disabled");
            m_beaconFailed = true;
            return;
        }

        sockaddr_in localAddress{};
        localAddress.sin_family = AF_INET;
        localAddress.sin_port = 0;
        localAddress.sin_addr.s_addr = htonl(m_endpointPolicy.BindAddress());
        if (bind(s, reinterpret_cast<const sockaddr*>(&localAddress), sizeof(localAddress)) != 0)
        {
            Spark::ModuleLog::Warn(
                "[TF] lan: beacon could not bind the configured interface - LAN advertising disabled");
            CloseSockHandle(s);
            m_beaconFailed = true;
            return;
        }

        const int broadcastOn = 1;
        if ((m_endpointPolicy.PeerScope() == Spark::Net::NetworkPeerScope::PrivateLan &&
             setsockopt(s, SOL_SOCKET, SO_BROADCAST, reinterpret_cast<const char*>(&broadcastOn),
                        sizeof(broadcastOn)) != 0) ||
            !SetNonBlocking(s))
        {
            Spark::ModuleLog::Warn("[TF] lan: beacon socket setup failed - LAN advertising disabled");
            CloseSockHandle(s);
            m_beaconFailed = true;
            return;
        }

        m_beaconSock = static_cast<intptr_t>(s);
        m_beaconTimer = 0.0f;
        m_targetRefreshTimer = 0.0f;
        RefreshBroadcastTargets();
        BroadcastBeacon(); // announce immediately; then every 2 s

        Spark::ModuleLog::Info(
            "[TF] lan: advertising '{}' on UDP {} (LAN-only; firewall stance = same as the game port)",
            m_serverName.c_str(), static_cast<unsigned>(kTFLanBeaconPort));
#endif
    }

    void TFLanDiscovery::StopBeacon()
    {
#ifdef ENABLE_NETWORKING
        if (m_beaconSock == kInvalidSock)
        {
            return;
        }
        CloseSockHandle(ToSock(m_beaconSock));
        m_beaconSock = kInvalidSock;
        m_bcastTargets.clear();
        Spark::ModuleLog::Info("[TF] lan: beacon stopped");
#endif
    }

    void TFLanDiscovery::RefreshBroadcastTargets()
    {
#ifdef ENABLE_NETWORKING
        m_bcastTargets.clear();
        if (m_beaconSock == kInvalidSock)
        {
            return;
        }
        if (m_endpointPolicy.PeerScope() == Spark::Net::NetworkPeerScope::LoopbackOnly)
        {
            m_bcastTargets.push_back(htonl(m_endpointPolicy.BindAddress()));
            return;
        }

        // The prefix was validated with the bind address and is the sole source
        // of truth. Never enumerate another interface or use 255.255.255.255.
        m_bcastTargets.push_back(htonl(m_endpointPolicy.BroadcastAddress()));
#endif // ENABLE_NETWORKING
    }

    void TFLanDiscovery::RefreshEndpointConfiguration()
    {
#ifdef ENABLE_NETWORKING
        const auto configuration = Spark::Net::NativeNetwork::GetDiscoveryConfiguration();
        // Before connecting, the login scanner uses the configured bind mode.
        // A running session must keep the policy captured when it started.
        const auto role = Spark::Net::NativeNetwork::InstanceGetRole(Spark::Net::NativeNetwork::GlobalManager());
        const auto nextPolicy = role == Spark::Net::NativeNetworkRole::None ? Spark::Net::CaptureNetworkEndpointPolicy()
                                                                            : configuration.endpointPolicy;
        const bool nextAllowAdvertisement =
            role == Spark::Net::NativeNetworkRole::Server && configuration.allowAdvertisement;
        const bool unchanged = nextPolicy.BindAddress() == m_endpointPolicy.BindAddress() &&
                               nextPolicy.SubnetPrefixLength() == m_endpointPolicy.SubnetPrefixLength() &&
                               nextPolicy.PeerScope() == m_endpointPolicy.PeerScope() &&
                               nextPolicy.Error() == m_endpointPolicy.Error() &&
                               nextAllowAdvertisement == m_allowAdvertisement;
        if (unchanged)
        {
            return;
        }

        StopBeacon();
        StopScanning();
        m_endpointPolicy = nextPolicy;
        m_allowAdvertisement = nextAllowAdvertisement;

#ifdef SPARK_PLATFORM_WINDOWS
        const bool platformReady = m_wsaStarted;
#else
        constexpr bool platformReady = true;
#endif
        m_beaconFailed = !platformReady || !m_endpointPolicy.IsValid();
        m_scanFailed = !platformReady || !m_endpointPolicy.IsValid();
        if (!m_endpointPolicy.IsValid())
        {
            Spark::ModuleLog::Warn("[TF] lan: endpoint policy rejected - discovery disabled");
        }
#endif
    }

    void TFLanDiscovery::FillBeacon(TF_LanBeacon& out) const
    {
        std::memset(&out, 0, sizeof(out));
        out.magic = kTFLanBeaconMagic;
        out.version = kTFLanBeaconVersion;
        out.gamePort = m_gamePort;
        out.maxPlayers = static_cast<uint8_t>(std::min<uint32_t>(kMaxPlayers, 255u));
        out.role = m_ctx ? static_cast<uint8_t>(m_ctx->role) : 0;

        uint32_t players = 0;
#ifdef ENABLE_NETWORKING
        {
            auto& nm = Spark::Net::NativeNetwork::GlobalManager();
            if (Spark::Net::NativeNetwork::InstanceGetRole(nm) != Spark::Net::NativeNetworkRole::None)
            {
                players = static_cast<uint32_t>(Spark::Net::NativeNetwork::InstanceGetClients(nm).size());
            }
        }
#endif
        // The listen host's local player rides the loopback router, not a socket.
        if (m_ctx && m_ctx->role == NetRole::ListenHost)
        {
            ++players;
        }
        out.playerCount = static_cast<uint8_t>(std::min<uint32_t>(players, 255u));

        // Public info ONLY beyond this point: display name + map name.
        std::strncpy(out.serverName, m_serverName.c_str(), sizeof(out.serverName) - 1);

        const char* map = "cindral_wastes";
        if (m_ctx && m_ctx->data && m_ctx->data->IsLoaded() && !m_ctx->data->GetContinent().name.empty())
        {
            map = m_ctx->data->GetContinent().name.c_str();
        }
        std::strncpy(out.mapName, map, sizeof(out.mapName) - 1);
    }

    void TFLanDiscovery::BroadcastBeacon()
    {
#ifdef ENABLE_NETWORKING
        if (!m_allowAdvertisement || !m_endpointPolicy.IsValid() || m_beaconSock == kInvalidSock)
        {
            return;
        }

        TF_LanBeacon beacon{};
        FillBeacon(beacon);

        for (const uint32_t target : m_bcastTargets)
        {
            sockaddr_in to{};
            to.sin_family = AF_INET;
            to.sin_port = htons(kTFLanBeaconPort);
            to.sin_addr.s_addr = target;
            // Best-effort: a dropped beacon self-heals on the next 2 s tick, so
            // send errors (including EWOULDBLOCK) are deliberately ignored.
            (void)sendto(ToSock(m_beaconSock), reinterpret_cast<const char*>(&beacon), static_cast<int>(sizeof(beacon)),
                         0, reinterpret_cast<const sockaddr*>(&to), sizeof(to));
        }
#endif
    }

} // namespace Terrafront
