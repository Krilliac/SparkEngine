/**
 * @file PlayControlProject.cpp
 * @brief Editor-thread F5 session. Manual multiplayer instances are independent.
 */

#include "PlayControlPanel.h"
#include "GameModuleSelectorPanel.h"
#include "Core/ModuleSidecar.h"
#include "Core/ProjectManager.h"
#include "../Utils/EditorLaunchContext.h"
#include "../Utils/EditorProcessLaunchText.h"
#include "Utils/LogMacros.h"
#include "Utils/SparkConsole.h"

namespace SparkEditor
{
    void PlayControlPanel::ReportProjectError(const std::string& message)
    {
        m_projectStatus = message;
        m_projectError = true;
        SetVisible(true);
        SPARK_LOG_ERROR(Spark::LogCategory::Editor, "Play Project: %s", message.c_str());
        Spark::SimpleConsole::GetInstance().LogError("[Editor] " + message);
    }

    void PlayControlPanel::PlayProject(const std::string& scenePath, const ProjectInfo& project)
    {
        if (m_projectStopUnconfirmed)
        {
            return ReportProjectError("Check the previous game process and restart the editor before playing again.");
        }
        if (IsProjectRunning())
        {
            return;
        }

        namespace fs = std::filesystem;
        const auto root = LaunchContext::CanonicalPath(LaunchContext::PathFromUtf8(project.path));
        if (!LaunchContext::IsDirectory(root) ||
            !LaunchContext::SamePath(root, LaunchContext::PathFromUtf8(ProjectManager::GetActiveProjectPath())))
        {
            return ReportProjectError("Open a project to play it with F5.");
        }
        if (!m_gameModuleSelector)
        {
            return ReportProjectError("Game Module Selector is unavailable. Reopen the editor to restore the panel.");
        }

        std::string error;
        if (!m_gameModuleSelector->SelectProjectModule(project, error))
        {
            m_gameModuleSelector->SetVisible(true);
            return ReportProjectError(error);
        }
        const fs::path module = LaunchContext::PathFromUtf8(m_gameModuleSelector->GetLaunchSelectionPath());
        if (const auto problem = LaunchContext::ValidateGameModuleForLaunch(module); !problem.empty())
        {
            return ReportProjectError(problem);
        }
        if (!Spark::ModuleSidecar::ValidateModuleSidecar(module, error))
        {
            return ReportProjectError("Rebuild the project with the current SDK. " + error);
        }

        fs::path engine;
        if (!FindEngineExecutable(engine, error))
        {
            return ReportProjectError(error);
        }

        std::wstring arguments = L"-require-game";
        std::error_code ec;
        if (!scenePath.empty())
        {
            std::wstring decoded;
            if (scenePath.find('\0') != std::string::npos || !Detail::DecodeUtf8(scenePath, decoded))
            {
                return ReportProjectError("The play snapshot path must be valid UTF-8.");
            }
            const auto scene = LaunchContext::PathFromUtf8(scenePath);
            if (!scene.is_absolute() || !LaunchContext::IsPathWithin(scene, root) || !fs::is_regular_file(scene, ec))
            {
                return ReportProjectError("The play snapshot must be a file inside the active project.");
            }
#ifdef _WIN32
            arguments += L" -playScene " + Detail::QuoteWindowsArgument(decoded);
#else
            arguments += L" -playScene " + Detail::QuotePosixArgument(decoded);
#endif
        }

        // The runtime preserves the project working directory for -playScene.
        const auto command = BuildGameLaunchCommandLine(engine, module, false, {}, arguments, error);
        if (command.empty())
        {
            return ReportProjectError(error.empty() ? "Could not prepare the project launch." : error);
        }

        const auto launch = LaunchOwnedEditorProcess(engine, command, root);
        if (!launch.success)
        {
            return ReportProjectError(launch.error);
        }
        if (!m_projectProcess.Adopt(launch))
        {
            return ReportProjectError("Could not acquire the project game process.");
        }

        SetLaunchContextDirectory(root);
        m_projectError = false;
        m_projectStatus = "Launched " + LaunchContext::PathToUtf8(module.stem()) + " (PID " +
                          std::to_string(m_projectProcess.GetPid()) + "). Shift+F5 stops this game.";
        SPARK_LOG_INFO(Spark::LogCategory::Editor, "Play Project: %s", m_projectStatus.c_str());
    }

    bool PlayControlPanel::IsProjectRunning()
    {
        unsigned long exitCode = 0;
        if (m_projectProcess.Poll(exitCode))
        {
            if (exitCode != 0)
            {
                ReportProjectError("Project game exited with code " + std::to_string(exitCode) +
                                   ". Check the runtime log in the project folder.");
            }
            else
            {
                m_projectStatus = "Project game exited.";
            }
        }
        return m_projectProcess.IsRunning();
    }

    void PlayControlPanel::StopProject()
    {
        if (!IsProjectRunning())
        {
            if (!m_projectError)
            {
                m_projectStatus = "No F5 game is running. Manual launches are managed in Play Control.";
            }
            return;
        }
        switch (m_projectProcess.Stop())
        {
        case EditorProcessStopResult::Graceful:
            m_projectStatus = "Project game stopped.";
            break;
        case EditorProcessStopResult::Terminated:
            m_projectStatus = "Project game was terminated after the close timeout.";
            break;
        case EditorProcessStopResult::Failed:
            m_projectStopUnconfirmed = true;
            return ReportProjectError("Could not confirm that the project game stopped. Check the game window. "
                                      "The play copy was preserved. Restart the editor before playing again.");
        case EditorProcessStopResult::NotRunning:
            m_projectStatus = "Project game already exited.";
            break;
        }
        SPARK_LOG_INFO(Spark::LogCategory::Editor, "Play Project: %s", m_projectStatus.c_str());
    }
} // namespace SparkEditor
