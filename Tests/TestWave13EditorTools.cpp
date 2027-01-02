/**
 * @file TestWave13EditorTools.cpp
 * @brief Verify editor actions on actual document snapshots, prefab instances and terrain samples.
 */
#include "TestFramework.h"
#include "CommandHistory.h"
#include "Prefabs/PrefabManager.h"
#include "Prefabs/PrefabSelectionDiff.h"
#include "SceneSystem/SceneFile.h"

#ifdef SPARK_TEST_HAS_IMGUI
#include "Terrain/TerrainEditor.h"
#include "Core/EngineContext.h"
#include "Engine/ECS/Components/TerrainComponents.h"
#include "SparkUI/Runtime.h"
#endif

#include <algorithm>
#include <limits>
#include <memory>

namespace
{
    namespace Tools = SparkEditor::PrefabTools;

    struct SelectedCrate
    {
        SparkEditor::EditorDocument document;
        SparkEditor::PrefabManager manager;
        Spark::Editor::CommandHistory& history = Spark::Editor::CommandHistory::GetInstance();
        ::EntityID crate;
        ::EntityID sibling;

        SelectedCrate()
        {
            history.Clear();
            auto world = std::make_unique<::World>();
            crate = world->CreateEntity("Crate");
            auto& transform = world->AddComponent<::Transform>(crate);
            transform.position = {1.f, 2.f, 3.f};
            transform.rotation = {12.f, 45.f, -30.f};
            transform.scale = {3.f, 2.f, 1.f};
            sibling = world->CreateEntity("Duplicate");
            const auto copy = transform;
            world->AddComponent<::Transform>(sibling) = copy;
            document.ReplaceWorld(std::move(world));
            document.SetSelectedEntity(crate);
            document.MarkSaved();
        }

        ~SelectedCrate() { history.Clear(); }
    };
} // namespace

TEST(Wave13EditorTools_RevertChangesOneLocalFieldAndRecordsAnExactSnapshot)
{
    SelectedCrate f;
    auto* prefab = f.manager.CreateEmptyPrefab("Crate");
    ASSERT_TRUE(prefab != nullptr);
    const auto diff = Tools::Compare(f.document, *prefab);
    ASSERT_TRUE(diff.has_value());
    ASSERT_EQ(diff->rows.size(), size_t{3});
    EXPECT_TRUE(diff->rows.front().field == Tools::Field::Position);
    EXPECT_EQ(diff->rows.front().selection.y, 2.f);
    EXPECT_EQ(diff->rows.front().source.y, 0.f);
    const auto before = f.document.Capture();
    ASSERT_TRUE(Tools::Revert(f.document, *prefab, *diff, Tools::Field::Position));
    EXPECT_EQ(f.history.UndoCount(), size_t{1});
    EXPECT_TRUE(f.document.IsDirty());
    const auto after = f.document.Capture();
    EXPECT_TRUE(before != after);
    const auto* selected = f.document.GetWorld()->GetComponent<::Transform>(f.crate);
    const auto* sibling = f.document.GetWorld()->GetComponent<::Transform>(f.sibling);
    ASSERT_TRUE(selected && sibling);
    EXPECT_TRUE(Tools::Same(selected->position, {0.f, 0.f, 0.f}));
    EXPECT_TRUE(Tools::Same(sibling->position, {1.f, 2.f, 3.f}));
    EXPECT_TRUE(Tools::Same(selected->scale, {3.f, 2.f, 1.f}));
    EXPECT_TRUE(Tools::Same(selected->rotation, {12.f, 45.f, -30.f}));
    EXPECT_FALSE(Tools::Revert(f.document, *prefab, *diff, Tools::Field::Position));
    ASSERT_TRUE(f.history.Undo());
    EXPECT_TRUE(f.document.GetSelectedEntity() == f.crate);
    EXPECT_TRUE(f.document.Capture() == before);
    EXPECT_FALSE(f.document.IsDirty());
    ASSERT_TRUE(f.history.Redo());
    EXPECT_TRUE(f.document.Capture() == after);
    EXPECT_TRUE(f.document.GetSelectedEntity() == f.crate);
}

TEST(Wave13EditorTools_StaleSelectionAndEditedPrefabCannotReplayAnOldRevert)
{
    SelectedCrate f;
    auto* prefab = f.manager.CreateEmptyPrefab("Crate");
    ASSERT_TRUE(prefab != nullptr);
    const auto diff = Tools::Compare(f.document, *prefab);
    ASSERT_TRUE(diff.has_value());
    f.document.SetSelectedEntity(f.sibling);
    EXPECT_FALSE(Tools::Revert(f.document, *prefab, *diff, Tools::Field::Scale));
    f.document.SetSelectedEntities({f.crate, f.sibling});
    EXPECT_FALSE(Tools::Compare(f.document, *prefab).has_value());
    f.document.SetSelectedEntity(entt::null);
    EXPECT_FALSE(Tools::Compare(f.document, *prefab).has_value());
    f.document.SetSelectedEntity(f.crate);
    auto& properties = prefab->GetComponents().front().properties;
    properties["scale"] = XMFLOAT3{5.f, 5.f, 5.f};
    EXPECT_FALSE(Tools::Revert(f.document, *prefab, *diff, Tools::Field::Scale));
    auto* transform = f.document.GetWorld()->GetComponent<::Transform>(f.crate);
    ASSERT_TRUE(transform);
    transform->position.z = 77.f;
    EXPECT_FALSE(Tools::Revert(f.document, *prefab, *diff, Tools::Field::Position));
    EXPECT_EQ(transform->position.z, 77.f);
    EXPECT_EQ(f.history.UndoCount(), size_t{0});
}

TEST(Wave13EditorTools_QuaternionReversionPreservesEquivalentAnglesAndSigns)
{
    SelectedCrate f;
    auto* prefab = f.manager.CreateEmptyPrefab("Crate");
    ASSERT_TRUE(prefab != nullptr);
    auto& properties = prefab->GetComponents().front().properties;
    for (const XMFLOAT3 angles : {XMFLOAT3{19.f, 61.f, -23.f}, XMFLOAT3{90.f, 40.f, -15.f}, XMFLOAT3{-90.f, 8.f, 92.f}})
    {
        XMFLOAT4 q;
        XMStoreFloat4(&q, XMQuaternionRotationRollPitchYaw(XMConvertToRadians(angles.x), XMConvertToRadians(angles.y),
                                                           XMConvertToRadians(angles.z)));
        properties["rotation"] = XMFLOAT4{-2.f * q.x, -2.f * q.y, -2.f * q.z, -2.f * q.w};
        const auto diff = Tools::Compare(f.document, *prefab);
        ASSERT_TRUE(diff.has_value());
        ASSERT_TRUE(Tools::Revert(f.document, *prefab, *diff, Tools::Field::Rotation));
        auto* transform = f.document.GetWorld()->GetComponent<::Transform>(f.crate);
        ASSERT_TRUE(transform);
        EXPECT_TRUE(Tools::SameOrientation(transform->rotation, angles));
        transform->rotation = {angles.x, angles.y + 360.f, angles.z};
        const auto equivalent = Tools::Compare(f.document, *prefab);
        ASSERT_TRUE(equivalent.has_value());
        EXPECT_EQ(equivalent->rows.size(), size_t{2});
        EXPECT_FALSE(Tools::Revert(f.document, *prefab, *equivalent, Tools::Field::Rotation));
    }
    EXPECT_EQ(f.history.UndoCount(), size_t{3});
}

TEST(Wave13EditorTools_InvalidComponentsAreReportedWithoutChangingSelection)
{
    SelectedCrate f;
    auto* prefab = f.manager.CreateEmptyPrefab("Crate");
    ASSERT_TRUE(prefab != nullptr);
    auto& properties = prefab->GetComponents().front().properties;
    properties["position"] = 42;
    properties["rotation"] = XMFLOAT4{0.f, 0.f, 0.f, 0.f};
    const auto before = f.document.Capture();
    const auto diff = Tools::Compare(f.document, *prefab);
    ASSERT_TRUE(diff.has_value());
    EXPECT_EQ(diff->invalid, size_t{2});
    EXPECT_FALSE(Tools::Revert(f.document, *prefab, *diff, Tools::Field::Scale));
    properties["scale"] = XMFLOAT3{1.f, std::numeric_limits<float>::infinity(), 1.f};
    const auto invalid = Tools::Compare(f.document, *prefab);
    ASSERT_TRUE(invalid.has_value());
    EXPECT_EQ(invalid->invalid, size_t{3});
    properties.clear();
    EXPECT_FALSE(Tools::Compare(f.document, *prefab).has_value());
    EXPECT_TRUE(f.document.Capture() == before);
    EXPECT_EQ(f.history.UndoCount(), size_t{0});
}

TEST(Wave13EditorTools_SceneFileRevertRetainsUnrelatedChangesAndRefusesBadSources)
{
    SparkEditor::SceneFile scene;
    SparkEditor::PrefabManager manager;
    manager.SetScene(&scene);
    auto* prefab = manager.CreateEmptyPrefab("Lamp");
    ASSERT_TRUE(prefab != nullptr);
    const auto id = manager.InstantiatePrefab("Lamp");
    ASSERT_TRUE(id != 0);
    auto* object = scene.FindObject(static_cast<SparkEditor::ObjectID>(id));
    ASSERT_TRUE(object);
    object->transform.scale = {3.f, 5.f, 7.f};
    object->transform.position = {9.f, 8.f, 7.f};
    ASSERT_TRUE(manager.SetInstanceOverride(id, "Transform", "position", object->transform.position));
    auto& properties = prefab->GetComponents().front().properties;
    properties["position"] = 42;
    EXPECT_FALSE(manager.RevertProperty(id, "Transform", "position"));
    EXPECT_EQ(object->transform.position.x, 9.f);
    properties["position"] = XMFLOAT3{2.f, 1.f, 0.f};
    const auto parent = object->transform.parentID;
    object->transform.parentID = object->id;
    EXPECT_FALSE(manager.RevertProperty(id, "Transform", "position"));
    object->transform.parentID = parent;
    const auto entries = manager.GetInstances("Lamp");
    ASSERT_EQ(entries.size(), size_t{1});
    EXPECT_EQ(entries.front().overrides.size(), size_t{1});
    EXPECT_TRUE(manager.RevertProperty(id, "Transform", "position"));
    EXPECT_TRUE(Tools::Same(object->transform.scale, {3.f, 5.f, 7.f}));
    EXPECT_TRUE(Tools::Same(object->transform.position, {2.f, 1.f, 0.f}));
    EXPECT_FALSE(manager.RevertProperty(id, "Transform", "position"));
}

#ifdef SPARK_TEST_HAS_IMGUI
namespace
{
    using SparkEditor::TerrainBrush;
    using SparkEditor::TerrainEditor;
    using SparkEditor::TerrainTool;

    // One metre per sample. Keep the splatmap tiny so every channel can be compared exactly.
    SparkEditor::TerrainData& MakeTestTerrain(TerrainEditor& editor, int resolution = 5)
    {
        editor.CreateNewTerrain(4.f, 5, {10.f, 10.f, 20.f});
        auto* t = editor.GetCurrentTerrain();
        ASSERT_TRUE(t && t->GetTextureLayer(0));
        t->splatmapResolution = resolution;
        t->splatmaps.assign(static_cast<size_t>(resolution) * resolution * 4, 0);
        editor.SetCurrentTool(TerrainTool::PAINT_TEXTURE);
        auto& brush = editor.GetBrushSettings();
        brush.radius = 2.f;
        brush.falloffType = TerrainBrush::LINEAR;
        brush.falloff = 1.f;
        brush.strength = 1.f;
        editor.SetModified(false);
        return *t;
    }
} // namespace

namespace
{
    struct TerrainRuntime
    {
        std::unique_ptr<::World> world = std::make_unique<::World>();
        std::unique_ptr<::World> other = std::make_unique<::World>();
        EngineContext* context = EngineContext::Get();
        bool installed = !context;
        ::World* previous = nullptr;

        TerrainRuntime()
        {
            if (installed)
            {
                EngineContext::SetOwned(std::make_unique<EngineContext>());
                context = EngineContext::Get();
            }
            previous = context->GetWorld();
            context->SetWorld(world.get());
        }
        ~TerrainRuntime()
        {
            context->SetWorld(previous);
            if (installed)
            {
                EngineContext::ResetOwned();
            }
        }
    };
} // namespace

TEST(Wave13EditorTools_CompactedChannelsPublishOnlyToTheBoundTerrain)
{
    TerrainRuntime runtime;
    auto& reg = runtime.world->GetRegistry();
    const auto preview = reg.create();
    reg.emplace<TerrainComponent>(preview);
    TerrainEditor editor;
    auto& terrain = MakeTestTerrain(editor);
    ASSERT_TRUE(reg.any_of<::Transform>(preview));
    // EnTT normally iterates the later insertion first.
    const auto neighbor = reg.create();
    auto& untouched = reg.emplace<TerrainComponent>(neighbor);
    untouched.terrainAssetPath = "Cliffs.sparkterrain";
    untouched.splatmap = {17, 38, 51, 0};
    untouched.dirty = false;
    terrain.GetTextureLayer(0)->diffuseTexture = "Grass.dds";
    auto* stone = terrain.AddTextureLayer("Stone");
    ASSERT_TRUE(stone);
    stone->diffuseTexture = "Stone.dds";
    terrain.SetSplatmapWeight(2, 2, 1, 173);
    editor.ApplyToolAtPosition(terrain.position);
    auto& live = reg.get<TerrainComponent>(preview);
    ASSERT_TRUE(live.splatmap == terrain.splatmaps);
    ASSERT_EQ(live.textureLayerPaths.size(), size_t{2});
    live.dirty = false;
    ASSERT_TRUE(editor.RemoveTextureLayer(0));
    EXPECT_TRUE(live.dirty);
    ASSERT_EQ(live.textureLayerPaths.size(), size_t{1});
    EXPECT_EQ(live.textureLayerPaths.front(), std::string("Stone.dds"));
    EXPECT_TRUE(live.splatmap == terrain.splatmaps);
    EXPECT_EQ(terrain.GetSplatmapWeight(2, 2, 0), uint8_t{173});
    EXPECT_EQ(terrain.GetSplatmapWeight(2, 2, 1), uint8_t{0});
    editor.UndoOperation();
    EXPECT_TRUE(live.splatmap == terrain.splatmaps);
    EXPECT_FALSE(untouched.dirty);
    EXPECT_FALSE(reg.any_of<::Transform>(neighbor));
    EXPECT_TRUE((untouched.splatmap == std::vector<uint8_t>{17, 38, 51, 0}));
}

TEST(Wave13EditorTools_AmbiguousOrInitiallyUnavailableRuntimeDoesNotAcquireLater)
{
    TerrainRuntime runtime;
    auto& reg = runtime.world->GetRegistry();
    const auto a = reg.create(), b = reg.create();
    reg.emplace<TerrainComponent>(a);
    reg.emplace<TerrainComponent>(b);
    TerrainEditor editor;
    auto& terrain = MakeTestTerrain(editor);
    editor.ApplyToolAtPosition(terrain.position);
    EXPECT_EQ(terrain.GetSplatmapWeight(2, 2, 0), uint8_t{255});
    EXPECT_EQ(reg.view<TerrainComponent>().size(), size_t{2});
    EXPECT_TRUE(reg.get<TerrainComponent>(a).heightmap.empty());
    EXPECT_TRUE(reg.get<TerrainComponent>(b).heightmap.empty());
    reg.destroy(b);
    editor.UndoOperation();
    EXPECT_TRUE(reg.get<TerrainComponent>(a).heightmap.empty());
    runtime.context->SetWorld(nullptr);
    TerrainEditor detached;
    MakeTestTerrain(detached);
    runtime.context->SetWorld(runtime.world.get());
    detached.SyncToEngine();
    EXPECT_FALSE(reg.any_of<::Transform>(a));
}

TEST(Wave13EditorTools_RuntimeWorldOrRegistryReplacementCannotReuseAPreviewId)
{
    for (const bool replaceRegistry : {false, true})
    {
        TerrainRuntime runtime;
        auto& original = runtime.world->GetRegistry();
        const auto id = original.create();
        original.emplace<TerrainComponent>(id);
        TerrainEditor editor;
        auto& terrain = MakeTestTerrain(editor);
        ASSERT_TRUE(original.any_of<::Transform>(id));
        if (replaceRegistry)
        {
            original = entt::registry{};
        }
        else
        {
            runtime.context->SetWorld(runtime.other.get());
        }
        auto& current = runtime.context->GetWorld()->GetRegistry();
        const auto replacement = current.create();
        ASSERT_TRUE(replacement == id);
        auto& foreign = current.emplace<TerrainComponent>(replacement);
        foreign.dirty = false;
        editor.ApplyToolAtPosition(terrain.position);
        editor.UndoOperation();
        EXPECT_FALSE(foreign.dirty);
        EXPECT_TRUE(foreign.heightmap.empty());
        EXPECT_FALSE(current.any_of<::Transform>(replacement));
    }
}

TEST(Wave13EditorTools_ChangingDocumentRetiresItsRuntimePreview)
{
    TerrainRuntime runtime;
    SparkEditor::EditorDocument document;
    document.ReplaceWorld(std::make_unique<::World>());
    TerrainEditor editor(&document);
    auto& reg = runtime.world->GetRegistry();
    const auto id = reg.create();
    auto& preview = reg.emplace<TerrainComponent>(id);
    auto& terrain = MakeTestTerrain(editor);
    ASSERT_TRUE(reg.any_of<::Transform>(id));
    const auto before = preview.splatmap;
    preview.dirty = false;
    document.ReplaceWorld(std::make_unique<::World>());
    editor.ApplyToolAtPosition(terrain.position);
    EXPECT_EQ(terrain.GetSplatmapWeight(2, 2, 0), uint8_t{255});
    EXPECT_FALSE(preview.dirty);
    EXPECT_TRUE(preview.splatmap == before);
}

TEST(Wave13EditorTools_UndoAndRedoSkipUnchangedAndMaskedTexels)
{
    TerrainEditor editor;
    auto& t = MakeTestTerrain(editor);
    auto* layer = t.GetTextureLayer(0);
    layer->useAutoPlacement = true;
    layer->maxHeight = 10.f;
    t.heightmap.SetHeight(1, 2, 1.f);
    t.SetSplatmapWeight(3, 2, 0, 255);
    editor.ApplyToolAtPosition(t.position);
    ASSERT_EQ(t.GetSplatmapWeight(2, 2, 0), uint8_t{255});
    ASSERT_EQ(t.GetSplatmapWeight(1, 2, 0), uint8_t{0});
    t.SetSplatmapWeight(1, 2, 0, 19);
    t.SetSplatmapWeight(0, 0, 0, 27);
    t.SetSplatmapWeight(3, 2, 0, 43);
    editor.UndoOperation();
    EXPECT_EQ(t.GetSplatmapWeight(2, 2, 0), uint8_t{0});
    EXPECT_EQ(t.GetSplatmapWeight(1, 2, 0), uint8_t{19});
    EXPECT_EQ(t.GetSplatmapWeight(0, 0, 0), uint8_t{27});
    EXPECT_EQ(t.GetSplatmapWeight(3, 2, 0), uint8_t{43});
    t.SetSplatmapWeight(1, 2, 0, 61);
    editor.RedoOperation();
    EXPECT_EQ(t.GetSplatmapWeight(2, 2, 0), uint8_t{255});
    EXPECT_EQ(t.GetSplatmapWeight(1, 2, 0), uint8_t{61});
    EXPECT_EQ(t.GetSplatmapWeight(0, 0, 0), uint8_t{27});
}

TEST(Wave13EditorTools_RecreatedLayersNeverInheritPaintHistory)
{
    for (const bool inPlace : {false, true})
    {
        TerrainEditor editor;
        auto& t = MakeTestTerrain(editor);
        editor.ApplyToolAtPosition(t.position);
        if (inPlace)
        {
            *t.GetTextureLayer(0) = SparkEditor::TerrainTextureLayer{};
        }
        else
        {
            t.RemoveTextureLayer(0);
            ASSERT_TRUE(t.AddTextureLayer("Grass"));
        }
        t.SetSplatmapWeight(2, 2, 0, 71);
        editor.SetModified(false);
        editor.UndoOperation();
        EXPECT_EQ(t.GetSplatmapWeight(2, 2, 0), uint8_t{71});
        EXPECT_FALSE(editor.IsModified());
    }
}

TEST(Wave13EditorTools_AllBrushProfilesHaveAStableCoreAndFadeToZero)
{
    TerrainBrush brush;
    for (const auto type :
         {TerrainBrush::LINEAR, TerrainBrush::SMOOTH, TerrainBrush::SPHERE, TerrainBrush::SHARP, TerrainBrush::CUSTOM})
    {
        brush.falloffType = type;
        brush.falloff = .5f;
        EXPECT_EQ(brush.EvaluateFalloff(0.f), 1.f);
        EXPECT_EQ(brush.EvaluateFalloff(.5f), 1.f);
        float last = 1.f;
        for (int i = 1; i <= 64; ++i)
        {
            const float sample = brush.EvaluateFalloff(.5f + i / 128.f);
            EXPECT_TRUE(sample >= 0.f && sample <= last);
            last = sample;
        }
        EXPECT_EQ(last, 0.f);
        brush.falloff = 0.f;
        EXPECT_EQ(brush.EvaluateFalloff(.999f), 1.f);
        EXPECT_EQ(brush.EvaluateFalloff(1.f), 0.f);
        EXPECT_EQ(brush.EvaluateFalloff(std::numeric_limits<float>::quiet_NaN()), 0.f);
    }
    brush.falloff = std::numeric_limits<float>::quiet_NaN();
    EXPECT_EQ(brush.EvaluateFalloff(.2f), 0.f);
}

TEST(Wave13EditorTools_StampCombinesRadiusStrengthAndPressureWithoutCrossingChannels)
{
    TerrainEditor editor;
    auto& t = MakeTestTerrain(editor);
    ASSERT_TRUE(t.AddTextureLayer("Stone"));
    auto& brush = editor.GetBrushSettings();
    brush.strength = .5f;
    editor.ApplyToolAtPosition(t.position, .5f);
    EXPECT_TRUE(editor.IsModified());
    EXPECT_EQ(t.GetSplatmapWeight(2, 2, 0), uint8_t{64});
    EXPECT_EQ(t.GetSplatmapWeight(3, 2, 0), uint8_t{32});
    EXPECT_EQ(t.GetSplatmapWeight(2, 4, 0), uint8_t{0});
    EXPECT_EQ(t.GetSplatmapWeight(1, 1, 0), uint8_t{19});
    t.SetSplatmapWeight(2, 2, 1, 197);
    const auto after = t.splatmaps;
    auto* layer = t.GetTextureLayer(0);
    layer->isLocked = true;
    editor.UndoOperation();
    EXPECT_TRUE(t.splatmaps == after);
    layer->isLocked = false;
    editor.UndoOperation();
    EXPECT_EQ(t.GetSplatmapWeight(2, 2, 0), uint8_t{0});
    EXPECT_EQ(t.GetSplatmapWeight(2, 2, 1), uint8_t{197});
    editor.SetModified(false);
    editor.ApplyToolAtPosition(t.position, 0.f);
    EXPECT_FALSE(editor.IsModified());
    editor.RedoOperation();
    EXPECT_TRUE(t.splatmaps == after);
    EXPECT_TRUE(editor.IsModified());
    editor.UndoOperation();
    brush.falloff = .5f;
    editor.ApplyToolAtPosition(t.position, .5f);
    editor.RedoOperation();
    EXPECT_EQ(t.GetSplatmapWeight(3, 2, 0), uint8_t{64});
}

TEST(Wave13EditorTools_WorldHeightAndSlopeMaskAgreeAtFarEdgeOnDifferentResolutions)
{
    TerrainEditor editor;
    auto& t = MakeTestTerrain(editor, 3);
    t.heightmap.scale = 2.f;
    for (int y = 0; y < 5; ++y)
    {
        for (int x = 0; x < 5; ++x)
        {
            t.heightmap.SetHeight(x, y, x * .5f);
        }
    }
    for (int i : {0, 2, 4})
    {
        const auto normal = editor.CalculateTerrainNormal(i, i);
        EXPECT_NEAR(normal.x, -.70710678f, .00001f);
        EXPECT_NEAR(normal.y, .70710678f, .00001f);
        EXPECT_NEAR(normal.z, 0.f, .00001f);
    }
    auto* layer = t.GetTextureLayer(0);
    layer->useAutoPlacement = true;
    layer->minSlope = 44.f;
    layer->maxSlope = 46.f;
    layer->minHeight = 14.f;
    layer->maxHeight = 14.f;
    layer->placementStrength = .5f;
    editor.AutoGenerateTexturePlacement(0);
    for (int y = 0; y < 3; ++y)
    {
        EXPECT_EQ(t.GetSplatmapWeight(0, y, 0), uint8_t{0});
        EXPECT_EQ(t.GetSplatmapWeight(1, y, 0), uint8_t{0});
        EXPECT_EQ(t.GetSplatmapWeight(2, y, 0), uint8_t{128});
    }
    editor.UndoOperation();
    EXPECT_TRUE(std::all_of(t.splatmaps.begin(), t.splatmaps.end(), [](uint8_t byte) { return byte == 0; }));
    editor.SetModified(false);
    const XMFLOAT3 edge{12.f, 10.f, 22.f};
    layer->maxSlope = 44.f;
    editor.ApplyToolAtPosition(edge);
    EXPECT_FALSE(editor.IsModified());
    layer->maxSlope = 46.f;
    editor.ApplyToolAtPosition(edge);
    EXPECT_EQ(t.GetSplatmapWeight(2, 2, 0), uint8_t{255});
    EXPECT_EQ(t.GetSplatmapWeight(1, 2, 0), uint8_t{0});
    EXPECT_EQ(t.GetSplatmapWeight(2, 1, 0), uint8_t{0});
}

TEST(Wave13EditorTools_PlateauCornersRemainFlatAcrossSmoothingAndMasking)
{
    TerrainEditor editor;
    auto& t = MakeTestTerrain(editor);
    std::fill(t.heightmap.heights.begin(), t.heightmap.heights.end(), 5.f);
    const auto plateau = t.heightmap.heights;
    editor.SetCurrentTool(TerrainTool::SCULPT_SMOOTH);
    editor.ApplyToolAtPosition({8.f, 10.f, 18.f});
    EXPECT_TRUE(t.heightmap.heights == plateau);
    auto* layer = t.GetTextureLayer(0);
    layer->useAutoPlacement = true;
    layer->minSlope = layer->maxSlope = 0.f;
    editor.AutoGenerateTexturePlacement(0);
    for (int y = 0; y < 5; ++y)
    {
        for (int x = 0; x < 5; ++x)
        {
            EXPECT_EQ(t.GetSplatmapWeight(x, y, 0), uint8_t{255});
        }
    }
}

TEST(Wave13EditorTools_InvalidOrProtectedLayersCannotDirtyOrPaintTheTerrain)
{
    TerrainEditor editor;
    auto& t = MakeTestTerrain(editor);
    const auto original = t.splatmaps;
    auto* layer = t.GetTextureLayer(0);
    layer->useAutoPlacement = true;
    const auto blocked = [&]()
    {
        editor.ApplyToolAtPosition(t.position);
        editor.AutoGenerateTexturePlacement(0);
        EXPECT_FALSE(editor.IsModified());
        EXPECT_TRUE(t.splatmaps == original);
    };
    layer->isLocked = true;
    blocked();
    layer->isLocked = false;
    layer->isVisible = false;
    blocked();
    layer->isVisible = true;
    layer->minSlope = 55.f;
    layer->maxSlope = 5.f;
    blocked();
    layer->minSlope = 0.f;
    layer->maxSlope = 91.f;
    blocked();
    layer->maxSlope = 90.f;
    layer->maxHeight = 1.f;
    layer->minHeight = 2.f;
    blocked();
    layer->minHeight = 0.f;
    layer->maxHeight = 100.f;
    t.heightmap.heights.front() = std::numeric_limits<float>::quiet_NaN();
    blocked();
    t.heightmap.heights.front() = 0.f;
    t.splatmaps.pop_back();
    editor.ApplyToolAtPosition(t.position);
    editor.AutoGenerateTexturePlacement(0);
    EXPECT_EQ(t.splatmaps.size(), original.size() - 1);
    t.splatmaps.push_back(0);
    EXPECT_TRUE(t.splatmaps == original);
    EXPECT_FALSE(editor.IsModified());
    editor.ApplyToolAtPosition(t.position);
    EXPECT_TRUE(editor.IsModified());
    EXPECT_EQ(t.GetSplatmapWeight(2, 2, 0), uint8_t{255});
}

TEST(Wave13EditorTools_ToolDispatchAndLayerBoundsKeepWeightsIntact)
{
    TerrainEditor editor;
    auto& t = MakeTestTerrain(editor);
    const auto original = t.splatmaps;
    for (int i = 1; i <= 4; ++i)
    {
        ASSERT_TRUE(t.AddTextureLayer("Rubble"));
    }
    t.GetTextureLayer(4)->useAutoPlacement = true;
    editor.AutoGenerateTexturePlacement(4);
    editor.AutoGenerateTexturePlacement(-1);
    for (const auto tool : {TerrainTool::PAINT_DETAIL, TerrainTool::PAINT_TREES, TerrainTool::MEASURE})
    {
        editor.SetCurrentTool(tool);
        editor.ApplyToolAtPosition(t.position);
    }
    editor.SetCurrentTool(TerrainTool::PAINT_TEXTURE);
    editor.ApplyToolAtPosition({13.f, 10.f, 20.f});
    editor.ApplyToolAtPosition(t.position, std::numeric_limits<float>::infinity());
    auto& brush = editor.GetBrushSettings();
    brush.radius = 0.f;
    editor.ApplyToolAtPosition(t.position);
    brush.radius = 2.f;
    brush.falloff = -1.f;
    editor.ApplyToolAtPosition(t.position);
    EXPECT_TRUE(t.splatmaps == original);
    EXPECT_FALSE(editor.IsModified());
    t.SetSplatmapWeight(2, 2, 0, 8);
    t.SetSplatmapWeight(2, 2, 1, 47);
    t.SetSplatmapWeight(2, 2, 3, 92);
    t.GetTextureLayer(1)->isLocked = true;
    t.RemoveTextureLayer(1);
    ASSERT_EQ(t.textureLayers.size(), size_t{5});
    t.RemoveTextureLayer(0);
    ASSERT_EQ(t.textureLayers.size(), size_t{4});
    EXPECT_TRUE(t.GetTextureLayer(0)->isLocked);
    EXPECT_EQ(t.GetSplatmapWeight(2, 2, 0), uint8_t{47});
    EXPECT_EQ(t.GetSplatmapWeight(2, 2, 2), uint8_t{92});
    EXPECT_EQ(t.GetSplatmapWeight(2, 2, 3), uint8_t{0});
}

TEST(Wave13EditorTools_SculptUsesTheDisplayedFalloffAndTerrainReplacementClearsPaintHistory)
{
    TerrainEditor editor;
    auto& t = MakeTestTerrain(editor);
    auto& brush = editor.GetBrushSettings();
    editor.SetCurrentTool(TerrainTool::SCULPT_RAISE);
    editor.ApplyToolAtPosition(t.position);
    EXPECT_EQ(t.heightmap.GetHeight(3, 2), .5f);
    brush.falloff = 0.f;
    editor.SetCurrentTool(TerrainTool::SCULPT_LOWER);
    editor.ApplyToolAtPosition(t.position);
    EXPECT_EQ(t.heightmap.GetHeight(3, 2), -.5f);
    EXPECT_EQ(t.heightmap.GetHeight(4, 2), 0.f);
    editor.SetCurrentTool(TerrainTool::PAINT_TEXTURE);
    editor.ApplyToolAtPosition(t.position);
    editor.UndoOperation();
    auto& next = MakeTestTerrain(editor);
    next.SetSplatmapWeight(2, 2, 0, 37);
    const auto untouched = next.splatmaps;
    editor.RedoOperation();
    EXPECT_TRUE(next.splatmaps == untouched);
    EXPECT_FALSE(editor.IsModified());
}

TEST(Wave13EditorTools_TextureStampShortcutBelongsToFocusedPanelAndHonorsLock)
{
    struct ImGuiSession
    {
        ImGuiContext* previous = ImGui::GetCurrentContext();
        ImGuiContext* current = ImGui::CreateContext();
        ~ImGuiSession()
        {
            ImGui::DestroyContext(current);
            ImGui::SetCurrentContext(previous);
        }
    } session;
    ImGui::SetCurrentContext(session.current);
    auto& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.ConfigMacOSXBehaviors = false;
    io.DisplaySize = ImVec2(1024.f, 1800.f);
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    unsigned char* pixels = nullptr;
    int width = 0, height = 0;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
    Spark::Ui::Install(
        session.current,
        Spark::Ui::GenerateTokens(Spark::Ui::BuiltinSeed(Spark::Ui::PaletteId::Ember), Spark::Ui::Appearance::Dark),
        1.25f, 1.f, false);
    TerrainEditor editor;
    editor.SetSize(350.f, 1650.f);
    auto& t = MakeTestTerrain(editor);
    editor.GetBrushSettings().strength = .25f;
    bool focus = true;
    const auto frame = [&]
    {
        ImGui::NewFrame();
        if (focus)
        {
            ImGui::SetNextWindowFocus();
        }
        editor.Render();
        if (!focus)
        {
            ImGui::SetNextWindowFocus();
        }
        ImGui::Begin("Separate panel");
        ImGui::TextUnformatted("Different shortcut owner");
        ImGui::End();
        ImGui::EndFrame();
    };
    const auto stamp = [&]
    {
        frame();
        frame();
        io.AddKeyEvent(ImGuiMod_Ctrl, true);
        io.AddKeyEvent(ImGuiMod_Shift, true);
        frame();
        io.AddKeyEvent(ImGuiKey_T, true);
        frame();
        frame();
        io.AddKeyEvent(ImGuiKey_T, false);
        io.AddKeyEvent(ImGuiMod_Shift, false);
        io.AddKeyEvent(ImGuiMod_Ctrl, false);
        frame();
    };
    stamp();
    ASSERT_EQ(t.GetSplatmapWeight(2, 2, 0), uint8_t{64});
    focus = false;
    stamp();
    EXPECT_EQ(t.GetSplatmapWeight(2, 2, 0), uint8_t{64});
    focus = true;
    t.GetTextureLayer(0)->isLocked = true;
    stamp();
    EXPECT_EQ(t.GetSplatmapWeight(2, 2, 0), uint8_t{64});
    t.GetTextureLayer(0)->isLocked = false;
    stamp();
    EXPECT_EQ(t.GetSplatmapWeight(2, 2, 0), uint8_t{128});
}
#endif
