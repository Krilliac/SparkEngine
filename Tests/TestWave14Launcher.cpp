/** @file TestWave14Launcher.cpp @brief Template previews against real packages and ProjectManager. */
#include "TestFramework.h"
#include "Core/ProjectManager.h"
#include "Fixtures/ScopedEditorProfile.h"
#include "../SparkLauncher/src/LauncherApp.h"
#include "../SparkLauncher/src/LauncherScenePreview.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>

namespace
{
    namespace fs = std::filesystem;
    using SparkLauncher::InspectTemplateScene;
    using SparkLauncher::PathToUtf8;
    using SparkLauncher::SceneMarker;

    void WriteSceneInput(const fs::path& path, std::string_view bytes)
    {
        fs::create_directories(path.parent_path());
        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        file << bytes;
        file.close();
        ASSERT_TRUE(file.good());
    }

    constexpr std::string_view kScene = R"({
        "version":1,
        "entities":[
            {"name":"Beacon", "parent":-1, "components":[
                {"type":"MeshRenderer"},
                {"type":"Transform","fields":{"position":"-4.25, 3, 8"}}]},
            {"name":"Camera", "parent":-1, "components":[
                {"type":"Transform","fields":{"position":"0,4,-7"}},
                {"type":"Camera"}]}
        ]})";

    void ExpectFirstMarker(const SparkLauncher::TemplateScenePreview& preview, std::string_view name)
    {
        EXPECT_TRUE(preview.blockingError.empty());
        ASSERT_TRUE(preview.hasLayout);
        ASSERT_EQ(preview.roots.size(), 2u);
        EXPECT_EQ(preview.roots.front().name, name);
    }

    std::string RenameBeacon(std::string_view name)
    {
        std::string data(kScene);
        data.replace(data.find("Beacon"), 6, name);
        return data;
    }
} // namespace

TEST(Wave22Integration_CinematicMapMatchesTheEditableProject)
{
    using SparkEditor::ProjectManager;
    using SparkEditor::ProjectTemplate;
    const auto* descriptor = ProjectManager::FindProjectTemplateDescriptor("cinematic");
    ASSERT_TRUE(descriptor != nullptr);
    EXPECT_TRUE(descriptor->type == ProjectTemplate::Cinematic);
    EXPECT_TRUE(ProjectManager::FindProjectTemplateDescriptor("Cinematic") == descriptor);
    EXPECT_EQ(descriptor->defaultScene, std::string_view("Scenes/Default.sparkscene"));
    const auto preview = InspectTemplateScene(fs::path(SPARK_TEST_SOURCE_DIR) / "Templates" / "Cinematic");
    EXPECT_TRUE(preview.blockingError.empty());
    ASSERT_TRUE(preview.hasLayout);
    EXPECT_FALSE(preview.sideView);
    EXPECT_EQ(preview.scene, std::string(descriptor->defaultScene));
    EXPECT_EQ(preview.entityCount, 64u);
    EXPECT_EQ(std::count_if(preview.roots.begin(), preview.roots.end(),
                            [](const auto& point) { return point.marker == SceneMarker::Camera; }),
              1);
}

TEST(Wave14Launcher_ShippedStartersExposeTheirAuthoredScene)
{
    const auto root = fs::path(SPARK_TEST_SOURCE_DIR) / "Templates";
    const auto catalog = SparkEditor::ProjectManager::GetProjectTemplateDescriptors();
    ASSERT_EQ(catalog.size(), 10u);
    for (const auto& descriptor : catalog)
    {
        const auto preview = InspectTemplateScene(root / fs::path(descriptor.packageDirectory));
        EXPECT_EQ(preview.scene, std::string(descriptor.defaultScene));
        EXPECT_TRUE(preview.blockingError.empty());
        ASSERT_TRUE(preview.hasLayout);
        EXPECT_TRUE(preview.sideView == (descriptor.type == SparkEditor::ProjectTemplate::Platformer));
        if (descriptor.type == SparkEditor::ProjectTemplate::Empty)
        {
            EXPECT_EQ(preview.entityCount, 0u);
            EXPECT_TRUE(preview.warning.empty());
            EXPECT_TRUE(preview.roots.empty());
        }
        else
        {
            EXPECT_TRUE(preview.entityCount >= preview.roots.size());
            EXPECT_TRUE(std::any_of(preview.roots.begin(), preview.roots.end(),
                                    [](const auto& point) { return point.marker == SceneMarker::Camera; }));
            EXPECT_TRUE(std::any_of(preview.roots.begin(), preview.roots.end(),
                                    [](const auto& point) { return point.marker == SceneMarker::Mesh; }));
        }
    }

    const auto arena = InspectTemplateScene(root / "MultiplayerArena");
    ASSERT_TRUE(arena.hasLayout);
    EXPECT_EQ(arena.scene, std::string("Scenes/Arena.sparkscene"));
    EXPECT_EQ(arena.entityCount, 26u);
    EXPECT_EQ(arena.roots.size(), 26u);
    EXPECT_TRUE(arena.warning.empty());
    EXPECT_TRUE(arena.blockingError.empty());
}

TEST(Wave35Launcher_GalleryCachesButSubmitAndExplicitRecheckReadTheCurrentScene)
{
    SparkEditor::Testing::IsolatedProjectManager profile;
    SparkLauncher::TemplatePreviewCache cache;
    const auto package = profile.ProfileDirectory() / "MultiplayerArena";
    const auto path = package / "Scenes/Arena.sparkscene";
    WriteSceneInput(path, kScene);
    const auto stamp = fs::last_write_time(path);
    auto first = cache.Get(package);
    ExpectFirstMarker(first, "Beacon");
    first.roots.clear();

    // A same-size edit with the original timestamp distinguishes a real hit from another parse.
    WriteSceneInput(path, RenameBeacon("Signal"));
    fs::last_write_time(path, stamp);
    ASSERT_TRUE(fs::last_write_time(path) == stamp);
    ASSERT_EQ(fs::file_size(path), kScene.size());
    ExpectFirstMarker(cache.Get(package), "Beacon");
    ExpectFirstMarker(InspectTemplateScene(package), "Signal");
    cache.Clear();
    ExpectFirstMarker(cache.Get(package), "Signal");

    WriteSceneInput(path, kScene);
    fs::last_write_time(path, stamp + std::chrono::seconds(5));
    const auto changed = fs::last_write_time(path);
    ASSERT_TRUE(changed != stamp);
    ASSERT_EQ(fs::file_size(path), kScene.size());
    ExpectFirstMarker(cache.Get(package), "Beacon");

    WriteSceneInput(path, RenameBeacon("Longer marker"));
    fs::last_write_time(path, changed);
    ASSERT_TRUE(fs::last_write_time(path) == changed);
    ASSERT_NE(fs::file_size(path), kScene.size());
    ExpectFirstMarker(cache.Get(package), "Longer marker");
    ASSERT_TRUE(fs::remove(path));
    const auto missing = cache.Get(package);
    EXPECT_FALSE(missing.hasLayout);
    EXPECT_TRUE(missing.roots.empty());
    EXPECT_STR_CONTAINS(missing.blockingError, "Scenes/Arena.sparkscene");
    WriteSceneInput(path, RenameBeacon("Newer marker!"));
    fs::last_write_time(path, changed);
    ExpectFirstMarker(cache.Get(package), "Newer marker!");
}

TEST(Wave35Launcher_CacheRevalidatesTheSceneSelectedByThePackageDocument)
{
    SparkEditor::Testing::IsolatedProjectManager profile;
    SparkLauncher::TemplatePreviewCache cache;
    const auto package = profile.ProfileDirectory() / "Custom";
    const auto document = package / "Custom.sparkproject";
    const auto first = package / "Scenes/First.sparkscene";
    const auto second = package / "Scenes/Second.sparkscene";
    WriteSceneInput(first, kScene);
    WriteSceneInput(second, RenameBeacon("Signal"));
    fs::last_write_time(second, fs::last_write_time(first));
    ASSERT_TRUE(fs::last_write_time(first) == fs::last_write_time(second));
    ASSERT_EQ(fs::file_size(first), fs::file_size(second));
    WriteSceneInput(document, R"({"defaultScene":"Scenes/First.sparkscene"})");
    ExpectFirstMarker(cache.Get(package), "Beacon");
    WriteSceneInput(document, R"({"defaultScene":"Scenes/Second.sparkscene"})");
    ExpectFirstMarker(cache.Get(package), "Signal");

    WriteSceneInput(profile.ProfileDirectory() / "Outside.sparkscene", kScene);
    WriteSceneInput(document, R"({"defaultScene":"../Outside.sparkscene"})");
    const auto refused = cache.Get(package);
    EXPECT_FALSE(refused.hasLayout);
    EXPECT_TRUE(refused.scene.empty());
    EXPECT_FALSE(refused.warning.empty());
}

TEST(Wave35Launcher_CacheRetainsSixteenIndependentLayoutsAndEvictsTheOldest)
{
    SparkEditor::Testing::IsolatedProjectManager profile;
    SparkLauncher::TemplatePreviewCache cache;
    const auto package = [&](int index) { return profile.ProfileDirectory() / std::to_string(index) / "FPSStarter"; };
    for (int index = 0; index < 16; ++index)
    {
        const auto path = package(index) / "Scenes/Arena.sparkscene";
        WriteSceneInput(path, kScene);
        ExpectFirstMarker(cache.Get(package(index)), "Beacon");
        const auto stamp = fs::last_write_time(path);
        WriteSceneInput(path, RenameBeacon("Signal"));
        fs::last_write_time(path, stamp);
        ASSERT_TRUE(fs::last_write_time(path) == stamp);
    }
    for (int index = 0; index < 16; ++index)
        ExpectFirstMarker(cache.Get(package(index)), "Beacon");
    WriteSceneInput(package(16) / "Scenes/Arena.sparkscene", kScene);
    ExpectFirstMarker(cache.Get(package(16)), "Beacon");
    ExpectFirstMarker(cache.Get(package(1)), "Beacon");
    ExpectFirstMarker(cache.Get(package(0)), "Signal");
}

TEST(Wave14Launcher_MissingBuiltInSceneBlocksUntilRestoredAndMatchesCreation)
{
    SparkEditor::Testing::IsolatedProjectManager manager;
    ASSERT_TRUE(manager.Initialize());
    const auto root = manager.ProfileDirectory() / "Templates";
    const auto package = root / "FPSStarter";
    const auto destination = manager.ProfileDirectory() / "Harbor";
    WriteSceneInput(package / "template.json", R"({"name":"FPSStarter","defaultScene":"Scenes/Decoy.sparkscene"})");
    WriteSceneInput(package / "Scenes/Decoy.sparkscene", R"({"version":1,"entities":[]})");
    manager.SetEngineRoot(PathToUtf8(root));

    const auto missing = InspectTemplateScene(package);
    EXPECT_FALSE(missing.hasLayout);
    EXPECT_TRUE(missing.blockingError.contains("Scenes/Arena.sparkscene"));
    SparkLauncher::NewProjectValidation validation;
    validation.projectRoot = destination;
    validation.templateError = missing.blockingError;
    EXPECT_FALSE(validation.IsValid());
    EXPECT_EQ(validation.FirstError(), missing.blockingError);
    EXPECT_FALSE(manager.CreateProjectFromTemplate("Harbor", PathToUtf8(destination), "FPSStarter"));
    EXPECT_FALSE(fs::exists(destination));

    WriteSceneInput(package / "Scenes/Arena.sparkscene", kScene);
    const auto repaired = InspectTemplateScene(package);
    validation.templateError = repaired.blockingError;
    EXPECT_TRUE(validation.IsValid());
    ASSERT_EQ(repaired.roots.size(), 2u);
    EXPECT_EQ(repaired.roots[0].name, std::string("Beacon"));
    EXPECT_TRUE(repaired.roots[0].marker == SceneMarker::Mesh);
    EXPECT_NEAR(repaired.roots[0].x, -4.25f, 0.001f);
    EXPECT_NEAR(repaired.roots[0].up, 8.0f, 0.001f);
    ASSERT_TRUE(manager.CreateProjectFromTemplate("Harbor", PathToUtf8(destination), "FPSStarter"));
    EXPECT_EQ(manager.GetCurrentProject().defaultScene, repaired.scene);
    EXPECT_EQ(manager.GetCurrentProject().lastOpenedScene, repaired.scene);
    EXPECT_TRUE(fs::is_regular_file(destination / repaired.scene));
    manager.CloseProject();
}

TEST(Wave14Launcher_SideViewUsesHeightAndSkipsLocalAndInvalidTransforms)
{
    SparkEditor::Testing::IsolatedProjectManager profile;
    const auto package = profile.ProfileDirectory() / "PlatformerKit";
    const auto path = package / "Scenes/Level01.sparkscene";
    WriteSceneInput(path, std::string("\xef\xbb\xbf") + std::string(kScene));
    const auto platformer = InspectTemplateScene(package);
    ASSERT_EQ(platformer.roots.size(), 2u);
    EXPECT_TRUE(platformer.sideView);
    EXPECT_TRUE(platformer.roots[1].marker == SceneMarker::Camera);
    EXPECT_NEAR(platformer.roots[0].up, 3.0f, 0.001f);
    EXPECT_NEAR(platformer.roots[1].up, 4.0f, 0.001f);

    WriteSceneInput(path, R"({"entities":[
      {"parent":0,"components":[{"type":"Transform","fields":{"position":"1,2,3"}}]},
      {"components":[{"type":"Transform","fields":{"position":"nan,2,3"}}]},
      {"components":[{"type":"Transform","fields":{"position":"1,2,3extra"}}]},
      {"components":[{"type":"Transform","fields":{"position":"1,2"}}]},
      {"components":[{"type":"Transform","fields":{"position":"1,2,3"}},{"type":"LightComponent"}]}
    ]})");
    const auto partial = InspectTemplateScene(package);
    EXPECT_EQ(partial.entityCount, 5u);
    ASSERT_EQ(partial.roots.size(), 1u);
    EXPECT_TRUE(partial.roots.front().marker == SceneMarker::Light);
    EXPECT_FALSE(partial.warning.empty());
    EXPECT_TRUE(partial.blockingError.empty());
}

TEST(Wave14Launcher_PreviewLimitAndMalformedSceneRemainAdvisory)
{
    SparkEditor::Testing::IsolatedProjectManager profile;
    const auto package = profile.ProfileDirectory() / "Blank3D";
    const auto path = package / "Scenes/Default.sparkscene";
    for (const auto& data : {std::string("{"), std::string(R"({"entities":{},"entities":[]})"),
                             std::string(512u * 1024u, ' ') + R"({"entities":[]})"})
    {
        WriteSceneInput(path, data);
        const auto preview = InspectTemplateScene(package);
        EXPECT_FALSE(preview.hasLayout);
        EXPECT_FALSE(preview.warning.empty());
        EXPECT_TRUE(preview.blockingError.empty());
        EXPECT_TRUE(preview.roots.empty());
    }
}

TEST(Wave14Launcher_CustomSceneStaysInsideThePackageAndMissingMetadataIsOptional)
{
    SparkEditor::Testing::IsolatedProjectManager profile;
    const auto package = profile.ProfileDirectory() / "Custom";
    WriteSceneInput(package / "template.json", R"({"defaultScene":"../Elsewhere.sparkscene"})");
    WriteSceneInput(profile.ProfileDirectory() / "Elsewhere.sparkscene", kScene);
    const auto unknown = InspectTemplateScene(package);
    EXPECT_TRUE(unknown.blockingError.empty());
    EXPECT_FALSE(unknown.hasLayout);
    WriteSceneInput(package / "Custom.sparkproject", R"({"defaultScene":"../Elsewhere.sparkscene"})");
    const auto refused = InspectTemplateScene(package);
    EXPECT_TRUE(refused.blockingError.empty());
    EXPECT_FALSE(refused.warning.empty());
    EXPECT_FALSE(refused.hasLayout);
    EXPECT_TRUE(refused.scene.empty());
    WriteSceneInput(package / "Custom.sparkproject", R"({"defaultScene":"Scenes/Local.sparkscene"})");
    WriteSceneInput(package / "Scenes/Local.sparkscene", kScene);
    const auto local = InspectTemplateScene(package);
    EXPECT_TRUE(local.hasLayout);
    EXPECT_TRUE(local.warning.empty());
    EXPECT_EQ(local.scene, std::string("Scenes/Local.sparkscene"));
    EXPECT_EQ(local.roots.size(), 2u);
}
