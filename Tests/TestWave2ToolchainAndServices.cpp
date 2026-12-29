#include "TestFramework.h"

#include "../SparkBuild/src/ArchiveExtraction.h"
#include "../SparkBuild/src/Config.h"
#include "../SparkBuild/src/ProcessRunner.h"
#include "../SparkDaemon/src/OrchestrationProtocol.h"
#include "../SparkCrashReporter/src/CrashReporterValidation.h"
#include "../SparkAssetPipelineCore/include/SparkAssetPipelineCore/AssetCooker.h"

#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <stdexcept>
#include <string>

namespace
{
    namespace fs = std::filesystem;

    struct FixtureDirectory
    {
        fs::path path;

        explicit FixtureDirectory(const char* label)
        {
            const auto nonce = std::chrono::steady_clock::now().time_since_epoch().count();
            path = fs::temp_directory_path() / (std::string("spark-wave2-") + label + " " + std::to_string(nonce));
            fs::create_directories(path);
        }

        ~FixtureDirectory()
        {
            std::error_code ec;
            fs::remove_all(path, ec);
        }
    };

    void WritePresets(const fs::path& source, const std::string& json)
    {
        std::ofstream file(source / "CMakePresets.json", std::ios::binary);
        file << json;
    }

    constexpr const char* kPresets =
        R"({"configurePresets":[{"name":"base","hidden":true,"binaryDir":"${sourceDir}/build/${presetName}"},)"
        R"({"name":"safe-preset","inherits":"base","cacheVariables":{"name":"decoy"}}],)"
        R"("buildPresets":[{"name":"different-build-name"}]})";
} // namespace

TEST(Wave2Toolchain_SplitPreservesUncPrefix)
{
    const auto args = SparkBuild::ProcessRunner::SplitCommandLine(R"("\\server\share\tool.exe" "arg")");
    ASSERT_EQ(args.size(), size_t{2});
#ifdef SPARK_PLATFORM_WINDOWS
    EXPECT_EQ(args[0], std::string(R"(\\server\share\tool.exe)"));
#else
    EXPECT_EQ(args[0], std::string(R"(\server\share\tool.exe)"));
#endif
}

TEST(Wave2Toolchain_SplitPreservesTrailingBackslash)
{
    const auto args = SparkBuild::ProcessRunner::SplitCommandLine(R"("folder\\" suffix)");
    ASSERT_EQ(args.size(), size_t{2});
#ifdef SPARK_PLATFORM_WINDOWS
    EXPECT_EQ(args[0], std::string("folder\\"));
#else
    EXPECT_EQ(args[0], std::string("folder\\"));
#endif
}

TEST(Wave2Toolchain_SplitPreservesEmptyArgument)
{
    const auto args = SparkBuild::ProcessRunner::SplitCommandLine("program \"\" final");
    ASSERT_EQ(args.size(), size_t{3});
    EXPECT_TRUE(args[1].empty());
}

TEST(Wave2Toolchain_SplitRejectsUnbalancedQuote)
{
    EXPECT_TRUE(SparkBuild::ProcessRunner::SplitCommandLine("program \"broken").empty());
}

TEST(Wave2Toolchain_PresetBuildTargetsConfigureDirectory)
{
    FixtureDirectory fixture("preset");
    WritePresets(fixture.path, kPresets);
    SparkBuild::ConfigManager manager;
    manager.config.enginePath = fixture.path.string();
    manager.config.buildPath = "wrong-build-directory";
    manager.config.cmakePreset = "safe-preset";
    const auto configure = manager.BuildCMakeConfigureCommand();
    const auto build = manager.BuildCMakeBuildCommand();
    EXPECT_NE(configure.find("--preset \"safe-preset\""), std::string::npos);
    EXPECT_NE(build.find("build" + std::string(1, fs::path::preferred_separator) + "safe-preset"), std::string::npos);
    EXPECT_EQ(build.find("wrong-build-directory"), std::string::npos);
}

TEST(Wave2Toolchain_PresetRejectsMetacharacters)
{
    SparkBuild::ConfigManager manager;
    manager.config.cmakePreset = "safe;evil";
    EXPECT_THROW(manager.BuildCMakeConfigureCommand(), std::invalid_argument);
    manager.config.cmakePreset = "../escape";
    EXPECT_THROW(manager.BuildCMakeConfigureCommand(), std::invalid_argument);
}

TEST(Wave2Toolchain_ToolsetRejectsMetacharacters)
{
    SparkBuild::ConfigManager manager;
    manager.config.msvcToolset = "v143;evil";
    EXPECT_THROW(manager.BuildCMakeConfigureCommand(), std::invalid_argument);
}

TEST(Wave2Toolchain_PresetRejectsUnknownName)
{
    FixtureDirectory fixture("unknown");
    WritePresets(fixture.path, kPresets);
    SparkBuild::ConfigManager manager;
    manager.config.enginePath = fixture.path.string();
    manager.config.cmakePreset = "different-build-name";
    EXPECT_THROW(manager.BuildCMakeBuildCommand(), std::invalid_argument);
}

TEST(Wave2Toolchain_PresetRejectsMalformedJson)
{
    FixtureDirectory fixture("malformed");
    WritePresets(fixture.path, R"({"configurePresets":[{"name":"safe-preset","binaryDir":"build"})");
    SparkBuild::ConfigManager manager;
    manager.config.enginePath = fixture.path.string();
    manager.config.cmakePreset = "safe-preset";
    EXPECT_THROW(manager.BuildCMakeConfigureCommand(), std::invalid_argument);
}

TEST(Wave2Toolchain_StagedHardLinkIsRejected)
{
    FixtureDirectory fixture("hardlink");
    const auto file = fixture.path / "member";
    std::ofstream(file) << "payload";
    std::error_code ec;
    fs::create_hard_link(file, fixture.path / "alias", ec);
    if (ec)
        SKIP_TEST("filesystem does not support hard links");
    std::string error;
    EXPECT_FALSE(SparkBuild::ArchiveExtraction::ValidateStagedTree(fixture.path, error));
}

TEST(Wave2Toolchain_StackSignatureNormalizesAddresses)
{
    const std::string a = "SYMFRAME module=core kind=pc offset=0x0012 address=0x100000\n";
    const std::string b = "SYMFRAME module=core kind=pc offset=0x12 address=0x900000\n";
    EXPECT_EQ(SparkCrashReporter::ComputeStackSignature(a), SparkCrashReporter::ComputeStackSignature(b));
    EXPECT_EQ(SparkCrashReporter::ComputeStackSignature(a).size(), size_t{16});
}

TEST(Wave2Toolchain_StackSignatureChangesWithFrameOffset)
{
    const std::string a = "SYMFRAME module=core kind=pc offset=0x12\n";
    const std::string b = "SYMFRAME module=core kind=pc offset=0x13\n";
    EXPECT_NE(SparkCrashReporter::ComputeStackSignature(a), SparkCrashReporter::ComputeStackSignature(b));
    EXPECT_TRUE(SparkCrashReporter::ComputeStackSignature("no frames").empty());
}

TEST(Wave2Toolchain_CaseDifferingContainedPath)
{
#ifdef SPARK_PLATFORM_WINDOWS
    const auto relative =
        Spark::AssetPipeline::RelativePathWithin(fs::path(R"(C:\Proj\Assets\foo.png)"), fs::path(R"(c:\proj\assets)"));
    EXPECT_EQ(relative.generic_string(), std::string("foo.png"));
#else
    EXPECT_TRUE(Spark::AssetPipeline::RelativePathWithin("/project/assets/foo.png", "/project/assets") ==
                fs::path("foo.png"));
#endif
}

TEST(Wave2Toolchain_DirectArgvExecutesWithoutShell)
{
    FixtureDirectory fixture("argv");
    SparkBuild::ProcessRunner runner;
    std::mutex mutex;
    std::condition_variable condition;
    bool done = false;
    bool succeeded = false;
    const bool started = runner.RunAsyncArgs("git", {"-C", fixture.path.string(), "init", "--quiet"}, "", {},
                                             [&](int exitCode, bool success)
                                             {
                                                 std::lock_guard<std::mutex> lock(mutex);
                                                 succeeded = success && exitCode == 0;
                                                 done = true;
                                                 condition.notify_one();
                                             });
    ASSERT_TRUE(started);
    std::unique_lock<std::mutex> lock(mutex);
    EXPECT_TRUE(condition.wait_for(lock, std::chrono::seconds(10), [&] { return done; }));
    EXPECT_TRUE(succeeded);
    EXPECT_TRUE(fs::is_directory(fixture.path / ".git"));
}
