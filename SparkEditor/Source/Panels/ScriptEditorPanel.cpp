/**
 * @file ScriptEditorPanel.cpp
 * @brief Implementation of the AngelScript editor panel
 */

#include "ScriptEditorPanel.h"
#include "../Core/EditorIcons.h"
#include <imgui.h>
#include "Utils/SaveFileDurability.h"
#include <fstream>
#include <iostream>
#include <cstdio>
#include "Utils/LogMacros.h"
#include "SparkUI/Fonts.h"
#include "SparkUI/Runtime.h"
#include "SparkUI/Widgets.h"

namespace SparkEditor
{

    ScriptEditorPanel::ScriptEditorPanel() : EditorPanel("Script Editor", "script_editor_panel") {}

    bool ScriptEditorPanel::Initialize()
    {
        SPARK_LOG_INFO(Spark::LogCategory::Editor, "Initializing Script Editor panel");
        return true;
    }

    void ScriptEditorPanel::Update(float /*deltaTime*/) {}

    void ScriptEditorPanel::Render()
    {
        if (!IsVisible())
        {
            return;
        }

        if (BeginPanel())
        {
            if (ImGui::BeginTabBar("ScriptEditorTabs"))
            {
                if (ImGui::BeginTabItem(ICON_FA_CODE " Modules"))
                {
                    RenderModuleList();
                    ImGui::EndTabItem();
                }
                if (ImGui::BeginTabItem(ICON_FA_REFRESH " Hot Reload"))
                {
                    RenderHotReloadStatus();
                    ImGui::EndTabItem();
                }
                if (ImGui::BeginTabItem(ICON_FA_BOLT " Hooks"))
                {
                    RenderHookListeners();
                    ImGui::EndTabItem();
                }
                if (ImGui::BeginTabItem(ICON_FA_TERMINAL " Output"))
                {
                    RenderScriptConsole();
                    ImGui::EndTabItem();
                }
                ImGui::EndTabBar();
            }
        }
        EndPanel();
    }

    void ScriptEditorPanel::Shutdown()
    {
        SPARK_LOG_INFO(Spark::LogCategory::Editor, "Shutting down Script Editor panel");
    }

    void ScriptEditorPanel::RenderModuleList()
    {
        ImGui::InputTextWithHint("##filter", "Filter modules...", m_scriptFilter, sizeof(m_scriptFilter));

        Spark::Ui::SecondaryText("Use Hot Reload to monitor file-backed modules while playing.");
        if (m_modules.empty())
        {
            ImGui::TextDisabled("No script modules loaded.");
            ImGui::TextDisabled("State preview does not execute game scripts.");
            ImGui::TextDisabled("Use Play Control > Launch Game to test runtime scripts.");
            return;
        }

        if (ImGui::BeginTable("ModuleTable", 4,
                              ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable))
        {
            ImGui::TableSetupColumn("Module");
            ImGui::TableSetupColumn("File");
            ImGui::TableSetupColumn("Entities", ImGuiTableColumnFlags_WidthFixed, Spark::Ui::Px(60));
            ImGui::TableSetupColumn("Status", ImGuiTableColumnFlags_WidthFixed, Spark::Ui::Px(60));
            ImGui::TableHeadersRow();

            for (int i = 0; i < static_cast<int>(m_modules.size()); ++i)
            {
                auto& mod = m_modules[i];
                ImGui::TableNextRow();
                ImGui::TableNextColumn();

                bool selected = (m_selectedModule == i);
                if (ImGui::Selectable(mod.name, selected, ImGuiSelectableFlags_SpanAllColumns))
                {
                    m_selectedModule = i;
                }

                ImGui::TableNextColumn();
                Spark::Ui::MonoText("%s", mod.filePath);
                ImGui::TableNextColumn();
                Spark::Ui::TableNumber("%d", mod.entityCount);
                ImGui::TableNextColumn();
                Spark::Ui::StatusText(mod.compiled ? Spark::Ui::Status::Success : Spark::Ui::Status::Error, "%s",
                                      mod.compiled ? "OK" : "ERR");
            }
            ImGui::EndTable();
        }
    }

    void ScriptEditorPanel::SyncPlayScripts(const std::filesystem::path& session)
    {
        namespace fs = std::filesystem;
        if (m_session != session)
        {
            m_session = session;
            m_trustSession = false;
            m_scriptStatus.clear();
            m_controlPublished = false;
            m_watchedFiles = m_recompileCount = m_errorCount = 0;
            m_reloadStatus.clear();
        }
        if (session.empty() || Spark::SaveFileDurability::PathContainsLinkOrReparseEscape(session))
        {
            return;
        }
        std::error_code ec;
        if (m_trustSession)
        {
            const auto file = session / "Scripts.status";
            if (fs::is_regular_file(file, ec) && fs::file_size(file, ec) <= 4096 &&
                !Spark::SaveFileDurability::PathContainsLinkOrReparseEscape(file))
            {
                std::ifstream input(file, std::ios::binary);
                unsigned attached, failures;
                if (input >> attached >> failures)
                {
                    std::string detail;
                    std::getline(input >> std::ws, detail);
                    m_scriptStatus =
                        std::to_string(attached) + " attached, " + std::to_string(failures) + " failed. " + detail;
                }
            }
        }
        const auto control = session / "Reload.enabled";
        if (m_controlPublished != m_hotReloadEnabled)
        {
            if (m_hotReloadEnabled)
            {
                if (!Spark::SaveFileDurability::PublishFileAtomically(control, "on", ec))
                {
                    m_reloadStatus = "Cannot start monitoring: " + ec.message();
                    return;
                }
                m_reloadStatus = "Waiting for game.";
            }
            else
            {
                fs::remove(control, ec);
                if (ec)
                {
                    m_reloadStatus = "Cannot stop monitoring. Stop the game. " + ec.message();
                    return;
                }
                m_reloadStatus.clear();
            }
            m_controlPublished = m_hotReloadEnabled;
        }
        const auto status = session / "Reload.status";
        if (!m_hotReloadEnabled || !fs::is_regular_file(status, ec) || fs::file_size(status, ec) > 4096 ||
            Spark::SaveFileDurability::PathContainsLinkOrReparseEscape(status))
        {
            return;
        }
        std::ifstream stream(status, std::ios::binary);
        int watched, reloaded, errors;
        if (!(stream >> watched >> reloaded >> errors) || stream.get() != '\n')
        {
            return;
        }
        std::string message;
        std::getline(stream, message, '\0');
        if (reloaded != m_recompileCount || errors != m_errorCount)
        {
            if (m_compileLog.size() >= 100)
            {
                m_compileLog.erase(m_compileLog.begin());
            }
            m_compileLog.push_back(message);
        }
        m_watchedFiles = watched;
        m_recompileCount = reloaded;
        m_errorCount = errors;
        m_reloadStatus = std::move(message);
    }

    void ScriptEditorPanel::RenderHotReloadStatus()
    {
        ImGui::TextWrapped("To run a scene script, set Script Path to Assets/Scripts/Example.as and Class Name "
                           "to the class in that file. Only run code from a project you trust.");
        if (!m_session.empty() && !m_trustSession && Spark::Ui::PrimaryButton("Run trusted scripts this session"))
        {
            std::error_code ec;
            const auto control = m_session / "Scripts.trusted";
            if (!Spark::SaveFileDurability::PathContainsLinkOrReparseEscape(control) &&
                Spark::SaveFileDurability::PublishFileAtomically(control, "on", ec))
            {
                m_trustSession = true;
                m_scriptStatus = "Waiting for the running game.";
            }
            else
            {
                m_scriptStatus = "Cannot enable scripts. Check the project folder.";
            }
        }
        if (!m_scriptStatus.empty())
        {
            ImGui::TextWrapped("%s", m_scriptStatus.c_str());
        }
        ImGui::Checkbox("Enable Hot Reload", &m_hotReloadEnabled);
        ImGui::Separator();
        ImGui::TextWrapped("Trusted sessions pick up newly attached scripts from Assets/Scripts. "
                           "Enable Hot Reload to recompile them when you save a watched file.");
        if (m_session.empty())
        {
            Spark::Ui::SecondaryText("Press F5 to start a project session.");
        }
        else if (m_controlPublished)
        {
            if (!m_watchedFiles && m_reloadStatus.empty())
            {
                ImGui::TextWrapped("No file-backed modules loaded. Add a Script component to a scene object.");
            }
            Spark::Ui::KeyValue("Watched files", "%d", m_watchedFiles);
            Spark::Ui::KeyValue("Successful reloads", "%d", m_recompileCount);
            Spark::Ui::KeyValue("Errors", "%d", m_errorCount);
        }
        if (!m_reloadStatus.empty())
        {
            ImGui::TextWrapped("%s", m_reloadStatus.c_str());
        }
    }

    void ScriptEditorPanel::RenderHookListeners()
    {
        if (m_hooks.empty())
        {
            Spark::Ui::EmptyState(ICON_FA_CODE, "No script hooks registered",
                                  "Scripts register hooks via ScriptHookManager (28 hook types).");
            return;
        }

        if (ImGui::BeginTable("HookTable", 3,
                              ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable))
        {
            ImGui::TableSetupColumn("Hook Type");
            ImGui::TableSetupColumn("Script");
            ImGui::TableSetupColumn("Priority", ImGuiTableColumnFlags_WidthFixed, Spark::Ui::Px(60));
            ImGui::TableHeadersRow();

            for (const auto& hook : m_hooks)
            {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(hook.hookType);
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(hook.scriptName);
                ImGui::TableNextColumn();
                Spark::Ui::TableNumber("%d", hook.priority);
            }
            ImGui::EndTable();
        }
    }

    void ScriptEditorPanel::RenderScriptConsole()
    {
        if (ImGui::Button(ICON_FA_TRASH " Clear"))
        {
            m_compileLog.clear();
        }

        ImGui::Separator();

        ImGui::BeginChild("ScriptOutput", ImVec2(0, 0), ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar);
        {
            Spark::Ui::ScopedFont mono(Spark::Ui::FontRole::Mono);
            for (const auto& line : m_compileLog)
            {
                ImGui::TextUnformatted(line.c_str());
            }
        }
        if (!m_compileLog.empty())
        {
            ImGui::SetScrollHereY(1.0f);
        }
        ImGui::EndChild();
    }

} // namespace SparkEditor
