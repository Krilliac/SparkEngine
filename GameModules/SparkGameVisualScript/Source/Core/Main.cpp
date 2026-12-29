/**
 * @file Main.cpp
 * @brief SparkGameVisualScript — IModule shell that loads visual scripts
 *
 * The IModule shell: it checks runtime prerequisites, then hands script
 * validation, entity spawning and rollback to VisualScriptDemoWorld, and
 * exposes the vs_* console commands.
 *
 * ALL game logic — movement, combat, scoring, AI, win/lose — lives in
 * generated AngelScript assets, not in this C++ code.
 */

#include "SparkGameVisualScript.h"
#include "VisualScriptDemoRuntime.h"
#include "VisualScriptDemoWorld.h"
#include "Audio/AudioEngine.h"
#include "Core/RuntimePackage.h"
#include "Engine/ECS/Components/CoreComponents.h"
#include "Engine/Scripting/AngelScriptEngine.h"
#include "Engine/ECS/Components.h"
#include "Engine/ECS/Components/GameplayComponents.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include <Spark/IConsole.h>
#include <Spark/IStateValidation.h>
#include <Spark/ModuleDllMain.h>
#include <Spark/ModuleLog.h>

#ifdef SPARK_HAS_IMGUI
#include <Spark/UiTheme.h>
#include <imgui.h>
#endif

SPARK_IMPLEMENT_MODULE(SparkGameVisualScriptModule)

SparkGameVisualScriptModule::~SparkGameVisualScriptModule()
{
    if (m_initialized)
        OnUnload();
}

Spark::ModuleInfo SparkGameVisualScriptModule::GetModuleInfo() const
{
    Spark::ModuleInfo info{};
    info.name = "Spark Visual Script Game — Zero C++ Logic";
    info.version = "1.1.0";
    info.sdkVersion = SPARK_SDK_VERSION;
    info.loadOrder = 1010;
    return info;
}

bool SparkGameVisualScriptModule::OnLoad(Spark::IEngineContext* context)
{
    if (!context)
        return false;

    if (m_initialized)
        return true;

    m_context = context;
    Spark::ModuleLog::Info(m_context, "[VisualScript] Loading visual-script-only game module...");
    Spark::ModuleLog::Info(m_context,
                           "[VisualScript] ALL game logic is defined in visual scripts — zero C++ game code");

    const auto runtimeSupport = Spark::VisualScriptDemo::EvaluateRuntimeSupport(
        Spark::VisualScriptDemo::AngelScriptCompiledIn, m_context->GetWorld() != nullptr,
        m_context->GetScriptEngine() != nullptr);
    if (runtimeSupport != Spark::VisualScriptDemo::RuntimeSupport::Ready)
    {
        Spark::ModuleLog::Error(m_context, "[VisualScript] {}",
                                Spark::VisualScriptDemo::RuntimeSupportMessage(runtimeSupport));
        m_context = nullptr;
        return false;
    }

    // Step 1: resolve and validate the complete script manifest exactly once.
    // The build stages the scripts beside the engine executable, so that root is
    // searched first and a launch from another directory still finds them; the
    // working directory and the module's source tree are development fallbacks.
    // Step 2: spawn entities and bind each generated script to its real entity ID.
    // ScriptRuntimeSystem starts them on the first enabled ECS tick. A partial
    // demo is rolled back and treated as a load failure.
    std::error_code cwdError;
    const std::vector<std::filesystem::path> searchPaths = Spark::VisualScriptDemo::ScriptSearchPaths(
        Spark::RuntimePackage::GetExecutableDirectory(), std::filesystem::current_path(cwdError));
    auto demo = std::make_unique<Spark::VisualScriptDemo::DemoWorld>(*m_context->GetWorld(),
                                                                     *m_context->GetScriptEngine(), m_context);
    if (!demo->LoadScripts(searchPaths) || !demo->Spawn())
    {
        m_context = nullptr;
        return false;
    }
    m_demo = std::move(demo);

    LoadSoundCues();
    RegisterConsoleCommands();

    // Register VisualScript state validation rules
    Spark::IStateValidation* stateRules = m_context->GetStateValidation();
    const bool stateRulesRegistered =
        stateRules != nullptr &&
        stateRules->AddRule("VS.ScriptEntityHealth", "VisualScript", Spark::StateViolationSeverity::Warning,
                            [](World& w, std::vector<Spark::StateViolation>& out)
                            {
                                for (auto entity : w.GetEntitiesWith<HealthComponent, NameComponent>())
                                {
                                    auto* h = w.GetComponent<HealthComponent>(entity);
                                    auto* name = w.GetComponent<NameComponent>(entity);
                                    if (h && name && name->name.starts_with("VS_") &&
                                        (!std::isfinite(h->health) || h->health < 0.0f || h->health > h->maxHealth))
                                    {
                                        out.push_back({"VS.ScriptEntityHealth", static_cast<uint32_t>(entity),
                                                       "Script entity health is non-finite or outside [0, maxHealth]",
                                                       Spark::StateViolationSeverity::Warning});
                                    }
                                }
                            });
    if (!stateRulesRegistered)
    {
        Spark::ModuleLog::Warn(m_context, "[VisualScript] Host refused the VisualScript state-validation rules");
    }

    m_initialized = true;
    Spark::ModuleLog::Info(m_context, "[VisualScript] Module loaded — game is running entirely on visual scripts");
    return true;
}

void SparkGameVisualScriptModule::OnUnload()
{
    if (!m_initialized)
        return;

    Spark::ModuleLog::Info(m_context, "[VisualScript] Unloading visual script game module");

    UnregisterConsoleCommands();
    if (Spark::IStateValidation* stateRules = m_context ? m_context->GetStateValidation() : nullptr)
    {
        stateRules->RemoveRulesByCategory("VisualScript");
    }
    UnloadSoundCues();
    m_demo.reset();

    m_context = nullptr;
    m_initialized = false;
    m_paused = false;
    m_pausedScripts.clear();
}

void SparkGameVisualScriptModule::OnUpdate(float deltaTime)
{
    // Script lifecycle dispatch is owned by the engine's ECS Lifecycle phase.
    // Keeping the module callback empty prevents a second update for the same
    // Script component when this module is loaded.
    (void)deltaTime;
}

void SparkGameVisualScriptModule::OnFixedUpdate(float fixedDeltaTime)
{
    (void)fixedDeltaTime;
}

void SparkGameVisualScriptModule::OnRender() {}

void SparkGameVisualScriptModule::OnResize(int width, int height)
{
    (void)width;
    (void)height;
}

void SparkGameVisualScriptModule::OnPause()
{
    if (m_paused)
    {
        return;
    }
    m_paused = true;
    m_pausedScripts.clear();
    if (m_context && m_context->GetWorld() && m_demo)
    {
        for (const EntityID entity : m_demo->GetEntities())
        {
            if (!m_context->GetWorld()->GetRegistry().valid(entity))
            {
                continue;
            }
            if (auto* script = m_context->GetWorld()->GetComponent<Script>(entity); script && script->enabled)
            {
                m_pausedScripts.push_back(entity);
                script->enabled = false;
            }
        }
    }
}

void SparkGameVisualScriptModule::OnResume()
{
    m_paused = false;
    if (m_context && m_context->GetWorld())
    {
        for (const EntityID entity : m_pausedScripts)
        {
            if (!m_context->GetWorld()->GetRegistry().valid(entity))
            {
                continue;
            }
            if (auto* script = m_context->GetWorld()->GetComponent<Script>(entity))
            {
                script->enabled = true;
            }
        }
    }
    m_pausedScripts.clear();
}

void SparkGameVisualScriptModule::OnImGui()
{
    if (!m_initialized || !m_context || !m_demo)
        return;

#ifdef SPARK_HAS_IMGUI
    using Spark::Ui::Sdk::UiRole;

    float uiScale = 1.0f;
    if (const auto* block = Spark::Ui::Sdk::Runtime(); block != nullptr && block->scale > 0.0f)
    {
        uiScale = block->scale;
    }
    const auto px = [uiScale](float logical) { return logical * uiScale; };

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    if (vp)
    {
        ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + px(16.0f), vp->WorkPos.y + px(16.0f)), ImGuiCond_FirstUseEver);
        const ImVec2 initSz(px(560.0f), px(530.0f));
        ImGui::SetNextWindowSize(initSz, ImGuiCond_FirstUseEver);
    }

    if (!ImGui::Begin("Visual Script Node & Runtime Inspector"))
    {
        ImGui::End();
        return;
    }

    const ImVec4 accentCol =
        ImGui::ColorConvertU32ToFloat4(Spark::Ui::Sdk::Color(UiRole::Accent, Spark::Ui::Sdk::kFallbackWarning));
    const ImVec4 okCol =
        ImGui::ColorConvertU32ToFloat4(Spark::Ui::Sdk::Color(UiRole::Success, Spark::Ui::Sdk::kFallbackSuccess));
    const ImVec4 warnCol =
        ImGui::ColorConvertU32ToFloat4(Spark::Ui::Sdk::Color(UiRole::Warning, Spark::Ui::Sdk::kFallbackWarning));
    const ImVec4 errCol =
        ImGui::ColorConvertU32ToFloat4(Spark::Ui::Sdk::Color(UiRole::Error, Spark::Ui::Sdk::kFallbackError));

    const auto* world = m_context->GetWorld();
    uint32_t liveScripts = 0;
    uint32_t remainingCoins = 0;
    float playerHealth = 0.0f;
    float playerMaxHealth = 100.0f;
    float score = 0.0f;

    if (world)
    {
        for (EntityID entity : m_demo->GetEntities())
        {
            if (!world->GetRegistry().valid(entity))
                continue;
            if (const auto* script = world->GetComponent<Script>(entity); script && script->enabled)
                ++liveScripts;
            const auto* name = world->GetComponent<NameComponent>(entity);
            if (!name)
                continue;
            if (name->name == "VS_Player")
            {
                if (const auto* health = world->GetComponent<HealthComponent>(entity))
                {
                    playerHealth = health->health;
                    playerMaxHealth = std::max(1.0f, health->maxHealth);
                }
            }
            else if (name->name == "VS_GameManager")
            {
                if (const auto* gameState = world->GetComponent<HealthComponent>(entity))
                    score = std::max(0.0f, gameState->health);
            }
            else if (name->name.starts_with("VS_Coin_"))
            {
                const auto* transform = world->GetComponent<Transform>(entity);
                if (transform && transform->position.y > -50.0f)
                    ++remainingCoins;
            }
        }
    }

    ImGui::TextColored(accentCol, "VISUAL SCRIPT RUNTIME  |  ZERO C++ GAMEPLAY LOGIC");
    ImGui::Text("Active Graphs: %u / %u  |  Sound Cues: %zu / %zu  |  Kit Props: %zu", liveScripts,
                Spark::VisualScriptDemo::ExpectedEntityCount, m_loadedSoundCues.size(),
                Spark::VisualScriptDemo::SoundCues.size(), m_demo->GetKitProps().size());

    // Arena objective & vitals bars (read-only observation of script-driven ECS components)
    const ImVec2 barSz(px(230.0f), px(16.0f));
    char hpLabel[48];
    std::snprintf(hpLabel, sizeof(hpLabel), "Player HP %.0f / %.0f", playerHealth, playerMaxHealth);
    ImGui::PushStyleColor(ImGuiCol_PlotHistogram, playerHealth <= 25.0f ? errCol : okCol);
    ImGui::ProgressBar(std::clamp(playerHealth / playerMaxHealth, 0.0f, 1.0f), barSz, hpLabel);
    ImGui::PopStyleColor();
    ImGui::SameLine();
    char scoreLabel[64];
    std::snprintf(scoreLabel, sizeof(scoreLabel), "Score %.0f / 500  (Coins %u/5)", score, 5u - remainingCoins);
    ImGui::PushStyleColor(ImGuiCol_PlotHistogram, score >= 500.0f ? okCol : accentCol);
    ImGui::ProgressBar(std::clamp(score / 500.0f, 0.0f, 1.0f), barSz, scoreLabel);
    ImGui::PopStyleColor();

    if (score >= 500.0f)
    {
        ImGui::TextColored(okCol, "*** VICTORY — All 5 gold collectibles gathered via Collectible.vscript! ***");
    }
    else if (playerHealth <= 0.0f)
    {
        ImGui::TextColored(errCol, "*** DEFEATED — Restart arena to respawn all 11 visual-script entities ***");
    }

    // Shell lifecycle actions (same non-gameplay shell controls as vs_reload / vs_restart / OnPause)
    if (ImGui::Button("Hot-Reload Graphs"))
    {
        m_demo->ReloadScripts();
    }
    ImGui::SameLine();
    if (ImGui::Button("Restart Arena"))
    {
        if (m_demo->Spawn() && m_paused)
        {
            m_paused = false;
            OnPause();
        }
    }
    ImGui::SameLine();
    if (ImGui::Button(m_paused ? "Resume Scripts" : "Pause Scripts"))
    {
        if (m_paused)
            OnResume();
        else
            OnPause();
    }

    if (!m_demo->GetLastError().empty())
    {
        ImGui::TextColored(errCol, "Diagnostic: %s", m_demo->GetLastError().c_str());
    }

    ImGui::Separator();

    // --- Graph Topology & Entry-Node Execution Summary ---
    ImGui::TextColored(accentCol, "Compiled Visual Script Graphs (%zu):", m_demo->GetGraphSummaries().size());
    const ImGuiTableFlags tableFlags =
        ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp;
    if (ImGui::BeginTable("##vs_graphs", 5, tableFlags))
    {
        ImGui::TableSetupColumn("Graph Class");
        ImGui::TableSetupColumn("Topology");
        ImGui::TableSetupColumn("Entry Events");
        ImGui::TableSetupColumn("Node Domains");
        ImGui::TableSetupColumn("Instances");
        ImGui::TableHeadersRow();

        for (const auto& graph : m_demo->GetGraphSummaries())
        {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(graph.className.c_str());

            ImGui::TableNextColumn();
            if (graph.nodeCount > 0)
            {
                ImGui::Text("%u nodes / %u wires (%u vars)", graph.nodeCount, graph.connectionCount,
                            graph.variableCount);
            }
            else
            {
                ImGui::Text("%u .as lines", graph.sourceLineCount);
            }

            ImGui::TableNextColumn();
            ImGui::TextColored(m_paused ? warnCol : okCol, "%s%s%s", graph.hasOnStart ? "OnStart" : "",
                               (graph.hasOnStart && graph.hasOnUpdate) ? " + " : "",
                               graph.hasOnUpdate ? "OnUpdate" : "");

            ImGui::TableNextColumn();
            ImGui::TextUnformatted(graph.keyOperations.c_str());

            ImGui::TableNextColumn();
            ImGui::Text("x%u", graph.configuredInstances);
        }
        ImGui::EndTable();
    }

    // --- Live Per-Entity Script Execution Inspector ---
    if (world && ImGui::CollapsingHeader("Live Entity Node Execution State", ImGuiTreeNodeFlags_DefaultOpen))
    {
        if (ImGui::BeginTable("##vs_entities", 5, tableFlags))
        {
            ImGui::TableSetupColumn("Entity");
            ImGui::TableSetupColumn("Graph");
            ImGui::TableSetupColumn("State");
            ImGui::TableSetupColumn("World Pos");
            ImGui::TableSetupColumn("Value / Clip");
            ImGui::TableHeadersRow();

            for (EntityID entity : m_demo->GetEntities())
            {
                if (!world->GetRegistry().valid(entity))
                    continue;

                const auto* name = world->GetComponent<NameComponent>(entity);
                const auto* script = world->GetComponent<Script>(entity);
                const auto* transform = world->GetComponent<Transform>(entity);
                const auto* health = world->GetComponent<HealthComponent>(entity);
                const auto* anim = world->GetComponent<AnimationController>(entity);

                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::Text("#%u %s", static_cast<uint32_t>(entity), name ? name->name.c_str() : "Entity");

                ImGui::TableNextColumn();
                ImGui::TextUnformatted(script ? script->className.c_str() : "-");

                ImGui::TableNextColumn();
                const bool running = script && script->enabled;
                const bool hiddenPickup = transform && transform->position.y <= -50.0f;
                if (hiddenPickup)
                    ImGui::TextColored(warnCol, "Collected/Cooldown");
                else if (running)
                    ImGui::TextColored(okCol, "Executing");
                else
                    ImGui::TextColored(warnCol, "Suspended");

                ImGui::TableNextColumn();
                if (transform)
                    ImGui::Text("(%.1f, %.1f, %.1f)", transform->position.x, transform->position.y,
                                transform->position.z);
                else
                    ImGui::TextDisabled("Global");

                ImGui::TableNextColumn();
                if (name && name->name == "VS_GameManager" && health)
                    ImGui::Text("Score %.0f/%.0f", health->health, health->maxHealth);
                else if (health && anim)
                    ImGui::Text("HP %.0f | %s", health->health, anim->currentAnimation.c_str());
                else if (health)
                    ImGui::Text("HP %.0f/%.0f", health->health, health->maxHealth);
                else if (anim)
                    ImGui::Text("Clip: %s", anim->currentAnimation.c_str());
                else
                    ImGui::TextDisabled("Trigger");
            }
            ImGui::EndTable();
        }
    }

    if (!m_demo->GetReloadSummary().empty() && ImGui::CollapsingHeader("Last Hot-Reload Field Migration Report"))
    {
        ImGui::TextWrapped("%s", m_demo->GetReloadSummary().c_str());
    }

    ImGui::End();
#endif
}

void SparkGameVisualScriptModule::LoadSoundCues()
{
    // The scripts' playSound() cues are started by AudioUpdateSystem, which plays only sounds the AudioEngine has
    // loaded. Audio is optional (headless and server hosts run without it), so a missing engine or file costs only
    // that cue: AudioUpdateSystem counts its requests as dropped.
    auto* audio = m_context ? m_context->GetAudio() : nullptr;
    if (!audio || !m_demo)
    {
        return;
    }

    for (const auto cue : Spark::VisualScriptDemo::SoundCues)
    {
        const std::string name(cue);
        const auto path = Spark::VisualScriptDemo::SoundCuePath(m_demo->GetScriptRoot(), cue);
        if (FAILED(audio->LoadSound(name, path.wstring())))
        {
            Spark::ModuleLog::Warn(m_context, "[VisualScript] Sound cue '{}' is unavailable; could not load {}", name,
                                   path.generic_string());
            continue;
        }
        m_loadedSoundCues.push_back(name);
    }
    Spark::ModuleLog::Info(m_context, "[VisualScript] Loaded {}/{} script sound cues", m_loadedSoundCues.size(),
                           Spark::VisualScriptDemo::SoundCues.size());
}

void SparkGameVisualScriptModule::UnloadSoundCues()
{
    if (auto* audio = m_context ? m_context->GetAudio() : nullptr)
    {
        for (const auto& name : m_loadedSoundCues)
        {
            audio->UnloadSound(name);
        }
    }
    m_loadedSoundCues.clear();
}

void SparkGameVisualScriptModule::RegisterConsoleCommands()
{
    Spark::IConsole* host = m_context->GetConsole();
    if (!host)
    {
        Spark::ModuleLog::Warn(m_context, "[VisualScript] Host has no console; vs_* commands are unavailable");
        return;
    }
    // Remember each accepted name so OnUnload removes exactly what this module registered.
    auto registerCommand =
        [this, host](std::string_view name, Spark::IConsole::CommandHandler handler, std::string_view help)
    {
        if (host->RegisterCommand(name, std::move(handler), help, "VisualScript", ""))
        {
            m_consoleCommands.emplace_back(name);
        }
        else
        {
            Spark::ModuleLog::Warn(m_context, "[VisualScript] Console command '{}' was not registered", name);
        }
    };

    registerCommand(
        "vs_status", [this](const std::vector<std::string>&) { return GetStatusString(); },
        "Show the visual-script demo health, score, and entity status");
    registerCommand(
        "vs_restart",
        [this](const std::vector<std::string>&)
        {
            if (!m_initialized || !m_context || !m_demo)
                return std::string{"Visual-script demo is not initialized"};

            // Spawn() destroys the previous entities first and rolls back a partial restart.
            if (!m_demo->Spawn())
            {
                return "Visual-script demo restart failed: " + m_demo->GetLastError();
            }
            if (m_paused)
            {
                m_paused = false;
                OnPause();
            }
            return std::string{"Visual-script demo restarted\n"} + GetStatusString();
        },
        "Recreate the complete visual-script demo");
    registerCommand(
        "vs_reload",
        [this](const std::vector<std::string>&)
        {
            if (!m_initialized || !m_context || !m_demo)
            {
                return std::string{"Visual-script demo is not initialized"};
            }

            // Validates all five scripts before touching the running demo; a rejected reload changes nothing.
            if (!m_demo->ReloadScripts())
            {
                return "Visual-script reload failed: " + m_demo->GetLastError();
            }
            return m_demo->GetReloadSummary();
        },
        "Hot-reload the generated visual scripts into the running demo, keeping entity state");
    registerCommand(
        "vs_help",
        [](const std::vector<std::string>&)
        {
            return std::string{
                "Controls: WASD move, Left Shift sprint, Space jump. Collect five gold pickups, "
                "avoid patrols, and use the green health pickup. Commands: vs_status, vs_restart, vs_reload."};
        },
        "Show visual-script demo controls");
    registerCommand(
        "vs_autoplay",
        [this](const std::vector<std::string>& args)
        {
            if (!m_initialized || !m_context || !m_context->GetWorld() || !m_demo || args.size() != 2)
            {
                return std::string{"Usage: vs_autoplay <player-x> <player-z>"};
            }
            try
            {
                std::size_t usedX = 0;
                std::size_t usedZ = 0;
                const float x = std::stof(args[0], &usedX);
                const float z = std::stof(args[1], &usedZ);
                if (usedX != args[0].size() || usedZ != args[1].size() || !std::isfinite(x) || !std::isfinite(z))
                {
                    return std::string{"Autoplay coordinates must be finite numbers"};
                }
                for (const EntityID entity : m_demo->GetEntities())
                {
                    if (!m_context->GetWorld()->GetRegistry().valid(entity))
                    {
                        continue;
                    }
                    const auto* name = m_context->GetWorld()->GetComponent<NameComponent>(entity);
                    auto* transform = m_context->GetWorld()->GetComponent<Transform>(entity);
                    if (name && transform && name->name == "VS_Player")
                    {
                        transform->position.x = x;
                        transform->position.z = z;
                        return "Autoplay moved player to " + args[0] + "," + args[1];
                    }
                }
                return std::string{"Autoplay player entity is unavailable"};
            }
            catch (const std::exception&)
            {
                return std::string{"Usage: vs_autoplay <player-x> <player-z>"};
            }
        },
        "Move the player to one deterministic graph-game waypoint for the package smoke");
}

void SparkGameVisualScriptModule::UnregisterConsoleCommands()
{
    if (Spark::IConsole* console = m_context ? m_context->GetConsole() : nullptr)
    {
        for (const std::string& name : m_consoleCommands)
        {
            console->UnregisterCommand(name);
        }
    }
    m_consoleCommands.clear();
}

std::string SparkGameVisualScriptModule::GetStatusString() const
{
    if (!m_context || !m_context->GetWorld() || !m_demo)
        return "Visual-script demo is not initialized";

    const auto* world = m_context->GetWorld();
    uint32_t liveScripts = 0;
    uint32_t remainingCoins = 0;
    float playerHealth = 0.0f;
    float score = 0.0f;

    for (EntityID entity : m_demo->GetEntities())
    {
        if (!world->GetRegistry().valid(entity))
            continue;

        if (world->HasComponent<Script>(entity) && world->GetComponent<Script>(entity)->enabled)
            ++liveScripts;

        const auto* name = world->GetComponent<NameComponent>(entity);
        if (!name)
            continue;

        if (name->name == "VS_Player")
        {
            if (const auto* health = world->GetComponent<HealthComponent>(entity))
                playerHealth = health->health;
        }
        else if (name->name == "VS_GameManager")
        {
            if (const auto* gameState = world->GetComponent<HealthComponent>(entity))
                score = gameState->health;
        }
        else if (name->name.starts_with("VS_Coin_"))
        {
            const auto* transform = world->GetComponent<Transform>(entity);
            if (transform && transform->position.y > -50.0f)
                ++remainingCoins;
        }
    }

    std::ostringstream status;
    status << "=== Visual Script Demo ===\n"
           << "Scripts: " << liveScripts << "/" << Spark::VisualScriptDemo::ExpectedEntityCount << " active\n"
           << "Player health: " << playerHealth << "/100\n"
           << "Score: " << static_cast<uint32_t>((std::max)(score, 0.0f)) << "/500\n"
           << "Coins remaining: " << remainingCoins << "/5\n"
           << "Controls: WASD, Shift, Space | Reset: vs_restart";
    return status.str();
}
