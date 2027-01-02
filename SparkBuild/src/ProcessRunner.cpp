#include "ProcessRunner.h"
#include "PathSecurity.h"
#include <cctype>
#include <chrono>
#include <cstring>
#include <vector>

#ifdef SPARK_PLATFORM_UNIX
#include <unistd.h>
#include <sys/wait.h>
#include <signal.h>
#include <fcntl.h>
#include <cerrno>
#endif

namespace SparkBuild
{
    namespace
    {
        std::vector<std::string> SplitArgs(const std::string& command)
        {
            std::vector<std::string> args;
            std::string current;
            char quote = 0;
            bool tokenStarted = false;

            for (size_t i = 0; i < command.size(); ++i)
            {
                char c = command[i];
                if (c == '\\')
                {
                    tokenStarted = true;
#ifdef SPARK_PLATFORM_WINDOWS
                    size_t end = i;
                    while (end < command.size() && command[end] == '\\')
                        ++end;
                    const size_t count = end - i;
                    if (end < command.size() && command[end] == '"')
                    {
                        current.append(count / 2, '\\');
                        if (count % 2 != 0)
                            current.push_back('"');
                        else
                            quote = quote == '"' ? 0 : '"';
                        i = end;
                    }
                    else
                    {
                        current.append(count, '\\');
                        i = end - 1;
                    }
#else
                    if (quote != '\'' && i + 1 < command.size() &&
                        (command[i + 1] == '"' || command[i + 1] == '\\' ||
                         (quote == 0 && std::isspace(static_cast<unsigned char>(command[i + 1])))))
                    {
                        current.push_back(command[++i]);
                    }
                    else
                    {
                        current.push_back(c);
                    }
#endif
                    continue;
                }

                if (c == '"'
#ifndef SPARK_PLATFORM_WINDOWS
                    || c == '\''
#endif
                )
                {
                    tokenStarted = true;
#ifdef SPARK_PLATFORM_WINDOWS
                    if (quote == '"' && i + 1 < command.size() && command[i + 1] == '"')
                    {
                        current.push_back('"');
                        ++i;
                        continue;
                    }
#endif
                    if (quote == 0)
                    {
                        quote = c;
                    }
                    else if (quote == c)
                    {
                        quote = 0;
                    }
                    else
                    {
                        current.push_back(c);
                    }
                    continue;
                }

                if (std::isspace(static_cast<unsigned char>(c)) && quote == 0)
                {
                    if (tokenStarted)
                    {
                        args.push_back(current);
                        current.clear();
                        tokenStarted = false;
                    }
                    continue;
                }

                tokenStarted = true;
                current.push_back(c);
            }

            if (quote != 0 || command.find('\0') != std::string::npos)
            {
                return {};
            }
            if (tokenStarted)
            {
                args.push_back(current);
            }

            return args;
        }

        // A bare program name is resolved through PathSecurity so neither the
        // application directory nor the current directory can supply the tool
        // (CreateProcess, and execvp given an empty PATH entry, search them).
        // Returns false when a bare name has no trusted match.
        bool ResolveProgram(std::vector<std::string>& args, std::string& resolved)
        {
            resolved.clear();
            if (args[0].empty())
            {
                return false;
            }
            if (!PathSecurity::IsBareProgramName(args[0]))
            {
#ifdef SPARK_PLATFORM_WINDOWS
                if (args[0].find_first_of("/\\:") == std::string::npos)
                    return false;
#endif
                return true;
            }
            resolved = PathSecurity::ResolveExecutable(args[0]);
            if (resolved.empty())
            {
                return false;
            }
            args[0] = resolved;
            return true;
        }

#ifdef SPARK_PLATFORM_WINDOWS
        std::wstring Utf8ToWide(const std::string& value)
        {
            if (value.empty())
                return {};
            UINT codePage = CP_UTF8;
            DWORD flags = MB_ERR_INVALID_CHARS;
            int size = ::MultiByteToWideChar(codePage, flags, value.data(), static_cast<int>(value.size()), nullptr, 0);
            if (size <= 0)
            {
                // Filesystem::path::string() can use the active ANSI code page.
                codePage = CP_ACP;
                flags = 0;
                size = ::MultiByteToWideChar(codePage, flags, value.data(), static_cast<int>(value.size()), nullptr, 0);
            }
            if (size <= 0)
                return {};
            std::wstring result(static_cast<size_t>(size), L'\0');
            if (::MultiByteToWideChar(codePage, flags, value.data(), static_cast<int>(value.size()), result.data(),
                                      size) != size)
                return {};
            return result;
        }

        std::string QuoteWindowsArgument(const std::string& argument)
        {
            if (argument.empty())
            {
                return "\"\"";
            }

            const bool needsQuotes = argument.find_first_of(" \t\"") != std::string::npos;
            if (!needsQuotes)
            {
                return argument;
            }

            std::string quoted = "\"";
            size_t backslashes = 0;
            for (char c : argument)
            {
                if (c == '\\')
                {
                    ++backslashes;
                    continue;
                }
                if (c == '"')
                {
                    quoted.append(backslashes * 2 + 1, '\\');
                    quoted.push_back(c);
                }
                else
                {
                    quoted.append(backslashes, '\\');
                    quoted.push_back(c);
                }
                backslashes = 0;
            }
            quoted.append(backslashes * 2, '\\');
            quoted.push_back('"');
            return quoted;
        }
#else
        bool ProcessGroupExists(pid_t processGroup) noexcept
        {
            if (processGroup <= 1)
            {
                return false;
            }
            if (::kill(-processGroup, 0) == 0)
            {
                return true;
            }
            return errno == EPERM;
        }

        void WaitForProcessGroupExit(pid_t processGroup, std::chrono::milliseconds timeout) noexcept
        {
            const auto deadline = std::chrono::steady_clock::now() + timeout;
            while (ProcessGroupExists(processGroup) && std::chrono::steady_clock::now() < deadline)
            {
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
        }

        void TerminateProcessGroup(pid_t processGroup) noexcept
        {
            if (processGroup <= 1 || !ProcessGroupExists(processGroup))
            {
                return;
            }

            (void)::kill(-processGroup, SIGTERM);
            WaitForProcessGroupExit(processGroup, std::chrono::milliseconds(500));
            if (!ProcessGroupExists(processGroup))
            {
                return;
            }

            (void)::kill(-processGroup, SIGKILL);
            WaitForProcessGroupExit(processGroup, std::chrono::milliseconds(500));
        }
#endif
    } // namespace

    std::vector<std::string> ProcessRunner::SplitCommandLine(const std::string& command)
    {
        return SplitArgs(command);
    }

    ProcessRunner::ProcessRunner() {}

    ProcessRunner::~ProcessRunner()
    {
        m_shuttingDown.store(true);
        Cancel();
        std::thread activeThread;
        {
            std::lock_guard<std::mutex> lock(m_threadMutex);
            activeThread = std::move(m_thread);
        }
        if (activeThread.joinable())
        {
            if (activeThread.get_id() == std::this_thread::get_id())
            {
                activeThread.detach();
            }
            else
            {
                activeThread.join();
            }
        }
    }

    bool ProcessRunner::RunAsync(const std::string& command, const std::string& workingDir, OutputCallback onOutput,
                                 CompletionCallback onComplete)
    {
        std::vector<std::string> args = SplitCommandLine(command);
        if (args.empty())
        {
            return false;
        }
        const std::string program = args.front();
        args.erase(args.begin());
        return RunAsyncArgs(program, args, workingDir, std::move(onOutput), std::move(onComplete));
    }

    bool ProcessRunner::RunAsyncArgs(const std::string& program, const std::vector<std::string>& arguments,
                                     const std::string& workingDir, OutputCallback onOutput,
                                     CompletionCallback onComplete)
    {
        if (program.empty() || program.find('\0') != std::string::npos || workingDir.find('\0') != std::string::npos)
        {
            return false;
        }
        std::vector<std::string> args;
        args.reserve(arguments.size() + 1);
        args.push_back(program);
        for (const std::string& argument : arguments)
        {
            if (argument.find('\0') != std::string::npos)
            {
                return false;
            }
            args.push_back(argument);
        }
        std::string resolvedProgram;
        if (!ResolveProgram(args, resolvedProgram))
        {
            return false;
        }
        std::lock_guard<std::mutex> lock(m_threadMutex);
        if (m_shuttingDown.load() || m_running.load())
        {
            return false;
        }

        // CompleteAsync detaches a finishing worker before it invokes the
        // callback, so callback reentry never encounters its own thread here.
        if (m_thread.joinable())
        {
            return false;
        }

        m_cancelRequested.store(false);
        m_running.store(true);
        try
        {
            m_thread = std::thread(&ProcessRunner::AsyncThreadFunc, this, std::move(args), workingDir,
                                   std::move(onOutput), std::move(onComplete));
        }
        catch (...)
        {
            m_running.store(false);
            throw;
        }
        return true;
    }

    void ProcessRunner::CompleteAsync(int exitCode, bool success, const CompletionCallback& onComplete)
    {
        m_exitCode = exitCode;
        {
            std::lock_guard<std::mutex> lock(m_threadMutex);
            if (m_thread.joinable() && m_thread.get_id() == std::this_thread::get_id())
            {
                m_thread.detach();
            }
            m_running.store(false);
        }

        // This must be the final operation. The callback is allowed to start a
        // replacement run or destroy the runner; do not touch object state
        // after invoking it.
        if (onComplete)
        {
            onComplete(exitCode, success);
        }
    }

    void ProcessRunner::Cancel()
    {
        m_cancelRequested.store(true);
#ifdef SPARK_PLATFORM_WINDOWS
        HANDLE process = nullptr;
        HANDLE job = nullptr;
        {
            std::lock_guard<std::mutex> lock(m_processMutex);
            if (m_hProcess)
            {
                (void)::DuplicateHandle(::GetCurrentProcess(), m_hProcess, ::GetCurrentProcess(), &process, SYNCHRONIZE,
                                        FALSE, 0);
            }
            if (m_hJob)
            {
                (void)::DuplicateHandle(::GetCurrentProcess(), m_hJob, ::GetCurrentProcess(), &job,
                                        JOB_OBJECT_TERMINATE, FALSE, 0);
            }
        }

        if (job)
        {
            (void)::TerminateJobObject(job, 1);
        }
        if (process)
        {
            (void)::WaitForSingleObject(process, 5000);
        }
        if (job)
        {
            ::CloseHandle(job);
        }
        if (process)
        {
            ::CloseHandle(process);
        }
#else
        pid_t processGroup = -1;
        {
            std::lock_guard<std::mutex> lock(m_processMutex);
            processGroup = m_childPid;
        }
        TerminateProcessGroup(processGroup);
#endif
    }

// ============================================================================
// Windows implementation
// ============================================================================
#ifdef SPARK_PLATFORM_WINDOWS

    int ProcessRunner::RunSync(const std::string& command, const std::string& workingDir, std::string& output)
    {
        output.clear();
        if (workingDir.find('\0') != std::string::npos)
            return -1;
        std::vector<std::string> args = SplitCommandLine(command);
        std::string resolvedProgram;
        if (args.empty() || !ResolveProgram(args, resolvedProgram))
        {
            return -1;
        }

        SECURITY_ATTRIBUTES sa = {};
        sa.nLength = sizeof(sa);
        sa.bInheritHandle = TRUE;

        HANDLE hReadPipe = nullptr, hWritePipe = nullptr;
        if (!CreatePipe(&hReadPipe, &hWritePipe, &sa, 0))
        {
            return -1;
        }
        if (!SetHandleInformation(hReadPipe, HANDLE_FLAG_INHERIT, 0))
        {
            CloseHandle(hWritePipe);
            CloseHandle(hReadPipe);
            return -1;
        }

        STARTUPINFOA si = {};
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
        si.hStdOutput = hWritePipe;
        si.hStdError = hWritePipe;
        si.wShowWindow = SW_HIDE;

        PROCESS_INFORMATION pi = {};
        std::string cmdLine;
        for (size_t i = 0; i < args.size(); ++i)
        {
            if (i > 0)
            {
                cmdLine.push_back(' ');
            }
            cmdLine += QuoteWindowsArgument(args[i]);
        }
        const char* dir = workingDir.empty() ? nullptr : workingDir.c_str();

        // A resolved absolute application name disables the implicit search entirely.
        const char* application = resolvedProgram.empty() ? nullptr : resolvedProgram.c_str();
        BOOL ok = CreateProcessA(application, cmdLine.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, dir,
                                 &si, &pi);
        CloseHandle(hWritePipe);

        if (!ok)
        {
            CloseHandle(hReadPipe);
            return -1;
        }

        char buf[4096];
        DWORD bytesRead;
        while (ReadFile(hReadPipe, buf, sizeof(buf), &bytesRead, nullptr) && bytesRead > 0)
        {
            output.append(buf, bytesRead);
        }

        DWORD exitCode = 1;
        const bool finished = WaitForSingleObject(pi.hProcess, INFINITE) == WAIT_OBJECT_0 &&
                              GetExitCodeProcess(pi.hProcess, &exitCode) != 0;

        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
        CloseHandle(hReadPipe);

        return finished ? static_cast<int>(exitCode) : -1;
    }

    void ProcessRunner::AsyncThreadFunc(std::vector<std::string> args, std::string workingDir, OutputCallback onOutput,
                                        CompletionCallback onComplete)
    {
        SECURITY_ATTRIBUTES sa = {};
        sa.nLength = sizeof(sa);
        sa.bInheritHandle = TRUE;

        HANDLE hReadPipe = nullptr, hWritePipe = nullptr;
        if (!CreatePipe(&hReadPipe, &hWritePipe, &sa, 0))
        {
            CompleteAsync(-1, false, onComplete);
            return;
        }
        if (!SetHandleInformation(hReadPipe, HANDLE_FLAG_INHERIT, 0))
        {
            CloseHandle(hWritePipe);
            CloseHandle(hReadPipe);
            CompleteAsync(-1, false, onComplete);
            return;
        }

        STARTUPINFOW si = {};
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
        si.hStdOutput = hWritePipe;
        si.hStdError = hWritePipe;
        si.wShowWindow = SW_HIDE;

        PROCESS_INFORMATION pi = {};
        std::string commandLine;
        for (const std::string& argument : args)
        {
            if (!commandLine.empty())
                commandLine.push_back(' ');
            commandLine += QuoteWindowsArgument(argument);
        }
        std::wstring wideProgram = Utf8ToWide(args.front());
        std::wstring wideCommand = Utf8ToWide(commandLine);
        std::wstring wideDirectory = Utf8ToWide(workingDir);
        if (wideProgram.empty() || wideCommand.empty() || (!workingDir.empty() && wideDirectory.empty()))
        {
            ::CloseHandle(hWritePipe);
            ::CloseHandle(hReadPipe);
            CompleteAsync(-1, false, onComplete);
            return;
        }

        HANDLE job = ::CreateJobObjectW(nullptr, nullptr);
        if (!job)
        {
            ::CloseHandle(hWritePipe);
            ::CloseHandle(hReadPipe);
            CompleteAsync(-1, false, onComplete);
            return;
        }

        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits = {};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (!::SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits)))
        {
            ::CloseHandle(job);
            ::CloseHandle(hWritePipe);
            ::CloseHandle(hReadPipe);
            CompleteAsync(-1, false, onComplete);
            return;
        }

        const BOOL ok = ::CreateProcessW(wideProgram.c_str(), wideCommand.data(), nullptr, nullptr, TRUE,
                                         CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr,
                                         workingDir.empty() ? nullptr : wideDirectory.c_str(), &si, &pi);
        ::CloseHandle(hWritePipe);

        if (!ok)
        {
            ::CloseHandle(job);
            ::CloseHandle(hReadPipe);
            CompleteAsync(-1, false, onComplete);
            return;
        }

        if (!::AssignProcessToJobObject(job, pi.hProcess))
        {
            (void)::TerminateProcess(pi.hProcess, 1);
            (void)::WaitForSingleObject(pi.hProcess, 5000);
            ::CloseHandle(pi.hProcess);
            ::CloseHandle(pi.hThread);
            ::CloseHandle(job);
            ::CloseHandle(hReadPipe);
            CompleteAsync(-1, false, onComplete);
            return;
        }

        {
            std::lock_guard<std::mutex> lock(m_processMutex);
            m_hProcess = pi.hProcess;
            m_hJob = job;
        }

        if (m_cancelRequested.load())
        {
            (void)::TerminateJobObject(job, 1);
        }
        else if (::ResumeThread(pi.hThread) == static_cast<DWORD>(-1))
        {
            (void)::TerminateJobObject(job, 1);
        }

        std::string lineBuffer;
        ReadPipeOutput(hReadPipe, onOutput, lineBuffer);

        if (!lineBuffer.empty() && onOutput)
        {
            onOutput(lineBuffer);
        }

        DWORD exitCode = 1;
        const bool finished = WaitForSingleObject(pi.hProcess, INFINITE) == WAIT_OBJECT_0 &&
                              GetExitCodeProcess(pi.hProcess, &exitCode) != 0;
        m_exitCode = finished ? static_cast<int>(exitCode) : -1;

        {
            std::lock_guard<std::mutex> lock(m_processMutex);
            m_hProcess = nullptr;
            m_hJob = nullptr;
        }

        ::CloseHandle(pi.hProcess);
        ::CloseHandle(pi.hThread);
        ::CloseHandle(job);
        ::CloseHandle(hReadPipe);

        bool success = finished && (exitCode == 0) && !m_cancelRequested.load();
        CompleteAsync(m_exitCode, success, onComplete);
    }

    void ProcessRunner::ReadPipeOutput(HANDLE hPipe, OutputCallback& onOutput, std::string& lineBuffer)
    {
        char buf[1024];
        DWORD bytesRead;

        // Cancellation terminates the entire job, closing every inherited
        // writer. Drain through EOF so already-produced output is not lost.
        while (true)
        {
            BOOL ok = ReadFile(hPipe, buf, sizeof(buf) - 1, &bytesRead, nullptr);
            if (!ok || bytesRead == 0)
            {
                break;
            }

            lineBuffer.append(buf, bytesRead);

            size_t pos;
            while ((pos = lineBuffer.find('\n')) != std::string::npos)
            {
                std::string line = lineBuffer.substr(0, pos);
                if (!line.empty() && line.back() == '\r')
                {
                    line.pop_back();
                }
                if (onOutput)
                {
                    onOutput(line);
                }
                lineBuffer = lineBuffer.substr(pos + 1);
            }
        }
    }

// ============================================================================
// Unix implementation (Linux / macOS)
// ============================================================================
#else

    int ProcessRunner::RunSync(const std::string& command, const std::string& workingDir, std::string& output)
    {
        output.clear();
        if (workingDir.find('\0') != std::string::npos)
        {
            return -1;
        }
        std::vector<std::string> args = SplitCommandLine(command);
        std::string resolvedProgram;
        if (args.empty() || !ResolveProgram(args, resolvedProgram))
        {
            return -1;
        }

        int pipefd[2];
        if (pipe(pipefd) != 0)
        {
            return -1;
        }

        pid_t pid = fork();
        if (pid == -1)
        {
            close(pipefd[0]);
            close(pipefd[1]);
            return -1;
        }

        if (pid == 0)
        {
            close(pipefd[0]);
            dup2(pipefd[1], STDOUT_FILENO);
            dup2(pipefd[1], STDERR_FILENO);
            close(pipefd[1]);

            if (!workingDir.empty() && chdir(workingDir.c_str()) != 0)
            {
                _exit(127);
            }

            std::vector<char*> argv;
            argv.reserve(args.size() + 1);
            for (auto& arg : args)
            {
                argv.push_back(arg.data());
            }
            argv.push_back(nullptr);

            execvp(args[0].c_str(), argv.data());
            _exit(127);
        }

        close(pipefd[1]);
        output.clear();
        char buf[4096];
        while (true)
        {
            ssize_t n = read(pipefd[0], buf, sizeof(buf));
            if (n < 0 && errno == EINTR)
            {
                continue;
            }
            if (n <= 0)
            {
                break;
            }
            output.append(buf, static_cast<size_t>(n));
        }
        close(pipefd[0]);

        int status = 0;
        pid_t waited = -1;
        do
        {
            waited = waitpid(pid, &status, 0);
        } while (waited < 0 && errno == EINTR);
        if (waited != pid)
        {
            return -1;
        }

        if (WIFEXITED(status))
        {
            return WEXITSTATUS(status);
        }
        return -1;
    }

    void ProcessRunner::AsyncThreadFunc(std::vector<std::string> args, std::string workingDir, OutputCallback onOutput,
                                        CompletionCallback onComplete)
    {
        int pipefd[2];
        if (pipe(pipefd) == -1)
        {
            CompleteAsync(-1, false, onComplete);
            return;
        }

        pid_t pid = fork();
        if (pid == -1)
        {
            close(pipefd[0]);
            close(pipefd[1]);
            CompleteAsync(-1, false, onComplete);
            return;
        }

        if (pid == 0)
        {
            // Child process
            if (setpgid(0, 0) != 0)
            {
                _exit(127);
            }
            close(pipefd[0]); // Close read end
            dup2(pipefd[1], STDOUT_FILENO);
            dup2(pipefd[1], STDERR_FILENO);
            close(pipefd[1]);

            if (!workingDir.empty())
            {
                if (chdir(workingDir.c_str()) != 0)
                {
                    _exit(127);
                }
            }

            std::vector<char*> argv;
            argv.reserve(args.size() + 1);
            for (std::string& argument : args)
            {
                argv.push_back(argument.data());
            }
            argv.push_back(nullptr);
            execv(args.front().c_str(), argv.data());
            _exit(127);
        }

        // Parent process
        close(pipefd[1]); // Close write end

        // Close the race with the child's pre-exec setpgid(). EACCES means the
        // child has already exec'd after successfully putting itself in the
        // requested group; ESRCH means it exited before cancellation mattered.
        if (setpgid(pid, pid) != 0 && errno != EACCES && errno != ESRCH)
        {
            (void)kill(pid, SIGKILL);
            while (waitpid(pid, nullptr, 0) < 0 && errno == EINTR)
            {
            }
            close(pipefd[0]);
            CompleteAsync(-1, false, onComplete);
            return;
        }

        {
            std::lock_guard<std::mutex> lock(m_processMutex);
            m_childPid = pid;
        }

        if (m_cancelRequested.load())
        {
            TerminateProcessGroup(pid);
        }

        std::string lineBuffer;
        ReadPipeOutput(pipefd[0], onOutput, lineBuffer);

        if (!lineBuffer.empty() && onOutput)
        {
            onOutput(lineBuffer);
        }

        close(pipefd[0]);

        int status = 0;
        pid_t waited = -1;
        do
        {
            waited = waitpid(pid, &status, 0);
        } while (waited < 0 && errno == EINTR);

        {
            std::lock_guard<std::mutex> lock(m_processMutex);
            m_childPid = -1;
        }

        if (waited == pid && WIFEXITED(status))
        {
            m_exitCode = WEXITSTATUS(status);
        }
        else
        {
            m_exitCode = -1;
        }

        bool success = (m_exitCode == 0) && !m_cancelRequested.load();
        CompleteAsync(m_exitCode, success, onComplete);
    }

    void ProcessRunner::ReadPipeOutput(int fd, OutputCallback& onOutput, std::string& lineBuffer)
    {
        char buf[1024];

        // Process-group cancellation closes every inherited writer. Drain
        // through EOF before reaping the group leader and firing completion.
        while (true)
        {
            ssize_t n = read(fd, buf, sizeof(buf) - 1);
            if (n < 0 && errno == EINTR)
            {
                continue;
            }
            if (n <= 0)
            {
                break;
            }

            lineBuffer.append(buf, static_cast<size_t>(n));

            size_t pos;
            while ((pos = lineBuffer.find('\n')) != std::string::npos)
            {
                std::string line = lineBuffer.substr(0, pos);
                if (!line.empty() && line.back() == '\r')
                {
                    line.pop_back();
                }
                if (onOutput)
                {
                    onOutput(line);
                }
                lineBuffer = lineBuffer.substr(pos + 1);
            }
        }
    }

#endif // SPARK_PLATFORM_UNIX

} // namespace SparkBuild
