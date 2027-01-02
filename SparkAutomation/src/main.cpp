#include "AutomationValidation.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <charconv>
#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <unordered_set>
#include <vector>

#ifndef SPARK_AUTOMATION_VERSION
#error "SPARK_AUTOMATION_VERSION must be supplied by the build system"
#endif

#ifdef _WIN32
#include <windows.h>
#else
#include <fcntl.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef __linux__
#include <sys/prctl.h>
#elif defined(__APPLE__)
#include <libproc.h>
#endif
#endif

namespace
{
    struct Plan
    {
        std::string name = "runtime";
        std::filesystem::path executable;
        std::filesystem::path workingDirectory = ".";
        std::filesystem::path capturedLog = "spark-automation.log";
        std::filesystem::path jsonReport;
        std::filesystem::path junitReport;
        std::vector<std::filesystem::path> screenshots;
        std::vector<std::string> logContains;
        std::vector<std::string> arguments;
        uint32_t frames = 0;
        uint32_t timeoutMs = 30'000;
        int expectedExit = 0;
    };

    struct ProcessResult
    {
        bool launched = false;
        bool timedOut = false;
        int exitCode = -1;
        uint64_t durationMs = 0;
        std::string error;
    };

    using Spark::Automation::ParseInteger;
    using Spark::Automation::PathFromUtf8;
    using Spark::Automation::PathUtf8;

    std::string Escape(std::string_view input, bool xml)
    {
        return Spark::Automation::EscapeReportText(input, xml);
    }

#ifndef _WIN32
    struct ProcessEntry
    {
        pid_t pid = 0;
        pid_t parent = 0;
    };

    bool ReadProcessTable(std::vector<ProcessEntry>& processes, std::string& error)
    {
        processes.clear();
#ifdef __linux__
        std::error_code iteratorError;
        for (std::filesystem::directory_iterator entry("/proc", iteratorError), end; entry != end;
             entry.increment(iteratorError))
        {
            if (iteratorError)
            {
                break;
            }
            const std::string name = entry->path().filename().string();
            pid_t pid = 0;
            const auto [parsed, parseError] = std::from_chars(name.data(), name.data() + name.size(), pid, 10);
            if (parseError != std::errc{} || parsed != name.data() + name.size() || pid <= 0)
            {
                continue;
            }

            std::ifstream stat(entry->path() / "stat");
            std::string line;
            if (!std::getline(stat, line))
            {
                continue;
            }
            const size_t commandEnd = line.rfind(')');
            if (commandEnd == std::string::npos || commandEnd + 2 >= line.size())
            {
                continue;
            }
            std::istringstream fields(line.substr(commandEnd + 2));
            char state = '\0';
            pid_t parent = 0;
            if (fields >> state >> parent)
            {
                processes.push_back({pid, parent});
            }
        }
        if (iteratorError)
        {
            error = "failed to enumerate /proc while containing timed-out process tree: " + iteratorError.message();
            return false;
        }
        return true;
#elif defined(__APPLE__)
        const int requiredBytes = proc_listpids(PROC_ALL_PIDS, 0, nullptr, 0);
        if (requiredBytes <= 0)
        {
            error = "failed to size the macOS process table while containing timed-out process tree";
            return false;
        }
        std::vector<pid_t> pids(static_cast<size_t>(requiredBytes) / sizeof(pid_t) + 64u);
        const int populatedBytes =
            proc_listpids(PROC_ALL_PIDS, 0, pids.data(), static_cast<int>(pids.size() * sizeof(pid_t)));
        if (populatedBytes < 0)
        {
            error = "failed to enumerate the macOS process table while containing timed-out process tree";
            return false;
        }
        pids.resize(static_cast<size_t>(populatedBytes) / sizeof(pid_t));
        for (const pid_t pid : pids)
        {
            if (pid <= 0)
                continue;
            proc_bsdinfo info{};
            if (proc_pidinfo(pid, PROC_PIDTBSDINFO, 0, &info, sizeof(info)) == static_cast<int>(sizeof(info)))
                processes.push_back({pid, static_cast<pid_t>(info.pbi_ppid)});
        }
        return true;
#else
        error = "process-tree containment is not implemented on this POSIX platform";
        return false;
#endif
    }

    bool KillProcessTree(pid_t root, std::string& error)
    {
        // Freeze the original process group first. Descendants that created their own
        // session/group are discovered below and frozen individually before anything
        // is killed, preserving their ancestry long enough to contain them reliably.
        (void)kill(-root, SIGSTOP);
        (void)kill(root, SIGSTOP);

        std::unordered_set<pid_t> victims{root};
        unsigned stableScans = 0;
        for (unsigned scan = 0; scan < 20 && stableScans < 2; ++scan)
        {
            std::vector<ProcessEntry> processes;
            if (!ReadProcessTable(processes, error))
            {
                break;
            }

            bool addedAny = false;
            bool addedPass = true;
            while (addedPass)
            {
                addedPass = false;
                for (const ProcessEntry& process : processes)
                {
                    // Linux subreapers adopt descendants whose intermediate parent
                    // already exited, so direct children of this supervisor also
                    // belong to its otherwise single-child containment tree.
                    const bool isDescendant = victims.contains(process.parent) || process.parent == getpid();
                    if (process.pid == getpid() || !isDescendant)
                    {
                        continue;
                    }
                    if (victims.insert(process.pid).second)
                    {
                        (void)kill(process.pid, SIGSTOP);
                        addedAny = true;
                        addedPass = true;
                    }
                }
            }
            stableScans = addedAny ? 0u : stableScans + 1u;
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }

        // Kill individually discovered descendants in addition to the original
        // process group; session leaders are intentionally absent from that group.
        for (const pid_t victim : victims)
        {
            if (victim != root && kill(victim, SIGKILL) != 0 && errno != ESRCH && error.empty())
            {
                error = "failed to kill escaped descendant " + std::to_string(victim) + ": " + std::strerror(errno);
            }
        }
        (void)kill(-root, SIGKILL);
        if (kill(root, SIGKILL) != 0 && errno != ESRCH && error.empty())
        {
            error = "failed to kill timed-out process: " + std::string(std::strerror(errno));
        }
        return error.empty();
    }
#endif

    ProcessResult RunProcess(const Plan& plan)
    {
        ProcessResult result;
        const auto start = std::chrono::steady_clock::now();
        std::error_code ec;
        if (!plan.capturedLog.parent_path().empty())
        {
            std::filesystem::create_directories(plan.capturedLog.parent_path(), ec);
        }
#ifdef _WIN32
        SECURITY_ATTRIBUTES security{};
        security.nLength = sizeof(security);
        security.bInheritHandle = TRUE;
        HANDLE log = CreateFileW(plan.capturedLog.wstring().c_str(), GENERIC_WRITE, FILE_SHARE_READ, &security,
                                 CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (log == INVALID_HANDLE_VALUE)
        {
            result.error = "failed to create captured log";
            return result;
        }
        std::wstring command = Spark::Automation::QuoteWindowsArgument(plan.executable.native());
        for (const auto& argument : plan.arguments)
            command += L" " + Spark::Automation::QuoteWindowsArgument(Spark::Automation::WideFromUtf8(argument));
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        startup.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
        startup.hStdOutput = log;
        startup.hStdError = log;
        startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
        startup.wShowWindow = SW_HIDE;
        PROCESS_INFORMATION process{};
        const BOOL created = CreateProcessW(plan.executable.c_str(), command.data(), nullptr, nullptr, TRUE,
                                            CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr, plan.workingDirectory.c_str(),
                                            &startup, &process);
        const DWORD launchError = created ? ERROR_SUCCESS : GetLastError();
        CloseHandle(log);
        if (!created)
        {
            result.error = "failed to launch process (Windows error " + std::to_string(launchError) + ")";
            return result;
        }
        HANDLE job = CreateJobObjectW(nullptr, nullptr);
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (!job || !SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits)) ||
            !AssignProcessToJobObject(job, process.hProcess))
        {
            result.error = "failed to contain process tree in a Windows job";
            TerminateProcess(process.hProcess, 125);
            CloseHandle(process.hThread);
            CloseHandle(process.hProcess);
            if (job)
                CloseHandle(job);
            return result;
        }
        if (ResumeThread(process.hThread) == static_cast<DWORD>(-1))
        {
            result.error = "failed to resume process";
            TerminateJobObject(job, 125);
            CloseHandle(process.hThread);
            CloseHandle(process.hProcess);
            CloseHandle(job);
            return result;
        }
        result.launched = true;
        const DWORD wait = WaitForSingleObject(process.hProcess, plan.timeoutMs);
        if (wait != WAIT_OBJECT_0)
        {
            result.timedOut = wait == WAIT_TIMEOUT;
            if (!result.timedOut)
                result.error = "failed to wait for process";
            TerminateJobObject(job, 124);
            if (WaitForSingleObject(process.hProcess, 5000) != WAIT_OBJECT_0)
                result.error = "terminated process did not exit within 5 seconds";
        }
        DWORD exitCode = 0;
        if (GetExitCodeProcess(process.hProcess, &exitCode) && exitCode != STILL_ACTIVE)
            result.exitCode = static_cast<int>(exitCode);
        else
            result.error = "failed to obtain a completed process exit code";
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
        CloseHandle(job);
#else
        const int log = open(plan.capturedLog.c_str(), O_CREAT | O_TRUNC | O_WRONLY, 0644);
        if (log < 0)
        {
            result.error = "failed to create captured log";
            return result;
        }
#ifdef __linux__
        // Adopt orphaned grandchildren so a timed-out process cannot evade cleanup
        // by briefly double-forking while the process tree is being frozen.
        if (prctl(PR_SET_CHILD_SUBREAPER, 1) != 0)
        {
            result.error = "failed to enable Linux child-subreaper containment: " + std::string(std::strerror(errno));
            close(log);
            return result;
        }
#endif
        const pid_t child = fork();
        if (child == 0)
        {
            if (setpgid(0, 0) != 0 || dup2(log, STDOUT_FILENO) < 0 || dup2(log, STDERR_FILENO) < 0)
            {
                _exit(127);
            }
            if (log != STDOUT_FILENO && log != STDERR_FILENO)
            {
                close(log);
            }
            if (chdir(plan.workingDirectory.c_str()) != 0)
            {
                _exit(127);
            }
            std::vector<std::string> values{plan.executable.string()};
            values.insert(values.end(), plan.arguments.begin(), plan.arguments.end());
            std::vector<char*> argv;
            for (auto& value : values)
            {
                argv.push_back(value.data());
            }
            argv.push_back(nullptr);
            execv(values.front().c_str(), argv.data());
            _exit(127);
        }
        close(log);
        if (child < 0)
        {
            result.error = "failed to fork process";
            return result;
        }
        result.launched = true;
        (void)setpgid(child, child);
        int status = 0;
        bool reaped = false;
        const auto deadline = start + std::chrono::milliseconds(plan.timeoutMs);
        while (!reaped)
        {
            const pid_t waited = waitpid(child, &status, WNOHANG);
            if (waited == child)
            {
                reaped = true;
                break;
            }
            if (waited < 0)
            {
                if (errno == EINTR)
                {
                    continue;
                }
                result.error = "waitpid failed while monitoring process: " + std::string(std::strerror(errno));
                break;
            }
            if (std::chrono::steady_clock::now() >= deadline)
            {
                result.timedOut = true;
                (void)KillProcessTree(child, result.error);
                const auto reapDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
                while (std::chrono::steady_clock::now() < reapDeadline)
                {
                    const pid_t killed = waitpid(child, &status, WNOHANG);
                    if (killed == child)
                    {
                        reaped = true;
                        break;
                    }
                    if (killed < 0 && errno != EINTR)
                    {
                        result.error =
                            "waitpid failed while reaping timed-out process: " + std::string(std::strerror(errno));
                        break;
                    }
                    std::this_thread::sleep_for(std::chrono::milliseconds(10));
                }
#ifdef __linux__
                // Reap any descendants adopted through PR_SET_CHILD_SUBREAPER.
                while (waitpid(-1, nullptr, WNOHANG) > 0)
                {
                }
#endif
                if (!reaped && result.error.empty())
                {
                    result.error = "timed-out process could not be reaped within 5 seconds";
                }
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        if (reaped)
        {
            result.exitCode =
                WIFEXITED(status) ? WEXITSTATUS(status) : (WIFSIGNALED(status) ? 128 + WTERMSIG(status) : 128);
        }
#endif
        result.durationMs = static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count());
        return result;
    }

    bool WriteFile(const std::filesystem::path& path, const std::string& contents)
    {
        if (path.empty())
        {
            return true;
        }
        std::error_code ec;
        if (!path.parent_path().empty())
        {
            std::filesystem::create_directories(path.parent_path(), ec);
        }
        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        if (!output.is_open())
        {
            return false;
        }
        output.write(contents.data(), static_cast<std::streamsize>(contents.size()));
        output.flush();
        output.close();
        return !output.fail();
    }

    std::string DiagnosticTail(const std::string& log)
    {
        return Spark::Automation::DiagnosticTailUtf8(log, 12'000);
    }

    // Synchronous supervisor-thread reader. Memory is bounded independently of child log size.
    Spark::Automation::StreamingLog ReadCapturedLog(const std::filesystem::path& path,
                                                    const std::vector<std::string>& expectations, bool& readable)
    {
        Spark::Automation::StreamingLog log(expectations);
        std::ifstream input(path, std::ios::binary);
        std::array<char, 64ULL * 1024> chunk{};
        while (input.read(chunk.data(), chunk.size()) || input.gcount() > 0)
        {
            log.Append(std::string_view(chunk.data(), static_cast<size_t>(input.gcount())));
        }
        readable = input.is_open() && input.eof() && !input.bad();
        return log;
    }

    struct InstalledGameSdkOptions
    {
        std::filesystem::path engineBuild;
        std::filesystem::path repoRoot;
        std::filesystem::path scratch;
        std::string config = "Release";
        std::vector<std::string> modules;
        bool enabled = false;
    };

    // Resolve the build tool in the caller's environment so installed automation remains relocatable.
    std::filesystem::path ResolveCMakeExecutable()
    {
#ifdef _WIN32
        std::wstring buffer(32'768, L'\0');
        const DWORD length =
            SearchPathW(nullptr, L"cmake.exe", nullptr, static_cast<DWORD>(buffer.size()), buffer.data(), nullptr);
        if (length != 0 && length < buffer.size())
        {
            buffer.resize(length);
            return std::filesystem::path(buffer);
        }
#else
        const char* environment = std::getenv("PATH");
        std::istringstream paths(environment ? environment : "");
        for (std::string directory; std::getline(paths, directory, ':');)
        {
            const auto candidate = PathFromUtf8(directory.empty() ? "." : directory) / "cmake";
            if (access(candidate.c_str(), X_OK) == 0)
            {
                return std::filesystem::absolute(candidate);
            }
        }
#endif
        return {};
    }

    // Main-thread operation. Creates only fresh verifier directories and owns each child process until exit.
    int VerifyInstalledGameSdk(const InstalledGameSdkOptions& options, const Plan& reportPlan)
    {
        if (!Spark::Automation::ValidateInstalledGameSdkOptions(options.engineBuild, options.repoRoot, options.scratch,
                                                                options.config))
        {
            std::cerr << "Installed game SDK verification requires --engine-build-dir, --repo-root, --scratch-dir "
                         "and --config Release|Debug with an existing configured engine build and source tree.\n";
            return 2;
        }
        const auto modules =
            options.modules.empty() ? std::vector<std::string>{"EmptyProject", "SparkGameFPS"} : options.modules;
        std::error_code ec;
        const auto scratch = std::filesystem::weakly_canonical(std::filesystem::absolute(options.scratch), ec);
        if (ec)
        {
            return 2;
        }
        const auto stage = scratch / "game-sdk";
        const auto cmake = ResolveCMakeExecutable();
        if (cmake.empty())
        {
            std::cerr << "Installed game SDK verification requires cmake on PATH.\n";
            return 2;
        }
        std::vector<std::filesystem::path> freshDirectories{stage, scratch / "logs"};
        for (const auto& module : modules)
        {
            freshDirectories.push_back(scratch / (module + "-build"));
        }
        std::vector<std::filesystem::path> reports;
        const auto repo = std::filesystem::canonical(options.repoRoot, ec);
        if (ec)
        {
            return 2;
        }
        const auto engine = std::filesystem::canonical(options.engineBuild, ec);
        if (ec)
        {
            return 2;
        }
        if (Spark::Automation::PathsOverlap(scratch, repo) || Spark::Automation::PathsOverlap(scratch, engine))
        {
            std::cerr << "Installed verifier scratch directory must not overlap the repository or engine build tree.\n";
            return 2;
        }
        for (const auto& report : {reportPlan.jsonReport, reportPlan.junitReport})
        {
            if (report.empty())
            {
                continue;
            }
            const auto resolved = std::filesystem::weakly_canonical(std::filesystem::absolute(report), ec);
            if (ec || resolved == repo || resolved == engine || resolved == cmake)
            {
                return 2;
            }
            // A new report in the working directory is fine. Never truncate an existing source or build input.
            if ((std::filesystem::exists(resolved, ec) &&
                 (Spark::Automation::IsConfinedScreenshot(repo, resolved) ||
                  Spark::Automation::IsConfinedScreenshot(engine, resolved))) ||
                ec)
            {
                return 2;
            }
            for (const auto& directory : freshDirectories)
            {
                if (resolved == directory || Spark::Automation::IsConfinedScreenshot(directory, resolved))
                {
                    return 2;
                }
            }
            for (const auto& other : reports)
            {
                if (resolved == other || std::filesystem::equivalent(resolved, other, ec))
                {
                    return 2;
                }
                ec.clear();
            }
            reports.push_back(resolved);
        }
        for (const auto& directory : freshDirectories)
        {
            if (std::filesystem::exists(directory, ec) || ec)
            {
                std::cerr << "Installed verifier requires a fresh output directory: " << PathUtf8(directory) << '\n';
                return 2;
            }
        }
        std::filesystem::create_directories(scratch / "logs", ec);
        if (ec)
        {
            return 2;
        }

        struct Step
        {
            std::string name;
            ProcessResult process;
            std::filesystem::path log;
            std::string tail;
        };
        std::vector<Step> steps;
        std::vector<std::string> failures;
        std::vector<std::filesystem::path> artifacts;
        const auto start = std::chrono::steady_clock::now();
        auto run = [&](const std::string& name, std::vector<std::string> arguments)
        {
            Plan child;
            child.executable = cmake;
            child.workingDirectory = scratch;
            child.capturedLog = scratch / "logs" / (name + ".log");
            child.arguments = std::move(arguments);
            child.timeoutMs = reportPlan.timeoutMs;
            Step step{name, RunProcess(child), child.capturedLog, {}};
            bool readable = false;
            const auto captured = ReadCapturedLog(step.log, {}, readable);
            step.tail = DiagnosticTail(captured.Tail());
            const bool passed = step.process.launched && !step.process.timedOut && step.process.error.empty() &&
                                step.process.exitCode == 0 && readable;
            if (!passed)
            {
                failures.push_back(name + " failed" + (step.process.error.empty() ? "" : ": " + step.process.error));
            }
            steps.push_back(std::move(step));
            return passed;
        };

        std::string generator;
        std::string platform;
        std::string toolset;
        std::string compiler;
        std::string makeProgram;
        std::ifstream cache(options.engineBuild / "CMakeCache.txt");
        for (std::string line; std::getline(cache, line);)
        {
            for (const auto& item : {std::pair{"CMAKE_GENERATOR:INTERNAL=", &generator},
                                     std::pair{"CMAKE_GENERATOR_PLATFORM:INTERNAL=", &platform},
                                     std::pair{"CMAKE_GENERATOR_TOOLSET:INTERNAL=", &toolset},
                                     std::pair{"CMAKE_CXX_COMPILER:FILEPATH=", &compiler},
                                     std::pair{"CMAKE_CXX_COMPILER:STRING=", &compiler},
                                     std::pair{"CMAKE_MAKE_PROGRAM:FILEPATH=", &makeProgram}})
            {
                if (line.starts_with(item.first))
                {
                    *item.second = line.substr(std::strlen(item.first));
                }
            }
        }
#ifdef _WIN32
        if (generator.find("Ninja") != std::string::npos)
        {
            // MinGW/WinLibs ninja.exe lacks a Windows UTF-8 activeCodePage manifest and fails
            // chdir() on non-ACP Unicode scratch/repo directories. Prefer Visual Studio's
            // UTF-8-manifested bundled Ninja binary whenever available on Windows.
            std::vector<std::filesystem::path> candidates;
            if (cmake.has_parent_path())
                candidates.push_back(cmake.parent_path().parent_path().parent_path() / "Ninja" / "ninja.exe");
            if (const wchar_t* pf = _wgetenv(L"ProgramFiles"))
            {
                const std::filesystem::path vsRoot = std::filesystem::path(pf) / L"Microsoft Visual Studio";
                for (const wchar_t* year : {L"2026", L"2022", L"18"})
                {
                    for (const wchar_t* edition : {L"Enterprise", L"Professional", L"Community", L"BuildTools"})
                    {
                        candidates.push_back(vsRoot / year / edition /
                                             L"Common7/IDE/CommonExtensions/Microsoft/CMake/Ninja/ninja.exe");
                    }
                }
            }
            for (const auto& candidate : candidates)
            {
                std::error_code ninjaEc;
                if (std::filesystem::is_regular_file(candidate, ninjaEc) && !ninjaEc)
                {
                    makeProgram = PathUtf8(candidate);
                    break;
                }
            }
        }
#endif
        bool proceed = run("install", {"--install", PathUtf8(options.engineBuild), "--prefix", PathUtf8(stage),
                                       "--component", "game-sdk", "--config", options.config});
        if (proceed)
        {
            if (std::filesystem::exists(stage / "include/SparkEngine", ec) || ec)
            {
                failures.emplace_back("game-sdk installed private engine headers under include/SparkEngine");
                proceed = false;
            }
            for (const auto& required : {"include/Spark/SparkSDK.h", "lib/cmake/SparkEngine/SparkEngineConfig.cmake"})
            {
                if (!std::filesystem::is_regular_file(stage / required, ec) || ec)
                {
                    failures.push_back(std::string("game-sdk is missing required installed file: ") + required);
                    proceed = false;
                }
            }
        }
        for (const auto& module : modules)
        {
            if (!proceed)
            {
                break;
            }
            const auto templateSource = options.repoRoot / "Templates" / module;
            const bool isTemplate = std::filesystem::is_directory(templateSource, ec) && !ec;
            ec.clear();
            const auto source = isTemplate ? templateSource : (options.repoRoot / "GameModules" / module);
            const auto build = scratch / (module + "-build");
            std::vector<std::string> configure{"-S",
                                               PathUtf8(source),
                                               "-B",
                                               PathUtf8(build),
                                               "-DSparkEngine_DIR=" + PathUtf8(stage / "lib/cmake/SparkEngine"),
                                               "-DCMAKE_BUILD_TYPE=" + options.config};
            if (!generator.empty())
            {
                configure.insert(configure.end(), {"-G", generator});
            }
            if (!platform.empty())
            {
                configure.insert(configure.end(), {"-A", platform});
            }
            if (!toolset.empty())
            {
                configure.insert(configure.end(), {"-T", toolset});
            }
            if (!compiler.empty() && !generator.starts_with("Visual Studio"))
            {
                configure.push_back("-DCMAKE_CXX_COMPILER=" + compiler);
            }
            if (!makeProgram.empty() && !generator.starts_with("Visual Studio"))
            {
                configure.push_back("-DCMAKE_MAKE_PROGRAM=" + makeProgram);
            }
            // Avoid spawning additional MSBuild worker nodes for the standalone object-library build.
            const char* jobs = generator.starts_with("Visual Studio") ? "1" : "2";
            if (!run(module + "-configure", std::move(configure)) ||
                !run(module + "-build",
                     {"--build", PathUtf8(build), "--config", options.config, "--target", module, "--parallel", jobs}))
            {
                proceed = false;
                continue;
            }
            bool found = false;
            for (std::filesystem::recursive_directory_iterator entry(build, ec), end; !ec && entry != end;
                 entry.increment(ec))
            {
                const auto& path = entry->path();
                const auto extension = path.extension();
                if (!entry->is_regular_file(ec) || (path.stem() != module && path.stem() != "lib" + module) ||
                    (extension != ".dll" && extension != ".so" && extension != ".dylib"))
                {
                    continue;
                }
                const auto sidecar = PathFromUtf8(PathUtf8(path) + ".sparkabi");
                if (std::filesystem::is_regular_file(sidecar, ec) && !ec && std::filesystem::file_size(path, ec) > 0 &&
                    !ec && std::filesystem::file_size(sidecar, ec) > 0 && !ec)
                {
                    artifacts.push_back(path);
                    artifacts.push_back(sidecar);
                    found = true;
                    break;
                }
            }
            if (!found)
            {
                failures.push_back(module + " did not produce a module binary and .sparkabi sidecar");
                proceed = false;
            }
        }
        const bool passed = failures.empty();
        const auto duration =
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
        std::ostringstream json;
        json << "{\n  \"schemaVersion\": 1,\n  \"name\": \"verify-installed-game-sdk\",\n  \"passed\": "
             << (passed ? "true" : "false") << ",\n  \"config\": \"" << options.config << "\",\n  \"sdkPrefix\": \""
             << Escape(PathUtf8(stage), false) << "\",\n  \"durationMs\": " << duration << ",\n  \"steps\": [";
        for (size_t index = 0; index < steps.size(); ++index)
        {
            const auto& step = steps[index];
            json << (index ? "," : "") << "\n    {\"name\": \"" << Escape(step.name, false) << R"(", "launched": )"
                 << (step.process.launched ? "true" : "false")
                 << ", \"timedOut\": " << (step.process.timedOut ? "true" : "false") << R"(, "exitCode": )"
                 << step.process.exitCode << R"(, "capturedLogPath": ")" << Escape(PathUtf8(step.log), false)
                 << R"(", "capturedLogTail": ")" << Escape(step.tail, false) << "\"}";
        }
        json << "\n  ],\n  \"artifacts\": [";
        for (size_t index = 0; index < artifacts.size(); ++index)
        {
            json << (index ? ", " : "") << "\"" << Escape(PathUtf8(artifacts[index]), false) << "\"";
        }
        json << "],\n  \"failures\": [";
        for (size_t index = 0; index < failures.size(); ++index)
        {
            json << (index ? ", " : "") << "\"" << Escape(failures[index], false) << "\"";
        }
        json << "]\n}\n";
        std::ostringstream junit;
        junit
            << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<testsuite name=\"SparkAutomation\" tests=\"1\" failures=\""
            << (passed ? 0 : 1) << R"("><testcase name="verify-installed-game-sdk">)";
        if (!passed)
        {
            junit << "<failure message=\"installed game SDK verification failed\">";
            for (const auto& failure : failures)
            {
                junit << Escape(failure + "\n", true);
            }
            junit << "</failure>";
        }
        junit << "<system-out>";
        for (const auto& step : steps)
        {
            junit << Escape(step.name + "\n" + step.tail + "\n", true);
        }
        junit << "</system-out></testcase></testsuite>\n";
        if (!WriteFile(reportPlan.jsonReport, json.str()) || !WriteFile(reportPlan.junitReport, junit.str()))
        {
            return 3;
        }
        std::cout << json.str();
        return passed ? 0 : 1;
    }

    constexpr std::array<std::string_view, 21> kSupportedInstalledSdkModules = {
        "Blank3D",
        "Cinematic",
        "EmptyProject",
        "FPSStarter",
        "MMOStarter",
        "MultiplayerArena",
        "PlatformerKit",
        "RPGStarter",
        "ThirdPersonStarter",
        "TopDownStarter",
        "SparkGameFPS",
        "SparkGamePlatformer",
        "SparkGameRTS",
        "SparkGameVisualScript",
        "SparkGame",
        "SparkGameOpenWorld",
        "SparkGameRPG",
        "SparkGameARPG",
        "SparkGameRacing",
        "SparkGameMMO",
        "SparkGameMMOFPS",
    };

    void Usage()
    {
        std::cout << "SparkAutomation " SPARK_AUTOMATION_VERSION "\n"
                     "Usage: SparkAutomation --executable <path> [--working-dir <dir>] [--frames N] "
                     "[--timeout-ms N] [--expected-exit N] [--screenshot <path>] [--log-contains <text>] "
                     "[--captured-log <path>] [--json <path>] [--junit <path>] [--version] [-- <runtime args>]\n";
        std::cout << "       SparkAutomation --verify-installed-game-sdk --engine-build-dir <dir> --repo-root <dir> "
                     "--scratch-dir <dir> [--config Release|Debug] "
                     "[--module <TemplateName|PureSdkGameModuleName>] "
                     "[--json-report <path>] [--junit-report <path>]\n";
    }
} // namespace

int AutomationMain(const std::vector<std::string>& argv)
{
    const size_t argc = argv.size();
    if (argc == 2 && (std::string(argv[1]) == "--version" || std::string(argv[1]) == "-version"))
    {
        std::cout << "SparkAutomation " SPARK_AUTOMATION_VERSION "\n";
        return 0;
    }

    Plan plan;
    InstalledGameSdkOptions installed;
    bool timeoutSpecified = false;
    bool runtimeArguments = false;
    bool runtimeOption = false;
    bool verifierOption = false;
    for (size_t index = 1; index < argc; ++index)
    {
        const std::string& argument = argv[index];
        if (runtimeArguments)
        {
            plan.arguments.push_back(argument);
            continue;
        }
        if (argument == "--")
        {
            runtimeArguments = true;
            continue;
        }
        if (argument == "--help" || argument == "-h")
        {
            Usage();
            return 0;
        }
        if (argument == "--verify-installed-game-sdk")
        {
            if (installed.enabled)
            {
                return 2;
            }
            installed.enabled = true;
            continue;
        }
        if (index + 1 >= argc)
        {
            Usage();
            return 2;
        }
        const std::string& value = argv[++index];
        if (argument == "--engine-build-dir" || argument == "--repo-root" || argument == "--scratch-dir" ||
            argument == "--config" || argument == "--module")
        {
            if (value.empty())
            {
                return 2;
            }
            verifierOption = true;
        }
        else if (argument != "--json" && argument != "--json-report" && argument != "--junit" &&
                 argument != "--junit-report" && argument != "--timeout-ms")
        {
            runtimeOption = true;
        }
        try
        {
            if (argument == "--name")
            {
                plan.name = value;
            }
            else if (argument == "--executable")
            {
                plan.executable = PathFromUtf8(value);
            }
            else if (argument == "--working-dir")
            {
                plan.workingDirectory = PathFromUtf8(value);
            }
            else if (argument == "--captured-log")
            {
                plan.capturedLog = PathFromUtf8(value);
            }
            else if (argument == "--json" || argument == "--json-report")
            {
                plan.jsonReport = PathFromUtf8(value);
            }
            else if (argument == "--junit" || argument == "--junit-report")
            {
                plan.junitReport = PathFromUtf8(value);
            }
            else if (argument == "--screenshot")
            {
                plan.screenshots.push_back(PathFromUtf8(value));
            }
            else if (argument == "--log-contains")
            {
                plan.logContains.push_back(value);
            }
            else if (argument == "--engine-build-dir")
            {
                installed.engineBuild = std::filesystem::absolute(PathFromUtf8(value));
            }
            else if (argument == "--repo-root")
            {
                installed.repoRoot = std::filesystem::absolute(PathFromUtf8(value));
            }
            else if (argument == "--scratch-dir")
            {
                installed.scratch = PathFromUtf8(value);
            }
            else if (argument == "--config")
            {
                installed.config = value;
            }
            else if (argument == "--module")
            {
                const bool supportedModule =
                    std::find(kSupportedInstalledSdkModules.begin(), kSupportedInstalledSdkModules.end(),
                              std::string_view(value)) != kSupportedInstalledSdkModules.end();
                if (!supportedModule ||
                    std::find(installed.modules.begin(), installed.modules.end(), value) != installed.modules.end())
                {
                    throw std::invalid_argument("invalid or duplicate module");
                }
                installed.modules.push_back(value);
            }
            else if (argument == "--frames")
            {
                if (!ParseInteger(value, plan.frames, false))
                {
                    throw std::invalid_argument("invalid frame count");
                }
            }
            else if (argument == "--timeout-ms")
            {
                if (!ParseInteger(value, plan.timeoutMs, false))
                {
                    throw std::invalid_argument("invalid timeout");
                }
                timeoutSpecified = true;
            }
            else if (argument == "--expected-exit")
            {
                if (!ParseInteger(value, plan.expectedExit, true))
                {
                    throw std::invalid_argument("invalid expected exit code");
                }
            }
            else
            {
                throw std::invalid_argument("unknown argument");
            }
        }
        catch (const std::exception&)
        {
            std::cerr << "Invalid argument: " << argument << " " << value << '\n';
            return 2;
        }
    }
    if (installed.enabled)
    {
        if (!timeoutSpecified)
        {
            plan.timeoutMs = 600'000;
        }
        if (runtimeArguments || runtimeOption || plan.timeoutMs == 0)
        {
            return 2;
        }
        return VerifyInstalledGameSdk(installed, plan);
    }
    if (verifierOption)
    {
        return 2;
    }
    std::error_code pathError;
    if (plan.executable.empty() || plan.capturedLog.empty() ||
        !std::filesystem::is_regular_file(plan.executable, pathError) || pathError || plan.timeoutMs == 0 ||
        plan.logContains.end() != std::find(plan.logContains.begin(), plan.logContains.end(), std::string{}))
    {
        Usage();
        return 2;
    }
    plan.executable = std::filesystem::canonical(plan.executable, pathError);
    if (pathError)
    {
        return 2;
    }
    plan.workingDirectory = std::filesystem::canonical(plan.workingDirectory, pathError);
    if (pathError || !std::filesystem::is_directory(plan.workingDirectory, pathError) || pathError)
    {
        return 2;
    }
    plan.capturedLog = std::filesystem::weakly_canonical(std::filesystem::absolute(plan.capturedLog), pathError);
    if (pathError)
    {
        return 2;
    }
    std::vector<std::filesystem::path> outputs{plan.capturedLog};
    for (const auto& report : {plan.jsonReport, plan.junitReport})
    {
        if (report.empty())
        {
            continue;
        }
        const auto resolved = std::filesystem::weakly_canonical(std::filesystem::absolute(report), pathError);
        if (pathError)
        {
            return 2;
        }
        outputs.push_back(resolved);
    }
    for (auto& screenshot : plan.screenshots)
    {
        if (screenshot.is_relative())
        {
            screenshot = plan.workingDirectory / screenshot;
        }
        const auto status = std::filesystem::symlink_status(screenshot, pathError);
        if (pathError && pathError != std::errc::no_such_file_or_directory)
        {
            return 2;
        }
        if (std::filesystem::is_symlink(status))
        {
            return 2;
        }
        screenshot = std::filesystem::weakly_canonical(screenshot, pathError);
        if (pathError || !Spark::Automation::IsConfinedScreenshot(plan.workingDirectory, screenshot))
        {
            std::cerr << "Screenshot must be inside the working directory.\n";
            return 2;
        }
        outputs.push_back(screenshot);
    }
    for (size_t index = 0; index < outputs.size(); ++index)
    {
        const bool aliasesExecutable = std::filesystem::equivalent(outputs[index], plan.executable, pathError);
        bool aliasesOutput = false;
        for (size_t other = 0; other < index && !aliasesOutput; ++other)
        {
            aliasesOutput = std::filesystem::equivalent(outputs[index], outputs[other], pathError);
        }
        if (outputs[index] == plan.executable || aliasesExecutable || aliasesOutput ||
            std::find(outputs.begin(), outputs.begin() + static_cast<std::ptrdiff_t>(index), outputs[index]) !=
                outputs.begin() + static_cast<std::ptrdiff_t>(index))
        {
            std::cerr << "Automation output paths must be distinct from each other and the executable.\n";
            return 2;
        }
    }
    if (plan.frames > 0)
    {
        plan.arguments.emplace_back("-test-frames");
        plan.arguments.push_back(std::to_string(plan.frames));
    }

    std::vector<std::string> failures;
    for (const auto& screenshot : plan.screenshots)
    {
        std::error_code ec;
        const auto status = std::filesystem::symlink_status(screenshot, ec);
        if (ec == std::errc::no_such_file_or_directory)
        {
            ec.clear();
        }
        if (ec)
        {
            failures.push_back("could not inspect pre-existing screenshot: " + PathUtf8(screenshot));
            continue;
        }
        if (!std::filesystem::exists(status))
        {
            continue;
        }
        if (!std::filesystem::is_regular_file(status))
        {
            failures.push_back("refusing to replace non-regular screenshot path: " + PathUtf8(screenshot));
            continue;
        }
        if (!std::filesystem::remove(screenshot, ec) || ec)
        {
            failures.push_back("could not remove stale screenshot before launch: " + PathUtf8(screenshot));
        }
    }

    const ProcessResult process = RunProcess(plan);
    if (!process.launched)
    {
        failures.push_back(process.error);
    }
    else if (!process.error.empty())
    {
        failures.push_back(process.error);
    }
    if (process.timedOut)
    {
        failures.emplace_back("runtime exceeded timeout");
    }
    if (process.launched && process.exitCode != plan.expectedExit)
    {
        failures.push_back("exit code " + std::to_string(process.exitCode) +
                           " != " + std::to_string(plan.expectedExit));
    }

    bool readable = false;
    const auto log = ReadCapturedLog(plan.capturedLog, plan.logContains, readable);
    if (!readable)
    {
        failures.emplace_back("captured log could not be read");
    }
    const std::string diagnosticTail = DiagnosticTail(log.Tail());
    for (size_t index = 0; index < plan.logContains.size(); ++index)
    {
        if (!log.Matches(index))
        {
            failures.push_back("log is missing: " + plan.logContains[index]);
        }
    }
    for (const auto& screenshot : plan.screenshots)
    {
        std::error_code ec;
        if (!std::filesystem::is_regular_file(screenshot, ec) || ec || std::filesystem::file_size(screenshot, ec) == 0)
        {
            failures.push_back("screenshot is missing or empty: " + PathUtf8(screenshot));
        }
    }
    const bool passed = failures.empty();

    std::ostringstream json;
    json << "{\n  \"schemaVersion\": 1,\n  \"name\": \"" << Escape(plan.name, false) << "\",\n"
         << "  \"passed\": " << (passed ? "true" : "false")
         << ",\n  \"timedOut\": " << (process.timedOut ? "true" : "false") << ",\n  \"exitCode\": " << process.exitCode
         << ",\n  \"expectedExit\": " << plan.expectedExit << ",\n  \"frameLimit\": " << plan.frames
         << ",\n  \"durationMs\": " << process.durationMs << ",\n  \"capturedLogPath\": \""
         << Escape(PathUtf8(plan.capturedLog), false) << "\""
         << ",\n  \"capturedLogTruncated\": " << (log.BytesRead() > diagnosticTail.size() ? "true" : "false")
         << ",\n  \"capturedLogTail\": \"" << Escape(diagnosticTail, false) << "\"" << ",\n  \"failures\": [";
    for (size_t index = 0; index < failures.size(); ++index)
    {
        json << (index ? ", " : "") << "\"" << Escape(failures[index], false) << "\"";
    }
    json << "]\n}\n";

    std::ostringstream junit;
    junit << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<testsuite name=\"SparkAutomation\" tests=\"1\" failures=\""
          << (passed ? 0 : 1) << "\" time=\"" << (static_cast<double>(process.durationMs) / 1000.0)
          << "\">\n  <testcase classname=\"SparkAutomation\" name=\"" << Escape(plan.name, true) << "\">";
    if (!passed)
    {
        std::ostringstream detail;
        for (const auto& failure : failures)
        {
            detail << failure << '\n';
        }
        junit << "\n    <failure message=\"automation expectation failed\">" << Escape(detail.str(), true)
              << "</failure>\n  ";
    }
    if (!diagnosticTail.empty())
    {
        junit << "\n    <system-out>" << Escape(diagnosticTail, true) << "</system-out>\n  ";
    }
    junit << "</testcase>\n</testsuite>\n";

    if (!WriteFile(plan.jsonReport, json.str()) || !WriteFile(plan.junitReport, junit.str()))
    {
        std::cerr << "Failed to write automation report.\n";
        return 3;
    }
    std::cout << json.str();
    if (!passed && !diagnosticTail.empty())
    {
        std::cerr << "--- captured log tail: " << PathUtf8(plan.capturedLog) << " ---\n" << diagnosticTail;
        if (diagnosticTail.back() != '\n')
        {
            std::cerr << '\n';
        }
    }
    return passed ? 0 : 1;
}

#ifdef _WIN32
int wmain(int argc, wchar_t** argv)
#else
int main(int argc, char** argv)
#endif
{
#ifdef _WIN32
    ::SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
#endif
    try
    {
        std::vector<std::string> arguments;
        arguments.reserve(static_cast<size_t>(argc));
        for (int index = 0; index < argc; ++index)
        {
#ifdef _WIN32
            arguments.push_back(Spark::Automation::Utf8FromWide(argv[index]));
#else
            arguments.emplace_back(argv[index]);
#endif
        }
        return AutomationMain(arguments);
    }
    catch (const std::exception& error)
    {
        std::cerr << "Automation failed: " << error.what() << '\n';
        return 2;
    }
}
