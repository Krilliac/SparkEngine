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
