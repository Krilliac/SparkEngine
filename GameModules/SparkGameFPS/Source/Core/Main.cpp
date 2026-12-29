/**
 * @file Main.cpp
 * @brief SparkGameFPS DLL - installed SDK IModule implementation and exports
 *
 * This file implements SparkGameModule and exports the installed SDK's
 * CreateModule/DestroyModule factory functions.
 *
 * When the engine starts, it finds and loads SparkGameFPS.dll, calls
 * CreateModule() to get a SparkGameModule instance, then drives
 * the game loop through the IModule interface.
 */

#include "SparkGameFPS.h"
#include "Core/FPSLog.h"
#include "Console/FPSConsolePolicy.h"
#include "Core/EngineWeatherAdapter.h"
#include "Game/Game.h"
#include "Game/GameMode.h"
#include "Game/GameMechanics.h"
#include "Game/InventorySystem.h"
#include "Game/QuestSystem.h"
#include "Game/WaveSpawner.h"
#include "Game/ProgressionSystem.h"
#include "Game/LootSystem.h"
#include "Game/Player.h"
#include "Game/Enemy.h"
#include "Game/FPSStateRules.h"
#include <Spark/EventSystem.h>
#include <Spark/IConsole.h>
#include <Spark/ModuleLog.h>
#include <Spark/IMusicService.h>
#include <Spark/IDestructionService.h>
#include <Spark/IDialogueService.h>
#include <Spark/ISaveService.h>
#include <Spark/ISequenceService.h>
#include <Spark/IReplayService.h>
#include <Spark/IStateValidation.h>
#include <Spark/ModuleRegistry.h>

#include <algorithm>
#include <cmath>
#include <optional>
#include <utility>

namespace
{
    class TrackedConsoleRegistrar
    {
      public:
        TrackedConsoleRegistrar(Spark::IConsole& console, std::vector<std::string>& registeredNames)
            : m_console(console), m_registeredNames(registeredNames)
        {
        }

        /// Registers @p name unless it is a developer command this build excludes
        /// (see SparkFPS::ConsolePolicy::kDeveloperCommands).
        void RegisterCommand(const std::string& name, Spark::IConsole::CommandHandler handler, std::string_view help,
                             std::string_view category = "General", std::string_view usage = "")
        {
            if (!SparkFPS::ConsolePolicy::ShouldRegister(name, SparkFPS::ConsolePolicy::kDeveloperCommandsEnabled))
            {
                return;
            }
            if (m_console.RegisterCommand(name, std::move(handler), help, category, usage))
            {
                m_registeredNames.push_back(name);
            }
        }

      private:
        Spark::IConsole& m_console;
        std::vector<std::string>& m_registeredNames;
    };
} // namespace

// Global game pointer used by SparkConsole (in SparkEngineLib) to call into
// game systems.  Owned by SparkGameModule; set during Initialize, cleared
// during Shutdown.  Raw pointer avoids unique_ptr ABI mismatch across DLL boundary.
SPARK_GAME_API Game* g_game = nullptr;

#include <Spark/ModuleDllMain.h>

// ===================================================================================
// SparkGameModule implementation
// ===================================================================================

SparkGameModule::SparkGameModule() = default;

SparkGameModule::~SparkGameModule()
{
    if (m_initialized)
        Shutdown();
}

// --- Spark::IModule interface (SDK v2) ---

Spark::ModuleInfo SparkGameModule::GetModuleInfo() const
{
    Spark::ModuleInfo info{};
    info.name = "Spark Arena - Engine Showcase";
    info.version = "2.0.0";
    info.sdkVersion = SPARK_SDK_VERSION;
    info.loadOrder = 1000;
    return info;
}

bool SparkGameModule::OnLoad(Spark::IEngineContext* context)
{
    if (context == nullptr)
    {
        FPS_LOG_ERROR("{}: 'context' must not be null", __func__);
        return false;
    }
    if (m_initialized || m_context != nullptr)
    {
        Shutdown();
    }
    m_context = context;
    // Every FPS_LOG_*/FPS_CONSOLE call (Core/FPSLog.h) reaches the host through this context until
    // Shutdown or a failed load unbinds it.
    Spark::ModuleLog::Bind(context);

    try
    {
        if (context->IsHeadless())
        {
            // The stable-v1 headless source gate intentionally exposes no
            // GraphicsEngine or InputManager. Still require the real CPU-only
            // services the FPS module needs to participate in a bounded server
            // lifecycle; a bare OnLoad success with an unusable context would be
            // misleading evidence.
            if (context->GetGraphics() != nullptr || context->GetInput() != nullptr || context->GetWorld() == nullptr ||
                context->GetTimer() == nullptr || context->GetEventBus() == nullptr ||
                context->GetSaveService() == nullptr || context->GetFileCache() == nullptr ||
                context->GetAssetRegistry() == nullptr)
            {
                FPS_LOG_ERROR("SparkGameFPS headless context is missing required CPU-only services or exposes a "
                              "render/input path");
                m_context = nullptr;
                Spark::ModuleLog::Bind(nullptr);
                return false;
            }

            // The headless lifecycle still simulates the authored arena: scene
            // data, respawn table and match rules, all without a render path.
            if (!LoadHeadlessArena())
            {
                ShutdownHeadlessArena();
                m_context = nullptr;
                Spark::ModuleLog::Bind(nullptr);
                return false;
            }

            // Local-profile persistence: the same level/xp/quicksave/quickload
            // commands the windowed Game registers, on CPU-only state.
            m_headlessProgression = std::make_unique<Spark::ProgressionSystem>();
            m_headlessProgression->Initialize();
            m_headlessPlayTime = 0.0f;
            RegisterHeadlessPersistenceCommands();

            m_initialized = true;
            Spark::ModuleLog::Info(m_context, "SparkGameFPS module initialized for headless source execution");
            return true;
        }

        if (!InitializeFromContext())
        {
            m_context = nullptr;
            Spark::ModuleLog::Bind(nullptr);
            return false;
        }

        if (g_game)
        {
            // Pass the engine context to Game for proper SDK v2 subsystem access
            g_game->SetEngineContext(context);

            // Wire up EventBus so game systems can communicate via events
            if (context->GetEventBus())
            {
                g_game->SetEventBus(context->GetEventBus());
            }

            // Wire up physics system for projectile area queries (explosions)
            if (context->GetPhysics())
            {
                g_game->SetPhysicsSystem(context->GetPhysics());
            }
        }

        return true;
    }
    catch (...)
    {
        // The host handles load exceptions, but a failed load must never retain its
        // borrowed logger context. Keep m_context available for existing teardown.
        Spark::ModuleLog::Bind(nullptr);
        throw;
    }
}

void SparkGameModule::OnUnload()
{
    Shutdown();
}

void SparkGameModule::OnUpdate(float deltaTime)
{
    if (!m_initialized || !std::isfinite(deltaTime) || deltaTime <= 0.0f)
    {
        return;
    }

    constexpr float kMaxFrameDeltaSeconds = 0.25f;
    const float clampedDelta = (std::min)(deltaTime, kMaxFrameDeltaSeconds);

    if (m_headlessMode && m_headlessRespawn)
    {
        m_headlessRespawn->Update(clampedDelta);
        m_headlessMode->Update(clampedDelta);
        ++m_headlessArenaTicks;
        m_headlessPlayTime += clampedDelta;
        return;
    }

    if (g_game && !g_game->IsPaused())
    {
        g_game->Update(clampedDelta);
    }
}

void SparkGameModule::OnFixedUpdate(float fixedDeltaTime)
{
    if (!m_initialized || !g_game || g_game->IsPaused() || !std::isfinite(fixedDeltaTime) || fixedDeltaTime <= 0.0f)
    {
        return;
    }

    constexpr float kMaxFrameDeltaSeconds = 0.25f;
    const float clampedDelta = (std::min)(fixedDeltaTime, kMaxFrameDeltaSeconds);

    // Vehicle motion is owned by the fixed-timestep path in SDK-v2 modules.
    if (auto* vehicleSystem = g_game->GetVehicleSystem())
    {
        vehicleSystem->Update(clampedDelta);
    }
}

void SparkGameModule::OnRender()
{
    if (m_initialized && g_game)
    {
        g_game->Render();
    }
}

void SparkGameModule::OnPause()
{
    if (m_initialized && g_game)
    {
        g_game->Pause();
    }
}

void SparkGameModule::OnResume()
{
    if (m_initialized && g_game)
    {
        g_game->Resume();
    }
}

void SparkGameModule::OnImGui()
{
    if (!m_initialized || !g_game)
    {
        return;
    }

    g_game->RenderHUD();
    g_game->RenderDebugUI();
}

bool SparkGameModule::InitializeFromContext()
{
    if (m_initialized)
        return true; // Prevent double-init

    GraphicsEngine* graphics = m_context ? m_context->GetGraphics() : nullptr;
    InputManager* input = m_context ? m_context->GetInput() : nullptr;
    if (graphics == nullptr)
    {
        FPS_LOG_ERROR("{}: 'graphics' must not be null", __func__);
        return false;
    }
    if (input == nullptr)
    {
        FPS_LOG_ERROR("{}: 'input' must not be null", __func__);
        return false;
    }

    Spark::ModuleLog::Info(m_context, "Initializing SparkGameFPS module...");

    g_game = new Game();
    HRESULT hr = g_game->Initialize(graphics, input);
    if (FAILED(hr))
    {
        Spark::ModuleLog::Error(m_context, "Game::Initialize() failed");
        delete g_game;
        g_game = nullptr;
        return false;
    }

    // Register game-specific console commands
    m_weatherAdapter = std::make_unique<SparkGameFPS::EngineWeatherAdapter>(m_context->GetWeatherService());
    g_game->SetWeatherPort(m_weatherAdapter.get());
    RegisterGameConsoleCommands();

    // The host service retains rules registered before its detector starts.
    // This optional capability must never fall back to a DLL-local singleton.
    Spark::IStateValidation* stateDetector = m_context ? m_context->GetStateValidation() : nullptr;
    if (!stateDetector)
    {
        FPS_LOG_WARN("SparkGameFPS: host exposes no IStateValidation; FPS state rules are not registered");
        m_initialized = true;
        Spark::ModuleLog::Info(m_context, "SparkGameFPS module initialized");
        return true;
    }

    // The FPS actors are GameObjects with their own health, not ECS entities, so
    // these rules inspect the module's own state. Rules are removed in Shutdown()
    // before g_game is destroyed, so reading the global here stays safe.
    const bool playerRuleRegistered = stateDetector->AddRule(
        "FPS.DeadPlayerMoving", "FPS", Spark::StateViolationSeverity::Error,
        [](World&, std::vector<Spark::StateViolation>& out)
        {
            const Player* player = g_game ? g_game->GetPlayer() : nullptr;
            if (!player)
                return;
            const DirectX::XMFLOAT3 velocity = player->GetVelocity();
            if (Spark::FPSStateRules::DeadActorIsMoving(player->GetHealth(), velocity.x, velocity.z))
            {
                out.push_back({"FPS.DeadPlayerMoving", 0u, "Dead player still moving horizontally",
                               Spark::StateViolationSeverity::Error});
            }
        });

    const bool enemyRuleRegistered = stateDetector->AddRule(
        "FPS.DeadEnemyActive", "FPS", Spark::StateViolationSeverity::Error,
        [](World&, std::vector<Spark::StateViolation>& out)
        {
            if (!g_game)
                return;
            uint32_t index = 0;
            for (const Enemy* enemy : g_game->GetEnemies())
            {
                const uint32_t id = index++;
                if (enemy && Spark::FPSStateRules::DeadActorStillActive(enemy->GetHealth(), enemy->IsActive()))
                {
                    out.push_back({"FPS.DeadEnemyActive", id, "Dead enemy was never deactivated",
                                   Spark::StateViolationSeverity::Error});
                }
            }
        });

    // Validation is optional; report refusal without discarding an accepted sibling rule.
    // Shutdown removes this module's FPS category whether one or both calls succeeded.
    if (!playerRuleRegistered || !enemyRuleRegistered)
    {
        FPS_LOG_WARN("SparkGameFPS: host refused FPS state rules (player={}, enemy={})", playerRuleRegistered,
                     enemyRuleRegistered);
    }

    m_initialized = true;
    Spark::ModuleLog::Info(m_context, "SparkGameFPS module initialized");
    return true;
}

void SparkGameModule::Shutdown()
{
    if (!m_initialized && m_context == nullptr && g_game == nullptr && !m_headlessMode && !m_headlessRespawn &&
        !m_headlessProgression && m_registeredConsoleCommands.empty() && !m_weatherAdapter)
    {
        return;
    }

    FPS_LOG_INFO("Shutting down SparkGameFPS module");

    if (Spark::IConsole* console = m_context ? m_context->GetConsole() : nullptr)
    {
        for (const auto& commandName : m_registeredConsoleCommands)
        {
            console->UnregisterCommand(commandName);
        }
    }
    m_registeredConsoleCommands.clear();
    // Release module-owned callbacks before deleting the actors they inspect.
    if (Spark::IStateValidation* rules = m_context ? m_context->GetStateValidation() : nullptr)
    {
        rules->RemoveRulesByCategory("FPS");
    }

    if (g_game)
    {
        g_game->ClearWeatherPort();
        g_game->Shutdown();
        delete g_game;
        g_game = nullptr;
    }
    ShutdownHeadlessArena();
    m_weatherAdapter.reset();
    Spark::ModuleLog::Info(m_context, "SparkGameFPS module shut down");
    Spark::ModuleLog::Bind(nullptr);
    m_context = nullptr;
    m_initialized = false;
}

void SparkGameModule::OnResize(int width, int height)
{
    if (!m_initialized || width <= 0 || height <= 0)
    {
        return;
    }
    // Rendering resolution is owned by the engine's GraphicsEngine; the module
    // keeps no resolution-dependent state of its own.
}

// ===================================================================================
// Game-specific console commands (registered when game module loads)
// ===================================================================================
void SparkGameModule::RegisterGameConsoleCommands()
{
    Spark::IConsole* hostConsole = m_context ? m_context->GetConsole() : nullptr;
    if (!hostConsole)
    {
        return;
    }
    TrackedConsoleRegistrar console(*hostConsole, m_registeredConsoleCommands);
    Game* game = g_game;
    Spark::IEngineContext* context = m_context;

    console.RegisterCommand(
        "game_status", [game](const std::vector<std::string>&) -> std::string
        { return game ? game->GetStatusString() : "Game not available"; },
        "Show the live Spark Arena match, wave, player, and progression status");

    console.RegisterCommand(
        "scene_load",
        [game](const std::vector<std::string>& args) -> std::string
        {
            if (args.size() != 1)
                return "Usage: scene_load <level.scene|Scenes/level.scene>";
            if (!game)
                return "Game not available";
            return game->LoadScene(args.front()) ? "Scene reloaded successfully: " + args.front()
                                                 : "Scene reload failed: " + args.front();
        },
        "Reload a scene from the trusted FPS Assets/Scenes directory", "Scene",
        "scene_load <level.scene|Scenes/level.scene>");

    console.RegisterCommand(
        "scene_save",
        [game](const std::vector<std::string>& args) -> std::string
        {
            if (args.size() != 1)
                return "Usage: scene_save <level.scene|Scenes/level.scene>";
            if (!game)
                return "Game not available";
            return game->SaveScene(args.front()) ? "Scene saved: " + args.front()
                                                 : "Scene save failed: " + args.front();
        },
        "Save the live scene inside the trusted FPS Assets/Scenes directory", "Scene",
        "scene_save <level.scene|Scenes/level.scene>");

    console.RegisterCommand(
        "game_timescale",
        [game](const std::vector<std::string>& args) -> std::string
        {
            if (args.empty())
                return "Usage: game_timescale <scale>";
            if (!game)
                return "Game not available";
            const std::optional<float> scale = SparkFPS::ConsolePolicy::ParseFiniteFloat(args[0]);
            if (!scale)
            {
                return "Error: time scale must be a finite number, got '" + args[0] + "'";
            }
            game->SetTimeScale(*scale);
            return "Time scale set to " + std::to_string(*scale);
        },
        "Set game time scale");

    console.RegisterCommand(
        "player_tp",
        [game](const std::vector<std::string>& args) -> std::string
        {
            if (args.size() < 3)
                return "Usage: player_tp <x> <y> <z>";
            if (!game)
                return "Game not available";
            const auto x = SparkFPS::ConsolePolicy::ParseFiniteFloat(args[0]);
            const auto y = SparkFPS::ConsolePolicy::ParseFiniteFloat(args[1]);
            const auto z = SparkFPS::ConsolePolicy::ParseFiniteFloat(args[2]);
            if (!x || !y || !z)
            {
                return "Error: player_tp coordinates must be finite numbers";
            }
            game->TeleportPlayer(*x, *y, *z);
            return "Teleported to (" + args[0] + ", " + args[1] + ", " + args[2] + ")";
        },
        "Teleport player to coordinates");

    console.RegisterCommand(
        "fps_autoplay",
        [game](const std::vector<std::string>& args) -> std::string
        {
            if (args.size() != 1 || (args[0] != "on" && args[0] != "off"))
            {
                return "Usage: fps_autoplay on|off";
            }
            if (!game)
            {
                return "Game not available";
            }
            const bool enable = args[0] == "on";
            if (!game->SetArenaAutopilot(enable))
            {
                return "Error: fps_autoplay needs a live player, camera, input, game mode and respawn system";
            }
            return enable ? "Arena autopilot on" : "Arena autopilot off";
        },
        "Play the single-player arena loop (hunt, kill, die, respawn, score) through the real input path", "Gameplay",
        "fps_autoplay on|off");

    console.RegisterCommand(
        "spawn",
        [game](const std::vector<std::string>& args) -> std::string
        {
            if (args.size() < 4)
                return "Usage: spawn <type> <x> <y> <z>";
            if (!game)
                return "Game not available";
            const auto x = SparkFPS::ConsolePolicy::ParseFiniteFloat(args[1]);
            const auto y = SparkFPS::ConsolePolicy::ParseFiniteFloat(args[2]);
            const auto z = SparkFPS::ConsolePolicy::ParseFiniteFloat(args[3]);
            if (!x || !y || !z)
            {
                return "Error: spawn coordinates must be finite numbers";
            }
            const bool ok = game->SpawnObject(args[0], *x, *y, *z);
            return ok ? "Spawned " + args[0] : "Failed to spawn '" + args[0] + "'";
        },
        "Spawn an object at coordinates");

    // Cheat commands. The windows-shipping preset sets ENABLE_DEVCOMMANDS_IN_SHIPPING=OFF
    // (so SPARK_DEVCOMMANDS_IN_SHIPPING is not defined) and MinSizeRel defines
    // SPARK_BUILD_SHIPPING. The registrar drops every name in
    // SparkFPS::ConsolePolicy::kDeveloperCommands in that configuration — these two and
    // the teleport/spawn/time-scale/item/progression/match/scene commands around them.
    console.RegisterCommand(
        "god",
        [game](const std::vector<std::string>& args) -> std::string
        {
            if (!game)
                return "Game not available";
            bool enable = args.empty() || (args[0] == "on" || args[0] == "true" || args[0] == "1");
            game->ApplyDebugSettings(enable, false, false);
            return enable ? "God mode enabled" : "God mode disabled";
        },
        "Toggle god mode");

    console.RegisterCommand(
        "noclip",
        [game](const std::vector<std::string>& args) -> std::string
        {
            if (!game)
                return "Game not available";
            bool enable = args.empty() || (args[0] == "on" || args[0] == "true" || args[0] == "1");
            game->ApplyDebugSettings(false, enable, false);
            return enable ? "Noclip enabled" : "Noclip disabled";
        },
        "Toggle noclip mode");

    console.RegisterCommand(
        "game_stats",
        [game](const std::vector<std::string>&) -> std::string
        {
            if (!game)
                return "Game not available";
            int drawCalls, triangles, activeObjects;
            game->GetPerformanceStats(drawCalls, triangles, activeObjects);
            std::stringstream ss;
            ss << "=== Game Stats ===\n";
            ss << "Draw Calls: " << drawCalls << "\n";
            ss << "Triangles: " << triangles << "\n";
            ss << "Active Objects: " << activeObjects << "\n";
            ss << "Time Scale: " << game->GetTimeScale() << "\n";
            return ss.str();
        },
        "Display game performance statistics");

    // -------------------------------------------------------------------------
    // GameMode commands
    // -------------------------------------------------------------------------

    console.RegisterCommand(
        "gamemode_info",
        [game](const std::vector<std::string>&) -> std::string
        {
            if (!game)
                return "Game not available";
            auto* gm = game->GetGameMode();
            if (!gm)
                return "GameMode not initialized";
            auto& rules = gm->GetRules();
            std::stringstream ss;
            ss << "=== Game Mode ===\n";
            ss << "Mode: " << rules.modeName << "\n";
            ss << "Score Limit: " << rules.scoreLimit << "\n";
            ss << "Time Limit: " << rules.timeLimit << "s\n";
            ss << "Round: " << gm->GetCurrentRound() << "/" << rules.roundLimit << "\n";
            ss << "Active: " << (gm->IsMatchActive() ? "Yes" : "No") << "\n";
            auto scoreboard = gm->GetScoreboard();
            for (const auto& ps : scoreboard)
            {
                ss << "  " << ps.playerName << ": K=" << ps.kills << " D=" << ps.deaths << " Score=" << ps.totalScore
                   << "\n";
            }
            return ss.str();
        },
        "Show current game mode info and scoreboard");

    console.RegisterCommand(
        "gamemode",
        [game](const std::vector<std::string>& args) -> std::string
        {
            if (args.empty())
                return "Usage: gamemode <freeplay|deathmatch|tdm|ctf|domination|elimination>";
            if (!game)
                return "Game not available";
            auto* gm = game->GetGameMode();
            if (!gm)
                return "GameMode not initialized";

            Spark::GameModeType type = Spark::GameModeType::FreePlay;
            if (args[0] == "deathmatch" || args[0] == "dm")
                type = Spark::GameModeType::Deathmatch;
            else if (args[0] == "tdm")
                type = Spark::GameModeType::TeamDeathmatch;
            else if (args[0] == "ctf")
                type = Spark::GameModeType::CaptureTheFlag;
            else if (args[0] == "domination")
                type = Spark::GameModeType::Domination;
            else if (args[0] == "elimination")
                type = Spark::GameModeType::Elimination;
            else if (args[0] == "gungame")
                type = Spark::GameModeType::GunGame;
            else if (args[0] == "koth")
                type = Spark::GameModeType::KingOfTheHill;
            else if (args[0] == "survival")
                type = Spark::GameModeType::Survival;
            else if (args[0] == "freeplay")
                type = Spark::GameModeType::FreePlay;

            gm->EndMatch();
            auto rules = Spark::GameMode::GetPreset(type);
            gm->Initialize(rules);
            gm->AddPlayer("Player1");
            gm->StartMatch();
            return "Switched to " + rules.modeName;
        },
        "Switch game mode");

    // -------------------------------------------------------------------------
    // Inventory commands
    // -------------------------------------------------------------------------

    console.RegisterCommand(
        "inventory",
        [game](const std::vector<std::string>&) -> std::string
        {
            if (!game)
                return "Game not available";
            auto& inv = game->GetPlayerInventory();
            auto& reg = game->GetItemRegistry();
            if (inv.slots.empty())
                return "Inventory is empty";
            std::stringstream ss;
            ss << "=== Inventory (" << inv.slots.size() << "/" << inv.maxSlots << " slots) ===\n";
            float totalWeight = Spark::InventoryOps::GetTotalWeight(inv, reg);
            ss << "Weight: " << totalWeight << "/" << inv.maxWeight << " kg\n";
            ss << "Currency: " << inv.currency << "\n";
            for (size_t i = 0; i < inv.slots.size(); ++i)
            {
                auto& slot = inv.slots[i];
                if (auto* def = reg.GetItem(slot.itemDefId))
                {
                    ss << "  [" << i << "] " << def->name << " x" << slot.count << "\n";
                }
            }
            return ss.str();
        },
        "Show player inventory");

    console.RegisterCommand(
        "give",
        [game](const std::vector<std::string>& args) -> std::string
        {
            if (args.empty())
                return "Usage: give <item_id> [count]";
            if (!game)
                return "Game not available";
            try
            {
                uint32_t id = static_cast<uint32_t>(std::stoul(args[0]));
                int count = args.size() > 1 ? std::stoi(args[1]) : 1;
                int added =
                    Spark::InventoryOps::AddItem(game->GetPlayerInventory(), game->GetItemRegistry(), id, count);
                auto* def = game->GetItemRegistry().GetItem(id);
                std::string name = def ? def->name : "Item #" + args[0];
                return "Added " + std::to_string(added) + "x " + name;
            }
            catch (const std::exception& e)
            {
                return std::string("Error: ") + e.what();
            }
        },
        "Give item to player (give <id> [count])");

    // -------------------------------------------------------------------------
    // Quest commands
    // -------------------------------------------------------------------------

    console.RegisterCommand(
        "quest_list",
        [game](const std::vector<std::string>&) -> std::string
        {
            if (!game)
                return "Game not available";
            auto& journal = game->GetPlayerQuests();
            auto& reg = game->GetQuestRegistry();
            std::stringstream ss;
            ss << "=== Active Quests ===\n";
            for (const auto& aq : journal.activeQuests)
            {
                if (aq.status != Spark::QuestStatus::Active)
                    continue;
                auto* def = reg.GetQuest(aq.questId);
                if (!def)
                    continue;
                ss << "[" << aq.questId << "] " << def->name << "\n";
                ss << "  " << def->description << "\n";
                for (size_t i = 0; i < def->objectives.size(); ++i)
                {
                    auto& obj = def->objectives[i];
                    auto& prog = aq.objectiveProgress[i];
                    ss << "  " << (prog.completed ? "[X] " : "[ ] ") << obj.description << " (" << prog.currentCount
                       << "/" << obj.requiredCount << ")\n";
                }
            }
            ss << "\nCompleted: " << journal.completedQuestIds.size() << " quests\n";
            return ss.str();
        },
        "Show active quests and progress");

    console.RegisterCommand(
        "quest_start",
        [game](const std::vector<std::string>& args) -> std::string
        {
            if (args.empty())
                return "Usage: quest_start <quest_id>";
            if (!game)
                return "Game not available";
            try
            {
                uint32_t id = static_cast<uint32_t>(std::stoul(args[0]));
                bool ok = Spark::QuestOps::StartQuest(game->GetPlayerQuests(), game->GetQuestRegistry(), id);
                if (ok)
                {
                    auto* def = game->GetQuestRegistry().GetQuest(id);
                    return "Started quest: " + (def ? def->name : "Quest #" + args[0]);
                }
                return "Failed to start quest (not found, already active, or prerequisites not met)";
            }
            catch (const std::exception& e)
            {
                return std::string("Error: ") + e.what();
            }
        },
        "Start a quest by ID");

    console.RegisterCommand(
        "quest_all",
        [game](const std::vector<std::string>&) -> std::string
        {
            if (!game)
                return "Game not available";
            auto& reg = game->GetQuestRegistry();
            std::stringstream ss;
            ss << "=== All Quests ===\n";
            for (auto& [id, def] : reg.GetAllQuests())
            {
                ss << "[" << id << "] " << def.name << " - " << def.description << "\n";
            }
            return ss.str();
        },
        "List all available quests");

    // -------------------------------------------------------------------------
    // HUD commands
    // -------------------------------------------------------------------------

    console.RegisterCommand(
        "hud",
        [game](const std::vector<std::string>& args) -> std::string
        {
            if (!game)
                return "Game not available";
            auto* hud = game->GetHUDSystem();
            if (!hud)
                return "HUD not initialized";
            if (args.empty())
            {
                auto& cfg = hud->GetConfig();
                std::stringstream ss;
                ss << "=== HUD Config ===\n";
                ss << "Health Bar: " << (cfg.showHealthBar ? "On" : "Off") << "\n";
                ss << "Ammo Counter: " << (cfg.showAmmoCounter ? "On" : "Off") << "\n";
                ss << "Minimap: " << (cfg.showMinimap ? "On" : "Off") << "\n";
                ss << "Kill Feed: " << (cfg.showKillFeed ? "On" : "Off") << "\n";
                return ss.str();
            }
            bool enable = (args[0] == "on" || args[0] == "true" || args[0] == "1");
            auto& cfg = hud->GetConfig();
            cfg.showHealthBar = enable;
            cfg.showAmmoCounter = enable;
            cfg.showMinimap = enable;
            cfg.showKillFeed = enable;
            return enable ? "HUD elements enabled" : "HUD elements disabled";
        },
        "Toggle HUD visibility (hud [on|off])");

    // -------------------------------------------------------------------------
    // Engine system commands — audio, weather, save, dialogue
    // -------------------------------------------------------------------------

    console.RegisterCommand(
        "audio_volume",
        [context](const std::vector<std::string>& args) -> std::string
        {
            if (args.size() < 2)
                return "Usage: audio_volume <master|sfx|music> <0.0-1.0>";
            const std::optional<float> parsedVolume = SparkFPS::ConsolePolicy::ParseFiniteFloat(args[1]);
            if (!parsedVolume)
            {
                return "Invalid volume value: " + args[1];
            }
            const float vol = *parsedVolume;
            auto* mixer = context ? context->GetMusicService() : nullptr;
            if (!mixer)
            {
                return "Music service not available";
            }
            if (args[0] == "master")
                mixer->SetBusVolume(Spark::Audio::AudioBus::Master, vol);
            else if (args[0] == "sfx")
                mixer->SetBusVolume(Spark::Audio::AudioBus::SFX, vol);
            else if (args[0] == "music")
                mixer->SetBusVolume(Spark::Audio::AudioBus::Music, vol);
            else
                return "Unknown bus: " + args[0];
            return args[0] + " volume set to " + std::to_string(vol);
        },
        "Set audio volume (audio_volume <master|sfx|music> <0.0-1.0>)");

    console.RegisterCommand(
        "weather",
        [game](const std::vector<std::string>& args) -> std::string
        {
            if (args.empty())
                return "Usage: weather <clear|rain|snow|fog|storm>";
            if (!game)
                return "WeatherSystem not available";
            SparkGameFPS::WeatherPreset type = SparkGameFPS::WeatherPreset::Clear;
            if (args[0] == "rain")
                type = SparkGameFPS::WeatherPreset::Rain;
            else if (args[0] == "snow")
                type = SparkGameFPS::WeatherPreset::Snow;
            else if (args[0] == "fog")
                type = SparkGameFPS::WeatherPreset::Fog;
            else if (args[0] == "storm")
                type = SparkGameFPS::WeatherPreset::Storm;
            if (!game->SetWeatherPreset(type, 0.8f, 3.0f))
                return "WeatherSystem not available";
            return "Weather set to " + args[0];
        },
        "Set weather (weather <clear|rain|snow|fog|storm>)");

    console.RegisterCommand(
        "quicksave",
        [game](const std::vector<std::string>&) -> std::string
        {
            if (!game)
                return "Game not available";
            std::string message;
            game->QuickSaveProfile(message);
            return message;
        },
        "Quick save current game state");

    console.RegisterCommand(
        "quickload",
        [game](const std::vector<std::string>&) -> std::string
        {
            if (!game)
                return "Game not available";
            std::string message;
            game->QuickLoadProfile(message);
            return message;
        },
        "Quick load last saved state");

    console.RegisterCommand(
        "save_list",
        [game](const std::vector<std::string>&) -> std::string
        {
            auto* context = game ? game->GetEngineContext() : nullptr;
            auto* saveSystem = context ? context->GetSaveService() : nullptr;
            if (!saveSystem)
                return "Save system unavailable";
            auto slots = saveSystem->GetSaveSlots();
            if (slots.empty())
                return "No save files found.";
            std::string result = "=== Save Slots ===\n";
            for (const auto& slot : slots)
            {
                // The slot id is what load/delete accept, so the listing is only
                // actionable when it is printed alongside the display name.
                result += slot.slotName + " - " + slot.saveName + " - " + slot.sceneName + "\n";
            }
            return result;
        },
        "List all save slots");

    console.RegisterCommand(
        "dialogue_start",
        [context](const std::vector<std::string>& args) -> std::string
        {
            if (args.empty())
                return "Usage: dialogue_start <tree_id>";
            auto* dialogue = context ? context->GetDialogueService() : nullptr;
            if (!dialogue)
                return "DialogueSystem not available";
            return dialogue->StartConversation(args[0]) ? "Started dialogue: " + args[0]
                                                        : "Dialogue not found: " + args[0];
        },
        "Start a dialogue conversation (dialogue_start <tree_id>)");

    console.RegisterCommand(
        "destroy",
        [context](const std::vector<std::string>& args) -> std::string
        {
            if (args.empty())
                return "Usage: destroy <entity_id>";
            auto* destruction = context ? context->GetDestructionService() : nullptr;
            if (!destruction)
            {
                return "Destruction system not available";
            }
            uint32_t entityId;
            try
            {
                entityId = static_cast<uint32_t>(std::stoul(args[0]));
            }
            catch (const std::exception&)
            {
                return "Invalid entity ID: " + args[0];
            }
            destruction->ForceDestroy(entityId, 50.0f);
            return "Force-destroyed entity " + args[0];
        },
        "Force-destroy a destructible entity (destroy <entity_id>)");

    // -------------------------------------------------------------------------
    // Cinematic sequencer commands
    // -------------------------------------------------------------------------

    console.RegisterCommand(
        "seq_list",
        [context](const std::vector<std::string>&) -> std::string
        {
            auto* mgr = context ? context->GetSequenceService() : nullptr;
            if (!mgr)
            {
                return "Sequence service not available";
            }
            return mgr->Console_ListSequences();
        },
        "List all cinematic sequences");

    console.RegisterCommand(
        "seq_info",
        [context](const std::vector<std::string>& args) -> std::string
        {
            auto* mgr = context ? context->GetSequenceService() : nullptr;
            if (!mgr)
            {
                return "Sequence service not available";
            }

            if (args.empty())
                return "Usage: seq_info <name>";
            return mgr->Console_GetSequenceInfo(args[0]);
        },
        "Show detailed info about a sequence");

    console.RegisterCommand(
        "seq_play",
        [context](const std::vector<std::string>& args) -> std::string
        {
            auto* mgr = context ? context->GetSequenceService() : nullptr;
            if (!mgr)
            {
                return "Sequence service not available";
            }

            if (args.empty())
                return "Usage: seq_play <name>";
            return mgr->PlaySequence(args[0]) ? "Playing sequence: " + args[0] : "Sequence not found: " + args[0];
        },
        "Play a cinematic sequence by name");

    console.RegisterCommand(
        "seq_stop",
        [context](const std::vector<std::string>& args) -> std::string
        {
            auto* mgr = context ? context->GetSequenceService() : nullptr;
            if (!mgr)
            {
                return "Sequence service not available";
            }

            if (args.empty())
            {
                mgr->StopAll();
                return "All sequences stopped";
            }
            mgr->StopSequence(args[0]);
            return "Stopped sequence: " + args[0];
        },
        "Stop a sequence (or all if no name given)");

    console.RegisterCommand(
        "seq_time",
        [context](const std::vector<std::string>& args) -> std::string
        {
            auto* mgr = context ? context->GetSequenceService() : nullptr;
            if (!mgr)
            {
                return "Sequence service not available";
            }

            if (args.size() < 2)
                return "Usage: seq_time <name> <seconds>";
            const std::optional<float> seconds = SparkFPS::ConsolePolicy::ParseFiniteFloat(args[1]);
            if (!seconds)
            {
                return "Invalid time value: " + args[1];
            }
            if (!mgr->SeekSequence(args[0], *seconds))
            {
                return "Sequence not found: " + args[0];
            }
            return "Seeked " + args[0] + " to " + args[1] + "s";
        },
        "Seek a sequence to a specific time");

    // -------------------------------------------------------------------------
    // Replay commands
    // -------------------------------------------------------------------------

    console.RegisterCommand(
        "replay_status",
        [context](const std::vector<std::string>&) -> std::string
        {
            auto* replay = context ? context->GetReplayService() : nullptr;
            if (!replay)
            {
                return "Replay service not available";
            }
            return replay->Console_GetStatus();
        },
        "Show replay recording/playback status");

    console.RegisterCommand(
        "replay_start",
        [context](const std::vector<std::string>&) -> std::string
        {
            auto* replay = context ? context->GetReplayService() : nullptr;
            if (!replay)
            {
                return "Replay service not available";
            }

            replay->StartRecording();
            return "Replay recording started";
        },
        "Start recording a replay");

    console.RegisterCommand(
        "replay_stop",
        [context](const std::vector<std::string>&) -> std::string
        {
            auto* replay = context ? context->GetReplayService() : nullptr;
            if (!replay)
            {
                return "Replay service not available";
            }

            replay->StopRecording();
            return "Replay recording stopped";
        },
        "Stop recording");

    console.RegisterCommand(
        "replay_save",
        [context](const std::vector<std::string>& args) -> std::string
        {
            auto* replay = context ? context->GetReplayService() : nullptr;
            if (!replay)
            {
                return "Replay service not available";
            }

            if (args.empty())
                return "Usage: replay_save <filepath>";
            bool ok = replay->SaveToFile(args[0]);
            return ok ? "Replay saved to " + args[0] : "Failed to save replay";
        },
        "Save replay to file");

    console.RegisterCommand(
        "replay_load",
        [context](const std::vector<std::string>& args) -> std::string
        {
            auto* replay = context ? context->GetReplayService() : nullptr;
            if (!replay)
            {
                return "Replay service not available";
            }

            if (args.empty())
                return "Usage: replay_load <filepath>";
            bool ok = replay->LoadFromFile(args[0]);
            return ok ? "Replay loaded from " + args[0] : "Failed to load replay";
        },
        "Load replay from file");

    console.RegisterCommand(
        "replay_play",
        [context](const std::vector<std::string>&) -> std::string
        {
            auto* replay = context ? context->GetReplayService() : nullptr;
            if (!replay)
            {
                return "Replay service not available";
            }

            replay->StartPlayback();
            return "Replay playback started";
        },
        "Start replay playback");

    console.RegisterCommand(
        "replay_pause",
        [context](const std::vector<std::string>&) -> std::string
        {
            auto* replay = context ? context->GetReplayService() : nullptr;
            if (!replay)
            {
                return "Replay service not available";
            }

            replay->PausePlayback();
            return "Replay playback paused";
        },
        "Pause replay playback");

    console.RegisterCommand(
        "replay_seek",
        [context](const std::vector<std::string>& args) -> std::string
        {
            auto* replay = context ? context->GetReplayService() : nullptr;
            if (!replay)
            {
                return "Replay service not available";
            }

            if (args.empty())
                return "Usage: replay_seek <seconds>";
            const std::optional<float> t = SparkFPS::ConsolePolicy::ParseFiniteFloat(args[0]);
            if (!t)
            {
                return "Invalid time value: " + args[0];
            }
            replay->SeekTo(*t);
            return "Seeked to " + args[0] + "s";
        },
        "Seek replay to time");

    console.RegisterCommand(
        "replay_speed",
        [context](const std::vector<std::string>& args) -> std::string
        {
            auto* replay = context ? context->GetReplayService() : nullptr;
            if (!replay)
            {
                return "Replay service not available";
            }

            if (args.empty())
                return "Usage: replay_speed <multiplier>";
            const std::optional<float> speed = SparkFPS::ConsolePolicy::ParseFiniteFloat(args[0]);
            if (!speed)
            {
                return "Invalid speed value: " + args[0];
            }
            replay->SetPlaybackSpeed(*speed);
            return "Playback speed set to " + std::to_string(*speed) + "x";
        },
        "Set replay playback speed");

    // -------------------------------------------------------------------------
    // Wave Spawner commands
    // -------------------------------------------------------------------------

    console.RegisterCommand(
        "wave_start",
        [game](const std::vector<std::string>&) -> std::string
        {
            if (!game)
                return "Game not available";
            return game->StartWaves() ? "Survival match started" : "Failed to start survival match";
        },
        "Start wave-based survival mode");

    console.RegisterCommand(
        "wave_status",
        [game](const std::vector<std::string>&) -> std::string
        {
            if (!game)
                return "Game not available";
            auto* ws = game->GetWaveSpawner();
            return ws ? ws->Console_GetStatus() : "Wave spawner not initialized";
        },
        "Show wave spawner status");

    console.RegisterCommand(
        "wave_skip",
        [game](const std::vector<std::string>& args) -> std::string
        {
            if (!game)
                return "Game not available";
            auto* ws = game->GetWaveSpawner();
            if (!ws)
                return "Wave spawner not initialized";
            int wave = ws->GetCurrentWave() + 1;
            if (!args.empty())
            {
                try
                {
                    wave = std::stoi(args[0]);
                }
                catch (const std::exception&)
                {
                    return "Invalid wave number: " + args[0];
                }
            }
            if (wave < 1 || wave > ws->GetTotalWaves())
            {
                return "Wave number must be between 1 and " + std::to_string(ws->GetTotalWaves());
            }
            wave = ws->SkipToWave(wave);
            return "Skipping to wave " + std::to_string(wave);
        },
        "Skip to a specific wave (wave_skip [number])");

    console.RegisterCommand(
        "wave_difficulty",
        [game](const std::vector<std::string>& args) -> std::string
        {
            if (args.empty())
                return "Usage: wave_difficulty <scale>";
            if (!game)
                return "Game not available";
            auto* ws = game->GetWaveSpawner();
            if (!ws)
                return "Wave spawner not initialized";
            const std::optional<float> scale = SparkFPS::ConsolePolicy::ParseFiniteFloat(args[0]);
            if (!scale)
            {
                return "Invalid scale value: " + args[0];
            }
            if (!Spark::WaveComposition::IsValidDifficultyScale(*scale))
            {
                return "Difficulty scale must be between 1.0 and 3.0";
            }
            ws->SetDifficultyScale(*scale);
            return "Difficulty scale set to " + std::to_string(*scale);
        },
        "Set wave difficulty scale (wave_difficulty <1.0-3.0>)");

    // -------------------------------------------------------------------------
    // Progression commands
    // -------------------------------------------------------------------------

    console.RegisterCommand(
        "level",
        [game](const std::vector<std::string>&) -> std::string
        {
            if (!game)
                return "Game not available";
            auto* prog = game->GetProgression();
            return prog ? prog->Console_GetStatus() : "Progression not initialized";
        },
        "Show player level and XP status");

    console.RegisterCommand(
        "xp",
        [game](const std::vector<std::string>& args) -> std::string
        {
            if (args.empty())
                return "Usage: xp <amount>";
            if (!game)
                return "Game not available";
            auto* prog = game->GetProgression();
            if (!prog)
                return "Progression not initialized";
            int amount;
            try
            {
                amount = std::stoi(args[0]);
            }
            catch (const std::exception&)
            {
                return "Invalid XP amount: " + args[0];
            }
            if (amount < 1 || amount > Spark::ProgressionSystem::MAX_SINGLE_AWARD)
            {
                return "XP amount must be between 1 and " + std::to_string(Spark::ProgressionSystem::MAX_SINGLE_AWARD);
            }
            prog->AwardXP(amount, "console");
            return "Awarded " + std::to_string(amount) + " XP (level " + std::to_string(prog->GetLevel()) + ")";
        },
        "Award XP to player (xp <amount>)");

    // -------------------------------------------------------------------------
    // Loot/Power-up commands
    // -------------------------------------------------------------------------

    console.RegisterCommand(
        "loot_status",
        [game](const std::vector<std::string>&) -> std::string
        {
            if (!game)
                return "Game not available";
            auto* loot = game->GetLootSystem();
            return loot ? loot->Console_GetStatus() : "Loot system not initialized";
        },
        "Show loot system status and active buffs");

    console.RegisterCommand(
        "powerup",
        [game](const std::vector<std::string>& args) -> std::string
        {
            if (args.empty())
                return "Usage: powerup <speed|damage|shield|ammo|xp|invis>";
            if (!game)
                return "Game not available";
            auto* loot = game->GetLootSystem();
            if (!loot)
                return "Loot system not initialized";

            Spark::PowerUpType type = Spark::PowerUpType::SpeedBoost;
            if (args[0] == "speed")
                type = Spark::PowerUpType::SpeedBoost;
            else if (args[0] == "damage")
                type = Spark::PowerUpType::DamageBoost;
            else if (args[0] == "shield")
                type = Spark::PowerUpType::ShieldRegen;
            else if (args[0] == "ammo")
                type = Spark::PowerUpType::InfiniteAmmo;
            else if (args[0] == "xp")
                type = Spark::PowerUpType::DoubleXP;
            else if (args[0] == "invis")
                type = Spark::PowerUpType::Invisibility;
            else
                return "Unknown power-up: " + args[0];

            auto* player = game->GetPlayer();
            if (player)
            {
                DirectX::XMFLOAT3 pos = player->GetPosition();
                loot->SpawnPowerUp(type, pos, 20.0f);
            }
            return std::string("Spawned ") + Spark::LootSystem::GetPowerUpName(type) + " power-up";
        },
        "Spawn a power-up (powerup <speed|damage|shield|ammo|xp|invis>)");

    // -------------------------------------------------------------------------
    // Networking commands
    // -------------------------------------------------------------------------

#ifdef ENABLE_NETWORKING
    console.RegisterCommand(
        "net_host",
        [game](const std::vector<std::string>& args) -> std::string
        {
            if (!game)
                return "Game not available";
            uint16_t port = 27015;
            int maxClients = 32;
            try
            {
                if (!args.empty())
                    port = static_cast<uint16_t>(std::stoi(args[0]));
                if (args.size() > 1)
                    maxClients = std::stoi(args[1]);
            }
            catch (const std::exception&)
            {
                return "Invalid port or max_clients value";
            }
            return game->StartServer(port, maxClients) ? "Server started" : "Failed to start server";
        },
        "Host a server (net_host [port] [max_clients])");

    console.RegisterCommand(
        "net_connect",
        [game](const std::vector<std::string>& args) -> std::string
        {
            if (args.empty())
                return "Usage: net_connect <address> [port]";
            if (!game)
                return "Game not available";
            uint16_t port = 27015;
            if (args.size() > 1)
            {
                try
                {
                    port = static_cast<uint16_t>(std::stoi(args[1]));
                }
                catch (const std::exception&)
                {
                    return "Invalid port value: " + args[1];
                }
            }
            return game->ConnectToServer(args[0], port) ? "Connecting..." : "Failed to connect";
        },
        "Connect to a server (net_connect <address> [port])");

    console.RegisterCommand(
        "net_disconnect",
        [game](const std::vector<std::string>&) -> std::string
        {
            if (!game)
                return "Game not available";
            game->DisconnectNetwork();
            return "Disconnected";
        },
        "Disconnect from network");

    console.RegisterCommand(
        "net_status",
        [game](const std::vector<std::string>&) -> std::string
        {
            if (!game)
                return "Game not available";
            return game->GetNetworkStatus();
        },
        "Show network status");

    console.RegisterCommand(
        "net_stats",
        [game](const std::vector<std::string>&) -> std::string
        {
            if (!game)
                return "Game not available";
            auto stats = game->GetNetworkStats();
            std::stringstream ss;
            ss << "=== Network Stats ===\n";
            ss << "Ping: " << stats.ping << "ms\n";
            ss << "Jitter: " << stats.jitter << "ms\n";
            ss << "Packet Loss: " << (stats.packetLoss * 100.0f) << "%\n";
            ss << "Upload: " << stats.bandwidthUp << " KB/s\n";
            ss << "Download: " << stats.bandwidthDown << " KB/s\n";
            ss << "Sent: " << stats.packetsSent << " packets (" << stats.bytesSent << " bytes)\n";
            ss << "Received: " << stats.packetsReceived << " packets (" << stats.bytesReceived << " bytes)\n";
            return ss.str();
        },
        "Show network statistics");
#endif // ENABLE_NETWORKING
}

// ===================================================================================
// DLL Exports - installed SDK module API
// ===================================================================================

SPARK_EXPORT_MODULE_COMPATIBILITY()

extern "C"
{

    SPARK_MODULE_API Spark::IModule* CreateModule()
    {
        return new SparkGameModule();
    }

    SPARK_MODULE_API void DestroyModule(Spark::IModule* mod)
    {
        delete mod;
    }

} // extern "C"
