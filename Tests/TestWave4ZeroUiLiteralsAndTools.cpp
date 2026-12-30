#include "TestFramework.h"

#include "../GameModules/SparkGameFPS/Source/Game/FPSAssetPaths.h"

#ifdef SPARK_TEST_HAS_IMGUI
#include "../GameModules/SparkGameMMOFPS/Source/UI/TFUiCommon.h"
#include "ModuleImGuiTestFrame.h"
#include "Spark/UiTheme.h"
#endif

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <regex>
#include <sstream>
#include <string>
#include <vector>

namespace
{
    namespace fs = std::filesystem;

    struct Wave4TempDir
    {
        fs::path path;

        explicit Wave4TempDir(const char* tag)
        {
            static std::atomic<unsigned> counter{0};
            const auto tick = std::chrono::steady_clock::now().time_since_epoch().count();
            path = fs::temp_directory_path() /
                   ("spark_wave4_" + std::string(tag) + "_" + std::to_string(tick) + "_" + std::to_string(++counter));
            fs::create_directories(path);
        }

        ~Wave4TempDir()
        {
            std::error_code ec;
            fs::remove_all(path, ec);
        }
    };

    fs::path RepoRoot()
    {
        return fs::path(SPARK_TEST_SOURCE_DIR);
    }

    std::string ReadTextFile(const fs::path& filePath)
    {
        std::ifstream input(filePath, std::ios::binary);
        std::ostringstream buffer;
        buffer << input.rdbuf();
        return buffer.str();
    }

    int ParseJobTimeoutMinutes(const std::string& workflowYaml, const std::string& jobName)
    {
        const std::string marker = "name: \"" + jobName + "\"";
        const size_t pos = workflowYaml.find(marker);
        if (pos == std::string::npos)
        {
            return -1;
        }
        const std::string window = workflowYaml.substr(pos, 512);
        const std::regex timeoutRe(R"(timeout-minutes:\s*(\d+))");
        std::smatch match;
        if (!std::regex_search(window, match, timeoutRe))
        {
            return -1;
        }
        return std::stoi(match[1].str());
    }
} // namespace

TEST(Wave4ZeroUiTools_FindAssetRootDiscoversPackagedModelsWithoutShotgun)
{
    Wave4TempDir staging("fps_crate_layout");
    const fs::path modelsDir = staging.path / "Assets" / "Models";
    fs::create_directories(modelsDir);
    std::ofstream(modelsDir / "pistol.obj") << "# pistol\n";
    std::ofstream(modelsDir / "rifle.obj") << "# rifle\n";

    const fs::path found = Spark::FPSAssets::FindAssetRoot({staging.path});
    ASSERT_FALSE(found.empty());
    EXPECT_EQ(found, staging.path / "Assets");

    std::error_code ec;
    EXPECT_TRUE(fs::is_regular_file(found / "Models" / "pistol.obj", ec));
    EXPECT_TRUE(fs::is_regular_file(found / "Models" / "rifle.obj", ec));
    EXPECT_FALSE(fs::is_regular_file(found / "Models" / "shotgun.obj", ec));
}

TEST(Wave4ZeroUiTools_FindAssetRootRejectsTreeWithoutModelsDirectory)
{
    Wave4TempDir emptyDir("fps_no_models");
    fs::create_directories(emptyDir.path / "Assets" / "Textures");

    const fs::path found = Spark::FPSAssets::FindAssetRoot({emptyDir.path});
    EXPECT_TRUE(found.empty());
}

TEST(Wave4ZeroUiTools_ResolveProducesExpectedWeaponPaths)
{
    const fs::path shotgun = Spark::FPSAssets::Resolve(L"Models/shotgun.obj");
    const fs::path rifle = Spark::FPSAssets::Resolve(L"Models/rifle.obj");
    EXPECT_FALSE(shotgun.empty());
    EXPECT_FALSE(rifle.empty());
    EXPECT_EQ(shotgun.filename().string(), std::string("shotgun.obj"));
    EXPECT_EQ(rifle.filename().string(), std::string("rifle.obj"));
}

TEST(Wave4ZeroUiTools_PlayerPrechecksOptionalShotgunBeforeLoadObj)
{
    const std::string source =
        ReadTextFile(RepoRoot() / "GameModules" / "SparkGameFPS" / "Source" / "Game" / "Player.cpp");
    ASSERT_FALSE(source.empty());
    EXPECT_NE(source.find("#include <filesystem>"), std::string::npos);
    // SparkTests omits Player's D3D path. Check the first shotgun load and its own rifle fallback.
    const auto model = source.find("shotgunPath = Spark::FPSAssets::Resolve(L\"Models/shotgun.obj\")");
    const auto failed = source.find("HRESULT shotgunHr = E_FAIL;", model);
    const auto probe = source.find("shotgunStatus = std::filesystem::status(shotgunPath, shotgunEc)", failed);
    const auto load = source.find("m_shotgunModel->LoadObj(");
    const auto fallback = source.find("m_shotgunModel->LoadObj(Spark::FPSAssets::Resolve(L\"Models/rifle.obj\")", load);
    ASSERT_TRUE(model < failed && failed < probe && probe < load && load < fallback && fallback != std::string::npos);

    const std::regex guard(R"(if\s*\(!shotgunEc\s*&&\s*std::filesystem::exists\(shotgunStatus\)\s*&&\s*)"
                           R"(std::filesystem::is_regular_file\(shotgunStatus\)\)\s*\{\s*shotgunHr\s*=\s*$)");
    EXPECT_TRUE(std::regex_search(source.substr(probe, load - probe), guard));
    const std::regex onFailure(R"(^m_shotgunModel->LoadObj\(shotgunPath,\s*device\);\s*\}\s*)"
                               R"(if\s*\(FAILED\(shotgunHr\)\)\s*\{\s*hr\s*=\s*$)");
    EXPECT_TRUE(std::regex_match(source.substr(load, fallback - load), onFailure));
    EXPECT_FALSE(Spark::FPSAssets::Resolve(L"Models/rifle.obj").empty());
}

TEST(Wave4ZeroUiTools_AllElevenUiLiteralBaselinesAreZero)
{
    const fs::path baselinesDir = RepoRoot() / "tools" / "ui" / "literal-baselines";
    ASSERT_TRUE(fs::is_directory(baselinesDir));

    int baselineCount = 0;
    bool sawGm = false;
    const std::regex totalZeroRe(R"("total"\s*:\s*0\b)");
    for (const auto& entry : fs::directory_iterator(baselinesDir))
    {
        if (!entry.is_regular_file() || entry.path().extension() != ".json")
        {
            continue;
        }
        ++baselineCount;
        const std::string content = ReadTextFile(entry.path());
        EXPECT_TRUE(std::regex_search(content, totalZeroRe));
        if (entry.path().filename() == "GM.json")
        {
            sawGm = true;
            EXPECT_NE(content.find("\"GameModules/SparkGameMMOFPS/Source/UI/TFLoadoutScreen.cpp\": 0"),
                      std::string::npos);
        }
    }
    EXPECT_EQ(baselineCount, 11);
    EXPECT_TRUE(sawGm);
    EXPECT_FALSE(Spark::FPSAssets::ResolveUtf8("Models/pistol.obj").empty());
}

TEST(Wave4ZeroUiTools_LoadoutScreenEliminatesRawImVec2ButtonLiterals)
{
    const std::string source =
        ReadTextFile(RepoRoot() / "GameModules" / "SparkGameMMOFPS" / "Source" / "UI" / "TFLoadoutScreen.cpp");
    ASSERT_FALSE(source.empty());
    EXPECT_EQ(source.find("ImVec2(130.0f, 40.0f)"), std::string::npos);
    EXPECT_NE(source.find("Px(130.0f)"), std::string::npos);
    EXPECT_NE(source.find("Px(40.0f)"), std::string::npos);
    EXPECT_FALSE(Spark::FPSAssets::ResolveUtf8("Models/rifle.obj").empty());
}

TEST(Wave4ZeroUiTools_WineRunnerEnforcesFailClosedSummaryAndExecutableChecks)
{
    const std::string script = ReadTextFile(RepoRoot() / "tools" / "test-windows-wine.py");
    ASSERT_FALSE(script.empty());
    EXPECT_NE(script.find("def find_exe("), std::string::npos);
    EXPECT_NE(script.find("def verify_listed_tests("), std::string::npos);
    EXPECT_NE(script.find("def parse_unit_test_summary("), std::string::npos);
    EXPECT_NE(script.find("def run_spark_tests("), std::string::npos);
    EXPECT_NE(script.find("return total > 0 and failed == 0"), std::string::npos);
    EXPECT_EQ(script.find("test(\"Editor launches under Wine\", rc is not None"), std::string::npos);
    EXPECT_EQ(script.find("test(\"Simultaneous engine+editor\", True"), std::string::npos);
    EXPECT_EQ(script.find("test(\"Editor survives rapid start/kill cycles (5x)\", True"), std::string::npos);
    EXPECT_FALSE(Spark::FPSAssets::Resolve(L"Models/pistol.obj").empty());
}

TEST(Wave4ZeroUiTools_CiWorkflowJobTimeoutsMeetRaisedFloors)
{
    const std::string workflow = ReadTextFile(RepoRoot() / ".github" / "workflows" / "build.yml");
    ASSERT_FALSE(workflow.empty());
    const int serviceContractTimeout = ParseJobTimeoutMinutes(workflow, "Online Service Contract");
    const int terrafrontTimeout = ParseJobTimeoutMinutes(workflow, "Terrafront Multi-client (advisory)");
    EXPECT_GE(serviceContractTimeout, 75);
    EXPECT_GE(terrafrontTimeout, 90);
    EXPECT_FALSE(Spark::FPSAssets::Resolve(L"Models/rifle.obj").empty());
}

#ifdef SPARK_TEST_HAS_IMGUI

TEST(Wave4ZeroUiTools_UiThemeRuntimeFallbackRejectsInvalidAndAcceptsValidBlock)
{
    SparkTest::ModuleImGuiTestFrame frame;
    ImGuiIO& io = ImGui::GetIO();
    io.UserData = nullptr;

    EXPECT_TRUE(Spark::Ui::Sdk::Runtime() == nullptr);
    const ImU32 sentinel = IM_COL32(0x11, 0x22, 0x33, 0xFF);
    EXPECT_EQ(Spark::Ui::Sdk::Color(Spark::Ui::Sdk::UiRole::Success, sentinel), sentinel);

    Spark::Ui::Sdk::SparkUiRuntimeBlock badBlock{};
    badBlock.magic = 0xDEADBEEFu;
    badBlock.size = sizeof(Spark::Ui::Sdk::SparkUiRuntimeBlock);
    io.UserData = &badBlock;
    EXPECT_TRUE(Spark::Ui::Sdk::Runtime() == nullptr);
    EXPECT_EQ(Spark::Ui::Sdk::Color(Spark::Ui::Sdk::UiRole::Success, sentinel), sentinel);

    Spark::Ui::Sdk::SparkUiRuntimeBlock validBlock{};
    validBlock.size = sizeof(Spark::Ui::Sdk::SparkUiRuntimeBlock);
    validBlock.colors[static_cast<std::size_t>(Spark::Ui::Sdk::UiRole::Success)] = IM_COL32(0x44, 0xAA, 0x88, 0xFF);
    validBlock.scale = 1.25f;
    io.UserData = &validBlock;

    const Spark::Ui::Sdk::SparkUiRuntimeBlock* observed = Spark::Ui::Sdk::Runtime();
    ASSERT_TRUE(observed != nullptr);
    EXPECT_EQ(Spark::Ui::Sdk::Color(Spark::Ui::Sdk::UiRole::Success, sentinel), IM_COL32(0x44, 0xAA, 0x88, 0xFF));
    EXPECT_NEAR(observed->scale, 1.25f, 1e-4f);
    io.UserData = nullptr;
}

TEST(Wave4ZeroUiTools_TerrafrontPxScalesActionButtonsFromHostRuntimeBlock)
{
    SparkTest::ModuleImGuiTestFrame frame;
    ImGuiIO& io = ImGui::GetIO();

    Spark::Ui::Sdk::SparkUiRuntimeBlock block{};
    block.size = sizeof(Spark::Ui::Sdk::SparkUiRuntimeBlock);
    block.scale = 1.5f;
    io.UserData = &block;

    EXPECT_NEAR(Terrafront::TFUi::UiScale(), 1.5f, 1e-4f);
    EXPECT_NEAR(Terrafront::TFUi::Px(130.0f), 195.0f, 1e-3f);
    EXPECT_NEAR(Terrafront::TFUi::Px(40.0f), 60.0f, 1e-3f);
    io.UserData = nullptr;
}

#endif
