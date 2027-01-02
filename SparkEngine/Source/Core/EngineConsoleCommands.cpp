/**
 * @file EngineConsoleCommands.cpp
 * @brief Engine-wide console command registration
 *
 * Consolidates all non-graphics console commands: modules, save system,
 * physics, audio, and engine architecture queries. Each subsystem has its
 * own static registration function to keep individual functions manageable.
 */

#include "EngineConsoleCommands.h"
#include "SubsystemConsoleCommands.h"
#include "EngineDiagnostics.h"
#include "EngineContext.h"
#include "EngineRuntime.h"
#include <cmath>
#include <limits>
#include "AssetIntegration.h"
#include "ModuleManager.h"
#include "ModuleHotReload.h"
#include "Audio/AudioEngine.h"
#include "Engine/SaveSystem/SaveSystem.h"
#include "Engine/World/TimeOfDaySystem.h"
#include "Engine/Modding/VirtualFileSystem.h"
#include "Engine/OnlineServices/OnlineServices.h"
#include "Physics/PhysicsSystem.h"
#include "Utils/SparkConsole.h"
#include "Utils/MemoryMonitor.h"
#include "EngineSetup.h"
#include "EngineSettings.h"

#include "Utils/LogMacros.h"

#include <filesystem>
#include <cstdlib>
#include <sstream>
#include <string>
#include <system_error>

namespace Spark
{

    // ============================================================================
    // Module commands
    // ============================================================================

    static void RegisterModuleCommands(SimpleConsole& console, ModuleManager* moduleManager)
    {
        SPARK_LOG_DEBUG(Spark::LogCategory::Core, "Registering module console commands");
        console.RegisterCommand(
            "module_info",
            [moduleManager](const std::vector<std::string>&) -> std::string
            {
                // HasModules(), not HasInitializedModules(): an entry whose OnLoad
                // failed is exactly what the operator is trying to inspect, and it
                // still holds a mapped DLL. Report both counts so a ghost entry is
                // visible instead of passing for a usable module.
                if (!moduleManager || !moduleManager->HasModules())
                {
                    return "No modules loaded";
                }
                std::stringstream ss;
                ss << "=== Loaded Modules (" << moduleManager->GetInitializedModuleCount() << " initialized of "
                   << moduleManager->GetModuleCount() << ") ===\n";
                auto* primary = moduleManager->GetPrimaryModule();
                if (primary)
                {
                    auto info = primary->GetModuleInfo();
                    ss << "Primary: " << info.name << " v" << info.version << " (loadOrder=" << info.loadOrder << ")\n";
                }
                else
                {
                    ss << "Primary: none — no module completed OnLoad\n";
                }
                return ss.str();
            },
            "Show loaded module info");

        console.RegisterCommand(
            "module_reload",
            [moduleManager](const std::vector<std::string>& args) -> std::string
            {
                // Reloading a module whose OnLoad failed is precisely what this
                // command is for, so gate on entries rather than on usable
                // instances; ReloadModule reports its own failure.
                if (!moduleManager || !moduleManager->HasModules())
                {
                    return "No modules loaded";
                }
                if (!EngineContext::Get())
                {
                    return "Engine context not available";
                }

                std::string name;
                if (!args.empty())
                {
                    name = args[0];
                }
                else if (auto* primary = moduleManager->GetPrimaryModule())
                {
                    name = primary->GetModuleInfo().name;
                }
                else
                {
                    // Only failed entries remain: reload the first by entry name so a
                    // rebuilt DLL can be picked up without restarting the process.
                    const auto entries = moduleManager->GetModulePathsAndNames();
                    if (entries.empty())
                    {
                        return "No primary module to reload";
                    }
                    name = entries.front().first;
                }

                const char* trace = std::getenv("SPARK_MODULE_RELOAD_TRACE");
                ModuleManager::ReloadDiagnostics diagnostics(true);
                if (moduleManager->ReloadModule(name, EngineContext::Get(),
                                                trace && std::string_view(trace) == "1" ? &diagnostics : nullptr))
                {
                    return "Module '" + name + "' reloaded successfully";
                }
                return "Failed to reload module '" + name + "'";
            },
            "Hot-reload a module (usage: module_reload [name])", "Modules", "", CommandPermission::Admin);
    }

    // ============================================================================
    // SaveSystem commands
    // ============================================================================

    static void RegisterSaveCommands(SimpleConsole& console)
    {
        console.RegisterCommand(
            "save_list",
            [](const std::vector<std::string>&) -> std::string
            {
                try
                {
                    return SaveSystem::GetInstance().Console_ListSaves();
                }
                catch (...)
                {
                    return "SaveSystem not available";
                }
            },
            "List all save slots", "Save");

        console.RegisterCommand(
            "save_info",
            [](const std::vector<std::string>& args) -> std::string
            {
                if (args.empty())
                {
                    return "Usage: save_info <slot_name>";
                }
                try
                {
                    return SaveSystem::GetInstance().Console_GetSaveInfo(args[0]);
                }
                catch (...)
                {
                    return "SaveSystem not available";
                }
            },
            "Show details for a save slot", "Save");
    }

    // ============================================================================
    // PhysicsSystem commands
    // ============================================================================

    static void RegisterPhysicsCommands(SimpleConsole& console)
    {
        SPARK_LOG_DEBUG(Spark::LogCategory::Core, "Registering physics console commands");
        console.RegisterCommand(
            "physics_metrics",
            [](const std::vector<std::string>&) -> std::string
            {
                if (!EngineContext::Get())
                {
                    return "Engine context not available";
                }
                auto* physics = EngineContext::Get()->GetPhysics();
                if (!physics)
                {
                    return "Physics system not available";
                }
                auto m = physics->Console_GetMetrics();
                std::stringstream ss;
                ss << "=== Physics Metrics ===\n"
                   << "Active Bodies: " << m.activeRigidBodies << "/" << m.totalRigidBodies << "\n"
                   << "Constraints: " << m.activeConstraints << "\n"
                   << "Collision Pairs: " << m.collisionPairs << "\n"
                   << "Sim Time: " << m.simulationTime << "ms\n"
                   << "Substeps: " << m.substeps << "\n";
                return ss.str();
            },
            "Display physics performance metrics", "Physics");

        console.RegisterCommand(
            "physics_list",
            [](const std::vector<std::string>&) -> std::string
            {
                if (!EngineContext::Get())
                {
                    return "Engine context not available";
                }
                auto* physics = EngineContext::Get()->GetPhysics();
                if (!physics)
                {
                    return "Physics system not available";
                }
                return physics->Console_ListBodies();
            },
            "List all physics bodies", "Physics");

        console.RegisterCommand(
            "physics_body_info",
            [](const std::vector<std::string>& args) -> std::string
            {
                if (args.empty())
                {
                    return "Usage: physics_body_info <name>";
                }
                if (!EngineContext::Get())
                {
                    return "Engine context not available";
                }
                auto* physics = EngineContext::Get()->GetPhysics();
                if (!physics)
                {
                    return "Physics system not available";
                }
                return physics->Console_GetBodyInfo(args[0]);
            },
            "Get detailed info about a physics body", "Physics");

        console.RegisterCommand(
            "physics_gravity",
            [](const std::vector<std::string>& args) -> std::string
            {
                if (args.size() < 3)
                {
                    return "Usage: physics_gravity <x> <y> <z>";
                }
                if (!EngineContext::Get())
                {
                    return "Engine context not available";
                }
                auto* physics = EngineContext::Get()->GetPhysics();
                if (!physics)
                {
                    return "Physics system not available";
                }
                try
                {
                    float x = std::stof(args[0]), y = std::stof(args[1]), z = std::stof(args[2]);
                    physics->Console_SetGravity(x, y, z);
                    return "Gravity set to (" + args[0] + ", " + args[1] + ", " + args[2] + ")";
                }
                catch (const std::exception&)
                {
                    return "Invalid number format. Usage: physics_gravity <x> <y> <z>";
                }
            },
            "Set world gravity vector", "Physics");

        console.RegisterCommand(
            "physics_create",
            [](const std::vector<std::string>& args) -> std::string
            {
                if (args.size() < 5)
                {
                    return "Usage: physics_create <name> <type> <x> <y> <z>";
                }
                if (!EngineContext::Get())
                {
                    return "Engine context not available";
                }
                auto* physics = EngineContext::Get()->GetPhysics();
                if (!physics)
                {
                    return "Physics system not available";
                }
                try
                {
                    float x = std::stof(args[2]), y = std::stof(args[3]), z = std::stof(args[4]);
                    bool ok = physics->Console_CreateBody(args[0], args[1], x, y, z);
                    return ok ? "Body '" + args[0] + "' created" : "Failed to create body (invalid type?)";
                }
                catch (const std::exception&)
                {
                    return std::string("Invalid numeric argument");
                }
            },
            "Create a physics body (type: static/kinematic/dynamic)", "Physics");

        console.RegisterCommand(
            "physics_remove",
            [](const std::vector<std::string>& args) -> std::string
            {
                if (args.empty())
                {
                    return "Usage: physics_remove <name>";
                }
                if (!EngineContext::Get())
                {
                    return "Engine context not available";
                }
                auto* physics = EngineContext::Get()->GetPhysics();
                if (!physics)
                {
                    return "Physics system not available";
                }
                bool ok = physics->Console_RemoveBody(args[0]);
                return ok ? "Body '" + args[0] + "' removed" : "Body not found";
            },
            "Remove a physics body", "Physics");

        console.RegisterCommand(
            "physics_set",
            [](const std::vector<std::string>& args) -> std::string
            {
                if (args.size() < 3)
                {
                    return "Usage: physics_set <name> <property> <value>";
                }
                if (!EngineContext::Get())
                {
                    return "Engine context not available";
                }
                auto* physics = EngineContext::Get()->GetPhysics();
                if (!physics)
                {
                    return "Physics system not available";
                }
                try
                {
                    physics->Console_SetBodyProperty(args[0], args[1], std::stof(args[2]));
                    return args[1] + " set to " + args[2] + " on '" + args[0] + "'";
                }
                catch (const std::exception&)
                {
                    return std::string("Invalid numeric argument");
                }
            },
            "Set body property (mass/friction/restitution/linearDamping/angularDamping)", "Physics");

        console.RegisterCommand(
            "physics_force",
            [](const std::vector<std::string>& args) -> std::string
            {
                if (args.size() < 4)
                {
                    return "Usage: physics_force <name> <x> <y> <z>";
                }
                if (!EngineContext::Get())
                {
                    return "Engine context not available";
                }
                auto* physics = EngineContext::Get()->GetPhysics();
                if (!physics)
                {
                    return "Physics system not available";
                }
                try
                {
                    physics->Console_ApplyForce(args[0], std::stof(args[1]), std::stof(args[2]), std::stof(args[3]));
                    return "Force applied to '" + args[0] + "'";
                }
                catch (const std::exception&)
                {
                    return std::string("Invalid numeric argument");
                }
            },
            "Apply force to a physics body", "Physics");

        console.RegisterCommand(
            "physics_impulse",
            [](const std::vector<std::string>& args) -> std::string
            {
                if (args.size() < 4)
                {
                    return "Usage: physics_impulse <name> <x> <y> <z>";
                }
                if (!EngineContext::Get())
                {
                    return "Engine context not available";
                }
                auto* physics = EngineContext::Get()->GetPhysics();
                if (!physics)
                {
                    return "Physics system not available";
                }
                try
                {
                    physics->Console_ApplyImpulse(args[0], std::stof(args[1]), std::stof(args[2]), std::stof(args[3]));
                    return "Impulse applied to '" + args[0] + "'";
                }
                catch (const std::exception&)
                {
                    return std::string("Invalid numeric argument");
                }
            },
            "Apply impulse to a physics body", "Physics");

        console.RegisterCommand(
            "physics_debug",
            [](const std::vector<std::string>& args) -> std::string
            {
                if (args.empty())
                {
                    return "Usage: physics_debug <on|off>";
                }
                if (!EngineContext::Get())
                {
                    return "Engine context not available";
                }
                auto* physics = EngineContext::Get()->GetPhysics();
                if (!physics)
                {
                    return "Physics system not available";
                }
                bool enable = (args[0] == "on" || args[0] == "true" || args[0] == "1");
                physics->Console_EnableDebugDraw(enable);
                return enable ? "Physics debug draw enabled" : "Physics debug draw disabled";
            },
            "Toggle physics debug overlay", "Physics");

        console.RegisterCommand(
            "physics_pause",
            [](const std::vector<std::string>& args) -> std::string
            {
                if (args.empty())
                {
                    return "Usage: physics_pause <on|off>";
                }
                if (!EngineContext::Get())
                {
                    return "Engine context not available";
                }
                auto* physics = EngineContext::Get()->GetPhysics();
                if (!physics)
                {
                    return "Physics system not available";
                }
                bool pause = (args[0] == "on" || args[0] == "true" || args[0] == "1");
                physics->Console_PausePhysics(pause);
                return pause ? "Physics simulation paused" : "Physics simulation resumed";
            },
            "Pause/resume physics simulation", "Physics");

        console.RegisterCommand(
            "physics_timestep",
            [](const std::vector<std::string>& args) -> std::string
            {
                if (args.empty())
                {
                    return "Usage: physics_timestep <seconds>";
                }
                if (!EngineContext::Get())
                {
                    return "Engine context not available";
                }
                auto* physics = EngineContext::Get()->GetPhysics();
                if (!physics)
                {
                    return "Physics system not available";
                }
                try
                {
                    float ts = std::stof(args[0]);
                    if (!std::isfinite(ts) || ts <= 0.0f)
                    {
                        return "Physics timestep must be positive and finite";
                    }
                    physics->Console_SetTimeStep(ts);
                    return "Physics timestep set to " + args[0] + "s";
                }
                catch (const std::exception&)
                {
                    return std::string("Invalid numeric argument");
                }
            },
            "Set physics fixed timestep", "Physics", "", CommandPermission::Developer);

        console.RegisterCommand(
            "physics_raycast",
            [](const std::vector<std::string>& args) -> std::string
            {
                if (args.size() < 7)
                {
                    return "Usage: physics_raycast <ox> <oy> <oz> <dx> <dy> <dz> <maxDist>";
                }
                if (!EngineContext::Get())
                {
                    return "Engine context not available";
                }
                auto* physics = EngineContext::Get()->GetPhysics();
                if (!physics)
                {
                    return "Physics system not available";
                }
                try
                {
                    return physics->Console_Raycast(std::stof(args[0]), std::stof(args[1]), std::stof(args[2]),
                                                    std::stof(args[3]), std::stof(args[4]), std::stof(args[5]),
                                                    std::stof(args[6]));
                }
                catch (const std::exception&)
                {
                    return std::string("Invalid numeric argument");
                }
            },
            "Perform a physics raycast", "Physics");

        console.RegisterCommand(
            "physics_reset",
            [](const std::vector<std::string>&) -> std::string
            {
                if (!EngineContext::Get())
                {
                    return "Engine context not available";
                }
                auto* physics = EngineContext::Get()->GetPhysics();
                if (!physics)
                {
                    return "Physics system not available";
                }
                physics->Console_Reset();
                return "Physics world reset";
            },
            "Reset physics world to initial state", "Physics", "", CommandPermission::Admin);
    }

    // ============================================================================
    // AudioEngine commands
    // ============================================================================

    static void RegisterAudioCommands(SimpleConsole& console, AudioEngine* audioEngine)
    {
        SPARK_LOG_DEBUG(Spark::LogCategory::Core, "Registering audio console commands");
        console.RegisterCommand(
            "audio_master_volume",
            [audioEngine](const std::vector<std::string>& args) -> std::string
            {
                if (args.empty())
                {
                    return "Usage: audio_master_volume <0.0-1.0>";
                }
                if (!audioEngine)
                {
                    return "Audio engine not available";
                }
                try
                {
                    audioEngine->Console_SetMasterVolume(std::stof(args[0]));
                    return "Master volume set to " + args[0];
                }
                catch (const std::exception&)
                {
                    return "Invalid number format. Usage: audio_master_volume <0.0-1.0>";
                }
            },
            "Set master audio volume", "Audio");

        console.RegisterCommand(
            "audio_sfx_volume",
            [audioEngine](const std::vector<std::string>& args) -> std::string
            {
                if (args.empty())
                {
                    return "Usage: audio_sfx_volume <0.0-1.0>";
                }
                if (!audioEngine)
                {
                    return "Audio engine not available";
                }
                try
                {
                    audioEngine->Console_SetSFXVolume(std::stof(args[0]));
                    return "SFX volume set to " + args[0];
                }
                catch (const std::exception&)
                {
                    return std::string("Invalid number format");
                }
            },
            "Set SFX volume", "Audio");

        console.RegisterCommand(
            "audio_music_volume",
            [audioEngine](const std::vector<std::string>& args) -> std::string
            {
                if (args.empty())
                {
                    return "Usage: audio_music_volume <0.0-1.0>";
                }
                if (!audioEngine)
                {
                    return "Audio engine not available";
                }
                try
                {
                    audioEngine->Console_SetMusicVolume(std::stof(args[0]));
                    return "Music volume set to " + args[0];
                }
                catch (const std::exception&)
                {
                    return std::string("Invalid number format");
                }
            },
            "Set music volume", "Audio");

        console.RegisterCommand(
            "audio_3d",
            [audioEngine](const std::vector<std::string>& args) -> std::string
            {
                if (args.empty())
                {
                    return "Usage: audio_3d <on|off>";
                }
                if (!audioEngine)
                {
                    return "Audio engine not available";
                }
                bool enable = (args[0] == "on" || args[0] == "true" || args[0] == "1");
                audioEngine->Console_Set3DAudio(enable);
                return enable ? "3D audio enabled" : "3D audio disabled";
            },
            "Toggle 3D spatial audio", "Audio");

        console.RegisterCommand(
            "audio_play_test",
            [audioEngine](const std::vector<std::string>& args) -> std::string
            {
                if (args.empty())
                {
                    return "Usage: audio_play_test <sound_name> [3d]";
                }
                if (!audioEngine)
                {
                    return "Audio engine not available";
                }
                bool is3D = (args.size() > 1 && (args[1] == "3d" || args[1] == "true"));
                uint32_t id = audioEngine->Console_PlayTestSound(args[0], is3D);
                return id > 0 ? "Playing sound (ID: " + std::to_string(id) + ")" : "Failed to play sound";
            },
            "Play a test sound", "Audio");

        console.RegisterCommand(
            "audio_stop",
            [audioEngine](const std::vector<std::string>& args) -> std::string
            {
                if (args.empty())
                {
                    return "Usage: audio_stop <source_id>";
                }
                if (!audioEngine)
                {
                    return "Audio engine not available";
                }
                try
                {
                    audioEngine->Console_StopSound(static_cast<uint32_t>(std::stoul(args[0])));
                    return std::string("Sound stopped");
                }
                catch (const std::exception&)
                {
                    return std::string("Invalid source ID");
                }
            },
            "Stop a playing sound by ID", "Audio");

        console.RegisterCommand(
            "audio_stop_all",
            [audioEngine](const std::vector<std::string>&) -> std::string
            {
                if (!audioEngine)
                {
                    return "Audio engine not available";
                }
                audioEngine->Console_StopAllSounds();
                return "All sounds stopped";
            },
            "Stop all playing sounds", "Audio");

        console.RegisterCommand(
            "audio_list",
            [audioEngine](const std::vector<std::string>&) -> std::string
            {
                if (!audioEngine)
                {
                    return "Audio engine not available";
                }
                return audioEngine->Console_ListSounds();
            },
            "List all loaded sounds", "Audio");

        console.RegisterCommand(
            "audio_metrics",
            [audioEngine](const std::vector<std::string>&) -> std::string
            {
                if (!audioEngine)
                {
                    return "Audio engine not available";
                }
                auto m = audioEngine->Console_GetMetrics();
                std::stringstream ss;
                ss << "=== Audio Metrics ===\n"
                   << "Active Sources: " << m.activeSources << "/" << m.totalSources << "\n"
                   << "Loaded Sounds: " << m.loadedSounds << "\n"
                   << "Memory: " << (m.memoryUsage / 1024) << " KB\n";
                return ss.str();
            },
            "Display audio performance metrics", "Audio");

        console.RegisterCommand(
            "audio_reset",
            [audioEngine](const std::vector<std::string>&) -> std::string
            {
                if (!audioEngine)
                {
                    return "Audio engine not available";
                }
                audioEngine->Console_ResetToDefaults();
                return "Audio settings reset to defaults";
            },
            "Reset audio settings to defaults", "Audio");

        console.RegisterCommand(
            "audio_listener_pos",
            [audioEngine](const std::vector<std::string>& args) -> std::string
            {
                if (args.size() < 3)
                {
                    return "Usage: audio_listener_pos <x> <y> <z>";
                }
                if (!audioEngine)
                {
                    return "Audio engine not available";
                }
                try
                {
                    audioEngine->Console_SetListenerPosition(std::stof(args[0]), std::stof(args[1]),
                                                             std::stof(args[2]));
                    return std::string("Listener position set");
                }
                catch (const std::exception&)
                {
                    return std::string("Invalid numeric argument");
                }
            },
            "Set 3D audio listener position", "Audio");

        console.RegisterCommand(
            "audio_doppler",
            [audioEngine](const std::vector<std::string>& args) -> std::string
            {
                if (args.empty())
                {
                    return "Usage: audio_doppler <scale>";
                }
                if (!audioEngine)
                {
                    return "Audio engine not available";
                }
                try
                {
                    audioEngine->Console_SetDopplerScale(std::stof(args[0]));
                    return "Doppler scale set to " + args[0];
                }
                catch (const std::exception&)
                {
                    return std::string("Invalid numeric argument");
                }
            },
            "Set Doppler effect scale", "Audio");

        console.RegisterCommand(
            "audio_source_info",
            [audioEngine](const std::vector<std::string>& args) -> std::string
            {
                if (args.empty())
                {
                    return "Usage: audio_source_info <source_id>";
                }
                if (!audioEngine)
                {
                    return "Audio engine not available";
                }
                try
                {
                    return audioEngine->Console_GetSourceInfo(static_cast<uint32_t>(std::stoul(args[0])));
                }
                catch (const std::exception&)
                {
                    return std::string("Invalid source ID");
                }
            },
            "Get info about an audio source", "Audio");
    }

    // ============================================================================
    // Architecture / engine subsystem commands
    // ============================================================================

    static void RegisterArchitectureCommands(SimpleConsole& console)
    {
        console.RegisterCommand(
            "engine_subsystems",
            [](const std::vector<std::string>&) -> std::string
            {
                auto* ctx = EngineContext::Get();
                if (!ctx)
                {
                    return "Engine context not available";
                }
                std::stringstream ss;
                ss << "=== Engine Subsystems ===\n"
                   << "  Graphics:   " << (ctx->GetGraphics() ? "YES" : "NO") << "\n"
                   << "  Input:      " << (ctx->GetInput() ? "YES" : "NO") << "\n"
                   << "  Timer:      " << (ctx->GetTimer() ? "YES" : "NO") << "\n"
                   << "  EventBus:   " << (ctx->GetEventBus() ? "YES" : "NO") << "\n"
                   << "  Audio:      " << (ctx->GetAudio() ? "YES" : "NO") << "\n"
                   << "  Physics:    " << (ctx->GetPhysics() ? "YES" : "NO") << "\n"
                   << "  Animation:  " << (ctx->GetAnimation() ? "YES" : "NO") << "\n"
                   << "  AI:         " << (ctx->GetAI() ? "YES" : "NO") << "\n"
                   << "  Network:    " << (ctx->GetNetwork() ? "YES" : "NO") << "\n"
                   << "  SaveSystem: " << (ctx->GetSaveSystem() ? "YES" : "NO") << "\n"
                   << "  Scene:      " << (ctx->GetSceneManager() ? "YES" : "NO") << "\n"
                   << "  Scripting:  " << (ctx->GetScriptEngine() ? "YES" : "NO") << "\n"
                   << "  Coroutines: " << (ctx->GetCoroutineScheduler() ? "YES" : "NO") << "\n"
                   << "  Headless:   " << (ctx->IsHeadless() ? "YES" : "NO") << "\n";
                auto* assetReg = ctx->GetSystem<AssetRegistry>();
                ss << "  AssetReg:   " << (assetReg ? "YES" : "NO");
                if (assetReg)
                {
                    ss << " (" << assetReg->GetAssetCount() << " assets)";
                }
                ss << "\n";
                auto& js = JobSystem::Get();
                ss << "  JobSystem:  " << (js.IsInitialized() ? "YES" : "NO");
                if (js.IsInitialized())
                {
                    ss << " (" << js.GetWorkerCount() << " workers)";
                }
                ss << "\n";
                return ss.str();
            },
            "Show status of all registered engine subsystems", "Engine");

        console.RegisterCommand(
            "asset_list",
            [](const std::vector<std::string>&) -> std::string
            {
                auto* ctx = EngineContext::Get();
                if (!ctx)
                {
                    return "Engine context not available";
                }
                auto* reg = ctx->GetSystem<AssetRegistry>();
                if (!reg)
                {
                    return "Asset registry not available";
                }
                return reg->Console_ListAssets();
            },
            "List all registered assets in the asset registry", "Engine");
    }

    // ============================================================================
    // Module hot-reload commands
    // ============================================================================

    static void RegisterHotReloadCommands(SimpleConsole& console, ModuleHotReloadManager* hotReload)
    {
        console.RegisterCommand(
            "module.hotreload.enable",
            [hotReload](const std::vector<std::string>&) -> std::string
            {
                if (!hotReload)
                {
                    return "Module hot-reload not available";
                }
                hotReload->SetEnabled(true);
                return "Module hot-reload enabled";
            },
            "Enable automatic module hot-reload", "Modules");

        console.RegisterCommand(
            "module.hotreload.disable",
            [hotReload](const std::vector<std::string>&) -> std::string
            {
                if (!hotReload)
                {
                    return "Module hot-reload not available";
                }
                hotReload->SetEnabled(false);
                return "Module hot-reload disabled";
            },
            "Disable automatic module hot-reload", "Modules");

        console.RegisterCommand(
            "module.reload",
            [hotReload](const std::vector<std::string>& args) -> std::string
            {
                if (!hotReload)
                {
                    return "Module hot-reload not available";
                }
                if (args.empty())
                {
                    return "Usage: module.reload <module_name>";
                }
                bool ok = hotReload->ForceReload(args[0]);
                return ok ? "Module '" + args[0] + "' reloaded" : "Failed to reload '" + args[0] + "'";
            },
            "Force reload a specific module (usage: module.reload <name>)", "Modules", "", CommandPermission::Admin);

        console.RegisterCommand(
            "module.hotreload.status",
            [hotReload](const std::vector<std::string>&) -> std::string
            {
                if (!hotReload)
                {
                    return "Module hot-reload not available";
                }
                return hotReload->GetStatus();
            },
            "Show module hot-reload status and watched modules", "Modules");
    }

    // ============================================================================
    // Time-of-day commands
    // ============================================================================

    static void RegisterTimeOfDayCommands(SimpleConsole& console)
    {
        console.RegisterCommand(
            "time_set",
            [](const std::vector<std::string>& args) -> std::string
            {
                if (args.empty())
                {
                    return "Usage: time_set <hour>  (0-24, e.g. 14.5 = 2:30 PM)";
                }
                try
                {
                    float hour = std::stof(args[0]);
                    auto& tod = TimeOfDaySystem::GetInstance();
                    tod.SetTimeOfDay(hour);
                    return "Time set to " + tod.GetTimeString() + " (" + args[0] + "h)";
                }
                catch (const std::exception&)
                {
                    return "Invalid number. Usage: time_set <hour>";
                }
            },
            "Set time of day (0=midnight, 12=noon, 18=sunset)", "World");

        console.RegisterCommand(
            "time_speed",
            [](const std::vector<std::string>& args) -> std::string
            {
                if (args.empty())
                {
                    return "Usage: time_speed <multiplier>  (60=1min/sec, 0=paused)";
                }
                try
                {
                    float scale = std::stof(args[0]);
                    TimeOfDaySystem::GetInstance().SetTimeScale(scale);
                    return "Time scale set to " + args[0] + "x";
                }
                catch (const std::exception&)
                {
                    return "Invalid number. Usage: time_speed <multiplier>";
                }
            },
            "Set time progression speed (game seconds per real second)", "World");

        console.RegisterCommand(
            "time_info",
            [](const std::vector<std::string>&) -> std::string
            {
                auto& tod = TimeOfDaySystem::GetInstance();
                std::stringstream ss;
                ss << "=== Time of Day ===\n"
                   << "  Time:      " << tod.GetTimeString() << " (" << tod.GetTimeOfDay() << "h)\n"
                   << "  Day:       " << tod.GetDayCount() << "\n"
                   << "  Scale:     " << tod.GetTimeScale() << "x\n"
                   << "  Paused:    " << (tod.IsPaused() ? "YES" : "NO") << "\n"
                   << "  IsNight:   " << (tod.IsNight() ? "YES" : "NO") << "\n"
                   << "  Sun Y:     " << tod.GetSunDirection().y << "\n"
                   << "  Intensity: " << tod.GetSunIntensity() << "\n";
                return ss.str();
            },
            "Show current time-of-day state", "World");

        console.RegisterCommand(
            "time_pause",
            [](const std::vector<std::string>& args) -> std::string
            {
                if (args.empty())
                {
                    return "Usage: time_pause <on|off>";
                }
                bool pause = (args[0] == "on" || args[0] == "true" || args[0] == "1");
                TimeOfDaySystem::GetInstance().SetPaused(pause);
                return pause ? "Time paused" : "Time resumed";
            },
            "Pause or resume time progression", "World");
    }

    // ============================================================================
    // Memory monitor commands
    // ============================================================================

    static void RegisterMemoryMonitorCommands(SimpleConsole& console)
    {
        console.RegisterCommand(
            "memory_status", [](const std::vector<std::string>&) -> std::string
            { return MemoryMonitor::GetInstance().GetStatusReport(); },
            "Show memory monitor health status and statistics", "Memory");

        console.RegisterCommand(
            "memory_snapshot",
            [](const std::vector<std::string>&) -> std::string
            {
                auto snap = MemoryMonitor::GetInstance().TakeSnapshot();
                std::ostringstream ss;
                ss << "Snapshot taken: " << snap.totalBytes / 1024 << " KB, " << snap.activeAllocations
                   << " allocations, " << snap.categories.size() << " categories";
                return ss.str();
            },
            "Take a memory snapshot for later comparison", "Memory");

        console.RegisterCommand(
            "memory_compare",
            [](const std::vector<std::string>&) -> std::string
            {
                auto& monitor = MemoryMonitor::GetInstance();
                auto before = monitor.TakeSnapshot();
                // Compare against the initial snapshot stored at init time
                // In practice, user takes a snapshot, does something, then compares
                return "Use memory_snapshot first, then memory_compare shows changes since engine start.\n"
                       "Current state:\n" +
                       monitor.GetStatusReport();
            },
            "Compare current memory state against baseline", "Memory");

        console.RegisterCommand(
            "memory_anomalies",
            [](const std::vector<std::string>&) -> std::string
            {
                auto anomalies = MemoryMonitor::GetInstance().GetRecentAnomalies();
                if (anomalies.empty())
                {
                    return "No anomalies recorded.";
                }

                std::ostringstream ss;
                ss << "Recent anomalies (" << anomalies.size() << "):\n";
                auto now = std::chrono::steady_clock::now();
                for (size_t i = 0; i < anomalies.size() && i < 20; i++)
                {
                    auto age = std::chrono::duration_cast<std::chrono::seconds>(now - anomalies[i].timestamp).count();
                    ss << "  [" << age << "s ago] " << anomalies[i].description << "\n";
                }
                return ss.str();
            },
            "List recent memory anomaly events", "Memory");

        console.RegisterCommand(
            "memory_budget",
            [](const std::vector<std::string>& args) -> std::string
            {
                if (args.empty())
                {
                    const auto& mem = EngineSettings::GetInstance().Memory();
                    std::ostringstream ss;
                    ss << "Memory Budgets:\n"
                       << "  Texture Streaming: " << mem.textureStreamingBudgetMB << " MB\n"
                       << "  Mesh Streaming: " << mem.meshStreamingBudgetMB << " MB\n"
                       << "  Audio Streaming: " << mem.audioStreamingBudgetMB << " MB\n"
                       << "  Shader Cache: " << mem.shaderCacheSizeMB << " MB\n"
                       << "  GC Interval: " << mem.gcInterval << " s\n"
                       << "  GC Aggressiveness: " << mem.gcAggressiveness << "\n";
                    return ss.str();
                }
                if (args.size() != 2)
                {
                    return "Usage: memory_budget <category> <MB>  (0 to remove)";
                }

                const std::string& category = args[0];
                if (args[1].empty() || args[1].front() == '-' ||
                    args[1].find_first_not_of("0123456789") != std::string::npos)
                {
                    return "Invalid MB value";
                }
                unsigned long long mb = 0;
                try
                {
                    mb = std::stoull(args[1]);
                }
                catch (...)
                {
                    return "Invalid MB value";
                }
                if (mb > std::numeric_limits<size_t>::max() / (1024ULL * 1024ULL))
                {
                    return "MB value exceeds addressable budget";
                }

                MemoryMonitor::GetInstance().SetCategoryBudget(category, static_cast<size_t>(mb * 1024ULL * 1024ULL));
                if (mb == 0)
                {
                    return "Budget removed for " + category;
                }
                return "Budget set: " + category + " = " + args[1] + " MB";
            },
            "Set memory budget for a category (MB)", "Memory", "", CommandPermission::Admin);

        console.RegisterCommand(
            "memory_monitor",
            [](const std::vector<std::string>& args) -> std::string
            {
                if (args.empty())
                {
                    return "Usage: memory_monitor <on|off>";
                }
                bool enable = (args[0] == "on" || args[0] == "true" || args[0] == "1");
                MemoryMonitor::GetInstance().SetEnabled(enable);
                return enable ? "Memory monitor enabled" : "Memory monitor disabled";
            },
            "Enable or disable the memory monitor", "Memory");
    }

    // ============================================================================
    // Pak / VFS commands
    // ============================================================================

    static void RegisterPakCommands(SimpleConsole& console)
    {
        console.RegisterCommand(
            "pak_status", [](const std::vector<std::string>&) -> std::string
            { return VirtualFileSystem::GetInstance().Console_GetStatus(); },
            "Show VFS mount points and SparkPak archives", "Assets");

        console.RegisterCommand(
            "pak_list",
            [](const std::vector<std::string>& args) -> std::string
            {
                auto& vfs = VirtualFileSystem::GetInstance();
                std::string dir = args.empty() ? "" : args[0];
                std::string ext = args.size() > 1 ? args[1] : "";
                auto files = vfs.ListFiles(dir, ext);
                std::stringstream ss;
                ss << files.size() << " file(s)";
                if (!dir.empty())
                {
                    ss << " in '" << dir << "'";
                }
                ss << ":\n";
                for (const auto& f : files)
                {
                    ss << "  " << f << "\n";
                }
                return ss.str();
            },
            "List files in VFS [directory] [.ext]", "Assets");
    }

    // ============================================================================
    // Log file
    // ============================================================================

    static void RegisterLogCommands(SimpleConsole& console)
    {
        console.RegisterCommand(
            "log_path",
            [](const std::vector<std::string>&) -> std::string
            {
                // The path InstallEngineLogSinksImpl opened. An operator (and the
                // crash/bug-report flow that asks them for it) otherwise has to
                // guess which per-user directory the run wrote to, and an empty
                // path is the only visible symptom of file logging having failed.
                const auto& runtime = GetEngineRuntime();
                if (!runtime.logSinksInstalled || runtime.engineLogPath.empty())
                {
                    return "Engine file logging is unavailable: no log file could be opened this run";
                }

                std::error_code error;
                const auto size = std::filesystem::file_size(runtime.engineLogPath, error);
                std::stringstream ss;
                ss << runtime.engineLogPath;
                if (!error)
                {
                    ss << " (" << size << " bytes)";
                }
                return ss.str();
            },
            "Show the engine log file this run is writing to", "Core");
    }

    // ============================================================================
    // Online services commands
    // ============================================================================

    static void RegisterOnlineServicesCommands(SimpleConsole& console)
    {
        // The runtime view of the GuardedOnlinePlatform health: without it an open circuit or a
        // budget overrun is only visible as a log line (docs/specs/online-services.md 5.1).
        console.RegisterCommand(
            "online_status", [](const std::vector<std::string>&) -> std::string
            { return OnlineServices::OnlineServiceManager::GetInstance().Console_GetStatus(); },
            "Show the online adapter, per-capability health, circuit state and call budget", "Network");
    }

    // ============================================================================
    // Public API — delegates to per-subsystem registrations
    // ============================================================================

    void RegisterEngineConsoleCommands(ModuleManager* moduleManager, AudioEngine* audioEngine,
                                       ModuleHotReloadManager* hotReload)
    {
        SPARK_LOG_INFO(Spark::LogCategory::Core, "Registering engine console commands");
        auto& console = SimpleConsole::GetInstance();

        RegisterModuleCommands(console, moduleManager);
        RegisterSaveCommands(console);
        RegisterPhysicsCommands(console);
        RegisterAudioCommands(console, audioEngine);
        RegisterArchitectureCommands(console);
        RegisterHotReloadCommands(console, hotReload);
        RegisterTimeOfDayCommands(console);
        RegisterPakCommands(console);
        RegisterOnlineServicesCommands(console);
        RegisterLogCommands(console);
        RegisterDiagnosticCommands(console);
        RegisterSubsystemConsoleCommands();
        // The subsystem also registers a read-only memory_budget. Install the
        // combined command last so arguments reach the checked Admin setter.
        RegisterMemoryMonitorCommands(console);
        SPARK_LOG_INFO(Spark::LogCategory::Core, "Engine console commands registered successfully");
    }

} // namespace Spark
