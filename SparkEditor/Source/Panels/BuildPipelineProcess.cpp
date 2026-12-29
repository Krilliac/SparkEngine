/**
 * @file BuildPipelineProcess.cpp
 * @brief Subprocess execution and output parsing for the build pipeline
 * @author Spark Engine Team
 * @date 2026
 *
 * Contains: RunCommand, ParseLine, PushLog, and the Windows argument-quoting
 * helper RunCommand uses (QuoteWindowsArgument).
 */

#include "BuildPipeline.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <filesystem>
#include <limits>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <regex>
#include <stdexcept>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "Utils/ProcessWin32HandleList.h"
#else
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;
#endif

namespace SparkEditor
{
#ifdef _WIN32
    namespace
    {
        std::wstring WideFromUtf8(const std::string& text)
        {
            if (text.empty())
            {
                return {};
            }
            if (text.size() > static_cast<size_t>((std::numeric_limits<int>::max)()) ||
                text.find('\0') != std::string::npos)
            {
                throw std::runtime_error("Subprocess argument is too long or contains NUL");
            }
            const int size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(),
                                                 static_cast<int>(text.size()), nullptr, 0);
            if (size <= 0)
            {
                throw std::runtime_error("Subprocess argument is not UTF-8");
            }
            std::wstring wide(static_cast<size_t>(size), L'\0');
            if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()),
                                    wide.data(), size) != size)
            {
                throw std::runtime_error("Subprocess argument conversion failed");
            }
            return wide;
        }

        std::wstring QuoteWindowsArgument(const std::wstring& argument)
        {
            std::wstring quoted = L"\"";
            size_t backslashes = 0;
            for (const wchar_t character : argument)
            {
                if (character == L'\\')
                {
                    ++backslashes;
                    continue;
                }
                quoted.append(backslashes * (character == L'"' ? 2 : 1) + (character == L'"' ? 1 : 0), L'\\');
                quoted.push_back(character);
                backslashes = 0;
            }
            quoted.append(backslashes * 2, L'\\');
            quoted.push_back(L'"');
            return quoted;
        }

        // Worker-thread-only lookup. Explicit absolute PATH entries keep SearchPathW out of CWD.
        std::filesystem::path ResolveExecutable(const std::string& executable)
        {
            namespace fs = std::filesystem;
            const fs::path declared(WideFromUtf8(executable));
            if (declared.is_absolute())
            {
                return declared;
            }
            if (declared.has_parent_path())
            {
                return {};
            }
            std::error_code error;
            const auto cwd = fs::weakly_canonical(fs::current_path(error), error);
            if (error)
            {
                return {};
            }
            std::wstring searchPath;
            const DWORD length = GetEnvironmentVariableW(L"PATH", nullptr, 0);
            std::wstring environmentPath(length, L'\0');
            const DWORD copied = length == 0 ? 0 : GetEnvironmentVariableW(L"PATH", environmentPath.data(), length);
            if (copied == 0 || copied >= length)
            {
                return {};
            }
            environmentPath.resize(copied);
            size_t begin = 0;
            while (begin <= environmentPath.size())
            {
                const size_t end = environmentPath.find(L';', begin);
                std::wstring directory = environmentPath.substr(begin, end - begin);
                if (directory.size() >= 2 && directory.front() == L'"' && directory.back() == L'"')
                {
                    directory = directory.substr(1, directory.size() - 2);
                }
                const fs::path path(directory);
                if (path.is_absolute())
                {
                    error.clear();
                    const auto canonical = fs::weakly_canonical(path, error);
                    const bool isCurrentDirectory = !error && fs::equivalent(canonical, cwd, error);
                    if (!error && !isCurrentDirectory)
                    {
                        if (!searchPath.empty())
                        {
                            searchPath.push_back(L';');
                        }
                        searchPath += canonical.wstring();
                    }
                }
                if (end == std::wstring::npos)
                {
                    break;
                }
                begin = end + 1;
            }
            if (searchPath.empty())
            {
                return {};
            }
            std::wstring resolved(32768, L'\0');
            const DWORD found = SearchPathW(searchPath.c_str(), declared.c_str(), L".exe",
                                            static_cast<DWORD>(resolved.size()), resolved.data(), nullptr);
            if (found == 0 || found >= resolved.size())
            {
                return {};
            }
            resolved.resize(found);
            return fs::path(resolved);
        }
    } // namespace
#endif

    // ========================================================================
    // Subprocess execution
    // ========================================================================

    int BuildPipeline::RunCommand(const std::string& executable, const std::vector<std::string>& arguments)
    {
        if (m_cancelRequested.load())
            return 1;
#ifdef _WIN32
        const auto application = ResolveExecutable(executable);
        if (application.empty())
        {
            PushLog(BuildLogLine::Level::Error, "Executable was not found in an absolute PATH directory outside CWD");
            return -1;
        }
        std::wstring commandLine = QuoteWindowsArgument(application.wstring());
        for (const auto& argument : arguments)
        {
            commandLine.push_back(L' ');
            commandLine += QuoteWindowsArgument(WideFromUtf8(argument));
        }
        // Non-inheritable pipe; only the child's write end is made inheritable,
        // and the handle list below hands the child that end and nothing else.
        // This worker thread launches while the main thread may be launching
        // through Spark::Process, and a bare bInheritHandles=TRUE would copy
        // that launch's pipe ends into a long-running cook/cmake child.
        HANDLE readPipe = nullptr;
        HANDLE writePipe = nullptr;
        if (!CreatePipe(&readPipe, &writePipe, nullptr, 0))
        {
            PushLog(BuildLogLine::Level::Error, "Failed to create subprocess pipe");
            return -1;
        }

        Spark::ProcessDetail::InheritedHandleList inherited;
        DWORD inheritError = ERROR_SUCCESS;
        if (!inherited.AddInheritable(writePipe))
            inheritError = GetLastError();
        else
            inheritError = inherited.Build();
        if (inheritError != ERROR_SUCCESS)
        {
            CloseHandle(readPipe);
            CloseHandle(writePipe);
            PushLog(BuildLogLine::Level::Error,
                    "Failed to restrict subprocess handle inheritance (Win32 " + std::to_string(inheritError) + ")");
            return -1;
        }

        STARTUPINFOEXW startupEx = {};
        STARTUPINFOW& startup = startupEx.StartupInfo;
        startup.cb = sizeof(startupEx);
        startup.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
        startup.hStdOutput = writePipe;
        startup.hStdError = writePipe;
        startup.wShowWindow = SW_HIDE;
        startupEx.lpAttributeList = inherited.Attributes();

        PROCESS_INFORMATION process = {};
        BOOL ok = CreateProcessW(application.c_str(), commandLine.data(), nullptr, nullptr, TRUE,
                                 CREATE_NO_WINDOW | CREATE_SUSPENDED | EXTENDED_STARTUPINFO_PRESENT, nullptr, nullptr,
                                 &startup, &process);
        CloseHandle(writePipe);
        if (!ok)
        {
            CloseHandle(readPipe);
            PushLog(BuildLogLine::Level::Error, "Failed to launch subprocess");
            return -1;
        }

        HANDLE job = CreateJobObjectW(nullptr, nullptr);
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        DWORD containmentError = ERROR_SUCCESS;
        bool ownsJob = false;
        if (!job)
            containmentError = GetLastError();
        else if (!SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits)))
            containmentError = GetLastError();
        else if (!AssignProcessToJobObject(job, process.hProcess))
            containmentError = GetLastError();
        else
            ownsJob = true;

        if (!ownsJob)
        {
            BOOL hostInJob = FALSE;
            BOOL childInJob = FALSE;
            const bool inheritedOuterJob = IsProcessInJob(GetCurrentProcess(), nullptr, &hostInJob) && hostInJob &&
                                           IsProcessInJob(process.hProcess, nullptr, &childInJob) && childInJob;
            if (!inheritedOuterJob)
            {
                TerminateProcess(process.hProcess, 1);
                CloseHandle(process.hThread);
                CloseHandle(process.hProcess);
                CloseHandle(readPipe);
                if (job)
                    CloseHandle(job);
                PushLog(BuildLogLine::Level::Error, "Failed to contain subprocess tree in a Windows job");
                return -1;
            }

            if (job)
                CloseHandle(job);
            job = nullptr;
            PushLog(BuildLogLine::Level::Warning,
                    "Subprocess inherited the host Windows job; nested job assignment was unavailable (Win32 " +
                        std::to_string(containmentError) + "). Cancellation will terminate the immediate child.");
        }

        {
            std::lock_guard lock(m_processMutex);
            m_processHandle = process.hProcess;
            m_jobHandle = job;
        }
        ResumeThread(process.hThread);
        if (m_cancelRequested.load())
        {
            if (job)
                TerminateJobObject(job, 1);
            else
                TerminateProcess(process.hProcess, 1);
        }

        std::array<char, 512> buffer{};
        std::string lineAccum;
        DWORD bytesRead = 0;
        while (!m_cancelRequested.load() &&
               ReadFile(readPipe, buffer.data(), static_cast<DWORD>(buffer.size() - 1), &bytesRead, nullptr) &&
               bytesRead > 0)
        {
            buffer[bytesRead] = '\0';
            lineAccum += buffer.data();
            size_t pos;
            while ((pos = lineAccum.find('\n')) != std::string::npos)
            {
                std::string line = lineAccum.substr(0, pos);
                lineAccum.erase(0, pos + 1);
                if (!line.empty() && line.back() == '\r')
                    line.pop_back();
                ParseLine(line);
            }
        }

        if (!lineAccum.empty())
            ParseLine(lineAccum);

        WaitForSingleObject(process.hProcess, INFINITE);
        DWORD exitCode = 0;
        GetExitCodeProcess(process.hProcess, &exitCode);

        {
            std::lock_guard lock(m_processMutex);
            m_processHandle = nullptr;
            m_jobHandle = nullptr;
        }

        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
        if (job)
            CloseHandle(job);
        CloseHandle(readPipe);

        return static_cast<int>(exitCode);
#else
        // Build the complete argument vector before posix_spawn so process
        // creation does not depend on allocator state copied from other threads.
        std::vector<char*> argv;
        argv.reserve(arguments.size() + 2);
        argv.push_back(const_cast<char*>(executable.c_str()));
        for (const auto& argument : arguments)
            argv.push_back(const_cast<char*>(argument.c_str()));
        argv.push_back(nullptr);

        int pipefd[2];
        if (pipe(pipefd) != 0)
        {
            PushLog(BuildLogLine::Level::Error, "Failed to create subprocess pipe");
            return -1;
        }

        posix_spawn_file_actions_t fileActions;
        posix_spawnattr_t attributes;
        int spawnError = posix_spawn_file_actions_init(&fileActions);
        bool fileActionsInitialized = spawnError == 0;
        bool attributesInitialized = false;
        if (spawnError == 0)
        {
            spawnError = posix_spawnattr_init(&attributes);
            attributesInitialized = spawnError == 0;
        }
        if (spawnError == 0)
            spawnError = posix_spawn_file_actions_addclose(&fileActions, pipefd[0]);
        if (spawnError == 0)
            spawnError = posix_spawn_file_actions_adddup2(&fileActions, pipefd[1], STDOUT_FILENO);
        if (spawnError == 0)
            spawnError = posix_spawn_file_actions_adddup2(&fileActions, pipefd[1], STDERR_FILENO);
        if (spawnError == 0)
            spawnError = posix_spawn_file_actions_addclose(&fileActions, pipefd[1]);
        if (spawnError == 0)
            spawnError = posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETPGROUP);
        if (spawnError == 0)
            spawnError = posix_spawnattr_setpgroup(&attributes, 0);

        pid_t pid = 0;
        if (spawnError == 0)
            spawnError = posix_spawnp(&pid, executable.c_str(), &fileActions, &attributes, argv.data(), environ);

        if (attributesInitialized)
            posix_spawnattr_destroy(&attributes);
        if (fileActionsInitialized)
            posix_spawn_file_actions_destroy(&fileActions);
        close(pipefd[1]);

        if (spawnError != 0)
        {
            close(pipefd[0]);
            PushLog(BuildLogLine::Level::Error,
                    "Failed to launch subprocess '" + executable + "': " + std::strerror(spawnError));
            return -1;
        }
        const int pipeFlags = fcntl(pipefd[0], F_GETFL, 0);
        if (pipeFlags == -1 || fcntl(pipefd[0], F_SETFL, pipeFlags | O_NONBLOCK) == -1)
        {
            kill(-pid, SIGKILL);
            int status = 0;
            while (waitpid(pid, &status, 0) == -1 && errno == EINTR)
            {
            }
            close(pipefd[0]);
            PushLog(BuildLogLine::Level::Error, "Failed to configure subprocess output pipe");
            return -1;
        }
        {
            std::lock_guard lock(m_processMutex);
            m_childPid = pid;
        }

        std::array<char, 512> buffer{};
        std::string lineAccum;
        bool pipeOpen = true;
        bool childExited = false;
        bool waitFailed = false;
        bool terminationStarted = false;
        int status = 0;
        std::chrono::steady_clock::time_point terminationDeadline{};
        constexpr auto cancellationGrace = std::chrono::seconds(2);

        const auto consumeCompleteLines = [&]()
        {
            size_t pos;
            while ((pos = lineAccum.find('\n')) != std::string::npos)
            {
                std::string line = lineAccum.substr(0, pos);
                lineAccum.erase(0, pos + 1);
                if (!line.empty() && line.back() == '\r')
                    line.pop_back();
                ParseLine(line);
            }
        };

        const auto drainAvailableOutput = [&]()
        {
            while (pipeOpen)
            {
                const ssize_t bytesRead = read(pipefd[0], buffer.data(), buffer.size());
                if (bytesRead > 0)
                {
                    lineAccum.append(buffer.data(), static_cast<size_t>(bytesRead));
                    consumeCompleteLines();
                    continue;
                }
                if (bytesRead == 0)
                {
                    pipeOpen = false;
                    break;
                }
                if (errno == EINTR)
                    continue;
                if (errno == EAGAIN || errno == EWOULDBLOCK)
                    break;
                pipeOpen = false;
            }
        };

        while (!childExited)
        {
            drainAvailableOutput();

            pid_t waitResult;
            do
            {
                waitResult = waitpid(pid, &status, WNOHANG);
            } while (waitResult == -1 && errno == EINTR);
            if (waitResult == pid)
            {
                childExited = true;
                break;
            }
            if (waitResult == -1)
            {
                waitFailed = true;
                break;
            }

            if (m_cancelRequested.load())
            {
                if (!terminationStarted)
                {
                    kill(-pid, SIGTERM);
                    terminationStarted = true;
                    terminationDeadline = std::chrono::steady_clock::now() + cancellationGrace;
                }
                else if (std::chrono::steady_clock::now() >= terminationDeadline)
                {
                    kill(-pid, SIGKILL);
                    do
                    {
                        waitResult = waitpid(pid, &status, 0);
                    } while (waitResult == -1 && errno == EINTR);
                    childExited = waitResult == pid;
                    waitFailed = !childExited;
                    break;
                }
            }

            pollfd outputPoll{pipefd[0], POLLIN | POLLHUP, 0};
            const int pollResult = poll(pipeOpen ? &outputPoll : nullptr, pipeOpen ? 1 : 0, 50);
            if (pollResult == -1 && errno != EINTR)
            {
                kill(-pid, SIGKILL);
                do
                {
                    waitResult = waitpid(pid, &status, 0);
                } while (waitResult == -1 && errno == EINTR);
                childExited = waitResult == pid;
                waitFailed = !childExited;
                break;
            }
        }

        drainAvailableOutput();
        if (!lineAccum.empty())
            ParseLine(lineAccum);

        close(pipefd[0]);
        {
            std::lock_guard lock(m_processMutex);
            m_childPid = 0;
        }

        return !waitFailed && WIFEXITED(status) ? WEXITSTATUS(status) : -1;
#endif
    }

    // ========================================================================
    // Output parsing
    // ========================================================================

    void BuildPipeline::ParseLine(const std::string& line)
    {
        // Detect CMake build progress: [  X%] or [ X/Y]
        static const std::regex progressPct(R"(\[\s*(\d+)%\])");
        static const std::regex progressFrac(R"(\[\s*(\d+)/(\d+)\])");

        std::smatch match;
        if (std::regex_search(line, match, progressPct))
        {
            const std::string text = match[1].str();
            float percent = 0.0f;
            const auto parsed = std::from_chars(text.data(), text.data() + text.size(), percent);
            if (parsed.ec == std::errc{} && parsed.ptr == text.data() + text.size() && std::isfinite(percent))
            {
                const float pct = std::clamp(percent, 0.0f, 100.0f) / 100.0f;
                m_progress.store(m_cooking.load() ? 0.10f + pct * 0.85f : 0.15f + pct * 0.80f);
            }
        }
        else if (std::regex_search(line, match, progressFrac))
        {
            const std::string currentText = match[1].str();
            const std::string totalText = match[2].str();
            float current = 0.0f;
            float total = 0.0f;
            const auto parsedCurrent =
                std::from_chars(currentText.data(), currentText.data() + currentText.size(), current);
            const auto parsedTotal = std::from_chars(totalText.data(), totalText.data() + totalText.size(), total);
            if (parsedCurrent.ec == std::errc{} && parsedTotal.ec == std::errc{} &&
                parsedCurrent.ptr == currentText.data() + currentText.size() &&
                parsedTotal.ptr == totalText.data() + totalText.size() && std::isfinite(current) &&
                std::isfinite(total) && total > 0.0f)
            {
                const float pct = std::clamp(current / total, 0.0f, 1.0f);
                m_progress.store(m_cooking.load() ? 0.10f + pct * 0.85f : 0.15f + pct * 0.80f);

                std::lock_guard lk(m_statusMutex);
                m_statusText = (m_cooking.load() ? "Cooking assets [" : "Compiling [") + match[1].str() + "/" +
                               match[2].str() + "]";
            }
        }

        // Classify severity
        BuildLogLine::Level level = BuildLogLine::Level::Info;
        if (line.find("error") != std::string::npos || line.find("Error") != std::string::npos ||
            line.find("FAILED") != std::string::npos)
        {
            level = BuildLogLine::Level::Error;
        }
        else if (line.find("warning") != std::string::npos || line.find("Warning") != std::string::npos)
        {
            level = BuildLogLine::Level::Warning;
        }

        PushLog(level, line);
    }

    void BuildPipeline::PushLog(BuildLogLine::Level level, std::string text)
    {
        std::lock_guard lk(m_logMutex);
        m_logQueue.push_back({level, std::move(text)});
    }

} // namespace SparkEditor
