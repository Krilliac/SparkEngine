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
#include <Spark/NativeDiagnostics.h>
#include <Spark/ITemplateSceneService.h>
#include <Spark/IStateValidation.h>
#include <Spark/ModuleDllMain.h>
#include <Spark/ModuleLog.h>

#ifdef SPARK_HAS_IMGUI
#include <Spark/UiTheme.h>
#include <imgui.h>
#endif

namespace
{
    // Game-thread observation owns copied strings and scalars, with ordinary value copy/move semantics.
    struct ScriptEntitySnapshot
    {
        std::string name, className, moduleName, animation;
        float health = 0, maxHealth = 0;
        float position[3] = {}, rotation[3] = {}, scale[3] = {};
        bool dead = false, enabled = false, playing = false;
        bool valid = false, hasScript = false, hasHealth = false, hasTransform = false, hasAnimation = false;
    };

    ScriptEntitySnapshot ReadScriptEntity(const World& world, EntityID entity)
    {
        ScriptEntitySnapshot result;
        const auto id = static_cast<uint32_t>(entity);
        result.valid = Spark::NativeDiagnostics::WorldIsEntityValid(world, id);
        if (!result.valid)
            return result;
        result.name = Spark::NativeDiagnostics::WorldGetEntityName(world, id);
        result.hasScript = Spark::NativeDiagnostics::GetEntityScriptBinding(world, id, result.className,
                                                                            result.moduleName, result.enabled);
        result.hasHealth =
            Spark::NativeDiagnostics::WorldGetHealth(world, id, result.health, result.maxHealth, result.dead);
        result.hasTransform =
            Spark::NativeDiagnostics::WorldGetTransform(world, id, result.position, result.rotation, result.scale);
        result.hasAnimation =
            Spark::NativeDiagnostics::WorldGetAnimationState(world, id, result.animation, result.playing);
        return result;
    }
} // namespace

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

    if (m_initialized || m_context)
    {
        OnUnload();
    }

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
        std::filesystem::u8path(Spark::NativeDiagnostics::GetExecutableDirectoryUtf8()),
        std::filesystem::current_path(cwdError));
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
    auto* scenes = m_context->GetTemplateSceneService();
    const bool stateRulesRegistered =
        scenes && scenes->AddBuiltinStateRule("VS.ScriptEntityHealth", "VisualScript",
                                              static_cast<uint8_t>(Spark::StateViolationSeverity::Warning),
                                              Spark::BuiltinStateRuleKind::VisualScriptEntityHealthBounds);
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
    if (!m_initialized || m_paused || !std::isfinite(deltaTime) || deltaTime < 0.0f)
    {
        return;
    }

    // A host can add or retire its camera at any point, including during a staged reload.
    if (m_demo)
    {
        m_demo->EnsureStageCamera();
    }
}

void SparkGameVisualScriptModule::OnFixedUpdate(float fixedDeltaTime)
{
    if (!m_initialized || m_paused || !std::isfinite(fixedDeltaTime) || fixedDeltaTime <= 0.0f)
    {
        return;
    }
}

void SparkGameVisualScriptModule::OnRender()
{
    if (!m_initialized)
    {
        return;
    }
}

void SparkGameVisualScriptModule::OnResize(int width, int height)
{
    if (!m_initialized || width <= 0 || height <= 0)
    {
        return;
    }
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
            if (!m_demo->Owns(entity))
            {
                continue;
            }
            std::string className, moduleName;
            bool enabled = false;
            if (Spark::NativeDiagnostics::GetEntityScriptBinding(*m_context->GetWorld(), static_cast<uint32_t>(entity),
                                                                 className, moduleName, enabled) &&
                enabled)
            {
                m_pausedScripts.push_back(entity);
                Spark::NativeDiagnostics::SetEntityScriptEnabled(*m_context->GetWorld(), static_cast<uint32_t>(entity),
                                                                 false);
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
            if (!m_demo || !m_demo->Owns(entity))
            {
                continue;
            }
            Spark::NativeDiagnostics::SetEntityScriptEnabled(*m_context->GetWorld(), static_cast<uint32_t>(entity),
                                                             true);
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
    bool compact = false;
    if (vp)
    {
        const float margin = std::min(px(14), 0.025f * std::min(vp->WorkSize.x, vp->WorkSize.y));
        const float width =
            std::min(vp->WorkSize.x - 2 * margin, std::clamp(vp->WorkSize.x * 0.315f, px(185), px(320)));
        const float height = vp->WorkSize.y - 2 * margin;
        compact = width < px(255) || height < px(420);
        ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + margin, vp->WorkPos.y + margin), ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSizeConstraints(ImVec2(width, 0), ImVec2(width, height));
    }

    if (!ImGui::Begin("Copperline", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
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
    uint32_t collectedCoins = 0;
    bool havePlayer = false, haveScore = false;
    float playerHealth = 0.0f;
    float playerMaxHealth = 100.0f;
    float score = 0.0f;

    if (world)
    {
        for (EntityID entity : m_demo->GetEntities())
        {
            if (!m_demo->Owns(entity))
            {
                continue;
            }
            const auto state = ReadScriptEntity(*world, entity);
            if (!state.valid)
                continue;
            if (state.hasScript && state.enabled)
                ++liveScripts;
            if (state.name == "VS_Player" && state.hasHealth && std::isfinite(state.health) &&
                std::isfinite(state.maxHealth))
            {
                havePlayer = true;
                playerHealth = state.health;
                playerMaxHealth = std::max(1.0f, state.maxHealth);
            }
            else if (state.name == "VS_GameManager" && state.hasHealth && std::isfinite(state.health))
            {
                haveScore = true;
                score = std::max(0.0f, state.health);
            }
            else if (state.name.starts_with("VS_Coin_") && state.hasTransform && state.position[1] <= -50.0f)
            {
                ++collectedCoins;
            }
        }
    }

    ImGui::PushTextWrapPos(0.0f);
    if (!havePlayer || !haveScore)
    {
        ImGui::TextColored(errCol, "Arena unavailable. Restart to restore the scripts.");
    }
    else if (playerHealth <= 0)
    {
        ImGui::TextColored(errCol, "Courier down. Restart to try again.");
    }
    else if (score >= 500.0f)
    {
        ImGui::TextColored(okCol, "Circuit complete! All five coins delivered.");
    }
    else
    {
        ImGui::TextColored(accentCol, "Collect five gold coins.");
    }
    if (m_paused)
    {
        ImGui::TextColored(warnCol, "Scripts paused");
    }

    if (haveScore)
    {
        ImGui::Text("Coins %u / 5    Score %.0f / 500", collectedCoins, score);
        ImGui::PushStyleColor(ImGuiCol_PlotHistogram, score >= 500.0f ? okCol : accentCol);
        ImGui::ProgressBar(std::clamp(score / 500.0f, 0.0f, 1.0f), ImVec2(-1, px(6)), "");
        ImGui::PopStyleColor();
    }
    if (havePlayer)
    {
        ImGui::Text("Health %.0f / %.0f", playerHealth, playerMaxHealth);
        ImGui::PushStyleColor(ImGuiCol_PlotHistogram, playerHealth <= 25 ? errCol : okCol);
        ImGui::ProgressBar(std::clamp(playerHealth / playerMaxHealth, 0.0f, 1.0f), ImVec2(-1, px(6)), "");
        ImGui::PopStyleColor();
    }
    ImGui::Spacing();
    if (!compact || ImGui::CollapsingHeader("Controls"))
    {
        ImGui::TextUnformatted("WASD move    Space jump");
        ImGui::TextUnformatted("Left Shift sprint");
        ImGui::TextDisabled("Avoid red patrols. The green pack restores health.");
    }
    ImGui::Spacing();
    const float available = ImGui::GetContentRegionAvail().x;
    const float gap = ImGui::GetStyle().ItemSpacing.x;
    const bool pair =
        available >= gap + 2.0f * (ImGui::CalcTextSize("Restart").x + 2.0f * ImGui::GetStyle().FramePadding.x);
    const ImVec2 buttonSize(pair ? (available - gap) * 0.5f : -1.0f, 0.0f);
    if (ImGui::Button(m_paused ? "Resume" : "Pause", buttonSize))
    {
        if (m_paused)
            OnResume();
        else
            OnPause();
    }
    if (pair)
    {
        ImGui::SameLine();
    }
    if (ImGui::Button("Restart", buttonSize))
    {
        if (m_demo->Spawn() && m_paused)
        {
            m_paused = false;
            OnPause();
        }
    }
    if (!m_demo->GetLastError().empty())
    {
        ImGui::TextColored(errCol, "%s", m_demo->GetLastError().c_str());
    }

    ImGui::Separator();
    if (ImGui::CollapsingHeader("Visual scripts"))
    {
        if (ImGui::Button("Hot reload", ImVec2(-1, 0)))
        {
            m_demo->ReloadScripts();
        }
        ImGui::TextDisabled("Reload generated scripts and read graph metadata.");
        ImGui::Text("Active scripts  %u / %u", liveScripts, Spark::VisualScriptDemo::ExpectedEntityCount);
        ImGui::Text("Sound cues  %zu / %zu", m_loadedSoundCues.size(), Spark::VisualScriptDemo::SoundCues.size());
        ImGui::Text("Stage meshes  %zu", m_demo->GetLiveKitPropCount());
        for (const auto& graph : m_demo->GetGraphSummaries())
        {
            if (!ImGui::TreeNode(graph.className.c_str()))
            {
                continue;
            }
            if (graph.hasTopology)
            {
                ImGui::Text("%u nodes, %u wires", graph.nodeCount, graph.connectionCount);
                ImGui::Text("%u variables", graph.variableCount);
            }
            else
                ImGui::TextColored(warnCol, "Topology unavailable");
            ImGui::Text("%s, %u lines", graph.fileName.c_str(), graph.sourceLineCount);
            ImGui::Text("%u configured instance(s)", graph.configuredInstances);
            ImGui::TextColored(m_paused ? warnCol : okCol, "%s%s%s", graph.hasOnStart ? "OnStart" : "",
                               (graph.hasOnStart && graph.hasOnUpdate) ? " + " : "",
                               graph.hasOnUpdate ? "OnUpdate" : "");
            ImGui::TextUnformatted(graph.keyOperations.c_str());
            ImGui::TreePop();
        }
        if (!m_demo->GetReloadSummary().empty() && ImGui::TreeNode("Last migration"))
        {
            ImGui::TextUnformatted(m_demo->GetReloadSummary().c_str());
            ImGui::TreePop();
        }
    }

    if (world && ImGui::CollapsingHeader("Live entities"))
    {
        for (EntityID entity : m_demo->GetEntities())
        {
            if (!m_demo->Owns(entity))
            {
                continue;
            }
            const auto state = ReadScriptEntity(*world, entity);
            if (!state.valid)
            {
                continue;
            }
            ImGui::PushID(static_cast<int>(entity));
            if (ImGui::TreeNode("##actor", "%s", state.name.c_str()))
            {
                ImGui::Text("#%u   %s", static_cast<uint32_t>(entity),
                            state.hasScript ? state.className.c_str() : "No script");
                const bool hiddenPickup = state.hasTransform && state.position[1] <= -50.0f;
                ImGui::TextColored(hiddenPickup || !state.enabled ? warnCol : okCol, "%s",
                                   hiddenPickup ? "Collected / cooldown" : (state.enabled ? "Executing" : "Suspended"));
                if (state.hasTransform)
                    ImGui::Text("(%.1f, %.1f, %.1f)", state.position[0], state.position[1], state.position[2]);
                else
                    ImGui::TextDisabled("Global");
                if (state.hasHealth)
                {
                    ImGui::Text("%s %.0f / %.0f", state.name == "VS_GameManager" ? "Score" : "HP", state.health,
                                state.maxHealth);
                }
                if (state.hasAnimation)
                {
                    ImGui::Text("Clip %s", state.animation.c_str());
                }
                ImGui::TreePop();
            }
            ImGui::PopID();
        }
    }
    ImGui::PopTextWrapPos();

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
        if (!Spark::NativeDiagnostics::AudioLoadSound(audio, name, Spark::VisualScriptDemo::PathUtf8(path)))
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
            Spark::NativeDiagnostics::AudioUnloadSound(audio, name);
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

            // Spawn rejects a detached world before retiring the current scene.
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
                    if (!m_demo->Owns(entity))
                    {
                        continue;
                    }
                    const auto id = static_cast<uint32_t>(entity);
                    auto& world = *m_context->GetWorld();
                    float position[3], rotation[3], scale[3];
                    if (Spark::NativeDiagnostics::WorldGetEntityName(world, id) == "VS_Player" &&
                        Spark::NativeDiagnostics::WorldGetTransform(world, id, position, rotation, scale))
                    {
                        position[0] = x;
                        position[2] = z;
                        Spark::NativeDiagnostics::WorldSetTransform(world, id, position, rotation, scale);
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
        if (!m_demo->Owns(entity))
        {
            continue;
        }
        const auto state = ReadScriptEntity(*world, entity);
        if (!state.valid)
            continue;
        if (state.hasScript && state.enabled)
            ++liveScripts;
        if (state.name == "VS_Player" && state.hasHealth)
            playerHealth = state.health;
        else if (state.name == "VS_GameManager" && state.hasHealth)
            score = state.health;
        else if (state.name.starts_with("VS_Coin_") && state.hasTransform && state.position[1] > -50.0f)
            ++remainingCoins;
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
