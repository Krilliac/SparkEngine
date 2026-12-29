/**
 * @file Main.cpp
 * @brief SparkGamePlatformer DLL - IModule implementation and exports
 *
 * Implements the SparkGamePlatformerModule class and exports the CreateModule/
 * DestroyModule factory functions for the engine's ModuleManager.
 */

#include "SparkGamePlatformer.h"
#include "PlatformerEngineSystems.h"
#include "PlatformerLevelFlow.h"
#include "Player/PlatformerPlayerController.h"
#include "Player/PlatformerRouteRunner.h"
#include "Level/PlatformerLevelSystem.h"
#include "Collectible/PlatformerCollectibleSystem.h"
#include "Hazard/PlatformerHazardSystem.h"
#include "Checkpoint/PlatformerCheckpointSystem.h"
#include "Camera/PlatformerCameraSystem.h"
#include "Engine/ECS/Components.h"
#include "Engine/ECS/Components/GameplayComponents.h"
#include "Engine/ECS/Components/PhysicsComponents.h"

#include <Spark/IStateValidation.h>
#include <Spark/ModuleDllMain.h>
#include <Spark/ModuleLog.h>

#ifdef SPARK_HAS_IMGUI
#include <Spark/UiTheme.h>
#include <imgui.h>
#endif

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <format>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// =============================================================================
// Module exports
// =============================================================================

SPARK_IMPLEMENT_MODULE(SparkGamePlatformerModule)

// =============================================================================
// SparkGamePlatformerModule implementation
// =============================================================================

SparkGamePlatformerModule::SparkGamePlatformerModule() = default;

SparkGamePlatformerModule::~SparkGamePlatformerModule()
{
    OnUnload();
}

Spark::ModuleInfo SparkGamePlatformerModule::GetModuleInfo() const
{
    Spark::ModuleInfo info{};
    info.name = "Spark Platformer - Engine Showcase";
    info.version = "1.0.0";
    info.sdkVersion = SPARK_SDK_VERSION;
    info.loadOrder = 1004;
    return info;
}

bool SparkGamePlatformerModule::OnLoad(Spark::IEngineContext* context)
{
    if (!context)
        return false;

    m_context = context;

    Spark::ModuleLog::Info(context, "[Platformer] Loading Spark Platformer module (7 subsystems)...");

    // Initialize level system first (provides platform/spawn data to other systems)
    m_levelSystem = std::make_unique<Platformer::PlatformerLevelSystem>();
    if (!m_levelSystem->Initialize(context))
    {
        Spark::ModuleLog::Error(context, "[Platformer] Failed to initialize level system");
        OnUnload();
        return false;
    }

    // Initialize checkpoint system (needs level data for placement)
    m_checkpointSystem = std::make_unique<Platformer::PlatformerCheckpointSystem>();
    if (!m_checkpointSystem->Initialize(context))
    {
        Spark::ModuleLog::Error(context, "[Platformer] Failed to initialize checkpoint system");
        OnUnload();
        return false;
    }

    // Initialize player controller (movement, jumping, abilities)
    m_playerController = std::make_unique<Platformer::PlatformerPlayerController>();
    if (!m_playerController->Initialize(context, m_checkpointSystem.get(), m_levelSystem.get()))
    {
        Spark::ModuleLog::Error(context, "[Platformer] Failed to initialize player controller");
        OnUnload();
        return false;
    }

    // Initialize collectible system (coins, gems, stars, power-ups)
    m_collectibleSystem = std::make_unique<Platformer::PlatformerCollectibleSystem>();
    if (!m_collectibleSystem->Initialize(context))
    {
        Spark::ModuleLog::Error(context, "[Platformer] Failed to initialize collectible system");
        OnUnload();
        return false;
    }

    // Initialize hazard system (spikes, lava, crushers, sawblades)
    m_hazardSystem = std::make_unique<Platformer::PlatformerHazardSystem>();
    if (!m_hazardSystem->Initialize(context))
    {
        Spark::ModuleLog::Error(context, "[Platformer] Failed to initialize hazard system");
        OnUnload();
        return false;
    }

    // Initialize camera system (third-person follow)
    m_cameraSystem = std::make_unique<Platformer::PlatformerCameraSystem>();
    if (!m_cameraSystem->Initialize(context))
    {
        Spark::ModuleLog::Error(context, "[Platformer] Failed to initialize camera system");
        OnUnload();
        return false;
    }

    // Wire engine subsystems (audio, events, save, destruction, replay, coroutines, localization)
    m_engineSystems = std::make_unique<Platformer::PlatformerEngineSystems>();
    const Platformer::PlatformerProgressSystems progressSystems{m_levelSystem.get(), m_collectibleSystem.get(),
                                                                m_checkpointSystem.get(), m_playerController.get()};
    if (!m_engineSystems->Initialize(context, progressSystems))
    {
        Spark::ModuleLog::Error(context, "[Platformer] Failed to initialize engine systems");
        OnUnload();
        return false;
    }

    m_levelFlow = std::make_unique<Platformer::PlatformerLevelFlow>(
        *m_levelSystem, *m_playerController, *m_collectibleSystem, *m_hazardSystem, *m_checkpointSystem);
    if (!LoadPlayableLevel(0))
    {
        Spark::ModuleLog::Error(context, "[Platformer] Failed to start the first playable level");
        OnUnload();
        return false;
    }

    RegisterConsoleCommands();

    // Register Platformer-specific state validation rules
    Spark::IStateValidation* stateRules = m_context->GetStateValidation();
    const bool stateRulesRegistered =
        stateRules != nullptr &&
        stateRules->AddRule("Platformer.DeadEntityPhysics", "Platformer", Spark::StateViolationSeverity::Warning,
                            [](World& w, std::vector<Spark::StateViolation>& out)
                            {
                                for (auto entity : w.GetEntitiesWith<HealthComponent, RigidBodyComponent>())
                                {
                                    auto* h = w.GetComponent<HealthComponent>(entity);
                                    auto* rb = w.GetComponent<RigidBodyComponent>(entity);
                                    if (h && rb && h->isDead && rb->type == RigidBodyComponent::Type::Dynamic)
                                    {
                                        float speedSq = rb->linearVelocity.x * rb->linearVelocity.x +
                                                        rb->linearVelocity.z * rb->linearVelocity.z;
                                        if (speedSq > 4.0f)
                                        {
                                            out.push_back({"Platformer.DeadEntityPhysics",
                                                           static_cast<uint32_t>(entity),
                                                           "Dead platformer entity still moving horizontally",
                                                           Spark::StateViolationSeverity::Warning});
                                        }
                                    }
                                }
                            });
    if (!stateRulesRegistered)
    {
        Spark::ModuleLog::Warn(m_context, "[Platformer] Host refused the Platformer state-validation rules");
    }

    m_initialized = true;
    Spark::ModuleLog::Info(context, "[Platformer] Spark Platformer module loaded successfully (7 subsystems)");
    Spark::ModuleLog::Info(context, "[Platformer] Levels: {} | Collectibles: {} | Hazards: {} | Checkpoints: {}",
                           m_levelSystem->GetLevelCount(), m_collectibleSystem->GetTotalCollectibleCount(),
                           m_hazardSystem->GetHazardCount(), m_checkpointSystem->GetCheckpointCount());
    Spark::ModuleLog::Info(
        context, "[Platformer] Controls: A/D move, Shift run, Space jump, E dash, Ctrl ground pound, R respawn");
    return true;
}

bool SparkGamePlatformerModule::LoadPlayableLevel(uint32_t index)
{
    return m_levelFlow && m_levelFlow->StartLevel(index);
}

void SparkGamePlatformerModule::OnUnload()
{
    if (!m_initialized && !m_context && !m_levelSystem && !m_checkpointSystem && !m_playerController &&
        !m_collectibleSystem && !m_hazardSystem && !m_cameraSystem && !m_engineSystems && !m_levelFlow &&
        !m_routeRunner)
        return;

    // Validation callbacks are std::functions implemented in this DLL. Drop
    // them before the module image is unmapped during hot unload/reload.
    if (Spark::IStateValidation* stateRules = m_context ? m_context->GetStateValidation() : nullptr)
    {
        stateRules->RemoveRulesByCategory("Platformer");
    }

    // Command handlers are std::functions in this DLL too, and they reference the systems torn down below.
    if (Spark::IConsole* console = m_context ? m_context->GetConsole() : nullptr)
    {
        for (const std::string& name : m_consoleCommands)
        {
            console->UnregisterCommand(name);
        }
    }
    m_consoleCommands.clear();

    Spark::ModuleLog::Info(m_context, "[Platformer] Unloading Spark Platformer module...");

    // Shutdown in reverse initialization order; the flow and runner only reference the systems below.
    m_routeRunner.reset();
    m_levelFlow.reset();
    if (m_engineSystems)
    {
        m_engineSystems->Shutdown();
        m_engineSystems.reset();
    }
    if (m_cameraSystem)
    {
        m_cameraSystem->Shutdown();
        m_cameraSystem.reset();
    }
    if (m_hazardSystem)
    {
        m_hazardSystem->Shutdown();
        m_hazardSystem.reset();
    }
    if (m_collectibleSystem)
    {
        m_collectibleSystem->Shutdown();
        m_collectibleSystem.reset();
    }
    if (m_playerController)
    {
        m_playerController->Shutdown();
        m_playerController.reset();
    }
    if (m_checkpointSystem)
    {
        m_checkpointSystem->Shutdown();
        m_checkpointSystem.reset();
    }
    if (m_levelSystem)
    {
        m_levelSystem->Shutdown();
        m_levelSystem.reset();
    }

    Spark::ModuleLog::Info(m_context, "[Platformer] Spark Platformer module unloaded");
    m_context = nullptr;
    m_initialized = false;
}

void SparkGamePlatformerModule::OnUpdate(float deltaTime)
{
    if (!m_initialized || m_paused || !std::isfinite(deltaTime) || deltaTime <= 0.0f)
        return;

    if (m_levelFlow->StepFrame(deltaTime).goalReached)
        Spark::ModuleLog::Info(m_context, "[Platformer] Goal reached. Use platformer_next to continue.");

    m_cameraSystem->Update(deltaTime, m_playerController->GetPlayerPosition());
    m_engineSystems->Update(deltaTime);
}

void SparkGamePlatformerModule::OnFixedUpdate(float fixedDeltaTime)
{
    if (!m_initialized || m_paused || !std::isfinite(fixedDeltaTime) || fixedDeltaTime <= 0.0f)
        return;

    if (m_routeRunner)
    {
        m_routeRunner->Drive(*m_levelSystem, *m_playerController);
    }
    m_levelFlow->StepFixed(fixedDeltaTime);
}

void SparkGamePlatformerModule::OnRender()
{
    if (!m_initialized)
        return;

    m_levelSystem->Render();
    m_collectibleSystem->Render();
    m_hazardSystem->Render();
    m_playerController->Render();
}

void SparkGamePlatformerModule::OnResize(int width, int height)
{
    (void)width;
    (void)height;
}

void SparkGamePlatformerModule::OnPause()
{
    m_paused = true;
}

void SparkGamePlatformerModule::OnResume()
{
    m_paused = false;
}

void SparkGamePlatformerModule::OnImGui()
{
    if (!m_initialized)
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
        const ImVec2 initSz(px(400.0f), px(390.0f));
        ImGui::SetNextWindowSize(initSz, ImGuiCond_FirstUseEver);
    }

    if (ImGui::Begin("Platformer Arcade & Movement HUD"))
    {
        const ImVec4 accentCol =
            ImGui::ColorConvertU32ToFloat4(Spark::Ui::Sdk::Color(UiRole::Accent, Spark::Ui::Sdk::kFallbackWarning));
        const ImVec4 okCol =
            ImGui::ColorConvertU32ToFloat4(Spark::Ui::Sdk::Color(UiRole::Success, Spark::Ui::Sdk::kFallbackSuccess));
        const ImVec4 warnCol =
            ImGui::ColorConvertU32ToFloat4(Spark::Ui::Sdk::Color(UiRole::Warning, Spark::Ui::Sdk::kFallbackWarning));
        const ImVec4 errCol =
            ImGui::ColorConvertU32ToFloat4(Spark::Ui::Sdk::Color(UiRole::Error, Spark::Ui::Sdk::kFallbackError));

        const uint32_t levelIdx = m_levelSystem ? m_levelSystem->GetCurrentLevelIndex() : 0u;
        const size_t totalLevels = m_levelSystem ? m_levelSystem->GetLevelCount() : 0u;
        const float timerSec = m_levelSystem ? m_levelSystem->GetLevelTimer() : 0.0f;
        const int mins = static_cast<int>(timerSec) / 60;
        const float secs = timerSec - static_cast<float>(mins * 60);

        ImGui::TextColored(accentCol, "STAGE %u / %zu", levelIdx + 1u, totalLevels);
        ImGui::SameLine();
        ImGui::Text("  TIME %02d:%05.2f", mins, secs);
        if (m_routeRunner)
        {
            ImGui::SameLine();
            ImGui::TextColored(okCol, " [AUTOPLAY]");
        }

        // Lives & collectibles bar
        const int lives = m_playerController ? m_playerController->GetLives() : 0;
        std::string lifePips;
        for (int i = 0; i < Platformer::PlatformerPlayerController::MAX_LIVES; ++i)
        {
            if (i < lives)
                lifePips += "[+]";
            else if (i < Platformer::PlatformerPlayerController::DEFAULT_LIVES)
                lifePips += "[ ]";
        }
        ImGui::TextColored(lives <= 1 ? errCol : okCol, "LIVES %d/%d  %s", lives,
                           Platformer::PlatformerPlayerController::MAX_LIVES, lifePips.c_str());

        if (m_collectibleSystem && m_checkpointSystem)
        {
            const auto stats = m_collectibleSystem->GetCurrentLevelStats();
            ImGui::Text("Coins %d/%d  |  Gems %d/%d  |  Stars %d/%d  |  Checkpoints %zu", stats.collectedCoins,
                        stats.totalCoins, stats.collectedGems, stats.totalGems, stats.collectedStars, stats.totalStars,
                        m_checkpointSystem->GetActivatedCount());
            ImGui::TextColored(stats.Remaining() == 0 ? okCol : accentCol, "Keys %d/%d  |  Level pickups left: %d",
                               stats.collectedKeys, stats.totalKeys, stats.Remaining());
        }

        ImGui::Separator();

        // Jump-feel & physics telemetry (coyote time, jump buffer, dash cooldown, velocity)
        if (m_playerController)
        {
            const auto pos = m_playerController->GetPlayerPosition();
            const auto vel = m_playerController->GetPlayerVelocity();
            const bool grounded = m_playerController->IsGrounded();

            ImGui::Text("State:");
            ImGui::SameLine();
            ImGui::TextColored(grounded ? okCol : warnCol, "%s", m_playerController->GetStateString().c_str());
            ImGui::SameLine();
            ImGui::Text("(%s%s)", grounded ? "GROUNDED" : "AIRBORNE",
                        m_playerController->IsTouchingWall() ? " | WALL" : "");

            ImGui::Text("Pos (%.1f, %.1f)  |  Vel (vx %.1f, vy %.1f m/s)  |  Facing %s", pos.x, pos.y, vel.x, vel.y,
                        m_playerController->GetFacingDirection() >= 0.0f ? "Right ->" : "<- Left");

            const ImVec2 feelBarSz(px(210.0f), px(15.0f));
            const float coyoteMax = std::max(0.001f, m_playerController->GetCoyoteTimeWindow());
            const float coyoteRem = std::max(0.0f, m_playerController->GetCoyoteTimer());
            const float coyoteFrac = grounded ? 1.0f : std::clamp(coyoteRem / coyoteMax, 0.0f, 1.0f);
            char coyoteTxt[48];
            std::snprintf(coyoteTxt, sizeof(coyoteTxt), grounded ? "Coyote Ready (%.0f ms)" : "Coyote %.0f ms",
                          (grounded ? coyoteMax : coyoteRem) * 1000.0f);
            ImGui::PushStyleColor(ImGuiCol_PlotHistogram, coyoteFrac > 0.0f ? okCol : warnCol);
            ImGui::ProgressBar(coyoteFrac, feelBarSz, coyoteTxt);
            ImGui::PopStyleColor();

            const float bufMax = std::max(0.001f, m_playerController->GetJumpBufferWindow());
            const float bufRem = std::max(0.0f, m_playerController->GetJumpBufferTimer());
            char bufTxt[48];
            std::snprintf(bufTxt, sizeof(bufTxt), "Jump Buffer %.0f ms", bufRem * 1000.0f);
            ImGui::ProgressBar(std::clamp(bufRem / bufMax, 0.0f, 1.0f), feelBarSz, bufTxt);

            const auto& ab = m_playerController->GetAbilities();
            if (ab.dash)
            {
                const float cdMax = std::max(0.001f, m_playerController->GetDashCooldownDuration());
                const float cdRem = std::max(0.0f, m_playerController->GetDashCooldownTimer());
                const float readyFrac = 1.0f - std::clamp(cdRem / cdMax, 0.0f, 1.0f);
                char dashTxt[48];
                std::snprintf(dashTxt, sizeof(dashTxt), cdRem > 0.0f ? "Dash CD %.2fs" : "Dash READY [E]", cdRem);
                ImGui::ProgressBar(readyFrac, feelBarSz, dashTxt);
            }

            // Ability badges
            ImGui::TextDisabled("Unlocks:");
            ImGui::SameLine();
            ImGui::TextColored(ab.doubleJump ? okCol : warnCol, "[2xJump:%s]", ab.doubleJump ? "ON" : "--");
            ImGui::SameLine();
            ImGui::TextColored(ab.wallJump ? okCol : warnCol, "[Wall:%s]", ab.wallJump ? "ON" : "--");
            ImGui::SameLine();
            ImGui::TextColored(ab.dash ? okCol : warnCol, "[Dash:%s]", ab.dash ? "ON" : "--");
            ImGui::SameLine();
            ImGui::TextColored(ab.groundPound ? okCol : warnCol, "[Pound:%s]", ab.groundPound ? "ON" : "--");

            if (m_playerController->IsInvincible() || m_playerController->HasShield() ||
                m_playerController->GetSpeedBoostTimer() > 0.0f || m_playerController->IsMagnetActive() ||
                m_playerController->GetGhostTimer() > 0.0f)
            {
                ImGui::Separator();
                if (m_playerController->IsInvincible())
                    ImGui::TextColored(warnCol, "Invincible %.1fs", m_playerController->GetInvincibilityTimer());
                if (m_playerController->HasShield())
                    ImGui::TextColored(okCol, "Shield %.1fs", m_playerController->GetShieldTimer());
                if (m_playerController->GetSpeedBoostTimer() > 0.0f)
                    ImGui::TextColored(okCol, "Speed Boost %.1fs", m_playerController->GetSpeedBoostTimer());
                if (m_playerController->IsMagnetActive())
                    ImGui::TextColored(accentCol, "Coin Magnet %.1fs", m_playerController->GetMagnetTimer());
                if (m_playerController->GetGhostTimer() > 0.0f)
                    ImGui::TextDisabled("Ghost %.1fs", m_playerController->GetGhostTimer());
            }
        }

        ImGui::Separator();
        if (ImGui::Button("Respawn"))
            m_playerController->Respawn();
        ImGui::SameLine();
        if (ImGui::Button("Restart Stage"))
            LoadPlayableLevel(levelIdx);
        ImGui::SameLine();
        if (levelIdx + 1u < totalLevels && ImGui::Button("Next Stage"))
            LoadPlayableLevel(levelIdx + 1u);

        if (ImGui::CollapsingHeader("Subsystem Diagnostics"))
        {
            m_playerController->RenderDebugUI();
            m_levelSystem->RenderDebugUI();
            m_collectibleSystem->RenderDebugUI();
            m_hazardSystem->RenderDebugUI();
            m_checkpointSystem->RenderDebugUI();
            m_cameraSystem->RenderDebugUI();
        }
    }
    ImGui::End();
#endif
}

void SparkGamePlatformerModule::RegisterConsoleCommands()
{
    Spark::IConsole* host = m_context->GetConsole();
    if (!host)
    {
        Spark::ModuleLog::Warn(m_context, "[Platformer] Host has no console; Platformer commands are unavailable");
        return;
    }
    // Remember each accepted name so OnUnload removes exactly what this module registered.
    auto registerCommand = [this, host](std::string_view name, Spark::IConsole::CommandHandler handler)
    {
        if (host->RegisterCommand(name, std::move(handler), "", "Platformer", ""))
        {
            m_consoleCommands.emplace_back(name);
        }
        else
        {
            Spark::ModuleLog::Warn(m_context, "[Platformer] Console command '{}' was not registered", name);
        }
    };

    registerCommand("platformer_status",
                    [this](const std::vector<std::string>&) -> std::string
                    {
                        if (!m_levelSystem)
                            return "Platformer module not initialized";

                        std::string status = "=== Spark Platformer Status ===\n";
                        status += "Current Level: " + std::to_string(m_levelSystem->GetCurrentLevelIndex()) + "\n";
                        status += "Total Levels: " + std::to_string(m_levelSystem->GetLevelCount()) + "\n";
                        status += "Player State: " + m_playerController->GetStateString() + "\n";
                        status += "Lives: " + std::to_string(m_playerController->GetLives()) + "\n";
                        status += "Coins: " + std::to_string(m_collectibleSystem->GetCoinsCollected()) + "\n";
                        status += "Stars: " + std::to_string(m_collectibleSystem->GetStarsCollected()) + "\n";
                        status += "Checkpoints: " + std::to_string(m_checkpointSystem->GetActivatedCount()) + "\n";
                        status += "Level pickups left: " +
                                  std::to_string(m_collectibleSystem->GetCurrentLevelStats().Remaining()) + "\n";
                        status += std::format("Level time: {:.2f}\n", m_levelSystem->GetLevelTimer());
                        return status;
                    });

    // Automated player for packaged runs: the level 0 route runner drives the controller's input API each
    // fixed step, and the controller stops polling the (idle) keyboard while it does.
    registerCommand("platformer_autoplay",
                    [this](const std::vector<std::string>& args) -> std::string
                    {
                        if (args.size() != 1 || (args[0] != "on" && args[0] != "off"))
                        {
                            return "Usage: platformer_autoplay on|off";
                        }
                        if (args[0] == "off")
                        {
                            m_routeRunner.reset();
                            m_playerController->SetExternalInputDriven(false);
                            m_playerController->SetMovementInput(0.0f);
                            m_playerController->SetJumpInput(false);
                            return "Autoplay off";
                        }
                        if (m_levelSystem->GetCurrentLevelIndex() != Platformer::PlatformerRouteRunner::kRouteLevel)
                        {
                            return "Autoplay follows the level 0 route only; load it with platformer_level 0";
                        }
                        m_routeRunner = std::make_unique<Platformer::PlatformerRouteRunner>();
                        m_playerController->SetExternalInputDriven(true);
                        return "Autoplay on (level 0 route)";
                    });

    registerCommand("platformer_levels", [this](const std::vector<std::string>&) -> std::string
                    { return m_levelSystem->GetLevelListString(); });

    registerCommand("platformer_player", [this](const std::vector<std::string>&) -> std::string
                    { return m_playerController->GetPlayerStatusString(); });

    registerCommand("platformer_level",
                    [this](const std::vector<std::string>& args) -> std::string
                    {
                        if (args.empty())
                            return "Usage: platformer_level <index>";
                        uint32_t idx;
                        try
                        {
                            idx = static_cast<uint32_t>(std::stoi(args[0]));
                        }
                        catch (const std::exception&)
                        {
                            return "Invalid level index: " + args[0];
                        }
                        return LoadPlayableLevel(idx) ? "Level " + std::to_string(idx) + " loaded"
                                                      : "Failed to load level";
                    });

    registerCommand("platformer_next",
                    [this](const std::vector<std::string>&) -> std::string
                    {
                        const uint32_t next = m_levelSystem->GetCurrentLevelIndex() + 1;
                        if (next >= m_levelSystem->GetLevelCount())
                            return "All platformer levels completed";
                        return LoadPlayableLevel(next) ? "Advanced to level " + std::to_string(next)
                                                       : "Next level is still locked";
                    });

    registerCommand("platformer_restart",
                    [this](const std::vector<std::string>&) -> std::string
                    {
                        const uint32_t current = m_levelSystem->GetCurrentLevelIndex();
                        return LoadPlayableLevel(current) ? "Level restarted" : "Failed to restart level";
                    });

    registerCommand("platformer_respawn",
                    [this](const std::vector<std::string>&) -> std::string
                    {
                        m_playerController->Respawn();
                        return "Player respawned at last checkpoint";
                    });

    registerCommand("platformer_collectibles", [this](const std::vector<std::string>&) -> std::string
                    { return m_collectibleSystem->GetCollectionString(); });

    // --- Engine system commands ---

    registerCommand("plat_save",
                    [this](const std::vector<std::string>& args) -> std::string
                    {
                        std::string slot = args.empty() ? "plat_slot1" : args[0];
                        return m_engineSystems->SaveProgress(slot) ? "Saved to " + slot : "Save failed";
                    });

    registerCommand("plat_load",
                    [this](const std::vector<std::string>& args) -> std::string
                    {
                        std::string slot = args.empty() ? "plat_slot1" : args[0];
                        return m_engineSystems->LoadProgress(slot) ? "Loaded from " + slot : "Load failed";
                    });

    registerCommand("plat_replay_start",
                    [this](const std::vector<std::string>&) -> std::string
                    {
                        m_engineSystems->StartReplayRecording();
                        return "Replay recording started";
                    });

    registerCommand("plat_replay_stop",
                    [this](const std::vector<std::string>&) -> std::string
                    {
                        m_engineSystems->StopReplayRecording();
                        return "Replay recording stopped and saved";
                    });

    registerCommand("plat_ghost",
                    [this](const std::vector<std::string>&) -> std::string
                    {
                        m_engineSystems->ToggleGhostPlayback();
                        return "Ghost playback toggled";
                    });
}
