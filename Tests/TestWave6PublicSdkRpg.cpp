/** @file TestWave6PublicSdkRpg.cpp
 * Real host bridges behind the RPG public SDK boundary. No renderer or fake NavMesh.
 */
#include "TestFramework.h"

#ifdef SPARK_TEST_HAS_IMGUI

#include "Engine/Dialogue/DialogueSystem.h"
#include "Engine/ECS/Components.h"
#include "Engine/Gameplay/QuestSystem.h"
#include "Engine/SaveSystem/SaveSystem.h"
#include <Spark/NativeDiagnostics.h>
#include <Spark/IWeatherService.h>
#include <Spark/Version.h>
#include "../GameModules/SparkGameRPG/Source/Character/RPGCharacterSystem.h"
#include "../GameModules/SparkGameRPG/Source/Combat/RPGCombatSystem.h"
#include "../GameModules/SparkGameRPG/Source/Core/RPGEngineSystems.h"
#include "../GameModules/SparkGameRPG/Source/Gameplay/RPGDemoSession.h"
#include "../GameModules/SparkGameRPG/Source/Gameplay/RPGGameplayBridge.h"
#include "../GameModules/SparkGameRPG/Source/Gameplay/RPGQuestAutopilot.h"
#include "../GameModules/SparkGameRPG/Source/Inventory/RPGInventorySystem.h"
#include "../GameModules/SparkGameRPG/Source/NPC/RPGNPCSystem.h"
#include "../GameModules/SparkGameRPG/Source/World/RPGWorldSetup.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace
{
    using namespace RPG;
    using Native = Spark::NativeDiagnostics;

    // Concrete host types remain confined to this test. The module receives
    // only its SDK interface and opaque native subsystem handles.
    class PublicRpgContext final : public Spark::IEngineContext
    {
      public:
        explicit PublicRpgContext(World* world, Spark::DialogueSystem* dialogue = nullptr,
                                  Spark::SaveSystem* saves = nullptr)
            : m_world(world), m_dialogue(dialogue), m_saves(saves)
        {
        }
        GraphicsEngine* GetGraphics() override { return nullptr; }
        const GraphicsEngine* GetGraphics() const override { return nullptr; }
        InputManager* GetInput() override { return nullptr; }
        const InputManager* GetInput() const override { return nullptr; }
        Timer* GetTimer() override { return nullptr; }
        const Timer* GetTimer() const override { return nullptr; }
        Spark::EventBus* GetEventBus() override { return nullptr; }
        const Spark::EventBus* GetEventBus() const override { return nullptr; }
        AudioEngine* GetAudio() override { return nullptr; }
        const AudioEngine* GetAudio() const override { return nullptr; }
        PhysicsSystem* GetPhysics() override { return nullptr; }
        const PhysicsSystem* GetPhysics() const override { return nullptr; }
        World* GetWorld() override { return m_world; }
        const World* GetWorld() const override { return m_world; }
        Spark::DialogueSystem* GetDialogue() override { return serviceOnly ? nullptr : m_dialogue; }
        const Spark::DialogueSystem* GetDialogue() const override { return serviceOnly ? nullptr : m_dialogue; }
        Spark::SaveSystem* GetSaveSystem() override { return m_saves; }
        const Spark::SaveSystem* GetSaveSystem() const override { return m_saves; }
        Spark::IDialogueService* GetDialogueService() override { return m_dialogue; }
        bool serviceOnly = false;
        bool headless = false;
        bool IsHeadless() const override { return headless; }
        Spark::IWeatherService* weather = nullptr;
        Spark::IWeatherService* GetWeatherService() override { return weather; }
        Spark::ISaveService* GetSaveService() override { return nullptr; }
        uint32_t GetEngineVersion() const override { return 0; }
        uint32_t GetSDKVersion() const override { return SPARK_SDK_VERSION; }

      private:
        World* m_world;
        Spark::DialogueSystem* m_dialogue;
        Spark::SaveSystem* m_saves;
    };

    struct SceneRun
    {
        World ecs;
        PublicRpgContext context{&ecs};
        RPGWorldSetup world;
        RPGNPCSystem npcs;
        bool initialized = false;

        SceneRun() { initialized = world.Initialize(&context) && npcs.Initialize(&context); }
        ~SceneRun()
        {
            world.Shutdown();
            npcs.Shutdown();
        }
        EntityID Find(std::string_view name)
        {
            for (const auto entity : ecs.GetRegistry().view<NameComponent>())
                if (ecs.GetComponent<NameComponent>(entity)->name == name)
                    return entity;
            return entt::null;
        }
        MeshRenderer* Mesh(std::string_view name)
        {
            const auto entity = Find(name);
            return entity == entt::null ? nullptr : ecs.GetComponent<MeshRenderer>(entity);
        }
    };

    struct QuestRun
    {
        World ecs;
        Spark::DialogueSystem dialogue;
        PublicRpgContext context;
        RPGCharacterSystem characters;
        RPGCombatSystem combat;
        RPGInventorySystem inventory;
        RPGNPCSystem npcs;
        RPGWorldSetup world;
        RPGGameplayBridge bridge;
        RPGDemoSession session;
        RPGEngineSystems engine;
        bool initialized = false;

        explicit QuestRun(Spark::SaveSystem* saves = nullptr) : context(&ecs, &dialogue, saves)
        {
            Spark::Gameplay::QuestSystem::GetInstance().Initialize();
            initialized =
                characters.Initialize(&context) && combat.Initialize(&context) && inventory.Initialize(&context) &&
                npcs.Initialize(&context) && world.Initialize(&context) && bridge.Initialize(&context, &characters) &&
                session.Initialize(&characters, &combat, &inventory, &npcs, &world) && engine.Initialize(&context);
        }
        ~QuestRun()
        {
            engine.Shutdown();
            session.Shutdown();
            bridge.Shutdown();
            world.Shutdown();
            npcs.Shutdown();
            inventory.Shutdown();
            combat.Shutdown();
            characters.Shutdown();
            Spark::Gameplay::QuestSystem::GetInstance().Shutdown();
        }
        uint32_t Player() const { return session.GetPlayerCharacterId(); }
        int Potions() const
        {
            int count = 0;
            for (const auto& stack : session.GetPlayerInventory().slots)
                if (stack.itemDefId == 1)
                    count += stack.count;
            return count;
        }
        bool FinishHunt()
        {
            RPGQuestAutopilot autopilot(1, "Shadow Wolf");
            for (int frame = 0; frame < 108000 && autopilot.GetOutcome() == RPGQuestAutopilot::Outcome::Running;
                 ++frame)
            {
                combat.Update(1.0f / 60.0f);
                autopilot.Step(session);
            }
            return autopilot.GetOutcome() == RPGQuestAutopilot::Outcome::Completed && autopilot.GetKills() == 5;
        }
    };

    class SaveRoot
    {
      public:
        SaveRoot() : system(Spark::SaveSystem::GetInstance()), previous(system.GetSaveDirectory())
        {
            static std::atomic<uint32_t> serial{0};
            path = std::filesystem::temp_directory_path() /
                   ("spark_wave6_rpg_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) +
                    "_" + std::to_string(++serial));
            std::error_code error;
            owned = std::filesystem::create_directory(path, error);
            initialized = owned && !error && system.Initialize(path.string());
        }
        ~SaveRoot()
        {
            system.SetSaveDirectory(previous);
            std::error_code error;
            if (owned)
                std::filesystem::remove_all(path, error);
        }
        Spark::SaveSystem& system;
        bool initialized = false;

      private:
        std::string previous;
        std::filesystem::path path;
        bool owned = false;
    };

    float Distance(float ax, float az, float bx, float bz)
    {
        return std::hypot(bx - ax, bz - az);
    }

    // Same real walkable triangle geometry used by MOD350 navigation tests: a
    // 4 m grid with a 68 m wall cut out of the elder's route to her evening post.
    void WallGround(std::vector<DirectX::XMFLOAT3>& vertices, std::vector<uint32_t>& indices)
    {
        constexpr int columns = 30;
        constexpr int rows = 20;
        for (int row = 0; row <= rows; ++row)
            for (int column = 0; column <= columns; ++column)
                vertices.push_back({-60.0f + column * 4.0f, 0.0f, -40.0f + row * 4.0f});
        for (int row = 0; row < rows; ++row)
        {
            for (int column = 0; column < columns; ++column)
            {
                const float x = -58.0f + column * 4.0f;
                const float z = -38.0f + row * 4.0f;
                if (x > -28.0f && x < 40.0f && z > -12.0f && z < -8.0f)
                    continue;
                const auto a = static_cast<uint32_t>(row * (columns + 1) + column);
                const auto b = a + columns + 1;
                indices.insert(indices.end(), {a, b, b + 1, a, b + 1, a + 1});
            }
        }
    }
} // namespace

TEST(Wave6PublicSdkRpg_WeatherUsesOnlyPublicServiceAndPropagatesRejection)
{
    struct Weather final : Spark::IWeatherService
    {
        Spark::WeatherPreset last = Spark::WeatherPreset::Storm;
        float seconds = -1.0f;
        bool SetWeather(Spark::WeatherPreset preset, float, float transition) override
        {
            last = preset;
            seconds = transition;
            return preset != Spark::WeatherPreset::Storm;
        }
    } service;
    PublicRpgContext context(nullptr);
    context.weather = &service;
    RPGEngineSystems systems;
    ASSERT_TRUE(context.GetWeather() == nullptr);
    ASSERT_TRUE(systems.Initialize(&context));
    EXPECT_TRUE(service.last == Spark::WeatherPreset::Clear);
    EXPECT_TRUE(systems.SetWeather("rain").starts_with("Weather set to rain"));
    EXPECT_TRUE(service.last == Spark::WeatherPreset::Rain);
    EXPECT_NEAR(service.seconds, 5.0f, 0.001f);
    EXPECT_EQ(systems.SetWeather("storm"), std::string("Weather system not available"));
}

TEST(Wave6PublicSdkRpg_HeadlessPreservesGameplayWithoutDecorativeEntities)
{
    SceneRun run;
    ASSERT_TRUE(run.initialized);
    run.context.headless = true;
    run.world.SyncShowcaseScene(1, true, &run.npcs);
    EXPECT_EQ(run.ecs.GetEntityCount(), size_t{0});
    EXPECT_FALSE(run.world.HasShowcaseScene());
    EXPECT_EQ(run.world.GetAreaCount(), size_t{5});
    EXPECT_TRUE(run.npcs.GetNPC(1) != nullptr);
}

TEST(Wave6PublicSdkRpg_InitializeDoesNotCreateSceneEntities)
{
    SceneRun run;
    ASSERT_TRUE(run.initialized);
    EXPECT_EQ(run.ecs.GetEntityCount(), size_t{0});
    EXPECT_FALSE(run.world.HasShowcaseScene());
    EXPECT_EQ(run.world.GetAreaCount(), size_t{5});
}

TEST(Wave6PublicSdkRpg_OakhollowHasRealAuthoredPropsAndMainCamera)
{
    SceneRun run;
    ASSERT_TRUE(run.initialized);
    EXPECT_TRUE(run.context.GetDialogue() == nullptr);
    EXPECT_TRUE(run.context.GetWorld() == &run.ecs);
    run.world.SyncShowcaseScene(1, false, &run.npcs);
    ASSERT_TRUE(run.world.HasShowcaseScene());
    const auto cameraEntity = run.Find("RPG_ShowcaseCamera");
    ASSERT_TRUE(cameraEntity != entt::null);
    const auto* camera = run.ecs.GetComponent<Camera>(cameraEntity);
    ASSERT_TRUE(camera != nullptr);
    EXPECT_TRUE(camera->isMainCamera);
    EXPECT_NEAR(camera->fov, 55.0f, 0.001f);
    EXPECT_NEAR(camera->nearPlane, 0.2f, 0.001f);
    for (const char* name : {"RPG_VillageWell", "RPG_QuestSignpost", "RPG_TreasureChest", "RPG_WallSconce_Left"})
    {
        const auto* mesh = run.Mesh(name);
        ASSERT_TRUE(mesh != nullptr);
        EXPECT_TRUE(mesh->visible);
        EXPECT_TRUE(std::filesystem::is_regular_file(std::filesystem::path(SPARK_TEST_SOURCE_DIR) / mesh->meshPath));
        EXPECT_TRUE(mesh->meshPath.starts_with("Assets/Models/RPG/Kit/"));
    }
}

TEST(Wave6PublicSdkRpg_ThornwoodUpdatesGroundNpcAndCombatPresentation)
{
    SceneRun run;
    ASSERT_TRUE(run.initialized);
    run.world.SyncShowcaseScene(1, false, &run.npcs);
    auto* ground = run.Mesh("RPG_Ground");
    ASSERT_TRUE(ground != nullptr);
    const float villageGreen = ground->baseColorTint.y;
    run.world.SyncShowcaseScene(2, true, &run.npcs);
    EXPECT_LT(ground->baseColorTint.y, villageGreen);
    ASSERT_TRUE(run.Mesh("RPG_NPC_0_Body") != nullptr);
    ASSERT_TRUE(run.Mesh("RPG_NPC_1_Body") != nullptr);
    ASSERT_TRUE(run.Mesh("RPG_NPC_2_Body") != nullptr);
    EXPECT_TRUE(run.Mesh("RPG_NPC_0_Body")->visible);
    EXPECT_TRUE(run.Mesh("RPG_NPC_1_Body")->visible);
    EXPECT_FALSE(run.Mesh("RPG_NPC_2_Body")->visible);
    ASSERT_TRUE(run.Mesh("RPG_CombatEnemy_Body") != nullptr);
    EXPECT_TRUE(run.Mesh("RPG_CombatEnemy_Body")->visible);
    run.world.SyncShowcaseScene(2, false, &run.npcs);
    EXPECT_FALSE(run.Mesh("RPG_CombatEnemy_Body")->visible);
    const auto camera = run.Find("RPG_ShowcaseCamera");
    ASSERT_TRUE(camera != entt::null);
    ASSERT_TRUE(run.ecs.GetComponent<Camera>(camera) != nullptr);
    EXPECT_TRUE(run.ecs.GetComponent<Camera>(camera)->isMainCamera);
}

TEST(Wave6PublicSdkRpg_RepeatedSceneSyncPreservesEntityIdentity)
{
    SceneRun run;
    ASSERT_TRUE(run.initialized);
    run.world.SyncShowcaseScene(1, false, &run.npcs);
    const auto camera = run.Find("RPG_ShowcaseCamera");
    const auto well = run.Find("RPG_VillageWell");
    const auto count = run.ecs.GetEntityCount();
    ASSERT_TRUE(count > 0);
    for (int frame = 0; frame < 30; ++frame)
    {
        run.world.Update(0.05f);
        run.world.SyncShowcaseScene(frame % 2 + 1, frame % 2 != 0, &run.npcs);
    }
    EXPECT_EQ(run.ecs.GetEntityCount(), count);
    EXPECT_TRUE(run.Find("RPG_ShowcaseCamera") == camera);
    EXPECT_TRUE(run.Find("RPG_VillageWell") == well);
}

TEST(Wave6PublicSdkRpg_ClearScenePreservesHostOwnedEntity)
{
    SceneRun run;
    ASSERT_TRUE(run.initialized);
    const auto sentinel = run.ecs.CreateEntity("Host sentinel");
    run.ecs.AddComponent<Transform>(sentinel).position = {7.0f, 8.0f, 9.0f};
    run.world.SyncShowcaseScene(1, false);
    ASSERT_TRUE(run.ecs.GetEntityCount() > 1);
    run.world.ClearShowcaseScene();
    run.world.ClearShowcaseScene();
    EXPECT_FALSE(run.world.HasShowcaseScene());
    EXPECT_EQ(run.ecs.GetEntityCount(), size_t{1});
    ASSERT_TRUE(run.ecs.GetRegistry().valid(sentinel));
    EXPECT_NEAR(run.ecs.GetComponent<Transform>(sentinel)->position.z, 9.0f, 0.001f);
    run.world.SyncShowcaseScene(2, false);
    EXPECT_TRUE(run.world.HasShowcaseScene());
    EXPECT_TRUE(run.ecs.GetEntityCount() > 1);
}

TEST(Wave6PublicSdkRpg_ClearSceneLeavesExistingMainCameraUntouched)
{
    SceneRun run;
    ASSERT_TRUE(run.initialized);
    const auto camera = run.ecs.CreateEntity("Host camera");
    run.ecs.AddComponent<Transform>(camera).position = {8.0f, 4.0f, -6.0f};
    run.ecs.AddComponent<Camera>(camera).isMainCamera = true;
    run.world.SyncShowcaseScene(1, false);
    ASSERT_TRUE(run.world.HasShowcaseScene());
    run.world.ClearShowcaseScene();
    ASSERT_TRUE(run.ecs.GetRegistry().valid(camera));
    EXPECT_EQ(run.ecs.GetEntityCount(), size_t{1});
    ASSERT_TRUE(run.ecs.GetComponent<Camera>(camera) != nullptr);
    EXPECT_TRUE(run.ecs.GetComponent<Camera>(camera)->isMainCamera);
    EXPECT_NEAR(run.ecs.GetComponent<Transform>(camera)->position.x, 8.0f, 0.001f);
}

TEST(Wave6PublicSdkRpg_DestroyedCameraRebuildsSceneWithoutOrphans)
{
    SceneRun run;
    ASSERT_TRUE(run.initialized);
    run.world.SyncShowcaseScene(1, false);
    ASSERT_TRUE(run.ecs.GetEntityCount() > 0);
    const auto count = run.ecs.GetEntityCount();
    const auto camera = run.Find("RPG_ShowcaseCamera");
    ASSERT_TRUE(camera != entt::null);
    run.ecs.DestroyEntity(camera);
    run.world.SyncShowcaseScene(1, false);
    EXPECT_TRUE(run.world.HasShowcaseScene());
    EXPECT_TRUE(run.Find("RPG_ShowcaseCamera") != entt::null);
    EXPECT_EQ(run.ecs.GetEntityCount(), count);
}

TEST(Wave6PublicSdkRpg_NullContextKeepsWorldDefinitionsUsable)
{
    RPGWorldSetup world;
    ASSERT_TRUE(world.Initialize(nullptr));
    world.SyncShowcaseScene(1, false);
    EXPECT_FALSE(world.HasShowcaseScene());
    ASSERT_TRUE(world.GetArea(1) != nullptr);
    EXPECT_TRUE(world.GetArea(1)->isSafeZone);
    ASSERT_TRUE(world.GetArea(2) != nullptr);
    EXPECT_FALSE(world.GetArea(2)->encounters.empty());
    EXPECT_TRUE(world.GetArea(UINT32_MAX) == nullptr);
    world.Shutdown();
}

TEST(Wave6PublicSdkRpg_RealAreaBakeWalksBlacksmithToEveningPost)
{
    SceneRun run;
    ASSERT_TRUE(run.initialized);
    ASSERT_TRUE(run.npcs.BuildAreaNavigation(run.world.GetAreas()));
    run.npcs.Update(11.0f * 60.0f + 59.0f);
    const auto* smith = run.npcs.GetNPC(1);
    ASSERT_TRUE(smith != nullptr);
    EXPECT_NEAR(smith->posX, 50.0f, 0.001f);
    run.npcs.Update(1.0f);
    ASSERT_FALSE(smith->route.empty());
    float largestStep = 0;
    for (int frame = 0; frame < 600 && !smith->route.empty(); ++frame)
    {
        const float x = smith->posX, z = smith->posZ;
        run.npcs.Update(0.05f);
        largestStep = std::max(largestStep, Distance(x, z, smith->posX, smith->posZ));
    }
    EXPECT_TRUE(smith->route.empty());
    EXPECT_NEAR(smith->posX, 55.0f, 0.25f);
    EXPECT_NEAR(smith->posZ, 40.0f, 0.25f);
    EXPECT_LE(largestStep, 3.0f * 0.05f + 0.001f);
}

TEST(Wave6PublicSdkRpg_RealObstacleBakeWalksAroundWallWithoutTeleport)
{
    SceneRun run;
    ASSERT_TRUE(run.initialized);
    std::vector<DirectX::XMFLOAT3> vertices;
    std::vector<uint32_t> indices;
    WallGround(vertices, indices);
    ASSERT_TRUE(run.npcs.BuildAreaNavMesh(1, vertices, indices));
    run.npcs.Update(10.0f * 60.0f + 59.0f);
    const auto* elder = run.npcs.GetNPC(2);
    ASSERT_TRUE(elder != nullptr);
    float distance = 0, largestStep = 0;
    bool enteredWall = false, arrived = false;
    for (int frame = 0; frame < 2400; ++frame)
    {
        const float x = elder->posX, z = elder->posZ;
        run.npcs.Update(0.05f);
        const float step = Distance(x, z, elder->posX, elder->posZ);
        distance += step;
        largestStep = std::max(largestStep, step);
        enteredWall |= elder->posX > -27.5f && elder->posX < 39.5f && elder->posZ > -11.5f && elder->posZ < -8.5f;
        if (elder->route.empty() && Distance(elder->posX, elder->posZ, 10.0f, -20.0f) < 0.25f)
        {
            arrived = true;
            break;
        }
    }
    EXPECT_TRUE(arrived);
    EXPECT_FALSE(enteredWall);
    EXPECT_GT(distance, 1.5f * Distance(0, 0, 10, -20));
    EXPECT_LE(largestStep, 0.151f);
}

TEST(Wave6PublicSdkRpg_UnbakedRouteFailsClosedAtScheduleBoundary)
{
    SceneRun run;
    ASSERT_TRUE(run.initialized);
    EXPECT_FALSE(run.npcs.BuildAreaNavMesh(1, {}, {}));
    run.npcs.Update(11.0f * 60.0f + 1.0f);
    const auto* elder = run.npcs.GetNPC(2);
    ASSERT_TRUE(elder != nullptr);
    EXPECT_TRUE(elder->currentBehavior == NPCBehavior::Idle);
    EXPECT_TRUE(elder->route.empty());
    EXPECT_NEAR(elder->posX, 0.0f, 0.001f);
    EXPECT_NEAR(elder->posZ, 0.0f, 0.001f);
}

TEST(Wave6PublicSdkRpg_PublicDialogueServiceRegistersAndRemovesOwnedTree)
{
    QuestRun run;
    ASSERT_TRUE(run.initialized);
    EXPECT_TRUE(run.context.GetDialogue() == &run.dialogue);
    ASSERT_TRUE(run.context.GetDialogueService() != nullptr);
    EXPECT_EQ(run.bridge.GetRegisteredDialogueTreeCount(), size_t{1});
    ASSERT_TRUE(run.context.GetDialogueService()->StartConversation("rpg_blacksmith"));
    const auto* node = run.dialogue.GetCurrentNode();
    ASSERT_TRUE(node != nullptr);
    EXPECT_EQ(node->speakerName, std::string("Grimjaw the Blacksmith"));
    EXPECT_TRUE(run.dialogue.SelectChoice(0));
    ASSERT_TRUE(run.dialogue.GetCurrentNode() != nullptr);
    EXPECT_TRUE(run.dialogue.GetCurrentNode()->text.find("iron ore") != std::string::npos);
    run.dialogue.EndConversation();
    run.bridge.Shutdown();
    EXPECT_FALSE(run.dialogue.StartConversation("rpg_blacksmith"));
}

TEST(Wave6PublicSdkRpg_ServiceOnlyDialogueCleansUpSymmetrically)
{
    QuestRun run;
    ASSERT_TRUE(run.initialized);
    run.bridge.Shutdown();
    run.context.serviceOnly = true;
    ASSERT_TRUE(run.bridge.Initialize(&run.context, &run.characters));
    ASSERT_TRUE(run.context.GetDialogue() == nullptr);
    EXPECT_TRUE(run.dialogue.StartConversation("rpg_blacksmith"));
    run.dialogue.EndConversation();
    run.bridge.Shutdown();
    EXPECT_FALSE(run.dialogue.StartConversation("rpg_blacksmith"));
}

TEST(Wave6PublicSdkRpg_BlacksmithStrengthChoiceStartsWolfHunt)
{
    QuestRun run;
    ASSERT_TRUE(run.initialized);
    Native::QuestClearEntityState(run.Player());
    ASSERT_TRUE(run.dialogue.StartConversation("rpg_blacksmith"));
    EXPECT_EQ(run.dialogue.GetAvailableChoices().size(), size_t{2});
    run.dialogue.SetVariable("rpg.characterId", std::to_string(run.Player()));
    const auto choices = run.dialogue.GetAvailableChoices();
    ASSERT_EQ(choices.size(), size_t{3});
    EXPECT_EQ(choices[1].nextNodeId, std::string("103"));
    ASSERT_TRUE(run.dialogue.SelectChoice(1));
    EXPECT_EQ(Native::QuestGetState(run.Player(), 1), uint8_t{1});
    run.dialogue.EndConversation();
    ASSERT_TRUE(run.FinishHunt());
    const auto completed = Native::QuestGetCompleted(run.Player());
    EXPECT_EQ(std::count(completed.begin(), completed.end(), 1u), 1);
}

TEST(Wave6PublicSdkRpg_WolfHuntCompletesThroughRealSessionAndRewardsOnce)
{
    QuestRun run;
    ASSERT_TRUE(run.initialized);
    Spark::NativeQuestDefinition quest;
    ASSERT_TRUE(Native::QuestGetDefinition(1, quest));
    ASSERT_EQ(quest.itemRewards.size(), size_t{1});
    EXPECT_EQ(quest.itemRewards[0].first, 1u);
    const int potionsBefore = run.Potions();
    EXPECT_TRUE(run.session.Talk(2).find("offers quest 1") != std::string::npos);
    ASSERT_TRUE(run.FinishHunt());
    EXPECT_EQ(Native::QuestGetState(run.Player(), 1), uint8_t{2});
    EXPECT_EQ(run.Potions(), potionsBefore + 5 + static_cast<int>(quest.itemRewards[0].second));
    const auto snapshot = run.session.SerializeState();
    EXPECT_FALSE(Native::QuestComplete(run.Player(), 1));
    EXPECT_TRUE(run.session.AcceptQuest(1).find("unavailable") != std::string::npos);
    EXPECT_EQ(run.session.SerializeState(), snapshot);
}

TEST(Wave6PublicSdkRpg_CompletedHuntSurvivesRealSaveLoadAndSceneRebuild)
{
    SaveRoot saves;
    ASSERT_TRUE(saves.initialized);
    std::string snapshot;
    int potions = 0;
    {
        QuestRun run(&saves.system);
        ASSERT_TRUE(run.initialized);
        EXPECT_TRUE(run.context.GetSaveService() == nullptr);
        EXPECT_TRUE(run.context.GetSaveSystem() == &saves.system);
        ASSERT_TRUE(run.FinishHunt());
        snapshot = run.session.SerializeState();
        potions = run.Potions();
        run.world.SyncShowcaseScene(run.session.GetCurrentAreaId(), false, &run.npcs);
        ASSERT_TRUE(run.ecs.GetEntityCount() > 0);
        // The module command strips presentation before saving and rebuilds it afterwards.
        run.world.ClearShowcaseScene();
        ASSERT_EQ(run.ecs.GetEntityCount(), size_t{0});
        EXPECT_TRUE(run.engine.SaveGame("wolf_hunt", snapshot).starts_with("Saved RPG world"));
        run.world.SyncShowcaseScene(run.session.GetCurrentAreaId(), false, &run.npcs);
        EXPECT_TRUE(run.world.HasShowcaseScene());
    }
    {
        QuestRun restarted(&saves.system);
        ASSERT_TRUE(restarted.initialized);
        EXPECT_EQ(Native::QuestGetState(restarted.Player(), 1), uint8_t{1});
        std::string restored;
        ASSERT_TRUE(restarted.engine
                        .LoadGame("wolf_hunt", restored, [&](const std::string& candidate)
                                  { return restarted.session.CanRestoreState(candidate); })
                        .starts_with("Loaded RPG world"));
        ASSERT_TRUE(restarted.session.RestoreState(restored));
        EXPECT_EQ(restarted.session.SerializeState(), snapshot);
        EXPECT_EQ(restarted.Potions(), potions);
        EXPECT_EQ(Native::QuestGetState(restarted.Player(), 1), uint8_t{2});
        EXPECT_EQ(restarted.ecs.GetEntityCount(), size_t{0});
        restarted.world.SyncShowcaseScene(restarted.session.GetCurrentAreaId(), false, &restarted.npcs);
        EXPECT_TRUE(restarted.world.HasShowcaseScene());
        size_t mainCameras = 0;
        for (const auto entity : restarted.ecs.GetRegistry().view<Camera>())
            mainCameras += restarted.ecs.GetComponent<Camera>(entity)->isMainCamera ? 1u : 0u;
        EXPECT_EQ(mainCameras, size_t{1});
    }
}

TEST(Wave6PublicSdkRpg_InvalidSessionRestorePreservesLiveState)
{
    QuestRun run;
    ASSERT_TRUE(run.initialized);
    run.npcs.AdjustDisposition(1, 12);
    const auto before = run.session.SerializeState();
    EXPECT_FALSE(run.session.CanRestoreState(""));
    EXPECT_FALSE(run.session.RestoreState("RPGDEMO truncated"));
    EXPECT_EQ(run.session.SerializeState(), before);
    ASSERT_TRUE(run.npcs.GetNPC(1) != nullptr);
    EXPECT_EQ(run.npcs.GetNPC(1)->dispositionValue, 72);
}

TEST(Wave6PublicSdkRpg_ReplacementBridgeKeepsDialogueAfterOutgoingShutdown)
{
    QuestRun run;
    ASSERT_TRUE(run.initialized);
    {
        RPGGameplayBridge replacement;
        ASSERT_TRUE(replacement.Initialize(&run.context, &run.characters));
        run.bridge.Shutdown();
        EXPECT_TRUE(Native::QuestIsPolicyOwnedBy(&replacement));
        EXPECT_TRUE(run.dialogue.StartConversation("rpg_blacksmith"));
        run.dialogue.EndConversation();
    }
    EXPECT_FALSE(run.dialogue.StartConversation("rpg_blacksmith"));
}

TEST(Wave6PublicSdkRpg_CandidateBridgeRestoresPreviousPolicyOwner)
{
    QuestRun run;
    ASSERT_TRUE(run.initialized);
    ASSERT_TRUE(Native::QuestIsPolicyOwnedBy(&run.bridge));
    {
        RPGGameplayBridge candidate;
        ASSERT_TRUE(candidate.Initialize(&run.context, &run.characters));
        EXPECT_TRUE(Native::QuestIsPolicyOwnedBy(&candidate));
        EXPECT_FALSE(Native::QuestIsPolicyOwnedBy(&run.bridge));
    }
    EXPECT_TRUE(Native::QuestIsPolicyOwnedBy(&run.bridge));
    EXPECT_TRUE(run.dialogue.StartConversation("rpg_blacksmith"));
}

#endif // SPARK_TEST_HAS_IMGUI
