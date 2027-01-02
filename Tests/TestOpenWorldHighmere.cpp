/** Highmere. Exercise the real OBJ importer, explorer, crossing and live camera lifecycle. */
#include "TestFramework.h"
#include "Graphics/OBJStaticMeshLoader.h"
#include "../GameModules/SparkGameOpenWorld/Source/World/OWBridgeProfile.h"
#include <Spark/JsonUtils.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <set>
#include <numbers>
#include <sstream>
#include <string>
#include <string_view>

#ifdef SPARK_TEST_HAS_IMGUI
#include "Core/EngineContext.h"
#include "Engine/ECS/Components.h"
#include "../GameModules/SparkGameOpenWorld/Source/Events/OWDynamicEventSystem.h"
#include "../GameModules/SparkGameOpenWorld/Source/Gathering/OWGatheringSystem.h"
#include "../GameModules/SparkGameOpenWorld/Source/Player/OWPlayerController.h"
#include "../GameModules/SparkGameOpenWorld/Source/Settlement/OWSettlementSystem.h"
#include "../GameModules/SparkGameOpenWorld/Source/World/OWFrontierScene.h"
#include "../GameModules/SparkGameOpenWorld/Source/World/OWWorldSetup.h"
#endif

namespace
{
    using MereMesh = Spark::Graphics::Detail::OBJStaticMeshData;
    const std::filesystem::path mereRoot(SPARK_TEST_SOURCE_DIR);

    MereMesh ImportMere(const std::string& mesh)
    {
        MereMesh data;
        std::string error;
        ASSERT_TRUE(Spark::Graphics::Detail::LoadOBJStaticMesh(mereRoot / mesh, data, error));
        ASSERT_FALSE(data.vertices.empty());
        ASSERT_FALSE(data.indices.empty());
        return data;
    }

    Spark::Json::Value ReadMere(const std::string& path)
    {
        std::ifstream file(mereRoot / path, std::ios::binary);
        ASSERT_TRUE(file.good());
        std::ostringstream text;
        text << file.rdbuf();
        Spark::Json::Value document;
        ASSERT_TRUE(Spark::Json::ParseStrict(text.str(), &document));
        return document;
    }

    std::set<std::string> MereModels()
    {
        const auto provenance = ReadMere("Art/Blender/SparkGameOpenWorld/Highmere/provenance.json");
        std::set<std::string> models;
        const auto& assets = provenance["assets"];
        for (size_t i = 0; i < assets.Size(); ++i)
        {
            const auto path = assets[i]["obj_path"].AsString();
            ASSERT_TRUE(path.starts_with("Assets/Models/OpenWorld/Highmere/"));
            ASSERT_TRUE(models.insert(path).second);
        }
        return models;
    }
} // namespace

TEST(OpenWorldHighmere_AllExportsLoadWithAssignedMaterialRanges)
{
    const auto models = MereModels();
    ASSERT_EQ(models.size(), size_t{13});
    for (const auto& file : models)
    {
        const auto data = ImportMere(file);
        std::set<int> used;
        size_t cursor = 0;
        for (const auto& range : data.submeshes)
        {
            EXPECT_TRUE(range.materialId >= 0);
            EXPECT_TRUE(used.insert(range.materialId).second);
            EXPECT_EQ(cursor, static_cast<size_t>(range.indexStart));
            EXPECT_GT(range.indexCount, 0u);
            EXPECT_EQ(range.indexCount % 3, 0u);
            cursor += range.indexCount;
        }
        EXPECT_EQ(cursor, data.indices.size());
        EXPECT_TRUE(std::ranges::all_of(data.vertices,
                                        [](const auto& v)
                                        {
                                            return std::isfinite(v.texCoord[0]) && std::isfinite(v.texCoord[1]) &&
                                                   std::abs(std::hypot(v.normal[0], v.normal[1], v.normal[2]) - 1.0f) <
                                                       .001f;
                                        }));
    }
}

TEST(OpenWorldHighmere_FootingMatchesSlabTopsAndEachAuthoredPlank)
{
    using namespace OpenWorld::Bridge;
    const auto slab = ImportMere("Assets/Models/Plane.obj");
    float top = 0;
    for (const auto& v : slab.vertices)
    {
        top = (std::max)(top, v.position[1]);
    }
    ASSERT_TRUE(top > 0);
    for (bool north : {false, true})
    {
        const auto ramp = Approach(north);
        const auto angle = ramp.rotX * std::numbers::pi_v<float> / 180;
        for (float dz : {-3.0f, 0.0f, 3.0f})
        {
            const float surface = ramp.posY + top * ramp.scaleY / std::cos(angle) - dz * std::tan(angle);
            EXPECT_NEAR(Footing(0, 0, ramp.posZ + dz), surface, .001f);
        }
    }

    const auto bridge = ImportMere("Assets/Models/OpenWorld/Kit/bridge_segment.obj");
    std::array<float, 12> tops{};
    for (const auto& v : bridge.vertices)
    {
        const auto& p = v.position;
        // The railings sit above the floor. Scan the level of the plank tops.
        if (p[1] < 1.29f || p[1] > 1.345f || std::abs(p[2]) > 1.16f)
        {
            continue;
        }
        const int bin = static_cast<int>(std::floor((p[0] + 3) * 2));
        if (bin >= 0 && bin < 12)
        {
            tops[static_cast<size_t>(bin)] = (std::max)(tops[static_cast<size_t>(bin)], p[1]);
        }
    }
    for (size_t i = 0; i < tops.size(); ++i)
    {
        const float localX = -2.75f + .5f * static_cast<float>(i);
        EXPECT_NEAR(Footing(0, 0, 14.0f - 1.34f * localX), tops[i], .011f);
    }
    EXPECT_NEAR(Footing(-1.75f, 0, 14), 1.32f, .001f);
    EXPECT_NEAR(Footing(1.75f, 0, 14), 1.32f, .001f);
    EXPECT_NEAR(Footing(-1.76f, 0, 14), 0, .001f);
    EXPECT_NEAR(Footing(1.76f, 0, 14), 0, .001f);
    EXPECT_NEAR(Footing(0, 8, 14), 8, .001f);
    EXPECT_NEAR(Footing(0, -2, 28), -2, .001f);
}

#ifdef SPARK_TEST_HAS_IMGUI
namespace
{
    struct MereContext final : EngineContext
    {
        bool IsHeadless() const override { return false; }
    };
    struct Crossing
    {
        World world;
        MereContext context;
        OpenWorld::OWPlayerSystem player;
        OpenWorld::OWFrontierScene frontier;
        void Start()
        {
            context.SetWorld(&world);
            ASSERT_TRUE(player.Initialize(&context));
            frontier.Open(context.GetTemplateSceneService(), player, false, &context);
            ASSERT_TRUE(frontier.IsOpen());
        }
        ~Crossing()
        {
            frontier.Close();
            player.Shutdown();
        }
        EntityID Find(std::string_view name)
        {
            for (const auto id : world.GetEntitiesWith<NameComponent>())
            {
                if (world.GetComponent<NameComponent>(id)->name == name)
                {
                    return id;
                }
            }
            return entt::null;
        }
        template <typename T> const T& Require(std::string_view name)
        {
            const auto id = Find(name);
            ASSERT_TRUE(id != entt::null);
            const auto* value = world.GetComponent<T>(id);
            ASSERT_TRUE(value != nullptr);
            return *value;
        }
        size_t MainCameras()
        {
            size_t count = 0;
            for (const auto entity : world.GetEntitiesWith<Camera>())
            {
                if (world.GetComponent<Camera>(entity)->isMainCamera)
                {
                    ++count;
                }
            }
            return count;
        }
    };
} // namespace

TEST(OpenWorldHighmere_StagedGeometryAndMaterialsReachTheWorld)
{
    Crossing start;
    start.Start();
    std::set<std::string> present, materials;
    for (const auto id : start.world.GetEntitiesWith<MeshRenderer>())
    {
        const auto* mesh = start.world.GetComponent<MeshRenderer>(id);
        if (!mesh->meshPath.starts_with("Assets/Models/OpenWorld/Highmere/"))
        {
            continue;
        }
        EXPECT_TRUE(mesh->visible);
        present.insert(mesh->meshPath);
        if (mesh->materialPath.empty())
        {
            continue;
        }
        materials.insert(mesh->materialPath);
        const auto mat = ReadMere(mesh->materialPath);
        const std::string albedo = mat["albedo"].AsString();
        EXPECT_TRUE(albedo.starts_with("Assets/Textures/OpenWorld/Highmere/"));
        EXPECT_TRUE(std::filesystem::is_regular_file(mereRoot / albedo));
    }
    EXPECT_TRUE(present == MereModels());
    ASSERT_EQ(materials.size(), size_t{3});
    EXPECT_TRUE(start.Require<MeshRenderer>("OpenWorld_Explorer").meshPath.ends_with("/scout.obj"));
    EXPECT_TRUE(start.Require<MeshRenderer>("OpenWorld_Dawn").materialPath.ends_with("/dawn.json"));
    EXPECT_TRUE(start.Require<MeshRenderer>("OpenWorld_Watershed").materialPath.ends_with("/watershed.json"));
    EXPECT_TRUE(start.Require<MeshRenderer>("OpenWorld_NorthRoad").materialPath.ends_with("/roadbed.json"));
    EXPECT_TRUE(start.Require<MeshRenderer>("OpenWorld_Bridge").meshPath.ends_with("/Kit/bridge_segment.obj"));
    EXPECT_NEAR(start.Require<Transform>("OpenWorld_Bridge").position.z, 14, .001f);
}

TEST(OpenWorldHighmere_ControllerCrossesBothRampsAtRegionElevation)
{
    Crossing start;
    start.Start();
    OpenWorld::OWWorldSetup regions;
    ASSERT_TRUE(regions.Initialize(nullptr));
    OpenWorld::OWGatheringSystem gathering;
    OpenWorld::OWDynamicEventSystem events;
    OpenWorld::OWSettlementSystem settlements;
    OpenWorld::OWPlayerController input;
    input.Initialize(nullptr, start.player, regions, gathering, events, settlements);
    input.SetMoveInput(1, 0, false);
    constexpr float dt = 1.0f / 60.0f;
    for (int i = 1; i <= 250; ++i)
    {
        input.FixedUpdate(dt);
        start.player.FixedUpdate(dt);
        start.frontier.Update(start.player, dt);
        const auto& state = start.player.GetWorldState();
        const auto& hero = start.Require<Transform>("OpenWorld_Explorer");
        const float expected = i <= 40 || i >= 240 ? 0.0f
                               : i < 100           ? .022f * static_cast<float>(i - 40)
                               : i <= 180          ? 1.32f
                                                   : .022f * static_cast<float>(240 - i);
        EXPECT_NEAR(hero.position.y, expected, .001f);
        EXPECT_NEAR(hero.position.z, .1f * static_cast<float>(i), .001f);
        EXPECT_NEAR(state.posY, 0, .001f);
        EXPECT_EQ(state.currentRegionId, 1u);
    }
    start.player.SetPosition(0, 0, 17);
    input.SetMoveInput(0, 1, false);
    for (int i = 0; i < 60; ++i)
    {
        input.FixedUpdate(dt);
    }
    start.frontier.Update(start.player, dt);
    const auto& hero = start.Require<Transform>("OpenWorld_Explorer");
    EXPECT_NEAR(hero.position.x, 6, .001f);
    EXPECT_NEAR(hero.position.y, 0, .001f);
    regions.Shutdown();
}

TEST(OpenWorldHighmere_GrazingMuzzleClearsTheTurfOverAFullCycle)
{
    Crossing start;
    start.Start();
    const auto before = start.world.GetEntityCount();
    const auto& head = start.Require<MeshRenderer>("OpenWorld_Deer_0_Head");
    const auto geometry = ImportMere(head.meshPath);
    float low = std::numeric_limits<float>::max(), high = 0;
    for (int i = 0; i < 96; ++i)
    {
        start.frontier.Update(start.player, .05f);
        const auto& pose = start.Require<Transform>("OpenWorld_Deer_0_Head");
        const float roll = pose.rotation.z * std::numbers::pi_v<float> / 180;
        float minY = std::numeric_limits<float>::max();
        for (const auto& v : geometry.vertices)
        {
            const float y = pose.position.y + v.position[0] * pose.scale.x * std::sin(roll) +
                            v.position[1] * pose.scale.y * std::cos(roll);
            minY = (std::min)(minY, y);
        }
        low = (std::min)(low, minY);
        high = (std::max)(high, minY);
    }
    EXPECT_GE(low, 0.0f);
    EXPECT_LT(low, .08f);
    EXPECT_GT(high, 1.1f);
    EXPECT_EQ(before, start.world.GetEntityCount());
}

TEST(OpenWorldHighmere_LateEditorMainYieldsAndResumesWithoutRespawningCamp)
{
    Crossing start;
    start.Start();
    const auto resident = start.world.CreateEntity("Resident");
    const auto before = start.world.GetEntityCount();
    const auto scout = start.Find("OpenWorld_Explorer");
    const auto herd = start.Find("OpenWorld_Deer_0_Body");
    ASSERT_TRUE(scout != entt::null && herd != entt::null);
    const auto prior = start.Find("OpenWorld_MainCamera");
    ASSERT_TRUE(prior != entt::null);
    auto* active = start.world.GetComponent<Camera>(prior);
    ASSERT_TRUE(active && active->isMainCamera);
    active->isMainCamera = false;
    start.frontier.Update(start.player, .016f);
    EXPECT_EQ(start.MainCameras(), size_t{1});
    EXPECT_TRUE(start.Require<Camera>("OpenWorld_MainCamera").isMainCamera);
    EXPECT_EQ(start.world.GetEntityCount(), before);
    EXPECT_TRUE(start.Find("OpenWorld_Explorer") == scout);
    EXPECT_TRUE(start.Find("OpenWorld_Deer_0_Body") == herd);
    for (int i = 0; i < 2; ++i)
    {
        const auto editor = start.world.CreateEntity("EditorMain");
        start.world.AddComponent<Camera>(editor).isMainCamera = true;
        start.world.AddComponent<Transform>(editor).position = {9, 21, -7};
        start.player.SetPosition(300 + 80.0f * static_cast<float>(i), 8, -140);
        start.frontier.Update(start.player, .016f);
        EXPECT_EQ(start.MainCameras(), size_t{1});
        EXPECT_TRUE(start.Find("OpenWorld_MainCamera") == entt::null);
        EXPECT_TRUE(start.Require<Camera>("EditorMain").isMainCamera);
        EXPECT_NEAR(start.Require<Transform>("EditorMain").position.y, 21, .001f);
        EXPECT_FALSE(start.Require<MeshRenderer>("OpenWorld_Dawn").visible);
        EXPECT_FALSE(start.Require<MeshRenderer>("OpenWorld_Glaciers").visible);
        EXPECT_NEAR(start.Require<Transform>("OpenWorld_Explorer").position.y, 8, .001f);
        start.world.DestroyEntity(editor);
        start.frontier.Update(start.player, .016f);
        EXPECT_EQ(start.MainCameras(), size_t{1});
        EXPECT_TRUE(start.Require<Camera>("OpenWorld_MainCamera").isMainCamera);
        EXPECT_NEAR(start.Require<Transform>("OpenWorld_MainCamera").position.z, -174, .001f);
        EXPECT_NEAR(start.Require<Transform>("OpenWorld_Dawn").position.x, 300 + 80.0f * static_cast<float>(i), .001f);
        EXPECT_TRUE(start.Require<MeshRenderer>("OpenWorld_Glaciers").visible);
        EXPECT_NEAR(start.Require<Transform>("OpenWorld_Bridge").position.z, 14, .001f);
        EXPECT_EQ(start.world.GetEntityCount(), before);
        EXPECT_TRUE(start.Find("OpenWorld_Explorer") == scout);
        EXPECT_TRUE(start.Find("OpenWorld_Deer_0_Body") == herd);
    }
    start.frontier.Close();
    EXPECT_EQ(start.world.GetEntityCount(), size_t{1});
    EXPECT_TRUE(start.world.GetRegistry().valid(resident));
}
#endif
