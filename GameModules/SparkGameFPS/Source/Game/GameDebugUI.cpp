/**
 * @file GameDebugUI.cpp
 * @brief Live status, editor controls and the developer arena autopilot for the playable Spark Arena example
 */

#include "Game.h"

#include <Spark/SparkEngineCamera.h>
#include "Player.h"
#include "ProgressionSystem.h"
#include "WaveSpawner.h"
#include "Projectiles/WeaponStats.h"

#ifdef SPARK_HAS_IMGUI
#include <Spark/UiTheme.h>
#include <imgui.h>
#endif

#include <iomanip>
#include <sstream>

namespace
{
    const char* RoundStateToString(Spark::RoundState state)
    {
        switch (state)
        {
        case Spark::RoundState::WaitingForPlayers:
            return "Waiting";
        case Spark::RoundState::Countdown:
            return "Countdown";
        case Spark::RoundState::InProgress:
            return "In progress";
        case Spark::RoundState::RoundEnd:
            return "Round complete";
        case Spark::RoundState::MatchEnd:
            return "Match complete";
        default:
            return "Unknown";
        }
    }

    const char* WaveStateToString(Spark::WaveState state)
    {
        switch (state)
        {
        case Spark::WaveState::Idle:
            return "Idle";
        case Spark::WaveState::Countdown:
            return "Countdown";
        case Spark::WaveState::Spawning:
            return "Spawning";
        case Spark::WaveState::InProgress:
            return "In progress";
        case Spark::WaveState::Completed:
            return "Completed";
        case Spark::WaveState::Failed:
            return "Failed";
        default:
            return "Unknown";
        }
    }
} // namespace

std::string Game::GetStatusString() const
{
    std::ostringstream status;
    status << "=== Spark Arena ===\n";

    if (m_gameMode)
    {
        const auto& rules = m_gameMode->GetRules();
        status << "Mode: " << Spark::GameMode::GameModeTypeToString(rules.type) << " | Round "
               << m_gameMode->GetCurrentRound() << '/' << rules.roundLimit << " | "
               << RoundStateToString(m_gameMode->GetRoundState()) << '\n';
    }

    if (m_waveSpawner)
    {
        status << "Wave: " << m_waveSpawner->GetCurrentWave() << '/' << m_waveSpawner->GetTotalWaves() << " | "
               << WaveStateToString(m_waveSpawner->GetState()) << " | Enemies alive: " << GetAliveEnemyCount() << '\n';
    }

    if (m_player)
    {
        status << std::fixed << std::setprecision(0);
        status << "Player: " << m_player->GetClassName() << " | HP " << m_player->GetHealth() << '/'
               << m_player->GetMaxHealth() << " | Armor " << m_player->GetArmor() << " | Shield "
               << m_player->GetShield() << '\n';
        status << "Weapon: " << WeaponTypeToString(m_player->GetCurrentWeaponType()) << " | Ammo "
               << m_player->GetCurrentAmmo() << '\n';
    }

    if (m_camera && m_player)
    {
        const auto camera = m_camera->GetPosition();
        const auto player = m_player->GetPosition();
        status << std::fixed << std::setprecision(1);
        status << "Camera/Player XZ: (" << camera.x << ", " << camera.z << ") / (" << player.x << ", " << player.z
               << ")\n";
    }

    if (m_progression)
    {
        status << "Level " << m_progression->GetLevel() << " | XP " << m_progression->GetCurrentXP() << '/'
               << m_progression->GetXPToNextLevel() << '\n';
    }

    if (m_gameMode && m_respawnSystem)
    {
        status << m_arenaAutopilot.FormatLoopLine(*m_gameMode, *m_respawnSystem) << '\n';
    }

    status << "SDK services: " << (m_engineSystemsInitialized ? "wired" : "legacy/minimal")
           << " | Quicksave: " << (m_saveSystemReady ? "available" : "unavailable")
           << " | Rendering: " << (m_renderingEnabled ? "on" : "off (no D3D11 device)")
           << " | Time scale: " << std::fixed << std::setprecision(2) << m_timeScale << "x | "
           << (m_isPaused ? "Paused" : "Running");
    return status.str();
}

bool Game::SetArenaAutopilot(bool enabled)
{
    if (!m_player || !m_camera || !m_input || !m_gameMode || !m_respawnSystem)
    {
        return false;
    }
    if (enabled && !m_arenaAutopilot.IsEnabled())
    {
        m_arenaAutopilot.Enable(m_player->GetPosition());
    }
    else if (!enabled)
    {
        m_arenaAutopilot.Disable(*m_input);
    }
    return true;
}

void Game::UpdateArenaAutopilot(float dt)
{
    if (!m_arenaAutopilot.IsEnabled() || !m_player || !m_camera || !m_input || !m_gameMode || !m_respawnSystem)
    {
        return;
    }

    m_arenaAutopilotTargets.clear();
    for (const Enemy* enemy : m_enemies)
    {
        if (enemy && enemy->IsActive() && enemy->IsAlive())
        {
            m_arenaAutopilotTargets.push_back(enemy->GetPosition());
        }
    }

    const SparkFPS::ArenaView view{m_player->GetPosition(), m_player->IsAlive(), m_arenaAutopilotTargets};
    if (!m_arenaAutopilot.Step(*m_gameMode, *m_respawnSystem, *m_camera, *m_input, view, dt))
    {
        return;
    }

    // The same calls the R key and the left mouse button make in Player::HandleInput.
    if (m_player->GetCurrentAmmo() <= 0)
    {
        m_player->StartReload();
    }
    else
    {
        m_player->Fire();
    }
}

void Game::RenderHUD()
{
    if (!m_hudSystem)
    {
        return;
    }
    m_hudSystem->RenderImGui(this, m_waveSpawner.get(), m_gameMode.get(), m_progression.get(), m_lootSystem.get(),
                             m_respawnSystem.get(), m_classSystem.get(), m_isPaused);
}

void Game::RenderDebugUI()
{
    // Developer panel (autopilot, survival restart, raw status): it follows the
    // developer-command policy in Console/FPSConsolePolicy.h, so a Shipping
    // build without ENABLE_DEVCOMMANDS_IN_SHIPPING draws no overlay over play.
#if defined(SPARK_HAS_IMGUI) && (defined(SPARK_DEVCOMMANDS_IN_SHIPPING) || !defined(SPARK_BUILD_SHIPPING))
    // Its own window, collapsed in the top-left corner on first use. Without a Begin
    // the panel landed in ImGui's implicit "Debug" window (400x400 at 60,60), which
    // covered the play area that FPSVisibleFrame_AuthoredAndFallback samples.
    // Expanding it is one click; the F-key shortcuts below work either way. It does
    // not take focus on appearing, so it never captures the game's keyboard input.
    const auto* runtimeBlock = Spark::Ui::Sdk::Runtime();
    const float uiScale = (runtimeBlock != nullptr && runtimeBlock->scale > 0.0f) ? runtimeBlock->scale : 1.0f;
    const float cornerPad = 8.0f * uiScale;
    const float btnSpacing = 6.0f * uiScale;
    ImGui::SetNextWindowPos(ImVec2(cornerPad, cornerPad), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowCollapsed(true, ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Spark Arena", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoFocusOnAppearing))
    {
        ImGui::End();
        return;
    }

    const std::string status = GetStatusString();
    ImGui::TextUnformatted(status.c_str());
    ImGui::Separator();

    Spark::Ui::Sdk::PushSuccessButton();
    if (ImGui::Button("Start / Restart Survival"))
    {
        StartWaves();
    }
    Spark::Ui::Sdk::PopSuccessButton();

    ImGui::SameLine(0.0f, btnSpacing);
    if (ImGui::Button(m_isPaused ? "Resume" : "Pause"))
    {
        if (m_isPaused)
        {
            Resume();
        }
        else
        {
            Pause();
        }
    }

    if (ImGui::Button("Previous Class"))
    {
        CyclePrevClass();
    }
    ImGui::SameLine(0.0f, btnSpacing);
    if (ImGui::Button("Next Class"))
    {
        CycleNextClass();
    }

    ImGui::TextDisabled("F2: quicksave | F3: quickload | F11: start survival | TAB: summary");
    ImGui::TextDisabled("F5-F10: choose class | [ / ]: cycle class | V: enter vehicle");
    ImGui::End();
#endif
}
