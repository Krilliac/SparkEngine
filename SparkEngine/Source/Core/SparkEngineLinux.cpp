/**
 * @file SparkEngineLinux.cpp
 * @brief POSIX entry point (main), signal handling, and command-line parsing (Linux + macOS).
 *
 * Contains main() plus SIGINT/SIGTERM handling and argv flag parsing shared
 * between Linux and macOS. The startup/tick/shutdown helpers live in
 * SparkEngineLinuxInit.cpp, the headless and no-SDL2 paths in
 * SparkEngineLinuxHeadless.cpp, and the SDL2 windowed path in
 * SparkEngineLinuxSDL2.cpp / SparkEngineLinuxSDL2Events.cpp. macOS-specific
 * bits (Metal view, _NSGetExecutablePath) are isolated in SparkEngineMacOS.cpp
 * behind the Spark::MacOS helper API. Windows counterpart lives in
 * SparkEngineWindows.cpp. Shared globals and SetupCrashHandler stay in
 * SparkEngine.cpp.
 */
#include "SparkEngine.h"
#include "Platform.h"
#include "SparkEngineLinuxInternal.h"
#include "EngineRuntime.h"
#include "ModuleManager.h"
#include "ModuleHotReload.h"
#include "RuntimePackage.h"
#include "StandaloneLaunch.h"
#include "Core/Lifecycle/GameplayLifecycleShared.h"
#include "Engine/Events/EventSystem.h"
#include "Utils/SparkConsole.h"
#include "Utils/Logger.h"
#include "Utils/LogMacros.h" // SPARK_LOG_*
#include "Utils/WineDetection.h"
#include "Utils/CrashHandler.h"
#include "Utils/JobSystem.h"
#include "Utils/MultiISA.h"
#include <Spark/Version.h>
#include <cctype>
#include <cmath>
#include <csignal>
#include <cstring>
#include <atomic>
#include <memory>
#include <stdexcept>
#include <system_error>
#include <cstdio>
#include <cstdlib>
#include <algorithm>
#include <locale>
#include <sstream>
#include <string>
#include <string_view>

// LeakSanitizer runs in every ASan build (GCC defines __SANITIZE_ADDRESS__,
// Clang reports address_sanitizer through __has_feature) and in Clang
// standalone -fsanitize=leak builds. GCC defines no macro for -fsanitize=leak.
#if defined(__SANITIZE_ADDRESS__)
#define SPARK_LSAN_ACTIVE 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(leak_sanitizer)
#define SPARK_LSAN_ACTIVE 1
#endif
#endif
#ifdef SPARK_LSAN_ACTIVE
#include <sanitizer/lsan_interface.h>
#endif

#ifndef SPARK_PLATFORM_WINDOWS

std::atomic<bool> g_shutdownRequested{false};

static void SignalHandler(int)
{
    g_shutdownRequested.store(true, std::memory_order_relaxed);
}

/**
 * @brief Tell LeakSanitizer that an ownership root was released on purpose at process exit.
 *
 * The Linux teardown release()s the module manager, hot-reload manager and
 * event bus instead of destroying them (see main()). LSan would otherwise see
 * those unreachable blocks as leaks. Ignored blocks are scanned as roots, so
 * everything they still own stays reachable, while any allocation that is not
 * reachable from a live root is still reported. No-op without LSan.
 */
static void RetainRootForProcessExit([[maybe_unused]] const void* root)
{
#ifdef SPARK_LSAN_ACTIVE
    if (root)
        __lsan_ignore_object(root);
#endif
}

bool HasLinuxCommandLineFlag(int argc, char* argv[], const char* flag)
{
    for (int i = 1; i < argc; ++i)
    {
        if (strcmp(argv[i], flag) == 0)
            return true;
    }
    return false;
}

void EmitLinuxModuleLifecycleRecord()
{
    // Read the snapshot the owning ModuleManager published at teardown, so the
    // record covers the manager's whole lifetime including OnUnload/Destroy.
    const ModuleManager::LifecycleEvidence evidence = ModuleManager::GetLastTeardownLifecycleEvidence();
    const ModuleManager::ModuleLifecycleRecord* record = evidence.FindGameModule();
    if (!record)
        return;
    std::fprintf(stdout, "%s\n", ModuleManager::FormatLifecycleRecord(*record).c_str());
    std::fflush(stdout);
}

static int ParseTestFrameLimitArgs(int argc, char* argv[])
{
    for (int i = 1; i < argc - 1; ++i)
    {
        if (strcmp(argv[i], "-test-frames") == 0 || strcmp(argv[i], "--test-frames") == 0)
            return std::max(0, std::atoi(argv[i + 1]));
    }
    return 0;
}

/// Value following the exact token @p flag, or nullptr when the flag is absent or last.
static const char* FindLinuxCommandLineValue(int argc, char* argv[], const char* flag)
{
    for (int i = 1; i < argc - 1; ++i)
    {
        if (strcmp(argv[i], flag) == 0)
            return argv[i + 1];
    }
    return nullptr;
}

/**
 * @brief Configure g_execScript from -exec <file>, -exec-audit <path> and -test-seconds N.
 *
 * A malformed -test-seconds value or an unreadable -exec script fails the
 * launch (the Windows build fails an unreadable -exec script too): an automated
 * run that silently dropped its timeline would otherwise report success
 * without doing anything.
 *
 * @return false (after printing the reason to stderr) when the options are invalid.
 */
static bool ConfigureExecScriptArgs(int argc, char* argv[])
{
#ifndef SPARK_SDL2_AVAILABLE
    // RunNoSDL2Fallback stops after a fixed ten ticks and never plays a
    // timeline, so these options would be silently ignored there.
    bool headless = false;
#ifdef SPARK_HEADLESS_SUPPORT
    headless = HasLinuxCommandLineFlag(argc, argv, "-headless") || HasLinuxCommandLineFlag(argc, argv, "-dedicated");
#endif
    if (!headless &&
        (HasLinuxCommandLineFlag(argc, argv, "-exec") || HasLinuxCommandLineFlag(argc, argv, "-test-seconds")))
    {
        std::fprintf(stderr, "SparkEngine: -exec and -test-seconds need -headless in a build without SDL2\n");
        return false;
    }
#endif

    if (const char* seconds = FindLinuxCommandLineValue(argc, argv, "-test-seconds"))
    {
        // libc++ 18 (the clang-tidy lane and Clang on Linux/macOS) deletes the
        // floating-point std::from_chars overload. Accept only a plain decimal
        // number: the character screen keeps out signs, whitespace, "nan",
        // "inf" and hex floats, and the classic-locale, no-skip stream must
        // consume the whole value.
        const std::string_view text(seconds);
        const bool plainDecimal =
            !text.empty() && (std::isdigit(static_cast<unsigned char>(text.front())) != 0 || text.front() == '.') &&
            text.find_first_not_of("0123456789.eE+-") == std::string_view::npos;
        double limit = 0.0;
        bool parsed = false;
        if (plainDecimal)
        {
            std::istringstream limitStream{std::string(text)};
            limitStream.imbue(std::locale::classic());
            limitStream >> std::noskipws >> limit;
            parsed = !limitStream.fail() && limitStream.peek() == std::char_traits<char>::eof();
        }
        if (!parsed || !std::isfinite(limit) || limit <= 0.0)
        {
            std::fprintf(stderr, "SparkEngine: -test-seconds expects a positive number, got '%s'\n", seconds);
            return false;
        }
        g_execScript.SetTestSecondsLimit(limit);
    }

    if (const char* auditPath = FindLinuxCommandLineValue(argc, argv, "-exec-audit"); auditPath && *auditPath)
        g_execScript.SetAuditPath(auditPath);

    if (const char* scriptPath = FindLinuxCommandLineValue(argc, argv, "-exec"); scriptPath && *scriptPath)
    {
        if (!g_execScript.LoadFile(scriptPath, Spark::SimpleConsole::GetInstance()))
        {
            std::fprintf(stderr, "SparkEngine: cannot load -exec script '%s'\n", scriptPath);
            return false;
        }
    }
    return true;
}

/**
 * @brief Validate the -scene launch form before any subsystem starts.
 *
 * -scene is an engine-only run of one reflected scene. Combining it with
 * -game or -manifest would let the module own the loop while the named scene
 * never runs, so that launch is refused instead of silently ignoring either.
 *
 * @return false (after printing the reason to stderr) when the options are invalid.
 */
static bool ValidateSceneArgs(int argc, char* argv[])
{
    if (HasLinuxCommandLineFlag(argc, argv, "-playScene"))
    {
        const char* path = FindLinuxCommandLineValue(argc, argv, "-playScene");
        if (!path || !*path || g_minimalInit || HasLinuxCommandLineFlag(argc, argv, "-scene") ||
            (!HasLinuxCommandLineFlag(argc, argv, "-game") && !HasLinuxCommandLineFlag(argc, argv, "-manifest")))
        {
            std::fprintf(stderr, "SparkEngine: -playScene <path> requires -game or -manifest, without -scene or "
                                 "-minimal-init\n");
            return false;
        }
    }
    if (!HasLinuxCommandLineFlag(argc, argv, "-scene"))
        return true;
    const char* scenePath = FindLinuxCommandLineValue(argc, argv, "-scene");
    if (!scenePath || !*scenePath)
    {
        std::fprintf(stderr, "SparkEngine: -scene requires a scene path\n");
        return false;
    }
    if (HasLinuxCommandLineFlag(argc, argv, "-game") || HasLinuxCommandLineFlag(argc, argv, "-manifest"))
    {
        std::fprintf(stderr, "SparkEngine: -scene runs without a game module and cannot be combined with -game "
                             "or -manifest\n");
        return false;
    }
    return true;
}

/**
 * @brief Parse -threads N from argv, with SPARK_MAX_WORKER_THREADS env
 *        fallback. Command line wins on conflict. See the Windows path's
 *        ParseThreadCount for the full rationale.
 */
static uint32_t ParseThreadCountArgs(int argc, char* argv[])
{
    // JobSystem::Initialize caps the count at JobSystem::kMaxWorkerThreads.
    uint32_t fromEnv = 0;
    if (const char* env = std::getenv("SPARK_MAX_WORKER_THREADS"))
        fromEnv = Spark::JobSystem::ParseWorkerCount(env);

    for (int i = 1; i < argc - 1; ++i)
    {
        if (strcmp(argv[i], "-threads") == 0 || strcmp(argv[i], "--threads") == 0)
            return Spark::JobSystem::ParseWorkerCount(argv[i + 1]);
    }
    return fromEnv;
}

static void ParseWindowSizeOverrideArgs(int argc, char* argv[])
{
    for (int i = 1; i < argc - 1; ++i)
    {
        if (strcmp(argv[i], "-window-size") == 0 || strcmp(argv[i], "--window-size") == 0)
        {
            int w = 0, h = 0;
            if (sscanf(argv[i + 1], "%dx%d", &w, &h) == 2 || sscanf(argv[i + 1], "%dX%d", &w, &h) == 2)
            {
                g_windowWidthOverride = std::max(320, w);
                g_windowHeightOverride = std::max(240, h);
            }
            return;
        }
    }
}

// ===================================================================================
//                                    main
// ===================================================================================

int main(int argc, char* argv[])
{
    // BLD-100 / OD-04: refuse an x86-64 CPU below the SSE4.2 + POPCNT floor
    // before anything else runs, so it gets a clear message rather than an
    // illegal-instruction crash somewhere inside initialization.
    if (const std::string cpuFloorFailure = Spark::DescribeStableCpuFloorFailure(Spark::DetectCpuFeatures());
        !cpuFloorFailure.empty())
    {
        std::fprintf(stderr, "SparkEngine: %s\n", cpuFloorFailure.c_str());
        return EXIT_FAILURE;
    }

    if (HasLinuxCommandLineFlag(argc, argv, "--help") || HasLinuxCommandLineFlag(argc, argv, "-h") ||
        HasLinuxCommandLineFlag(argc, argv, "-help"))
    {
        std::printf("SparkEngine %d.%d.%d\n"
                    "Usage: SparkEngine [options]\n\n"
                    "Core options:\n"
                    "  --help, -h                 Show this help and exit\n"
                    "  --version                  Show the engine version and exit\n"
                    "  -game <module>             Load a game module\n"
                    "  -manifest <path>           Load a packaged runtime manifest\n"
                    "  -playScene <path>          Sync an editor snapshot with a game module\n"
                    "  -scene <path>              Run a reflected-scene document without a game module\n"
                    "                             (loaded into the ECS world, not drawn on Linux;\n"
                    "                             exit 4 when it cannot be loaded)\n"
                    "  -headless, -dedicated      Run without a graphics window\n"
                    "  -threads <count>           Set the worker-thread limit\n"
                    "  -test-frames <count>       Exit after a fixed frame count\n"
                    "  -test-seconds <seconds>    Exit after a wall-clock duration\n"
                    "  -exec <file>               Run a scripted console timeline (frame or t<sec> entries)\n"
                    "  -exec-audit <path>         Write the -exec audit trail here (default exec_audit.log)\n"
                    "  -require-game              Fail (exit 2) if no game module initializes\n"
                    "  -window-size <WxH>         Override the initial window size\n",
                    SPARK_ENGINE_VERSION_MAJOR, SPARK_ENGINE_VERSION_MINOR, SPARK_ENGINE_VERSION_PATCH);
        return 0;
    }
    if (HasLinuxCommandLineFlag(argc, argv, "--version") || HasLinuxCommandLineFlag(argc, argv, "-version"))
    {
        std::printf("SparkEngine %d.%d.%d\n", SPARK_ENGINE_VERSION_MAJOR, SPARK_ENGINE_VERSION_MINOR,
                    SPARK_ENGINE_VERSION_PATCH);
        return 0;
    }

    std::signal(SIGINT, SignalHandler);
    std::signal(SIGTERM, SignalHandler);
#ifndef _WIN32
    std::signal(SIGPIPE, SIG_IGN);
#endif

    // Install SIGSEGV/SIGABRT/SIGBUS/SIGILL/SIGFPE/SIGTRAP handlers so hard crashes
    // on Linux go through the same crash-report pipeline that wWinMain uses on
    // Windows. Without this, fatal signals on Linux bypass the reporter entirely.
    SetupCrashHandler();

    // Initialize the unified Logger with a stderr sink as the *very first* engine
    // action so every SPARK_LOG_* call during early init (graphics bring-up, core
    // subsystem registration, module loading, etc.) is captured. Without this,
    // the SDL2 windowed path silently dropped ~10 MB of log output during the
    // gap between subsystem construction and InitDebugSystemsImpl, because
    // Logger::Log() early-returns while m_initialized is still false. The later
    // InitDebugSystemsImpl::Logger::Initialize() call becomes a no-op (idempotent
    // via the m_initialized check). ApplyConfig and ChromeTracing still happen in
    // InitDebugSystemsImpl as before.
    {
        auto& earlyLogger = Spark::Logger::Get();
        earlyLogger.Initialize(/*enableAsync=*/false);
        // Full sink set (stderr + per-user log file + console bridge), installed
        // once per process; InitDebugSystemsImpl reuses it instead of reopening.
        Spark::Core::Lifecycle::InstallEngineLogSinksImpl();
    }

    // Log Wine environment if applicable. On native Linux this is a no-op
    // (Spark::IsRunningUnderWine always returns false in the non-Windows
    // build); it's here for symmetry and so builds compiled with MinGW
    // that fall through to the Linux main (via _WIN32 being undefined in
    // some cross-compile permutations) still get the banner.
    Spark::LogWineEnvironmentIfApplicable();

    try
    {
        if (!Spark::Standalone::Configure([=](const char* key) { return HasLinuxCommandLineFlag(argc, argv, key); },
                                          [=]()
                                          {
                                              const auto* file =
                                                  FindLinuxCommandLineValue(argc, argv, "-verifyStandalone");
                                              return file ? std::filesystem::path(file) : std::filesystem::path{};
                                          }))
        {
            std::fprintf(stderr, "Invalid standalone export or conflicting launch arguments.\n");
            return EXIT_FAILURE;
        }
        std::vector<char*> packageArgs;
        char manifest[] = "-manifest", manifestName[] = "./spark.modules.json", scene[] = "-playScene",
             sceneName[] = "Startup.sparkscene", required[] = "-require-game";
        if (Spark::Standalone::launch.packaged)
        {
            packageArgs.assign(argv, argv + argc);
            packageArgs.insert(packageArgs.end(), {manifest, manifestName, scene, sceneName, required, nullptr});
            argv = packageArgs.data();
            argc += 5;
        }
        g_testFrameLimit = ParseTestFrameLimitArgs(argc, argv);
        g_maxWorkerThreads = ParseThreadCountArgs(argc, argv);
        g_noSubprocess = HasLinuxCommandLineFlag(argc, argv, "-no-subprocess");
        g_minimalInit = HasLinuxCommandLineFlag(argc, argv, "-minimal-init");
        g_noJobSystem = HasLinuxCommandLineFlag(argc, argv, "-no-jobsystem");
        ParseWindowSizeOverrideArgs(argc, argv);
        if (!ConfigureExecScriptArgs(argc, argv))
            return EXIT_FAILURE;
        if (!ValidateSceneArgs(argc, argv))
            return EXIT_FAILURE;

        const bool hasExplicitLaunchRoot = HasLinuxCommandLineFlag(argc, argv, "-game") ||
                                           HasLinuxCommandLineFlag(argc, argv, "-manifest") ||
                                           HasLinuxCommandLineFlag(argc, argv, "-scene");
        if (!hasExplicitLaunchRoot)
        {
            std::error_code packageError;
            const auto packageResult = Spark::RuntimePackage::AnchorWorkingDirectory(
                Spark::RuntimePackage::GetExecutableDirectory(), packageError);
            if (packageResult == Spark::RuntimePackage::WorkingDirectoryResult::Anchored)
                SPARK_LOG_INFO(Spark::LogCategory::Core, "Anchored packaged runtime to its executable directory");
            else if (packageResult == Spark::RuntimePackage::WorkingDirectoryResult::Failed)
                SPARK_LOG_ERROR(Spark::LogCategory::Core, "Could not enter packaged runtime directory: %s",
                                packageError.message().c_str());
        }

#ifdef SPARK_HEADLESS_SUPPORT
        bool headless =
            HasLinuxCommandLineFlag(argc, argv, "-headless") || HasLinuxCommandLineFlag(argc, argv, "-dedicated");
        g_headlessMode = headless;
        if (headless)
            return RunHeadlessLinux(argc, argv);
#endif

#ifdef SPARK_SDL2_AVAILABLE
        int result = RunSDL2Windowed(argc, argv);
#else
        int result = RunNoSDL2Fallback(argc, argv);
#endif

        Spark::SimpleConsole::GetInstance().LogInfo("Spark Engine shut down cleanly.");

#ifndef _WIN32
        // Defensive finalization for Linux:
        // Dynamic module code can still be referenced by late static destructors
        // (e.g., event channels/handlers captured in global singletons), which can
        // trigger a use-after-dlclose segfault during process teardown.
        // We intentionally clear/release these pointers and terminate without
        // running additional static destruction code.
        if (GetEngineRuntime().eventBus)
        {
            try
            {
                GetEngineRuntime().eventBus->ClearAll();
            }
            catch (...)
            {
                // Best-effort only during final process teardown.
            }
        }
        RetainRootForProcessExit(GetEngineRuntime().moduleHotReload.release());
        RetainRootForProcessExit(GetEngineRuntime().moduleManager.release());
        RetainRootForProcessExit(GetEngineRuntime().eventBus.release());
#ifdef SPARK_LSAN_ACTIVE
        // std::_Exit skips atexit handlers, and LSan's end-of-process leak
        // check is one of them. Run it here so sanitizer builds still get a
        // real leak verdict; a detected leak terminates with LSan's exitcode.
        __lsan_do_leak_check();
#endif
        std::_Exit(result);
#endif

        return result;
    }
    catch (const std::system_error& e)
    {
        fprintf(stderr, "[FATAL] System error during engine execution: %s (code: %d)\n", e.what(), e.code().value());
    }
    catch (const std::bad_alloc&)
    {
        fprintf(stderr, "[FATAL] Out of memory during engine execution\n");
    }
    catch (const std::exception& e)
    {
        fprintf(stderr, "[FATAL] Unhandled exception: %s\n", e.what());
    }

    // Emergency cleanup: release globals to prevent segfault during static
    // destruction. EventBus channels hold vtable pointers into module .so code;
    // if modules are unloaded first, channel destructors will segfault.
    // Under resource exhaustion, module shutdown itself may throw (from
    // destructors calling thread join, etc.), so we leak rather than crash.
    if (GetEngineRuntime().eventBus)
    {
        try
        {
            GetEngineRuntime().eventBus->ClearAll();
        }
        catch (const std::exception& e)
        {
            SPARK_LOG_WARN(Spark::LogCategory::Core, "Exception during eventBus cleanup: %s", e.what());
        }
        catch (...)
        {
            SPARK_LOG_WARN(Spark::LogCategory::Core, "Unknown exception during eventBus cleanup");
        }
    }
    RetainRootForProcessExit(GetEngineRuntime().eventBus.release());
    RetainRootForProcessExit(GetEngineRuntime().moduleManager.release());
    return 1;
}
#endif // !SPARK_PLATFORM_WINDOWS
