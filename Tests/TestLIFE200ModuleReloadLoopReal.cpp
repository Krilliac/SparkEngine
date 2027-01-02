/**
 * @file TestLIFE200ModuleReloadLoopReal.cpp
 * @brief LIFE-200: repeated module load/unload, hot-reload and failed-load loops.
 *
 * Drives the production ModuleManager against the real registry lifecycle
 * fixture image, which registers a host console command and a host
 * InvalidStateDetector rule in OnLoad (and throws after registering when
 * SPARK_REGISTRY_FIXTURE_THROW_ON_LOAD is set). Every loop requires the host
 * registries to return to their exact starting size after each iteration, one
 * registration per live image across hot reloads, no guarded-callback faults,
 * and no thread growth. The surviving command is executed after every reload,
 * so a handler left pointing into an unloaded image faults (or trips ASan)
 * instead of passing. A CycleWatchdog turns a hung FreeLibrary/dlclose or
 * loader lock into a named failure. The Lifecycle_ModuleReload CTest carries
 * the lifecycle label, so the Linux ASan/TSan presets run these loops too.
 */

#include "TestFramework.h"

#include "Core/ModuleManager.h"
#include "Engine/ECS/Components.h"
#include "Utils/InvalidStateDetector.h"
#include "Utils/SparkConsole.h"
#include <Spark/Version.h>
#include <Spark/EventSystem.h>

#include "LifecycleLoopGuards.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <cstdio>
#include <string>
#include <thread>

#ifndef SPARK_TEST_REGISTRY_LIFECYCLE_MODULE_PATH
#error SPARK_TEST_REGISTRY_LIFECYCLE_MODULE_PATH must name the registry lifecycle module fixture
#endif

namespace
{
    constexpr const char* kFixtureModule = "Spark Registry Lifecycle Fixture";
    constexpr const char* kFixtureCommand = "registry_fixture_status";
    constexpr const char* kFixtureRule = "RegistryFixture.Rule";
    constexpr const char* kFixtureRuleCategory = "RegistryFixture";
    constexpr const char* kThrowOnLoadVariable = "SPARK_REGISTRY_FIXTURE_THROW_ON_LOAD";

    constexpr int kLoadUnloadCycles = 50;
    constexpr int kReloadCycles = 20;
    constexpr int kFailedLoadCycles = 20;
    constexpr std::chrono::seconds kCycleDeadline{30};

    using ReloadDiagnostics = ModuleManager::ReloadDiagnostics;

    void PrintReloadDiagnostics(const void* state) noexcept
    {
        const auto snapshot = static_cast<const ReloadDiagnostics*>(state)->GetSnapshot();
        std::fprintf(stderr, "[LIFE-200] reload_stage=%s stage_ms=%llu total_ms=%llu\n",
                     ReloadDiagnostics::StageName(snapshot.stage),
                     static_cast<unsigned long long>(snapshot.stageMilliseconds),
                     static_cast<unsigned long long>(snapshot.totalMilliseconds));
    }

    /// Main-thread-owned files/environment; the reader borrows their paths and
    /// is joined before cleanup. The fixture's gate is captured at OnLoad.
    struct UnloadGateScope final
    {
        const std::filesystem::path directory =
            std::filesystem::temp_directory_path() /
            ("spark-reload-probe-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        const std::filesystem::path release = directory / "release";
        const std::filesystem::path entered = directory / "release.entered";
        const std::string previous =
            std::getenv("SPARK_REGISTRY_FIXTURE_UNLOAD_GATE") ? std::getenv("SPARK_REGISTRY_FIXTURE_UNLOAD_GATE") : "";

        UnloadGateScope()
        {
            std::filesystem::create_directory(directory);
            Set(release.string());
        }
        ~UnloadGateScope()
        {
            Set(previous);
            std::error_code error;
            std::filesystem::remove_all(directory, error);
        }
        static void Set(const std::string& value)
        {
#ifdef _WIN32
            _putenv_s("SPARK_REGISTRY_FIXTURE_UNLOAD_GATE", value.c_str());
#else
            if (value.empty())
                unsetenv("SPARK_REGISTRY_FIXTURE_UNLOAD_GATE");
            else
                setenv("SPARK_REGISTRY_FIXTURE_UNLOAD_GATE", value.c_str(), 1);
#endif
        }
    };

    class ReloadLoopEngineContext final : public Spark::IEngineContext
    {
      public:
        GraphicsEngine* GetGraphics() override { return nullptr; }
        const GraphicsEngine* GetGraphics() const override { return nullptr; }
        InputManager* GetInput() override { return nullptr; }
        const InputManager* GetInput() const override { return nullptr; }
        Timer* GetTimer() override { return nullptr; }
        const Timer* GetTimer() const override { return nullptr; }
        Spark::EventBus* GetEventBus() override { return &events; }
        const Spark::EventBus* GetEventBus() const override { return &events; }
        Spark::EventBus events;
        World* GetWorld() override { return &world; }
        const World* GetWorld() const override { return &world; }
        World world;
        AudioEngine* GetAudio() override { return nullptr; }
        const AudioEngine* GetAudio() const override { return nullptr; }
        PhysicsSystem* GetPhysics() override { return nullptr; }
        const PhysicsSystem* GetPhysics() const override { return nullptr; }
        Spark::SaveSystem* GetSaveSystem() override { return nullptr; }
        const Spark::SaveSystem* GetSaveSystem() const override { return nullptr; }
        uint32_t GetEngineVersion() const override { return SPARK_ENGINE_VERSION_PACKED; }
        uint32_t GetSDKVersion() const override { return SPARK_SDK_VERSION; }
    };

    void SetFixtureThrowOnLoad(bool enabled)
    {
#ifdef _WIN32
        _putenv_s(kThrowOnLoadVariable, enabled ? "1" : "");
#else
        if (enabled)
            setenv(kThrowOnLoadVariable, "1", 1);
        else
            unsetenv(kThrowOnLoadVariable);
#endif
    }

    /**
     * Initializes the host console, starts every test from registries without
     * the fixture's entries, and on exit (including an early ASSERT return)
     * clears the throw switch, removes anything a failed iteration left behind
     * and restores the console's prior state.
     */
    struct HostRegistryScope final
    {
        Spark::SimpleConsole& console = Spark::SimpleConsole::GetInstance();
        Spark::InvalidStateDetector& detector = Spark::InvalidStateDetector::GetInstance();
        bool restoreUninitialized = !console.IsInitialized();

        HostRegistryScope()
        {
            if (restoreUninitialized)
                console.Initialize();
            Clear();
        }
        ~HostRegistryScope()
        {
            SetFixtureThrowOnLoad(false);
            Clear();
            if (restoreUninitialized)
                console.Shutdown();
        }

        void Clear()
        {
            console.UnregisterCommand(kFixtureCommand);
            detector.RemoveRulesByCategory(kFixtureRuleCategory);
        }
    };

    /// Shuts down and unloads every module even when an assertion returns early.
    struct ManagerScope final
    {
        ModuleManager& manager;
        ~ManagerScope()
        {
            manager.ShutdownAllAfterPreflight();
            manager.UnloadAll();
        }
    };

    /// Host registry sizes and thread count one iteration must leave unchanged.
    struct HostFootprint
    {
        std::uint32_t consoleCommands = 0;
        std::uint32_t detectorRules = 0;
        std::size_t threads = 0;
    };

    HostFootprint SampleFootprint(const HostRegistryScope& host)
    {
        return {host.console.GetStats().registeredCommands, host.detector.GetRuleCount(),
                LifecycleLoop::CountProcessThreads()};
    }

    /// Registries hold exactly the host entries plus @p fixtureEntries fixture registrations.
    void ExpectFixtureRegistrations(const HostRegistryScope& host, const HostFootprint& empty,
                                    std::uint32_t fixtureEntries)
    {
        EXPECT_EQ(host.console.HasCommand(kFixtureCommand), fixtureEntries != 0);
        EXPECT_EQ(host.detector.HasRule(kFixtureRule), fixtureEntries != 0);
        EXPECT_EQ(host.console.GetStats().registeredCommands, empty.consoleCommands + fixtureEntries);
        EXPECT_EQ(host.detector.GetRuleCount(), empty.detectorRules + fixtureEntries);
    }

    void ExpectNoThreadGrowth(const HostFootprint& baseline)
    {
        EXPECT_LE(LifecycleLoop::CountProcessThreads(), baseline.threads + LifecycleLoop::kOsThreadSlack);
    }
} // namespace

TEST(ModuleReload_RepeatedLoadUnloadRestoresHostRegistries)
{
    HostRegistryScope host;
    ReloadLoopEngineContext context;
    LifecycleLoop::CycleWatchdog watchdog(kCycleDeadline);
    const HostFootprint empty = SampleFootprint(host);

    HostFootprint baseline;
    for (int cycle = 0; cycle < kLoadUnloadCycles; ++cycle)
    {
        watchdog.Arm("fixture load/unload cycle " + std::to_string(cycle));
        {
            ModuleManager manager;
            ManagerScope managerScope{manager};
            ASSERT_TRUE(manager.LoadModule(SPARK_TEST_REGISTRY_LIFECYCLE_MODULE_PATH));
            ASSERT_TRUE(manager.InitializeAll(&context));
            ExpectFixtureRegistrations(host, empty, 1);
            EXPECT_TRUE(host.console.ExecuteCommand(kFixtureCommand));

            ASSERT_TRUE(manager.ShutdownAll());
            manager.UnloadAll();
            EXPECT_EQ(manager.GetModuleCount(), std::size_t{0});
            EXPECT_EQ(manager.GetLifecycleEvidence().faults, std::uint64_t{0});
        }
        watchdog.Disarm();

        ExpectFixtureRegistrations(host, empty, 0);
        if (cycle == 0)
        {
            baseline = SampleFootprint(host);
            ASSERT_TRUE(baseline.threads > 0);
            continue;
        }
        ExpectNoThreadGrowth(baseline);
    }
}

TEST(ModuleReload_RepeatedReloadModuleKeepsSingleRegistration)
{
    HostRegistryScope host;
    ReloadLoopEngineContext context;
    UnloadGateScope gate;
    const char* trace = std::getenv("SPARK_MODULE_RELOAD_TRACE");
    ReloadDiagnostics diagnostics(trace && trace[0] == '1');
    LifecycleLoop::CycleWatchdog watchdog(kCycleDeadline, PrintReloadDiagnostics, &diagnostics);
    const HostFootprint empty = SampleFootprint(host);

    ModuleManager manager;
    ManagerScope managerScope{manager};
    ASSERT_TRUE(manager.LoadModule(SPARK_TEST_REGISTRY_LIFECYCLE_MODULE_PATH));
    ASSERT_TRUE(manager.InitializeAll(&context));
    UnloadGateScope::Set("");
    ExpectFixtureRegistrations(host, empty, 1);
    EXPECT_TRUE(diagnostics.GetSnapshot().stage == ReloadDiagnostics::Stage::Idle);

    // Const lookup never creates a missing EnTT pool. The resident host must
    // prepare these before a game image can allocate them with its own vtable.
    const auto& registry = context.world.GetRegistry();
    ASSERT_TRUE(registry.storage<NameComponent>() != nullptr);
    ASSERT_TRUE(registry.storage<TagComponent>() != nullptr);
    ASSERT_TRUE(registry.storage<HealthComponent>() != nullptr);
    ASSERT_TRUE(registry.storage<MeshRenderer>() != nullptr);
    ASSERT_TRUE(registry.storage<Transform>() != nullptr);

    HostFootprint baseline;
    for (int cycle = 0; cycle < kReloadCycles; ++cycle)
    {
        watchdog.Arm("fixture hot reload " + std::to_string(cycle));
        ReloadDiagnostics::Snapshot observed{ReloadDiagnostics::Stage::Idle, 0, 0};
        bool enteredGate = false;
        std::thread reader;
        struct ThreadJoinGuard
        {
            std::thread& thread;
            ~ThreadJoinGuard()
            {
                if (thread.joinable())
                    thread.join();
            }
        } joinReader{reader};
        if (cycle == 0)
        {
            // A real outgoing OnUnload waits here. Sample from another thread
            // while the lifecycle thread is blocked, then release it. This
            // proves diagnostics do not need the blocked thread's engine locks.
            reader = std::thread(
                [&]
                {
                    const auto deadline = std::chrono::steady_clock::now() + kCycleDeadline;
                    std::error_code error;
                    while (!(enteredGate = std::filesystem::exists(gate.entered, error)) &&
                           std::chrono::steady_clock::now() < deadline)
                    {
                        std::this_thread::sleep_for(std::chrono::milliseconds(1));
                        error.clear();
                    }
                    observed = diagnostics.GetSnapshot();
                    if (FILE* release = std::fopen(gate.release.string().c_str(), "wb"))
                        std::fclose(release);
                });
        }
        const bool reloaded = manager.ReloadModule(kFixtureModule, &context, &diagnostics);
        if (reader.joinable())
            reader.join();
        watchdog.Disarm();
        ASSERT_TRUE(reloaded);
        if (cycle == 0)
        {
            EXPECT_TRUE(enteredGate);
            EXPECT_TRUE(observed.stage == ReloadDiagnostics::Stage::UnloadOutgoing);
            EXPECT_GE(observed.totalMilliseconds, observed.stageMilliseconds);
        }
        const auto completed = diagnostics.GetSnapshot();
        EXPECT_TRUE(completed.stage == ReloadDiagnostics::Stage::Complete);
        // The first subscriber lived in the unloaded DLL. Both the host RTTI
        // lookup and the replacement's subscription must still work.
        EXPECT_EQ(context.events.SubscriberCount<Spark::WeatherChangedEvent>(), size_t{1});
        context.events.Publish(Spark::WeatherChangedEvent{});
        EXPECT_EQ(completed.stageMilliseconds, uint64_t{0});
        if (completed.totalMilliseconds >= 1000)
            PrintReloadDiagnostics(&diagnostics);

        // The replacement registered before the outgoing image unloaded: exactly
        // one registration survives, and it dispatches into the live image.
        ASSERT_TRUE(manager.GetModule(kFixtureModule) != nullptr);
        EXPECT_EQ(manager.GetModuleCount(), std::size_t{1});
        ExpectFixtureRegistrations(host, empty, 1);
        EXPECT_TRUE(host.console.ExecuteCommand(kFixtureCommand));
        EXPECT_EQ(manager.GetLifecycleEvidence().faults, std::uint64_t{0});

        if (cycle == 0)
        {
            baseline = SampleFootprint(host);
            ASSERT_TRUE(baseline.threads > 0);
            continue;
        }
        ExpectNoThreadGrowth(baseline);
    }

    EXPECT_FALSE(manager.ReloadModule("missing diagnostic fixture", &context, &diagnostics));
    EXPECT_TRUE(diagnostics.GetSnapshot().stage == ReloadDiagnostics::Stage::Failed);
    ExpectFixtureRegistrations(host, empty, 1);
    ASSERT_TRUE(manager.ShutdownAll());
    ExpectFixtureRegistrations(host, empty, 0);
    manager.UnloadAll();
    EXPECT_EQ(context.events.SubscriberCount<Spark::WeatherChangedEvent>(), size_t{0});
    context.events.Publish(Spark::WeatherChangedEvent{});
    context.events.ClearAll();
    EXPECT_EQ(manager.GetModuleCount(), std::size_t{0});
}

TEST(ModuleReload_ThrowingLoadInLoopLeavesNoResidue)
{
    HostRegistryScope host;
    ReloadLoopEngineContext context;
    LifecycleLoop::CycleWatchdog watchdog(kCycleDeadline);
    const HostFootprint empty = SampleFootprint(host);

    HostFootprint baseline;
    for (int cycle = 0; cycle < kFailedLoadCycles; ++cycle)
    {
        // Alternate: an OnLoad that throws after registering, then a clean load
        // of the same image, which must still succeed.
        const bool throwOnLoad = cycle % 2 == 0;
        watchdog.Arm(std::string(throwOnLoad ? "throwing" : "clean") + " fixture load " + std::to_string(cycle));
        {
            ModuleManager manager;
            ManagerScope managerScope{manager};
            ASSERT_TRUE(manager.LoadModule(SPARK_TEST_REGISTRY_LIFECYCLE_MODULE_PATH));

            SetFixtureThrowOnLoad(throwOnLoad);
            bool initialized = throwOnLoad; // the wrong answer, so a skipped call cannot pass
            EXPECT_NO_THROW(initialized = manager.InitializeAll(&context));
            SetFixtureThrowOnLoad(false);

            EXPECT_EQ(initialized, !throwOnLoad);
            EXPECT_EQ(manager.GetModule(kFixtureModule) != nullptr, !throwOnLoad);
            ExpectFixtureRegistrations(host, empty, throwOnLoad ? 0 : 1);
            if (!throwOnLoad)
            {
                EXPECT_TRUE(host.console.ExecuteCommand(kFixtureCommand));
                ASSERT_TRUE(manager.ShutdownAll());
            }
            manager.UnloadAll();
            EXPECT_EQ(manager.GetModuleCount(), std::size_t{0});
        }
        watchdog.Disarm();

        ExpectFixtureRegistrations(host, empty, 0);
        if (cycle == 0)
        {
            baseline = SampleFootprint(host);
            ASSERT_TRUE(baseline.threads > 0);
            continue;
        }
        ExpectNoThreadGrowth(baseline);
    }
}
