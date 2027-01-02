/**
 * @file PlayControlPanel.cpp
 * @brief Out-of-process play-testing controls implementation.
 *
 * Contains: lifecycle (Initialize/Update/Render/Shutdown) and ImGui rendering
 * (RenderPlayBar, RenderQuickConnect, RenderStatus, RoleLabel). Launch actions
 * and instance bookkeeping live in PlayControlLaunch.cpp.
 */

#include "PlayControlPanel.h"
#include "GameModuleSelectorPanel.h"
#include "../Core/EditorIcons.h"
#include "Core/ProjectManager.h"
#include "../Utils/EditorLaunchContext.h"
#include "../Utils/EditorProcessLaunch.h"
#include "Utils/LogMacros.h"
#include <imgui.h>
#include <algorithm>
#include <filesystem>
#include "SparkUI/Runtime.h"
#include "SparkUI/Widgets.h"
#ifdef _WIN32
#include <windows.h>
#endif

namespace SparkEditor
{

    PlayControlPanel::PlayControlPanel() : EditorPanel("Play Control", "PlayControl") {}

    PlayControlPanel::~PlayControlPanel() = default;

    bool PlayControlPanel::Initialize()
    {
        SPARK_LOG_INFO(Spark::LogCategory::Editor, "PlayControlPanel initialized");
        m_isInitialized = true;
        const std::filesystem::path initialLog = LaunchContext::ResolveContextFile(
            LaunchContext::PathFromUtf8(ProjectManager::GetActiveProjectPath()),
            LaunchContext::PathFromUtf8(GetEditorExecutableDirectory()), "exec_audit.log");
        m_logPath = initialLog;
        return true;
    }

    void PlayControlPanel::Update(float deltaTime)
    {
        PollInstances();

        // Project selection can change after panels are initialized. When no
        // process is alive, keep the displayed audit tail aligned with the next
        // launch context; active launches retain the directory they started in.
        const bool hasLiveInstance = std::any_of(m_instances.begin(), m_instances.end(),
                                                 [](const RunningInstance& instance) { return instance.alive; });
        if (!IsProjectRunning() && !hasLiveInstance)
        {
            const auto editorDirectory = LaunchContext::PathFromUtf8(GetEditorExecutableDirectory());
            const std::filesystem::path modulePath =
                m_gameModuleSelector ? LaunchContext::PathFromUtf8(m_gameModuleSelector->GetLaunchSelectionPath())
                                     : std::filesystem::path{};
#ifdef _WIN32
            const std::filesystem::path engineExecutable = editorDirectory / "SparkEngine.exe";
#else
            const std::filesystem::path engineExecutable = editorDirectory / "SparkEngine";
#endif
            const std::filesystem::path workingDirectory = LaunchContext::ResolveWorkingDirectory(
                LaunchContext::PathFromUtf8(ProjectManager::GetActiveProjectPath()), modulePath, engineExecutable);
            if (!workingDirectory.empty())
            {
                SetLaunchContextDirectory(workingDirectory);
            }
        }

        m_logPollTimer += deltaTime;
        if (m_logPollTimer >= 0.5f)
        {
            m_logPollTimer = 0.0f;
            RefreshLogTail();
        }
    }

    void PlayControlPanel::Render()
    {
        if (!BeginPanel())
        {
            EndPanel();
            return;
        }

        Spark::Ui::SubHeader("Project");
        if (m_projectProcess.IsRunning())
        {
            if (Spark::Ui::DangerButton(ICON_FA_STOP " Stop Project (Shift+F5)"))
            {
                StopProject();
            }
        }
        else
        {
            ImGui::TextWrapped("Press F5 to launch the open project with the current scene.");
        }
        if (!m_projectStatus.empty())
        {
            ImGui::PushTextWrapPos();
            Spark::Ui::StatusText(m_projectError ? Spark::Ui::Status::Error : Spark::Ui::Status::Neutral, "%s",
                                  m_projectStatus.c_str());
            ImGui::PopTextWrapPos();
        }
        ImGui::Separator();

        ImGui::TextWrapped("Manual launches run separately. In-editor play is not offered. "
                           "Shift+F5 leaves manual games and servers running.");
        RenderPlayBar();
        ImGui::Separator();
        RenderQuickConnect();
        ImGui::Separator();
        RenderStatus();

        EndPanel();
    }

    void PlayControlPanel::Shutdown()
    {
        // Only the F5 session belongs to the editor. Manual games and servers
        // remain independent on shutdown.
        if (m_projectProcess.IsRunning())
        {
            StopProject();
        }
        for (auto& inst : m_instances)
        {
            if (inst.processHandle)
            {
                CloseEditorProcessHandles(inst.processHandle, nullptr);
            }
            inst.processHandle = nullptr;
        }
        m_instances.clear();
    }

    const char* PlayControlPanel::RoleLabel(InstanceRole role)
    {
        switch (role)
        {
        case InstanceRole::Game:
            return "Game";
        case InstanceRole::Dedicated:
            return "Dedicated";
        case InstanceRole::Client:
            return "Client";
        default:
            return "?";
        }
    }

    // ============================================================================
    // Play bar
    // ============================================================================

    void PlayControlPanel::RenderPlayBar()
    {
        Spark::Ui::SubHeader("Manual launch");

        const bool hasSelector = m_gameModuleSelector != nullptr;
        const std::string selectedPath = hasSelector ? m_gameModuleSelector->GetLaunchSelectionPath() : std::string();
        const bool hasModule = !selectedPath.empty();

        if (!hasSelector)
        {
            Spark::Ui::StatusText(Spark::Ui::Status::Warning,
                                  "Game Module Selector not wired — cannot determine which module to launch.");
        }
        else if (!hasModule)
        {
            ImGui::TextDisabled(
                "Select a module in the Game Module Selector panel (radio button) to enable launching.");
        }
        else
        {
            ImGui::Text("Module: %s",
                        LaunchContext::PathToUtf8(LaunchContext::PathFromUtf8(selectedPath).stem()).c_str());
        }

        ImGui::BeginDisabled(!hasModule);

        if (ImGui::Button("Launch Game"))
        {
            LaunchGame();
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        {
            ImGui::SetTooltip("Windowed client, no scripted -exec.");
        }

        ImGui::SameLine();
        ImGui::SetNextItemWidth(Spark::Ui::Em(5.0f));
        ImGui::SliderInt("bots##DedicatedBots", &m_botCount, 0, 32);
        ImGui::SameLine();
        if (ImGui::Button("Launch Dedicated + Bots"))
        {
            LaunchDedicatedWithBots();
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        {
            ImGui::BeginTooltip();
            ImGui::TextUnformatted("Headless server. Writes a temp -exec cfg that runs\n"
                                   "'tf_dedicated' then 'tf_chaos <N>' at boot.");
            ImGui::EndTooltip();
        }

        ImGui::EndDisabled();

        if (!m_statusMessage.empty())
        {
            Spark::Ui::SecondaryText("%s", m_statusMessage.c_str());
        }
    }

    void PlayControlPanel::RenderQuickConnect()
    {
        Spark::Ui::SubHeader("Quick Connect");

        const bool hasSelector = m_gameModuleSelector != nullptr;
        const bool hasModule = hasSelector && !m_gameModuleSelector->GetLaunchSelectionPath().empty();

        ImGui::SetNextItemWidth(Spark::Ui::Em(12.0f));
        ImGui::InputText("host:port", m_quickConnectBuf, sizeof(m_quickConnectBuf));

        ImGui::SameLine();
        ImGui::BeginDisabled(!hasModule || m_quickConnectBuf[0] == '\0');
        if (ImGui::Button("Launch Client (Connecting-To)"))
        {
            LaunchClient(m_quickConnectBuf);
        }
        ImGui::EndDisabled();
    }

    void PlayControlPanel::RenderStatus()
    {
        Spark::Ui::SubHeader("Status");

        if (Spark::Ui::DangerButton(ICON_FA_STOP " STOP ALL"))
        {
            StopAll();
        }

        ImGui::SameLine();
        const size_t projectCount = m_projectProcess.IsRunning() ? 1 : 0;
        size_t aliveCount = projectCount;
        for (const auto& inst : m_instances)
        {
            if (inst.alive)
            {
                ++aliveCount;
            }
        }
        ImGui::Text("%zu running / %zu tracked", aliveCount, m_instances.size() + projectCount);

        if (ImGui::BeginTable("##Instances", 4,
                              ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp,
                              ImVec2(0, 0)))
        {
            ImGui::TableSetupColumn("PID");
            ImGui::TableSetupColumn("Role");
            ImGui::TableSetupColumn("Label");
            ImGui::TableSetupColumn("Alive");
            ImGui::TableHeadersRow();

            if (m_projectProcess.IsRunning())
            {
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                ImGui::Text("%lu", m_projectProcess.GetPid());
                ImGui::TableSetColumnIndex(1);
                ImGui::TextUnformatted("Project");
                ImGui::TableSetColumnIndex(2);
                ImGui::TextUnformatted("F5");
                ImGui::TableSetColumnIndex(3);
                Spark::Ui::StatusText(Spark::Ui::Status::Success, "running");
            }

            for (const auto& inst : m_instances)
            {
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                ImGui::Text("%lu", inst.pid);
                ImGui::TableSetColumnIndex(1);
                ImGui::TextUnformatted(RoleLabel(inst.role));
                ImGui::TableSetColumnIndex(2);
                ImGui::TextUnformatted(inst.label.c_str());
                ImGui::TableSetColumnIndex(3);
                if (inst.alive)
                {
                    Spark::Ui::StatusText(Spark::Ui::Status::Success, "running");
                }
                else
                {
                    ImGui::TextColored(Spark::Ui::ColV(Spark::Ui::Role::TextSecondary), "exited (%lu)", inst.exitCode);
                }
            }
            ImGui::EndTable();
        }

        ImGui::Spacing();
        ImGui::TextUnformatted("exec_audit.log (tail)");
        ImGui::BeginChild("##ExecAuditLog", Spark::Ui::Px2(0, 220), true, ImGuiWindowFlags_HorizontalScrollbar);
        for (const auto& line : m_logLines)
        {
            ImGui::TextUnformatted(line.c_str());
        }
        if (ImGui::GetScrollY() >= ImGui::GetScrollMaxY())
        {
            ImGui::SetScrollHereY(1.0f);
        }
        ImGui::EndChild();
    }

} // namespace SparkEditor
