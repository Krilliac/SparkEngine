/**
 * @file TestWave2SdkAndPackager.cpp
 * @brief Wave-2 regression suite for Public SDK closure (P0-1), GamePackager overhaul
 *        (P0-2 / S2-MED-05), GameModuleLoader hardening (S4-CRIT-02), and FPS patrol bounds (S5-MED-09).
 */

#include "TestFramework.h"

#include "Core/GameModuleLoader.h"
#include "Core/SparkPak.h"
#include "Engine/Build/GamePackager.h"
#include <Spark/SparkSDK.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <sstream>
#include <string>
#include <system_error>
#include <vector>

namespace
{
    namespace fs = std::filesystem;

    class ScopedTempDir
    {
      public:
        explicit ScopedTempDir(const std::string& tag)
        {
            const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
            m_root = fs::temp_directory_path() / ("spark_w2_sdk_pkg_" + tag + "_" + std::to_string(stamp));
            std::error_code ec;
            fs::remove_all(m_root, ec);
            fs::create_directories(m_root, ec);
        }

        ~ScopedTempDir()
        {
            std::error_code ec;
            fs::remove_all(m_root, ec);
        }

        ScopedTempDir(const ScopedTempDir&) = delete;
        ScopedTempDir& operator=(const ScopedTempDir&) = delete;

        const fs::path& Path() const { return m_root; }

      private:
        fs::path m_root;
    };

    class ScopedCurrentPath
    {
      public:
        explicit ScopedCurrentPath(const fs::path& next) : m_previous(fs::current_path()) { fs::current_path(next); }

        ~ScopedCurrentPath()
        {
            std::error_code ec;
            fs::current_path(m_previous, ec);
        }

        ScopedCurrentPath(const ScopedCurrentPath&) = delete;
        ScopedCurrentPath& operator=(const ScopedCurrentPath&) = delete;

      private:
        fs::path m_previous;
    };

    class ScopedEnvVar
    {
      public:
        ScopedEnvVar(std::string name, const char* value) : m_name(std::move(name))
        {
            m_previous = Read(m_name.c_str());
            Set(m_name.c_str(), value);
        }

        ~ScopedEnvVar()
        {
            if (m_previous)
                Set(m_name.c_str(), m_previous->c_str());
            else
                Unset(m_name.c_str());
        }

        ScopedEnvVar(const ScopedEnvVar&) = delete;
        ScopedEnvVar& operator=(const ScopedEnvVar&) = delete;

      private:
        static std::optional<std::string> Read(const char* name)
        {
#ifdef _WIN32
            char* buf = nullptr;
            size_t len = 0;
            if (_dupenv_s(&buf, &len, name) != 0 || !buf)
                return std::nullopt;
            std::string out(buf);
            std::free(buf);
            return out;
#else
            const char* raw = std::getenv(name);
            return raw ? std::optional<std::string>(raw) : std::nullopt;
#endif
        }

        static void Set(const char* name, const char* value)
        {
#ifdef _WIN32
            _putenv_s(name, value ? value : "");
#else
            if (value)
                setenv(name, value, 1);
            else
                unsetenv(name);
#endif
        }

        static void Unset(const char* name)
        {
#ifdef _WIN32
            _putenv_s(name, "");
#else
            unsetenv(name);
#endif
        }

        std::string m_name;
        std::optional<std::string> m_previous;
    };

    void WriteFile(const fs::path& path, const std::string& content)
    {
        std::error_code ec;
        fs::create_directories(path.parent_path(), ec);
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out.write(content.data(), static_cast<std::streamsize>(content.size()));
    }

    std::string ReadBytes(const fs::path& path)
    {
        std::ifstream in(path, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }

    struct CountingModuleState
    {
        int shutdownCalls = 0;
        int destroyCalls = 0;
        std::vector<std::string> events;
    };

    class CountingGameModule final : public IGameModule
    {
      public:
        explicit CountingGameModule(CountingModuleState& state) : m_state(state) {}

        const char* GetGameName() const override { return "Wave2CountingModule"; }
        const char* GetGameVersion() const override { return "1.0.0"; }
        bool Initialize(GraphicsEngine*, InputManager*) override { return true; }
        void Shutdown() override
        {
            ++m_state.shutdownCalls;
            m_state.events.emplace_back("Shutdown");
        }
        void Update(float) override {}

        CountingModuleState& State() { return m_state; }

      private:
        CountingModuleState& m_state;
    };

    void DestroyCountingModule(IGameModule* mod)
    {
        auto* counting = static_cast<CountingGameModule*>(mod);
        if (counting)
        {
            ++counting->State().destroyCalls;
            counting->State().events.emplace_back("Destroy");
            delete counting;
        }
    }
} // namespace

// =============================================================================
// P0-2 / S2-MED-05: GamePackager overhaul
// =============================================================================

TEST(Wave2SdkPackager_BuildBinReleaseDiscoveryAndSidecarStaging)
{
    ScopedTempDir tmp("build_bin_release");

    // Canonical build/bin/Release must take precedence over legacy build/Release.
    WriteFile(tmp.Path() / "build" / "bin" / "Release" / "SparkEngine.exe", "engine_exe");
    WriteFile(tmp.Path() / "build" / "bin" / "Release" / "SparkRuntime.dll", "runtime_dll");
    WriteFile(tmp.Path() / "build" / "bin" / "Release" / "SparkGameFPS.dll", "fps_module_dll");
    WriteFile(tmp.Path() / "build" / "bin" / "Release" / "SparkGameFPS.dll.sparkabi", "format=1\nsdk_version=12\n");
    WriteFile(tmp.Path() / "build" / "bin" / "Release" / "SparkEditor.dll", "editor_dll");
    WriteFile(tmp.Path() / "build" / "bin" / "Release" / "SparkEditor.dll.sparkabi", "format=1\n");

    // Legacy decoy must NOT be selected when build/bin/Release has binaries.
    WriteFile(tmp.Path() / "build" / "Release" / "LegacyDecoy.dll", "decoy_dll");

    // Assets including an Editor-only file that must be excluded when includeEditor = false.
    const std::string modelData(2048, 'M');
    WriteFile(tmp.Path() / "Assets" / "Models" / "crate.obj", modelData);
    WriteFile(tmp.Path() / "Assets" / "Editor" / "gizmo.png", "editor_only");

    ScopedCurrentPath cwd(tmp.Path());

    auto& packager = Spark::Build::GamePackager::GetInstance();
    packager.Initialize();

    Spark::Build::LegacyPackageConfig config;
    config.projectName = "Wave2FPS";
    config.outputDirectory = "Dist";
    config.platform = Spark::Build::PackagePlatform::WindowsX64;
    config.debugBuild = false;
    config.includeEditor = false;
    config.compressAssets = true;

    const auto result = packager.PackageLegacy(config);
    packager.Shutdown();

    ASSERT_TRUE(result.success);
    ASSERT_FALSE(result.outputPath.empty());
    const fs::path outRoot(result.outputPath);

    EXPECT_TRUE(fs::is_regular_file(outRoot / "Bin" / "SparkEngine.exe"));
    EXPECT_TRUE(fs::is_regular_file(outRoot / "Bin" / "SparkRuntime.dll"));
    EXPECT_TRUE(fs::is_regular_file(outRoot / "Bin" / "SparkGameFPS.dll"));
    EXPECT_TRUE(fs::is_regular_file(outRoot / "Bin" / "SparkGameFPS.dll.sparkabi"));
    EXPECT_FALSE(fs::exists(outRoot / "Bin" / "LegacyDecoy.dll"));
    EXPECT_FALSE(fs::exists(outRoot / "Bin" / "SparkEditor.dll"));
    EXPECT_FALSE(fs::exists(outRoot / "Bin" / "SparkEditor.dll.sparkabi"));
    EXPECT_TRUE(fs::is_regular_file(outRoot / "Assets" / "Models" / "crate.obj"));
    EXPECT_FALSE(fs::exists(outRoot / "Assets" / "Editor" / "gizmo.png"));
    EXPECT_EQ(result.assetCount, static_cast<uint32_t>(1));
    EXPECT_EQ(result.dllCount, static_cast<uint32_t>(3)); // SparkEngine.exe + SparkRuntime.dll + SparkGameFPS.dll

    // Real compressAssets output: verify sibling .assets.spk is readable by SparkPakReader.
    fs::path pakPath = outRoot;
    pakPath += ".assets.spk";
    ASSERT_TRUE(fs::is_regular_file(pakPath));
    Spark::SparkPakReader reader;
    ASSERT_TRUE(reader.Open(pakPath.string()));
    EXPECT_EQ(reader.GetEntryCount(), static_cast<uint32_t>(1));
    EXPECT_TRUE(reader.Exists("Models/crate.obj"));
    EXPECT_EQ(reader.ReadTextFile("Models/crate.obj"), modelData);
    reader.Close();
}

TEST(Wave2SdkPackager_FailClosedWhenBinariesMissing)
{
    ScopedTempDir tmp("fail_closed_missing_bins");
    fs::create_directories(tmp.Path() / "build" / "bin" / "Release");
    WriteFile(tmp.Path() / "Assets" / "level.txt", "level_data");

    ScopedCurrentPath cwd(tmp.Path());

    auto& packager = Spark::Build::GamePackager::GetInstance();
    packager.Initialize();

    // 1. PackageLegacy must fail closed instead of succeeding with 0 binaries.
    Spark::Build::LegacyPackageConfig legacyCfg;
    legacyCfg.projectName = "EmptyBins";
    legacyCfg.outputDirectory = "Dist";
    legacyCfg.platform = Spark::Build::PackagePlatform::WindowsX64;

    const auto legacyRes = packager.PackageLegacy(legacyCfg);
    EXPECT_FALSE(legacyRes.success);
    EXPECT_TRUE(legacyRes.outputPath.empty());
    EXPECT_EQ(legacyRes.dllCount, static_cast<uint32_t>(0));
    EXPECT_FALSE(legacyRes.errors.empty());

    // 2. Package() with a non-empty moduleDirectory containing zero modules fails closed.
    const fs::path exePath = tmp.Path() / "host" / "SparkEngine.exe";
    const fs::path emptyModDir = tmp.Path() / "empty_mods";
    WriteFile(exePath, "exe");
    fs::create_directories(emptyModDir);

    Spark::Build::PackageConfig pkgCfg;
    pkgCfg.projectName = "MissingMods";
    pkgCfg.executablePath = exePath.string();
    pkgCfg.moduleDirectory = emptyModDir.string();
    pkgCfg.outputDirectory = (tmp.Path() / "out").string();
    pkgCfg.assetDirectory.clear();
    pkgCfg.dataDirectory.clear();

    const auto missingModRes = packager.Package(pkgCfg);
    EXPECT_FALSE(missingModRes.success);
    EXPECT_FALSE(missingModRes.errorMessage.empty());

    // 3. Package() requesting a specific missing requiredModule fails closed naming it.
    WriteFile(emptyModDir / "OtherModule.dll", "other");
    pkgCfg.requiredModules = {"SparkGameFPS"};
    const auto missingReqRes = packager.Package(pkgCfg);
    EXPECT_FALSE(missingReqRes.success);
    EXPECT_TRUE(missingReqRes.errorMessage.find("SparkGameFPS") != std::string::npos);

    packager.Shutdown();
}

TEST(Wave2SdkPackager_PackageStagesRuntimeSidecarConsoleAndZip)
{
    ScopedTempDir tmp("package_runtime_zip");
    const fs::path exeDir = tmp.Path() / "bin";
    const fs::path modDir = tmp.Path() / "mods";
    const fs::path assetsDir = tmp.Path() / "assets";

    WriteFile(exeDir / "SparkEngine.exe", "engine_binary");
    WriteFile(exeDir / "SparkRuntime.dll", "runtime_binary");
    WriteFile(exeDir / "SparkConsole.exe", "console_binary");

    WriteFile(modDir / "SparkGameFPS.dll", "fps_binary");
    WriteFile(modDir / "SparkGameFPS.dll.sparkabi", "format=1\n");
    WriteFile(modDir / "SparkEditor.dll", "editor_binary");
    WriteFile(modDir / "SparkEditor.dll.sparkabi", "format=1\n");

    const std::string compressible(8192, 'A');
    WriteFile(assetsDir / "zeta.txt", compressible);
    WriteFile(assetsDir / "alpha.txt", compressible);
    WriteFile(assetsDir / "Editor" / "internal.txt", "editor_only");

    auto& packager = Spark::Build::GamePackager::GetInstance();
    packager.Initialize();

    Spark::Build::PackageConfig cfg;
    cfg.projectName = "ZipGame";
    cfg.executablePath = (exeDir / "SparkEngine.exe").string();
    cfg.moduleDirectory = modDir.string();
    cfg.assetDirectory = assetsDir.string();
    cfg.dataDirectory.clear();
    cfg.outputDirectory = (tmp.Path() / "out_with_console").string();
    cfg.platform = Spark::Build::PackagePlatform::WindowsX64;
    cfg.includeEditor = false;
    cfg.includeDevConsole = true;
    cfg.createZip = true;
    cfg.compressionLevel = 6;

    const auto res = packager.Package(cfg);
    ASSERT_TRUE(res.success);

    const fs::path outDir(res.outputPath);
    EXPECT_TRUE(fs::is_regular_file(outDir / "SparkEngine.exe"));
#ifndef _WIN32
    {
        std::error_code permEc;
        const auto perms = fs::status(outDir / "SparkEngine.exe", permEc).permissions();
        EXPECT_FALSE(permEc);
        EXPECT_TRUE((perms & fs::perms::owner_exec) != fs::perms::none);
        EXPECT_TRUE((perms & fs::perms::group_exec) != fs::perms::none);
        EXPECT_TRUE((perms & fs::perms::others_exec) != fs::perms::none);
    }
#endif
    EXPECT_TRUE(fs::is_regular_file(outDir / "SparkRuntime.dll"));
    EXPECT_TRUE(fs::is_regular_file(outDir / "SparkConsole.exe"));
    EXPECT_TRUE(fs::is_regular_file(outDir / "Modules" / "SparkGameFPS.dll"));
    EXPECT_TRUE(fs::is_regular_file(outDir / "Modules" / "SparkGameFPS.dll.sparkabi"));
    EXPECT_FALSE(fs::exists(outDir / "Modules" / "SparkEditor.dll"));
    EXPECT_FALSE(fs::exists(outDir / "Modules" / "SparkEditor.dll.sparkabi"));
    EXPECT_TRUE(fs::is_regular_file(outDir / "Assets" / "alpha.txt"));
    EXPECT_TRUE(fs::is_regular_file(outDir / "Assets" / "zeta.txt"));
    EXPECT_FALSE(fs::exists(outDir / "Assets" / "Editor" / "internal.txt"));

    // Verify real PKZIP archive created and actually compressed the repetitive payload.
    fs::path zipPath = outDir;
    zipPath += ".zip";
    ASSERT_TRUE(fs::is_regular_file(zipPath));
    const std::string zipBytes = ReadBytes(zipPath);
    ASSERT_TRUE(zipBytes.size() >= static_cast<size_t>(22));
    EXPECT_EQ(static_cast<unsigned char>(zipBytes[0]), static_cast<unsigned char>('P'));
    EXPECT_EQ(static_cast<unsigned char>(zipBytes[1]), static_cast<unsigned char>('K'));
    EXPECT_EQ(static_cast<unsigned char>(zipBytes[2]), static_cast<unsigned char>(0x03));
    EXPECT_EQ(static_cast<unsigned char>(zipBytes[3]), static_cast<unsigned char>(0x04));
    EXPECT_LT(zipBytes.size(), compressible.size()); // 16 KiB of 'A's compresses to well under 8 KiB

    // Re-run with includeDevConsole = false and verify SparkConsole.exe is omitted.
    cfg.includeDevConsole = false;
    cfg.createZip = false;
    cfg.outputDirectory = (tmp.Path() / "out_no_console").string();
    const auto resNoConsole = packager.Package(cfg);
    ASSERT_TRUE(resNoConsole.success);
    EXPECT_FALSE(fs::exists(fs::path(resNoConsole.outputPath) / "SparkConsole.exe"));

    packager.Shutdown();
}

TEST(Wave2SdkPackager_DeterministicSortedManifestAndSourceDateEpoch)
{
    ScopedTempDir tmp("deterministic_manifest");
    const fs::path exePath = tmp.Path() / "bin" / "SparkEngine.exe";
    const fs::path assetsDir = tmp.Path() / "assets";
    WriteFile(exePath, "exe_bytes");
    WriteFile(assetsDir / "z_last.txt", "zzz");
    WriteFile(assetsDir / "a_first.txt", "aaa");
    WriteFile(assetsDir / "sub" / "m_mid.txt", "mmm");

    ScopedEnvVar epochGuard("SOURCE_DATE_EPOCH", "1700000000");

    auto& packager = Spark::Build::GamePackager::GetInstance();
    packager.Initialize();

    Spark::Build::PackageConfig cfg;
    cfg.projectName = "DetGame";
    cfg.executablePath = exePath.string();
    cfg.assetDirectory = assetsDir.string();
    cfg.moduleDirectory.clear();
    cfg.dataDirectory.clear();

    cfg.outputDirectory = (tmp.Path() / "run1").string();
    const auto res1 = packager.Package(cfg);
    ASSERT_TRUE(res1.success);

    cfg.outputDirectory = (tmp.Path() / "run2").string();
    const auto res2 = packager.Package(cfg);
    ASSERT_TRUE(res2.success);
    packager.Shutdown();

    const std::string manifest1 = ReadBytes(fs::path(res1.outputPath) / "manifest.txt");
    const std::string manifest2 = ReadBytes(fs::path(res2.outputPath) / "manifest.txt");

    ASSERT_FALSE(manifest1.empty());
    EXPECT_EQ(manifest1, manifest2);
    EXPECT_TRUE(manifest1.find("# Timestamp: 1700000000\n") != std::string::npos);

    const size_t posA = manifest1.find("Assets/a_first.txt ");
    const size_t posM = manifest1.find("Assets/sub/m_mid.txt ");
    const size_t posZ = manifest1.find("Assets/z_last.txt ");
    ASSERT_NE(posA, std::string::npos);
    ASSERT_NE(posM, std::string::npos);
    ASSERT_NE(posZ, std::string::npos);
    EXPECT_LT(posA, posM);
    EXPECT_LT(posM, posZ);
}

// =============================================================================
// S4-CRIT-02: GameModuleLoader path hardening & lifecycle safety
// =============================================================================

TEST(Wave2SdkPackager_ModuleLoaderRejectsTraversalUncBareAndEscapingPaths)
{
    ScopedTempDir tmp("module_loader_security");
    const fs::path allowedDir = tmp.Path() / "allowed";
    const fs::path outsideDir = tmp.Path() / "outside";
    const fs::path insideDummy = allowedDir / "DummyMod.dll";
    const fs::path outsideDummy = outsideDir / "OutsideMod.dll";
    WriteFile(insideDummy, "not_a_real_pe");
    WriteFile(outsideDummy, "not_a_real_pe");

    GameModuleLoader loader;
    loader.SetAllowedDirectory(allowedDir);

    // Reject empty, traversal, UNC, device, and bare search-order filenames.
    EXPECT_FALSE(loader.Load(""));
    EXPECT_FALSE(loader.Load("../outside/OutsideMod.dll"));
    EXPECT_FALSE(loader.Load((allowedDir / ".." / "outside" / "OutsideMod.dll").string()));
    EXPECT_FALSE(loader.Load("\\\\evil-server\\share\\mod.dll"));
    EXPECT_FALSE(loader.Load("//evil-server/share/mod.dll"));
    EXPECT_FALSE(loader.Load("\\\\?\\UNC\\evil-server\\share\\mod.dll"));
    EXPECT_FALSE(loader.Load("\\\\.\\pipe\\mod.dll"));
    EXPECT_FALSE(loader.Load("SparkGameFPS.dll"));

    // Reject a valid file residing outside the configured allowed directory.
    EXPECT_FALSE(loader.Load(outsideDummy.string()));
    EXPECT_TRUE(loader.GetLastError().find("escapes allowed module directory") != std::string::npos);

    // Reject a file inside allowedDir when .sparkabi sidecar is missing (fail-closed before OS load).
    EXPECT_FALSE(loader.Load(insideDummy.string()));
    EXPECT_TRUE(loader.GetLastError().find("ABI sidecar") != std::string::npos);

    // Reject a file inside allowedDir when .sparkabi sidecar is corrupt/mismatched.
    WriteFile(fs::path(insideDummy.string() + ".sparkabi"), "format=1\nbinary_sha256=deadbeef\n");
    EXPECT_FALSE(loader.Load(insideDummy.string()));
    EXPECT_TRUE(loader.GetLastError().find("ABI sidecar") != std::string::npos);
    EXPECT_FALSE(loader.IsLoaded());
}

TEST(Wave2SdkPackager_ModuleLoaderUnloadAndReloadShutdownExactlyOnce)
{
    // 1. Unload() calls Shutdown() once and strictly before DestroyGameModule.
    {
        CountingModuleState state;
        GameModuleLoader loader;
        ASSERT_TRUE(
            loader.AttachInProcessModule(new CountingGameModule(state), &DestroyCountingModule, "./FakeModule.dll"));
        EXPECT_TRUE(loader.IsLoaded());

        loader.Unload();
        EXPECT_FALSE(loader.IsLoaded());
        EXPECT_EQ(state.shutdownCalls, 1);
        EXPECT_EQ(state.destroyCalls, 1);
        ASSERT_EQ(state.events.size(), static_cast<size_t>(2));
        EXPECT_EQ(state.events[0], std::string("Shutdown"));
        EXPECT_EQ(state.events[1], std::string("Destroy"));

        // Second Unload() is a safe no-op.
        loader.Unload();
        EXPECT_EQ(state.shutdownCalls, 1);
        EXPECT_EQ(state.destroyCalls, 1);
    }

    // 2. Reload() calls Shutdown() exactly once (never double-shuts down across Reload -> Unload).
    {
        CountingModuleState state;
        GameModuleLoader loader;
        ASSERT_TRUE(loader.AttachInProcessModule(new CountingGameModule(state), &DestroyCountingModule,
                                                 "\\\\blocked-unc\\share\\mod.dll"));
        EXPECT_FALSE(loader.Reload()); // Reload tears down existing module then rejects UNC path
        EXPECT_EQ(state.shutdownCalls, 1);
        EXPECT_EQ(state.destroyCalls, 1);
        ASSERT_EQ(state.events.size(), static_cast<size_t>(2));
        EXPECT_EQ(state.events[0], std::string("Shutdown"));
        EXPECT_EQ(state.events[1], std::string("Destroy"));
    }

    // 3. Destructor calls Shutdown() before DestroyGameModule automatically.
    CountingModuleState dtorState;
    {
        GameModuleLoader loader;
        ASSERT_TRUE(loader.AttachInProcessModule(new CountingGameModule(dtorState), &DestroyCountingModule));
    }
    EXPECT_EQ(dtorState.shutdownCalls, 1);
    EXPECT_EQ(dtorState.destroyCalls, 1);
    ASSERT_EQ(dtorState.events.size(), static_cast<size_t>(2));
    EXPECT_EQ(dtorState.events[0], std::string("Shutdown"));
    EXPECT_EQ(dtorState.events[1], std::string("Destroy"));
}

// =============================================================================
// P0-1 & S5-MED-09: Public SDK closure & FPS patrol bounds contract
// =============================================================================

TEST(Wave2SdkPackager_PublicSdkBoundaryContract)
{
    // Public SDK header surface sanity (compiled via <Spark/SparkSDK.h>).
    EXPECT_GE(SPARK_SDK_VERSION, 12);
    Spark::ModuleInfo info{};
    info.name = "Wave2BoundaryProbe";
    info.sdkVersion = SPARK_SDK_VERSION;
    EXPECT_EQ(info.sdkVersion, SPARK_SDK_VERSION);

#ifdef SPARK_TEST_SOURCE_DIR
    const fs::path root(SPARK_TEST_SOURCE_DIR);

    const std::string rootCmake = ReadBytes(root / "CMakeLists.txt");
    EXPECT_TRUE(rootCmake.find("add_library(SparkPublicSDK INTERFACE)") != std::string::npos);
    EXPECT_TRUE(rootCmake.find("add_library(Spark::SparkPublicSDK ALIAS SparkPublicSDK)") != std::string::npos);
    EXPECT_TRUE(rootCmake.find("spark_install_posix_game_sdk()") != std::string::npos);

    const std::string moduleCmake = ReadBytes(root / "cmake" / "SparkGameModule.cmake");
    EXPECT_TRUE(moduleCmake.find("Spark::SparkPublicSDK") != std::string::npos);
    EXPECT_TRUE(moduleCmake.find("Spark::SparkRuntime") != std::string::npos);

    const std::string winRuntimeCmake = ReadBytes(root / "cmake" / "SparkWindowsRuntime.cmake");
    EXPECT_TRUE(winRuntimeCmake.find("function(spark_install_posix_game_sdk)") != std::string::npos);
    EXPECT_TRUE(winRuntimeCmake.find("SparkPublicSDKTargets.cmake") != std::string::npos);

    const std::string fpsCmake = ReadBytes(root / "GameModules" / "SparkGameFPS" / "CMakeLists.txt");
    EXPECT_TRUE(fpsCmake.find("spark_add_installed_fps") != std::string::npos);
    EXPECT_TRUE(fpsCmake.find("spark_add_game_module(SparkGameFPS") != std::string::npos);
    EXPECT_EQ(fpsCmake.find("THIRDPARTY_INCLUDE_DIRS"), std::string::npos);
    EXPECT_EQ(fpsCmake.find("SparkEngineInterface"), std::string::npos);
    EXPECT_EQ(fpsCmake.find("target_link_libraries(SparkGameFPS PRIVATE Jolt)"), std::string::npos);

    const std::string installedFpsCmake =
        ReadBytes(root / "GameModules" / "SparkGameFPS" / "cmake" / "InstalledFPS.cmake");
    EXPECT_TRUE(installedFpsCmake.find("SparkEngine/Source") != std::string::npos); // negative boundary guard present

    // S5-MED-09: Enemy.cpp normalizes m_currentPatrolIndex before indexing m_patrolPoints.
    const std::string enemyCpp = ReadBytes(root / "GameModules" / "SparkGameFPS" / "Source" / "Game" / "Enemy.cpp");
    const size_t modPos = enemyCpp.find("m_currentPatrolIndex %= m_patrolPoints.size();");
    const size_t idxPos = enemyCpp.find("m_patrolPoints[m_currentPatrolIndex]");
    ASSERT_NE(modPos, std::string::npos);
    ASSERT_NE(idxPos, std::string::npos);
    EXPECT_LT(modPos, idxPos);
#endif
}
