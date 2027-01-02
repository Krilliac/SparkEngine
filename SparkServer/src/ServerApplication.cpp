/**
 * @file ServerApplication.cpp
 * @brief SparkServer process lifecycle implementation.
 */

#include "ServerApplication.h"

#include "GatewayAreaControl.h"
#include "ServiceConfigValidation.h"

#include "Core/EngineContext.h"
#include "Core/EngineRuntime.h"
#include "Core/FixedTimestepAccumulator.h"
#include "Core/ModuleManager.h"
#include "Engine/Networking/NetworkBindPolicy.h"
#include "Engine/Cinematic/Sequencer.h"
#include "Engine/Coroutine/CoroutineScheduler.h"
#include "Engine/ECS/Components.h"
#include "Engine/Events/EventSystem.h"
#include "Engine/SaveSystem/SaveSystem.h"
#include "Graphics/RHI/RHIBridge.h"
#include "Utils/ConfigParser.h"
#include "Utils/ConsoleProcessManager.h"
#include "Utils/Logger.h"
#include "Utils/SparkConsole.h"
#include "Utils/ScopeGuard.h"
#include "Utils/Timer.h"

#ifdef _WIN32
#include <windows.h>
#include <sddl.h>
#endif

#include <algorithm>
#include <array>
#include <charconv>
#include <cctype>
#include <cmath>
#include <format>
#include <iostream>
#include <limits>
#include <locale>
#include <sstream>
#include <thread>
#include <vector>

namespace Spark::Server
{
    namespace
    {
        template <typename T> bool ParseInteger(std::string_view text, T minValue, T maxValue, T& output)
        {
            T value{};
            const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
            if (error != std::errc{} || end != text.data() + text.size() || value < minValue || value > maxValue)
            {
                return false;
            }
            output = value;
            return true;
        }

        bool ParseFloat(std::string_view text, float minValue, float maxValue, float& output)
        {
            float value = 0.0f;
            std::istringstream parser{std::string{text}};
            parser.imbue(std::locale::classic());
            if (!(parser >> std::noskipws >> value) || parser.peek() != std::char_traits<char>::eof() ||
                !std::isfinite(value) || value < minValue || value > maxValue)
            {
                return false;
            }
            output = value;
            return true;
        }

        std::vector<std::string> SplitCommaSeparated(std::string_view value)
        {
            std::vector<std::string> result;
            size_t start = 0;
            while (start <= value.size())
            {
                const size_t comma = value.find(',', start);
                const size_t end = comma == std::string_view::npos ? value.size() : comma;
                std::string item(value.substr(start, end - start));
                const auto first = item.find_first_not_of(" \t");
                const auto last = item.find_last_not_of(" \t");
                if (first != std::string::npos)
                {
                    result.emplace_back(item.substr(first, last - first + 1));
                }
                if (comma == std::string_view::npos)
                {
                    break;
                }
                start = comma + 1;
            }
            return result;
        }

        std::string LowerAscii(std::string_view value)
        {
            std::string lowered(value);
            std::transform(lowered.begin(), lowered.end(), lowered.begin(),
                           [](unsigned char character) { return static_cast<char>(std::tolower(character)); });
            return lowered;
        }

        bool ValidateUniqueNetworkBoundaryKeys(const ConfigParser& config, std::string& error)
        {
            constexpr std::array<std::string_view, 3> securityKeys{"lan_only", "bind_address", "lan_broadcast"};
            for (const std::string_view canonicalKey : securityKeys)
            {
                size_t occurrences = 0;
                for (const std::string& section : config.GetSections())
                {
                    if (LowerAscii(section) != "network")
                    {
                        continue;
                    }
                    for (const std::string& key : config.GetKeys(section))
                    {
                        if (LowerAscii(key) != canonicalKey)
                        {
                            continue;
                        }
                        if (section != "Network" || key != canonicalKey)
                        {
                            error = "Security-sensitive server config key must use canonical spelling Network." +
                                    std::string(canonicalKey);
                            return false;
                        }
                        occurrences += config.GetKeyOccurrenceCount(section, key);
                    }
                }
                if (occurrences > 1)
                {
                    error = "Duplicate security-sensitive server config key Network." + std::string(canonicalKey);
                    return false;
                }
            }
            return true;
        }

        // OD-05: stable-v1 ships no remote administration. A config that tries to
        // turn it on fails closed instead of being silently ignored, so an
        // operator never believes an RCON password or admin port is in force.
        bool RejectRemoteAdministrationKeys(const ConfigParser& config, std::string& error)
        {
            constexpr std::array<std::string_view, 3> reservedSections{"rcon", "remoteadmin", "admin"};
            constexpr std::array<std::string_view, 8> reservedKeys{
                "rcon",         "rcon_password",     "rcon_port",      "enable_rcon",
                "remote_admin", "remote_admin_port", "admin_password", "remote_debug_port"};
            constexpr std::string_view unavailable = "remote administration is unavailable in stable-v1 (OD-05): ";
            for (const std::string& section : config.GetSections())
            {
                const std::string loweredSection = LowerAscii(section);
                if (std::ranges::find(reservedSections, std::string_view(loweredSection)) != reservedSections.end())
                {
                    error = std::string(unavailable) + "remove section [" + section + "]";
                    return false;
                }
                for (const std::string& key : config.GetKeys(section))
                {
                    const std::string loweredKey = LowerAscii(key);
                    if (std::ranges::find(reservedKeys, std::string_view(loweredKey)) != reservedKeys.end())
                    {
                        error = std::format("{}remove {}.{}", unavailable, section, key);
                        return false;
                    }
                }
            }
            return true;
        }

        bool ReadStrictNetworkBool(const ConfigParser& config, std::string_view key, bool& value, std::string& error)
        {
            const std::string keyText(key);
            const std::string lowered = LowerAscii(config.GetString("Network", keyText));
            if (lowered == "true" || lowered == "1" || lowered == "yes" || lowered == "on")
            {
                value = true;
                return true;
            }
            if (lowered == "false" || lowered == "0" || lowered == "no" || lowered == "off")
            {
                value = false;
                return true;
            }
            error = "Network." + keyText + " must be an explicit boolean (true/false, yes/no, on/off, or 1/0)";
            return false;
        }

        bool ApplyConfigFile(const std::filesystem::path& path, ServerOptions& options,
                             std::optional<bool>& configuredLanBroadcast, std::string& error)
        {
            ConfigParser config;
            if (!config.Load(path.string()))
            {
                error = "Cannot load server config: " + path.string();
                return false;
            }
            if (!RejectRemoteAdministrationKeys(config, error) || !ValidateUniqueNetworkBoundaryKeys(config, error))
            {
                return false;
            }

            options.server.serverName = config.GetString("Server", "name", options.server.serverName);
            options.server.motd = config.GetString("Server", "motd", options.server.motd);
            int port = options.server.port;
            int maxClients = options.server.maxClients;
            float tickRate = options.server.tickRate;
            if (!Services::ReadConfigNumber(config, "Network", "port", 1, 65535, port) ||
                !Services::ReadConfigNumber(config, "Network", "max_clients", 1,
                                            static_cast<int>(Net::MAX_SERVER_CLIENTS), maxClients) ||
                !Services::ReadConfigNumber(config, "Network", "tick_rate", 1.0f, 1000.0f, tickRate))
            {
                error = "Server config contains an out-of-range port, max_clients, or tick_rate";
                return false;
            }
            options.server.port = static_cast<uint16_t>(port);
            options.server.maxClients = maxClients;
            options.server.tickRate = tickRate;
            if (config.HasKey("Network", "lan_only"))
            {
                if (config.HasKey("Network", "bind_address"))
                {
                    error = "Network.lan_only is legacy and cannot be combined with Network.bind_address; remove "
                            "lan_only";
                    return false;
                }
                bool legacyLanOnly = false;
                if (!ReadStrictNetworkBool(config, "lan_only", legacyLanOnly, error))
                {
                    return false;
                }
                if (!legacyLanOnly)
                {
                    error = "Network.lan_only=false is no longer supported; set Network.bind_address to 'loopback' "
                            "or a concrete RFC1918 interface CIDR such as 192.168.1.20/24";
                    return false;
                }
                options.server.endpointPolicy = Net::NetworkEndpointPolicy::Loopback();
            }
            if (config.HasKey("Network", "bind_address"))
            {
                const std::string requestedAddress = config.GetString("Network", "bind_address");
                const Net::NetworkEndpointPolicy requestedPolicy = Net::ResolveNetworkEndpointPolicy(requestedAddress);
                if (!requestedPolicy.IsValid())
                {
                    error = "Network.bind_address '" + requestedAddress +
                            "' rejected: " + std::string(Net::NetworkEndpointPolicyErrorText(requestedPolicy.Error()));
                    return false;
                }
                options.server.endpointPolicy = requestedPolicy;
            }
            if (config.HasKey("Network", "lan_broadcast"))
            {
                bool requested = false;
                if (!ReadStrictNetworkBool(config, "lan_broadcast", requested, error))
                {
                    return false;
                }
                configuredLanBroadcast = requested;
            }
            options.server.mapRotation = SplitCommaSeparated(config.GetString("Game", "maps", "default"));
            if (!Services::ReadConfigNumber(config, "Game", "score_limit", 0, std::numeric_limits<int>::max(),
                                            options.server.scoreLimit) ||
                !Services::ReadConfigNumber(config, "Game", "time_limit_minutes", 0.0f,
                                            std::numeric_limits<float>::max(), options.server.timeLimitMinutes))
            {
                error = "Invalid Game.score_limit or Game.time_limit_minutes";
                return false;
            }

            const std::string module = config.GetString("Modules", "module");
            const std::string manifest = config.GetString("Modules", "manifest");
            if (!module.empty())
            {
                options.modulePath = module;
            }
            if (!manifest.empty())
            {
                options.manifestPath = manifest;
            }
            if (!options.modulePath.empty() && !options.manifestPath.empty())
            {
                error = "Server config selects both a module and a manifest";
                return false;
            }

            const std::string healthFile = config.GetString("Status", "health_file");
            if (!healthFile.empty())
            {
                options.healthFile = healthFile;
            }
            options.controlEndpoint = config.GetString("GatewayControl", "endpoint");
            const std::string gatewayKey = config.GetString("GatewayControl", "key_file");
            const std::string controlState = config.GetString("GatewayControl", "epoch_state_file");
            if (!gatewayKey.empty())
            {
                options.gatewayKeyFile = gatewayKey;
            }
            if (!controlState.empty())
            {
                options.controlStateFile = controlState;
            }
            int interval = static_cast<int>(options.statusInterval.count());
            if (!Services::ReadConfigNumber(config, "Status", "interval_ms", 100, 3600000, interval))
            {
                error = "Status.interval_ms must be between 100 and 3600000";
                return false;
            }
            options.statusInterval = std::chrono::milliseconds(interval);
            return true;
        }
    } // namespace

    std::string_view ServerHelpText()
    {
        return "SparkServer\n"
               "  --config <server.ini>       Load defaults from an INI file\n"
               "  --module <game-library>     Load one dynamic game module\n"
               "  --manifest <modules.json>   Load a module manifest\n"
               "  --port <1..65535>            Override the game port\n"
               "  --max-clients <1..256>       Override the player limit\n"
               "  --tick-rate <hz>             Override the simulation tick rate\n"
               "  --map <name[,name...]>       Override the map rotation\n"
               "  --name <display-name>        Override the server name\n"
               "  --bind-address <IPv4/CIDR>   Bind loopback or one concrete RFC1918 interface and prefix\n"
               "  --lan-only                   Legacy alias for --bind-address loopback\n"
               "  --lan-broadcast              Enable LAN discovery broadcasts\n"
               "  --no-lan-broadcast           Disable LAN discovery broadcasts\n"
               "  --health-file <path>         Publish a JSON health snapshot\n"
               "  --stop-file <path>           Stop when this sentinel file appears\n"
               "  --control-endpoint <name>    Local gateway area-control endpoint\n"
               "  --gateway-key-file <path>   Owner-only gateway HMAC key\n"
               "  --control-state-file <path> Persist handoff fencing epochs\n"
               "  --status-interval-ms <ms>    Health/status cadence\n"
               "  --run-for-ms <ms>            Bounded run for smoke automation\n"
               "  --version                    Print the build version, commit, and tree state\n"
               "  --help                       Print this help\n";
    }

    ParseResult ParseServerOptions(std::span<const std::string_view> arguments)
    {
        ServerOptions options;
        // Match the documented/config-file default when the CLI launches a
        // module directly without an explicit --map override.
        options.server.mapRotation = {"default"};
        std::filesystem::path configPath;
        std::optional<bool> requestedLanBroadcast;
        std::string lanBroadcastSource;
        for (size_t index = 0; index < arguments.size(); ++index)
        {
            if (arguments[index] == "--config")
            {
                if (++index == arguments.size())
                {
                    return {{}, "--config requires a path"};
                }
                configPath = arguments[index];
            }
        }
        if (!configPath.empty())
        {
            options.configPath = configPath;
            std::string error;
            if (!ApplyConfigFile(configPath, options, requestedLanBroadcast, error))
            {
                return {{}, std::move(error)};
            }
            if (requestedLanBroadcast)
            {
                lanBroadcastSource = "Network.lan_broadcast";
            }
        }

        auto requireValue = [&](size_t& index) -> std::optional<std::string_view>
        {
            if (++index == arguments.size())
            {
                return std::nullopt;
            }
            return arguments[index];
        };

        for (size_t index = 0; index < arguments.size(); ++index)
        {
            const std::string_view argument = arguments[index];
            if (argument == "--help" || argument == "-h")
            {
                options.showHelp = true;
            }
            else if (argument == "--version")
            {
                options.showVersion = true;
            }
            else if (argument == "--config")
            {
                ++index;
            }
            else if (argument == "--module" || argument == "--manifest" || argument == "--health-file" ||
                     argument == "--stop-file" || argument == "--control-endpoint" ||
                     argument == "--gateway-key-file" || argument == "--control-state-file" || argument == "--name" ||
                     argument == "--map" || argument == "--bind-address")
            {
                const auto value = requireValue(index);
                if (!value)
                {
                    return {{}, std::string(argument) + " requires a value"};
                }
                if (argument == "--module")
                {
                    options.modulePath = *value;
                }
                else if (argument == "--manifest")
                {
                    options.manifestPath = *value;
                }
                else if (argument == "--health-file")
                {
                    options.healthFile = *value;
                }
                else if (argument == "--stop-file")
                {
                    options.stopFile = *value;
                }
                else if (argument == "--control-endpoint")
                {
                    options.controlEndpoint = *value;
                }
                else if (argument == "--gateway-key-file")
                {
                    options.gatewayKeyFile = *value;
                }
                else if (argument == "--control-state-file")
                {
                    options.controlStateFile = *value;
                }
                else if (argument == "--name")
                {
                    options.server.serverName = *value;
                }
                else if (argument == "--bind-address")
                {
                    const Net::NetworkEndpointPolicy requestedPolicy = Net::ResolveNetworkEndpointPolicy(*value);
                    if (!requestedPolicy.IsValid())
                    {
                        return {{},
                                "--bind-address '" + std::string(*value) + "' rejected: " +
                                    std::string(Net::NetworkEndpointPolicyErrorText(requestedPolicy.Error()))};
                    }
                    options.server.endpointPolicy = requestedPolicy;
                }
                else
                {
                    options.server.mapRotation = SplitCommaSeparated(*value);
                }
            }
            else if (argument == "--port")
            {
                const auto value = requireValue(index);
                uint16_t parsed = 0;
                if (!value ||
                    !ParseInteger(*value, static_cast<uint16_t>(1), std::numeric_limits<uint16_t>::max(), parsed))
                {
                    return {{}, "--port must be between 1 and 65535"};
                }
                options.server.port = parsed;
            }
            else if (argument == "--max-clients")
            {
                const auto value = requireValue(index);
                int parsed = 0;
                if (!value || !ParseInteger(*value, 1, Net::MAX_SERVER_CLIENTS, parsed))
                {
                    return {{}, "--max-clients must be between 1 and " + std::to_string(Net::MAX_SERVER_CLIENTS)};
                }
                options.server.maxClients = parsed;
            }
            else if (argument == "--tick-rate")
            {
                const auto value = requireValue(index);
                float parsed = 0.0f;
                if (!value || !ParseFloat(*value, 1.0f, 1000.0f, parsed))
                {
                    return {{}, "--tick-rate must be between 1 and 1000"};
                }
                options.server.tickRate = parsed;
            }
            else if (argument == "--status-interval-ms" || argument == "--run-for-ms")
            {
                const auto value = requireValue(index);
                int64_t parsed = 0;
                const int64_t minimum = argument == "--status-interval-ms" ? 100 : 1;
                if (!value || !ParseInteger(*value, minimum, int64_t{3600000}, parsed))
                {
                    return {{}, std::string(argument) + " is out of range"};
                }
                if (argument == "--status-interval-ms")
                {
                    options.statusInterval = std::chrono::milliseconds(parsed);
                }
                else
                {
                    options.runFor = std::chrono::milliseconds(parsed);
                }
            }
            else if (argument == "--lan-only")
            {
                options.server.endpointPolicy = Net::NetworkEndpointPolicy::Loopback();
            }
            else if (argument == "--lan-broadcast" || argument == "--no-lan-broadcast")
            {
                const bool requested = argument == "--lan-broadcast";
                if (requestedLanBroadcast && *requestedLanBroadcast != requested)
                {
                    if (lanBroadcastSource == "Network.lan_broadcast")
                    {
                        return {{}, std::string(argument) + " contradicts Network.lan_broadcast"};
                    }
                    return {{}, "--lan-broadcast and --no-lan-broadcast cannot be combined"};
                }
                requestedLanBroadcast = requested;
                lanBroadcastSource = std::string(argument);
            }
            else
            {
                return {{}, "Unknown argument: " + std::string(argument)};
            }
        }

        // Help and version requests print and exit without hosting a module.
        const bool informationalOnly = options.showHelp || options.showVersion;
        if (!options.modulePath.empty() && !options.manifestPath.empty())
        {
            return {{}, "Select either --module or --manifest, not both"};
        }
        if (!informationalOnly && options.modulePath.empty() && options.manifestPath.empty())
        {
            return {{}, "A dynamic game module is required (--module or --manifest)"};
        }
        if (!informationalOnly && (options.controlEndpoint.empty() != options.gatewayKeyFile.empty()))
        {
            return {{}, "--control-endpoint and --gateway-key-file must be supplied together"};
        }
        options.server.enableLanBroadcast = requestedLanBroadcast.value_or(false);
        // Gateway-owned area servers are always local processes. Freeze that
        // trust boundary into ServerConfig now so later environment mutation,
        // module loading, and startup cannot widen the game listener.
        if (!options.controlEndpoint.empty())
        {
            if (requestedLanBroadcast.value_or(false))
            {
                return {{},
                        "Gateway-managed servers cannot enable LAN broadcast; remove Network.lan_broadcast=true "
                        "or --lan-broadcast"};
            }
            if (options.server.endpointPolicy.IsValid() &&
                options.server.endpointPolicy.PeerScope() == Net::NetworkPeerScope::PrivateLan)
            {
                return {{},
                        "Gateway-managed servers cannot combine local control with an RFC1918 game bind; use "
                        "Network.bind_address=loopback and disable LAN broadcast"};
            }
            options.server.endpointPolicy = Net::NetworkEndpointPolicy::Loopback();
            options.server.enableLanBroadcast = false;
        }
        if (!options.controlEndpoint.empty() && options.controlStateFile.empty())
        {
            options.controlStateFile = "Temp/spark-area-control-epochs.txt";
        }
        if (options.server.mapRotation.empty())
        {
            return {{}, "At least one non-empty map is required"};
        }
        if (!informationalOnly && !options.server.endpointPolicy.IsValid())
        {
            return {{},
                    "Network bind request rejected: " +
                        std::string(Net::NetworkEndpointPolicyErrorText(options.server.endpointPolicy.Error()))};
        }
        return {std::move(options), {}};
    }

    ServerApplication::ServerApplication(ServerOptions options) : m_options(std::move(options)) {}

    ServerApplication::~ServerApplication()
    {
        if (m_started.load(std::memory_order_acquire))
        {
            (void)Stop();
        }
    }

    bool ServerApplication::LoadSelectedModules()
    {
        const bool loaded = !m_options.modulePath.empty()
                                ? m_modules->LoadModule(m_options.modulePath.string())
                                : m_modules->LoadModulesFromManifest(m_options.manifestPath.string());
        if (!loaded)
        {
            const std::string detail = m_modules->GetLastLoadError();
            SetError(detail.empty() ? "Failed to load the selected dynamic game module(s)"
                                    : "Failed to load the selected dynamic game module(s): " + detail);
            return false;
        }
        m_modules->InitializeAll(EngineContext::Get());
        if (m_modules->GetInitializedGameModuleName().empty())
        {
            SetError("The selected module set contains no initialized Game module");
            return false;
        }
        return true;
    }

    void ServerApplication::DestroyModuleRuntime(bool startupRollback)
    {
        if (m_modules)
        {
            if (startupRollback)
            {
                m_modules->RollbackStartup();
            }
            else
            {
                m_modules->ShutdownAllAfterPreflight();
            }
        }

        // Module callbacks and type-erased targets must be destroyed before
        // their defining DLL is unmapped.
        Spark::SimpleConsole::GetInstance().Shutdown();
        Spark::ConsoleProcessManager::GetInstance().Shutdown();
        Spark::Cinematic::SequencerManager::GetInstance().ClearSequences();
        auto& runtime = GetEngineRuntime();
        if (runtime.eventBus)
        {
            runtime.eventBus->ClearAll();
        }

        if (EngineContext* context = EngineContext::Get())
        {
            context->SetWorld(nullptr);
        }
        m_world.reset();
        if (m_modules)
        {
            m_modules->UnloadAll();
        }
        m_modules.reset();
    }

    bool ServerApplication::Start()
    {
        if (m_started.load(std::memory_order_acquire))
        {
            SetError("SparkServer is already running");
            return false;
        }
        // Embedders can supply options directly without going through the CLI.
        if (!IsValidTickRate(m_options.server.tickRate))
        {
            SetError("Server tick rate must be finite and between 1 and 1000 Hz");
            return false;
        }

        // SparkServer does not run the gameplay lifecycle that installs the
        // engine's log sinks, and Logger::Log drops every record while the
        // logger is uninitialized. Without this, DedicatedServer diagnostics
        // and the gateway area-control audit records would never leave the
        // process. Stderr only: stdout carries the health JSON the supervisor
        // reads, and the supervisor owns log capture and retention. A host
        // that already configured the logger (tests, an embedding process)
        // keeps its own sinks.
        auto& logger = Spark::Logger::Get();
        if (!logger.IsInitialized())
        {
            logger.Initialize(false);
            Spark::Logger::SinkSetup sinkSetup;
            sinkSetup.enableFile = false;
            logger.InstallDefaultSinks(sinkSetup);
        }

        auto& runtime = GetEngineRuntime();
        runtime.timer = std::make_unique<Timer>();
        runtime.timer->Start();
        runtime.eventBus = std::make_unique<Spark::EventBus>();
        if (!runtime.InitializeHeadlessRhi())
        {
            SetError("Failed to initialize the headless NullRHI device");
            runtime.eventBus.reset();
            runtime.timer.reset();
            return false;
        }
        EngineContext::SetOwned(
            std::make_unique<EngineContext>(nullptr, nullptr, runtime.timer.get(), runtime.eventBus.get()));
        EngineContext* context = EngineContext::Get();
        if (!context)
        {
            SetError("Failed to create the headless EngineContext");
            runtime.ShutdownHeadlessRhi();
            runtime.eventBus.reset();
            runtime.timer.reset();
            return false;
        }

        auto& network = Net::NetworkManager::GetInstance();
        context->SetNetwork(&network);
        context->SetNetworkService(&network);
        if (!network.Initialize())
        {
            SetError("Failed to initialize the network service before loading game modules");
            runtime.ShutdownHeadlessRhi();
            runtime.eventBus.reset();
            runtime.timer.reset();
            EngineContext::ResetOwned();
            return false;
        }

        runtime.InitializeHeadlessAssetServices(*context);
        m_world = std::make_unique<World>();
        context->SetWorld(m_world.get());
        context->SetSaveSystem(&Spark::SaveSystem::GetInstance());
        context->SetCoroutineScheduler(&Spark::CoroutineScheduler::GetInstance());
        // Subscribe before modules load: a participating module publishes AreaHandoffParticipantChanged on this
        // bus from its Initialize. The EngineContext registry cannot carry it across the module DLL boundary.
        m_handoffDispatcher = std::make_unique<Net::AreaHandoffDispatcher>();
        m_handoffDispatcher->BindParticipantEvents(*runtime.eventBus);
        m_modules = std::make_unique<ModuleManager>();
        if (!LoadSelectedModules())
        {
            DestroyModuleRuntime(true);
            network.Shutdown();
            runtime.ShutdownHeadlessRhi();
            runtime.ShutdownHeadlessAssetServices();
            EngineContext::ResetOwned();
            runtime.eventBus.reset();
            runtime.timer.reset();
            return false;
        }

        m_server = std::make_unique<Net::DedicatedServer>();
        if (!m_server->Start(m_options.server))
        {
            SetError("DedicatedServer failed to bind or initialize networking");
            m_server.reset();
            DestroyModuleRuntime(true);
            network.Shutdown();
            runtime.ShutdownHeadlessRhi();
            runtime.ShutdownHeadlessAssetServices();
            EngineContext::ResetOwned();
            runtime.eventBus.reset();
            runtime.timer.reset();
            return false;
        }

        Spark::FixedTimestepAccumulator::GetInstance().Initialize(1.0f / m_options.server.tickRate);
        if (!m_options.controlEndpoint.empty())
        {
            m_controlService = std::make_unique<Gateway::LocalAreaControlService>(
                m_options.controlEndpoint, m_options.gatewayKeyFile, m_options.controlStateFile);
            m_controlService->SetHandoffDispatcher(m_handoffDispatcher.get());
            if (!m_controlService->Start())
            {
                const std::string detail = m_controlService->GetLastError();
                SetError(detail.empty() ? "Failed to start authenticated gateway area-control service"
                                        : "Failed to start authenticated gateway area-control service: " + detail);
                m_server->Stop();
                m_server.reset();
                DestroyModuleRuntime(true);
                runtime.ShutdownHeadlessRhi();
                Spark::FixedTimestepAccumulator::GetInstance().Shutdown();
                runtime.ShutdownHeadlessAssetServices();
                EngineContext::ResetOwned();
                runtime.eventBus.reset();
                runtime.timer.reset();
                return false;
            }
        }
        m_tickLatency.Reset();
        m_draining.store(false, std::memory_order_release);
        m_started.store(true, std::memory_order_release);
        PublishHealth();
        return true;
    }

    int ServerApplication::Run()
    {
        if (!m_started.load(std::memory_order_acquire))
        {
            return 2;
        }

#ifdef _WIN32
        // A service daemon may have no console to share with its child. This
        // owner-only event provides the same graceful-stop path in that case.
        PSECURITY_DESCRIPTOR descriptor = nullptr;
        if (!::ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;;GA;;;OW)(A;;GA;;;SY)(A;;GA;;;BA)",
                                                                    SDDL_REVISION_1, &descriptor, nullptr))
        {
            SetError("Cannot construct the server stop-event DACL");
            return 2;
        }
        const auto freeDescriptor = Spark::MakeScopeExit([&] { ::LocalFree(descriptor); });
        SECURITY_ATTRIBUTES attributes{sizeof(SECURITY_ATTRIBUTES), descriptor, FALSE};
        const std::wstring eventName = L"Local\\SparkDaemonStop-" + std::to_wstring(::GetCurrentProcessId());
        HANDLE stopEvent = ::CreateEventW(&attributes, TRUE, FALSE, eventName.c_str());
        const DWORD eventError = ::GetLastError();
        const auto closeStopEvent = Spark::MakeScopeExit(
            [&]
            {
                if (stopEvent)
                    ::CloseHandle(stopEvent);
            });
        if (!stopEvent || eventError == ERROR_ALREADY_EXISTS)
        {
            SetError("Cannot create an exclusive server stop event");
            return 2;
        }
#endif

        const auto startedAt = std::chrono::steady_clock::now();
        auto nextStatus = startedAt;
        auto lastTick = startedAt;
        const auto frameBudget = std::chrono::duration<float>(1.0f / m_options.server.tickRate);
        auto& runtime = GetEngineRuntime();
        while (true)
        {
            const auto tickStart = std::chrono::steady_clock::now();
#ifdef _WIN32
            if (::WaitForSingleObject(stopEvent, 0) == WAIT_OBJECT_0)
                RequestStop();
#endif
            if (m_options.externalStopRequested && m_options.externalStopRequested->load(std::memory_order_acquire))
            {
                RequestStop();
            }
            if (!m_options.stopFile.empty())
            {
                std::error_code stopError;
                if (std::filesystem::is_regular_file(m_options.stopFile, stopError))
                {
                    RequestStop();
                }
            }
            if (m_stopRequested.load(std::memory_order_acquire))
            {
                // Publish ready=false before any teardown so a supervisor can
                // drain; the loop keeps ticking while a module vetoes shutdown.
                if (!m_draining.exchange(true, std::memory_order_acq_rel))
                {
                    PublishHealth();
                }
                if (m_modules->CanShutdownAll())
                {
                    break;
                }
            }
            const float deltaTime = std::clamp(std::chrono::duration<float>(tickStart - lastTick).count(), 0.0f, 0.25f);
            lastTick = tickStart;
            if (runtime.headlessRhiBridge)
            {
                runtime.headlessRhiBridge->BeginFrame();
            }
            if (m_handoffDispatcher)
            {
                m_handoffDispatcher->Pump();
            }
            m_modules->UpdateAll(deltaTime);
            auto& fixed = Spark::FixedTimestepAccumulator::GetInstance();
            fixed.Advance(deltaTime);
            for (uint32_t step = fixed.GetFixedStepCount(); step > 0; --step)
            {
                m_modules->FixedUpdateAll(fixed.GetFixedTimestep());
            }
            if (runtime.headlessRhiBridge)
            {
                runtime.headlessRhiBridge->EndFrame();
            }

            // Record gameplay/network tick work before PublishHealth() performs
            // periodic atomic health-file writes and disk syncs.
            const auto tickElapsed = std::chrono::steady_clock::now() - tickStart;
            m_tickLatency.Record(std::chrono::duration_cast<std::chrono::nanoseconds>(tickElapsed));

            if (tickStart >= nextStatus)
            {
                PublishHealth();
                nextStatus = tickStart + m_options.statusInterval;
            }
            if (m_options.runFor && tickStart - startedAt >= *m_options.runFor)
            {
                RequestStop();
            }

            const auto elapsed = std::chrono::steady_clock::now() - tickStart;
            if (elapsed < frameBudget)
            {
                std::this_thread::sleep_for(frameBudget - elapsed);
            }
        }
        return Stop() ? 0 : 3;
    }

    void ServerApplication::RequestStop() noexcept
    {
        m_stopRequested.store(true, std::memory_order_release);
    }

    bool ServerApplication::Stop()
    {
        if (!m_started.load(std::memory_order_acquire))
        {
            return true;
        }
        m_stopping.store(true, std::memory_order_release);
        PublishHealth();
        if (m_modules && !m_modules->CanShutdownAll())
        {
            SetError("A game module vetoed graceful shutdown");
            m_stopping.store(false, std::memory_order_release);
            PublishHealth();
            return false;
        }

        if (m_controlService)
        {
            m_controlService->Stop();
        }
        m_controlService.reset();
        if (m_handoffDispatcher)
        {
            m_handoffDispatcher->Stop();
        }
        m_handoffDispatcher.reset();
        if (m_server)
        {
            m_server->Stop();
        }
        m_server.reset();
        DestroyModuleRuntime(false);
        Spark::FixedTimestepAccumulator::GetInstance().Shutdown();

        auto& runtime = GetEngineRuntime();
        runtime.ShutdownHeadlessRhi();
        runtime.ShutdownHeadlessAssetServices();
        EngineContext::ResetOwned();
        runtime.eventBus.reset();
        runtime.timer.reset();
        m_started.store(false, std::memory_order_release);
        m_draining.store(false, std::memory_order_release);
        m_stopping.store(false, std::memory_order_release);
        // A stop request remains sticky throughout startup and teardown. Clear
        // it only after the lifecycle has fully stopped so a later explicit
        // Start() can begin a fresh lifecycle without losing an in-flight
        // startup request in the current one.
        m_stopRequested.store(false, std::memory_order_release);
        PublishHealth();
        return true;
    }

    ServerHealth ServerApplication::GetHealth() const
    {
        ServerHealth health;
        health.live = m_started.load(std::memory_order_acquire);
        health.draining = m_draining.load(std::memory_order_acquire);
        health.stopping = m_stopping.load(std::memory_order_acquire);
        const std::string initializedGame = m_modules ? m_modules->GetInitializedGameModuleName() : std::string{};
        health.ready = health.live && !health.draining && !health.stopping && m_server && m_server->IsRunning() &&
                       m_modules && !initializedGame.empty() &&
                       (m_options.controlEndpoint.empty() || (m_controlService && m_controlService->IsReady()));
        health.port = m_options.server.port;
        if (m_modules)
        {
            health.loadedModules = m_modules->GetModuleCount();
            health.gameModule = initializedGame;
        }
        if (m_server)
        {
            const Net::ServerStats stats = m_server->GetStats();
            health.players = stats.currentPlayers;
            health.ticks = stats.totalTicksProcessed;
            health.currentMap = stats.currentMap;
            health.netQueues = {stats.netIncomingQueueDepth, stats.netOutgoingQueueDepth, stats.netIncomingQueuePeak,
                                stats.netOutgoingQueuePeak};
        }
        health.build = m_options.build;
        health.tickLatency = m_tickLatency.Summarize();
        health.residentSetBytes = QueryResidentSetBytes();
        std::lock_guard lock(m_errorMutex);
        health.lastError = m_lastError;
        return health;
    }

    std::string ServerApplication::GetHealthJson() const
    {
        return FormatHealthJson(GetHealth());
    }

    void ServerApplication::PublishHealth() const
    {
        const std::string json = GetHealthJson();
        std::cout << json << '\n';
        if (!m_options.healthFile.empty())
        {
            WriteHealthFile(m_options.healthFile, json);
        }
    }

    void ServerApplication::SetError(std::string message)
    {
        std::lock_guard lock(m_errorMutex);
        m_lastError = std::move(message);
    }
} // namespace Spark::Server
