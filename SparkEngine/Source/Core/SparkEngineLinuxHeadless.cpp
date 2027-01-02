/**
 * @file SparkEngineLinuxHeadless.cpp
 * @brief Headless/dedicated-server loop and no-SDL2 fallback path (Linux + macOS).
 *
 * Split from SparkEngineLinux.cpp to keep files under the ~500-line guideline.
 * Contains RunHeadlessLinux (fixed 60 Hz server loop, no graphics/audio) and
 * RunNoSDL2Fallback (windowless validation loop when SDL2 is not compiled in).
 * Shared startup/tick/shutdown helpers live in SparkEngineLinuxInit.cpp.
 */
#include "SparkEngine.h"
#include "Platform.h"
#include "SparkEngineLinuxInternal.h"
#include "Engine/Cinematic/Sequencer.h"
#include "EngineRuntime.h"
#include "EngineContext.h"
#include "StandaloneLaunch.h"
#include "ModuleManager.h"
#include "FaultIsolation.h" // SPARK_GUARDED_UPDATE / SubsystemFaultIsolator (mirrors SparkEngineWindows.cpp)
#include "Engine/Events/EventSystem.h"
#include "Graphics/GraphicsEngine.h"
#include "Input/InputManager.h"
#include "Audio/AudioEngine.h"
#include "Utils/Timer.h"
#include "Utils/ScopeGuard.h"
#include "Utils/SparkConsole.h"
#include "Utils/ConsoleProcessManager.h"
#include "GameplaySystemLifecycle.h"
#include "ModuleHotReload.h"
#include "Utils/Logger.h"
#include "Utils/LogMacros.h" // SPARK_LOG_*
#include "Utils/FreezeDetector.h"
#include "Utils/DeadlockDetector.h"
#include "Utils/HitchDetector.h"
#include "Utils/BenchmarkFramework.h"
#include "Utils/AssetStallDetector.h"
#include "Core/AssetValidator.h"
#include "Utils/NetworkHealthMonitor.h"
#include "Utils/GPUResourceLeakDetector.h"
#include "Utils/InvalidStateDetector.h"
#include "Utils/Assert.h"
#include "FixedTimestepAccumulator.h"
#include "HeadlessTickStats.h"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <format>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <stdexcept>
#include <thread>

#ifndef SPARK_PLATFORM_WINDOWS

#ifdef SPARK_HEADLESS_SUPPORT
/**
 * @brief This process's own peak resident set in KiB, or 0 when not measurable.
 *
 * Linux reads `VmHWM` from /proc/self/status (reset by exec, so it excludes
 * the launching harness). macOS has no equivalent exec-scoped counter wired
 * here and reports 0, which the Linux-only perf collector never accepts.
 */
static uint64_t ReadOwnPeakRssKib()
{
#ifdef __linux__
    std::ifstream status("/proc/self/status");
    if (!status)
    {
        return 0;
    }
    const std::string text{std::istreambuf_iterator<char>(status), std::istreambuf_iterator<char>()};
    return Spark::HeadlessTickStats::ParseVmHwmKib(text);
#else
    return 0;
#endif
}

/**
 * @brief Run the engine in headless/dedicated server mode (Linux).
 *
 * Initializes server-only subsystems (no graphics, no audio), runs a fixed 60 Hz
 * tick loop, and shuts down cleanly on SIGINT/SIGTERM.
 */
static int RunHeadlessLinuxImpl(int argc, char* argv[])
{
    bool teardownCompleted = false;
    bool teardownEligible = false;
    const bool requireGameModule = HasLinuxCommandLineFlag(argc, argv, "-require-game");
    int exitCode = 0;
    try
    {
        Spark::SimpleConsole::GetInstance().LogInfo("=== Spark Engine (Headless/Dedicated Server - Linux) ===");

        // Parity with RunHeadlessWindows: a headless launch runs against an
        // explicit NullRHI device owned by EngineRuntime (released by the shared
        // ShutdownEngineAfterPreflight), so tick measurements are taken on the
        // same no-render backend the linux-nullrhi-ci perf row names.
        if (!GetEngineRuntime().InitializeHeadlessRhi())
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Core, "Linux headless startup could not establish NullRHI");
            return 1;
        }
        teardownEligible = true;

        GetEngineRuntime().eventBus = std::make_unique<Spark::EventBus>();
        GetEngineRuntime().timer = std::make_unique<Timer>();

        // Headless: no gameplay subsystems (no Weather/UI/Dialogue/Modding)
        InitLinuxCoreSubsystems(/*registerGameplay=*/false);
        GetEngineRuntime().CheckInitializationPointForTesting("host-core");
        Spark::Cinematic::SequencerManager::GetInstance().SetAudioBackend(nullptr);

        if (!InitConsole())
        {
            // The lifecycle root already rolled its stages back. Still honor the
            // shared shutdown preflight before releasing the host's resources.
            SPARK_LOG_ERROR(Spark::LogCategory::Core, "RunHeadlessLinux: engine lifecycle failed to initialize");
            if (CanShutdownEngine())
            {
                teardownCompleted = true;
                ShutdownLinuxAfterPreflight();
            }
            return 1;
        }

        // Minimal-init mode skips module loading and all detector singletons.
        // See SparkEngine.cpp::g_minimalInit for the full rationale — on a
        // gVisor sandbox every detector thread is another roll of the dice
        // against the Wine gs.base race, and the main loop runs fine without
        // any of them registered.
        if (!g_minimalInit)
        {
            InitLinuxModulesAndCommands(argc, argv, /*initAudio=*/false);
            GetEngineRuntime().CheckInitializationPointForTesting("host-modules");
            Spark::FreezeDetector::GetInstance().RegisterConsoleCommands();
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
        }
        else
        {
            SPARK_LOG_INFO(Spark::LogCategory::Core, "RunHeadlessLinux: modules + detectors skipped (-minimal-init)");
        }

        if (requireGameModule &&
            (!GetEngineRuntime().moduleManager || GetEngineRuntime().moduleManager->GetInitializedModuleCount() == 0))
        {
            Spark::SimpleConsole::GetInstance().LogError(
                "Required game module was not initialized; terminating with a failure status.");
            g_shutdownRequested.store(true, std::memory_order_relaxed);
            exitCode = 2;
        }
        // -scene: a scene that cannot load must fail the launch, not run an empty
        // engine. Leave through the ordinary shutdown preflight like -require-game.
        if (exitCode == 0 && !LoadLinuxLaunchScene(argc, argv))
        {
            g_shutdownRequested.store(true, std::memory_order_relaxed);
            exitCode = kLinuxSceneLoadFailedExitCode;
        }
    }
    catch (const std::exception& error)
    {
        // A failed teardown must reach main's fatal path without another attempt.
        if (teardownCompleted)
        {
            throw;
        }
        SPARK_LOG_ERROR(Spark::LogCategory::Core, "Headless startup failed: %s", error.what());
        // The RHI checkpoint can throw after publishing the device but before
        // InitializeHeadlessRhi returns and marks the remaining startup eligible.
        if ((teardownEligible || GetEngineRuntime().headlessRhiBridge) && CanShutdownEngine())
        {
            teardownCompleted = true;
            ShutdownLinuxAfterPreflight();
            return 1;
        }
        // No ordinary teardown ran: rethrow to main's fatal path, which leaks the
        // live engine instead of destroying it with the static runtime at exit.
        throw;
    }

    // Fixed 60 Hz server loop
    constexpr auto TICK_INTERVAL = std::chrono::microseconds(16667);
    auto& console = Spark::SimpleConsole::GetInstance();
    console.LogInfo("Starting headless server loop (60 Hz)...");
    console.LogInfo("Press Ctrl+C to stop.");

    if (g_testFrameLimit > 0)
    {
        console.LogInfo(std::format("Test mode: will exit after {} frames", g_testFrameLimit));
    }

    int frameCount = 0;
    int nullRhiFrameCount = 0;
    Spark::HeadlessTickStats tickStats;

    while (true)
    {
        if (g_shutdownRequested)
        {
            if (CanShutdownEngine())
            {
                break;
            }
            console.LogError("Shutdown request cancelled: a module could not checkpoint for safe unload");
            g_shutdownRequested.store(false, std::memory_order_relaxed);
        }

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
        {
            GetEngineRuntime().headlessRhiBridge->BeginFrame();
        }

        SPARK_GUARDED_UPDATE("Modules", "Core", {
            if (GetEngineRuntime().moduleManager && GetEngineRuntime().moduleManager->HasInitializedModules())
            {
                GetEngineRuntime().moduleManager->UpdateAll(dt);
                auto& fixedAcc = Spark::FixedTimestepAccumulator::GetInstance();
                const float fixedDt = fixedAcc.GetFixedTimestep();
                for (uint32_t i = fixedAcc.GetFixedStepCount(); i > 0; --i)
                {
                    GetEngineRuntime().moduleManager->FixedUpdateAll(fixedDt);
                }
            }
        });

        if (GetEngineRuntime().moduleHotReload)
        {
            GetEngineRuntime().moduleHotReload->PollChanges();
        }

        // Pump the audio engine — see TickFrame for the rationale.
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

        // -exec timeline: same scheduling point as the Windows headless loop.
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
        {
            std::this_thread::sleep_for(TICK_INTERVAL - elapsed);
        }
    }

    const bool sceneVerified = !Spark::Standalone::launch.receipt.empty() && EngineContext::Get() &&
                               Spark::IsStandaloneSceneReady(*EngineContext::Get());
    const auto teardownStart = std::chrono::steady_clock::now();
    const bool teardownClean = ShutdownLinuxAfterPreflight();
    const auto teardownElapsed = std::chrono::steady_clock::now() - teardownStart;
    Spark::SimpleConsole::GetInstance().LogInfo("Headless server shut down cleanly.");

    // Same machine-readable records as RunHeadlessWindows, published only after
    // ordinary teardown destroyed the ModuleManager and the NullRHI bridge, so
    // they cover the whole source-host lifetime (parsed strictly by
    // cmake/RunSparkHeadlessNullRHILifecycle.cmake).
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
    // tools/perf-budget/run_nullrhi_soak.py, requires live=0).
    if (const std::optional<uint32_t> liveResources = GetEngineRuntime().headlessRhiLiveResourcesAtShutdown)
    {
        std::fprintf(stdout, "SPARK_HEADLESS_NULLRHI_RESOURCES live=%u\n", static_cast<unsigned>(*liveResources));
    }
    // Teardown wall time, rounded up so a finished teardown never reads 0 ms;
    // Tests/PackageSmoke/run_headless_boot_loop.py enforces the
    // nullrhi.headless.shutdown_time ceiling of perf-budgets/v1/budget.json.
    std::fprintf(
        stdout, "SPARK_HEADLESS_SHUTDOWN ms=%llu\n",
        static_cast<unsigned long long>(std::chrono::ceil<std::chrono::milliseconds>(teardownElapsed).count()));
    std::fflush(stdout);
    if (!nullRhiShutdown && exitCode == 0)
    {
        exitCode = 3;
    }
    if (!teardownClean && exitCode == 0)
    {
        exitCode = 1;
    }

    if (!Spark::Standalone::launch.receipt.empty() && exitCode == 0)
    {
        if (!sceneVerified || frameCount <= 0 || frameCount != g_testFrameLimit || nullRhiFrameCount != frameCount ||
            evidence.initialized != 1 || evidence.updated != static_cast<uint64_t>(frameCount) ||
            evidence.unloaded != 1 || evidence.faults || !Spark::Standalone::PublishReceipt())
        {
            exitCode = 4;
        }
    }

    // Headless teardown keeps module images mapped until process exit (see
    // ShutdownEngineAfterPreflight), so this record reports destroy=0.
    if (requireGameModule)
    {
        EmitLinuxModuleLifecycleRecord();
    }

    // One machine-readable record after full teardown, consumed by
    // tools/perf-budget/collect_headless_result.py. Every tick ran on NullRHI
    // unless the bridge disappeared mid-run, which the frame counts expose.
    tickStats.EmitRecord(/*nullRhiActive=*/nullRhiFrameCount == frameCount, ReadOwnPeakRssKib());
    return exitCode;
}

int RunHeadlessLinux(int argc, char* argv[])
{
    auto& runtime = GetEngineRuntime();
#ifdef SPARK_LIFECYCLE_TEST_HOOKS
    // Only explicitly opted-in test hosts expose fault injection. The callback is
    // private to this startup thread and never crosses the game-module ABI.
    const char* requested = std::getenv("SPARK_TEST_INIT_FAILURE");
    const std::string point = requested != nullptr ? requested : "";
    int hits = 0;
    if (!point.empty())
    {
        runtime.initializationCheckpointForTesting = [&](std::string_view reached)
        {
            if (reached == point)
            {
                ++hits;
                throw std::runtime_error("injected host initialization failure");
            }
        };
    }
#endif
    // Clear the checkpoint however the run ends, without catching: an exception
    // main does not handle still reaches std::terminate at its throw site, so the
    // crash report keeps that stack.
    auto clearCheckpoint = Spark::MakeScopeExit([&runtime] { runtime.initializationCheckpointForTesting = {}; });
    const int result = RunHeadlessLinuxImpl(argc, argv);
    clearCheckpoint.Dismiss();
    runtime.initializationCheckpointForTesting = {};
#ifdef SPARK_LIFECYCLE_TEST_HOOKS
    if (!point.empty())
    {
        extern std::unique_ptr<::World> g_engineEcsWorld;
        unsigned owners =
            static_cast<unsigned>(runtime.graphics != nullptr) + static_cast<unsigned>(runtime.input != nullptr) +
            static_cast<unsigned>(runtime.timer != nullptr) + static_cast<unsigned>(runtime.eventBus != nullptr) +
            static_cast<unsigned>(runtime.moduleManager != nullptr) +
            static_cast<unsigned>(runtime.audioEngine != nullptr) +
            static_cast<unsigned>(runtime.audioBackend != nullptr) +
            static_cast<unsigned>(runtime.moduleHotReload != nullptr) +
            static_cast<unsigned>(runtime.fileCache != nullptr) +
            static_cast<unsigned>(runtime.assetRegistry != nullptr) +
            static_cast<unsigned>(runtime.headlessRhiBridge != nullptr) +
            static_cast<unsigned>(runtime.weaponSystem != nullptr);
#ifdef SPARK_JOLT_PHYSICS_AVAILABLE
        owners += static_cast<unsigned>(runtime.physics != nullptr);
#endif
        const int live = runtime.headlessRhiLiveResourcesAtShutdown.has_value()
                             ? static_cast<int>(*runtime.headlessRhiLiveResourcesAtShutdown)
                             : -1;
        std::fprintf(stdout, "SPARK_INIT_FAILURE point=%s hits=%d owners=%u context=%d world=%d live=%d\n",
                     point.c_str(), hits, owners, EngineContext::Get() != nullptr ? 1 : 0,
                     g_engineEcsWorld != nullptr ? 1 : 0, live);
        std::fflush(stdout);
    }
#endif
    return result;
}
#endif // SPARK_HEADLESS_SUPPORT

#ifndef SPARK_SDL2_AVAILABLE
/**
 * @brief Run the engine without SDL2 (no-window fallback).
 *
 * Initializes engine subsystems in headless-like mode, processes a few ticks
 * to validate initialization, then exits. Used when SDL2 is not available
 * and the engine was not explicitly started in headless mode.
 */
int RunNoSDL2Fallback(int argc, char* argv[])
{
    auto& noSdlConsole = Spark::SimpleConsole::GetInstance();
    noSdlConsole.LogInfo("=== Spark Engine (Linux Build) ===");
    noSdlConsole.LogWarning("SDL2 not available. Running without a window.");
    noSdlConsole.LogWarning("Install SDL2 and rebuild with -DENABLE_SDL2=ON for windowed mode.");

    GetEngineRuntime().eventBus = std::make_unique<Spark::EventBus>();
    GetEngineRuntime().timer = std::make_unique<Timer>();
    GetEngineRuntime().input = std::make_unique<InputManager>();
    GetEngineRuntime().graphics = std::make_unique<GraphicsEngine>();

    HRESULT hr = GetEngineRuntime().graphics->Initialize(nullptr);
    if (FAILED(hr))
        noSdlConsole.LogWarning("Graphics initialization failed (fallback mode).");

    // Engine context, physics, core subsystems, gameplay subsystems
    InitLinuxCoreSubsystems(/*registerGameplay=*/true);

    if (!InitConsole())
    {
        // Lifecycle stages are already rolled back and no module is loaded yet.
        noSdlConsole.LogError("Engine lifecycle failed to initialize; exiting with a failure status.");
        ShutdownLinuxAfterPreflight();
        return 1;
    }
    Spark::SimpleConsole::GetInstance().LogWarning("No SDL2 - engine will exit after initialization.");

    InitLinuxModulesAndCommands(argc, argv, /*initAudio=*/false);

    // -scene: fail the launch rather than validate an empty engine.
    const bool sceneLoadFailed = !LoadLinuxLaunchScene(argc, argv);
    if (sceneLoadFailed)
        g_shutdownRequested.store(true, std::memory_order_relaxed);

    // Minimal loop — process a few ticks to validate initialization, then
    // exit only after every module reaches a safe unload checkpoint.  Keep
    // ticking on a veto so transient persistence failures can be retried;
    // returning from main would destroy runtime state despite the veto.
    int frame = 0;
    bool exitPostponedLogged = false;
    while (true)
    {
        if (g_shutdownRequested || frame >= 10)
        {
            if (CanShutdownEngine())
                break;
            if (!exitPostponedLogged)
            {
                noSdlConsole.LogError("Fallback exit postponed: a module could not checkpoint for safe unload");
                exitPostponedLogged = true;
            }
            g_shutdownRequested.store(false, std::memory_order_relaxed);
        }

        float dt = GetEngineRuntime().timer ? GetEngineRuntime().timer->GetDeltaTime() : 0.016f;
        TickFrame(dt);
        ++frame;
        std::this_thread::sleep_for(std::chrono::milliseconds(16));
    }

    const bool teardownClean = ShutdownLinuxAfterPreflight();
    if (sceneLoadFailed)
        return kLinuxSceneLoadFailedExitCode;
    return teardownClean ? 0 : 1;
}
#endif // !SPARK_SDL2_AVAILABLE

#endif // !SPARK_PLATFORM_WINDOWS
