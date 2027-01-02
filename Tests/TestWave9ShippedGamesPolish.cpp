/**
 * @file TestWave9ShippedGamesPolish.cpp
 * @brief Wave 9 production-source regression suite for all 11 shipped game modules
 *        pure SparkPublicSDK v17 source hygiene, DLL ABI/metadata export checks,
 *        repeated lifecycle torture (dt = 0 / negative / NaN / Inf / 5.0f,
 *        OnResize(0, 0) / negative / 1920x1080), hot-reload command & state-rule
 *        unregistration symmetry, null-context fail-closed + unloaded no-op safety,
 *        pause/resume reset hygiene, and World swap/reset resilience across reloads.
 */

#include "TestFramework.h"

#if defined(SPARK_TEST_HAS_GAME_MODULES)
#include "Fixtures/ScopedUnboundedFileSize.h"
#include "TF120PeerProcess.h"
#include "Persistence/TFWorldSave.h"
#include <Spark/JsonUtils.h>
#include <iostream>
#include <sstream>
#endif

#include "Core/AssetIntegration.h"
#include "Core/EngineContext.h"
#include "Core/ModuleManager.h"
#include "Engine/ECS/Components.h"
#include "Engine/SaveSystem/SaveSystem.h"
#include "Utils/InvalidStateDetector.h"
#include "Utils/LocalFileCache.h"
#include "Utils/SparkConsole.h"
#include "Utils/Timer.h"
#include <Spark/EventSystem.h>
#include <Spark/IConsole.h>
#include <Spark/IEngineContext.h>
#include <Spark/IModule.h>
#include <Spark/Version.h>

#if defined(SPARK_TEST_HAS_IMGUI) && defined(SPARK_TEST_HAS_PHYSICS)
#include "RacingPhysicsTestWorld.h"
#include "../GameModules/SparkGameRacing/Source/AI/RacingAIDriver.h"
#include "../GameModules/SparkGameRacing/Source/Camera/RacingCameraSystem.h"
#include "../GameModules/SparkGameRacing/Source/Core/RacingEngineSystems.h"
#include "../GameModules/SparkGameRacing/Source/Core/RacingRaceFlow.h"
#include "../GameModules/SparkGameRacing/Source/HUD/RacingHUDSystem.h"
#include "../GameModules/SparkGameRacing/Source/Race/RacingRaceManager.h"
#include "../GameModules/SparkGameRacing/Source/Track/RacingTrackSystem.h"
#include "../GameModules/SparkGameRacing/Source/Vehicle/RacingVehicleSystem.h"
#endif

#ifdef SPARK_ANGELSCRIPT_SUPPORT
#include "Engine/Scripting/AngelScriptEngine.h"
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace
{
    namespace fs = std::filesystem;

    struct ShippedModuleSpec
    {
        const char* targetName = nullptr;
        const char* probeCommand = nullptr;
        bool requiresPhysics = false;
        bool requiresHeadlessFlag = false;
        bool requiresAngelScript = false;
        bool useTempWorkingDir = false;
    };

    constexpr std::array<ShippedModuleSpec, 11> kShippedModules = {{
        {"SparkGame", "showcase_status", false, false, false, false},
        {"SparkGameARPG", "arpg_status", false, false, false, false},
        {"SparkGameFPS", "level", false, true, false, false},
        {"SparkGameMMO", "mmo_status", false, false, false, true},
        {"SparkGameMMOFPS", "tf_status", false, false, false, false},
        {"SparkGameOpenWorld", "ow_status", false, false, false, false},
        {"SparkGamePlatformer", "platformer_status", false, false, false, false},
        {"SparkGameRPG", "rpg_status", false, false, false, false},
        {"SparkGameRTS", "rts_status", false, false, false, false},
        {"SparkGameRacing", "race_status", true, false, false, false},
        {"SparkGameVisualScript", "vs_status", false, false, true, false},
    }};

#if defined(SPARK_TEST_HAS_GAME_MODULES)
    std::string PlatformModuleFilename(std::string_view targetName)
    {
#if defined(_WIN32)
        return std::string(targetName) + ".dll";
#elif defined(__APPLE__)
        return "lib" + std::string(targetName) + ".dylib";
#else
        return "lib" + std::string(targetName) + ".so";
#endif
    }

    fs::path ResolveModuleBinaryPath(std::string_view targetName)
    {
        // All in-tree module targets share an output directory. On POSIX it is separate from the
        // executable directory, where copies may be absent or stale when only SparkTests was built.
        return fs::u8path(SPARK_TEST_SPARK_GAME_MODULE_PATH).parent_path() / PlatformModuleFilename(targetName);
    }

    std::string PathToUtf8(const fs::path& path)
    {
        const std::u8string utf8 = path.generic_u8string();
        return {reinterpret_cast<const char*>(utf8.data()), utf8.size()};
    }

    bool LoadShippedModule(ModuleManager& manager, const fs::path& path)
    {
        // Staging an instrumented module can exceed the sanitizer wrapper's 16 MiB file limit.
        // Restore the limit before initialization, including in the cold-start peer.
        const SparkTestFixtures::ScopedUnboundedFileSize fileSizeLimit;
        return manager.LoadModule(PathToUtf8(path));
    }

    struct ScopedWorkingDirectory final
    {
        fs::path saved{};
        bool active = false;

        explicit ScopedWorkingDirectory(const fs::path& targetDir)
        {
            std::error_code ec;
            saved = fs::current_path(ec);
            if (!ec && !targetDir.empty())
            {
                fs::current_path(targetDir, ec);
                active = !ec;
            }
        }

        ~ScopedWorkingDirectory()
        {
            if (active)
            {
                std::error_code ec;
                fs::current_path(saved, ec);
            }
        }

        ScopedWorkingDirectory(const ScopedWorkingDirectory&) = delete;
        ScopedWorkingDirectory& operator=(const ScopedWorkingDirectory&) = delete;
    };

    struct ScopedTempDirectory final
    {
        fs::path path{};

        explicit ScopedTempDirectory(std::string_view tag)
        {
            static std::atomic<uint32_t> sequence{0};
            std::error_code ec;
            const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
            path = fs::temp_directory_path(ec) / ("spark_w9_polish_" + std::string(tag) + "_" + std::to_string(stamp) +
                                                  "_" + std::to_string(sequence.fetch_add(1u)));
            fs::create_directories(path, ec);
        }

        ~ScopedTempDirectory()
        {
            if (!path.empty())
            {
                std::error_code ec;
                fs::remove_all(path, ec);
            }
        }

        ScopedTempDirectory(const ScopedTempDirectory&) = delete;
        ScopedTempDirectory& operator=(const ScopedTempDirectory&) = delete;
    };

    struct HostRegistryScope final
    {
        Spark::SimpleConsole& console = Spark::SimpleConsole::GetInstance();
        Spark::InvalidStateDetector& detector = Spark::InvalidStateDetector::GetInstance();
        bool restoreUninitialized = false;

        HostRegistryScope()
        {
            restoreUninitialized = !console.IsInitialized();
            if (restoreUninitialized)
            {
                console.Initialize();
            }
        }

        ~HostRegistryScope()
        {
            if (restoreUninitialized)
            {
                console.Shutdown();
            }
        }

        HostRegistryScope(const HostRegistryScope&) = delete;
        HostRegistryScope& operator=(const HostRegistryScope&) = delete;
    };

    struct RegistrySnapshot
    {
        std::uint32_t consoleCommands = 0;
        std::uint32_t detectorRules = 0;
    };

    RegistrySnapshot SampleRegistries(const HostRegistryScope& host)
    {
        return {host.console.GetStats().registeredCommands, host.detector.GetRuleCount()};
    }

    struct ModuleTestHost;

    struct ManagerScope final
    {
        ModuleManager& manager;
        ModuleTestHost* hostEnv = nullptr;
        ~ManagerScope();
    };

    // Forward all IConsole registrations from dynamically loaded SparkRuntime-backed
    // DLLs (including NativeDiagnostics::ConsoleRegisterCommand via InjectedConsole)
    // into SparkTests' host SimpleConsole registry.
    class PolishTestConsole final : public Spark::IConsole
    {
      public:
        bool RegisterCommand(std::string_view name, CommandHandler handler, std::string_view help,
                             std::string_view category, std::string_view usage) override
        {
            return Spark::SimpleConsole::GetInstance().RegisterCommand(
                std::string(name), std::move(handler), std::string(help), std::string(category), std::string(usage));
        }

        void UnregisterCommand(std::string_view name) override
        {
            Spark::SimpleConsole::GetInstance().UnregisterCommand(std::string(name));
        }

        void Print(std::string_view message, std::string_view type) override
        {
            Spark::SimpleConsole::GetInstance().Log(std::string(message), std::string(type));
        }
    };

    class HeadlessPolishContext final : public EngineContext
    {
      public:
        bool headless = false;
        PolishTestConsole consoleBridge{};

        bool IsHeadless() const override { return headless; }
        Spark::IConsole* GetConsole() override { return &consoleBridge; }
    };

    struct ModuleTestHost final
    {
        std::unique_ptr<World> world = std::make_unique<World>();
        Spark::EventBus events{};
        Timer timer{};
        Spark::LocalFileCache fileCache{};
        Spark::AssetRegistry assetRegistry{};
        HeadlessPolishContext context{};
        bool physicsReady = false;
        bool scriptReady = false;

#ifdef SPARK_ANGELSCRIPT_SUPPORT
        std::unique_ptr<AngelScriptEngine> scriptEngine{};
#endif

        explicit ModuleTestHost(const ShippedModuleSpec& spec)
        {
            context.headless = spec.requiresHeadlessFlag;
            context.SetWorld(world.get());
            context.SetEventBus(&events);
            context.SetTimer(&timer);
            context.SetSaveSystem(&Spark::SaveSystem::GetInstance());
            context.SetFileCache(&fileCache);
            context.SetAssetRegistry(&assetRegistry);

            // Note: SparkTests statically embeds Jolt.lib while SparkGameRacing.dll links
            // SparkRuntime.dll's Jolt instance; leave context.GetPhysics() null for cross-DLL
            // fail-closed rollback testing and exercise live Jolt Racing subsystems in-process.
            physicsReady = false;

#ifdef SPARK_ANGELSCRIPT_SUPPORT
            if (spec.requiresAngelScript)
            {
                scriptEngine = std::make_unique<AngelScriptEngine>();
                if (scriptEngine->Initialize())
                {
                    context.SetScriptEngine(scriptEngine.get());
                    scriptReady = true;
                }
            }
#endif
        }

        ~ModuleTestHost()
        {
#ifdef SPARK_ANGELSCRIPT_SUPPORT
            if (scriptEngine)
            {
                if (world && AngelScriptEngine::GetBoundWorld() == world.get())
                {
                    AngelScriptEngine::BindWorld(nullptr);
                }
                context.SetScriptEngine(nullptr);
                scriptEngine->Shutdown();
                scriptEngine.reset();
            }
#endif
            context.SetWorld(nullptr);
        }

        void SwapToFreshWorld()
        {
            context.SetWorld(nullptr);
            world.reset();
            world = std::make_unique<World>();
            context.SetWorld(world.get());
        }

        // EventBus.h DLL lifetime contract: unsubscription does not destroy typed
        // EventBus channels (nor EnTT component pools) whose RTTI/vtables/deleters
        // may reside in the loaded module DLL. Clear them before FreeLibrary/dlclose.
        void PrepareForImageUnload(bool recreateWorld = false)
        {
            events.ClearAll();
            context.SetWorld(nullptr);
            world.reset();
            if (recreateWorld)
            {
                world = std::make_unique<World>();
                context.SetWorld(world.get());
            }
        }

        bool CanLoadModule(const ShippedModuleSpec& spec) const
        {
            if (spec.requiresPhysics && !physicsReady)
            {
                return false;
            }
            if (spec.requiresAngelScript && !scriptReady)
            {
                return false;
            }
            return true;
        }

        ModuleTestHost(const ModuleTestHost&) = delete;
        ModuleTestHost& operator=(const ModuleTestHost&) = delete;
    };

    ManagerScope::~ManagerScope()
    {
        manager.ShutdownAllAfterPreflight();
        if (hostEnv != nullptr)
        {
            hostEnv->PrepareForImageUnload(false);
        }
        manager.UnloadAll();
    }

#endif

#if defined(SPARK_TEST_HAS_GAME_MODULES) || (defined(SPARK_TEST_HAS_IMGUI) && defined(SPARK_TEST_HAS_PHYSICS))
    void ExpectAllTransformsFinite(World& world)
    {
        auto& registry = world.GetRegistry();
        auto view = registry.view<Transform>();
        for (const auto entity : view)
        {
            const Transform& tr = view.get<Transform>(entity);
            EXPECT_TRUE(std::isfinite(tr.position.x));
            EXPECT_TRUE(std::isfinite(tr.position.y));
            EXPECT_TRUE(std::isfinite(tr.position.z));
            EXPECT_TRUE(std::isfinite(tr.rotation.x));
            EXPECT_TRUE(std::isfinite(tr.rotation.y));
            EXPECT_TRUE(std::isfinite(tr.rotation.z));
            EXPECT_TRUE(std::isfinite(tr.scale.x));
            EXPECT_TRUE(std::isfinite(tr.scale.y));
            EXPECT_TRUE(std::isfinite(tr.scale.z));
        }
    }

#endif

#if defined(SPARK_TEST_HAS_GAME_MODULES)
    void RunTortureSequence(const ShippedModuleSpec& spec)
    {
        const fs::path modulePath = ResolveModuleBinaryPath(spec.targetName);
        ASSERT_TRUE(fs::is_regular_file(modulePath));

        ScopedTempDirectory tempDir(spec.targetName);
        ScopedWorkingDirectory cwd(spec.useTempWorkingDir ? tempDir.path : fs::path(SPARK_TEST_SOURCE_DIR));

        HostRegistryScope host{};
        ModuleTestHost env(spec);
        const RegistrySnapshot baseline = SampleRegistries(host);

        ModuleManager manager{};
        ManagerScope managerScope{manager, &env};
        ASSERT_TRUE(LoadShippedModule(manager, modulePath));

        const auto loaded = manager.GetModulePathsAndNames();
        ASSERT_EQ(loaded.size(), std::size_t{1});
        Spark::IModule* mod = manager.GetModule(loaded.front().first);
        ASSERT_TRUE(mod != nullptr);
        EXPECT_EQ(mod->GetModuleInfo().sdkVersion, SPARK_SDK_VERSION);

        if (!env.CanLoadModule(spec))
        {
            EXPECT_FALSE(manager.InitializeAll(&env.context));
            env.PrepareForImageUnload(false);
            managerScope.hostEnv = nullptr;
            manager.UnloadAll();
            const RegistrySnapshot afterFailed = SampleRegistries(host);
            EXPECT_EQ(afterFailed.consoleCommands, baseline.consoleCommands);
            EXPECT_EQ(afterFailed.detectorRules, baseline.detectorRules);
            return;
        }

        // Cycle 1: managed load + extreme dt / non-finite dt / zero & negative resize torture.
        ASSERT_TRUE(manager.InitializeAll(&env.context));
        const float quietNaN = std::numeric_limits<float>::quiet_NaN();
        const float posInf = std::numeric_limits<float>::infinity();

        manager.UpdateAll(0.0f);
        manager.UpdateAll(-0.05f);
        manager.UpdateAll(quietNaN);
        manager.UpdateAll(posInf);
        manager.UpdateAll(5.0f);
        manager.FixedUpdateAll(0.0f);
        manager.FixedUpdateAll(-0.05f);
        manager.FixedUpdateAll(quietNaN);
        manager.FixedUpdateAll(5.0f);
        manager.ResizeAll(0, 0);
        manager.ResizeAll(-16, -9);
        manager.ResizeAll(1920, 1080);
        manager.UpdateAll(0.016f);
        manager.FixedUpdateAll(0.016f);

        ASSERT_TRUE(host.console.HasCommand(spec.probeCommand));
        EXPECT_TRUE(host.console.ExecuteCommand(spec.probeCommand));
        ExpectAllTransformsFinite(*env.world);

        ASSERT_TRUE(manager.ShutdownAll());
        EXPECT_EQ(manager.GetLifecycleEvidence().faults, std::uint64_t{0});

        const RegistrySnapshot afterCycle1 = SampleRegistries(host);
        EXPECT_FALSE(host.console.HasCommand(spec.probeCommand));
        EXPECT_EQ(afterCycle1.consoleCommands, baseline.consoleCommands);
        EXPECT_EQ(afterCycle1.detectorRules, baseline.detectorRules);

        // Cycle 2: direct same-instance reload + torture + direct OnUnload (without ModuleManager backstop)
        // + double-OnUnload idempotency.
        ASSERT_TRUE(mod->OnLoad(&env.context));
        EXPECT_NO_THROW(mod->OnUpdate(0.0f));
        EXPECT_NO_THROW(mod->OnUpdate(-0.05f));
        EXPECT_NO_THROW(mod->OnUpdate(quietNaN));
        EXPECT_NO_THROW(mod->OnUpdate(5.0f));
        EXPECT_NO_THROW(mod->OnFixedUpdate(0.0f));
        EXPECT_NO_THROW(mod->OnFixedUpdate(-0.05f));
        EXPECT_NO_THROW(mod->OnFixedUpdate(quietNaN));
        EXPECT_NO_THROW(mod->OnFixedUpdate(5.0f));
        EXPECT_NO_THROW(mod->OnResize(0, 0));
        EXPECT_NO_THROW(mod->OnResize(-1, -1));
        EXPECT_NO_THROW(mod->OnResize(1920, 1080));
        EXPECT_NO_THROW(mod->OnUpdate(0.016f));
        EXPECT_NO_THROW(mod->OnFixedUpdate(0.016f));

        ASSERT_TRUE(host.console.HasCommand(spec.probeCommand));
        EXPECT_TRUE(host.console.ExecuteCommand(spec.probeCommand));
        ExpectAllTransformsFinite(*env.world);

        EXPECT_NO_THROW(mod->OnUnload());
        const RegistrySnapshot afterCycle2 = SampleRegistries(host);
        EXPECT_FALSE(host.console.HasCommand(spec.probeCommand));
        EXPECT_EQ(afterCycle2.consoleCommands, baseline.consoleCommands);
        EXPECT_EQ(afterCycle2.detectorRules, baseline.detectorRules);

        // Double OnUnload must be a clean no-op.
        EXPECT_NO_THROW(mod->OnUnload());
        const RegistrySnapshot afterDoubleUnload = SampleRegistries(host);
        EXPECT_EQ(afterDoubleUnload.consoleCommands, baseline.consoleCommands);
        EXPECT_EQ(afterDoubleUnload.detectorRules, baseline.detectorRules);

        env.PrepareForImageUnload(false);
        managerScope.hostEnv = nullptr;
        manager.UnloadAll();
        EXPECT_EQ(manager.GetModuleCount(), std::size_t{0});
    }

    void RunWorldSwapReloadCheck(const ShippedModuleSpec& spec)
    {
        const fs::path modulePath = ResolveModuleBinaryPath(spec.targetName);
        ASSERT_TRUE(fs::is_regular_file(modulePath));

        ScopedTempDirectory tempDir(std::string(spec.targetName) + "_wswap");
        ScopedWorkingDirectory cwd(spec.useTempWorkingDir ? tempDir.path : fs::path(SPARK_TEST_SOURCE_DIR));

        HostRegistryScope host{};
        ModuleTestHost env(spec);
        const RegistrySnapshot baseline = SampleRegistries(host);
        if (!env.CanLoadModule(spec))
        {
            return;
        }

        ModuleManager manager{};
        ManagerScope managerScope{manager, &env};
        ASSERT_TRUE(LoadShippedModule(manager, modulePath));

        const auto loaded = manager.GetModulePathsAndNames();
        ASSERT_EQ(loaded.size(), std::size_t{1});
        Spark::IModule* mod = manager.GetModule(loaded.front().first);
        ASSERT_TRUE(mod != nullptr);

        // Cycle 1 against World A.
        ASSERT_TRUE(mod->OnLoad(&env.context));
        EXPECT_NO_THROW(mod->OnUpdate(0.016f));
        EXPECT_NO_THROW(mod->OnFixedUpdate(0.016f));
        ExpectAllTransformsFinite(*env.world);
        EXPECT_TRUE(host.console.ExecuteCommand(spec.probeCommand));
        EXPECT_NO_THROW(mod->OnUnload());

        // Destroy World A completely and construct a brand-new World B.
        env.SwapToFreshWorld();
        ASSERT_TRUE(env.world != nullptr);

        // Cycle 2 against World B — must touch zero dangling World A pointers or stale EntityIDs.
        ASSERT_TRUE(mod->OnLoad(&env.context));
        EXPECT_NO_THROW(mod->OnUpdate(0.016f));
        EXPECT_NO_THROW(mod->OnFixedUpdate(0.016f));
        EXPECT_NO_THROW(mod->OnResize(0, 0));
        EXPECT_NO_THROW(mod->OnResize(1280, 720));
        EXPECT_TRUE(host.console.ExecuteCommand(spec.probeCommand));
        ExpectAllTransformsFinite(*env.world);

        EXPECT_NO_THROW(mod->OnUnload());
        EXPECT_NO_THROW(mod->OnUnload());
        env.PrepareForImageUnload(false);
        managerScope.hostEnv = nullptr;
        manager.UnloadAll();

        const RegistrySnapshot afterSwap = SampleRegistries(host);
        EXPECT_EQ(afterSwap.consoleCommands, baseline.consoleCommands);
        EXPECT_EQ(afterSwap.detectorRules, baseline.detectorRules);
    }

    const ShippedModuleSpec& FindSpec(std::string_view targetName)
    {
        for (const ShippedModuleSpec& spec : kShippedModules)
        {
            if (targetName == spec.targetName)
            {
                return spec;
            }
        }
        return kShippedModules.front();
    }
#endif
} // namespace

// ============================================================================
// 1. Pure SparkPublicSDK v17 Source-Hygiene & Binary Metadata Contracts
// ============================================================================

TEST(Wave9ShippedGamesPolish_AllElevenModulesPureSdkV17SourceHygiene)
{
    const fs::path root(SPARK_TEST_SOURCE_DIR);
    EXPECT_EQ(Spark::GetSDKVersion(), 17u);
    EXPECT_EQ(SPARK_SDK_VERSION, 17u);

    std::size_t totalSdkIncludes = 0;
    for (const ShippedModuleSpec& spec : kShippedModules)
    {
        const fs::path sourceRoot = root / "GameModules" / spec.targetName / "Source";
        ASSERT_TRUE(fs::is_directory(sourceRoot));

        std::size_t moduleSdkIncludes = 0;
        for (const auto& entry : fs::recursive_directory_iterator(sourceRoot))
        {
            if (!entry.is_regular_file())
            {
                continue;
            }
            const fs::path& file = entry.path();
            const fs::path ext = file.extension();
            if (ext != ".cpp" && ext != ".h" && ext != ".hpp" && ext != ".inl")
            {
                continue;
            }

            std::ifstream input(file);
            ASSERT_TRUE(input.good());
            for (std::string line; std::getline(input, line);)
            {
                const std::size_t first = line.find_first_not_of(" \t");
                if (first == std::string::npos || line[first] != '#')
                {
                    continue;
                }
                const std::size_t directive = line.find_first_not_of(" \t", first + 1);
                if (directive == std::string::npos || line.compare(directive, 7, "include") != 0)
                {
                    continue;
                }
                const std::size_t start = line.find_first_of("\"<", directive + 7);
                if (start == std::string::npos)
                {
                    continue;
                }
                const std::size_t end = line.find_first_of("\">", start + 1);
                if (end == std::string::npos || end <= start + 1)
                {
                    continue;
                }

                const std::string headerStr = line.substr(start + 1, end - start - 1);
                const fs::path header(headerStr);
                if (line[start] == '<' && !header.has_parent_path())
                {
                    continue; // Standard library, Win32, or optional <imgui.h>.
                }

                EXPECT_FALSE(header.has_root_path());
                EXPECT_TRUE(std::find(header.begin(), header.end(), fs::path("..")) == header.end());

                const bool isPublicSdk = fs::is_regular_file(root / "SparkSDK/Include" / header);
                const bool isModuleLocal =
                    fs::is_regular_file(sourceRoot / header) || fs::is_regular_file(file.parent_path() / header);
                const bool isSysHeader =
                    (line[start] == '<') && (headerStr.starts_with("sys/") || headerStr.starts_with("arpa/") ||
                                             headerStr.starts_with("netinet/") || headerStr.starts_with("net/"));

                if (isPublicSdk)
                {
                    ++moduleSdkIncludes;
                }
                else
                {
                    EXPECT_TRUE(isModuleLocal || isSysHeader);
                }
            }
        }
        EXPECT_GT(moduleSdkIncludes, std::size_t{0});
        totalSdkIncludes += moduleSdkIncludes;
    }
    EXPECT_GE(totalSdkIncludes, std::size_t{11});
}

#if defined(SPARK_TEST_HAS_GAME_MODULES)
TEST(Wave9ShippedGamesPolish_AllElevenModuleBinariesExportSdkV17)
{
    for (const ShippedModuleSpec& spec : kShippedModules)
    {
        const fs::path modulePath = ResolveModuleBinaryPath(spec.targetName);
        ASSERT_TRUE(fs::is_regular_file(modulePath));

        ModuleManager manager{};
        ManagerScope managerScope{manager};
        ASSERT_TRUE(LoadShippedModule(manager, modulePath));

        const auto loaded = manager.GetModulePathsAndNames();
        ASSERT_EQ(loaded.size(), std::size_t{1});
        Spark::IModule* mod = manager.GetModule(loaded.front().first);
        ASSERT_TRUE(mod != nullptr);

        const Spark::ModuleInfo info = mod->GetModuleInfo();
        EXPECT_EQ(info.sdkVersion, SPARK_SDK_VERSION);
        EXPECT_EQ(info.sdkVersion, 17u);
        EXPECT_TRUE(info.name != nullptr && info.name[0] != '\0');
        EXPECT_TRUE(info.version != nullptr && info.version[0] != '\0');

        manager.UnloadAll();
        EXPECT_EQ(manager.GetModuleCount(), std::size_t{0});
        EXPECT_EQ(manager.GetLifecycleEvidence().faults, std::uint64_t{0});
    }
}

TEST(Wave9ShippedGamesPolish_AllElevenModulesNullContextAndUnloadedNoOpSafety)
{
    HostRegistryScope host{};
    const RegistrySnapshot baseline = SampleRegistries(host);
    const float quietNaN = std::numeric_limits<float>::quiet_NaN();

    for (const ShippedModuleSpec& spec : kShippedModules)
    {
        const fs::path modulePath = ResolveModuleBinaryPath(spec.targetName);
        ASSERT_TRUE(fs::is_regular_file(modulePath));

        ModuleManager manager{};
        ManagerScope managerScope{manager};
        ASSERT_TRUE(LoadShippedModule(manager, modulePath));

        const auto loaded = manager.GetModulePathsAndNames();
        ASSERT_EQ(loaded.size(), std::size_t{1});
        Spark::IModule* mod = manager.GetModule(loaded.front().first);
        ASSERT_TRUE(mod != nullptr);

        EXPECT_FALSE(manager.InitializeAll(nullptr));
        EXPECT_FALSE(mod->OnLoad(nullptr));

        // Pre-OnLoad callbacks must all be safe no-ops.
        EXPECT_NO_THROW(mod->OnUpdate(0.016f));
        EXPECT_NO_THROW(mod->OnUpdate(quietNaN));
        EXPECT_NO_THROW(mod->OnFixedUpdate(0.016f));
        EXPECT_NO_THROW(mod->OnRender());
        EXPECT_NO_THROW(mod->OnResize(0, 0));
        EXPECT_NO_THROW(mod->OnResize(-16, -9));
        EXPECT_NO_THROW(mod->OnPause());
        EXPECT_NO_THROW(mod->OnResume());
        EXPECT_NO_THROW(mod->OnUnload());
        EXPECT_NO_THROW(mod->OnUnload());

        manager.UnloadAll();
        const RegistrySnapshot afterModule = SampleRegistries(host);
        EXPECT_EQ(afterModule.consoleCommands, baseline.consoleCommands);
        EXPECT_EQ(afterModule.detectorRules, baseline.detectorRules);
    }
}

// ============================================================================
// 2. Per-Module Dynamic Lifecycle, Extreme-dt, Zero-Resize & Hot-Reload Torture
// ============================================================================

TEST(Wave9ShippedGamesPolish_SparkGame_LifecycleTortureAndReload)
{
    RunTortureSequence(FindSpec("SparkGame"));
}

TEST(Wave9ShippedGamesPolish_SparkGameARPG_LifecycleTortureAndReload)
{
    RunTortureSequence(FindSpec("SparkGameARPG"));
}

TEST(Wave9ShippedGamesPolish_SparkGamePlatformer_LifecycleTortureAndReload)
{
    RunTortureSequence(FindSpec("SparkGamePlatformer"));
}

TEST(Wave9ShippedGamesPolish_SparkGameRTS_LifecycleTortureAndReload)
{
    RunTortureSequence(FindSpec("SparkGameRTS"));
}

TEST(Wave9ShippedGamesPolish_SparkGameRPG_LifecycleTortureAndReload)
{
    RunTortureSequence(FindSpec("SparkGameRPG"));
}

TEST(Wave9ShippedGamesPolish_SparkGameOpenWorld_LifecycleTortureAndReload)
{
    RunTortureSequence(FindSpec("SparkGameOpenWorld"));
}

TEST(Wave9ShippedGamesPolish_SparkGameMMO_LifecycleTortureAndReload)
{
    RunTortureSequence(FindSpec("SparkGameMMO"));
}

TEST(Wave9ShippedGamesPolish_SparkGameMMOFPS_LifecycleTortureAndReload)
{
    RunTortureSequence(FindSpec("SparkGameMMOFPS"));
}

TEST(Wave17MMOFPS_ColdStartCreatesBothSaveLeases)
{
    // The DLL caches its root on first use. Run in a fresh peer with a genuinely absent nested root.
    constexpr char testName[] = "Wave17MMOFPS_ColdStartCreatesBothSaveLeases";
    if (TF120Peer::EnvOrEmpty("SPARK_W17_COLD_SAVE_PEER") != "1")
    {
        ScopedTempDirectory temp("cold");
        const auto root = temp.path / "profile" / "Saves";
        ASSERT_TRUE(temp.path.is_absolute() && fs::is_directory(temp.path));
        ASSERT_FALSE(fs::exists(root));
        auto peer = TF120Peer::SpawnPeer(testName, {"SPARK_W17_COLD_SAVE_PEER=1", "SPARK_TEST_EXPECT_COUNT=1",
                                                    "TF_CONTINENT=cindral_wastes", "TF_SAVE_ROOT=" + PathToUtf8(root)});
        ASSERT_TRUE(peer.has_value());
        std::vector<Spark::Process> peers;
        peers.push_back(std::move(*peer));
        std::vector<std::string> logs(1);
        const auto codes = TF120Peer::WaitPeers(peers, logs, std::chrono::seconds(60));
        ASSERT_EQ(codes.size(), size_t{1});
        if (codes.front() != 0)
        {
            std::cerr << logs.front();
        }
        ASSERT_EQ(codes.front(), 0);
        ASSERT_TRUE(fs::is_regular_file(root / "terrafront_territory.cindral_wastes.json"));
        ASSERT_TRUE(fs::is_regular_file(root / "terrafront_state.cindral_wastes.json"));
        return;
    }

    const auto root = fs::u8path(TF120Peer::EnvOrEmpty("TF_SAVE_ROOT"));
    ASSERT_TRUE(root.is_absolute() && !fs::exists(root));
    const auto& spec = FindSpec("SparkGameMMOFPS");
    ScopedWorkingDirectory cwd{fs::path(SPARK_TEST_SOURCE_DIR)};
    ASSERT_TRUE(cwd.active);
    HostRegistryScope host;
    ModuleTestHost env(spec);
    ModuleManager manager;
    ManagerScope scope{manager, &env};
    ASSERT_TRUE(LoadShippedModule(manager, ResolveModuleBinaryPath(spec.targetName)));
    ASSERT_TRUE(manager.InitializeAll(&env.context));
    ASSERT_TRUE(fs::is_directory(root));

    const auto territory = root / "terrafront_territory.cindral_wastes.json";
    const auto state = root / "terrafront_state.cindral_wastes.json";
    Terrafront::SavePaths::ExclusiveFileLock rival;
    std::string detail;
    for (const auto& path : {territory, state})
    {
        ASSERT_FALSE(Terrafront::WorldSave::AcquireWriterLease(rival, path, detail));
        EXPECT_TRUE(detail == "owned by another authority");
        EXPECT_FALSE(rival.IsLocked());
    }
    ASSERT_TRUE(host.console.ExecuteCommand("tf_save"));
    Spark::Json::Value snapshot;
    ASSERT_TRUE(Terrafront::WorldSave::ReadJson(territory, "cindral_wastes", "Cindral Wastes", false, snapshot,
                                                detail) == Terrafront::WorldSave::ReadStatus::Loaded);
    EXPECT_EQ(snapshot["owners"].Size(), size_t{13});
    ASSERT_TRUE(Terrafront::WorldSave::ReadJson(state, "cindral_wastes", "Cindral Wastes", false, snapshot, detail) ==
                Terrafront::WorldSave::ReadStatus::Loaded);
    EXPECT_TRUE(snapshot["progression"]["players"].IsArray());
    ASSERT_TRUE(manager.ShutdownAll());
    EXPECT_EQ(manager.GetLifecycleEvidence().faults, std::uint64_t{0});
    ASSERT_TRUE(Terrafront::WorldSave::AcquireWriterLease(rival, state, detail));
    EXPECT_TRUE(Terrafront::WorldSave::AcquireWriterLease(rival, state, detail));
    EXPECT_FALSE(Terrafront::WorldSave::AcquireWriterLease(rival, territory, detail));
    EXPECT_TRUE(rival.LockedTarget() == state);
    rival.Unlock();
    ASSERT_TRUE(Terrafront::WorldSave::AcquireWriterLease(rival, territory, detail));
}

TEST(Wave17MMOFPS_SavePathErrorsAreNotAuthorityContention)
{
    ScopedTempDirectory temp("blocked");
    ASSERT_TRUE(fs::is_directory(temp.path));
    const auto parent = temp.path / "Saves";
    std::ofstream(parent) << "existing file";
    ASSERT_TRUE(fs::is_regular_file(parent));
    Terrafront::SavePaths::ExclusiveFileLock lease;
    std::string detail;
    EXPECT_FALSE(Terrafront::WorldSave::AcquireWriterLease(lease, parent / "world.json", detail));
    EXPECT_TRUE(detail.starts_with("cannot create save directory:"));
    EXPECT_FALSE(lease.IsLocked());
    EXPECT_TRUE(fs::is_regular_file(parent));

    const auto path = temp.path / "world.json";
    ASSERT_TRUE(fs::create_directory(temp.path / "world.json.lock"));
    EXPECT_FALSE(Terrafront::WorldSave::AcquireWriterLease(lease, path, detail));
    EXPECT_TRUE(detail.starts_with("cannot acquire writer lease:"));
    EXPECT_FALSE(lease.IsLocked());
    EXPECT_FALSE(fs::exists(path));
}

TEST(Wave9ShippedGamesPolish_MMOFPSRedundantLoadHonorsFailedCheckpoint)
{
    // Terrafront caches its save root on first use. Isolate both that cache and the deliberate I/O failure.
    constexpr char testName[] = "Wave9ShippedGamesPolish_MMOFPSRedundantLoadHonorsFailedCheckpoint";
    constexpr char filename[] = "terrafront_territory.cindral_wastes.json";
    if (TF120Peer::EnvOrEmpty("SPARK_W9_RELOAD_PEER") != "1")
    {
        ScopedTempDirectory saves("reload");
        ASSERT_TRUE(fs::is_directory(saves.path));
        // Seed the qualified save so a legacy file beside the executable cannot be migrated into the test.
        // Region 3 starts with MRA (1) and the peer captures it for AUC (2).
        const auto territory = saves.path / filename;
        std::ofstream seed(territory);
        seed << R"({"version":1,"continentKey":"cindral_wastes","regionCount":13,
                    "owners":[1,2,3,1,1,2,2,3,3,0,0,2,3],
                    "dominion":{"active":false,"faction":0,"remainingSec":0}})";
        seed.close();
        ASSERT_TRUE(seed.good());
        auto peer =
            TF120Peer::SpawnPeer(testName, {"SPARK_W9_RELOAD_PEER=1", "SPARK_TEST_EXPECT_COUNT=1",
                                            "TF_CONTINENT=cindral_wastes", "TF_SAVE_ROOT=" + PathToUtf8(saves.path)});
        ASSERT_TRUE(peer.has_value());
        std::vector<Spark::Process> peers;
        peers.push_back(std::move(*peer));
        std::vector<std::string> logs(1);
        const auto codes = TF120Peer::WaitPeers(peers, logs, std::chrono::seconds(60));
        if (codes.front() != 0)
        {
            std::cerr << logs.front();
        }
        ASSERT_EQ(codes.front(), 0);
        std::ifstream saved(territory);
        std::ostringstream content;
        content << saved.rdbuf();
        Spark::Json::Value snapshot;
        ASSERT_TRUE(Spark::Json::ParseStrict(content.str(), &snapshot));
        ASSERT_EQ(snapshot["owners"].Size(), size_t{13});
        EXPECT_EQ(snapshot["owners"][size_t{3}].AsInt(), 2);
        return;
    }

    const auto& spec = FindSpec("SparkGameMMOFPS");
    ScopedWorkingDirectory cwd{fs::path(SPARK_TEST_SOURCE_DIR)};
    ASSERT_TRUE(cwd.active);
    HostRegistryScope host;
    ModuleTestHost env(spec);
    ModuleManager manager;
    ManagerScope scope{manager, &env};
    ASSERT_TRUE(LoadShippedModule(manager, ResolveModuleBinaryPath(spec.targetName)));
    const auto loaded = manager.GetModulePathsAndNames();
    ASSERT_EQ(loaded.size(), size_t{1});
    auto* mod = manager.GetModule(loaded.front().first);
    ASSERT_TRUE(mod != nullptr);
    ASSERT_TRUE(mod->OnLoad(&env.context));

    const auto root = fs::u8path(TF120Peer::EnvOrEmpty("TF_SAVE_ROOT"));
    ASSERT_TRUE(root.is_absolute());
    const auto territory = root / filename;
    auto staging = territory;
    staging += ".tmp";
    // A directory at the staging path refuses writes even under elevated privileges.
    ASSERT_TRUE(fs::create_directory(staging));
    ASSERT_TRUE(host.console.ExecuteCommand("tf_capture 3 auc"));
    EXPECT_FALSE(mod->CanUnload());
    EXPECT_FALSE(mod->OnLoad(&env.context));
    EXPECT_TRUE(host.console.HasCommand(spec.probeCommand));
    EXPECT_FALSE(mod->CanUnload());

    ASSERT_TRUE(fs::remove(staging));
    ASSERT_TRUE(mod->OnLoad(&env.context));
    EXPECT_TRUE(fs::is_regular_file(territory));
    EXPECT_TRUE(host.console.ExecuteCommand(spec.probeCommand));
    EXPECT_TRUE(mod->CanUnload());
    mod->OnUnload();
    EXPECT_FALSE(host.console.HasCommand(spec.probeCommand));
    env.PrepareForImageUnload(false);
    scope.hostEnv = nullptr;
    manager.UnloadAll();
}

TEST(Wave9ShippedGamesPolish_SparkGameRacing_LifecycleTortureAndReload)
{
    RunTortureSequence(FindSpec("SparkGameRacing"));
}
#endif

#if defined(SPARK_TEST_HAS_IMGUI) && defined(SPARK_TEST_HAS_PHYSICS)
TEST(Wave9ShippedGamesPolish_RacingSubsystemsInProcess)
{
    // Exercise the full live Jolt Racing vehicle/track/camera/AI/HUD/engine-systems
    // stack in-process across extreme dt, non-finite dt, and reload cycles.
    RacingPhysicsTestWorld physWorld{};
    ASSERT_TRUE(physWorld.ready);

    World ecsWorld{};
    physWorld.context->SetWorld(&ecsWorld);
    const float quietNaN = std::numeric_limits<float>::quiet_NaN();
    const float posInf = std::numeric_limits<float>::infinity();

    for (int cycle = 0; cycle < 2; ++cycle)
    {
        Racing::RacingTrackSystem track{};
        Racing::RacingVehicleSystem vehicles{};
        Racing::RacingRaceManager race{};
        Racing::RacingAIDriver ai{};
        Racing::RacingCameraSystem camera{};
        Racing::RacingHUDSystem hud{};
        Racing::RacingEngineSystems engineSystems{};

        ASSERT_TRUE(track.Initialize(physWorld.Context()));
        ASSERT_TRUE(vehicles.Initialize(physWorld.Context()));
        ASSERT_TRUE(race.Initialize(physWorld.Context()));
        ASSERT_TRUE(ai.Initialize(physWorld.Context()));
        ASSERT_TRUE(camera.Initialize(physWorld.Context()));
        ASSERT_TRUE(hud.Initialize(physWorld.Context()));
        ASSERT_TRUE(engineSystems.Initialize(physWorld.Context(), &vehicles, &track, &race, &ai, &camera));

        Racing::RaceSimulation sim{vehicles, track, race, ai};
        ASSERT_TRUE(Racing::SetupRaceRoster(sim, physWorld.Context()));

        const Racing::PlayerDriveInput neutralInput{};
        Racing::StepRaceFrame(sim, &neutralInput, 0.0f);
        vehicles.Update(0.0f);
        vehicles.Update(-0.05f);
        vehicles.Update(quietNaN);
        vehicles.Update(posInf);
        vehicles.Update(0.25f);
        vehicles.FixedUpdate(0.0f);
        vehicles.FixedUpdate(-0.05f);
        vehicles.FixedUpdate(quietNaN);
        vehicles.FixedUpdate(1.0f / 60.0f);
        camera.Update(0.0f);
        camera.Update(-0.05f);
        camera.Update(quietNaN);
        camera.Update(5.0f);
        camera.Update(1.0f / 60.0f);
        ExpectAllTransformsFinite(ecsWorld);

        engineSystems.Shutdown();
        hud.Shutdown();
        camera.Shutdown();
        ai.Shutdown();
        race.Shutdown();
        vehicles.Shutdown();
        track.Shutdown();
    }
    physWorld.context->SetWorld(nullptr);
}
#endif

#if defined(SPARK_TEST_HAS_GAME_MODULES)
TEST(Wave9ShippedGamesPolish_SparkGameFPS_HeadlessLifecycleTortureAndReload)
{
    RunTortureSequence(FindSpec("SparkGameFPS"));
}

TEST(Wave9ShippedGamesPolish_SparkGameVisualScript_LifecycleTortureAndReload)
{
    RunTortureSequence(FindSpec("SparkGameVisualScript"));
}

// ============================================================================
// 3. Post-OnUnload Callback No-Op Safety Across All 11 Shipped Modules
// ============================================================================

TEST(Wave9ShippedGamesPolish_AllElevenModulesPostUnloadCallbackNoOpSafety)
{
    HostRegistryScope host{};
    const RegistrySnapshot baseline = SampleRegistries(host);
    const float quietNaN = std::numeric_limits<float>::quiet_NaN();

    for (const ShippedModuleSpec& spec : kShippedModules)
    {
        const fs::path modulePath = ResolveModuleBinaryPath(spec.targetName);
        ASSERT_TRUE(fs::is_regular_file(modulePath));

        ScopedTempDirectory tempDir(std::string(spec.targetName) + "_post");
        ScopedWorkingDirectory cwd(spec.useTempWorkingDir ? tempDir.path : fs::path(SPARK_TEST_SOURCE_DIR));
        ModuleTestHost env(spec);
        const RegistrySnapshot moduleBaseline = SampleRegistries(host);

        ModuleManager manager{};
        ManagerScope managerScope{manager, &env};
        ASSERT_TRUE(LoadShippedModule(manager, modulePath));

        const auto loaded = manager.GetModulePathsAndNames();
        ASSERT_EQ(loaded.size(), std::size_t{1});
        Spark::IModule* mod = manager.GetModule(loaded.front().first);
        ASSERT_TRUE(mod != nullptr);

        if (env.CanLoadModule(spec))
        {
            ASSERT_TRUE(mod->OnLoad(&env.context));
            EXPECT_NO_THROW(mod->OnUpdate(0.016f));
            EXPECT_NO_THROW(mod->OnUnload());
        }

        // Every callback after OnUnload must remain a safe no-op.
        EXPECT_NO_THROW(mod->OnUpdate(0.016f));
        EXPECT_NO_THROW(mod->OnUpdate(quietNaN));
        EXPECT_NO_THROW(mod->OnFixedUpdate(0.016f));
        EXPECT_NO_THROW(mod->OnRender());
        EXPECT_NO_THROW(mod->OnResize(0, 0));
        EXPECT_NO_THROW(mod->OnResize(1920, 1080));
        EXPECT_NO_THROW(mod->OnPause());
        EXPECT_NO_THROW(mod->OnResume());
        EXPECT_NO_THROW(mod->OnUnload());

        env.PrepareForImageUnload(false);
        managerScope.hostEnv = nullptr;
        manager.UnloadAll();
        const RegistrySnapshot after = SampleRegistries(host);
        EXPECT_EQ(after.consoleCommands, moduleBaseline.consoleCommands);
        EXPECT_EQ(after.detectorRules, moduleBaseline.detectorRules);
    }
}

// ============================================================================
// 4. World Swap / Destruction Resilience Across Reload Cycles
// ============================================================================

TEST(Wave9ShippedGamesPolish_WorldSwapBetweenReloadCycles_SparkGameAndARPG)
{
    RunWorldSwapReloadCheck(FindSpec("SparkGame"));
    RunWorldSwapReloadCheck(FindSpec("SparkGameARPG"));
}

TEST(Wave9ShippedGamesPolish_WorldSwapBetweenReloadCycles_RPGAndRTS)
{
    RunWorldSwapReloadCheck(FindSpec("SparkGameRPG"));
    RunWorldSwapReloadCheck(FindSpec("SparkGameRTS"));
}

TEST(Wave9ShippedGamesPolish_WorldSwapBetweenReloadCycles_OpenWorldAndPlatformer)
{
    RunWorldSwapReloadCheck(FindSpec("SparkGameOpenWorld"));
    RunWorldSwapReloadCheck(FindSpec("SparkGamePlatformer"));
}

TEST(Wave9ShippedGamesPolish_WorldSwapBetweenReloadCycles_MMOAndMMOFPS)
{
    RunWorldSwapReloadCheck(FindSpec("SparkGameMMO"));
    RunWorldSwapReloadCheck(FindSpec("SparkGameMMOFPS"));
}

TEST(Wave9ShippedGamesPolish_WorldSwapBetweenReloadCycles_RacingFPSAndVisualScript)
{
    RunWorldSwapReloadCheck(FindSpec("SparkGameRacing"));
    RunWorldSwapReloadCheck(FindSpec("SparkGameFPS"));
    RunWorldSwapReloadCheck(FindSpec("SparkGameVisualScript"));
}

// ============================================================================
// 5. Pause-Across-Unload Reset Hygiene & Extreme dt/Inf/NaN Stability
// ============================================================================

TEST(Wave9ShippedGamesPolish_PauseResumeAndExtremeDtClampingStability)
{
    const std::array<const char*, 8> targets = {
        "SparkGame",    "SparkGameARPG",      "SparkGamePlatformer", "SparkGameRTS",
        "SparkGameRPG", "SparkGameOpenWorld", "SparkGameMMO",        "SparkGameMMOFPS",
    };

    HostRegistryScope host{};
    const RegistrySnapshot baseline = SampleRegistries(host);
    const float quietNaN = std::numeric_limits<float>::quiet_NaN();
    const float posInf = std::numeric_limits<float>::infinity();
    const float negInf = -std::numeric_limits<float>::infinity();

    for (const char* targetName : targets)
    {
        const ShippedModuleSpec& spec = FindSpec(targetName);
        const fs::path modulePath = ResolveModuleBinaryPath(spec.targetName);
        ASSERT_TRUE(fs::is_regular_file(modulePath));

        ScopedTempDirectory tempDir(std::string(spec.targetName) + "_pause");
        ScopedWorkingDirectory cwd(spec.useTempWorkingDir ? tempDir.path : fs::path(SPARK_TEST_SOURCE_DIR));
        ModuleTestHost env(spec);

        ModuleManager manager{};
        ManagerScope managerScope{manager, &env};
        ASSERT_TRUE(LoadShippedModule(manager, modulePath));

        const auto loaded = manager.GetModulePathsAndNames();
        ASSERT_EQ(loaded.size(), std::size_t{1});
        Spark::IModule* mod = manager.GetModule(loaded.front().first);
        ASSERT_TRUE(mod != nullptr);

        ASSERT_TRUE(mod->OnLoad(&env.context));
        mod->OnPause();
        EXPECT_NO_THROW(mod->OnUpdate(0.016f));
        EXPECT_NO_THROW(mod->OnFixedUpdate(0.016f));
        // Unload while paused; reload must reset pause flag cleanly.
        EXPECT_NO_THROW(mod->OnUnload());

        ASSERT_TRUE(mod->OnLoad(&env.context));
        EXPECT_NO_THROW(mod->OnUpdate(quietNaN));
        EXPECT_NO_THROW(mod->OnUpdate(posInf));
        EXPECT_NO_THROW(mod->OnUpdate(negInf));
        EXPECT_NO_THROW(mod->OnUpdate(-1.0f));
        EXPECT_NO_THROW(mod->OnUpdate(100.0f));
        EXPECT_NO_THROW(mod->OnFixedUpdate(quietNaN));
        EXPECT_NO_THROW(mod->OnFixedUpdate(posInf));
        EXPECT_NO_THROW(mod->OnFixedUpdate(100.0f));
        EXPECT_NO_THROW(mod->OnUpdate(0.016f));
        EXPECT_NO_THROW(mod->OnFixedUpdate(0.016f));
        ExpectAllTransformsFinite(*env.world);

        EXPECT_NO_THROW(mod->OnUnload());
        env.PrepareForImageUnload(false);
        managerScope.hostEnv = nullptr;
        manager.UnloadAll();

        const RegistrySnapshot after = SampleRegistries(host);
        EXPECT_EQ(after.consoleCommands, baseline.consoleCommands);
        EXPECT_EQ(after.detectorRules, baseline.detectorRules);
    }
}

// ============================================================================
// 6. Multi-Cycle Repeated Reload Zero Registry Drift Verification
// ============================================================================

TEST(Wave9ShippedGamesPolish_MultiCycleHotReloadRegistryZeroDrift)
{
    HostRegistryScope host{};
    const RegistrySnapshot baseline = SampleRegistries(host);

    for (const ShippedModuleSpec& spec : kShippedModules)
    {
        const fs::path modulePath = ResolveModuleBinaryPath(spec.targetName);
        ASSERT_TRUE(fs::is_regular_file(modulePath));

        ScopedTempDirectory tempDir(std::string(spec.targetName) + "_multi");
        ScopedWorkingDirectory cwd(spec.useTempWorkingDir ? tempDir.path : fs::path(SPARK_TEST_SOURCE_DIR));
        ModuleTestHost env(spec);
        const RegistrySnapshot moduleBaseline = SampleRegistries(host);
        if (!env.CanLoadModule(spec))
        {
            continue;
        }

        for (int cycle = 0; cycle < 3; ++cycle)
        {
            ModuleManager manager{};
            ManagerScope managerScope{manager, &env};
            ASSERT_TRUE(LoadShippedModule(manager, modulePath));
            ASSERT_TRUE(manager.InitializeAll(&env.context));

            manager.UpdateAll(0.016f);
            manager.FixedUpdateAll(0.016f);
            manager.ResizeAll(0, 0);
            manager.ResizeAll(1920, 1080);

            ASSERT_TRUE(host.console.HasCommand(spec.probeCommand));
            EXPECT_TRUE(host.console.ExecuteCommand(spec.probeCommand));
            ExpectAllTransformsFinite(*env.world);

            ASSERT_TRUE(manager.ShutdownAll());
            EXPECT_EQ(manager.GetLifecycleEvidence().faults, std::uint64_t{0});
            env.PrepareForImageUnload(/*recreateWorld=*/cycle + 1 < 3);
            managerScope.hostEnv = nullptr;
            manager.UnloadAll();

            const RegistrySnapshot afterCycle = SampleRegistries(host);
            EXPECT_FALSE(host.console.HasCommand(spec.probeCommand));
            EXPECT_EQ(afterCycle.consoleCommands, moduleBaseline.consoleCommands);
            EXPECT_EQ(afterCycle.detectorRules, moduleBaseline.detectorRules);
        }
    }
}
#endif
