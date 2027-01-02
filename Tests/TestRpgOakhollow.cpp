/** Oakhollow. Import authored models and drive the actual five-area RPG showcase. */
#include "TestFramework.h"
#include "Graphics/OBJStaticMeshLoader.h"
#include "../GameModules/SparkGameRPG/Source/World/Oakhollow.h"
#include <Spark/JsonUtils.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <set>
#include <stdexcept>
#include <sstream>
#include <string>
#include <string_view>

#ifdef SPARK_TEST_HAS_IMGUI
#include "Core/EngineContext.h"
#include "Engine/ECS/Components.h"
#include "Engine/Dialogue/DialogueSystem.h"
#include "Engine/Gameplay/QuestSystem.h"
#include "../GameModules/SparkGameRPG/Source/Character/RPGCharacterSystem.h"
#include "../GameModules/SparkGameRPG/Source/Combat/RPGCombatSystem.h"
#include "../GameModules/SparkGameRPG/Source/Gameplay/RPGDemoSession.h"
#include "../GameModules/SparkGameRPG/Source/Gameplay/RPGGameplayBridge.h"
#include "../GameModules/SparkGameRPG/Source/Inventory/RPGInventorySystem.h"
#include "../GameModules/SparkGameRPG/Source/NPC/RPGNPCSystem.h"
#include "../GameModules/SparkGameRPG/Source/World/RPGWorldSetup.h"
#endif

namespace
{
    using GlenMesh = Spark::Graphics::Detail::OBJStaticMeshData;
    const std::filesystem::path glenRoot(SPARK_TEST_SOURCE_DIR);

    GlenMesh ImportGlen(const std::string& mesh)
    {
        GlenMesh data;
        std::string error;
        ASSERT_TRUE(Spark::Graphics::Detail::LoadOBJStaticMesh(glenRoot / mesh, data, error));
        ASSERT_FALSE(data.vertices.empty());
        ASSERT_FALSE(data.indices.empty());
        return data;
    }

    Spark::Json::Value ReadGlen(const std::string& path)
    {
        std::ifstream file(glenRoot / path, std::ios::binary);
        ASSERT_TRUE(file.good());
        std::ostringstream text;
        text << file.rdbuf();
        Spark::Json::Value document;
        ASSERT_TRUE(Spark::Json::ParseStrict(text.str(), &document));
        return document;
    }

    std::set<std::string> GlenModels()
    {
        const auto provenance = ReadGlen("Art/Blender/SparkGameRPG/Oakhollow/provenance.json");
        std::set<std::string> models;
        const auto& assets = provenance["assets"];
        for (size_t i = 0; i < assets.Size(); ++i)
        {
            const auto path = assets[i]["obj_path"].AsString();
            ASSERT_TRUE(path.starts_with("Assets/Models/RPG/Oakhollow/"));
            ASSERT_TRUE(models.insert(path).second);
        }
        return models;
    }
} // namespace

TEST(RpgOakhollow_AllExportsLoadWithAssignedMaterialRanges)
{
    const auto models = GlenModels();
    ASSERT_EQ(models.size(), size_t{35});
    for (const auto& file : models)
    {
        const auto data = ImportGlen(file);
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

TEST(RpgOakhollow_EveryStagedAssetBelongsToAnAreaOrCharacter)
{
    const auto models = GlenModels();
    std::set<std::string> used;
    using namespace RPG::Oakhollow;
    for (const auto& item : Places)
    {
        EXPECT_NE(0u, item.areas);
        used.insert(item.mesh);
        if (std::string_view(item.material).empty())
        {
            continue;
        }
        const auto material = ReadGlen(item.material);
        const auto image = material["albedo"].AsString();
        EXPECT_TRUE(image.starts_with("Assets/Textures/RPG/Oakhollow/"));
        EXPECT_TRUE(std::filesystem::is_regular_file(glenRoot / image));
    }
    for (uint32_t id :
         {100u, 101u, 102u, 103u, 104u, 200u, 201u, 202u, 203u, 204u, 300u, 301u, 302u, 303u, 400u, 401u, 402u, 403u})
    {
        const auto enemy = Appearance(id);
        used.insert(enemy.body);
        used.insert(enemy.head);
    }
    for (uint32_t weapon : {10u, 11u, 12u, 13u, 14u, 15u})
    {
        used.insert(MainHand(weapon));
    }
    for (const char* name :
         {"square", "meadow", "shield", "rowan", "rowan_head", "traveller", "traveller_head", "condition", "garnet"})
    {
        used.insert(std::string("Assets/Models/RPG/Oakhollow/") + name + ".obj");
    }
    EXPECT_TRUE(used == models);
}

TEST(RpgOakhollow_HealthGaugeBoundsAndInvalidValues)
{
    using RPG::Oakhollow::HealthFraction;
    const float nan = std::numeric_limits<float>::quiet_NaN();
    EXPECT_NEAR(HealthFraction(1, 4), 0.25f, 0.0001f);
    EXPECT_EQ(HealthFraction(50, 35), 1.0f);
    EXPECT_EQ(HealthFraction(20, 0), 0.0f);
    EXPECT_EQ(HealthFraction(-1, 50), 0.0f);
    EXPECT_EQ(HealthFraction(nan, 5), 0.0f);
    EXPECT_EQ(HealthFraction(3, nan), 0.0f);
    EXPECT_EQ(RPG::Oakhollow::AreaBit(UINT32_MAX), RPG::Oakhollow::Village);
}

#ifdef SPARK_TEST_HAS_IMGUI
namespace
{
    class GlenContext final : public EngineContext
    {
      public:
        bool IsHeadless() const override { return false; }
        Spark::DialogueSystem* GetDialogue() override { return &dialogue; }
        Spark::IDialogueService* GetDialogueService() override { return &dialogue; }

      private:
        Spark::DialogueSystem dialogue;
    };

    struct OakhollowRun
    {
        World world;
        GlenContext context;
        RPG::RPGCharacterSystem characters;
        RPG::RPGCombatSystem combat;
        RPG::RPGInventorySystem inventory;
        RPG::RPGNPCSystem residents;
        RPG::RPGWorldSetup scene;
        RPG::RPGGameplayBridge bridge;
        RPG::RPGDemoSession session;
        bool ready = false;

        OakhollowRun()
        {
            context.SetWorld(&world);
            Spark::Gameplay::QuestSystem::GetInstance().Initialize();
            ready = characters.Initialize(&context) && combat.Initialize(&context) && inventory.Initialize(&context) &&
                    residents.Initialize(&context) && scene.Initialize(&context) &&
                    bridge.Initialize(&context, &characters) &&
                    session.Initialize(&characters, &combat, &inventory, &residents, &scene);
        }
        ~OakhollowRun()
        {
            session.Shutdown();
            bridge.Shutdown();
            scene.Shutdown();
            residents.Shutdown();
            inventory.Shutdown();
            combat.Shutdown();
            characters.Shutdown();
            Spark::Gameplay::QuestSystem::GetInstance().Shutdown();
        }
        OakhollowRun(const OakhollowRun&) = delete;
        OakhollowRun& operator=(const OakhollowRun&) = delete;

        void Sync() { scene.SyncShowcaseScene(session, residents); }
        EntityID Find(std::string_view name)
        {
            for (auto id : world.GetEntitiesWith<NameComponent>())
            {
                if (world.GetComponent<NameComponent>(id)->name == name)
                {
                    return id;
                }
            }
            throw std::runtime_error("Missing Oakhollow entity " + std::string(name));
        }

        template <class T> T& Component(std::string_view name)
        {
            auto* item = world.GetComponent<T>(Find(name));
            ASSERT_TRUE(item != nullptr);
            return *item;
        }
        MeshRenderer& Mesh(std::string_view name) { return Component<MeshRenderer>(name); }
    };
} // namespace

TEST(RpgOakhollow_TravelSelectsActualLocationsAndResidentsWithoutReallocation)
{
    OakhollowRun run;
    ASSERT_TRUE(run.ready);
    EXPECT_FALSE(run.scene.HasShowcaseScene());
    run.Sync();
    const size_t count = run.world.GetEntityCount();
    const auto hero = run.Find("RPG_Hero_Body");
    const auto lens = run.Find("RPG_ShowcaseCamera");
    EXPECT_TRUE(run.Mesh("RPG_VillageWell").visible);
    EXPECT_TRUE(run.Mesh("RPG_AcornRoost").visible);
    EXPECT_TRUE(run.Mesh("RPG_NPC_3_Head").visible);
    const std::array<size_t, 5> population{4, 2, 0, 0, 1};
    for (const uint32_t id : {2u, 3u, 4u, 5u, 1u})
    {
        run.scene.SyncShowcaseScene(id, false, &run.residents);
        for (const auto& location : RPG::Oakhollow::Places)
        {
            const auto& mesh = run.Mesh(location.name);
            EXPECT_EQ(mesh.visible, (location.areas & RPG::Oakhollow::AreaBit(id)) != 0);
            EXPECT_EQ(mesh.meshPath, std::string(location.mesh));
            EXPECT_EQ(mesh.materialPath, std::string(location.material));
        }
        for (size_t i = 0; i < 4; ++i)
        {
            const std::string base = "RPG_NPC_" + std::to_string(i);
            EXPECT_EQ(run.Mesh(base + "_Body").visible, i < population[id - 1]);
            EXPECT_EQ(run.Mesh(base + "_Head").visible, i < population[id - 1]);
        }
        EXPECT_EQ(run.Mesh("RPG_VillageWell").visible, id == 1);
        EXPECT_EQ(run.Mesh("RPG_HoneySky").visible, id != 3);
        const auto& tile = run.Mesh("RPG_CobblestonePlaza").materialPath;
        EXPECT_TRUE(tile.ends_with(id == 3 || id == 4 ? "/ashlar.json" : "/square.json"));
        EXPECT_TRUE(std::filesystem::is_regular_file(glenRoot / tile));
        EXPECT_FALSE(run.Mesh("RPG_RemainingHP").visible);
        EXPECT_EQ(count, run.world.GetEntityCount());
        EXPECT_TRUE(run.Find("RPG_Hero_Body") == hero);
        EXPECT_TRUE(run.Find("RPG_ShowcaseCamera") == lens);
    }
    run.scene.ClearShowcaseScene();
    EXPECT_EQ(size_t{0}, run.world.GetEntityCount());
}

TEST(RpgOakhollow_FirstHuntProjectsDamageAndRestoresTheCorrectHealthCeiling)
{
    OakhollowRun run;
    ASSERT_TRUE(run.ready);
    run.Sync();
    EXPECT_FALSE(run.Mesh("RPG_CombatEnemy_Body").visible);
    run.session.Travel(2);
    ASSERT_TRUE(run.session.IsInCombat());
    ASSERT_EQ(run.session.GetActiveEnemyId(), 100u);
    run.Sync();
    EXPECT_TRUE(run.Mesh("RPG_Thornwood").visible);
    EXPECT_TRUE(run.Mesh("RPG_CombatEnemy_Head").meshPath.ends_with("/wolf_head.obj"));
    EXPECT_TRUE(run.Mesh("RPG_RemainingHP").visible);
    const auto initial = run.Component<Transform>("RPG_RemainingHP");
    const float full = run.session.GetActiveEnemyMaxHealth();
    EXPECT_NEAR(full, 65.0f, .001f);
    EXPECT_NEAR(initial.scale.x, 1.0f, .0001f);
    run.session.WeaponStrike();
    ASSERT_TRUE(run.session.IsInCombat());
    const float remaining = run.session.GetActiveEnemyHealth();
    ASSERT_TRUE(remaining > 0 && remaining < full);
    run.Sync();
    const auto& hit = run.Component<Transform>("RPG_RemainingHP");
    EXPECT_NEAR(initial.position.x, hit.position.x, .0001f);
    EXPECT_NEAR(hit.scale.x, remaining / full, .0001f);
    const auto save = run.session.SerializeState();
    ASSERT_TRUE(run.session.CanRestoreState(save));
    run.scene.ClearShowcaseScene();
    ASSERT_TRUE(run.session.RestoreState(save));
    run.Sync();
    EXPECT_NEAR(run.session.GetActiveEnemyMaxHealth(), full, .0001f);
    EXPECT_NEAR(run.Component<Transform>("RPG_RemainingHP").scale.x, remaining / full, .0001f);
    run.session.Flee();
    run.Sync();
    EXPECT_FALSE(run.Mesh("RPG_Condition").visible);
    EXPECT_FALSE(run.Mesh("RPG_RemainingHP").visible);
    EXPECT_FALSE(run.Mesh("RPG_CombatEnemy_Head").visible);
    EXPECT_FALSE(run.Mesh("RPG_CombatEnemy_Body").visible);
}

TEST(RpgOakhollow_ResetChangesTheHeldGearWithoutChangingCameraOrRegistrySize)
{
    OakhollowRun run;
    ASSERT_TRUE(run.ready);
    run.Sync();
    const auto count = run.world.GetEntityCount();
    const auto camera = run.Find("RPG_ShowcaseCamera");
    EXPECT_TRUE(run.Mesh("RPG_MainHand").meshPath.ends_with("/sword.obj"));
    EXPECT_TRUE(run.Mesh("RPG_OffHand").visible);
    run.session.Reset(RPG::CharacterClass::Mage);
    run.Sync();
    EXPECT_TRUE(run.Mesh("RPG_MainHand").meshPath.ends_with("/staff.obj"));
    EXPECT_FALSE(run.Mesh("RPG_OffHand").visible);
    run.session.Reset(RPG::CharacterClass::Ranger);
    run.Sync();
    EXPECT_TRUE(run.Mesh("RPG_MainHand").meshPath.ends_with("/bow.obj"));
    EXPECT_FALSE(run.Mesh("RPG_OffHand").visible);
    run.session.Reset(RPG::CharacterClass::Paladin);
    run.Sync();
    EXPECT_TRUE(run.Mesh("RPG_MainHand").meshPath.ends_with("/sword.obj"));
    EXPECT_TRUE(run.Mesh("RPG_OffHand").visible);
    EXPECT_TRUE(camera == run.Find("RPG_ShowcaseCamera"));
    EXPECT_EQ(count, run.world.GetEntityCount());
}

TEST(RpgOakhollow_LateHostCameraTakesPriorityAndRemovalRestoresTheSceneView)
{
    OakhollowRun run;
    ASSERT_TRUE(run.ready);
    run.Sync();
    const auto actor = run.Find("RPG_Hero_Body");
    const auto first = run.Find("RPG_ShowcaseCamera");
    const auto population = run.world.GetEntityCount();
    const auto cameras = [&run]()
    {
        size_t count = 0;
        for (auto entity : run.world.GetEntitiesWith<Camera>())
        {
            if (run.world.GetComponent<Camera>(entity)->isMainCamera)
            {
                ++count;
            }
        }
        return count;
    };
    ASSERT_EQ(cameras(), size_t{1});
    const auto host = run.world.CreateEntity("Editor camera");
    auto& transform = run.world.AddComponent<Transform>(host);
    transform.position = {9, 13, -17};
    transform.rotation = {21, 5, 0};
    auto& camera = run.world.AddComponent<Camera>(host);
    camera.isMainCamera = true;
    camera.fov = 73;
    // Repeated ticks must neither keep a second main camera nor restage the adventure.
    run.Sync();
    run.Sync();
    ASSERT_TRUE(run.world.GetRegistry().valid(host));
    ASSERT_FALSE(run.world.GetRegistry().valid(first));
    EXPECT_EQ(cameras(), size_t{1});
    EXPECT_EQ(run.world.GetEntityCount(), population);
    EXPECT_TRUE(run.Find("RPG_Hero_Body") == actor);
    const auto* lens = run.world.GetComponent<Camera>(host);
    const auto* pose = run.world.GetComponent<Transform>(host);
    ASSERT_TRUE(lens && lens->isMainCamera && pose);
    EXPECT_NEAR(lens->fov, 73.0f, .001f);
    EXPECT_NEAR(pose->position.x, 9.0f, .001f);
    EXPECT_NEAR(pose->position.y, 13.0f, .001f);
    EXPECT_NEAR(pose->position.z, -17.0f, .001f);
    EXPECT_NEAR(pose->rotation.x, 21.0f, .001f);
    EXPECT_NEAR(pose->rotation.y, 5.0f, .001f);

    run.world.DestroyEntity(host);
    run.Sync();
    const auto restored = run.Find("RPG_ShowcaseCamera");
    run.Sync();
    EXPECT_EQ(cameras(), size_t{1});
    EXPECT_EQ(run.world.GetEntityCount(), population);
    EXPECT_TRUE(run.Find("RPG_Hero_Body") == actor);
    EXPECT_TRUE(run.Find("RPG_ShowcaseCamera") == restored);
    EXPECT_TRUE(run.Component<Camera>("RPG_ShowcaseCamera").isMainCamera);
    EXPECT_NEAR(run.Component<Camera>("RPG_ShowcaseCamera").fov, 55.0f, .001f);
    EXPECT_NEAR(run.Component<Transform>("RPG_ShowcaseCamera").position.z, -23.0f, .001f);
    run.scene.ClearShowcaseScene();
    EXPECT_EQ(run.world.GetEntityCount(), size_t{0});
}
#endif
