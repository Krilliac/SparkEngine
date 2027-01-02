/**
 * @file BuildCookExport.cpp
 * @brief Export a playable folder, ZIP or installer from the installed editor.
 */
#include "BuildCookPanel.h"
#include "StandaloneArchive.h"
#include "../Core/ProjectManager.h"
#include "../Utils/EditorLaunchContext.h"
#include "SparkUI/Runtime.h"
#include "SparkUI/Widgets.h"
#include <chrono>
#include <exception>
#include <imgui.h>

namespace SparkEditor
{
    void BuildCookPanel::StartStandaloneExport(ExportFormat format)
    {
        if (m_isBuildRunning || m_exportTask.valid())
        {
            return;
        }

        m_export = {};
        try
        {
            StandaloneExport::Request request;
            const bool consent = std::exchange(m_includeScripts, false);
            if (!m_exportProvider || !m_exportProvider(request, m_export.error))
            {
                if (m_export.error.empty())
                {
                    m_export.error = "Open a project and save the current scene before exporting.";
                }
                return;
            }
            if (!LaunchContext::SamePath(request.projectRoot, LaunchContext::PathFromUtf8(m_exportProject)))
            {
                m_export.error = "The active project changed. Check your scene and export again.";
                return;
            }
            request.includeScripts = consent;
            // The worker owns only a value snapshot. Do not borrow this panel, a World,
            // or the module selector across project changes or editor shutdown.
            m_exportTask = std::async(std::launch::async,
                                      [request = std::move(request), format]()
                                      {
                                          ExportOutcome outcome;
                                          outcome.game = StandaloneExport::Export(request);
                                          if (!outcome.game.success)
                                          {
                                              outcome.error = outcome.game.error;
                                          }
                                          else if (format != ExportFormat::Folder &&
                                                   !StandaloneArchive::Create(outcome.game.directory,
                                                                              format == ExportFormat::Installer,
                                                                              outcome.artifact, outcome.error))
                                          {
                                              outcome.artifact.clear();
                                              if (outcome.error.empty())
                                              {
                                                  outcome.error = "Packaging failed. The verified folder is available.";
                                              }
                                          }
                                          return outcome;
                                      });
        }
        catch (const std::exception& error)
        {
            m_export.error = error.what();
        }
    }

    void BuildCookPanel::PollStandaloneExport()
    {
        const auto project = ProjectManager::GetActiveProjectPath();
        const bool changed = project != m_exportProject;
        if (changed)
        {
            m_includeScripts = false;
        }
        if (m_exportTask.valid())
        {
            if (m_exportTask.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
            {
                return;
            }
            try
            {
                m_export = m_exportTask.get();
            }
            catch (const std::exception& error)
            {
                m_export.error = error.what();
            }
        }
        if (changed)
        {
            m_export = {};
            m_exportProject = project;
        }
    }

    void BuildCookPanel::RenderStandaloneExport()
    {
        Spark::Ui::SubHeader("Standalone game");
        ImGui::TextWrapped("Export the saved scene with its game module to Build/Exports. Each export runs the "
                           "copied player for eight headless frames. No compiler required.");
        if (m_exportTask.valid())
        {
            Spark::Ui::SecondaryText("Exporting and verifying the game...");
            return;
        }
        if (m_exportProject.empty() || !m_exportProvider)
        {
            ImGui::TextWrapped("Open a project and save a scene to enable export.");
            return;
        }

        {
            const Spark::Ui::ScopedDisabled disabled(m_isBuildRunning, "Wait for the active build to finish.");
            ImGui::Checkbox("Include and run attached scripts", &m_includeScripts);
            if (m_includeScripts)
            {
                ImGui::TextWrapped("This export will ship the attached .as source files and run them during "
                                   "verification. Only export scripts you trust.");
            }
            if (Spark::Ui::PrimaryButton("Export game"))
            {
                StartStandaloneExport(ExportFormat::Folder);
            }
            ImGui::SameLine();
            if (Spark::Ui::SecondaryButton("Export ZIP"))
            {
                StartStandaloneExport(ExportFormat::Zip);
            }
#ifdef _WIN32
            ImGui::SameLine();
            if (Spark::Ui::SecondaryButton("Installer"))
                StartStandaloneExport(ExportFormat::Installer);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Build an unsigned Windows setup file. Requires NSIS.");
#endif
        }

        if (!m_export.error.empty())
        {
            ImGui::PushTextWrapPos();
            Spark::Ui::StatusText(Spark::Ui::Status::Error, "%s", m_export.error.c_str());
            ImGui::PopTextWrapPos();
        }
        if (!m_export.game.success)
        {
            return;
        }

        const auto& path = m_export.artifact.empty() ? m_export.game.directory : m_export.artifact;
        const auto display = LaunchContext::PathToUtf8(path);
        ImGui::TextWrapped("Player verified. Output: %s", display.c_str());
        if (Spark::Ui::SecondaryButton("Launch game"))
        {
            m_export.error.clear();
            if (!StandaloneExport::Launch(m_export.game, m_export.error) && m_export.error.empty())
            {
                m_export.error = "Could not launch the exported player. Export again.";
            }
        }
        ImGui::SameLine();
        if (Spark::Ui::SecondaryButton("Copy path"))
        {
            ImGui::SetClipboardText(display.c_str());
        }
    }
} // namespace SparkEditor
