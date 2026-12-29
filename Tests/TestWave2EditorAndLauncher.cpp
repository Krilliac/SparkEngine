#include "TestFramework.h"

#include "../SparkLauncher/src/LauncherProcess.h"
#include "AssetPipeline/AssetDatabaseText.h"
#include "AssetPipeline/ObjMeshLoader.h"
#include "CommandHistory.h"
#include "Panels/SelectionManager.h"
#include "Prefabs/PrefabManager.h"
#include "Prefabs/PrefabTextFormat.h"
#include "UIDesigner/UIDesignerSystem.h"
#include "Utils/EditorLaunchContext.h"
#ifdef SPARK_TEST_HAS_IMGUI
#include "Terrain/TerrainData.h"
#endif

#include <chrono>
#include <fstream>
#include <sstream>

namespace
{
    struct Wave2LaunchProject
    {
        std::filesystem::path root =
            std::filesystem::temp_directory_path() /
            ("wave2-launch-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        std::filesystem::path binaries = root / "bin";
        std::filesystem::path project = root / "project" / "Sample.sparkproject";
#ifdef _WIN32
        const char* engine = "SparkEngine.exe";
        const char* module = "Sample.dll";
#elif defined(__APPLE__)
        const char* engine = "SparkEngine";
        const char* module = "libSample.dylib";
#else
        const char* engine = "SparkEngine";
        const char* module = "libSample.so";
#endif
        bool owned = false;

        bool Prepare()
        {
            owned = std::filesystem::create_directory(root);
            if (!owned)
                return false;
            const auto directory = project.parent_path();
            std::filesystem::create_directory(binaries);
            std::filesystem::create_directory(directory);
            for (const auto& path : {project, binaries / engine, directory / engine, directory / module,
                                     directory / (std::string(module) + ".sparkabi"), directory / "manifest.json"})
            {
                if (!(std::ofstream(path) << "{}"))
                    return false;
            }
            return true;
        }

        auto Build(const std::string& declaration) const
        {
            std::ofstream output(project.parent_path() / "spark.modules.json");
            output << R"({"modules":[{"name":"Sample","path":")" << declaration << R"("}]})";
            output.close();
            return SparkLauncher::BuildLaunchRequest(binaries, project, SparkLauncher::LaunchTarget::Game);
        }

        ~Wave2LaunchProject()
        {
            std::error_code error;
            if (owned)
                std::filesystem::remove_all(root, error);
        }
    };

    auto SetWave2Value(int& value, int next)
    {
        return std::make_unique<SparkEditor::LambdaEditorCommand>([&value, next]() { value = next; },
                                                                  [&value, old = value]() { value = old; }, "Change");
    }

    bool LoadTriangle(const std::string& face, std::vector<uint32_t>& indices)
    {
        std::istringstream input("v 0 0 0\nv 1 0 0\nv 0 1 0\nf " + face + "\n");
        std::vector<float> positions;
        return SparkEditor::LoadOBJMeshForLOD(input, positions, indices);
    }
} // namespace

TEST(Wave2EditorLauncher_UndoToIndexTraversesRedo)
{
    SparkEditor::UndoRedoManager history;
    int value = 0;
    history.ExecuteCommand(SetWave2Value(value, 1));
    history.ExecuteCommand(SetWave2Value(value, 2));
    history.UndoToIndex(0);
    EXPECT_EQ(value, 0);
    history.UndoToIndex(3);
    EXPECT_EQ(value, 0);
    history.UndoToIndex(2);
    EXPECT_EQ(value, 2);
    EXPECT_FALSE(history.CanRedo());
}

TEST(Wave2EditorLauncher_CanUndoStopsAtCheckpoint)
{
    SparkEditor::UndoRedoManager history;
    int value = 0;
    history.ExecuteCommand(SetWave2Value(value, 1));
    ASSERT_TRUE(history.BeginTransientSession());
    EXPECT_FALSE(history.CanUndo());
    history.ExecuteCommand(SetWave2Value(value, 2));
    EXPECT_TRUE(history.CanUndo());
    history.UndoToIndex(0);
    EXPECT_EQ(value, 1);
    EXPECT_FALSE(history.CanUndo());
    EXPECT_TRUE(history.RollbackTransientSession());
    EXPECT_TRUE(history.CanUndo());
}

TEST(Wave2EditorLauncher_MergeExecutesAndDiscardsRedo)
{
    auto& history = Spark::Editor::CommandHistory::GetInstance();
    history.Clear();
    int value = 0;
    using Change = Spark::Editor::PropertyCommand<int>;
    history.Execute(std::make_unique<Change>(&value, 1, "First", 7));
    history.Execute(std::make_unique<Change>(&value, 2, "Branch", 8));
    EXPECT_TRUE(history.Undo());
    history.Execute(std::make_unique<Change>(&value, 3, "Merged", 7));
    EXPECT_EQ(value, 3);
    EXPECT_FALSE(history.CanRedo());
    EXPECT_EQ(history.UndoCount(), size_t{1});
    EXPECT_TRUE(history.Undo());
    EXPECT_EQ(value, 0);
    EXPECT_TRUE(history.Redo());
    EXPECT_EQ(value, 3);
    history.Clear();
    history.MarkSaved();
}

TEST(Wave2EditorLauncher_NullPropertyIsInert)
{
    Spark::Editor::PropertyCommand<int> change(nullptr, 42, "Missing");
    change.Execute();
    change.Undo();
    EXPECT_EQ(change.GetDescription(), std::string("Missing"));
}

TEST(Wave2EditorLauncher_HistoryListenerCanDetachDuringNotification)
{
    auto& history = Spark::Editor::CommandHistory::GetInstance();
    uint64_t token = 0;
    int calls = 0;
    token = history.OnChange(
        [&]()
        {
            ++calls;
            history.RemoveChangeListener(token);
        });
    history.Clear();
    history.Clear();
    history.RemoveChangeListener(token);
    EXPECT_EQ(calls, 1);
}

TEST(Wave2EditorLauncher_PrefabComponentSurvivesTextRoundTrip)
{
    SparkEditor::SceneFile scene;
    SparkEditor::SceneObject source;
    source.id = 1;
    source.name = "Source";
    source.componentTypes.push_back(SparkEditor::ComponentType::CAMERA);
    scene.objects.push_back(source);
    SparkEditor::Camera camera;
    camera.fieldOfView = 51.5f;
    camera.renderTargetWidth = 1234;
    camera.clearColor.w = 0.25f;
    SparkEditor::Component component;
    component.type = SparkEditor::ComponentType::CAMERA;
    component.objectID = source.id;
    component.enabled = false;
    component.data = camera;
    scene.components.push_back(component);

    SparkEditor::PrefabManager manager;
    manager.SetScene(&scene);
    auto* prefab = manager.CreatePrefabFromEntity(source.id, "Snapshot");
    ASSERT_TRUE(prefab != nullptr);
    ASSERT_TRUE(prefab->HasComponent("Camera"));
    namespace Format = SparkEditor::PrefabTextFormat;
    const auto text = Format::Render("Snapshot", prefab->GetComponents());
    Format::ParsedPrefab parsed;
    std::string reason;
    ASSERT_TRUE(Format::Parse(text, parsed, reason) == Format::ParseResult::Ok);
    prefab->GetComponents() = std::move(parsed.components);
    const auto id = manager.InstantiatePrefab("Snapshot");
    ASSERT_TRUE(id != 0 && id != source.id);
    const auto records = scene.GetObjectComponents(id);
    ASSERT_EQ(records.size(), size_t{1});
    EXPECT_FALSE(records.front()->enabled);
    const auto* restored = std::any_cast<SparkEditor::Camera>(&records.front()->data);
    ASSERT_TRUE(restored != nullptr);
    EXPECT_EQ(restored->fieldOfView, camera.fieldOfView);
    EXPECT_EQ(restored->renderTargetWidth, camera.renderTargetWidth);
    EXPECT_EQ(restored->clearColor.w, camera.clearColor.w);
    std::vector<std::string> errors;
    EXPECT_TRUE(scene.Validate(errors));
}

TEST(Wave2EditorLauncher_SamplePrefabRecordsMatchDeclarations)
{
    SparkEditor::SceneFile scene;
    SparkEditor::PrefabManager manager;
    manager.SetScene(&scene);
    ASSERT_TRUE(manager.Initialize());
    const auto id = manager.InstantiatePrefab("FPS Player");
    ASSERT_TRUE(id != 0);
    const auto records = scene.GetObjectComponents(id);
    EXPECT_EQ(records.size(), size_t{3});
    for (auto* record : records)
    {
        EXPECT_TRUE(record->HasData());
        if (const auto* collider = std::any_cast<SparkEditor::Collider>(&record->data))
            EXPECT_TRUE(collider->type == SparkEditor::Collider::CAPSULE);
        if (const auto* camera = std::any_cast<SparkEditor::Camera>(&record->data))
            EXPECT_EQ(camera->fieldOfView, 90.0f);
    }
    std::vector<std::string> errors;
    EXPECT_TRUE(scene.Validate(errors));
}

TEST(Wave2EditorLauncher_InvalidPayloadDoesNotPublishPartialPrefab)
{
    SparkEditor::SceneFile scene;
    SparkEditor::PrefabManager manager;
    manager.SetScene(&scene);
    auto* prefab = manager.CreateEmptyPrefab("Incomplete");
    ASSERT_TRUE(prefab != nullptr);
    SparkEditor::SerializedComponent camera;
    camera.typeName = "Camera";
    camera.properties["schema"] = 1;
    camera.properties["enabled"] = true;
    prefab->AddComponent(camera);
    EXPECT_EQ(manager.InstantiatePrefab("Incomplete"), uint64_t{0});
    EXPECT_TRUE(scene.objects.empty());
    EXPECT_TRUE(scene.components.empty());
}

TEST(Wave2EditorLauncher_ObjNegativeIndicesAreRelative)
{
    std::vector<uint32_t> indices;
    ASSERT_TRUE(LoadTriangle("-3/1 -2//1 -1/3/1", indices));
    EXPECT_TRUE(indices == std::vector<uint32_t>({0, 1, 2}));
}

TEST(Wave2EditorLauncher_ObjOutOfRangeRejectedBeforeLod)
{
    for (const auto* face : {"1 2 4", "1 2 -4", "1 2 0", "1 2 3x", "1 2 123456789012345678901"})
    {
        std::vector<uint32_t> indices{1};
        EXPECT_FALSE(LoadTriangle(face, indices));
        EXPECT_TRUE(indices.empty());
    }
}

TEST(Wave2EditorLauncher_DatabaseFieldsRoundTrip)
{
    const std::string original = "asset name\\path\r\n\t more";
    const auto encoded = SparkEditor::EscapeAssetDatabaseString(original);
    EXPECT_TRUE(encoded.find_first_of(" \n\r\t") == std::string::npos);
    std::string decoded;
    ASSERT_TRUE(SparkEditor::DecodeAssetDatabaseString(encoded, decoded));
    EXPECT_EQ(decoded, original);
    EXPECT_FALSE(SparkEditor::DecodeAssetDatabaseString("broken\\", decoded));
}

TEST(Wave2EditorLauncher_DatabaseNumbersRequireCompleteFiniteInput)
{
    float scale = 1.0f;
    for (const auto* text : {"", "nan", "inf", "1e9999", "2.0junk"})
        EXPECT_FALSE(SparkEditor::ParseAssetNumber(text, scale));
    EXPECT_EQ(scale, 1.0f);
    uint32_t count = 0;
    EXPECT_FALSE(SparkEditor::ParseAssetNumber("4294967296", count));
    EXPECT_TRUE(SparkEditor::ParseAssetNumber("42", count));
    EXPECT_EQ(count, 42u);
}

#ifdef SPARK_TEST_HAS_IMGUI
// TerrainData.cpp belongs to the optional editor source list in SparkTests.
TEST(Wave2EditorLauncher_SplatmapEdgesNeverWrap)
{
    SparkEditor::TerrainData terrain;
    terrain.splatmapResolution = 2;
    terrain.splatmaps.resize(16);
    terrain.SetSplatmapWeight(0, 1, 0, 91);
    EXPECT_EQ(terrain.GetSplatmapWeight(2, 0, 0), 0);
    terrain.SetSplatmapWeight(2, 0, 0, 1);
    terrain.SetSplatmapWeight(-1, 2, 0, 2);
    terrain.SetSplatmapWeight(1, 0, 4, 3);
    EXPECT_EQ(terrain.GetSplatmapWeight(0, 1, 0), 91);
    EXPECT_EQ(terrain.GetSplatmapWeight(0, -1, 0), 0);
}
#endif

TEST(Wave2EditorLauncher_RemoveWidgetDeletesAllDescendants)
{
    SparkEditor::UIDesignerSystem designer;
    const auto screen = designer.CreateScreen("Test", "HUD");
    using Type = SparkEditor::DesignerWidgetType;
    const auto parent = designer.AddWidget(screen, Type::Panel, "Parent");
    const auto child = designer.AddWidget(screen, Type::Panel, "Child", parent);
    designer.AddWidget(screen, Type::Button, "Grandchild", child);
    const auto sibling = designer.AddWidget(screen, Type::Button, "Sibling");
    ASSERT_TRUE(designer.RemoveWidget(screen, parent));
    const auto* remaining = designer.GetScreen(screen);
    ASSERT_TRUE(remaining != nullptr);
    ASSERT_EQ(remaining->widgets.size(), size_t{2});
    EXPECT_EQ(remaining->widgets.back().widgetId, sibling);
    EXPECT_FALSE(designer.RemoveWidget(screen, remaining->widgets.front().widgetId));
}

TEST(Wave2EditorLauncher_PurgeForgetsLocksGroupsAndSelection)
{
    auto& selection = SparkEditor::SelectionManager::GetInstance();
    selection.Initialize();
    selection.SelectMultiple({11, 12});
    selection.SaveSelectionGroup("both");
    selection.LockEntity(11);
    int removed = 0;
    const auto token = selection.OnSelectionChanged(
        [&](const auto& event)
        {
            if (event.removed == std::vector<SparkEditor::EntityId>{11})
                ++removed;
        });
    selection.PurgeEntity(11);
    selection.PurgeEntity(11);
    EXPECT_EQ(removed, 1);
    EXPECT_FALSE(selection.IsLocked(11));
    selection.RestoreSelectionGroup("both");
    EXPECT_FALSE(selection.IsSelected(11));
    EXPECT_TRUE(selection.IsSelected(12));
    selection.RemoveCallback(token);
    selection.Shutdown();
}

TEST(Wave2EditorLauncher_QuickConnectRejectsCommands)
{
    for (const auto* input : {"host:80\nquit", "host:80\rnext", "a;quit:80", "a b:80", "host:80//", "\"a\":42"})
        EXPECT_FALSE(SparkEditor::LaunchContext::IsValidHostPort(input));
    EXPECT_FALSE(SparkEditor::LaunchContext::IsValidHostPort(std::string_view("a\0x:80", 6)));
}

TEST(Wave2EditorLauncher_QuickConnectValidatesPort)
{
    for (const auto* input : {"host", "host:", ":20", "host:-1", "host:0", "host:65536", "host:12x", "[]:99"})
        EXPECT_FALSE(SparkEditor::LaunchContext::IsValidHostPort(input));
    EXPECT_TRUE(SparkEditor::LaunchContext::IsValidHostPort("a-b.example:1"));
    EXPECT_TRUE(SparkEditor::LaunchContext::IsValidHostPort("[::1]:65535"));
}

TEST(Wave2EditorLauncher_DetachedLaunchReportsExecFailure)
{
    SparkLauncher::LaunchRequest request;
    request.workingDirectory = std::filesystem::current_path();
    request.executable = request.workingDirectory; // A directory can never be executed.
    const auto result = SparkLauncher::LaunchDetached(request);
    ASSERT_FALSE(result.has_value());
    EXPECT_FALSE(result.error().empty());
}

TEST(Wave2EditorLauncher_ProjectMarkerCannotSelectProjectRootEngine)
{
    Wave2LaunchProject fixture;
    ASSERT_TRUE(fixture.Prepare());
    const auto result = fixture.Build(fixture.module);
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(result->executable, fixture.binaries / fixture.engine);
    ASSERT_EQ(result->arguments.size(), size_t{4});
    EXPECT_EQ(result->arguments.front(), std::string("-manifest"));
    EXPECT_TRUE(std::filesystem::is_regular_file(std::filesystem::u8path(result->arguments[1])));
}

TEST(Wave2EditorLauncher_AbsoluteModuleRejectedEvenInsideProject)
{
    Wave2LaunchProject fixture;
    ASSERT_TRUE(fixture.Prepare());
    const auto path = fixture.project.parent_path() / fixture.module;
    const auto result = fixture.Build(SparkLauncher::PathToUtf8(path));
    ASSERT_FALSE(result.has_value());
    EXPECT_TRUE(result.error().contains("relative"));
}

TEST(Wave2EditorLauncher_PackageCannotValidateAgainstADifferentModulePath)
{
    Wave2LaunchProject fixture;
    ASSERT_TRUE(fixture.Prepare());
    const auto package = fixture.project.parent_path() / "Build" / "Output";
    std::filesystem::create_directories(package);
    for (const auto& path : {package / fixture.engine, package / fixture.module,
                             package / (std::string(fixture.module) + ".sparkabi"), package / "manifest.json"})
    {
        ASSERT_TRUE(std::ofstream(path) << "{}");
    }
    const auto writePackage = [&](const std::string& declaration)
    { std::ofstream(package / "spark.modules.json") << R"({"modules":[{"path":")" << declaration << R"("}]})"; };
    writePackage(std::string("missing/") + fixture.module);
    EXPECT_FALSE(fixture.Build("Unavailable.dll").has_value());
    writePackage(fixture.module);
    ASSERT_TRUE(fixture.Build("Unavailable.dll").has_value());
}
