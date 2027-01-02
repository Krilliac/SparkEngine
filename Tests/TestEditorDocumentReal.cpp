/**
 * @file TestEditorDocumentReal.cpp
 * @brief EDT-210: the editor's document-level undo commands, driven through the
 *        production SparkEditor::EditorDocument that EditorUI forwards to.
 *
 * Create (every GameObject-menu kind), delete and applied-edit recording each
 * record exactly one CommandHistory entry whose undo reproduces the prior
 * SerializeWorld snapshot byte for byte and whose redo reproduces the
 * post-mutation snapshot byte for byte.
 */

#include "TestFramework.h"

#include "CommandHistory.h"
#include "Core/EditorDocument.h"
#include "Fixtures/ScopedEditorProfile.h"
#include "Panels/InspectorWorldAssetDrop.h"
#include "Panels/UndoHistoryCheckpoints.h"
#include "SceneManager/ReflectedSceneSerializer.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

namespace
{
    Spark::Editor::CommandHistory& History()
    {
        return Spark::Editor::CommandHistory::GetInstance();
    }

    /// Every name the editor's GameObject menus, palette and placement panel pass to CreateDocumentEntity.
    const std::vector<std::string>& MenuEntityNames()
    {
        static const std::vector<std::string> names = {
            "Empty",
            "Cube",
            "Sphere",
            "Cylinder",
            "Plane",
            "Camera",
            "Directional Light",
            "Point Light",
            "Spot Light",
            "Sprite",
            "Animated Sprite",
            "Tilemap",
            "Camera 2D",
            "Parallax Background",
            "Nine-Slice Sprite",
            "Trigger Volume",
            "Post-Process Volume",
            "Fog Volume",
            "Audio Reverb Zone",
            "Wind Zone",
            "Cinematic Trigger",
            "Area Boundary",
            "Reflection Probe",
            "Light Probe",
            "Water Plane",
            "Spawn Point",
            "FPS Spawn Point",
            "NavMesh Obstacle",
            "Occluder",
            "Billboard",
            "Destructible",
            "Dialogue Trigger",
            "Physics Joint",
            "Character Controller",
            "Vehicle",
            "Cover Point",
            "Tactical Point",
            "Nav Region",
            "Nav Link",
            "Skybox",
            "Trail Renderer",
            "Text 3D",
            "Foliage Volume",
            "Ragdoll",
            "Soft Body",
            "Constant Force",
            "Force Region",
            "Buoyancy Volume",
            "Spring Arm",
        };
        return names;
    }

    /// A document with one authored entity, so snapshots are never trivially empty.
    ::EntityID SeedDocument(SparkEditor::EditorDocument& document)
    {
        auto world = std::make_unique<::World>();
        const ::EntityID crate = world->CreateEntity("Crate");
        world->AddComponent<::Transform>(crate).position = {1.0f, 2.0f, 3.0f};
        document.ReplaceWorld(std::move(world));
        return crate;
    }

    struct CheckpointFixture
    {
        SparkEditor::EditorDocument document;
        SparkEditor::UndoHistoryCheckpoints checkpoints;
        ::EntityID crate;

        CheckpointFixture()
        {
            History().Clear();
            crate = SeedDocument(document);
            checkpoints.SetDocument(&document);
        }

        ~CheckpointFixture()
        {
            if (History().IsTransientSessionActive())
                History().RollbackTransientSession();
            document.CloseDocument();
        }
    };

    namespace fs = std::filesystem;
    using SparkEditor::AssetDropResult;
    using SparkEditor::FindMissingWorldAssets;

    struct RelinkFixture
    {
        SparkEditor::Testing::IsolatedProjectManager profile;
        const fs::path root = fs::canonical(profile.ProfileDirectory()) / "Project";
        SparkEditor::EditorDocument document;
        ::EntityID crate;
        size_t snapshots = 0;

        RelinkFixture()
        {
            fs::create_directories(root / "Assets");
            std::ofstream(root / "Assets/Crate.obj") << "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n";
            std::ofstream(root / "Assets/Wood.json") << R"({"shader":"PBR"})";
            History().Clear();
            crate = SeedDocument(document);
            auto& renderer = document.GetWorld()->AddComponent<::MeshRenderer>(crate);
            renderer.meshPath = "Assets/Lost/Crate.obj";
            renderer.materialPath = "Assets/Wood.json";
            document.SetSelectedEntity(crate);
            document.MarkSaved();
        }

        ~RelinkFixture() { document.CloseDocument(); }

        AssetDropResult Relink(const SparkEditor::MissingWorldAsset& issue, const std::string& replacement)
        {
            return SparkEditor::RelinkWorldAsset(
                *document.GetWorld(), root, issue, replacement,
                [&]()
                {
                    ++snapshots;
                    return document.Capture();
                },
                [&](const std::string& before, const std::string& label)
                { return document.RecordApplied(before, label); });
        }
    };
} // namespace

TEST(Wave36Editing_RelinkRepairsOnlyTheMissingMeshAsOneUndoableEdit)
{
    RelinkFixture f;
    auto& world = *f.document.GetWorld();
    bool complete = false;
    const auto before = f.document.Capture();
    const auto issues = FindMissingWorldAssets(world, f.root, &complete);
    ASSERT_TRUE(complete);
    ASSERT_EQ(issues.size(), 1u);
    const auto& issue = issues.front();
    EXPECT_TRUE(issue.entity == f.crate);
    EXPECT_TRUE(issue.kind == SparkEditor::EditorAssetKind::Mesh);
    EXPECT_EQ(issue.field, std::string("meshPath"));
    EXPECT_EQ(issue.reference, std::string("Assets/Lost/Crate.obj"));
    EXPECT_TRUE(issue.document == &world);
    EXPECT_TRUE(issue.projectRoot == f.root);
    ASSERT_TRUE(f.Relink(issue, "Assets/Crate.obj") == AssetDropResult::Applied);
    EXPECT_EQ(f.snapshots, 1u);
    EXPECT_EQ(History().UndoCount(), 1u);
    EXPECT_TRUE(f.document.IsDirty());
    const auto* renderer = world.GetComponent<::MeshRenderer>(f.crate);
    ASSERT_TRUE(renderer != nullptr);
    EXPECT_EQ(renderer->meshPath, std::string("Assets/Crate.obj"));
    EXPECT_EQ(renderer->materialPath, std::string("Assets/Wood.json"));
    const auto repaired = f.document.Capture();
    EXPECT_TRUE(FindMissingWorldAssets(world, f.root, &complete).empty());
    EXPECT_TRUE(complete);
    ASSERT_TRUE(History().Undo());
    EXPECT_TRUE(f.document.Capture() == before);
    EXPECT_EQ(FindMissingWorldAssets(world, f.root).size(), 1u);
    ASSERT_TRUE(History().Redo());
    EXPECT_TRUE(f.document.Capture() == repaired);
    EXPECT_TRUE(FindMissingWorldAssets(world, f.root).empty());
}

TEST(Wave36Editing_RelinkRejectsWrongKindOutsideMissingAndStaleChoicesBeforeSnapshot)
{
    RelinkFixture f;
    auto& world = *f.document.GetWorld();
    const auto issues = FindMissingWorldAssets(world, f.root);
    ASSERT_EQ(issues.size(), 1u);
    const auto& issue = issues.front();
    const auto before = f.document.Capture();
    std::ofstream(f.root.parent_path() / "Outside.obj") << "outside";
    ASSERT_TRUE(fs::is_regular_file(f.root / "Assets/../../Outside.obj"));
    ASSERT_TRUE(fs::is_regular_file(f.root / "Assets/Wood.json"));
    EXPECT_TRUE(f.Relink(issue, "Assets/Wood.json") == AssetDropResult::Rejected);
    EXPECT_TRUE(f.Relink(issue, "Assets/../../Outside.obj") == AssetDropResult::Rejected);
    EXPECT_TRUE(f.Relink(issue, "Assets/NotThere.obj") == AssetDropResult::Rejected);
    EXPECT_TRUE(f.document.Capture() == before);

    // A later Inspector edit and a file restored on disk independently invalidate the old report.
    world.GetComponent<::MeshRenderer>(f.crate)->meshPath = "Assets/Lost/Other.obj";
    const auto edited = f.document.Capture();
    EXPECT_TRUE(f.Relink(issue, "Assets/Crate.obj") == AssetDropResult::Rejected);
    EXPECT_TRUE(f.document.Capture() == edited);
    world.GetComponent<::MeshRenderer>(f.crate)->meshPath = issue.reference;
    fs::create_directory(f.root / "Assets/Lost");
    fs::copy_file(f.root / "Assets/Crate.obj", f.root / issue.reference);
    EXPECT_TRUE(f.Relink(issue, "Assets/Crate.obj") == AssetDropResult::Rejected);
    EXPECT_TRUE(f.document.Capture() == before);
    world.DestroyEntity(f.crate);
    EXPECT_TRUE(f.Relink(issue, "Assets/Crate.obj") == AssetDropResult::NoComponent);
    EXPECT_EQ(f.snapshots, 0u);
    EXPECT_EQ(History().UndoCount(), 0u);
}

TEST(Wave36Editing_RelinkReportsSharedMaterialPerEntityAndRejectsForeignWorld)
{
    RelinkFixture f;
    auto& world = *f.document.GetWorld();
    const auto other = world.CreateEntity("Other");
    world.AddComponent<::MeshRenderer>(other);
    for (const auto entity : {f.crate, other})
    {
        auto* renderer = world.GetComponent<::MeshRenderer>(entity);
        renderer->meshPath = "Assets/Crate.obj";
        renderer->materialPath = "Assets/Missing.json";
    }
    const auto issues = FindMissingWorldAssets(world, f.root);
    ASSERT_EQ(issues.size(), 2u);
    EXPECT_TRUE(issues.front().entity != issues.back().entity);
    for (const auto& issue : issues)
    {
        EXPECT_TRUE(issue.kind == SparkEditor::EditorAssetKind::Material);
        EXPECT_EQ(issue.field, std::string("materialPath"));
        EXPECT_EQ(issue.reference, std::string("Assets/Missing.json"));
    }
    ::World foreign;
    const auto alias = foreign.CreateEntity("Crate");
    ASSERT_TRUE(alias == f.crate);
    foreign.AddComponent<::MeshRenderer>(alias).materialPath = "Assets/Missing.json";
    const auto foreignIssues = FindMissingWorldAssets(foreign, f.root);
    ASSERT_EQ(foreignIssues.size(), 1u);
    EXPECT_TRUE(f.Relink(foreignIssues.front(), "Assets/Wood.json") == AssetDropResult::Rejected);
    EXPECT_EQ(f.snapshots, 0u);
    const auto before = f.document.Capture();
    ASSERT_TRUE(f.Relink(issues.front(), "Assets/Wood.json") == AssetDropResult::Applied);
    const auto remaining = FindMissingWorldAssets(world, f.root);
    ASSERT_EQ(remaining.size(), 1u);
    EXPECT_TRUE(remaining.front().entity == issues.back().entity);
    ASSERT_TRUE(History().Undo());
    EXPECT_TRUE(f.document.Capture() == before);
}

TEST(Wave36Editing_CheckpointRestoresSceneAndOrderedSelectionInOneUndoStep)
{
    CheckpointFixture f;
    const auto other = f.document.GetWorld()->CreateEntity("Other");
    const std::vector<::EntityID> savedSelection{other, f.crate};
    f.document.SetSelectedEntities(savedSelection);
    f.document.MarkSaved();
    const auto saved = f.document.Capture();
    ASSERT_TRUE(f.checkpoints.Capture("  Staging  "));
    ASSERT_EQ(f.checkpoints.Count(), 1u);
    EXPECT_EQ(f.checkpoints.Name(0), std::string("Staging"));
    EXPECT_FALSE(f.checkpoints.Capture("Staging"));
    EXPECT_FALSE(f.document.IsDirty());
    EXPECT_EQ(History().UndoCount(), 0u);

    f.document.GetWorld()->GetComponent<::Transform>(f.crate)->position.x = 9.0f;
    f.document.SetSelectedEntity(other);
    const auto edited = f.document.Capture();
    ASSERT_TRUE(f.document.RecordApplied(saved, "Move crate"));
    ASSERT_TRUE(f.checkpoints.Compare(0));
    EXPECT_EQ(f.checkpoints.ChangeCount(), 1u);
    ASSERT_EQ(f.checkpoints.Changes().size(), 1u);
    const auto& change = f.checkpoints.Changes().front();
    EXPECT_STR_CONTAINS(change.entity, "Crate");
    EXPECT_EQ(change.field, std::string("Transform.position"));
    EXPECT_TRUE(change.before.starts_with("1"));
    EXPECT_TRUE(change.after.starts_with("9"));
    ASSERT_EQ(History().UndoCount(), 1u);
    ASSERT_TRUE(f.checkpoints.Restore(0, true));
    EXPECT_EQ(History().UndoCount(), 2u);
    EXPECT_TRUE(f.document.Capture() == saved);
    EXPECT_TRUE(f.document.GetSelectedEntities() == savedSelection);
    EXPECT_TRUE(f.document.GetSelectedEntity() == f.crate);
    EXPECT_FALSE(f.checkpoints.HasPreview(0));

    // History owns the restore images even if the named checkpoint is removed.
    ASSERT_TRUE(f.checkpoints.Remove(0));
    ASSERT_TRUE(History().Undo());
    EXPECT_TRUE(f.document.Capture() == edited);
    EXPECT_TRUE(f.document.GetSelectedEntities() == std::vector<::EntityID>{other});
    ASSERT_TRUE(History().Redo());
    EXPECT_TRUE(f.document.Capture() == saved);
    EXPECT_TRUE(f.document.GetSelectedEntities() == savedSelection);
}

TEST(Wave36Editing_CheckpointRejectsStaleConfirmationForDirectEditsAndHistoryChanges)
{
    CheckpointFixture f;
    ASSERT_TRUE(f.checkpoints.Capture("Before"));
    f.document.GetWorld()->GetComponent<::Transform>(f.crate)->position.y = 7.0f;
    ASSERT_TRUE(f.checkpoints.Compare(0));
    ASSERT_TRUE(f.checkpoints.HasPreview(0));
    const auto sequence = History().GetEditSequence();
    f.document.GetWorld()->GetComponent<::Transform>(f.crate)->position.y = 8.0f;
    const auto current = f.document.Capture();
    ASSERT_EQ(History().GetEditSequence(), sequence);
    EXPECT_FALSE(f.checkpoints.Restore(0, true));
    EXPECT_FALSE(f.checkpoints.HasPreview(0));
    EXPECT_TRUE(f.document.Capture() == current);
    EXPECT_EQ(History().UndoCount(), 0u);

    // The scene bytes match after undo, but the approval predates a command.
    ASSERT_TRUE(f.checkpoints.Compare(0));
    ASSERT_TRUE(f.document.CreateEntity("Cube"));
    ASSERT_TRUE(History().Undo());
    ASSERT_TRUE(f.document.Capture() == current);
    EXPECT_FALSE(f.checkpoints.HasPreview(0));
    EXPECT_FALSE(f.checkpoints.Restore(0, true));
    EXPECT_TRUE(f.document.Capture() == current);
    ASSERT_TRUE(f.checkpoints.Capture("Current"));
    EXPECT_EQ(History().RedoCount(), 1u);
    ASSERT_TRUE(History().Redo());
    EXPECT_EQ(f.document.GetWorld()->GetEntityCount(), 2u);
}

TEST(Wave36Editing_CheckpointsRespectTransientSessionAndDocumentLifetime)
{
    CheckpointFixture f;
    ASSERT_TRUE(f.checkpoints.Capture("Original"));
    f.document.GetWorld()->GetComponent<::Transform>(f.crate)->position.z = 10.0f;
    const auto current = f.document.Capture();
    ASSERT_TRUE(History().BeginTransientSession());
    EXPECT_FALSE(f.checkpoints.Restore(0));
    EXPECT_FALSE(f.checkpoints.Capture("Preview"));
    EXPECT_FALSE(f.checkpoints.Compare(0));
    EXPECT_FALSE(f.checkpoints.Remove(0));
    EXPECT_TRUE(f.document.Capture() == current);
    ASSERT_TRUE(History().RollbackTransientSession());
    EXPECT_FALSE(f.checkpoints.SetDocument(&f.document));
    ASSERT_TRUE(f.checkpoints.Compare(0));
    ASSERT_TRUE(f.checkpoints.HasPreview(0));
    f.document.NewScene();
    EXPECT_FALSE(f.checkpoints.Restore(0, true));
    EXPECT_TRUE(f.checkpoints.SetDocument(&f.document));
    EXPECT_EQ(f.checkpoints.Count(), 0u);
    EXPECT_TRUE(f.checkpoints.Changes().empty());
    EXPECT_FALSE(f.checkpoints.HasPreview(0));
    ASSERT_TRUE(f.checkpoints.Capture("New"));
    EXPECT_TRUE(f.checkpoints.SetDocument(nullptr));
    EXPECT_FALSE(f.checkpoints.Capture("Closed"));
    EXPECT_EQ(f.checkpoints.Count(), 0u);
}

TEST(EditorUndo_Document_CreateEveryMenuTypeRoundTrips)
{
    History().Clear();
    SparkEditor::EditorDocument document;
    SeedDocument(document);

    for (const std::string& name : MenuEntityNames())
    {
        History().Clear();
        const std::string before = document.Capture();

        const bool created = document.CreateEntity(name);
        if (!created)
            std::printf("  CreateEntity refused menu kind '%s'\n", name.c_str());
        ASSERT_TRUE(created);
        EXPECT_EQ(History().UndoCount(), static_cast<size_t>(1));
        const std::string after = document.Capture();
        EXPECT_TRUE(after != before);
        const ::EntityID createdEntity = document.GetSelectedEntity();
        EXPECT_TRUE(createdEntity != entt::null);
        if (name == "Spawn Point" || name == "FPS Spawn Point")
        {
            const auto* spawn = document.GetWorld()->GetComponent<SpawnPointComponent>(createdEntity);
            ASSERT_TRUE(spawn != nullptr);
            EXPECT_EQ(spawn->spawnRadius, name == "Spawn Point" ? 1.0f : 0.0f);
            EXPECT_EQ(spawn->respawnDelay, name == "Spawn Point" ? 5.0f : 0.0f);
        }

        ASSERT_TRUE(History().Undo());
        EXPECT_TRUE(document.Capture() == before);

        ASSERT_TRUE(History().Redo());
        EXPECT_TRUE(document.Capture() == after);
        EXPECT_TRUE(document.GetSelectedEntity() == createdEntity);
    }

    History().Clear();
}

TEST(EditorUndo_Document_UnsupportedTypeLeavesNoEntityAndNoHistory)
{
    History().Clear();
    SparkEditor::EditorDocument document;
    SeedDocument(document);
    const std::string before = document.Capture();
    const size_t entityCount = document.GetWorld()->GetEntityCount();

    EXPECT_FALSE(document.CreateEntity("Not A Menu Entry"));
    EXPECT_EQ(History().UndoCount(), static_cast<size_t>(0));
    EXPECT_EQ(document.GetWorld()->GetEntityCount(), entityCount);
    EXPECT_TRUE(document.Capture() == before);

    History().Clear();
}

TEST(EditorUndo_Document_DeleteRoundTripsAndRestoresSelection)
{
    History().Clear();
    SparkEditor::EditorDocument document;
    SeedDocument(document);
    ASSERT_TRUE(document.CreateEntity("Point Light"));
    const ::EntityID light = document.GetSelectedEntity();
    ASSERT_TRUE(light != entt::null);
    History().Clear();

    // Nothing selected: nothing to delete, nothing recorded.
    document.SetSelectedEntity(entt::null);
    EXPECT_FALSE(document.DeleteSelected());
    EXPECT_EQ(History().UndoCount(), static_cast<size_t>(0));

    document.SetSelectedEntity(light);
    const std::string before = document.Capture();
    ASSERT_TRUE(document.DeleteSelected());
    const std::string after = document.Capture();
    EXPECT_EQ(History().UndoCount(), static_cast<size_t>(1));
    EXPECT_FALSE(document.GetWorld()->GetRegistry().valid(light));
    EXPECT_TRUE(document.GetSelectedEntity() == entt::null);

    ASSERT_TRUE(History().Undo());
    EXPECT_TRUE(document.Capture() == before);
    EXPECT_TRUE(document.GetSelectedEntity() == light);

    ASSERT_TRUE(History().Redo());
    EXPECT_TRUE(document.Capture() == after);
    EXPECT_TRUE(document.GetSelectedEntity() == entt::null);

    History().Clear();
}

TEST(EditorUndo_Document_RecordAppliedUnchangedIsNoop)
{
    History().Clear();
    SparkEditor::EditorDocument document;
    const ::EntityID crate = SeedDocument(document);
    std::vector<std::string> recorded;
    document.SetHooks([&recorded](const std::string& description) { recorded.push_back(description); }, {});

    const std::string before = document.Capture();
    EXPECT_FALSE(document.RecordApplied(before, "Edit Nothing"));
    EXPECT_FALSE(document.RecordApplied(std::string{}, "Edit Without Baseline"));
    EXPECT_EQ(History().UndoCount(), static_cast<size_t>(0));
    EXPECT_TRUE(recorded.empty());

    // The Inspector commit path: the edit is applied first, then recorded.
    document.GetWorld()->GetComponent<::Transform>(crate)->position.y = 9.0f;
    const std::string after = document.Capture();
    ASSERT_TRUE(document.RecordApplied(before, "Edit Transform"));
    EXPECT_EQ(History().UndoCount(), static_cast<size_t>(1));
    ASSERT_EQ(recorded.size(), static_cast<size_t>(1));
    EXPECT_EQ(recorded.front(), std::string("Edit Transform"));

    ASSERT_TRUE(History().Undo());
    EXPECT_TRUE(document.Capture() == before);
    ASSERT_TRUE(History().Redo());
    EXPECT_TRUE(document.Capture() == after);

    History().Clear();
}

TEST(EditorUndo_Document_RestoreRejectsMalformedSnapshot)
{
    History().Clear();
    SparkEditor::EditorDocument document;
    EXPECT_FALSE(document.Restore(std::string("{}"), entt::null)); // no World yet

    SeedDocument(document);
    int restoredCalls = 0;
    document.SetHooks({}, [&restoredCalls]() { ++restoredCalls; });
    const ::World* worldBefore = document.GetWorld();
    const std::string before = document.Capture();

    EXPECT_FALSE(document.Restore(std::string("{ not json"), entt::null));
    EXPECT_EQ(restoredCalls, 0);
    EXPECT_TRUE(document.GetWorld() == worldBefore);
    EXPECT_TRUE(document.Capture() == before);

    // A well-formed snapshot restores in place and keeps the World's address.
    EXPECT_TRUE(document.Restore(before, entt::null));
    EXPECT_EQ(restoredCalls, 1);
    EXPECT_TRUE(document.GetWorld() == worldBefore);
    EXPECT_TRUE(document.Capture() == before);

    History().Clear();
}

#include "Core/VisualScriptAttachment.h"
#include "Panels/VisualScriptDocument.h"
#include "Panels/VisualScriptStarters.h"
#include "Prefabs/PrefabAuthoring.h"

#include <iterator>

TEST(Wave38UX_AttachRequiresSelectionAndPreservesAnExistingScript)
{
    CheckpointFixture f;
    auto& doc = f.document;
    const auto before = doc.Capture();
    std::string error;
    EXPECT_FALSE(SparkEditor::AttachVisualScript(doc, "VS_Move", "Assets/Scripts/VS_Move.as", error));
    EXPECT_FALSE(error.empty());
    EXPECT_TRUE(doc.GetSelectedEntity() == entt::null);
    EXPECT_TRUE(doc.Capture() == before);
    EXPECT_EQ(History().UndoCount(), 0u);

    doc.SetSelectedEntity(f.crate);
    auto& original = doc.GetWorld()->AddComponent<::Script>(f.crate);
    original.className = "HandWritten";
    original.moduleName = "Gameplay";
    original.scriptPath = "Assets/Scripts/HandWritten.as";
    original.enabled = false;
    doc.MarkSaved();
    const auto authored = doc.Capture();
    ASSERT_TRUE(authored != before);
    error.clear();
    EXPECT_FALSE(SparkEditor::AttachVisualScript(doc, "VS_Move", "Assets/Scripts/VS_Move.as", error));
    EXPECT_FALSE(error.empty());
    EXPECT_TRUE(doc.Capture() == authored);
    EXPECT_TRUE(doc.GetSelectedEntity() == f.crate);
    EXPECT_FALSE(doc.IsDirty());
    EXPECT_EQ(History().UndoCount(), 0u);
}

TEST(Wave38UX_AttachIsIdempotentAndRestoresTheSelectedEntity)
{
    CheckpointFixture f;
    auto& doc = f.document;
    doc.SetSelectedEntity(f.crate);
    doc.MarkSaved();
    const auto before = doc.Capture();
    std::string error;
    const auto attach = [&]()
    { return SparkEditor::AttachVisualScript(doc, "VS_Move", "Assets/Scripts/VS_Move.as", error); };
    ASSERT_TRUE(attach());
    const auto* script = doc.GetWorld()->GetComponent<::Script>(f.crate);
    ASSERT_TRUE(script != nullptr);
    EXPECT_EQ(script->className, std::string("VS_Move"));
    EXPECT_EQ(script->moduleName, std::string("VS_Move"));
    EXPECT_EQ(script->scriptPath, std::string("Assets/Scripts/VS_Move.as"));
    EXPECT_TRUE(script->enabled);
    EXPECT_FALSE(script->started);
    EXPECT_TRUE(doc.IsDirty());
    const auto attached = doc.Capture();
    ASSERT_TRUE(attached != before);
    ASSERT_TRUE(attach());
    EXPECT_TRUE(doc.Capture() == attached);
    EXPECT_TRUE(doc.GetSelectedEntity() == f.crate);
    ASSERT_EQ(History().UndoCount(), 1u);

    doc.ClearSelection();
    ASSERT_TRUE(History().Undo());
    EXPECT_TRUE(doc.Capture() == before);
    EXPECT_TRUE(doc.GetWorld()->GetComponent<::Script>(f.crate) == nullptr);
    EXPECT_TRUE(doc.GetSelectedEntity() == f.crate);
    EXPECT_FALSE(doc.IsDirty());
    doc.ClearSelection();
    ASSERT_TRUE(History().Redo());
    EXPECT_TRUE(doc.Capture() == attached);
    EXPECT_TRUE(doc.GetSelectedEntity() == f.crate);
    EXPECT_TRUE(doc.IsDirty());
}

TEST(Wave38UX_PrefabSaveNeverReplacesLoadedOrUnloadedFiles)
{
    SparkEditor::Testing::IsolatedProjectManager profile;
    const auto directory = fs::canonical(profile.ProfileDirectory()) / "Project With Spaces" / "Prefabs";
    fs::create_directories(directory);
    SparkEditor::PrefabManager manager;
    manager.SetProjectPrefabDirectory(directory);
    CheckpointFixture f;
    auto& doc = f.document;
    std::string error;
    const auto save = [&](SparkEditor::PrefabManager& library)
    { return SparkEditor::PrefabTools::SaveSelection(library, doc, "Supply Box", error); };
    EXPECT_FALSE(save(manager));
    EXPECT_FALSE(error.empty());
    EXPECT_TRUE(fs::is_empty(directory));

    doc.SetSelectedEntity(f.crate);
    doc.MarkSaved();
    const auto before = doc.Capture();
    ASSERT_TRUE(save(manager));
    const auto file = directory / "Supply Box.sparkprefab";
    const auto readBytes = [&]()
    {
        std::ifstream input(file, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
    };
    const auto bytes = readBytes();
    ASSERT_FALSE(bytes.empty());
    EXPECT_TRUE(doc.Capture() == before);
    EXPECT_FALSE(doc.IsDirty());
    EXPECT_TRUE(doc.GetSelectedEntity() == f.crate);

    // Different source bytes expose a silent overwrite even when the API returns false.
    doc.GetWorld()->GetComponent<::Transform>(f.crate)->position.x = 91.0f;
    const auto edited = doc.Capture();
    EXPECT_FALSE(save(manager));
    EXPECT_FALSE(error.empty());
    EXPECT_TRUE(readBytes() == bytes);
    SparkEditor::PrefabManager unopened;
    unopened.SetProjectPrefabDirectory(directory);
    error.clear();
    EXPECT_FALSE(save(unopened));
    EXPECT_FALSE(error.empty());
    EXPECT_TRUE(unopened.GetPrefab("Supply Box") == nullptr);
    EXPECT_TRUE(readBytes() == bytes);
    EXPECT_TRUE(doc.Capture() == edited);
    EXPECT_EQ(History().UndoCount(), 0u);
}

TEST(Wave38UX_PrefabSwitchPreservesUnsavedEdits)
{
    SparkEditor::Testing::IsolatedProjectManager profile;
    const auto root = fs::canonical(profile.ProfileDirectory());
    const auto first = root / "First" / "Prefabs";
    const auto second = root / "Second" / "Prefabs";
    fs::create_directories(first);
    fs::create_directories(second);
    CheckpointFixture f;
    f.document.SetSelectedEntity(f.crate);
    SparkEditor::PrefabManager manager;
    manager.SetProjectPrefabDirectory(first);
    std::string error;
    ASSERT_TRUE(SparkEditor::PrefabTools::SaveSelection(manager, f.document, "Box", error));
    fs::copy_file(first / "Box.sparkprefab", second / "Box.sparkprefab");
    auto* box = manager.GetPrefab("Box");
    ASSERT_TRUE(box != nullptr);
    box->SetModified(true);
    for (const auto& directory : {second, first})
    {
        manager.SetProjectPrefabDirectory({});
        manager.SetProjectPrefabDirectory(directory);
        std::vector<std::string> errors;
        EXPECT_EQ(manager.LoadProjectPrefabs(errors), 0u);
        ASSERT_FALSE(errors.empty());
        EXPECT_STR_CONTAINS(errors.front(), "unsaved edits");
        ASSERT_TRUE(manager.GetPrefab("Box") == box);
        EXPECT_TRUE(box->IsModified());
        if (directory == second)
            EXPECT_FALSE(manager.SavePrefab("Box"));
    }
    ASSERT_TRUE(manager.SavePrefab("Box"));
    EXPECT_FALSE(box->IsModified());
    const auto other = f.document.GetWorld()->CreateEntity("Other");
    ASSERT_TRUE(f.document.AddToSelection(other));
    ASSERT_EQ(f.document.GetSelectionCount(), 2u);
    EXPECT_FALSE(SparkEditor::PrefabTools::Instantiate(manager, f.document, "Box", error));
    EXPECT_EQ(f.document.GetSelectionCount(), 2u);
}

TEST(Wave40UX_BuiltinPrefabsAreCleanUntilEdited)
{
    SparkEditor::PrefabManager library;
    ASSERT_TRUE(library.Initialize());
    for (const char* name : {"FPS Player", "Point Light", "Weapon Pickup", "Crate"})
    {
        const auto* prefab = library.GetPrefab(name);
        ASSERT_TRUE(prefab != nullptr);
        EXPECT_FALSE(prefab->IsModified());
    }
    auto* draft = library.CreateEmptyPrefab("New Box");
    ASSERT_TRUE(draft != nullptr);
    EXPECT_TRUE(draft->IsModified());
}

TEST(Wave40UX_ConfirmedProjectOpenReplacesDirtySameNamePrefabAndInstances)
{
    SparkEditor::Testing::IsolatedProjectManager profile;
    const auto root = fs::canonical(profile.ProfileDirectory());
    const auto first = root / "First" / "Prefabs";
    const auto second = root / "Second" / "Prefabs";
    fs::create_directories(first);
    fs::create_directories(second);
    SparkEditor::PrefabManager library;
    library.SetProjectPrefabDirectory(first);
    ASSERT_TRUE(library.CreateEmptyPrefab("Box") != nullptr);
    ASSERT_TRUE(library.SavePrefab("Box"));
    ASSERT_TRUE(fs::copy_file(first / "Box.sparkprefab", second / "Box.sparkprefab"));

    // Exercise a project switch followed by a reopen of that same project.
    for (int open = 0; open < 2; ++open)
    {
        auto* previous = library.GetPrefab("Box");
        ASSERT_TRUE(previous != nullptr);
        previous->SetModified(true);
        ASSERT_TRUE(library.CreateEmptyPrefab("Local draft") != nullptr);
        library.RegisterInstance(42, "Box");
        ASSERT_EQ(library.GetInstances("Box").size(), 1u);

        std::vector<std::string> diagnostics;
        ASSERT_EQ(library.OpenProjectPrefabs(second, diagnostics), 1u);
        EXPECT_TRUE(diagnostics.empty());
        EXPECT_TRUE(library.GetInstances("Box").empty());
        EXPECT_TRUE(library.GetPrefab("Local draft") == nullptr);
        const auto* loaded = library.GetPrefab("Box");
        ASSERT_TRUE(loaded != nullptr);
        EXPECT_FALSE(loaded->IsModified());
        EXPECT_TRUE(fs::equivalent(Spark::FileUtils::PathFromUtf8(loaded->GetFilePath()), second / "Box.sparkprefab"));
    }
}

TEST(Wave40UX_NewGraphDropsPreviousProjectAndFileOwnership)
{
    SparkEditor::Testing::IsolatedProjectManager profile;
    const auto root = fs::canonical(profile.ProfileDirectory());
    const auto first = root / "First";
    const auto second = root / "Second";
    fs::create_directories(first);
    fs::create_directories(second);
    SparkEditor::VisualScriptDocument document;
    auto draft = document.NewGraph(SparkEditor::VisualScriptStarter::MoveOnKey);
    ASSERT_FALSE(draft.nodes.empty());
    ASSERT_TRUE(document.Save(first, draft, false).has_value());
    EXPECT_FALSE(document.Save(second, draft, false).has_value());

    auto blank = document.NewGraph(SparkEditor::VisualScriptStarter::Blank);
    EXPECT_TRUE(blank.nodes.empty());
    EXPECT_TRUE(blank.connections.empty());
    EXPECT_FALSE(document.Save(first, draft, false).has_value()); // Existing file requires an explicit load.
    ASSERT_TRUE(document.Save(second, draft, false).has_value());
    ASSERT_TRUE(document.Load(first, draft.className).has_value());
}

TEST(Wave38UX_ReopenedCubePrefabMakesIndependentUndoableInstances)
{
    SparkEditor::Testing::IsolatedProjectManager profile;
    const auto directory = fs::canonical(profile.ProfileDirectory()) / "Project With Spaces" / "Prefabs";
    fs::create_directories(directory.parent_path());
    CheckpointFixture f;
    auto& doc = f.document;
    auto& world = *doc.GetWorld();
    std::string error;
    {
        SparkEditor::PrefabManager writer;
        writer.SetProjectPrefabDirectory(directory);
        ASSERT_TRUE(doc.CreateEntity("Cube"));
        auto* source = world.GetComponent<::Transform>(doc.GetSelectedEntity());
        ASSERT_TRUE(source != nullptr);
        source->position = {7.0f, -3.0f, 4.0f};
        source->rotation = {15.0f, -30.0f, 20.0f};
        source->scale = {2.0f, 0.5f, 3.0f};
        ASSERT_TRUE(SparkEditor::PrefabTools::SaveSelection(writer, doc, "Block", error));
        ASSERT_TRUE(fs::is_regular_file(directory / "Block.sparkprefab"));
        ASSERT_EQ(History().UndoCount(), 1u);
        ASSERT_TRUE(History().Undo()); // remove the source cube, leaving only the original crate
    }
    SparkEditor::PrefabManager library;
    library.SetProjectPrefabDirectory(directory);
    std::vector<std::string> diagnostics;
    ASSERT_EQ(library.LoadProjectPrefabs(diagnostics), 1u);
    EXPECT_TRUE(diagnostics.empty());
    ASSERT_TRUE(library.GetPrefab("Block") != nullptr);
    doc.SetSelectedEntity(f.crate);
    doc.MarkSaved();
    const auto before = doc.Capture();
    const auto insert = [&]()
    {
        ASSERT_TRUE(SparkEditor::PrefabTools::Instantiate(library, doc, "Block", error));
        const auto id = doc.GetSelectedEntity();
        ASSERT_TRUE(id != entt::null && id != f.crate);
        const auto* mesh = world.GetComponent<::MeshRenderer>(id);
        ASSERT_TRUE(mesh != nullptr);
        EXPECT_EQ(mesh->meshPath, std::string("__spark_primitive_Cube.obj"));
        const auto* transform = world.GetComponent<::Transform>(id);
        ASSERT_TRUE(transform != nullptr);
        EXPECT_EQ(transform->position.x, 7.0f);
        EXPECT_EQ(transform->position.y, -3.0f);
        EXPECT_EQ(transform->position.z, 4.0f);
        EXPECT_NEAR(transform->rotation.x, 15.0f, 0.001f);
        EXPECT_NEAR(transform->rotation.y, -30.0f, 0.001f);
        EXPECT_NEAR(transform->rotation.z, 20.0f, 0.001f);
        EXPECT_EQ(transform->scale.x, 2.0f);
        EXPECT_EQ(transform->scale.y, 0.5f);
        EXPECT_EQ(transform->scale.z, 3.0f);
        return id;
    };

    const auto first = insert();
    const auto one = doc.Capture();
    ASSERT_TRUE(one != before);
    ASSERT_EQ(History().UndoCount(), 1u);
    const auto second = insert();
    ASSERT_TRUE(first != second);
    ASSERT_EQ(History().UndoCount(), 2u);
    const auto two = doc.Capture();
    ASSERT_TRUE(two != one);
    ASSERT_TRUE(world.GetComponent<::Transform>(first) != nullptr);
    world.GetComponent<::Transform>(second)->position.x = 50.0f;
    EXPECT_EQ(world.GetComponent<::Transform>(first)->position.x, 7.0f);

    ASSERT_TRUE(History().Undo());
    EXPECT_TRUE(doc.Capture() == one);
    EXPECT_TRUE(doc.GetSelectedEntity() == first);
    ASSERT_TRUE(History().Undo());
    EXPECT_TRUE(doc.Capture() == before);
    EXPECT_TRUE(doc.GetSelectedEntity() == f.crate);
    EXPECT_FALSE(doc.IsDirty());
    ASSERT_TRUE(History().Redo());
    EXPECT_TRUE(doc.Capture() == one);
    EXPECT_TRUE(doc.GetSelectedEntity() == first);
    ASSERT_TRUE(History().Redo());
    EXPECT_TRUE(doc.Capture() == two);
    EXPECT_TRUE(doc.GetSelectedEntity() == second);
}

TEST(Wave38UX_PublishGraphProtectsHandEditedSourceAndExternalDrafts)
{
    SparkEditor::Testing::IsolatedProjectManager profile;
    const auto root = fs::canonical(profile.ProfileDirectory()) / "Graph Project";
    fs::create_directories(root);
    SparkEditor::VisualScriptDocument publisher;
    auto graph = SparkEditor::MakeVisualScriptStarter(SparkEditor::VisualScriptStarter::MoveOnKey);
    const auto source = publisher.Save(root, graph, true);
    ASSERT_TRUE(source.has_value());
    const auto file = root / publisher.ScriptPath(graph.className);
    const auto read = [&]()
    {
        std::ifstream stream(file, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(stream), {});
    };
    ASSERT_FALSE(source->empty());
    EXPECT_TRUE(read() == *source);
    SparkEditor::VisualScriptDocument other;
    EXPECT_FALSE(other.Save(root, graph, true).has_value());
    ASSERT_TRUE(other.Load(root, graph.className).has_value());
    graph.description = "Changed by another editor";
    ASSERT_TRUE(other.Save(root, graph, false).has_value());
    EXPECT_FALSE(publisher.Save(root, graph, true).has_value());
    {
        std::ofstream handEdit(file, std::ios::binary | std::ios::app);
        handEdit << "// Local edits";
    }
    EXPECT_FALSE(other.Save(root, graph, true).has_value());
    EXPECT_TRUE(read() == *source + "// Local edits");
    graph.className = "VS_../Escape";
    EXPECT_FALSE(other.Save(root, graph, true).has_value());
}

#include "Engine/Cinematic/EnvironmentPreset.h"
#include "Panels/CinematicTimelineFiles.h"

#include <cmath>
#include <cstdint>
#include <limits>
#include <numbers>

#ifdef _WIN32
#include "Capture/CaptureAudio.h"
#include "Capture/GameViewRecorder.h"

#include <array>
#include <chrono>
#include <cstdlib>
#include <thread>
#endif

namespace
{
    std::string ReadTakeBytes(const fs::path& file)
    {
        std::ifstream in(file, std::ios::binary);
        ASSERT_TRUE(in.is_open());
        return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    }

    // Independent little-endian RIFF fixture, 100 ms of 1 kHz test pulses, 24 kHz PCM16 mono.
    void WriteClickWave(const fs::path& root)
    {
        ASSERT_TRUE(fs::create_directory(root / "Assets"));
        const auto file = root / "Assets/Click.wav";
        std::ofstream out(file, std::ios::binary);
        ASSERT_TRUE(out.is_open());
        const auto put = [&](std::uint32_t value, unsigned bytes)
        {
            for (unsigned i = 0; i < bytes; ++i)
                out.put(static_cast<char>((value >> (8 * i)) & 255u));
        };
        out << "RIFF";
        put(36 + 4800, 4);
        out << "WAVEfmt ";
        put(16, 4);
        put(1, 2);
        put(1, 2);
        put(24000, 4);
        put(48000, 4);
        put(2, 2);
        put(16, 2);
        out << "data";
        put(4800, 4);
        for (unsigned i = 0; i < 2400; ++i)
            put(static_cast<std::uint16_t>(i % 24 < 12 ? 12000 : -12000), 2);
        out.close();
        ASSERT_TRUE(out.good());
        ASSERT_EQ(fs::file_size(file), 4844u);
    }
} // namespace

TEST(Wave53Environment_RoundTripAndRejectedSavePreserveProjectBytes)
{
    using Spark::Cinematic::EnvironmentPreset;
    using SparkEditor::CinematicFiles::ConfinedPath;
    SparkEditor::Testing::IsolatedProjectManager profile;
    const auto root = fs::canonical(profile.ProfileDirectory()) / "Environment Project";
    ASSERT_TRUE(fs::create_directory(root));
    EXPECT_TRUE(ConfinedPath(root, "../Outside.sparkenv").empty());
    EXPECT_TRUE(ConfinedPath(root, "C:/Outside.sparkenv").empty());
    const auto path = ConfinedPath(root, "Forest Storm.sparkenv");
    ASSERT_TRUE(path == root / "Forest Storm.sparkenv");

    EnvironmentPreset preset;
    ASSERT_TRUE(preset.Save(path));
    EnvironmentPreset loaded{0, 0, 0, 0, true, true, false, false};
    ASSERT_TRUE(loaded.Load(path));
    EXPECT_TRUE(loaded == preset);
    preset = {0.31234568f, 2, 0, 1, true, true, false, false};
    ASSERT_TRUE(preset.Save(path));
    ASSERT_TRUE(loaded.Load(path));
    EXPECT_TRUE(loaded == preset);
    const auto saved = ReadTakeBytes(path);
    preset.wind = std::numeric_limits<float>::quiet_NaN();
    EXPECT_FALSE(preset.Save(path));
    EXPECT_TRUE(ReadTakeBytes(path) == saved);
}

TEST(Wave53Environment_InvalidImportIsTransactional)
{
    using Spark::Cinematic::EnvironmentPreset;
    SparkEditor::Testing::IsolatedProjectManager profile;
    const auto path = profile.ProfileDirectory() / "Test.sparkenv";
    const std::string fixture = "SparkEnvironment 1\r\nweather 1 wind 0 intensity 2 gi 0 "
                                "clusters 1 tour 1 reflections 0 puddles 0";
    const auto write = [&](const std::string& bytes)
    {
        std::ofstream out(path, std::ios::binary);
        out << bytes;
        out.close();
        ASSERT_TRUE(out.good());
    };
    write(fixture);
    EnvironmentPreset preset;
    ASSERT_TRUE(preset.Load(path));
    const EnvironmentPreset expected{1, 0, 2, 0, true, true, false, false};
    EXPECT_TRUE(preset == expected);
    const auto reject = [&](const std::string& bytes)
    {
        write(bytes);
        EnvironmentPreset current;
        EXPECT_FALSE(current.Load(path));
        EXPECT_TRUE(current == EnvironmentPreset{});
    };
    const auto replace = [&](const std::string& field, const std::string& value)
    { reject(std::string(fixture).replace(fixture.find(field), field.size(), value)); };
    replace("SparkEnvironment 1", "SparkEnvironment 2");
    replace("weather 1", "weather -0.5");
    replace("wind 0", "wind nan");
    replace("wind 0", "wind 2.1");
    replace("intensity 2", "intensity -1");
    replace("intensity 2", "wind 1");
    replace("gi 0", "gi -1");
    replace("gi 0", "gi 3");
    replace("gi 0", "gi 1.0");
    replace("tour 1", "tour 2");
    replace("puddles 0", "puddles");
    reject(fixture + " extra");
    reject(fixture + '\0');
    reject(fixture + std::string(4096, ' '));
}

TEST(Wave39UX_CameraKeysUseShortestYawAndExactCuts)
{
    SparkEditor::CinematicTimeline take;
    take.duration = 2.0f;
    EXPECT_FALSE(take.Sample(0).has_value());
    constexpr float degree = std::numbers::pi_v<float> / 180.0f;
    const SparkEditor::CinematicCameraPose a{2, 4, 6, 179 * degree, -0.4f, 50};
    const SparkEditor::CinematicCameraPose b{6, 8, 10, -179 * degree, 0.2f, 90};
    ASSERT_TRUE(take.SetCameraKey(1, b) == 0u);
    ASSERT_TRUE(take.SetCameraKey(0, a) == 0u);
    ASSERT_TRUE(take.SetCameraKey(2, a) == 2u);
    ASSERT_EQ(take.keys.size(), 3u);
    take.keys.back().cut = true;
    auto replacement = a;
    replacement.x = 100;
    ASSERT_TRUE(take.SetCameraKey(2, replacement) == 2u);
    EXPECT_TRUE(take.keys.back().cut);
    const auto middle = take.Sample(0.5f);
    ASSERT_TRUE(middle.has_value());
    EXPECT_EQ(middle->x, 4.0f);
    EXPECT_EQ(middle->y, 6.0f);
    EXPECT_EQ(middle->z, 8.0f);
    EXPECT_NEAR(middle->yaw, std::numbers::pi_v<float>, 0.00001f);
    EXPECT_NEAR(middle->pitch, -0.1f, 0.00001f);
    EXPECT_EQ(middle->fov, 70.0f);

    // Seek backwards across the cut, including the last representable time before it.
    EXPECT_EQ(take.Sample(2).value().x, 100.0f);
    EXPECT_EQ(take.Sample(std::nextafter(2.0f, 0.0f)).value().x, b.x);
    EXPECT_EQ(take.Sample(1).value().yaw, b.yaw);
    EXPECT_EQ(take.Sample(-1).value().x, a.x);
    EXPECT_EQ(take.Sample(3).value().x, 100.0f);
    const float nan = std::numeric_limits<float>::quiet_NaN();
    EXPECT_FALSE(take.Sample(nan).has_value());
    EXPECT_FALSE(take.SetCameraKey(nan, a).has_value());
    EXPECT_FALSE(take.SetCameraKey(3, a).has_value());
    replacement.fov = 0;
    EXPECT_FALSE(take.SetCameraKey(1, replacement).has_value());
    EXPECT_EQ(take.keys.size(), 3u);
    EXPECT_EQ(take.Sample(1).value().fov, b.fov);
}

TEST(Wave39UX_CuesFireOnceAcrossFrameBoundariesAndLoopStart)
{
    SparkEditor::CinematicTimeline take;
    take.cues = {{0, "A", ""}, {0.25f, "B", ""}, {0.25f, "C", ""}, {0.5f, "D", ""}};
    std::string heard;
    const auto play = [&](const auto& cue) { heard += cue.name; };
    take.VisitCues(0, 0, true, play);
    EXPECT_EQ(heard, std::string("A"));
    take.VisitCues(0, 0.25f, false, play);
    EXPECT_EQ(heard, std::string("ABC"));
    take.VisitCues(0.25f, 0.25f, false, play);
    take.VisitCues(0.25f, 0.5f, false, play);
    EXPECT_EQ(heard, std::string("ABCD"));
    take.VisitCues(0, 0.25f, true, play);
    EXPECT_EQ(heard, std::string("ABCDABC"));
}

TEST(Wave39UX_TakeRoundTripPreservesExistingBytesAndRejectsInvalidCues)
{
    namespace files = SparkEditor::CinematicFiles;
    SparkEditor::Testing::IsolatedProjectManager profile;
    const auto root = fs::canonical(profile.ProfileDirectory()) / "Project With Spaces";
    ASSERT_TRUE(fs::create_directory(root));
    WriteClickWave(root);
    constexpr auto wave = "Assets/Click.wav";
    ASSERT_TRUE(files::ResolveWave(root, wave) == root / wave);
    fs::copy_file(root / wave, root.parent_path() / "Outside.wav");
    fs::copy_file(root / wave, root / "Wrong.txt");
    EXPECT_FALSE(files::ResolveWave(root, "../Outside.wav").has_value());
    EXPECT_FALSE(files::ResolveWave(root, "Wrong.txt").has_value());
    EXPECT_FALSE(files::ResolveWave(root, "Missing.wav").has_value());

    SparkEditor::CinematicTimeline take;
    take.duration = 1.0f;
    take.fps = 24;
    take.keys = {{0, {1, 2, 3, 0.25f, -0.1f, 55}, false}, {0.5f, {9, 8, 7, 0.4f, 0.2f, 90}, true}};
    take.cues = {{0.2f, "First \"hit\"", wave}, {0.7f, "Second hit", wave}};
    std::string error;
    ASSERT_TRUE(files::SaveNew(root, "First Take", take, error));
    const auto path = root / "First Take.sparkseq";
    const auto bytes = ReadTakeBytes(path);
    ASSERT_FALSE(bytes.empty());
    take.keys.front().pose.x = 500;
    EXPECT_FALSE(files::SaveNew(root, "First Take", take, error));
    EXPECT_FALSE(error.empty());
    EXPECT_TRUE(ReadTakeBytes(path) == bytes);

    SparkEditor::CinematicTimeline loaded;
    ASSERT_TRUE(files::Load(root, "First Take", loaded, error));
    EXPECT_EQ(loaded.duration, 1.0f);
    EXPECT_EQ(loaded.fps, 24.0f);
    ASSERT_EQ(loaded.keys.size(), 2u);
    EXPECT_EQ(loaded.keys.front().pose.x, 1.0f);
    EXPECT_TRUE(loaded.keys.back().cut);
    EXPECT_EQ(loaded.Sample(0.5f).value().x, 9.0f);
    ASSERT_EQ(loaded.cues.size(), 2u);
    EXPECT_EQ(loaded.cues.front().name, std::string("First \"hit\""));
    EXPECT_EQ(loaded.cues.back().time, 0.7f);
    EXPECT_EQ(loaded.cues.back().path, std::string(wave));

    take.cues.back().path = "../Outside.wav";
    EXPECT_FALSE(files::SaveNew(root, "Rejected", take, error));
    EXPECT_FALSE(fs::exists(root / "Rejected.sparkseq"));
    std::ofstream(root / "Broken.sparkseq", std::ios::binary) << "SparkSequence 1 9 60 0 1\nWav 0 \"missing\"";
    EXPECT_FALSE(files::Load(root, "Broken", loaded, error));
    EXPECT_FALSE(error.empty());
    fs::rename(root / wave, root / "Moved.wav");
    EXPECT_FALSE(files::Load(root, "First Take", loaded, error));
    EXPECT_FALSE(error.empty());
    EXPECT_EQ(loaded.duration, 1.0f);
    EXPECT_EQ(loaded.keys.size(), 2u);
    EXPECT_EQ(loaded.cues.size(), 2u);
}

#ifdef _WIN32
namespace
{
    SparkEditor::CaptureSettings ProofSettings(const fs::path& root, SparkEditor::CaptureFormat format)
    {
        using Format = SparkEditor::CaptureFormat;
        SparkEditor::CaptureSettings settings;
        settings.projectRoot = root;
        settings.format = format;
        settings.output = root / (format == Format::Png   ? "proof.png"
                                  : format == Format::Gif ? "proof.gif"
                                                          : "proof.mp4");
        settings.width = 320;
        settings.height = 180;
        settings.fps = 30;
        settings.maxSeconds = 1;
        if (format == Format::Mp4)
            settings.cues = {{0.2f, "First", "Assets/Click.wav"}, {0.7f, "Second", "Assets/Click.wav"}};
        return settings;
    }

    // Top red, bottom blue. Decode row 90 to recover the frame index from the white bar's left edge / 10.
    std::vector<std::uint8_t> ProofFrame(unsigned frame)
    {
        std::vector<std::uint8_t> rgba(320 * 180 * 4);
        for (unsigned y = 0; y < 180; ++y)
        {
            for (unsigned x = 0; x < 320; ++x)
            {
                const auto start = 10 * frame;
                const bool marker = y >= 40 && y < 140 && x >= start && x < start + 20;
                const auto i = (y * 320 + x) * 4;
                rgba[i] = marker || y < 40 ? 240 : 16;
                rgba[i + 1] = marker ? 240 : 16;
                rgba[i + 2] = marker || y >= 140 ? 240 : 16;
                rgba[i + 3] = 255;
            }
        }
        return rgba;
    }

    void EncodeProof(const SparkEditor::CaptureSettings& settings)
    {
        using namespace std::chrono_literals;
        using Format = SparkEditor::CaptureFormat;
        SparkEditor::GameViewRecorder recorder;
        ASSERT_TRUE(recorder.Start(settings));
        const unsigned count = settings.format == Format::Png ? 1u : 30u;
        const auto deadline = std::chrono::steady_clock::now() + 20s;
        unsigned submitted = 0;
        while (submitted < count && std::chrono::steady_clock::now() < deadline)
        {
            if (!recorder.CanSubmit())
            {
                if (!recorder.Status().accepting)
                    break;
                std::this_thread::sleep_for(1ms);
                continue;
            }
            if (!recorder.Submit(ProofFrame(submitted), static_cast<double>(submitted) / settings.fps))
                break;
            ++submitted;
        }
        recorder.Stop(1.0);
        recorder.Wait();
        const auto status = recorder.Status();
        if (!status.succeeded || submitted != count)
            std::printf("  Capture submitted %u/%u. %s\n", submitted, count, status.error.c_str());
        ASSERT_EQ(submitted, count);
        EXPECT_FALSE(status.active);
        EXPECT_FALSE(status.accepting);
        EXPECT_FALSE(recorder.CanSubmit());
        EXPECT_TRUE(status.error.empty());
        ASSERT_TRUE(status.succeeded);
        EXPECT_TRUE(status.output == settings.output);
        EXPECT_EQ(status.written, count);
        EXPECT_EQ(status.dropped, 0u);
        EXPECT_NEAR(status.seconds, static_cast<double>(count) / settings.fps, 0.000001);
        const auto bytes = ReadTakeBytes(settings.output);
        if (settings.format == Format::Png)
            EXPECT_TRUE(bytes.starts_with("\x89PNG\r\n\x1a\n"));
        else if (settings.format == Format::Gif)
        {
            EXPECT_TRUE(bytes.starts_with("GIF89a"));
            EXPECT_TRUE(bytes.contains("NETSCAPE2.0"));
        }
        else
        {
            EXPECT_TRUE(bytes.find("ftyp") == 4u);
            EXPECT_TRUE(bytes.contains("avc1"));
            EXPECT_TRUE(bytes.contains("mp4a"));
        }
    }
} // namespace

TEST(Wave39UX_NativeCaptureWritesPngAnimatedGifAndMp4WithTwoWavCues)
{
    using Format = SparkEditor::CaptureFormat;
    SparkEditor::Testing::IsolatedProjectManager profile;
    auto root = fs::canonical(profile.ProfileDirectory()) / "Capture Proof";
    if (const auto* evidence = _wgetenv(L"SPARK_CAPTURE_EVIDENCE"); evidence && *evidence)
    {
        root = evidence;
        ASSERT_TRUE(root.is_absolute());
    }
    fs::create_directories(root);
    ASSERT_TRUE(fs::is_directory(root) && fs::is_empty(root));
    root = fs::canonical(root);
    WriteClickWave(root);
    EncodeProof(ProofSettings(root, Format::Png));
    EncodeProof(ProofSettings(root, Format::Gif));
    const auto movie = ProofSettings(root, Format::Mp4);
    SparkEditor::Capture::CueMixer mixer(movie);
    // Probe both sample boundaries at the 48 kHz output rate, including mono-to-stereo conversion.
    std::array<std::int16_t, 4> pair{};
    for (const auto start : {9600u, 33600u})
    {
        mixer.Mix(start - 1, pair);
        EXPECT_EQ(pair[0], 0);
        EXPECT_EQ(pair[1], 0);
        EXPECT_EQ(pair[2], 12000);
        EXPECT_EQ(pair[3], 12000);
        mixer.Mix(start + 4799, pair);
        EXPECT_EQ(pair[0], -12000);
        EXPECT_EQ(pair[1], -12000);
        EXPECT_EQ(pair[2], 0);
        EXPECT_EQ(pair[3], 0);
    }
    EncodeProof(movie);
}

TEST(Wave39UX_NativeCaptureRejectsClobberBadSettingsFramesAndCorruptAudio)
{
    using Format = SparkEditor::CaptureFormat;
    SparkEditor::Testing::IsolatedProjectManager profile;
    const auto root = fs::canonical(profile.ProfileDirectory());
    SparkEditor::GameViewRecorder recorder;
    auto still = ProofSettings(root, Format::Png);
    std::ofstream(still.output, std::ios::binary) << "existing image";
    if (recorder.Start(still))
        recorder.Submit(ProofFrame(0), 0);
    recorder.Stop();
    recorder.Wait();
    const auto conflict = recorder.Status();
    EXPECT_FALSE(conflict.active);
    EXPECT_FALSE(conflict.succeeded);
    EXPECT_FALSE(conflict.error.empty());
    EXPECT_EQ(ReadTakeBytes(still.output), std::string("existing image"));

    auto partial = ProofSettings(root, Format::Gif);
    partial.expectedFrames = 30;
    ASSERT_TRUE(recorder.Start(partial));
    ASSERT_TRUE(recorder.Submit(ProofFrame(0), 0));
    recorder.Stop(1.0 / 30.0);
    recorder.Wait();
    EXPECT_FALSE(recorder.Status().succeeded);
    EXPECT_FALSE(recorder.Status().error.empty());
    EXPECT_FALSE(fs::exists(partial.output));

    auto video = ProofSettings(root, Format::Mp4);
    video.width = 319;
    EXPECT_FALSE(recorder.Start(video));
    EXPECT_FALSE(recorder.Status().error.empty());
    EXPECT_FALSE(fs::exists(video.output));

    still.output = root / "invalid.png";
    ASSERT_TRUE(recorder.Start(still));
    EXPECT_FALSE(recorder.Submit(std::vector<std::uint8_t>(4), 0));
    EXPECT_FALSE(recorder.Submit(ProofFrame(0), std::numeric_limits<double>::quiet_NaN()));
    recorder.Stop();
    recorder.Wait();
    const auto invalid = recorder.Status();
    EXPECT_FALSE(invalid.active);
    EXPECT_FALSE(invalid.succeeded);
    EXPECT_FALSE(invalid.error.empty());
    EXPECT_EQ(invalid.dropped, 2u);
    EXPECT_EQ(invalid.written, 0u);
    EXPECT_FALSE(fs::exists(still.output));

    video.width = 320;
    video.cues = {{0, "Broken audio", "Broken.wav"}};
    std::ofstream(root / "Broken.wav", std::ios::binary) << "This is not RIFF";
    ASSERT_TRUE(recorder.Start(video));
    recorder.Submit(ProofFrame(0), 0);
    recorder.Stop(1.0);
    recorder.Wait();
    const auto broken = recorder.Status();
    EXPECT_FALSE(broken.active);
    EXPECT_FALSE(broken.succeeded);
    EXPECT_TRUE(broken.error.contains("Broken.wav"));
    EXPECT_FALSE(fs::exists(video.output));
}
#endif // _WIN32

TEST(Wave38UX_LegacyGraphImportCreatesAnUnsavedCopyAndProtectsBothFolders)
{
    using IO = Spark::Scripting::VisualScriptGraphIO;
    SparkEditor::Testing::IsolatedProjectManager profile;
    const auto root = fs::canonical(profile.ProfileDirectory()) / "Legacy Graph Project";
    const auto scripts = root / "Assets" / "Scripts";
    const auto legacy = scripts / "Generated";
    fs::create_directories(legacy);
    const auto read = [](const fs::path& path)
    {
        std::ifstream stream(path, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(stream), {});
    };

    auto old = SparkEditor::MakeVisualScriptStarter(SparkEditor::VisualScriptStarter::MoveOnKey);
    old.className = "MyScript";
    const auto original = IO::Serialize(old);
    std::ofstream(legacy / "MyScript.vscript", std::ios::binary) << original;
    std::ofstream(legacy / "MyScript.as", std::ios::binary) << "// legacy hand edit";
    std::ofstream(legacy / "Invalid.vscript", std::ios::binary) << "{";
    std::ofstream(legacy / "WrongClass.vscript", std::ios::binary) << original;

    SparkEditor::VisualScriptDocument doc;
    auto existing = SparkEditor::MakeVisualScriptStarter(SparkEditor::VisualScriptStarter::StartMessage);
    existing.className = "VS_MyScript";
    ASSERT_TRUE(doc.Save(root, existing, true).has_value());
    EXPECT_FALSE(doc.Load(root, "MyScript").has_value());
    EXPECT_FALSE(doc.Load(root, "../VS_MyScript", true).has_value());
    EXPECT_FALSE(doc.Load(root, "Invalid", true).has_value());
    EXPECT_FALSE(doc.Load(root, "WrongClass", true).has_value());
    // A failed import must preserve the previously loaded document's right to save.
    existing.description = "A draft still in progress";
    ASSERT_TRUE(doc.Save(root, existing, true).has_value());
    const auto before = read(scripts / "VS_MyScript.as");
    ASSERT_FALSE(before.empty());

    auto copy = doc.Load(root, "MyScript", true);
    ASSERT_TRUE(copy.has_value());
    EXPECT_EQ(copy->className, std::string("VS_MyScript"));
    old.className = copy->className;
    EXPECT_EQ(IO::Serialize(*copy), IO::Serialize(old));
    // The import cannot inherit ownership of the previous document's same-named files.
    EXPECT_FALSE(doc.Save(root, *copy, true).has_value());
    EXPECT_EQ(read(scripts / "VS_MyScript.vscript"), IO::Serialize(existing));
    EXPECT_EQ(read(scripts / "VS_MyScript.as"), before);
    copy->className = "VS_NewCopy";
    const auto source = doc.Save(root, *copy, true);
    ASSERT_TRUE(source.has_value());
    EXPECT_TRUE(source->contains("class VS_NewCopy"));
    EXPECT_EQ(read(scripts / "VS_NewCopy.as"), *source);
    EXPECT_EQ(read(scripts / "VS_NewCopy.vscript"), IO::Serialize(*copy));
    EXPECT_EQ(read(legacy / "MyScript.vscript"), original);
    EXPECT_EQ(read(legacy / "MyScript.as"), std::string("// legacy hand edit"));
}

#include "Panels/StandaloneArchive.h"
#include "Panels/StandaloneExport.h"
#include "Core/StandaloneIdentity.h"
#include "Utils/UUID.h"

TEST(Wave40UX_StandaloneMarkerKeepsOnlyOneOpaqueSaveIdentity)
{
    namespace standalone = Spark::Standalone;
    const auto first = Spark::UUID::Generate().ToString();
    const auto second = Spark::UUID::Generate().ToString();
    ASSERT_EQ(first.size(), 16u);
    ASSERT_EQ(second.size(), 16u);
    const auto generated = first + second;
    ASSERT_EQ(generated.size(), 32u);
    EXPECT_EQ(generated.find_first_not_of("0123456789abcdef"), std::string::npos);
    EXPECT_TRUE(standalone::ValidGameId(generated));

    // Pin the wire format with independent input. A paired serializer/parser change must not hide drift.
    const std::string id = "0000000000000001fedcba9876543210";
    const std::string header = R"({"version":1,"scene":"Startup.sparkscene","manifest":"spark.modules.json",)";
    const auto prefix = header + R"("saveId":")";
    for (const bool enabled : {false, true})
    {
        const auto expected = prefix + id + (enabled ? R"(","scripts":true})" : R"(","scripts":false})");
        EXPECT_EQ(standalone::Marker(id, enabled), expected);
        std::string actual;
        bool scripts = !enabled;
        ASSERT_TRUE(standalone::ParseMarker(expected, actual, scripts));
        EXPECT_EQ(actual, id);
        EXPECT_EQ(scripts, enabled);
        ASSERT_TRUE(standalone::ParseMarker(standalone::Marker(generated, enabled), actual, scripts));
        EXPECT_EQ(actual, generated);
        EXPECT_EQ(scripts, enabled);
    }

    const auto reject = [](const std::string& marker)
    {
        std::string actual;
        bool scripts = false;
        EXPECT_FALSE(Spark::Standalone::ParseMarker(marker, actual, scripts));
    };
    const std::string tail = R"(","scripts":false})";
    reject(header + R"("scripts":false})"); // no saveId
    reject(prefix + id.substr(1) + tail);
    reject(prefix + id + "0" + tail);
    reject(prefix + "../" + id.substr(3) + tail);
    reject(prefix + "A" + id.substr(1) + tail);
    reject(prefix + std::string(1, '\0') + id.substr(1) + tail);
    reject(prefix + id + R"(","saveId":")" + id + tail);
    reject(prefix + id + R"(","scripts":"true"})");
    reject(prefix + id + tail + "{}");
}

TEST(Wave40UX_ExportRejectsSiblingOutputAndExternalOrPrivateScenes)
{
    SparkEditor::Testing::IsolatedProjectManager profile;
    const auto home = fs::canonical(profile.ProfileDirectory());
    const auto project = home / "Game With Spaces";
    ASSERT_TRUE(fs::create_directory(project));
    SparkEditor::StandaloneExport::Request job;
    job.projectRoot = project;
    job.engine = home / "SparkEngine.exe";
    job.module = home / "Starters/PlatformerKit.dll";
    job.scene = project / "Level.sparkscene";
    job.outputRoot = project / "Build Elsewhere";
    std::ofstream(job.scene) << "{}";

    // Pin the actual rejection. Failure later at the absent runtime would be a false positive.
    const auto reject = [&](const char* reason)
    {
        const auto result = SparkEditor::StandaloneExport::Export(job);
        EXPECT_FALSE(result.success);
        EXPECT_TRUE(result.directory.empty());
        EXPECT_TRUE(result.executable.empty());
        EXPECT_TRUE(result.error.contains(reason));
        EXPECT_FALSE(fs::exists(job.outputRoot));
        EXPECT_FALSE(fs::exists(project / ".spark-game-id"));
    };
    reject("Build");
    job.outputRoot = project / "Build/Exports";
    job.scene = home / "Other.sparkscene";
    std::ofstream(job.scene) << "{}";
    reject("inside the project");
    job.scene = project / "Cache/Play Session.sparkscene";
    ASSERT_TRUE(fs::create_directory(job.scene.parent_path()));
    std::ofstream(job.scene) << "{}";
    reject("inside the project");
    EXPECT_FALSE(fs::exists(project / "Build"));
}

TEST(Wave40UX_ArchiveRequiresPlayerMarkerAndPreservesExistingArtifacts)
{
    SparkEditor::Testing::IsolatedProjectManager profile;
    const auto root = fs::canonical(profile.ProfileDirectory());
    const auto game = root / "My Game";
    ASSERT_TRUE(fs::create_directory(game));
    std::ofstream(game / "SparkGame.exe") << "inventory fixture";
    fs::path artifact = root / "stale.zip";
    std::string error;
    EXPECT_FALSE(SparkEditor::StandaloneArchive::Create(game, false, artifact, error));
    EXPECT_TRUE(error.contains("SparkStandalone.json"));
    EXPECT_TRUE(artifact.empty());
    EXPECT_FALSE(fs::exists(root / "My Game.zip"));
    std::ofstream(game / "SparkStandalone.json") << "{}";
    for (const bool installer : {false, true})
    {
        const auto previous = root / (installer ? "My Game-Setup.exe" : "My Game.zip");
        std::ofstream(previous, std::ios::binary) << "previous release";
        artifact = previous;
        error.clear();
        EXPECT_FALSE(SparkEditor::StandaloneArchive::Create(game, installer, artifact, error));
        EXPECT_TRUE(artifact.empty());
        EXPECT_TRUE(error.contains("already exists"));
        EXPECT_EQ(ReadTakeBytes(previous), std::string("previous release"));
    }
}

#ifdef _WIN32
#include "Core/ModuleSidecar.h"
#include "Utils/EditorLaunchContext.h"
#include "Utils/SaveFileDurability.h"
#include "Utils/ScopeGuard.h"
#include <Spark/JsonUtils.h>

#include <array>
#include <cstdlib>
#if defined(SPARK_MINIZ_AVAILABLE) && SPARK_MINIZ_AVAILABLE
#include <miniz.h>
#endif

namespace
{
    fs::path RequiredExportDirectory(const wchar_t* variable)
    {
        const auto* value = _wgetenv(variable);
        if (!value || !*value)
            std::printf("  Missing required opt-in fixture variable %ls\n", variable);
        ASSERT_TRUE(value && *value);
        const fs::path path(value);
        ASSERT_TRUE(path.is_absolute() && fs::is_directory(path));
        ASSERT_FALSE(Spark::SaveFileDurability::PathContainsLinkOrReparseEscape(path));
        return fs::canonical(path);
    }

    ::EntityID FindExportCoin(::World& world)
    {
        ::EntityID coin = entt::null;
        for (const auto id : world.GetEntitiesWith<::NameComponent>())
        {
            if (world.GetComponent<::NameComponent>(id)->name != "Coin 1")
                continue;
            ASSERT_TRUE(coin == entt::null);
            coin = id;
        }
        ASSERT_TRUE(coin != entt::null);
        ASSERT_TRUE(world.GetComponent<::Transform>(coin) != nullptr);
        return coin;
    }

    void CheckStandaloneCopy(const fs::path& source, const fs::path& copy)
    {
        ASSERT_TRUE(fs::is_regular_file(source) && fs::is_regular_file(copy));
        ASSERT_FALSE(fs::equivalent(source, copy));
        auto remaining = fs::file_size(source);
        ASSERT_TRUE(remaining > 0);
        ASSERT_EQ(fs::file_size(copy), remaining);
        std::ifstream original(source, std::ios::binary);
        std::ifstream packaged(copy, std::ios::binary);
        std::array<char, 16384> a{}, b{};
        while (remaining)
        {
            const auto count = static_cast<std::streamsize>(remaining < a.size() ? remaining : a.size());
            ASSERT_TRUE(original.read(a.data(), count) && packaged.read(b.data(), count));
            ASSERT_TRUE(a == b);
            remaining -= static_cast<std::uintmax_t>(count);
        }
    }

    void CheckStandaloneManifest(const fs::path& game, const fs::path& project)
    {
        Spark::Json::Value startup, manifest;
        ASSERT_TRUE(Spark::Json::ParseStrict(ReadTakeBytes(game / "SparkStandalone.json"), &startup));
        EXPECT_EQ(startup["version"].AsInt(), 1);
        EXPECT_EQ(startup["scene"].AsString(), std::string("Startup.sparkscene"));
        EXPECT_EQ(startup["manifest"].AsString(), std::string("spark.modules.json"));
        EXPECT_FALSE(startup["scripts"].AsBool(true));
        const auto id = startup["saveId"].AsString();
        ASSERT_EQ(id.size(), 32u);
        EXPECT_EQ(id.find_first_not_of("0123456789abcdef"), std::string::npos);
        const auto identity = project / ".spark-game-id";
        ASSERT_TRUE(fs::is_regular_file(fs::symlink_status(identity)));
        ASSERT_EQ(fs::hard_link_count(identity), 1u);
        EXPECT_EQ(ReadTakeBytes(identity), id + "\n");
        EXPECT_EQ(ReadTakeBytes(game / "SparkStandalone.json"), Spark::Standalone::Marker(id, false) + "\n");

        // The fixture started without Build. Nothing from the private verification run may survive.
        for (const auto& entry : fs::directory_iterator(game.parent_path()))
            EXPECT_TRUE(entry.path() == game);
        for (const auto& entry : fs::recursive_directory_iterator(game))
        {
            const auto name = entry.path().filename();
            EXPECT_FALSE(name == ".spark-game-id" || name == "Launch.verified" || name == "GameId.tmp" ||
                         name == "VerificationSaves" || name == "Saves" || name.extension() == ".spark_save");
        }
        const auto* local = _wgetenv(L"LOCALAPPDATA");
        ASSERT_TRUE(local && *local && fs::path(local).is_absolute());
        EXPECT_FALSE(fs::exists(fs::path(local) / "SparkEngine" / "Games" / id));
        ASSERT_TRUE(Spark::Json::ParseStrict(ReadTakeBytes(game / "spark.modules.json"), &manifest));
        const auto& modules = manifest["modules"];
        ASSERT_TRUE(modules.IsArray());
        ASSERT_EQ(modules.Size(), 1u);
        EXPECT_EQ(modules[std::size_t{0}]["name"].AsString(), std::string("PlatformerKit"));
        EXPECT_EQ(modules[std::size_t{0}]["path"].AsString(), std::string("PlatformerKit.dll"));
    }

    void CheckStandalonePackage(const fs::path& game, bool installer)
    {
        fs::path artifact;
        std::string error;
        const bool created = SparkEditor::StandaloneArchive::Create(game, installer, artifact, error);
        if (!created)
            std::printf("  %s export failed: %s\n", installer ? "NSIS" : "ZIP", error.c_str());
        ASSERT_TRUE(created);
        EXPECT_TRUE(error.empty());
        auto expected = game;
        expected += installer ? "-Setup.exe" : ".zip";
        ASSERT_TRUE(artifact == expected && fs::is_regular_file(artifact));
        ASSERT_TRUE(fs::file_size(artifact) > 0);
        if (installer)
        {
            std::ifstream in(artifact, std::ios::binary);
            std::string header(1024 * 1024, '\0');
            in.read(header.data(), static_cast<std::streamsize>(header.size()));
            header.resize(static_cast<std::size_t>(in.gcount()));
            EXPECT_TRUE(header.starts_with("MZ"));
            EXPECT_TRUE(header.contains("NullsoftInst"));
            return;
        }

#if defined(SPARK_MINIZ_AVAILABLE) && SPARK_MINIZ_AVAILABLE
        mz_zip_archive zip{};
        const auto path = SparkEditor::LaunchContext::PathToUtf8(artifact);
        ASSERT_TRUE(mz_zip_reader_init_file(&zip, path.c_str(), 0));
        auto close = Spark::MakeScopeExit([&] { mz_zip_reader_end(&zip); });
        ASSERT_TRUE(mz_zip_validate_archive(&zip, 0));
        std::size_t count = 0;
        for (const auto& item : fs::recursive_directory_iterator(game))
        {
            auto name = SparkEditor::LaunchContext::PathToUtf8(item.path().lexically_relative(game));
            if (item.is_directory())
                name += '/';
            ASSERT_TRUE(mz_zip_reader_locate_file(&zip, name.c_str(), nullptr, MZ_ZIP_FLAG_CASE_SENSITIVE) >= 0);
            ++count;
        }
        EXPECT_EQ(mz_zip_reader_get_num_files(&zip), count);
        const auto scene = ReadTakeBytes(game / "Startup.sparkscene");
        std::string unpacked(scene.size(), '\0');
        ASSERT_TRUE(mz_zip_reader_extract_file_to_mem(&zip, "Startup.sparkscene", unpacked.data(), unpacked.size(), 0));
        EXPECT_TRUE(unpacked == scene);
        const auto marker = ReadTakeBytes(game / "SparkStandalone.json");
        unpacked.assign(marker.size(), '\0');
        ASSERT_TRUE(
            mz_zip_reader_extract_file_to_mem(&zip, "SparkStandalone.json", unpacked.data(), unpacked.size(), 0));
        EXPECT_TRUE(unpacked == marker);
#endif
    }
} // namespace

// The runner supplies an unused private copy of the installed PlatformerKit and retains its Build/Exports.
TEST(Wave40Installed_PlatformerExportsSavedSceneZipAndInstaller)
{
    namespace launch = SparkEditor::LaunchContext;
    const auto* supplied = _wgetenv(L"SPARK_EXPORT_FIXTURE");
    const auto* installed = _wgetenv(L"SPARK_EXPORT_BIN");
    const auto* prefix = _wgetenv(L"SPARK_TEST_NAME_PREFIX");
    if ((!supplied || !*supplied) && (!installed || !*installed) &&
        (!prefix || !std::wstring_view(prefix).starts_with(L"Wave40Installed")))
        SKIP_TEST("Set SPARK_INSTALLED_TEST_ROOT at configure time to run the Windows package export test.");
    const auto bin = RequiredExportDirectory(L"SPARK_EXPORT_BIN");
    SparkEditor::Testing::IsolatedProjectManager scratch;
    const auto project = supplied && *supplied ? RequiredExportDirectory(L"SPARK_EXPORT_FIXTURE")
                                               : fs::canonical(scratch.ProfileDirectory()) / "Platformer Kit";
    if (!supplied || !*supplied)
    {
        const auto source = bin.parent_path() / "share/SparkEngine/templates/PlatformerKit";
        ASSERT_TRUE(fs::is_directory(source));
        ASSERT_FALSE(Spark::SaveFileDurability::PathContainsLinkOrReparseEscape(source));
        for (const auto& entry : fs::recursive_directory_iterator(source))
            ASSERT_FALSE(Spark::SaveFileDurability::PathContainsLinkOrReparseEscape(entry.path()));
        fs::copy(source, project, fs::copy_options::recursive);
    }
    ASSERT_TRUE(project.native().contains(L' '));
    ASSERT_FALSE(launch::IsPathWithin(project, bin.parent_path()));
    ASSERT_FALSE(launch::IsPathWithin(bin, project));
    ASSERT_FALSE(launch::IsPathWithin(project, fs::path(SPARK_TEST_SOURCE_DIR)));
    ASSERT_FALSE(fs::exists(project / ".git"));
    ASSERT_FALSE(fs::exists(project / "Build"));
    ASSERT_TRUE(fs::symlink_status(project / ".spark-game-id").type() == fs::file_type::not_found);
    ASSERT_TRUE(fs::is_regular_file(project / "PlatformerKit.sparkproject"));
    const auto original = project / "Scenes/Level01.sparkscene";
    const auto edited = project / "Scenes/Edited Level.sparkscene";
    ASSERT_FALSE(Spark::SaveFileDurability::PathContainsLinkOrReparseEscape(original));
    ASSERT_TRUE(fs::symlink_status(edited).type() == fs::file_type::not_found);
    const auto originalBytes = ReadTakeBytes(original);
    ASSERT_FALSE(originalBytes.empty());
    SparkEditor::StandaloneExport::Request job;
    job.projectRoot = project;
    job.engine = bin / "SparkEngine.exe";
    job.module = bin / "Starters/PlatformerKit.dll";
    ASSERT_TRUE(fs::is_regular_file(job.engine) && fs::is_regular_file(bin / "SparkRuntime.dll"));
    ASSERT_TRUE(fs::is_directory(bin / "Shaders"));
    std::string error;
    ASSERT_TRUE(Spark::ModuleSidecar::ValidateModuleSidecar(job.module, error));

    CheckpointFixture fixture;
    auto& doc = fixture.document;
    ASSERT_TRUE(doc.LoadFromFile(original, &error, project));
    auto& world = *doc.GetWorld();
    const auto coin = FindExportCoin(world);
    auto* transform = world.GetComponent<::Transform>(coin);
    const float moved = transform->position.x + 0.25f;
    const auto before = doc.Capture();
    transform->position.x = moved;
    ASSERT_TRUE(doc.RecordApplied(before, "Move coin"));
    ASSERT_TRUE(doc.IsDirty());
    ASSERT_TRUE(doc.SaveToFile(edited, &error, project));
    ASSERT_FALSE(doc.IsDirty());
    job.scene = doc.GetFilePath();
    ASSERT_TRUE(launch::SamePath(job.scene, edited));
    const auto saved = ReadTakeBytes(edited);
    ASSERT_TRUE(!saved.empty() && saved != originalBytes);

    // Export starts the staged player headlessly. Publication requires the runtime's launch receipt.
    const auto result = SparkEditor::StandaloneExport::Export(job);
    if (!result.success)
        std::printf("  Standalone export failed: %s\n", result.error.c_str());
    ASSERT_TRUE(result.success);
    EXPECT_TRUE(result.error.empty());
    const auto& game = result.directory;
    ASSERT_TRUE(launch::SamePath(game.parent_path(), project / "Build/Exports"));
    ASSERT_TRUE(result.executable == game / "SparkGame.exe");
    CheckStandaloneCopy(job.engine, result.executable);
    CheckStandaloneCopy(bin / "SparkRuntime.dll", game / "SparkRuntime.dll");
    CheckStandaloneCopy(job.module, game / "PlatformerKit.dll");
    CheckStandaloneCopy(bin / "Starters/PlatformerKit.dll.sparkabi", game / "PlatformerKit.dll.sparkabi");
    CheckStandaloneCopy(project / "Assets/runtime_sheet.json", game / "Assets/runtime_sheet.json");
    CheckStandaloneCopy(project / "Assets/platformer_runtime_sheet.png", game / "Assets/platformer_runtime_sheet.png");
    CheckStandaloneManifest(game, project);
    ASSERT_TRUE(ReadTakeBytes(game / "Startup.sparkscene") == saved);
    ASSERT_TRUE(doc.LoadFromFile(game / "Startup.sparkscene", &error, game));
    auto& exported = *doc.GetWorld();
    EXPECT_EQ(exported.GetComponent<::Transform>(FindExportCoin(exported))->position.x, moved);
    for (const auto* excluded : {"SparkEditor.exe", "Starters", "Source", "Config", "Launch.verified",
                                 "PlatformerKit.sparkproject", "Scenes/Level01.sparkscene", "Logs"})
        EXPECT_FALSE(fs::exists(game / excluded));

    CheckStandalonePackage(game, false);
    CheckStandalonePackage(game, true);
    if (!supplied || !*supplied)
    {
        // The CTest-owned temporary project can also simulate shipping a later version.
        const auto identity = ReadTakeBytes(project / ".spark-game-id");
        const auto again = SparkEditor::StandaloneExport::Export(job);
        ASSERT_TRUE(again.success);
        EXPECT_FALSE(launch::SamePath(game, again.directory));
        EXPECT_TRUE(ReadTakeBytes(project / ".spark-game-id") == identity);
        EXPECT_TRUE(ReadTakeBytes(game / "SparkStandalone.json") ==
                    ReadTakeBytes(again.directory / "SparkStandalone.json"));
    }
    EXPECT_TRUE(ReadTakeBytes(original) == originalBytes);
    EXPECT_TRUE(ReadTakeBytes(edited) == saved);
    std::printf("  Standalone export: %s\n", launch::PathToUtf8(game).c_str());
}
#endif // _WIN32
