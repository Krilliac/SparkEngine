/**
 * @file SparkEngineWindowsHeadless.cpp
 * @brief Headless/dedicated-server loop (Windows).
 *
 * Split from SparkEngineWindows.cpp to keep files under the ~500-line guideline.
 * Contains RunHeadlessWindows (fixed 60 Hz server loop, no graphics/input),
 * its console allocation, Ctrl+C handling, and headless module loading.
 * Linux counterpart lives in SparkEngineLinuxHeadless.cpp. The wWinMain entry
 * point stays in SparkEngineWindows.cpp.
 */
#include "SparkEngine.h"
#include "Platform.h"
#include "framework.h"
#include "SparkEngineWindowsInternal.h"
#include "Audio/AudioEngine.h"
#include "Core/AssetValidator.h"
#include "Engine/Coroutine/CoroutineScheduler.h"
#include "Engine/Cinematic/Sequencer.h"
#include "Engine/Dialogue/DialogueSystem.h"
#include "Engine/ECS/Components.h" // ::World — engine-owned ECS world service
#include "Engine/Events/EventSystem.h"
#include "Engine/Modding/ModSystem.h"
#include "Engine/UI/UISystem.h"
#include "Graphics/WeatherSystem.h"
#include "Engine/SaveSystem/SaveSystem.h"
#include "Engine/Networking/ClientPrediction.h"
#include "Engine/Networking/ConnectionScopeFilter.h"
#ifdef ENABLE_NETWORKING
#include "Engine/Networking/AreaServer.h"
#include "Engine/Networking/WorldServer.h"
#include "Engine/Networking/DedicatedServer.h"
#endif
#include "EngineConsoleCommands.h"
#include "EngineContext.h"
#include "StandaloneLaunch.h"
#include "StandaloneSaves.h"
#include "EngineRuntime.h"
#include "EngineSettings.h"
#include "EngineSetup.h"
#include "FaultIsolation.h"
#include "FixedTimestepAccumulator.h"
#include "GameplaySystemLifecycle.h"
#include "Core/Lifecycle/GameplayLifecycleShared.h"
#include "HeadlessTickStats.h"
#include "HostScenePreview.h"
#include "Graphics/RHI/RHIBridge.h"
#include "ModuleHotReload.h"
#include "ModuleManager.h"
#include "WindowsCommandLine.h"
#include "Utils/Assert.h"
#include "Utils/AssetStallDetector.h"
#include "Utils/BenchmarkFramework.h"
#include "Utils/ConsoleProcessManager.h"
#include "Utils/DeadlockDetector.h"
#include "Utils/FreezeDetector.h"
#include "Utils/GPUResourceLeakDetector.h"
#include "Utils/HitchDetector.h"
#include "Utils/InvalidStateDetector.h"
#include "Utils/Logger.h"
#include "Utils/NetworkHealthMonitor.h"
#include "Utils/SparkConsole.h"
#include "Utils/Timer.h"
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <format>
#include <memory>
#include <optional>
#include <string>
#include <thread>

#ifdef SPARK_PLATFORM_WINDOWS
#include <psapi.h> // K32GetProcessMemoryInfo for the peak-RSS record

#ifdef SPARK_HEADLESS_SUPPORT

// g_headlessMode is defined in EngineContext.cpp (SparkEngineLib)
static std::atomic<bool> g_shutdownRequested{false};

/**
 * @brief Console Ctrl handler for graceful headless shutdown (Windows)
 */
static BOOL WINAPI HeadlessCtrlHandler(DWORD ctrlType)
{
    if (ctrlType == CTRL_C_EVENT || ctrlType == CTRL_CLOSE_EVENT || ctrlType == CTRL_BREAK_EVENT)
    {
        g_shutdownRequested = true;
        return TRUE;
    }
    return FALSE;
}

/**
 * @brief Attach a Win32 console for headless stdout/stderr/stdin.
 *
 * AllocConsole() may fail when the process is already attached to a console
 * (normal case when invoked from a terminal, including Wine running from a
 * Linux shell) — fall through to leaving the inherited stdio alone. We only
 * rebind stdio to CONOUT$/CONIN$ when AllocConsole actually creates a new
 * console, otherwise freopen_s blocks waiting for a console we don't have.
 * Under Wine in a headless sandbox (no stdin), the stdin rebind would also
 * hang, so we try it last and tolerate failure.
 */
static void AllocHeadlessConsole()
{
    const auto isRedirected = [](DWORD stream)
    {
        const HANDLE handle = GetStdHandle(stream);
        if (handle == nullptr || handle == INVALID_HANDLE_VALUE)
            return false;
        const DWORD type = GetFileType(handle);
        return type == FILE_TYPE_PIPE || type == FILE_TYPE_DISK;
    };

    // A GUI-subsystem executable launched by CTest/PowerShell can inherit
    // valid pipe/file handles without being attached to a console. AllocConsole
    // succeeds in that situation, but rebinding stdout/stderr to CONOUT$ severs
    // the caller's capture and makes a healthy run look evidence-free. Preserve
    // either redirected stream; an interactive launch with no usable handles
    // still receives a new console.
    if (!isRedirected(STD_OUTPUT_HANDLE) && !isRedirected(STD_ERROR_HANDLE) && AllocConsole())
    {
        FILE* fp = nullptr;
        freopen_s(&fp, "CONOUT$", "w", stdout);
        freopen_s(&fp, "CONOUT$", "w", stderr);
        freopen_s(&fp, "CONIN$", "r", stdin);
    }
    // SetConsoleCtrlHandler still works with an inherited console and is
    // the primary way we catch Ctrl+C for graceful shutdown.
    SetConsoleCtrlHandler(HeadlessCtrlHandler, TRUE);
}

/**
 * @brief Initialize headless engine context (no graphics, no input).
 *
 * Reuses the same pattern as InitEngineContext() but passes nullptr for
 * graphics and input — headless mode has no GPU or window.
 */
static bool InitHeadlessEngineContext()
{
    auto& runtime = GetEngineRuntime();

    // A headless launch is an explicit NullRHI runtime, not merely a launch
    // that happened to skip GraphicsEngine construction. Owning RHIBridge in
    // EngineRuntime gives the no-render device the same bounded startup and
    // teardown lifetime as the other core services without exposing a fake
    // GraphicsEngine to game modules.
    if (!runtime.InitializeHeadlessRhi())
    {
        SPARK_LOG_ERROR(Spark::LogCategory::Core, "Windows headless startup could not establish NullRHI");
        return false;
    }

    runtime.timer = std::make_unique<Timer>();
    runtime.eventBus = std::make_unique<Spark::EventBus>();
    EngineContext::SetOwned(
        std::make_unique<EngineContext>(nullptr, nullptr, runtime.timer.get(), runtime.eventBus.get()));

    auto* ctx = EngineContext::Get();
    if (!ctx)
    {
        SPARK_LOG_ERROR(Spark::LogCategory::Core, "EngineContext is null after SetOwned — headless init stopped");
        runtime.ShutdownHeadlessRhi();
        return false;
    }

    // CPU-only services used by game modules for handle lookup and cached
    // config/data access. EngineRuntime owns them; no GraphicsEngine/editor
    // construction is required on a dedicated server.
    GetEngineRuntime().InitializeHeadlessAssetServices(*ctx);
    Spark::Cinematic::SequencerManager::GetInstance().SetAudioBackend(nullptr);

    InitPhysics();

    if (!g_noJobSystem)
    {
        Spark::EngineSetup::InitializeJobSystem(g_maxWorkerThreads);
    }
    else
    {
        SPARK_LOG_INFO(Spark::LogCategory::Core, "-no-jobsystem: JobSystem worker threads skipped");
    }

    ctx->SetSaveSystem(&Spark::SaveSystem::GetInstance());
    ctx->SetCoroutineScheduler(&Spark::CoroutineScheduler::GetInstance());

    // ECS world service — MUST mirror InitEngineContext (windowed): game
    // modules reach the ECS only through IEngineContext::GetWorld(). Without
    // this a headless/dedicated server silently hands modules a null World —
    // TERRAFRONT pawns then get no entities, every PawnInfo read collapses to
    // pos (0,0,0) / hp 0, and region capture never sees an occupant
    // (2026-07-10 play-test: "capturing isn't working" on the dedicated
    // server). Owned by g_engineEcsWorld (SparkEngine.cpp): the shared
    // ShutdownEngine() — which RunHeadlessWindows calls — destroys it after
    // module ShutdownAll but before the DLLs are unmapped.
    extern std::unique_ptr<::World> g_engineEcsWorld;
    g_engineEcsWorld = std::make_unique<::World>();
    ctx->SetWorld(g_engineEcsWorld.get());

    // Game modules compile and attach scripts in OnLoad, which runs before the
    // gameplay lifecycle stage, so the script engine is a core service. Prime the
    // console command registry first: the script sandbox registers sandbox.*
    // commands during engine init, and registration is dropped until then.
    Spark::SimpleConsole::GetInstance().Initialize();
    Spark::Core::Lifecycle::InitializeScriptingServiceImpl();

    return true;
}

/**
 * @brief Load modules and register console commands for headless mode.
 */
static size_t LoadHeadlessModules(LPWSTR lpCmdLine)
{
    GetEngineRuntime().moduleManager = std::make_unique<ModuleManager>();
    auto& console = Spark::SimpleConsole::GetInstance();

    // -scene without -game/-manifest is an explicit engine-only scene run:
    // implicit discovery would let a module beside the executable own the loop
    // and leave the requested scene unused (Linux parity).
    const bool engineOnlySceneRun = !g_scenePath.empty() &&
                                    !Spark::Platform::HasWindowsCommandLineOption(lpCmdLine, L"-game") &&
                                    !Spark::Platform::HasWindowsCommandLineOption(lpCmdLine, L"-manifest");
    if (engineOnlySceneRun)
    {
        console.LogInfo("[-scene] Engine-only scene run: implicit module discovery skipped");
    }
    else if (LoadGameModules(*GetEngineRuntime().moduleManager, lpCmdLine))
    {
        const bool moduleInitializationSucceeded =
            GetEngineRuntime().moduleManager->InitializeAll(EngineContext::Get());
        const size_t initializedModules = GetEngineRuntime().moduleManager->GetInitializedModuleCount();
        if (moduleInitializationSucceeded)
            console.LogSuccess("Loaded " + std::to_string(initializedModules) + " module(s)");
        else
            console.LogError("Module initialization failed; " + std::to_string(initializedModules) +
                             " module(s) initialized");
        if (initializedModules > 0)
        {
            SPARK_LOG_INFO(Spark::LogCategory::Core, "SPARK_MODULE_READY count=%zu", initializedModules);
            std::fprintf(stdout, "SPARK_MODULE_READY count=%zu\n", initializedModules);
            std::fflush(stdout);
        }
    }
    else if (!g_projectSelectorCandidates.empty())
    {
        console.LogError("Headless launch found multiple game modules but has no project selector UI.");
        console.LogError("Pass -game <dll> to choose one (candidates listed above). Running engine-only.");
        g_projectSelectorCandidates.clear();
    }
    else
    {
        console.LogWarning("No game modules found. Running engine-only headless mode.");
    }

    GetEngineRuntime().moduleHotReload = std::make_unique<Spark::ModuleHotReloadManager>();
    GetEngineRuntime().moduleHotReload->Initialize(GetEngineRuntime().moduleManager.get(), EngineContext::Get());
    GetEngineRuntime().moduleHotReload->WatchAllLoadedModules();
    GetEngineRuntime().moduleHotReload->Start();

    Spark::RegisterEngineConsoleCommands(GetEngineRuntime().moduleManager.get(), GetEngineRuntime().audioEngine.get(),
                                         GetEngineRuntime().moduleHotReload.get());
    Spark::SubsystemFaultIsolator::GetInstance().RegisterConsoleCommands();
    Assert::RegisterConsoleCommands();
    return GetEngineRuntime().moduleManager->GetInitializedModuleCount();
}

/**
 * @brief Run the engine in headless/dedicated server mode (Windows).
 *
 * Allocates a console, initializes server-only subsystems, runs a fixed 60 Hz
 * tick loop, and shuts down cleanly on Ctrl+C.
 */
int RunHeadlessWindows(LPWSTR lpCmdLine)
{
    AllocHeadlessConsole();
    Spark::SimpleConsole::GetInstance().LogInfo("=== Spark Engine (Headless/Dedicated Server) ===");

    if (!InitHeadlessEngineContext())
        return 1;

    // Progress breadcrumbs via Logger (SimpleConsole.LogInfo only writes
    // to an in-memory buffer and is invisible to terminal Wine runs).
    SPARK_LOG_INFO(Spark::LogCategory::Core, "RunHeadlessWindows: SaveSystem::Initialize");
    if (!Spark::Standalone::InitializeSaves())
        Spark::SimpleConsole::GetInstance().LogWarning("SaveSystem initialization failed - save/load unavailable");
    else
        SPARK_LOG_INFO(Spark::LogCategory::Core, "RunHeadlessWindows: SaveSystem initialized");

    if (!InitConsole())
    {
        // The lifecycle root already rolled its stages back and no module has
        // been loaded yet, so the module preflight is vacuous: tear down and fail.
        SPARK_LOG_ERROR(Spark::LogCategory::Core, "RunHeadlessWindows: engine lifecycle failed to initialize");
        GetEngineRuntime().moduleHotReload.reset();
        ShutdownEngineAfterPreflight();
        FreeConsole();
        return 1;
    }
    Spark::ConsoleProcessManager::GetInstance().SetShutdownRequestHandler(
        [] { g_shutdownRequested.store(true, std::memory_order_relaxed); });
    SPARK_LOG_INFO(Spark::LogCategory::Core, "RunHeadlessWindows: InitConsole returned");

    // Minimal-init mode skips module loading and all detector singletons.
    // Each detector's GetInstance() is a Meyers singleton construction and
    // most of them spawn a worker thread in Start() — every one is another
    // roll of the dice against the Wine gs.base race on a gVisor sandbox.
    // The main loop can still run useful engine update ticks without any
    // of them registered.
    size_t initializedModuleCount = 0;
    if (!g_minimalInit)
    {
        SPARK_LOG_INFO(Spark::LogCategory::Core, "RunHeadlessWindows: LoadHeadlessModules");
        initializedModuleCount = LoadHeadlessModules(lpCmdLine);
        SPARK_LOG_INFO(Spark::LogCategory::Core, "RunHeadlessWindows: detector singletons");
        Spark::FreezeDetector::GetInstance().RegisterConsoleCommands();
        // Server-role watchdog: a dedicated/headless server must RECOVER from
        // stalls (RAM paging on a loaded host froze the loop 5-9s in practice),
        // never self-terminate — killing the process mid-match punishes every
        // connected client. Looser thresholds than the interactive client and
        // terminate OFF; one dump is still taken for post-mortem.
        {
            Spark::FreezeDetectorConfig serverCfg;
            serverCfg.warningThresholdSec = 10.0f;
            serverCfg.recoveryThresholdSec = 20.0f;
            serverCfg.crashThresholdSec = 60.0f;
            serverCfg.terminateOnFreeze = false;
            Spark::FreezeDetector::GetInstance().Configure(serverCfg);
        }
        Spark::FreezeDetector::GetInstance().Start();
        Spark::DeadlockDetector::GetInstance().RegisterConsoleCommands();
        Spark::HitchDetector::GetInstance().RegisterConsoleCommands();
        Spark::BenchmarkFramework::GetInstance().RegisterConsoleCommands();
        Spark::AssetStallDetector::GetInstance().RegisterConsoleCommands();
        Spark::AssetValidator::GetInstance().RegisterConsoleCommands();
        Spark::NetworkHealthMonitor::GetInstance().RegisterConsoleCommands();
        Spark::GPUResourceLeakDetector::GetInstance().RegisterConsoleCommands();
        Spark::InvalidStateDetector::GetInstance().RegisterConsoleCommands();
        Assert::RegisterConsoleCommands();
        SPARK_LOG_INFO(Spark::LogCategory::Core, "RunHeadlessWindows: detectors registered");
    }
    else
    {
        SPARK_LOG_INFO(Spark::LogCategory::Core,
                       "RunHeadlessWindows: LoadHeadlessModules + detectors skipped (-minimal-init)");
    }

    int exitCode = 0;
    if (initializedModuleCount == 0 && (Spark::Platform::HasWindowsCommandLineOption(lpCmdLine, L"-require-game") ||
                                        Spark::Platform::HasWindowsCommandLineOption(lpCmdLine, L"-playScene")))
    {
        Spark::SimpleConsole::GetInstance().LogError(
            "Required game module was not initialized; terminating with a failure status.");
        g_shutdownRequested.store(true, std::memory_order_relaxed);
        exitCode = 2;
    }

    // -scene: load into the engine-owned ECS world that EngineContext already
    // publishes. A scene that cannot run fails the launch instead of leaving an
    // empty server loop to exit 0; the ordinary preflight + teardown still runs.
    if (exitCode == 0 && !g_scenePath.empty())
    {
        extern std::unique_ptr<::World> g_engineEcsWorld;
        auto& sceneConsole = Spark::SimpleConsole::GetInstance();
        Spark::HostSceneLoadReport sceneReport;
        if (initializedModuleCount > 0)
            sceneReport.error = "a game module is active; the requested scene cannot run";
        else if (!g_engineEcsWorld)
            sceneReport.error = "the engine ECS world is unavailable";
        if (sceneReport.error.empty() && Spark::LoadHostScene(*g_engineEcsWorld, g_scenePath, sceneReport))
        {
            sceneConsole.LogSuccess(
                std::format("[-scene] Loaded '{}' ({} entities)", g_scenePath, sceneReport.entities));
            Spark::PrintHostSceneRecords(sceneReport);
        }
        else
        {
            sceneConsole.LogError(std::format("[-scene] Failed to load '{}': {}", g_scenePath, sceneReport.error));
            SPARK_LOG_ERROR(Spark::LogCategory::Core, "[-scene] Failed to load '%s': %s", g_scenePath.c_str(),
                            sceneReport.error.c_str());
            g_shutdownRequested.store(true, std::memory_order_relaxed);
            exitCode = Spark::kHostSceneLoadFailedExitCode;
        }
    }

    // Fixed 60 Hz server loop
    constexpr auto TICK_INTERVAL = std::chrono::microseconds(16667);
    auto& console = Spark::SimpleConsole::GetInstance();
    console.LogInfo("Starting headless server loop (60 Hz)...");
    console.LogInfo("Press Ctrl+C or type 'quit' to stop.");

    if (g_testFrameLimit > 0)
        console.LogInfo(std::format("Test mode: will exit after {} frames", g_testFrameLimit));

    int frameCount = 0;
    int nullRhiFrameCount = 0;
    bool quitPosted = false;
    Spark::HeadlessTickStats tickStats;

    while (true)
    {
        if (g_shutdownRequested)
        {
            if (CanShutdownEngine())
                break;
            console.LogError("Shutdown request cancelled: a module could not checkpoint for safe unload");
            g_shutdownRequested = false;
        }

        // Honor -test-frames N for automated smoke testing under Wine/CI.
        // Matches the behaviour already present in SparkEngineLinux.cpp's
        // RunHeadlessLinux — without this parity the Windows headless loop
        // runs forever even on -test-frames and CI jobs time out.
        if ((g_testFrameLimit > 0 && frameCount >= g_testFrameLimit) || g_execScript.TestSecondsLimitReached())
        {
            if (CanShutdownEngine())
            {
                console.LogInfo(std::format("[TEST] Limit reached (frame {} / t={:.1f}s). Exiting.", frameCount,
                                            g_execScript.ElapsedSeconds()));
                break;
            }
            console.LogError("[TEST] Exit postponed: a module could not checkpoint for unload");
        }

        SPARK_HEARTBEAT();
        auto tickStart = std::chrono::steady_clock::now();

        float dt = GetEngineRuntime().timer ? GetEngineRuntime().timer->GetDeltaTime() : (1.0f / 60.0f);

        Spark::FixedTimestepAccumulator::GetInstance().Advance(dt);

        if (GetEngineRuntime().headlessRhiBridge)
            GetEngineRuntime().headlessRhiBridge->BeginFrame();

        SPARK_GUARDED_UPDATE("Modules", "Core", {
            if (GetEngineRuntime().moduleManager && GetEngineRuntime().moduleManager->HasInitializedModules())
            {
                GetEngineRuntime().moduleManager->UpdateAll(dt);
                auto& fixedAcc = Spark::FixedTimestepAccumulator::GetInstance();
                const float fixedDt = fixedAcc.GetFixedTimestep();
                for (uint32_t i = fixedAcc.GetFixedStepCount(); i > 0; --i)
                    GetEngineRuntime().moduleManager->FixedUpdateAll(fixedDt);
            }
        });

        if (GetEngineRuntime().moduleHotReload)
            GetEngineRuntime().moduleHotReload->PollChanges();

        // Pump the audio engine: advances source state machine, applies
        // 3D spatialization and distance attenuation. Pre-existing bug —
        // AudioEngine::Update was never called from the main loop.
        SPARK_GUARDED_UPDATE("Audio", "Core", {
            if (GetEngineRuntime().audioEngine)
                GetEngineRuntime().audioEngine->Update(dt);
        });

        UpdateGameplaySystems(dt);
        UpdateDebugSystems(dt);
        SPARK_GUARDED_UPDATE("Console", "Core", {
            Spark::ConsoleProcessManager::GetInstance().ProcessCommands();
            console.Update();
        });

        g_execScript.RunDue(frameCount, console);
        if (GetEngineRuntime().headlessRhiBridge)
        {
            GetEngineRuntime().headlessRhiBridge->EndFrame();
            ++nullRhiFrameCount;
        }
        ++frameCount;

        // Record work time only: the loop sleeps to a fixed 60 Hz cadence, so
        // wall-clock frame time would measure the sleep, not the engine.
        auto elapsed = std::chrono::steady_clock::now() - tickStart;
        tickStats.Record(static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(elapsed).count()));
        if (elapsed < TICK_INTERVAL)
            std::this_thread::sleep_for(TICK_INTERVAL - elapsed);
    }

    // Shutdown
    GetEngineRuntime().moduleHotReload.reset();
    // These globals hold graphics/ImGui-adjacent state: destroy them here,
    // in reverse creation order, NOT at static teardown - the C runtime exit
    // path otherwise AVs in ~UIPanel (dead ImGui/graphics) and then hangs
    // inside the crash handler.
    //
    console.LogInfo("Headless server shutting down...");
    const bool sceneVerified = !Spark::Standalone::launch.receipt.empty() && EngineContext::Get() &&
                               Spark::IsStandaloneSceneReady(*EngineContext::Get());
    const auto teardownStart = std::chrono::steady_clock::now();
    const bool teardownClean = ShutdownEngineAfterPreflight();
    const auto teardownElapsed = std::chrono::steady_clock::now() - teardownStart;

    // Publish machine-readable records only after ordinary teardown has
    // destroyed the ModuleManager and NullRHI bridge. This proves the complete
    // source-host lifetime and cannot be mistaken for packaged certification.
    const ModuleManager::LifecycleEvidence evidence = ModuleManager::GetLastTeardownLifecycleEvidence();
    const bool nullRhiShutdown = !GetEngineRuntime().headlessRhiBridge;
    std::fprintf(stdout, "SPARK_HEADLESS_RHI backend=null initialized=1 frames=%d shutdown=%d\n", nullRhiFrameCount,
                 nullRhiShutdown ? 1 : 0);
    std::fprintf(
        stdout,
        "SPARK_HEADLESS_LIFECYCLE initialized=%llu updated=%llu fixed=%llu rendered=%llu unloaded=%llu "
        "faults=%llu\n",
        static_cast<unsigned long long>(evidence.initialized), static_cast<unsigned long long>(evidence.updated),
        static_cast<unsigned long long>(evidence.fixedUpdated), static_cast<unsigned long long>(evidence.rendered),
        static_cast<unsigned long long>(evidence.unloaded), static_cast<unsigned long long>(evidence.faults));
    // NullRHI resources an owner kept past device shutdown (the soak harness,
    // tools/perf-budget/run_nullrhi_soak.py, requires live=0), as on Linux.
    if (const std::optional<uint32_t> liveResources = GetEngineRuntime().headlessRhiLiveResourcesAtShutdown)
        std::fprintf(stdout, "SPARK_HEADLESS_NULLRHI_RESOURCES live=%u\n", static_cast<unsigned>(*liveResources));
    // Teardown wall time, rounded up so a finished teardown never reads 0 ms;
    // Tests/PackageSmoke/run_headless_boot_loop.py enforces the
    // nullrhi.headless.shutdown_time ceiling of perf-budgets/v1/budget.json.
    std::fprintf(
        stdout, "SPARK_HEADLESS_SHUTDOWN ms=%llu\n",
        static_cast<unsigned long long>(std::chrono::ceil<std::chrono::milliseconds>(teardownElapsed).count()));
    std::fflush(stdout);
    // Work-time distribution for tools/perf-budget/collect_headless_result.py.
    // Every tick above ran on NullRHI: startup returns when it is unavailable.
    // Peak working set of this process only (a new process never inherits the
    // launcher's counters); 0 if the query fails, which the collector rejects.
    // The K32 entry point lives in kernel32, so no psapi.lib link is needed.
    PROCESS_MEMORY_COUNTERS memoryCounters{};
    const uint64_t peakRssKib = K32GetProcessMemoryInfo(GetCurrentProcess(), &memoryCounters, sizeof(memoryCounters))
                                    ? static_cast<uint64_t>(memoryCounters.PeakWorkingSetSize) / 1024u
                                    : 0u;
    tickStats.EmitRecord(/*nullRhiActive=*/nullRhiFrameCount == frameCount, peakRssKib);
    if (!nullRhiShutdown && exitCode == 0)
        exitCode = 3;
    if (!teardownClean && exitCode == 0)
        exitCode = 1;

    if (!Spark::Standalone::launch.receipt.empty() && exitCode == 0)
    {
        if (!sceneVerified || frameCount <= 0 || frameCount != g_testFrameLimit || nullRhiFrameCount != frameCount ||
            evidence.initialized != 1 || evidence.updated != static_cast<uint64_t>(frameCount) ||
            evidence.unloaded != 1 || evidence.faults || !Spark::Standalone::PublishReceipt())
            exitCode = 4;
    }

    // Only free the console if we successfully allocated one in
    // AllocHeadlessConsole. Calling FreeConsole on an inherited console
    // detaches us from the parent's console, which we don't want.
    FreeConsole();
    return exitCode;
}
#endif // SPARK_HEADLESS_SUPPORT
#endif // SPARK_PLATFORM_WINDOWS
