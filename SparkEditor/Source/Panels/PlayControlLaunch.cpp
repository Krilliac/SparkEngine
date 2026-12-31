/**
 * @file PlayControlLaunch.cpp
 * @brief Launch actions and instance bookkeeping for the play control panel.
 * @author Spark Engine Team
 * @date 2026
 *
 * Contains: LaunchGame, LaunchDedicatedWithBots, LaunchClient, StopAll,
 * PollInstances, RefreshLogTail, WriteDedicatedBotsCfg, WriteConnectCfg.
 */

#include "PlayControlPanel.h"
#include "GameModuleSelectorPanel.h"
#include "Core/ProjectManager.h"
#include "../Utils/EditorLaunchContext.h"
#include "../Utils/EditorProcessLaunch.h"
#include "Utils/LogMacros.h"
#include "Utils/SparkConsole.h"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <cerrno>
#include <limits>
#include <random>
#include <vector>
#include <cstdlib>
#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace SparkEditor
{
    namespace
    {
        // Called on the UI thread. Own the newly created file handle until every byte is written.
        std::string WritePrivateLaunchConfig(const std::string& contents)
        {
            namespace fs = std::filesystem;
            std::error_code error;
            const auto temporary = fs::temp_directory_path(error);
            if (error)
            {
                return {};
            }
#ifdef _WIN32
            std::random_device random;
            for (int attempt = 0; attempt < 16; ++attempt)
            {
                const auto path = temporary / ("spark_playcontrol_" + std::to_string(random()) + "_" +
                                               std::to_string(random()) + ".cfg");
                HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                          FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
                if (file == INVALID_HANDLE_VALUE)
                {
                    if (GetLastError() == ERROR_FILE_EXISTS || GetLastError() == ERROR_ALREADY_EXISTS)
                    {
                        continue;
                    }
                    return {};
                }
                DWORD written = 0;
                const bool success =
                    contents.size() <= (std::numeric_limits<DWORD>::max)() &&
                    WriteFile(file, contents.data(), static_cast<DWORD>(contents.size()), &written, nullptr) &&
                    written == contents.size();
                const bool closed = CloseHandle(file) != FALSE;
                if (!success || !closed)
                {
                    fs::remove(path, error);
                    return {};
                }
                return LaunchContext::PathToUtf8(path);
            }
            return {};
#else
            std::string pattern = (temporary / "spark_playcontrol.cfg-XXXXXX").string();
            const int file = mkstemp(pattern.data());
            if (file < 0)
            {
                return {};
            }
            size_t offset = 0;
            while (offset < contents.size())
            {
                const ssize_t written = write(file, contents.data() + offset, contents.size() - offset);
                if (written < 0 && errno == EINTR)
                {
                    continue;
                }
                if (written <= 0)
                {
                    break;
                }
                offset += static_cast<size_t>(written);
            }
            const bool closed = close(file) == 0;
            if (offset != contents.size() || !closed)
            {
                unlink(pattern.c_str());
                return {};
            }
            return pattern;
#endif
        }
    } // namespace

    // ============================================================================
    // Launch actions
    // ============================================================================

    void PlayControlPanel::LaunchGame()
    {
        if (!m_gameModuleSelector || m_gameModuleSelector->GetLaunchSelectionPath().empty())
        {
            m_statusMessage = "No module selected in Game Module Selector";
            return;
        }

        namespace fs = std::filesystem;
        const fs::path dll = LaunchContext::PathFromUtf8(m_gameModuleSelector->GetLaunchSelectionPath());
        if (const std::string moduleError = LaunchContext::ValidateGameModuleForLaunch(dll); !moduleError.empty())
        {
            m_statusMessage = moduleError;
            SPARK_LOG_ERROR(Spark::LogCategory::Editor, "PlayControlPanel: %s", m_statusMessage.c_str());
            return;
        }

        fs::path engineExe;
        std::string findError;
        if (!FindEngineExecutable(engineExe, findError))
        {
            m_statusMessage = findError;
            SPARK_LOG_ERROR(Spark::LogCategory::Editor, "PlayControlPanel: %s", m_statusMessage.c_str());
            return;
        }
        const fs::path workingDir = LaunchContext::ResolveWorkingDirectory(
            LaunchContext::PathFromUtf8(ProjectManager::GetActiveProjectPath()), dll, engineExe);
        if (workingDir.empty())
        {
            m_statusMessage = "No valid project, module, or engine launch directory is available";
            SPARK_LOG_ERROR(Spark::LogCategory::Editor, "PlayControlPanel: %s", m_statusMessage.c_str());
            return;
        }
        SetLaunchContextDirectory(workingDir);

        std::string buildError;
        const std::wstring cmd = BuildGameLaunchCommandLine(engineExe, dll, false, {}, L"", buildError);
        if (cmd.empty() && !buildError.empty())
        {
            m_statusMessage = buildError;
            SPARK_LOG_ERROR(Spark::LogCategory::Editor, "PlayControlPanel: %s", m_statusMessage.c_str());
            return;
        }

        const ProcessLaunchResult launch = LaunchEditorProcess(engineExe, cmd, workingDir);
        if (!launch.success)
        {
            m_statusMessage = launch.error;
            SPARK_LOG_ERROR(Spark::LogCategory::Editor, "PlayControlPanel: %s", m_statusMessage.c_str());
            Spark::SimpleConsole::GetInstance().LogError("[Editor] " + m_statusMessage);
            return;
        }

        RunningInstance inst;
        inst.processHandle = launch.processHandle;
        inst.pid = launch.pid;
        inst.role = InstanceRole::Game;
        inst.label = LaunchContext::PathToUtf8(dll.stem());
        m_instances.push_back(inst);

        m_statusMessage = "Game running — " + inst.label + ", PID " + std::to_string(inst.pid);
        SPARK_LOG_INFO(Spark::LogCategory::Editor, "PlayControlPanel: %s", m_statusMessage.c_str());
        Spark::SimpleConsole::GetInstance().LogSuccess("[Editor] " + m_statusMessage);
    }

    void PlayControlPanel::LaunchDedicatedWithBots()
    {
        if (!m_gameModuleSelector || m_gameModuleSelector->GetLaunchSelectionPath().empty())
        {
            m_statusMessage = "No module selected in Game Module Selector";
            return;
        }

        namespace fs = std::filesystem;
        const fs::path dll = LaunchContext::PathFromUtf8(m_gameModuleSelector->GetLaunchSelectionPath());
        if (const std::string moduleError = LaunchContext::ValidateGameModuleForLaunch(dll); !moduleError.empty())
        {
            m_statusMessage = moduleError;
            SPARK_LOG_ERROR(Spark::LogCategory::Editor, "PlayControlPanel: %s", m_statusMessage.c_str());
            return;
        }

        fs::path engineExe;
        std::string findError;
        if (!FindEngineExecutable(engineExe, findError))
        {
            m_statusMessage = findError;
            SPARK_LOG_ERROR(Spark::LogCategory::Editor, "PlayControlPanel: %s", m_statusMessage.c_str());
            return;
        }
        const fs::path workingDir = LaunchContext::ResolveWorkingDirectory(
            LaunchContext::PathFromUtf8(ProjectManager::GetActiveProjectPath()), dll, engineExe);
        if (workingDir.empty())
        {
            m_statusMessage = "No valid project, module, or engine launch directory is available";
            SPARK_LOG_ERROR(Spark::LogCategory::Editor, "PlayControlPanel: %s", m_statusMessage.c_str());
            return;
        }
        SetLaunchContextDirectory(workingDir);

        const std::string cfgPath = WriteDedicatedBotsCfg(m_botCount);
        if (cfgPath.empty())
        {
            m_statusMessage = "Failed to write temp -exec cfg for dedicated+bots launch";
            SPARK_LOG_ERROR(Spark::LogCategory::Editor, "PlayControlPanel: %s", m_statusMessage.c_str());
            return;
        }

        std::string buildError;
        const std::wstring cmd =
            BuildGameLaunchCommandLine(engineExe, dll, true, LaunchContext::PathFromUtf8(cfgPath), L"", buildError);
        if (cmd.empty() && !buildError.empty())
        {
            m_statusMessage = buildError;
            SPARK_LOG_ERROR(Spark::LogCategory::Editor, "PlayControlPanel: %s", m_statusMessage.c_str());
            return;
        }

        const ProcessLaunchResult launch = LaunchEditorProcess(engineExe, cmd, workingDir);
        if (!launch.success)
        {
            m_statusMessage = launch.error;
            SPARK_LOG_ERROR(Spark::LogCategory::Editor, "PlayControlPanel: %s", m_statusMessage.c_str());
            Spark::SimpleConsole::GetInstance().LogError("[Editor] " + m_statusMessage);
            return;
        }

        RunningInstance inst;
        inst.processHandle = launch.processHandle;
        inst.pid = launch.pid;
        inst.role = InstanceRole::Dedicated;
        inst.label = LaunchContext::PathToUtf8(dll.stem()) + " (+" + std::to_string(m_botCount) + " bots)";
        m_instances.push_back(inst);

        m_statusMessage = "Dedicated running — " + inst.label + ", PID " + std::to_string(inst.pid);
        SPARK_LOG_INFO(Spark::LogCategory::Editor, "PlayControlPanel: %s", m_statusMessage.c_str());
        Spark::SimpleConsole::GetInstance().LogSuccess("[Editor] " + m_statusMessage);
    }

    void PlayControlPanel::LaunchClient(const std::string& hostPort)
    {
        if (!m_gameModuleSelector || m_gameModuleSelector->GetLaunchSelectionPath().empty())
        {
            m_statusMessage = "No module selected in Game Module Selector";
            return;
        }
        if (!LaunchContext::IsValidHostPort(hostPort))
        {
            m_statusMessage = "Quick Connect requires a valid host:port with port 1..65535";
            return;
        }

        namespace fs = std::filesystem;
        const fs::path dll = LaunchContext::PathFromUtf8(m_gameModuleSelector->GetLaunchSelectionPath());
        if (const std::string moduleError = LaunchContext::ValidateGameModuleForLaunch(dll); !moduleError.empty())
        {
            m_statusMessage = moduleError;
            SPARK_LOG_ERROR(Spark::LogCategory::Editor, "PlayControlPanel: %s", m_statusMessage.c_str());
            return;
        }

        fs::path engineExe;
        std::string findError;
        if (!FindEngineExecutable(engineExe, findError))
        {
            m_statusMessage = findError;
            SPARK_LOG_ERROR(Spark::LogCategory::Editor, "PlayControlPanel: %s", m_statusMessage.c_str());
            return;
        }
        const fs::path workingDir = LaunchContext::ResolveWorkingDirectory(
            LaunchContext::PathFromUtf8(ProjectManager::GetActiveProjectPath()), dll, engineExe);
        if (workingDir.empty())
        {
            m_statusMessage = "No valid project, module, or engine launch directory is available";
            SPARK_LOG_ERROR(Spark::LogCategory::Editor, "PlayControlPanel: %s", m_statusMessage.c_str());
            return;
        }
        SetLaunchContextDirectory(workingDir);

        const std::string cfgPath = WriteConnectCfg(hostPort);
        if (cfgPath.empty())
        {
            m_statusMessage = "Failed to write temp -exec cfg for quick-connect launch";
            SPARK_LOG_ERROR(Spark::LogCategory::Editor, "PlayControlPanel: %s", m_statusMessage.c_str());
            return;
        }

        std::string buildError;
        const std::wstring cmd =
            BuildGameLaunchCommandLine(engineExe, dll, false, LaunchContext::PathFromUtf8(cfgPath), L"", buildError);
        if (cmd.empty() && !buildError.empty())
        {
            m_statusMessage = buildError;
            SPARK_LOG_ERROR(Spark::LogCategory::Editor, "PlayControlPanel: %s", m_statusMessage.c_str());
            return;
        }

        const ProcessLaunchResult launch = LaunchEditorProcess(engineExe, cmd, workingDir);
        if (!launch.success)
        {
            m_statusMessage = launch.error;
            SPARK_LOG_ERROR(Spark::LogCategory::Editor, "PlayControlPanel: %s", m_statusMessage.c_str());
            Spark::SimpleConsole::GetInstance().LogError("[Editor] " + m_statusMessage);
            return;
        }

        RunningInstance inst;
        inst.processHandle = launch.processHandle;
        inst.pid = launch.pid;
        inst.role = InstanceRole::Client;
        inst.label = LaunchContext::PathToUtf8(dll.stem()) + " -> " + hostPort;
        m_instances.push_back(inst);

        m_statusMessage = "Client connecting to " + hostPort + " — PID " + std::to_string(inst.pid);
        SPARK_LOG_INFO(Spark::LogCategory::Editor, "PlayControlPanel: %s", m_statusMessage.c_str());
        Spark::SimpleConsole::GetInstance().LogSuccess("[Editor] " + m_statusMessage);
    }

    void PlayControlPanel::StopAll()
    {
        size_t stopped = 0;
        if (IsProjectRunning())
        {
            StopProject();
            if (!m_projectError)
                ++stopped;
        }
        for (auto& inst : m_instances)
        {
            if (inst.alive)
            {
                TerminateEditorProcess(inst.processHandle, 1);
                CloseEditorProcessHandles(inst.processHandle, nullptr);
                inst.processHandle = nullptr;
                inst.alive = false;
                inst.exitCode = 1;
                ++stopped;
            }
        }
        m_statusMessage = "Stop All: stopped " + std::to_string(stopped) + " instance(s)";
        SPARK_LOG_INFO(Spark::LogCategory::Editor, "PlayControlPanel: %s", m_statusMessage.c_str());
        Spark::SimpleConsole::GetInstance().LogWarning("[Editor] " + m_statusMessage);
    }

    void PlayControlPanel::PollInstances()
    {
        for (auto& inst : m_instances)
        {
            if (!inst.alive)
                continue;
            unsigned long exitCode = 0;
            if (PollProcessExited(inst.processHandle, exitCode))
            {
                inst.alive = false;
                inst.exitCode = exitCode;
                CloseEditorProcessHandles(inst.processHandle, nullptr);
                inst.processHandle = nullptr;
                m_statusMessage = "PID " + std::to_string(inst.pid) + " (" + inst.label + ") exited with code " +
                                  std::to_string(exitCode);
                SPARK_LOG_INFO(Spark::LogCategory::Editor, "PlayControlPanel: PID %lu (%s) exited with code %lu",
                               inst.pid, inst.label.c_str(), exitCode);
            }
        }
    }

    // ============================================================================
    // exec_audit.log tail
    // ============================================================================

    void PlayControlPanel::SetLaunchContextDirectory(const std::filesystem::path& workingDirectory)
    {
        const std::filesystem::path nextLogPath = (workingDirectory / "exec_audit.log").lexically_normal();
        if (LaunchContext::SamePath(m_logPath, nextLogPath))
            return;

        m_logPath = nextLogPath;
        m_logReadOffset = 0;
        m_logLines.clear();
    }

    void PlayControlPanel::RefreshLogTail()
    {
        std::error_code ec;
        const auto fileSize = std::filesystem::file_size(m_logPath, ec);
        if (ec)
            return; // file doesn't exist yet — nothing launched with -exec so far

        if (static_cast<long long>(fileSize) < m_logReadOffset)
        {
            // File was recreated/truncated since our last read — restart the tail.
            m_logReadOffset = 0;
            m_logLines.clear();
        }
        if (static_cast<long long>(fileSize) == m_logReadOffset)
            return; // no new bytes

        std::ifstream file(m_logPath, std::ios::binary);
        if (!file)
            return;
        file.seekg(m_logReadOffset, std::ios::beg);

        std::string line;
        while (std::getline(file, line))
        {
            if (!line.empty() && line.back() == '\r')
                line.pop_back();
            m_logLines.push_back(line);
        }
        m_logReadOffset = static_cast<long long>(fileSize);

        if (m_logLines.size() > kMaxLogLines)
            m_logLines.erase(m_logLines.begin(),
                             m_logLines.begin() + static_cast<long>(m_logLines.size() - kMaxLogLines));
    }

    std::string PlayControlPanel::WriteDedicatedBotsCfg(int botCount)
    {
        const int clampedBots = std::clamp(botCount, 0, 32);
        return WritePrivateLaunchConfig("# Editor-generated dedicated launch\nt1 tf_dedicated\nt2 tf_chaos " +
                                        std::to_string(clampedBots) + " 3600\n");
    }

    std::string PlayControlPanel::WriteConnectCfg(const std::string& hostPort)
    {
        if (!LaunchContext::IsValidHostPort(hostPort))
        {
            return {};
        }
        return WritePrivateLaunchConfig("# Editor-generated quick connect\nt1 tf_connect " + hostPort + "\n");
    }

} // namespace SparkEditor
