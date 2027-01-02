/**
 * @file TestEditorSubsystemsReal.cpp
 * @brief Production-source tests for the editor subsystems that had none
 *
 * Every test here drives the real classes:
 *   - SparkEditor::TerrainEditor writing a .sparkterrain and Spark::Graphics::TerrainRenderer reading it,
 *     which is the editor-to-runtime path that shipped with a 3-byte field-width desync and no coverage.
 *   - SparkEditor::PrefabManager instantiating, applying and reverting against a real SceneFile.
 *   - SparkEditor::PerformanceProfiler being fed a real frame delta.
 *
 * There are no reimplementations in this file.
 */

#include "TestFramework.h"

#include "Prefabs/PrefabManager.h"
#include "Profiler/PerformanceProfiler.h"
#include "Panels/MaterialEditorPanel.h"
#include "Panels/MaterialPreview.h"
#include "Panels/MaterialPreviewTexture.h"

#include <cmath>
#include <limits>
#include <numbers>
#include "Panels/AssetBrowserPanel.h"
#include "Panels/AssetBrowserPreview.h"
#include "Panels/AssetImportDirectory.h"
#include "Panels/DevicePreview.h"
#include "SceneSystem/SceneFile.h"
#include "Terrain/TerrainEditor.h"
#include "Utils/FileUtils.h"

#include "Core/EngineContext.h"
#include "Core/GraphicsPresets.h"
#include "Engine/ECS/Components.h"
#include "Game/PlayPacing.h"

#include "Engine/ECS/Components/TerrainComponents.h"
#include "Graphics/TerrainRenderer.h"
#include <Spark/JsonUtils.h>

#ifdef _WIN32
#include <windows.h>
#endif

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <sstream>
#include <streambuf>
#include <string>
#include <vector>

namespace
{
    /// @brief Unique scratch directory for one test, removed by the destructor.
    class ScratchDir
    {
      public:
        explicit ScratchDir(const std::string& tag)
        {
            static int counter = 0;
            m_path = std::filesystem::temp_directory_path() /
                     ("spark_editor_subsystems_" + tag + "_" + std::to_string(++counter));
            std::error_code ec;
            std::filesystem::remove_all(m_path, ec);
            std::filesystem::create_directories(m_path, ec);
        }

        ~ScratchDir()
        {
            std::error_code ec;
            std::filesystem::remove_all(m_path, ec);
        }

        ScratchDir(const ScratchDir&) = delete;
        ScratchDir& operator=(const ScratchDir&) = delete;

        std::string File(const std::string& name) const { return (m_path / name).string(); }
        const std::filesystem::path& Path() const { return m_path; }

      private:
        std::filesystem::path m_path;
    };

    class MaterialWorkingDirectoryGuard
    {
      public:
        explicit MaterialWorkingDirectoryGuard(const std::filesystem::path& next)
            : m_previous(std::filesystem::current_path())
        {
            std::filesystem::current_path(next);
        }
        ~MaterialWorkingDirectoryGuard()
        {
            std::error_code error;
            std::filesystem::current_path(m_previous, error);
        }
        MaterialWorkingDirectoryGuard(const MaterialWorkingDirectoryGuard&) = delete;
        MaterialWorkingDirectoryGuard& operator=(const MaterialWorkingDirectoryGuard&) = delete;

      private:
        std::filesystem::path m_previous;
    };

    /// @brief Build a small authored terrain in the editor: heights, a bound texture layer, a detail mesh.
    void AuthorTerrain(SparkEditor::TerrainEditor& editor, int resolution)
    {
        editor.CreateNewTerrain(500.0f, resolution);
        SparkEditor::TerrainData* terrain = editor.GetCurrentTerrain();
        ASSERT_TRUE(terrain != nullptr);

        terrain->name = "RoundTrip";
        terrain->generateCollider = false;
        terrain->lodLevels = 3;
        terrain->lodBias = 2.5f;
        terrain->heightmap.scale = 1.25f;
        terrain->heightmap.minHeight = -4.0f;
        terrain->heightmap.maxHeight = 77.0f;
        for (size_t i = 0; i < terrain->heightmap.heights.size(); ++i)
            terrain->heightmap.heights[i] = static_cast<float>(i) * 0.5f;

        SparkEditor::TerrainTextureLayer* layer = terrain->GetTextureLayer(0);
        ASSERT_TRUE(layer != nullptr);
        layer->name = "Grass";
        layer->diffuseTexture = "Textures/Terrain/Grass_D.png";
        layer->normalTexture = "Textures/Terrain/Grass_N.png";
        layer->tiling = {4.0f, 8.0f};
        layer->metallic = 0.25f;
        layer->roughness = 0.75f;

        auto detail = std::make_unique<SparkEditor::TerrainDetailMesh>();
        detail->name = "Bushes";
        detail->meshPath = "Meshes/Bush.fbx";
        detail->density = 3.5f;
        terrain->detailMeshes.push_back(std::move(detail));
        terrain->detailInstances.resize(1);
        terrain->detailInstances[0] = {{1.0f, 2.0f, 3.0f}, {4.0f, 5.0f, 6.0f}};

        if (!terrain->splatmaps.empty())
            terrain->splatmaps[0] = 200;
    }
} // namespace

// ============================================================================
// .sparkterrain: editor writer versus runtime reader
// ============================================================================

TEST(EditorSubsystemsReal_TerrainRoundTripsFromEditorWriterToRuntimeReader)
{
    ScratchDir scratch("terrain_roundtrip");
    const std::string path = scratch.File("round.sparkterrain");

    SparkEditor::TerrainEditor editor;
    AuthorTerrain(editor, 17);
    ASSERT_TRUE(editor.SaveTerrain(path));

    TerrainComponent component;
    ASSERT_TRUE(Spark::Graphics::TerrainRenderer::LoadSparkTerrain(path, component));

    // Field widths must agree, or every field after generateCollider is read at the wrong offset.
    EXPECT_EQ(component.heightmapResolution, 17);
    EXPECT_NEAR(component.terrainSize, 500.0f, 0.001f);
    EXPECT_EQ(component.lodLevels, 3);
    EXPECT_NEAR(component.lodBias, 2.5f, 0.001f);
    EXPECT_FALSE(component.generateCollider);
    EXPECT_NEAR(component.heightScale, 1.25f, 0.001f);
    EXPECT_NEAR(component.minHeight, -4.0f, 0.001f);
    EXPECT_NEAR(component.maxHeight, 77.0f, 0.001f);

    ASSERT_EQ(component.heightmap.size(), static_cast<size_t>(17 * 17));
    EXPECT_NEAR(component.heightmap[0], 0.0f, 0.0001f);
    EXPECT_NEAR(component.heightmap[10], 5.0f, 0.0001f);
    EXPECT_NEAR(component.heightmap.back(), static_cast<float>(17 * 17 - 1) * 0.5f, 0.0001f);

    EXPECT_EQ(component.splatmapResolution, 512);
    ASSERT_EQ(component.splatmap.size(), static_cast<size_t>(512) * 512 * 4);
    EXPECT_EQ(static_cast<int>(component.splatmap[0]), 200);
}

TEST(EditorSubsystemsReal_TerrainLayerBindingsReachTheRuntimeAsTexturePaths)
{
    ScratchDir scratch("terrain_layers");
    const std::string path = scratch.File("layers.sparkterrain");

    SparkEditor::TerrainEditor editor;
    AuthorTerrain(editor, 9);
    ASSERT_TRUE(editor.SaveTerrain(path));

    TerrainComponent component;
    ASSERT_TRUE(Spark::Graphics::TerrainRenderer::LoadSparkTerrain(path, component));

    // textureLayerPaths is a texture path list, not a display-name list.
    ASSERT_EQ(component.textureLayerPaths.size(), static_cast<size_t>(1));
    EXPECT_EQ(component.textureLayerPaths[0], std::string("Textures/Terrain/Grass_D.png"));
    EXPECT_NE(component.textureLayerPaths[0], std::string("Grass"));
}

TEST(EditorSubsystemsReal_TerrainEditorReloadKeepsLayerAndDetailAuthoring)
{
    ScratchDir scratch("terrain_editor_reload");
    const std::string path = scratch.File("authoring.sparkterrain");

    SparkEditor::TerrainEditor writer;
    AuthorTerrain(writer, 9);
    ASSERT_TRUE(writer.SaveTerrain(path));

    SparkEditor::TerrainEditor reader;
    ASSERT_TRUE(reader.LoadTerrain(path));
    SparkEditor::TerrainData* terrain = reader.GetCurrentTerrain();
    ASSERT_TRUE(terrain != nullptr);

    EXPECT_EQ(terrain->name, std::string("RoundTrip"));
    ASSERT_EQ(terrain->textureLayers.size(), static_cast<size_t>(1));
    EXPECT_EQ(terrain->textureLayers[0]->diffuseTexture, std::string("Textures/Terrain/Grass_D.png"));
    EXPECT_EQ(terrain->textureLayers[0]->normalTexture, std::string("Textures/Terrain/Grass_N.png"));
    EXPECT_NEAR(terrain->textureLayers[0]->tiling.x, 4.0f, 0.001f);
    EXPECT_NEAR(terrain->textureLayers[0]->tiling.y, 8.0f, 0.001f);
    EXPECT_NEAR(terrain->textureLayers[0]->metallic, 0.25f, 0.001f);
    EXPECT_NEAR(terrain->textureLayers[0]->roughness, 0.75f, 0.001f);

    ASSERT_EQ(terrain->detailMeshes.size(), static_cast<size_t>(1));
    EXPECT_EQ(terrain->detailMeshes[0]->meshPath, std::string("Meshes/Bush.fbx"));
    ASSERT_EQ(terrain->detailInstances.size(), static_cast<size_t>(1));
    ASSERT_EQ(terrain->detailInstances[0].size(), static_cast<size_t>(2));
    EXPECT_NEAR(terrain->detailInstances[0][1].y, 5.0f, 0.001f);

    EXPECT_EQ(reader.GetTerrainFilePath(), path);
}

TEST(EditorSubsystemsReal_TruncatedTerrainFileIsRejectedByBothReaders)
{
    ScratchDir scratch("terrain_truncated");
    const std::string full = scratch.File("full.sparkterrain");
    const std::string truncated = scratch.File("truncated.sparkterrain");

    SparkEditor::TerrainEditor editor;
    AuthorTerrain(editor, 9);
    ASSERT_TRUE(editor.SaveTerrain(full));

    std::vector<char> bytes;
    {
        std::ifstream in(full, std::ios::binary);
        bytes.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }
    ASSERT_TRUE(bytes.size() > 64);
    {
        std::ofstream out(truncated, std::ios::binary);
        out.write(bytes.data(), 48);
    }

    TerrainComponent component;
    EXPECT_FALSE(Spark::Graphics::TerrainRenderer::LoadSparkTerrain(truncated, component));
    // A rejected load must leave the component untouched, not zero-filled and reported as loaded.
    EXPECT_TRUE(component.heightmap.empty());

    SparkEditor::TerrainEditor reload;
    EXPECT_FALSE(reload.LoadTerrain(truncated));
}

TEST(EditorSubsystemsReal_HostileTerrainHeaderDoesNotSizeAnAllocation)
{
    ScratchDir scratch("terrain_hostile");
    const std::string path = scratch.File("hostile.sparkterrain");

    namespace Format = Spark::Graphics::SparkTerrain;
    {
        std::ofstream out(path, std::ios::binary);
        const uint32_t magic = Format::kMagic;
        const uint32_t version = Format::kVersion;
        const uint32_t nameLen = 0;
        const float size = 100.0f;
        const float pos[3] = {0.0f, 0.0f, 0.0f};
        const int32_t lodLevels = 1;
        const float lodBias = 1.0f;
        const uint8_t collider = 1;
        const int32_t huge = 1 << 30; // 1,073,741,824 samples per side
        const float heightParams[3] = {1.0f, 0.0f, 1.0f};

        out.write(reinterpret_cast<const char*>(&magic), sizeof(magic));
        out.write(reinterpret_cast<const char*>(&version), sizeof(version));
        out.write(reinterpret_cast<const char*>(&nameLen), sizeof(nameLen));
        out.write(reinterpret_cast<const char*>(&size), sizeof(size));
        out.write(reinterpret_cast<const char*>(pos), sizeof(pos));
        out.write(reinterpret_cast<const char*>(&lodLevels), sizeof(lodLevels));
        out.write(reinterpret_cast<const char*>(&lodBias), sizeof(lodBias));
        out.write(reinterpret_cast<const char*>(&collider), sizeof(collider));
        out.write(reinterpret_cast<const char*>(&huge), sizeof(huge));
        out.write(reinterpret_cast<const char*>(&huge), sizeof(huge));
        out.write(reinterpret_cast<const char*>(heightParams), sizeof(heightParams));
    }

    TerrainComponent component;
    EXPECT_FALSE(Spark::Graphics::TerrainRenderer::LoadSparkTerrain(path, component));
    EXPECT_TRUE(component.heightmap.empty());

    SparkEditor::TerrainEditor editor;
    EXPECT_FALSE(editor.LoadTerrain(path));
}

TEST(EditorSubsystemsReal_TerrainSaveAndLoadShareOneDefaultLocation)
{
    const std::string defaultPath = SparkEditor::TerrainEditor::DefaultTerrainPath("My Terrain");
    EXPECT_STR_CONTAINS(defaultPath, "Assets/Terrains/");
    EXPECT_STR_CONTAINS(defaultPath, ".sparkterrain");
    // Illegal filename characters are replaced rather than producing an unreachable nested path.
    EXPECT_EQ(SparkEditor::TerrainEditor::DefaultTerrainPath("a/b"), std::string("Assets/Terrains/a_b.sparkterrain"));
}

TEST(EditorSubsystemsReal_TerrainSaveCreatesItsParentDirectory)
{
    ScratchDir scratch("terrain_mkdir");
    const std::string nested = (scratch.Path() / "Assets" / "Terrains" / "nested.sparkterrain").string();

    SparkEditor::TerrainEditor editor;
    AuthorTerrain(editor, 5);
    ASSERT_TRUE(editor.SaveTerrain(nested));
    EXPECT_TRUE(std::filesystem::exists(nested));
    EXPECT_EQ(editor.GetTerrainFilePath(), nested);
}

// ============================================================================
// SyncToEngine against a World whose terrain entity carries no engine Transform
// ============================================================================

namespace
{
    /// Install a static World on the process-wide EngineContext for one test and
    /// put the previous pointer back on every exit path (ASSERT_* throws).
    /// SetWorld(nullptr) erases the registration, so a null previous pointer is
    /// restored exactly too.
    class ScopedContextWorld
    {
      public:
        ScopedContextWorld()
        {
            if (!EngineContext::Get())
                EngineContext::SetOwned(std::make_unique<EngineContext>());
            m_ctx = EngineContext::Get();
            m_previous = m_ctx->GetWorld();
            m_ctx->SetWorld(&Instance());
        }
        ~ScopedContextWorld()
        {
            Instance().GetRegistry().clear();
            m_ctx->SetWorld(m_previous);
        }
        static ::World& Instance()
        {
            static ::World s_world; // Static: the context must never point at a dead frame object.
            return s_world;
        }

      private:
        EngineContext* m_ctx = nullptr;
        ::World* m_previous = nullptr;
    };

    size_t CountTerrainEntities(entt::registry& reg)
    {
        size_t count = 0;
        for ([[maybe_unused]] auto entity : reg.view<TerrainComponent>())
            ++count;
        return count;
    }
} // namespace

TEST(EditorSubsystemsReal_TerrainSyncAttachesTheEngineTransformToAnAdoptedEntity)
{
    // The editor adopts the first entity carrying a TerrainComponent from the
    // process-wide World. Two defects met here: inside namespace SparkEditor
    // the unqualified "Transform" resolved to the scene-file
    // SparkEditor::Transform, so the entity never carried the engine
    // ::Transform the terrain systems read (TerrainSystem views
    // <TerrainComponent, Transform>, so it never visited the editor's entity);
    // and an adopted entity without the expected component tripped entt's
    // "Set does not contain entity" assertion (ASan lane, shuffled order,
    // SparkTests aborted with SIGABRT). A TerrainComponent without a Transform
    // is a legitimate runtime state: the reflected scene serializer attaches
    // only the components a scene lists.
    ScopedContextWorld scope;
    auto& reg = ScopedContextWorld::Instance().GetRegistry();
    const entt::entity bare = reg.create();
    reg.emplace<TerrainComponent>(bare);
    ASSERT_FALSE(reg.any_of<::Transform>(bare));

    // CreateNewTerrain runs UpdateTerrainMesh, which is the first SyncToEngine:
    // that call must adopt the bare entity and attach the engine transform.
    SparkEditor::TerrainEditor editor;
    editor.CreateNewTerrain(250.0f, 5, XMFLOAT3{1.0f, 2.0f, 3.0f});
    ASSERT_TRUE(reg.valid(bare));
    ASSERT_TRUE(reg.any_of<::Transform>(bare));
    EXPECT_EQ(reg.get<::Transform>(bare).position.x, 1.0f);
    EXPECT_EQ(reg.get<::Transform>(bare).position.y, 2.0f);
    EXPECT_EQ(reg.get<::Transform>(bare).position.z, 3.0f);
    EXPECT_EQ(reg.get<TerrainComponent>(bare).heightmapResolution, 5);
    EXPECT_TRUE(reg.get<TerrainComponent>(bare).dirty);
    EXPECT_EQ(CountTerrainEntities(reg), 1u);

    // A later sync updates the same transform in place and still adopts
    // rather than creating a second terrain entity.
    editor.GetCurrentTerrain()->position = XMFLOAT3{4.0f, 5.0f, 6.0f};
    editor.SyncToEngine();
    EXPECT_EQ(reg.get<::Transform>(bare).position.x, 4.0f);
    EXPECT_EQ(reg.get<::Transform>(bare).position.z, 6.0f);
    EXPECT_EQ(CountTerrainEntities(reg), 1u);
}

// ============================================================================
// PrefabManager against a real SceneFile
// ============================================================================

namespace
{
    const SparkEditor::SceneObject* FindObject(const SparkEditor::SceneFile& scene, uint64_t id)
    {
        auto it = std::find_if(scene.objects.begin(), scene.objects.end(), [id](const SparkEditor::SceneObject& obj)
                               { return static_cast<uint64_t>(obj.id) == id; });
        return it == scene.objects.end() ? nullptr : &(*it);
    }
} // namespace

TEST(EditorSubsystemsReal_PrefabInstantiationMaterializesRotationAndComponents)
{
    SparkEditor::SceneFile scene;
    SparkEditor::PrefabManager manager;
    ASSERT_TRUE(manager.Initialize());
    manager.SetScene(&scene);

    SparkEditor::PrefabAsset* player = manager.GetPrefab("FPS Player");
    ASSERT_TRUE(player != nullptr);
    SparkEditor::SerializedComponent transform;
    transform.typeName = "Transform";
    transform.properties["position"] = XMFLOAT3{1.0f, 2.0f, 3.0f};
    transform.properties["rotation"] = XMFLOAT4{0.0f, 0.7071f, 0.0f, 0.7071f};
    transform.properties["scale"] = XMFLOAT3{2.0f, 2.0f, 2.0f};
    player->AddComponent(transform);

    const uint64_t entityId = manager.InstantiatePrefab("FPS Player");
    ASSERT_TRUE(entityId != 0);

    const SparkEditor::SceneObject* obj = FindObject(scene, entityId);
    ASSERT_TRUE(obj != nullptr);
    EXPECT_NEAR(obj->transform.position.y, 2.0f, 0.001f);
    EXPECT_NEAR(obj->transform.scale.x, 2.0f, 0.001f);
    // Rotation was silently dropped before; a prefab authored facing sideways instantiated facing forward.
    EXPECT_NEAR(obj->transform.rotation.y, 0.7071f, 0.001f);
    EXPECT_NEAR(obj->transform.rotation.w, 0.7071f, 0.001f);

    // Camera, RigidBody and Collider must reach the instance, not just Transform.
    EXPECT_TRUE(std::find(obj->componentTypes.begin(), obj->componentTypes.end(), SparkEditor::ComponentType::CAMERA) !=
                obj->componentTypes.end());
    EXPECT_TRUE(std::find(obj->componentTypes.begin(), obj->componentTypes.end(),
                          SparkEditor::ComponentType::RIGID_BODY) != obj->componentTypes.end());
    EXPECT_TRUE(std::find(obj->componentTypes.begin(), obj->componentTypes.end(),
                          SparkEditor::ComponentType::COLLIDER) != obj->componentTypes.end());
}

TEST(EditorSubsystemsReal_ApplyPrefabToInstancesWritesTheScene)
{
    SparkEditor::SceneFile scene;
    SparkEditor::PrefabManager manager;
    ASSERT_TRUE(manager.Initialize());
    manager.SetScene(&scene);

    const uint64_t entityId = manager.InstantiatePrefab("Point Light");
    ASSERT_TRUE(entityId != 0);

    // Move the template, then apply.
    SparkEditor::PrefabAsset* light = manager.GetPrefab("Point Light");
    ASSERT_TRUE(light != nullptr);
    SparkEditor::SerializedComponent transform;
    transform.typeName = "Transform";
    transform.properties["position"] = XMFLOAT3{9.0f, 9.0f, 9.0f};
    transform.properties["rotation"] = XMFLOAT4{0.0f, 0.0f, 0.0f, 1.0f};
    transform.properties["scale"] = XMFLOAT3{1.0f, 1.0f, 1.0f};
    light->AddComponent(transform);

    EXPECT_EQ(manager.ApplyPrefabToInstances("Point Light"), 1);

    const SparkEditor::SceneObject* obj = FindObject(scene, entityId);
    ASSERT_TRUE(obj != nullptr);
    EXPECT_NEAR(obj->transform.position.x, 9.0f, 0.001f);
    EXPECT_NEAR(obj->transform.position.z, 9.0f, 0.001f);
}

TEST(EditorSubsystemsReal_ApplyPrefabReportsZeroWhenItCannotWriteAnything)
{
    SparkEditor::PrefabManager manager;
    ASSERT_TRUE(manager.Initialize());

    // No scene is set, so nothing can be updated. The old code still counted and logged instances.
    manager.RegisterInstance(4242, "Point Light");
    EXPECT_EQ(manager.ApplyPrefabToInstances("Point Light"), 0);

    // A tracked instance whose scene object is gone is not an update either.
    SparkEditor::SceneFile scene;
    manager.SetScene(&scene);
    EXPECT_EQ(manager.ApplyPrefabToInstances("Point Light"), 0);
}

TEST(EditorSubsystemsReal_ApplyPrefabRespectsInstanceOverridesAndRevertClearsThem)
{
    SparkEditor::SceneFile scene;
    SparkEditor::PrefabManager manager;
    ASSERT_TRUE(manager.Initialize());
    manager.SetScene(&scene);

    const uint64_t entityId = manager.InstantiatePrefab("Point Light");
    ASSERT_TRUE(entityId != 0);
    ASSERT_TRUE(manager.SetInstanceOverride(entityId, "Transform", "position", XMFLOAT3{5.0f, 5.0f, 5.0f}));

    auto* obj = const_cast<SparkEditor::SceneObject*>(FindObject(scene, entityId));
    ASSERT_TRUE(obj != nullptr);
    obj->transform.position = {5.0f, 5.0f, 5.0f};

    SparkEditor::PrefabAsset* light = manager.GetPrefab("Point Light");
    ASSERT_TRUE(light != nullptr);
    SparkEditor::SerializedComponent transform;
    transform.typeName = "Transform";
    transform.properties["position"] = XMFLOAT3{1.0f, 1.0f, 1.0f};
    transform.properties["scale"] = XMFLOAT3{3.0f, 3.0f, 3.0f};
    light->AddComponent(transform);

    EXPECT_EQ(manager.ApplyPrefabToInstances("Point Light"), 1);
    obj = const_cast<SparkEditor::SceneObject*>(FindObject(scene, entityId));
    ASSERT_TRUE(obj != nullptr);
    EXPECT_NEAR(obj->transform.position.x, 5.0f, 0.001f); // overridden, kept
    EXPECT_NEAR(obj->transform.scale.x, 3.0f, 0.001f);    // not overridden, synced

    EXPECT_TRUE(manager.RevertProperty(entityId, "Transform", "position"));
    obj = const_cast<SparkEditor::SceneObject*>(FindObject(scene, entityId));
    ASSERT_TRUE(obj != nullptr);
    EXPECT_NEAR(obj->transform.position.x, 1.0f, 0.001f);

    EXPECT_TRUE(manager.RevertInstance(entityId));
    EXPECT_FALSE(manager.RevertInstance(999999));
}

TEST(EditorSubsystemsReal_RevertInstanceClearsRecordedOverridesSoApplyWritesAgain)
{
    SparkEditor::SceneFile scene;
    SparkEditor::PrefabManager manager;
    ASSERT_TRUE(manager.Initialize());
    manager.SetScene(&scene);

    const uint64_t entityId = manager.InstantiatePrefab("Point Light");
    ASSERT_TRUE(entityId != 0);

    SparkEditor::PrefabAsset* light = manager.GetPrefab("Point Light");
    ASSERT_TRUE(light != nullptr);
    SparkEditor::SerializedComponent transform;
    transform.typeName = "Transform";
    transform.properties["position"] = XMFLOAT3{1.0f, 1.0f, 1.0f};
    light->AddComponent(transform);

    // Record an override and give the scene object the overridden value.
    ASSERT_TRUE(manager.SetInstanceOverride(entityId, "Transform", "position", XMFLOAT3{5.0f, 5.0f, 5.0f}));
    auto* obj = const_cast<SparkEditor::SceneObject*>(FindObject(scene, entityId));
    ASSERT_TRUE(obj != nullptr);
    obj->transform.position = {5.0f, 5.0f, 5.0f};

    const auto overrideCount = [&manager](uint64_t id) -> std::size_t
    {
        for (const auto& instance : manager.GetInstances("Point Light"))
        {
            if (instance.entityId == id)
                return instance.overrides.size();
        }
        return 0u;
    };
    ASSERT_TRUE(overrideCount(entityId) == 1u);

    // Half one: a recorded override survives a prefab apply, value and record both.
    EXPECT_EQ(manager.ApplyPrefabToInstances("Point Light"), 1);
    obj = const_cast<SparkEditor::SceneObject*>(FindObject(scene, entityId));
    ASSERT_TRUE(obj != nullptr);
    EXPECT_NEAR(obj->transform.position.x, 5.0f, 0.001f);
    EXPECT_TRUE(overrideCount(entityId) == 1u);

    // Half two: RevertInstance must actually clear the record, not merely return
    // true. A bool alone cannot distinguish a real revert from a no-op, and a
    // stale override would go on shielding the property from every later apply.
    EXPECT_TRUE(manager.RevertInstance(entityId));
    EXPECT_TRUE(overrideCount(entityId) == 0u);

    // With the record gone, the next apply writes the prefab's value through.
    obj = const_cast<SparkEditor::SceneObject*>(FindObject(scene, entityId));
    ASSERT_TRUE(obj != nullptr);
    obj->transform.position = {9.0f, 9.0f, 9.0f};
    EXPECT_EQ(manager.ApplyPrefabToInstances("Point Light"), 1);
    obj = const_cast<SparkEditor::SceneObject*>(FindObject(scene, entityId));
    ASSERT_TRUE(obj != nullptr);
    EXPECT_NEAR(obj->transform.position.x, 1.0f, 0.001f);
}

TEST(EditorSubsystemsReal_PrefabSaveLoadRoundTripUsesTheRealAsset)
{
    ScratchDir scratch("prefab_io");

    SparkEditor::PrefabManager manager;
    ASSERT_TRUE(manager.Initialize());
    ASSERT_TRUE(manager.SavePrefab("FPS Player", scratch.Path().string()));

    SparkEditor::PrefabManager loader;
    SparkEditor::PrefabAsset* loaded = loader.LoadPrefab(scratch.File("FPS Player.sparkprefab"));
    ASSERT_TRUE(loaded != nullptr);
    EXPECT_EQ(loaded->GetName(), std::string("FPS Player"));
    EXPECT_TRUE(loaded->GetComponent("Transform") != nullptr);
}

// ============================================================================
// PerformanceProfiler frame clock
// ============================================================================

TEST(EditorSubsystemsReal_ProfilerReportsNoSampleBeforeAnyFrame)
{
    SparkEditor::PerformanceProfiler profiler;
    ASSERT_TRUE(profiler.Initialize());
    EXPECT_FALSE(profiler.HasFrameSample());
    EXPECT_NEAR(profiler.GetAverageFrameTimeMs(), 0.0f, 0.0001f);
}

TEST(EditorSubsystemsReal_ProfilerFrameTimeTracksTheRealDelta)
{
    SparkEditor::PerformanceProfiler profiler;
    ASSERT_TRUE(profiler.Initialize());

    // 20 ms per frame.
    for (int i = 0; i < 8; ++i)
        profiler.Update(0.020f);

    EXPECT_TRUE(profiler.HasFrameSample());

    const SparkEditor::FrameProfileData* frame = profiler.GetCurrentFrame();
    ASSERT_TRUE(frame != nullptr);
    // Before the fix frameTime was averaged out of a history seeded from itself, so it was always 0.
    EXPECT_NEAR(frame->frameTime, 20.0f, 0.01f);
    EXPECT_NEAR(frame->fps, 50.0f, 0.1f);
    EXPECT_NEAR(profiler.GetAverageFrameTimeMs(), 20.0f, 0.01f);
    EXPECT_NEAR(profiler.GetP50FrameTimeMs(), 20.0f, 0.01f);
    EXPECT_NEAR(profiler.GetP95FrameTimeMs(), 20.0f, 0.01f);
    EXPECT_NEAR(profiler.GetP99FrameTimeMs(), 20.0f, 0.01f);

    profiler.Shutdown();
}

TEST(Wave40UX_ConfirmedProjectOpenDropsMaterialDraftsWithoutSaving)
{
    ScratchDir scratch("material_project_open");
    const auto first = scratch.Path() / "First" / "Assets";
    const auto second = scratch.Path() / "Second" / "Assets";
    std::filesystem::create_directories(first);
    std::filesystem::create_directories(second);
    const auto firstRoot = Spark::FileUtils::TryPathToUtf8(first);
    const auto secondRoot = Spark::FileUtils::TryPathToUtf8(second);
    ASSERT_TRUE(firstRoot.has_value() && secondRoot.has_value());
    SparkEditor::MaterialEditorPanel panel;
    panel.SetTextureRoot(*firstRoot);
    ASSERT_TRUE(panel.CreateMaterial("Draft", "Shaders/QA.hlsl"));
    panel.SetTextureRoot({});
    EXPECT_TRUE(panel.HasUnsavedChanges());
    panel.ResetForProject(*secondRoot);
    EXPECT_FALSE(panel.HasUnsavedChanges());
    EXPECT_FALSE(panel.IsModified());
    EXPECT_FALSE(panel.CanSaveSelection());
    ASSERT_TRUE(panel.CreateMaterial("Draft", "Shaders/QA.hlsl"));
    ASSERT_TRUE(panel.SaveMaterial());
    EXPECT_TRUE(std::filesystem::is_empty(first));
    EXPECT_TRUE(std::filesystem::is_regular_file(second / "Materials" / "Draft.spkmat"));
}

TEST(EditorSubsystemsReal_MaterialSave_CreatesMissingParent)
{
    ScratchDir scratch("material_first_save");
    MaterialWorkingDirectoryGuard workingDirectory(scratch.Path());
    SparkEditor::MaterialEditorPanel panel;
    panel.CreateMaterial("FirstMaterial", "Shaders/QA.hlsl");
    const auto destination = scratch.Path() / "Assets" / "Materials" / "FirstMaterial.spkmat";
    EXPECT_FALSE(std::filesystem::exists(destination.parent_path()));
    ASSERT_TRUE(panel.SaveMaterial());
    EXPECT_TRUE(std::filesystem::is_regular_file(destination));
    EXPECT_TRUE(std::filesystem::file_size(destination) > 0);
    EXPECT_FALSE(panel.HasUnsavedChanges());
}

TEST(EditorSubsystemsReal_MaterialSave_ParentFileFailureRetainsDirtyState)
{
    ScratchDir scratch("material_parent_file");
    MaterialWorkingDirectoryGuard workingDirectory(scratch.Path());
    const auto blocker = scratch.Path() / "Assets";
    ASSERT_TRUE(Spark::FileUtils::WriteTextFile(blocker.string(), "existing user asset"));
    SparkEditor::MaterialEditorPanel panel;
    panel.CreateMaterial("FirstMaterial", "Shaders/QA.hlsl");
    EXPECT_FALSE(panel.SaveMaterial());
    EXPECT_TRUE(panel.HasUnsavedChanges());
    EXPECT_EQ(Spark::FileUtils::ReadTextFile(blocker.string()).value_or(""), std::string("existing user asset"));
}

TEST(EditorSubsystemsReal_MaterialSave_DestinationDirectoryFailureRetainsDirtyState)
{
    ScratchDir scratch("material_destination_directory");
    MaterialWorkingDirectoryGuard workingDirectory(scratch.Path());
    const auto destination = scratch.Path() / "Assets" / "Materials" / "FirstMaterial.spkmat";
    ASSERT_TRUE(std::filesystem::create_directories(destination));
    SparkEditor::MaterialEditorPanel panel;
    panel.CreateMaterial("FirstMaterial", "Shaders/QA.hlsl");
    EXPECT_FALSE(panel.SaveMaterial());
    EXPECT_TRUE(panel.HasUnsavedChanges());
    EXPECT_TRUE(std::filesystem::is_directory(destination));
}

TEST(EditorSubsystemsReal_MaterialSave_UsesNativeUtf8Path)
{
    ScratchDir scratch("material_utf8");
    MaterialWorkingDirectoryGuard workingDirectory(scratch.Path());
    const auto filename = std::filesystem::path(u8"塗料");
    const auto utf8Name = Spark::FileUtils::TryPathToUtf8(filename);
    ASSERT_TRUE(utf8Name.has_value());
    const auto destination = scratch.Path() / "Assets" / "Materials" / std::filesystem::path(u8"塗料.spkmat");
    SparkEditor::MaterialEditorPanel panel;
    panel.CreateMaterial(*utf8Name, "Shaders/QA.hlsl");
    ASSERT_TRUE(panel.SaveMaterial());
    EXPECT_TRUE(std::filesystem::is_regular_file(destination));
    EXPECT_FALSE(panel.HasUnsavedChanges());
}

TEST(EditorSubsystemsReal_MaterialSave_ReopenPreservesAuthoredValues)
{
    ScratchDir scratch("material_reopen");
    MaterialWorkingDirectoryGuard workingDirectory(scratch.Path());
    const std::string path = scratch.File("Authored.spkmat");
    const std::string authored =
        "name: Authored Material\nshader: Shaders/Custom Shader.hlsl\n"
        "param roughness float 0.248\nparam Vector2 float2 2 3\n"
        "param Vector3 float3 4 5 6\nparam Vector4 float4 7 8 9 10\n"
        "param Tint color 0.1 0.2 0.3 0.4\nparam Count int 17\nparam Enabled bool true\n"
        "param Diffuse texture2d Textures/Color Map.png\nparam Environment texturecube Textures/Sky Cube.dds\n"
        "param Matrix matrix4x4 1 0 0 0 0 2 0 0 0 0 3 0 4 5 6 1\n"
        "texture_slot Albedo 3 Textures/Color Map.png 2 3 0.25 0.5\n"
        "blend_mode 2\ncull_mode 1\ndepth_write false\ndepth_test true\n"
        "cast_shadows false\nreceive_shadows true\nalpha_clip 0.33\nrender_queue 2500\n";
    ASSERT_TRUE(Spark::FileUtils::WriteTextFile(path, authored));
    SparkEditor::MaterialEditorPanel panel;
    panel.OpenMaterial(path);
    EXPECT_FALSE(panel.HasUnsavedChanges());
    ASSERT_TRUE(panel.SaveMaterial());
    const std::string saved = Spark::FileUtils::ReadTextFile(path).value_or("");
    for (const std::string& line : {"name: Authored Material",
                                    "shader: Shaders/Custom Shader.hlsl",
                                    "param roughness float 0.248",
                                    "param Vector2 float2 2 3",
                                    "param Vector3 float3 4 5 6",
                                    "param Vector4 float4 7 8 9 10",
                                    "param Tint color 0.1 0.2 0.3 0.4",
                                    "param Count int 17",
                                    "param Enabled bool true",
                                    "param Diffuse texture2d Textures/Color Map.png",
                                    "param Environment texturecube Textures/Sky Cube.dds",
                                    "param Matrix matrix4x4 1 0 0 0 0 2 0 0 0 0 3 0 4 5 6 1",
                                    "texture_slot Albedo 3 Textures/Color Map.png 2 3 0.25 0.5",
                                    "blend_mode 2",
                                    "cull_mode 1",
                                    "depth_write false",
                                    "depth_test true",
                                    "cast_shadows false",
                                    "receive_shadows true",
                                    "alpha_clip 0.33",
                                    "render_queue 2500"})
    {
        EXPECT_TRUE(saved.find(line) != std::string::npos);
    }
}

TEST(EditorSubsystemsReal_MaterialSave_MissingLoadRetainsSelectionAndDirtyState)
{
    ScratchDir scratch("material_missing_load");
    MaterialWorkingDirectoryGuard workingDirectory(scratch.Path());
    SparkEditor::MaterialEditorPanel panel;
    panel.CreateMaterial("Existing", "Shaders/QA.hlsl");
    panel.OpenMaterial(scratch.File("Missing.spkmat"));
    EXPECT_TRUE(panel.HasUnsavedChanges());
    ASSERT_TRUE(panel.SaveMaterial());
    EXPECT_TRUE(std::filesystem::is_regular_file(scratch.Path() / "Assets/Materials/Existing.spkmat"));
    EXPECT_FALSE(std::filesystem::exists(scratch.Path() / "Missing.spkmat"));
}

TEST(EditorSubsystemsReal_MaterialSave_MalformedLoadRetainsAssetAndDirtyState)
{
    ScratchDir scratch("material_malformed_load");
    MaterialWorkingDirectoryGuard workingDirectory(scratch.Path());
    const std::string path = scratch.File("Malformed.spkmat");
    const std::vector<std::string> invalidRecords = {
        "param roughness float wrong\n", "texture_slot Ambient Occlusion -1 none 1 1 0 0\n",
        "texture_slot Ambient Occlusion wrong none 1 1 0 0\n", "texture_slot Ambient Occlusion 4 none 1 nan 0 0\n",
        "texture_slot Ambient Occlusion 4 none 1 1 0 0\ntexture_slot Ambient Occlusion 4 none 1 1 0 0\n"};
    for (const auto& record : invalidRecords)
    {
        const std::string invalid = "name: Invalid\nshader: Shaders/QA.hlsl\n" + record;
        ASSERT_TRUE(Spark::FileUtils::WriteTextFile(path, invalid));
        SparkEditor::MaterialEditorPanel panel;
        panel.CreateMaterial("Existing", "Shaders/QA.hlsl");
        panel.OpenMaterial(path);
        EXPECT_TRUE(panel.HasUnsavedChanges());
        ASSERT_TRUE(panel.SaveMaterial());
        EXPECT_EQ(Spark::FileUtils::ReadTextFile(path).value_or(""), invalid);
        EXPECT_TRUE(std::filesystem::is_regular_file(scratch.Path() / "Assets/Materials/Existing.spkmat"));
    }
}

namespace
{
    namespace Browser = SparkEditor::AssetBrowserDetail;
    namespace fs = std::filesystem;
    using Browser::PathToUtf8;

    std::string ReadBrowserFile(const fs::path& path)
    {
        std::ifstream input(path, std::ios::binary);
        ASSERT_TRUE(input.good());
        return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
    }

    // A 2 x 1 uncompressed BMP. Red then blue, stored as BGR with two padding bytes.
    void WriteBrowserTexture(const fs::path& file)
    {
        std::array<unsigned char, 62> image{};
        image[0] = 'B';
        image[1] = 'M';
        image[2] = 62;
        image[10] = 54;
        image[14] = 40;
        image[18] = 2;
        image[22] = 1;
        image[26] = 1;
        image[28] = 24;
        image[34] = 8;
        image[56] = 255;
        image[57] = 255;
        std::ofstream output(file, std::ios::binary);
        output.write(reinterpret_cast<const char*>(image.data()), static_cast<std::streamsize>(image.size()));
        output.close();
        ASSERT_TRUE(output.good());
    }

    constexpr const char* kBrowserTriangle = "v 0 0 0\nv 2 0 0\nv 0 1 0\nf 1 2 3\n";

    // A non-indexed triangle by default. Larger variants declare data only, so a
    // budget diagnostic must come from the manifest before opening the buffer.
    void WriteBrowserGltf(const fs::path& path, size_t bytes = 36, size_t vertices = 3, size_t primitives = 1)
    {
        std::ofstream file(path, std::ios::binary);
        file << R"({"asset":{"version":"2.0"},"buffers":[{"uri":"Panel.bin","byteLength":)" << bytes
             << R"(}],"bufferViews":[{"buffer":0,"byteLength":)" << vertices * 12
             << R"(}],"accessors":[{"bufferView":0,"componentType":5126,"type":"VEC3","count":)" << vertices
             << R"(,"min":[0,0,0],"max":[1,1,0]}],"meshes":[{"primitives":[)";
        for (size_t i = 0; i < primitives; ++i)
            file << (i ? "," : "") << R"({"attributes":{"POSITION":0}})";
        file << R"(]}],"nodes":[{"mesh":0}],"scenes":[{"nodes":[0]}],"scene":0})";
        file.close();
        ASSERT_TRUE(file.good());
    }

    void WriteBrowserBuffer(const fs::path& path)
    {
        constexpr std::array<float, 9> positions{0, 0, 0, 1, 0, 0, 0, 1, 0};
        std::ofstream file(path, std::ios::binary);
        file.write(reinterpret_cast<const char*>(positions.data()), sizeof(positions));
        file.close();
        ASSERT_TRUE(file.good());
    }
} // namespace

TEST(Wave36Editing_DropKeepsValidFilesAndRejectsRelativeEmptyAndUnsupportedSources)
{
    ScratchDir scratch("drop_files");
    const auto root = fs::canonical(scratch.Path());
    const auto assets = root / "Assets";
    const auto folder = assets / "Props";
    fs::create_directories(folder);
    fs::create_directory(root / "Folder.obj");
    std::ofstream(root / "Model.obj", std::ios::binary) << kBrowserTriangle;
    std::ofstream(root / "Script.py") << "comment";
    std::ofstream(root / "Empty.png").close();
    WriteBrowserTexture(root / "Color.bmp");
    MaterialWorkingDirectoryGuard cwd(root);
    SparkEditor::AssetBrowserPanel browser;
    browser.SetProjectPath(PathToUtf8(assets));
    ASSERT_TRUE(browser.NavigateToFolder(PathToUtf8(folder)));
    EXPECT_FALSE(browser.ImportDroppedFiles({}));
    EXPECT_FALSE(browser.ImportDroppedFiles({"Model.obj"}));
    ASSERT_TRUE(fs::is_empty(folder));
    const std::vector<std::string> batch{PathToUtf8(root / "Model.obj"),  PathToUtf8(root / "Script.py"),
                                         PathToUtf8(root / "Empty.png"),  PathToUtf8(root / "Missing.bmp"),
                                         PathToUtf8(root / "Folder.obj"), PathToUtf8(root / "Color.bmp")};
    EXPECT_FALSE(browser.ImportDroppedFiles(batch));
    EXPECT_FALSE(browser.LastOperationSucceeded());
    EXPECT_STR_CONTAINS(browser.GetLastOperationMessage(), "2 of 6");
    EXPECT_STR_CONTAINS(browser.GetLastOperationMessage(), "Script.py");
    EXPECT_EQ(browser.GetAssets().size(), 2u);
    EXPECT_EQ(ReadBrowserFile(folder / "Model.obj"), std::string(kBrowserTriangle));
    EXPECT_EQ(ReadBrowserFile(folder / "Color.bmp"), ReadBrowserFile(root / "Color.bmp"));
    for (const auto* rejected : {"Script.py", "Empty.png", "Missing.bmp", "Folder.obj"})
        EXPECT_FALSE(fs::exists(folder / rejected));
    std::error_code linkError;
    fs::create_symlink(root / "Model.obj", root / "Alias.obj", linkError);
#ifdef _WIN32
    if (linkError.value() == ERROR_PRIVILEGE_NOT_HELD)
        std::printf("File-link subcase unavailable without Windows symlink privileges.\n");
    else
#endif
    {
        ASSERT_FALSE(linkError);
        EXPECT_FALSE(browser.ImportDroppedFiles({PathToUtf8(root / "Alias.obj")}));
        EXPECT_FALSE(fs::exists(folder / "Alias.obj"));
    }
    browser.ClearProject();
    EXPECT_FALSE(browser.ImportDroppedFiles({batch.front()}));
    EXPECT_FALSE(fs::exists(folder / "Model_1.obj"));
}

TEST(Wave36Editing_RepeatedDropsReserveAssetsAndOrphanedMetadata)
{
    ScratchDir scratch("drop_suffix");
    const auto root = fs::canonical(scratch.Path());
    const auto assets = root / "Assets";
    fs::create_directory(assets);
    std::ofstream(assets / "Prop.obj") << "existing";
    std::ofstream(assets / "Prop_1.obj.meta") << "existing metadata";
    std::ofstream(root / "Prop.obj", std::ios::binary) << kBrowserTriangle;
    SparkEditor::AssetBrowserPanel browser;
    browser.SetProjectPath(PathToUtf8(assets));
    const auto source = PathToUtf8(root / "Prop.obj");
    ASSERT_TRUE(browser.ImportDroppedFiles({source, source}));
    EXPECT_TRUE(browser.LastOperationSucceeded());
    EXPECT_EQ(ReadBrowserFile(assets / "Prop.obj"), std::string("existing"));
    EXPECT_EQ(ReadBrowserFile(assets / "Prop_1.obj.meta"), std::string("existing metadata"));
    EXPECT_FALSE(fs::exists(assets / "Prop_1.obj"));
    EXPECT_EQ(ReadBrowserFile(assets / "Prop_2.obj"), std::string(kBrowserTriangle));
    EXPECT_EQ(ReadBrowserFile(assets / "Prop_3.obj"), std::string(kBrowserTriangle));
}

TEST(Wave36Editing_DropRejectsAsymmetricMeshAndMapNamesBeforeCopying)
{
    ScratchDir scratch("drop_conflicting_maps");
    const auto root = fs::canonical(scratch.Path());
    const auto assets = root / "Assets";
    fs::create_directory(assets);
    std::ofstream(root / "Brick.obj", std::ios::binary) << kBrowserTriangle;
    WriteBrowserTexture(root / "Brick_albedo.bmp");
    const auto oldMap = assets / "Brick_albedo.bmp";
    std::ofstream(oldMap) << "existing texture";
    SparkEditor::AssetBrowserPanel browser;
    browser.SetProjectPath(PathToUtf8(assets));
    const auto mesh = PathToUtf8(root / "Brick.obj");
    const auto map = PathToUtf8(root / "Brick_albedo.bmp");
    EXPECT_FALSE(browser.ImportDroppedFiles({mesh, map}));
    EXPECT_FALSE(browser.ImportDroppedFiles({map, mesh}));
    for (const auto* material : {"Tile.json", "Tile.spkmat"})
    {
        std::ofstream(root / material) << "Assets/Brick_albedo.bmp";
        EXPECT_FALSE(browser.ImportDroppedFiles({PathToUtf8(root / material), map}));
        EXPECT_FALSE(fs::exists(assets / material));
    }
    EXPECT_FALSE(browser.LastOperationSucceeded());
    EXPECT_EQ(ReadBrowserFile(oldMap), std::string("existing texture"));
    EXPECT_FALSE(fs::exists(assets / "Brick.obj"));
    EXPECT_FALSE(fs::exists(assets / "Brick_albedo_1.bmp"));
    EXPECT_EQ(std::distance(fs::directory_iterator(assets), fs::directory_iterator{}), 1);

    // Both files are otherwise importable when their stems can stay paired.
    ASSERT_TRUE(fs::remove(oldMap));
    ASSERT_TRUE(browser.ImportDroppedFiles({mesh, map}));
    EXPECT_EQ(ReadBrowserFile(assets / "Brick.obj"), std::string(kBrowserTriangle));
    EXPECT_EQ(ReadBrowserFile(oldMap), ReadBrowserFile(root / "Brick_albedo.bmp"));
}

TEST(Wave36Editing_DropRejectsGltfWhenItsBufferWouldBeRenamed)
{
    ScratchDir scratch("drop_linked_buffer");
    const auto root = fs::canonical(scratch.Path());
    const auto assets = root / "Assets";
    fs::create_directory(assets);
    WriteBrowserGltf(root / "Panel.gltf");
    WriteBrowserBuffer(root / "Panel.bin");
    const auto destination = assets / "Panel.bin";
    const auto manifest = assets / "Panel.gltf";
    const std::string oldBytes(36, 'x');
    std::ofstream(destination, std::ios::binary) << oldBytes;
    const std::vector<std::string> drop{PathToUtf8(root / "Panel.gltf"), PathToUtf8(root / "Panel.bin")};
    SparkEditor::AssetBrowserPanel browser;
    browser.SetProjectPath(PathToUtf8(assets));
    EXPECT_FALSE(browser.ImportDroppedFiles(drop));
    EXPECT_FALSE(fs::exists(manifest));
    EXPECT_FALSE(fs::exists(assets / "Panel_1.bin"));
    EXPECT_EQ(ReadBrowserFile(destination), oldBytes);

    ASSERT_TRUE(fs::remove(destination));
    ASSERT_TRUE(browser.ImportDroppedFiles(drop));
    const auto imported = ReadBrowserFile(root / "Panel.bin");
    ASSERT_TRUE(imported != oldBytes);
    EXPECT_EQ(ReadBrowserFile(destination), imported);
    EXPECT_EQ(ReadBrowserFile(manifest), ReadBrowserFile(root / "Panel.gltf"));
    std::ofstream(root / "Panel.bin", std::ios::binary) << oldBytes;
    EXPECT_FALSE(browser.ImportDroppedFiles(drop));
    EXPECT_EQ(ReadBrowserFile(destination), imported);
    EXPECT_EQ(ReadBrowserFile(manifest), ReadBrowserFile(root / "Panel.gltf"));
    EXPECT_FALSE(fs::exists(assets / "Panel_1.gltf"));
    EXPECT_FALSE(fs::exists(assets / "Panel_1.bin"));
}

TEST(Wave36Editing_FailedImportRemovesPartialOutputAndAllowsRetry)
{
    struct FailingInput final : std::streambuf
    {
        int reads = 0;
        std::streamsize supplied = 0;

        std::streamsize xsgetn(char* data, std::streamsize count) override
        {
            if (++reads > 1)
                throw std::ios_base::failure("Source read failed after the first block");
            std::fill_n(data, count, 'x');
            supplied = count;
            return count;
        }
    } source;
    ScratchDir scratch("drop_read_failure");
    const auto root = fs::canonical(scratch.Path());
    const Browser::AssetImportDirectory destination(root, root);
    ASSERT_TRUE(destination.IsOpen());
    std::istream input(&source);
    EXPECT_FALSE(destination.WriteNew(input, "Panel.bin"));
    EXPECT_EQ(source.reads, 2);
    EXPECT_EQ(source.supplied, 65536);
    EXPECT_TRUE(input.bad());
    EXPECT_TRUE(fs::is_empty(root));

    // Some file streams expose a truncated source as ordinary EOF without badbit.
    std::istringstream shortRead("partial");
    EXPECT_FALSE(destination.WriteNew(shortRead, "Panel.bin", 8u));
    EXPECT_TRUE(shortRead.eof() && !shortRead.bad());
    EXPECT_TRUE(fs::is_empty(root));

    std::istringstream retry("complete");
    ASSERT_TRUE(destination.WriteNew(retry, "Panel.bin", 8u));
    std::istringstream conflict("different");
    EXPECT_FALSE(destination.WriteNew(conflict, "Panel.bin"));
    EXPECT_EQ(ReadBrowserFile(root / "Panel.bin"), std::string("complete"));
}

TEST(Wave36Editing_GltfPreviewChecksExternalBytesAndExpandedVerticesBeforeReading)
{
    ScratchDir scratch("preview_budget");
    const auto root = fs::canonical(scratch.Path());
    const auto model = root / "Panel.gltf";
    const auto buffer = root / "Panel.bin";
    const auto preview = [&]() { return Browser::LoadSelectionPreview(root, PathToUtf8(model), {}); };
    ASSERT_FALSE(fs::exists(buffer));
#if SPARK_HAS_CGLTF
    WriteBrowserGltf(model, 16u * 1024u * 1024u + 1u);
    const auto oversized = preview();
    EXPECT_TRUE(oversized.projected.empty());
    EXPECT_STR_CONTAINS(oversized.description, "preview budget");

    // Three primitives reuse the same small buffer. The expanded vertex total exceeds the limit.
    WriteBrowserGltf(model, 100002u * 12u, 100002u, 3u);
    const auto expanded = preview();
    EXPECT_TRUE(expanded.projected.empty());
    EXPECT_STR_CONTAINS(expanded.description, "preview budget");
#endif
    WriteBrowserGltf(model);
    WriteBrowserBuffer(buffer);
    const auto triangle = preview();
#if SPARK_HAS_CGLTF
    ASSERT_EQ(triangle.projected.size(), 3u);
    EXPECT_TRUE(triangle.projected.front() != triangle.projected.back());
#else
    EXPECT_TRUE(triangle.projected.empty());
    EXPECT_STR_CONTAINS(triangle.description, "unavailable");
#endif
}

TEST(Wave36Editing_MaterialRefreshAdoptsExternalEditsWithoutOverwritingInvalidFiles)
{
    ScratchDir scratch("material_refresh");
    const auto file = fs::canonical(scratch.Path()) / "Tile.spkmat";
    std::ofstream(file, std::ios::binary) << "name: Tile\nshader: Shaders/Original.hlsl\n";
    SparkEditor::MaterialEditorPanel panel;
    panel.OpenMaterial(PathToUtf8(file));
    EXPECT_FALSE(panel.RefreshSelectedMaterial());

    const auto replace = [&](const std::string& text)
    {
        const auto previous = fs::last_write_time(file);
        std::ofstream(file, std::ios::binary) << text;
        fs::last_write_time(file, previous + std::chrono::seconds(5));
        ASSERT_TRUE(fs::last_write_time(file) > previous);
        ASSERT_EQ(ReadBrowserFile(file), text);
    };
    replace("name: Tile\nshader: Shaders/Updated.hlsl\n");
    ASSERT_TRUE(panel.RefreshSelectedMaterial());
    EXPECT_FALSE(panel.RefreshSelectedMaterial());
    ASSERT_TRUE(panel.SaveMaterial());
    EXPECT_STR_CONTAINS(ReadBrowserFile(file), "shader: Shaders/Updated.hlsl");

    const auto unchangedTime = fs::last_write_time(file);
    const std::string external = "name: Tile\nshader: Shaders/Outside.hlsl\n";
    std::ofstream(file, std::ios::binary) << external;
    fs::last_write_time(file, unchangedTime);
    ASSERT_EQ(fs::last_write_time(file), unchangedTime);
    EXPECT_FALSE(panel.SaveMaterial());
    EXPECT_EQ(ReadBrowserFile(file), external);

    const std::string malformed = "name: Tile\nshader: Shaders/Broken.hlsl\nparam roughness float wrong\n";
    replace(malformed);
    EXPECT_FALSE(panel.RefreshSelectedMaterial());
    EXPECT_FALSE(panel.SaveMaterial());
    EXPECT_EQ(ReadBrowserFile(file), malformed);
}

TEST(Wave36Editing_MaterialFromMeshOrTextureUsesTheMatchingDroppedMapSet)
{
    ScratchDir scratch("drop_material");
    const auto root = fs::canonical(scratch.Path());
    const auto assets = root / "Assets";
    const auto folder = assets / "Props";
    fs::create_directories(folder);
    std::ofstream(root / "Brick.obj", std::ios::binary) << kBrowserTriangle;
    std::vector<std::string> batch{PathToUtf8(root / "Brick.obj")};
    for (const auto* map : {"Brick_albedo.bmp", "Brick_normal.bmp", "Brick_roughness.bmp"})
    {
        WriteBrowserTexture(root / map);
        batch.push_back(PathToUtf8(root / map));
    }
    SparkEditor::AssetBrowserPanel browser;
    browser.SetProjectPath(PathToUtf8(assets));
    ASSERT_TRUE(browser.NavigateToFolder(PathToUtf8(folder)));
    ASSERT_TRUE(browser.ImportDroppedFiles(batch));
    ASSERT_TRUE(browser.ImportDroppedFiles(batch));
    ASSERT_TRUE(browser.CreateMaterialForAsset(PathToUtf8(folder / "Brick.obj")));
    ASSERT_TRUE(browser.CreateMaterialForAsset(PathToUtf8(folder / "Brick_normal_1.bmp")));
    for (const std::string suffix : {"", "_1"})
    {
        Spark::Json::Value material;
        const auto text = ReadBrowserFile(folder / ("Brick" + suffix + ".json"));
        ASSERT_TRUE(Spark::Json::ParseStrict(text, &material));
        EXPECT_EQ(material["shader"].AsString(), std::string("PBR"));
        EXPECT_EQ(material["albedo"].AsString(), "Assets/Props/Brick_albedo" + suffix + ".bmp");
        EXPECT_EQ(material["normal"].AsString(), "Assets/Props/Brick_normal" + suffix + ".bmp");
        EXPECT_EQ(material["roughness"].AsString(), "Assets/Props/Brick_roughness" + suffix + ".bmp");
    }
    EXPECT_FALSE(browser.CreateMaterialForAsset(PathToUtf8(root / "Brick.obj")));
    EXPECT_FALSE(browser.CreateMaterialForAsset("Brick.obj"));
    ASSERT_TRUE(fs::remove(folder / "Brick_albedo.bmp"));
    EXPECT_FALSE(browser.CreateMaterialForAsset(PathToUtf8(folder / "Brick.obj")));
    EXPECT_FALSE(fs::exists(folder / "Brick_2.json"));
}

TEST(Wave36Editing_MaterialNeedsUnambiguousColorAndNeverOverwritesExistingJson)
{
    ScratchDir scratch("material_slots");
    const auto assets = fs::canonical(scratch.Path()) / "Assets";
    fs::create_directory(assets);
    const auto normal = PathToUtf8(assets / "Tile_normal.bmp");
    WriteBrowserTexture(assets / "Tile_normal.bmp");
    SparkEditor::AssetBrowserPanel browser;
    browser.SetProjectPath(PathToUtf8(assets));
    EXPECT_FALSE(browser.CreateMaterialForAsset(normal));
    EXPECT_FALSE(fs::exists(assets / "Tile.json"));
    WriteBrowserTexture(assets / "Tile_albedo.bmp");
    WriteBrowserTexture(assets / "Tile_diffuse.bmp");
    browser.SetProjectPath(PathToUtf8(assets));
    EXPECT_FALSE(browser.CreateMaterialForAsset(normal));
    EXPECT_FALSE(fs::exists(assets / "Tile.json"));
    ASSERT_TRUE(fs::remove(assets / "Tile_diffuse.bmp"));
    std::ofstream(assets / "Tile.json") << "previous";
    browser.SetProjectPath(PathToUtf8(assets));
    ASSERT_TRUE(browser.CreateMaterialForAsset(normal));
    EXPECT_EQ(ReadBrowserFile(assets / "Tile.json"), std::string("previous"));
    Spark::Json::Value material;
    ASSERT_TRUE(Spark::Json::ParseStrict(ReadBrowserFile(assets / "Tile_1.json"), &material));
    EXPECT_EQ(material["albedo"].AsString(), std::string("Assets/Tile_albedo.bmp"));
    EXPECT_EQ(material["normal"].AsString(), std::string("Assets/Tile_normal.bmp"));
}

TEST(Wave36Editing_SelectionPreviewReadsActualGeometryAndPixelsWithinTheAssetRoot)
{
    ScratchDir scratch("selection_preview");
    const auto root = fs::canonical(scratch.Path());
    const auto assets = root / "Assets";
    fs::create_directory(assets);
    const auto mesh = assets / "Tile.obj";
    const auto image = assets / "Tile_albedo.bmp";
    std::ofstream(mesh, std::ios::binary) << kBrowserTriangle;
    WriteBrowserTexture(image);
    const std::vector<std::string> files{PathToUtf8(mesh), PathToUtf8(image)};
    const auto model = Browser::LoadSelectionPreview(assets, files.front(), files);
    ASSERT_EQ(model.projected.size(), 3u);
    EXPECT_TRUE(model.projected[0] != model.projected[1]);
    for (const auto& corner : model.projected)
        for (float axis : corner)
            EXPECT_TRUE(axis >= 0.0f && axis <= 1.0f);
    EXPECT_TRUE(model.material.Ready());
    EXPECT_EQ(model.material.albedo, std::string("Assets/Tile_albedo.bmp"));
    const auto texture = Browser::LoadSelectionPreview(assets, files.back(), files);
    EXPECT_EQ(texture.bytes, fs::file_size(image));
#if __has_include(<SparkAssetPipelineCore/AssetCooker.h>)
    EXPECT_STR_CONTAINS(texture.description, "2 x 1 px");
    ASSERT_EQ(texture.width, 40);
    ASSERT_EQ(texture.height, 20);
    ASSERT_EQ(texture.pixels.size(), static_cast<size_t>(texture.width * texture.height));
    const std::array<unsigned char, 4> red{255, 0, 0, 255};
    const std::array<unsigned char, 4> blue{0, 0, 255, 255};
    EXPECT_TRUE(texture.pixels.front() == red);
    EXPECT_TRUE(texture.pixels.back() == blue);

    // The independent 2 x 1 red/green RGBA fixture from TestRHI210TextureDecode.
    constexpr unsigned char png[] = {
        0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0x00, 0x00, 0x00, 0x0D, 0x49, 0x48, 0x44, 0x52, 0x00, 0x00,
        0x00, 0x02, 0x00, 0x00, 0x00, 0x01, 0x08, 0x06, 0x00, 0x00, 0x00, 0xF4, 0x22, 0x7F, 0x8A, 0x00, 0x00, 0x00,
        0x0E, 0x49, 0x44, 0x41, 0x54, 0x78, 0x9C, 0x63, 0xF8, 0xCF, 0xC0, 0xF0, 0x1F, 0x04, 0x01, 0x10, 0xF8, 0x03,
        0xFD, 0x4E, 0x95, 0xC1, 0x6F, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4E, 0x44, 0xAE, 0x42, 0x60, 0x82,
    };
    const auto pngPath = assets / "Label.png";
    std::ofstream(pngPath, std::ios::binary).write(reinterpret_cast<const char*>(png), sizeof(png));
    const auto label = Browser::LoadSelectionPreview(assets, PathToUtf8(pngPath), files);
    EXPECT_STR_CONTAINS(label.description, "2 x 1 px");
    ASSERT_EQ(label.pixels.size(), 800u);
    const std::array<unsigned char, 4> green{0, 255, 0, 255};
    EXPECT_TRUE(label.pixels.front() == red);
    EXPECT_TRUE(label.pixels.back() == green);
    fs::resize_file(pngPath, 16);
    EXPECT_TRUE(Browser::LoadSelectionPreview(assets, PathToUtf8(pngPath), files).pixels.empty());
#else
    EXPECT_TRUE(texture.pixels.empty());
    EXPECT_STR_CONTAINS(texture.description, "unavailable");
#endif
    const auto outside = root / "Outside.obj";
    fs::copy_file(mesh, outside);
    const auto refused = Browser::LoadSelectionPreview(assets, PathToUtf8(outside), files);
    EXPECT_TRUE(refused.projected.empty());
    EXPECT_EQ(refused.bytes, 0u);
    fs::resize_file(mesh, 0);
    const auto empty = Browser::LoadSelectionPreview(assets, files.front(), files);
    EXPECT_TRUE(empty.projected.empty());
    EXPECT_FALSE(empty.material.Ready());
}

TEST(EditorSubsystemsReal_MaterialSave_AssetActivationLoadsUtf8Material)
{
    ScratchDir scratch("material_activation");
    const auto assets = scratch.Path() / "Assets";
    const auto folder = assets / Spark::FileUtils::PathFromUtf8("Materials_\xE6\xB5\x8B\xE8\xAF\x95");
    std::filesystem::create_directories(folder);
    const auto file = folder / "Authored.SPKMAT";
    const std::string authored = "name: Activated\nshader: Shaders/Authored.hlsl\nparam roughness float 0.248\n";
    std::ofstream(file) << authored;

    SparkEditor::MaterialEditorPanel material;
    material.SetVisible(false);
    SparkEditor::AssetBrowserPanel browser;
    browser.SetProjectPath(*Spark::FileUtils::TryPathToUtf8(assets));
    int calls = 0;
    std::string activatedPath;
    browser.SetOnMaterialOpened(
        [&](const std::string& path)
        {
            ++calls;
            activatedPath = path;
            material.OpenMaterial(path);
        });
    EXPECT_TRUE(browser.OpenAsset(*Spark::FileUtils::TryPathToUtf8(file)));
    EXPECT_EQ(calls, 1);
    EXPECT_EQ(Spark::FileUtils::PathFromUtf8(activatedPath), std::filesystem::weakly_canonical(file));
    EXPECT_TRUE(material.IsVisible());
    ASSERT_TRUE(material.SaveMaterial());
    std::ifstream saved(file);
    const std::string contents((std::istreambuf_iterator<char>(saved)), std::istreambuf_iterator<char>());
    EXPECT_TRUE(contents.find("name: Activated\n") != std::string::npos);
    EXPECT_TRUE(contents.find("shader: Shaders/Authored.hlsl\n") != std::string::npos);
    EXPECT_TRUE(contents.find("param roughness float 0.248\n") != std::string::npos);
}

TEST(EditorSubsystemsReal_MaterialSave_DefaultWriterRoundTripKeepsAllTextureSlots)
{
    ScratchDir scratch("material_default_slots");
    MaterialWorkingDirectoryGuard workingDirectory(scratch.Path());
    SparkEditor::MaterialEditorPanel writer;
    writer.CreateMaterial("DefaultSlots", "Shaders/Authored.hlsl");
    ASSERT_TRUE(writer.SaveMaterial());
    const auto file = scratch.Path() / "Assets/Materials/DefaultSlots.spkmat";
    std::ifstream before(file);
    const std::string authored((std::istreambuf_iterator<char>(before)), std::istreambuf_iterator<char>());
    // Release the source handle before asking Windows to atomically replace this file.
    before.close();
    EXPECT_TRUE(authored.find("texture_slot Ambient Occlusion 4 none 1 1 0 0") != std::string::npos);
    SparkEditor::MaterialEditorPanel reader;
    reader.SetVisible(false);
    reader.OpenMaterial(*Spark::FileUtils::TryPathToUtf8(file));
    EXPECT_TRUE(reader.IsVisible());
    ASSERT_TRUE(reader.SaveMaterial());
    std::ifstream after(file);
    const std::string reopened((std::istreambuf_iterator<char>(after)), std::istreambuf_iterator<char>());
    EXPECT_EQ(reopened, authored);
}

TEST(EditorSubsystemsReal_MaterialSave_AssetActivationPreservesProjectBoundary)
{
    ScratchDir scratch("material_activation_boundary");
    const auto assets = scratch.Path() / "Assets";
    std::filesystem::create_directories(assets);
    std::ofstream(assets / "Valid.spkmat") << "name: Valid\nshader: Shaders/Authored.hlsl\n";
    std::ofstream(assets / "Other.obj") << "mesh";
    std::ofstream(scratch.Path() / "Outside.spkmat") << "name: Outside\nshader: Shaders/Authored.hlsl\n";
    const auto utf8 = [](const std::filesystem::path& path) { return *Spark::FileUtils::TryPathToUtf8(path); };
    SparkEditor::AssetBrowserPanel browser;
    browser.SetProjectPath(utf8(assets));
    EXPECT_FALSE(browser.OpenAsset(utf8(assets / "Valid.spkmat")));
    int calls = 0;
    browser.SetOnMaterialOpened([&](const std::string&) { ++calls; });
    EXPECT_FALSE(browser.OpenAsset(utf8(assets / "Other.obj")));
    EXPECT_FALSE(browser.OpenAsset(utf8(assets / "Missing.spkmat")));
    EXPECT_FALSE(browser.OpenAsset(utf8(scratch.Path() / "Outside.spkmat")));
    EXPECT_FALSE(browser.OpenAsset(utf8(assets)));
    EXPECT_EQ(calls, 0);
    browser.ClearProject();
    EXPECT_FALSE(browser.OpenAsset(utf8(assets / "Valid.spkmat")));
    EXPECT_EQ(calls, 0);
}

namespace
{
    namespace Preview = SparkEditor::MaterialPreview;

    // Compare colors at matching surface samples. A topology change must not masquerade as new shading.
    double PreviewColorDifference(const Preview::Mesh& first, const Preview::Mesh& second)
    {
        ASSERT_FALSE(first.vertices.empty());
        ASSERT_EQ(first.vertices.size(), second.vertices.size());
        ASSERT_TRUE(first.indices == second.indices);
        double difference = 0.0;
        for (size_t i = 0; i < first.vertices.size(); ++i)
        {
            const auto& a = first.vertices[i];
            const auto& b = second.vertices[i];
            difference += std::abs(a.r - b.r) + std::abs(a.g - b.g) + std::abs(a.b - b.b);
        }
        return difference / (3.0 * static_cast<double>(first.vertices.size()));
    }
} // namespace

TEST(Wave36Editing_MaterialPreviewShapesHaveDistinctFiniteIndexedSurfaces)
{
    using Preview::Shape;
    Preview::Mesh mesh;
    std::vector<std::array<float, 2>> bounds;
    for (const auto shape : {Shape::Sphere, Shape::Cube, Shape::Plane, Shape::Cylinder})
    {
        Preview::BuildMesh(mesh, {}, shape, Preview::Lighting::Studio, 0.2f);
        ASSERT_FALSE(mesh.vertices.empty());
        ASSERT_FALSE(mesh.indices.empty());
        ASSERT_EQ(mesh.indices.size() % 3, 0u);
        ASSERT_TRUE(std::all_of(mesh.indices.begin(), mesh.indices.end(),
                                [&](auto index) { return index < mesh.vertices.size(); }));
        ASSERT_TRUE(std::all_of(mesh.vertices.begin(), mesh.vertices.end(),
                                [](const auto& v) { return std::isfinite(v.x) && std::isfinite(v.y); }));
        float extentX = 0.0f, extentY = 0.0f;
        for (const auto& vertex : mesh.vertices)
        {
            extentX = std::max(extentX, std::abs(vertex.x));
            extentY = std::max(extentY, std::abs(vertex.y));
        }
        EXPECT_TRUE(extentX > 0.5f && extentX <= 1.3f);
        EXPECT_TRUE(extentY > 0.5f && extentY <= 1.3f);
        for (const auto& previous : bounds)
            EXPECT_TRUE(std::abs(previous[0] - extentX) + std::abs(previous[1] - extentY) > 0.01f);
        bounds.push_back({extentX, extentY});

        double area = 0;
        bool consistent = true;
        for (size_t i = 0; i < mesh.indices.size(); i += 3)
        {
            const auto& a = mesh.vertices[mesh.indices[i]];
            const auto& b = mesh.vertices[mesh.indices[i + 1]];
            const auto& c = mesh.vertices[mesh.indices[i + 2]];
            const float cross = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
            consistent = consistent && cross < 0.0f;
            area -= 0.5 * cross;
        }
        EXPECT_TRUE(consistent);
        EXPECT_TRUE(area > 1.0 && area < 4.0);
        if (shape == Shape::Sphere)
            EXPECT_NEAR(area, std::numbers::pi, 0.01);
    }
    Preview::BuildMesh(mesh, {}, static_cast<Shape>(99), Preview::Lighting::Studio, 0.0f);
    EXPECT_TRUE(mesh.vertices.empty() && mesh.indices.empty());
}

TEST(Wave36Editing_MaterialPreviewLightingAndSurfaceParametersChangeRenderedColors)
{
    using Preview::Lighting;
    SparkEditor::MaterialDefinition material;
    auto paint = [&](Lighting light)
    {
        Preview::Mesh mesh;
        Preview::BuildMesh(mesh, material, Preview::Shape::Sphere, light, 0.0f);
        return mesh;
    };
    const auto studio = paint(Lighting::Studio);
    const auto daylight = paint(Lighting::Daylight);
    const auto sky = paint(Lighting::Environment);
    const auto flat = paint(Lighting::Unlit);
    const std::array lights{&studio, &daylight, &sky, &flat};
    for (size_t i = 0; i < lights.size(); ++i)
        for (size_t j = 0; j < i; ++j)
            EXPECT_TRUE(PreviewColorDifference(*lights[i], *lights[j]) > 1.0);

    auto& metal = material.parameters.emplace_back();
    metal.name = "metallic";
    metal.floatValues[0] = 1.0f;
    const auto polished = paint(Lighting::Studio);
    EXPECT_TRUE(PreviewColorDifference(studio, polished) > 1.0);
    auto& rough = material.parameters.emplace_back();
    rough.name = "roughness";
    rough.floatValues[0] = 0.95f;
    EXPECT_TRUE(PreviewColorDifference(polished, paint(Lighting::Studio)) > 1.0);
    EXPECT_EQ(PreviewColorDifference(flat, paint(Lighting::Unlit)), 0.0);
    auto& occlusion = material.parameters.emplace_back();
    occlusion.name = "aoStrength";
    occlusion.floatValues[0] = 0.0f;
    const auto dark = paint(Lighting::Environment);
    ASSERT_FALSE(dark.vertices.empty());
    EXPECT_TRUE(std::all_of(dark.vertices.begin(), dark.vertices.end(),
                            [](const auto& v) { return v.r == 0 && v.g == 0 && v.b == 0; }));
}

TEST(Wave36Editing_MaterialPreviewSamplesRgbaAndRespondsToTextureOffset)
{
    SparkEditor::MaterialDefinition material;
    auto& color = material.parameters.emplace_back();
    color.type = SparkEditor::ShaderParamType::Color;
    color.name = "albedoColor";
    std::fill_n(color.floatValues, 4, 1.0f);
    auto& slot = material.textureSlots.emplace_back();
    slot.name = "Albedo";
    slot.isAssigned = true;
    slot.texturePath = "Assets/Stripe.bmp";
    slot.filter = SparkEditor::TextureSlot::FilterMode::Point;
    slot.wrapU = SparkEditor::TextureSlot::WrapMode::Clamp;

    Preview::Image stripe{2, 1, {255, 0, 0, 255, 0, 0, 255, 64}};
    Preview::Mesh mesh;
    const auto paint = [&]()
    {
        Preview::BuildMesh(mesh, material, Preview::Shape::Plane, Preview::Lighting::Unlit, 0.0f, &stripe);
        ASSERT_FALSE(mesh.vertices.empty());
    };
    paint();
    const auto& left = mesh.vertices.front();
    const auto& right = mesh.vertices.back();
    EXPECT_TRUE(left.r == 255 && left.g == 0 && left.b == 0 && left.a == 255);
    EXPECT_TRUE(right.r == 0 && right.g == 0 && right.b == 255 && right.a == 64);
    slot.offsetU = 0.75f;
    paint();
    EXPECT_TRUE(std::all_of(mesh.vertices.begin(), mesh.vertices.end(),
                            [](const auto& v) { return v.r == 0 && v.g == 0 && v.b == 255 && v.a == 64; }));
    stripe.rgba.pop_back();
    EXPECT_FALSE(stripe.Valid());
    paint();
    EXPECT_TRUE(std::all_of(mesh.vertices.begin(), mesh.vertices.end(),
                            [](const auto& v) { return v.r == 255 && v.g == 255 && v.b == 255 && v.a == 255; }));
}

TEST(Wave36Editing_MaterialPreviewRotationIntegratesSpeedAndHonorsReducedMotion)
{
    constexpr float pi = std::numbers::pi_v<float>;
    const float start = 0.3f;
    const float moving = Preview::AdvanceYaw(start, 0.5f, 90.0f, true, false);
    EXPECT_NEAR(moving, start + pi / 4, 0.0001f);
    EXPECT_EQ(Preview::AdvanceYaw(moving, 0.5f, 90.0f, true, true), moving);
    EXPECT_EQ(Preview::AdvanceYaw(moving, 0.5f, 90.0f, false, false), moving);
    EXPECT_NEAR(Preview::AdvanceYaw(moving, 0.5f, 45.0f, true, false), moving + pi / 8, 0.0001f);
    EXPECT_NEAR(Preview::AdvanceYaw(1.75f * pi, 1.0f, 90.0f, true, false), 0.25f * pi, 0.0001f);
    const float invalid = std::numeric_limits<float>::quiet_NaN();
    EXPECT_EQ(Preview::AdvanceYaw(moving, invalid, 90.0f, true, false), moving);
    Preview::Mesh mesh;
    Preview::BuildMesh(mesh, {}, Preview::Shape::Cube, Preview::Lighting::Studio, start);
    ASSERT_FALSE(mesh.vertices.empty());
    const float originalX = mesh.vertices.front().x;
    Preview::BuildMesh(mesh, {}, Preview::Shape::Cube, Preview::Lighting::Studio, moving);
    ASSERT_FALSE(mesh.vertices.empty());
    EXPECT_TRUE(std::abs(originalX - mesh.vertices.front().x) > 0.05f);
    Preview::BuildMesh(mesh, {}, Preview::Shape::Cube, Preview::Lighting::Studio, invalid);
    EXPECT_TRUE(mesh.vertices.empty() && mesh.indices.empty());
}

TEST(Wave36Editing_MaterialPreviewDecodesAndRefreshesOnlyProjectAlbedo)
{
    ScratchDir scratch("albedo_cache");
    const auto root = fs::canonical(scratch.Path());
    const auto assets = root / "Assets";
    fs::create_directory(assets);
    const auto source = assets / "Stripe.bmp";
    WriteBrowserTexture(source);
    auto bytes = ReadBrowserFile(source);
    ASSERT_EQ(bytes.size(), 62u);
    const auto image = Preview::DecodeAlbedo(bytes, "Stripe.bmp");
#if __has_include(<SparkAssetPipelineCore/AssetCooker.h>)
    ASSERT_TRUE(image.Valid());
    EXPECT_EQ(image.width, 2);
    EXPECT_EQ(image.height, 1);
    const std::vector<std::uint8_t> expected{255, 0, 0, 255, 0, 0, 255, 255};
    EXPECT_TRUE(image.rgba == expected);
    Preview::AlbedoCache cache;
    const auto path = PathToUtf8(assets);
    Preview::RefreshAlbedo(cache, path, "Assets/Stripe.bmp", 1.0);
    ASSERT_TRUE(cache.image.rgba == expected);

    // Change only the first pixel from red to green, without changing the encoded size.
    const auto old = fs::last_write_time(source);
    std::swap(bytes[55], bytes[56]);
    std::ofstream(source, std::ios::binary) << bytes;
    fs::last_write_time(source, old + std::chrono::seconds(4));
    ASSERT_TRUE(fs::last_write_time(source) > old);
    Preview::RefreshAlbedo(cache, path, "Assets/Stripe.bmp", 2.0);
    const std::vector<std::uint8_t> edited{0, 255, 0, 255, 0, 0, 255, 255};
    EXPECT_TRUE(cache.image.rgba == edited);
    WriteBrowserTexture(root / "Outside.bmp");
    Preview::RefreshAlbedo(cache, path, "../Outside.bmp", 3.0);
    EXPECT_FALSE(cache.image.Valid());
#else
    EXPECT_FALSE(image.Valid());
#endif
    bytes.resize(16);
    EXPECT_FALSE(Preview::DecodeAlbedo(bytes, "Stripe.bmp").Valid());
}

#if __has_include(<SparkAssetPipelineCore/AssetCooker.h>)
TEST(Wave36Editing_MaterialPreviewPrefiltersCheckerboardInLinearLight)
{
    // The asset cooker's raw format uses a four-byte magic and little-endian 32-bit dimensions.
    std::string bytes("RGBA\x00\x01\x00\x00\x00\x01\x00\x00", 12);
    for (int y = 0; y < 256; ++y)
    {
        for (int x = 0; x < 256; ++x)
        {
            bytes.append(3, (x + y) % 2 == 0 ? '\xff' : '\0');
            bytes.push_back('\xff');
        }
    }
    const auto image = Preview::DecodeAlbedo(bytes, "Checker.rgba");
    ASSERT_TRUE(image.Valid());
    ASSERT_EQ(image.width, 128);
    ASSERT_EQ(image.height, 128);
    // A 2 x 2 footprint is half white in linear light, which encodes to sRGB byte 188.
    for (std::size_t i = 0; i < image.rgba.size(); i += 4)
    {
        ASSERT_EQ(image.rgba[i], 188);
        ASSERT_EQ(image.rgba[i + 1], 188);
        ASSERT_EQ(image.rgba[i + 2], 188);
        ASSERT_EQ(image.rgba[i + 3], 255);
    }
}

TEST(Wave36Editing_MaterialPreviewPrefiltersByCoverageAndRestoresStraightAlpha)
{
    std::string bytes("RGBA\x00\x01\x00\x00\x01\x00\x00\x00", 12);
    // Horizontal pairs exercise invisible blue beside red, zero coverage, unequal coverage and midtone decoding.
    bytes.append("\xff\0\0\xff"
                 "\0\0\xff\0",
                 8);
    bytes.append("\xff\0\0\0"
                 "\0\xff\0\0",
                 8);
    bytes.append("\xff\0\0\xff"
                 "\0\xff\0\x55",
                 8);
    bytes.append("\x80\x80\x80\xff"
                 "\0\0\0\xff",
                 8);
    bytes.resize(12 + 256 * 4, '\0');
    const auto image = Preview::DecodeAlbedo(bytes, "Coverage.rgba");
    ASSERT_TRUE(image.Valid());
    ASSERT_EQ(image.width, 128);
    ASSERT_EQ(image.height, 1);
    const std::array<std::uint8_t, 16> expected{255, 0, 0, 128, 0, 0, 0, 0, 225, 137, 0, 170, 92, 92, 92, 255};
    for (std::size_t i = 0; i < expected.size(); ++i)
        EXPECT_EQ(image.rgba[i], expected[i]);

    // A small image bypasses filtering and keeps even the RGB of fully transparent pixels intact.
    bytes.resize(12 + 2 * 4);
    bytes[4] = '\x02';
    bytes[5] = '\0';
    const auto tinyImage = Preview::DecodeAlbedo(bytes, "Tiny.rgba");
    ASSERT_TRUE(tinyImage.Valid());
    const std::vector<std::uint8_t> original{255, 0, 0, 255, 0, 0, 255, 0};
    EXPECT_TRUE(tinyImage.rgba == original);
}
#endif

TEST(Wave37UX_PlayPacingPublishesNearestRanksAndEvictsOldFrames)
{
    using Spark::Templates::PlayPacing;
    using namespace std::chrono_literals;
    ScratchDir scratch("pacing_ranks");
    const auto root = fs::canonical(scratch.Path());
    const auto scene = root / "Play.scene";
    const auto status = root / "Pacing.status";
    std::ofstream(root / "Pacing.enabled") << "1";
    PlayPacing pacing;
    PlayPacing::Clock::time_point now{};
    pacing.Tick(scene, now);
    const auto advance = [&](int frames, std::chrono::milliseconds step)
    {
        for (int i = 0; i < frames; ++i)
        {
            now += step;
            pacing.Tick(scene, now);
        }
    };

    // Exactly one second, in descending order. Ranks 50, 95 and 99 sit just before a jump.
    advance(1, 68ms);
    advance(1, 30ms);
    advance(3, 16ms);
    advance(1, 14ms);
    advance(44, 10ms);
    advance(49, 8ms);
    pacing.Tick(scene, now);
    pacing.Tick(scene, now - 1ms);
    EXPECT_FALSE(fs::exists(status));
    advance(1, 8ms);
    Spark::Templates::PlayPacingSample sample;
    std::istringstream first(ReadBrowserFile(status));
    ASSERT_TRUE(sample.Read(first));
    EXPECT_EQ(sample.sequence, 1ULL);
    EXPECT_EQ(sample.count, 100u);
    EXPECT_EQ(sample.average, 10.0);
    EXPECT_EQ(sample.median, 8.0);
    EXPECT_EQ(sample.p95, 14.0);
    EXPECT_EQ(sample.p99, 30.0);
    EXPECT_EQ(sample.longest, 68.0);

    advance(1000, 2ms);
    std::istringstream wrapped(ReadBrowserFile(status));
    ASSERT_TRUE(sample.Read(wrapped));
    EXPECT_EQ(sample.sequence, 3ULL);
    EXPECT_EQ(sample.count, 600u);
    EXPECT_EQ(sample.average, 2.0);
    EXPECT_EQ(sample.median, 2.0);
    EXPECT_EQ(sample.p95, 2.0);
    EXPECT_EQ(sample.p99, 2.0);
    EXPECT_EQ(sample.longest, 2.0);
}

TEST(Wave37UX_PlayPacingRequiresOptInAndRestartsWithFreshIntervals)
{
    using Spark::Templates::PlayPacing;
    using namespace std::chrono_literals;
    ScratchDir scratch("pacing_enabled");
    const auto root = fs::canonical(scratch.Path());
    const auto scene = root / "Play.scene";
    const auto control = root / "Pacing.enabled";
    const auto status = root / "Pacing.status";
    PlayPacing pacing;
    const PlayPacing::Clock::time_point start{};
    pacing.Tick(scene, start);
    pacing.Tick(scene, start + 2s);
    EXPECT_FALSE(fs::exists(status));
    std::ofstream(control) << "1";
    pacing.Tick(scene, start + 3s);
    pacing.Tick(scene, start + 4s);
    const auto first = ReadBrowserFile(status);
    ASSERT_FALSE(first.empty());
    ASSERT_TRUE(fs::remove(control));
    pacing.Tick(scene, start + 5s);
    pacing.Tick(scene, start + 9s);
    EXPECT_EQ(ReadBrowserFile(status), first);

    std::ofstream(control) << "1";
    pacing.Tick(scene, start + 10s);
    for (int i = 1; i <= 40; ++i)
        pacing.Tick(scene, start + 10s + i * 25ms);
    Spark::Templates::PlayPacingSample sample;
    std::istringstream resumed(ReadBrowserFile(status));
    ASSERT_TRUE(sample.Read(resumed));
    EXPECT_EQ(sample.count, 40u);
    EXPECT_EQ(sample.average, 25.0);
    EXPECT_EQ(sample.longest, 25.0);
}

TEST(Wave37UX_PlayPacingRejectsInvalidReportsWithoutReplacingLastGoodSample)
{
    Spark::Templates::PlayPacingSample sample;
    std::istringstream valid("7 100 10 8 14 30 68 \n");
    ASSERT_TRUE(sample.Read(valid));
    for (const char* report :
         {"", "1 60 15 12 20 30", "1 60 15 12 20 30 40 extra", "-1 60 15 12 20 30 40", "1 -4294967295 15 12 20 30 40",
          "0 60 15 12 20 30 40", "1 0 15 12 20 30 40", "1 601 15 12 20 30 40", "1 60 0 12 20 30 40",
          "1 60 41 12 20 30 40", "1 60 15 -1 20 30 40", "1 60 15 21 20 30 40", "1 60 15 12 31 30 40",
          "1 60 15 12 20 41 40", "1 60 nan 12 20 30 40", "1 60 15 12 20 30 inf"})
    {
        std::istringstream invalid(report);
        EXPECT_FALSE(sample.Read(invalid));
        EXPECT_EQ(sample.sequence, 7ULL);
        EXPECT_EQ(sample.count, 100u);
        EXPECT_EQ(sample.average, 10.0);
        EXPECT_EQ(sample.median, 8.0);
        EXPECT_EQ(sample.p95, 14.0);
        EXPECT_EQ(sample.p99, 30.0);
        EXPECT_EQ(sample.longest, 68.0);
    }
}

TEST(Wave37UX_PlayPacingRecommendationsUseSampleLengthTargetAndTail)
{
    Spark::Templates::PlayPacingSample sample{1, 29, 15, 15, 16, 16, 16};
    EXPECT_STR_CONTAINS(sample.Recommendation(60), "Gathering");
    sample.count = 30;
    EXPECT_STR_CONTAINS(sample.Recommendation(0), "Gathering");
    EXPECT_STR_CONTAINS(sample.Recommendation(60), "Within budget");
    EXPECT_STR_CONTAINS(sample.Recommendation(120), "Most updates");
    sample.longest = 45;
    EXPECT_STR_CONTAINS(sample.Recommendation(60), "Isolated hitch");
    sample.p95 = sample.p99 = 21;
    EXPECT_STR_CONTAINS(sample.Recommendation(60), "Frame times vary");
    sample.median = 19;
    EXPECT_STR_CONTAINS(sample.Recommendation(60), "Most updates");
}

TEST(Wave37UX_DevicePreviewFitsBothPhoneOrientationsAndRespectsNativeSize)
{
    using SparkEditor::kDevicePreviews;
    const auto find = [](const std::string& name)
    { return std::ranges::find_if(kDevicePreviews, [&](const auto& device) { return name == device.name; }); };
    const auto portrait = find("Phone portrait");
    const auto landscape = find("Phone landscape");
    ASSERT_TRUE(portrait != std::end(kDevicePreviews));
    ASSERT_TRUE(landscape != std::end(kDevicePreviews));
    EXPECT_EQ(portrait->width, landscape->height);
    EXPECT_EQ(portrait->height, landscape->width);
    EXPECT_TRUE(portrait->safeY > portrait->safeX && portrait->safeX > 0);
    EXPECT_EQ(portrait->safeX, landscape->safeY);
    EXPECT_EQ(portrait->safeY, landscape->safeX);
    const auto tall = portrait->Fit(800, 600);
    const auto wide = landscape->Fit(800, 600);
    EXPECT_NEAR(tall[0], 270.0f, 0.001f);
    EXPECT_NEAR(tall[1], 600.0f, 0.001f);
    EXPECT_NEAR(wide[0], 800.0f, 0.001f);
    EXPECT_NEAR(wide[1], 360.0f, 0.001f);

    for (const auto& device : kDevicePreviews)
    {
        if (std::string(device.name) == "Free")
            continue;
        ASSERT_TRUE(device.width > 0 && device.height > 0);
        EXPECT_TRUE(device.safeX >= 0 && device.safeX < 0.5f && device.safeY >= 0 && device.safeY < 0.5f);
        const auto native = device.Fit(8192, 8192);
        EXPECT_EQ(native[0], static_cast<float>(device.width));
        EXPECT_EQ(native[1], static_cast<float>(device.height));
        const auto scaled = device.Fit(543, 357);
        ASSERT_TRUE(scaled[0] > 0 && scaled[1] > 0);
        EXPECT_TRUE(scaled[0] <= 543.001f && scaled[1] <= 357.001f);
        EXPECT_NEAR(scaled[0] / scaled[1], static_cast<float>(device.width) / device.height, 0.0001f);
    }
}

TEST(Wave37UX_DevicePreviewReturnsEmptyGeometryForInvalidExtents)
{
    const std::array<float, 2> empty{};
    const SparkEditor::DevicePreview screen{"Screen", 1920, 1080, 0, 0};
    for (float bad : {0.0f, -1.0f, std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN()})
    {
        EXPECT_TRUE(screen.Fit(bad, 600) == empty);
        EXPECT_TRUE(screen.Fit(800, bad) == empty);
    }
    EXPECT_TRUE(SparkEditor::kDevicePreviews[0].Fit(800, 600) == empty);
    auto invalid = screen;
    invalid.width = -1;
    EXPECT_TRUE(invalid.Fit(800, 600) == empty);
    invalid = screen;
    invalid.height = 0;
    EXPECT_TRUE(invalid.Fit(800, 600) == empty);
}

TEST(Wave37UX_GraphicsPresetRecommendationDistinguishesUnknownFromEveryVramBoundary)
{
    using Spark::GraphicsPresets::RecommendPreset;
    constexpr std::uint64_t gib = 1ULL << 30;
    EXPECT_EQ(RecommendPreset(std::nullopt), -1);
    EXPECT_EQ(RecommendPreset(0ULL), 0);
    EXPECT_EQ(RecommendPreset(4 * gib - 1), 0);
    EXPECT_EQ(RecommendPreset(4 * gib), 1);
    EXPECT_EQ(RecommendPreset(8 * gib - 1), 1);
    EXPECT_EQ(RecommendPreset(8 * gib), 2);
    EXPECT_EQ(RecommendPreset(12 * gib - 1), 2);
    EXPECT_EQ(RecommendPreset(12 * gib), 3);
    EXPECT_EQ(RecommendPreset(24 * gib), 3);
}

TEST(Wave37UX_GraphicsPresetsApplyAllTiersWithoutChangingDisplayOrTuning)
{
    namespace presets = Spark::GraphicsPresets;
    auto settings = EngineSettings::GetInstance(); // Exercise a copy so no test changes the user's configuration.
    auto& graphics = settings.Graphics();
    auto& rendering = settings.Rendering();
    graphics.windowWidth = 3440;
    graphics.windowHeight = 1440;
    graphics.hdr = true;
    graphics.vsync = false;
    graphics.renderScale = 0.75f;
    rendering.cascadeCount = 4;
    settings.PostProcess().bloomIntensity = 0.25f;
    settings.SSAO().radius = 0.75f;
    settings.TAA().historyBlendFactor = 0.625f;
    settings.Audio().masterVolume = 0.5f;

    constexpr std::array names{"Low", "Medium", "High", "Ultra"};
    constexpr std::array anisotropy{1, 4, 8, 16};
    ASSERT_EQ(presets::Tiers.size(), names.size());
    for (int tier : {3, 0, 2, 1})
    {
        ASSERT_TRUE(presets::ApplyPreset(settings, tier));
        EXPECT_EQ(std::string(presets::Tiers[tier].name), std::string(names[tier]));
        EXPECT_EQ(presets::DetectPreset(settings), tier);
        EXPECT_EQ(rendering.qualityPreset, tier);
        EXPECT_EQ(graphics.antiAliasing, 1 << tier);
        EXPECT_EQ(graphics.shadowQuality, tier);
        EXPECT_EQ(rendering.maxTextureSize, 512 << tier);
        EXPECT_EQ(rendering.shadowMapSize, 512 << tier);
        EXPECT_EQ(rendering.anisotropicFiltering, tier > 0);
        EXPECT_EQ(rendering.anisotropyLevel, anisotropy[tier]);
        EXPECT_EQ(rendering.shadows, tier > 0);
        EXPECT_EQ(rendering.bloom, tier > 0);
        EXPECT_EQ(rendering.ssao, tier >= 2);
        EXPECT_EQ(rendering.taa, tier == 3);
        EXPECT_EQ(settings.PostProcess().bloomEnabled, rendering.bloom);
        EXPECT_EQ(settings.SSAO().enabled, rendering.ssao);
        EXPECT_EQ(settings.TAA().enabled, rendering.taa);

        EXPECT_EQ(graphics.windowWidth, 3440);
        EXPECT_EQ(graphics.windowHeight, 1440);
        EXPECT_TRUE(graphics.hdr);
        EXPECT_FALSE(graphics.vsync);
        EXPECT_EQ(graphics.renderScale, 0.75f);
        EXPECT_EQ(rendering.cascadeCount, 4);
        EXPECT_EQ(settings.PostProcess().bloomIntensity, 0.25f);
        EXPECT_EQ(settings.SSAO().radius, 0.75f);
        EXPECT_EQ(settings.TAA().historyBlendFactor, 0.625f);
        EXPECT_EQ(settings.Audio().masterVolume, 0.5f);
    }
}

TEST(Wave37UX_GraphicsPresetsDetectCustomValuesAndRejectInvalidTiers)
{
    namespace presets = Spark::GraphicsPresets;
    auto settings = EngineSettings::GetInstance();
    ASSERT_TRUE(presets::ApplyPreset(settings, 2));
    settings.Rendering().qualityPreset = 0;
    EXPECT_EQ(presets::DetectPreset(settings), 2);
    for (int invalid : {-1, presets::Custom, 99})
    {
        EXPECT_FALSE(presets::ApplyPreset(settings, invalid));
        EXPECT_EQ(settings.Rendering().qualityPreset, 0);
        EXPECT_EQ(presets::DetectPreset(settings), 2);
    }
    for (auto* flag : {&settings.PostProcess().bloomEnabled, &settings.SSAO().enabled, &settings.TAA().enabled,
                       &settings.Rendering().anisotropicFiltering, &settings.Rendering().shadows})
    {
        *flag = !*flag;
        EXPECT_EQ(presets::DetectPreset(settings), presets::Custom);
        *flag = !*flag;
        EXPECT_EQ(presets::DetectPreset(settings), 2);
    }
    settings.Rendering().maxTextureSize = 4096;
    EXPECT_EQ(presets::DetectPreset(settings), presets::Custom);
    ASSERT_TRUE(presets::ApplyPreset(settings, 2));
    settings.Graphics().antiAliasing = 1;
    EXPECT_EQ(presets::DetectPreset(settings), presets::Custom);
}

TEST(Wave37UX_GraphicsStartupSeedsResourcesOnlyForMatchingPresets)
{
    namespace presets = Spark::GraphicsPresets;
    auto settings = EngineSettings::GetInstance();
    EngineSettings::RenderingSettings resources;
    resources.cascadeCount = 4;
    for (int tier : {0, 3})
    {
        ASSERT_TRUE(presets::ApplyPreset(settings, tier));
        presets::SeedStartupResources(settings, resources);
        const auto& requested = settings.Rendering();
        EXPECT_EQ(resources.shadows, requested.shadows);
        EXPECT_EQ(resources.shadowMapSize, requested.shadowMapSize);
        EXPECT_EQ(resources.maxTextureSize, requested.maxTextureSize);
        EXPECT_EQ(resources.anisotropyLevel, requested.anisotropyLevel);
        EXPECT_EQ(resources.bloom, requested.bloom);
        EXPECT_EQ(resources.ssao, requested.ssao);
        EXPECT_EQ(resources.taa, requested.taa);
        EXPECT_EQ(resources.cascadeCount, 4);
    }
    ASSERT_TRUE(presets::ApplyPreset(settings, 0));
    settings.Rendering().qualityPreset = 1;
    presets::SeedStartupResources(settings, resources);
    EXPECT_EQ(resources.shadowMapSize, 4096);
    EXPECT_TRUE(resources.taa);
    settings.Rendering().qualityPreset = 0;
    settings.Graphics().antiAliasing = 8;
    presets::SeedStartupResources(settings, resources);
    EXPECT_EQ(resources.maxTextureSize, 4096);
    EXPECT_TRUE(resources.ssao);
}
