// Exercise the real RPGStarter module against a scratch session, with access to the shipped geometry.
#include "TestFramework.h"
#include "Core/EngineContext.h"
#include "Engine/ECS/Components.h"
#include "Input/InputManager.h"
#include "../Templates/RPGStarter/Source/GameModule.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <locale>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>

namespace
{
    namespace fs = std::filesystem;
    const fs::path project = fs::path(SPARK_TEST_SOURCE_DIR) / "Templates" / "RPGStarter";

    struct VillageHost
    {
        fs::path previous = fs::current_path(), root;
        World world;
        InputManager input;
        EngineContext context;
        RPGStarterModule game;

        VillageHost()
        {
            const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
            root = fs::temp_directory_path() / ("spark-ciderwake-" + std::to_string(stamp));
            ASSERT_TRUE(fs::create_directory(root));
            fs::create_directory(root / "Scenes");
            fs::copy_file(project / "Scenes/Village.sparkscene", root / "Scenes/Village.sparkscene");
            context.SetWorld(&world);
            context.SetInput(&input);
            fs::current_path(root);
        }
        ~VillageHost()
        {
            game.OnUnload();
            context.SetWorld(nullptr);
            std::error_code ec;
            fs::current_path(previous, ec);
            fs::remove_all(root, ec);
        }
        VillageHost(const VillageHost&) = delete;
        VillageHost& operator=(const VillageHost&) = delete;

        template <class T> T& Find(std::string_view name)
        {
            for (const auto id : world.GetEntitiesWith<NameComponent>())
            {
                if (world.GetComponent<NameComponent>(id)->name == name)
                {
                    T* value = world.GetComponent<T>(id);
                    ASSERT_TRUE(value);
                    return *value;
                }
            }
            throw std::runtime_error("Missing Ciderwake component on " + std::string(name));
        }

        void Key(int key, int frames = 1)
        {
            input.HandleMessage(WM_KEYDOWN, key, 0);
            for (int i = 0; i < frames; ++i)
            {
                input.Update();
                game.OnUpdate(.25f);
            }
            input.HandleMessage(WM_KEYUP, key, 0);
            input.Update();
            game.OnUpdate(.01f);
        }

        // Restrict the altar to the area directly below the offering. The candles are taller.
        float Height(const fs::path& path, bool centreTop = false)
        {
            std::ifstream file(project / path);
            ASSERT_TRUE(file.good());
            float result = centreTop ? std::numeric_limits<float>::lowest() : std::numeric_limits<float>::max();
            std::string line;
            int measured = 0;
            while (std::getline(file, line))
            {
                if (!line.starts_with("v "))
                {
                    continue;
                }
                std::istringstream fields(line.substr(2));
                fields.imbue(std::locale::classic());
                float x = 0, y = 0, z = 0;
                ASSERT_TRUE(fields >> x >> y >> z);
                if (centreTop && std::hypot(x, z) > .4f)
                {
                    continue;
                }
                ++measured;
                result = centreTop ? std::max(result, y) : std::min(result, y);
            }
            ASSERT_TRUE(measured > 0);
            return result;
        }
    };
} // namespace

TEST(RpgCiderwake_QuestByKeyboardFromAuthoredSpawn)
{
    VillageHost host;
    auto& game = host.game;
    ASSERT_TRUE(game.OnLoad(&host.context));
    host.Key('E');
    EXPECT_FALSE(game.GetState().dialogueOpen);
    host.Key('D');
    host.Key('E');
    ASSERT_TRUE(game.GetState().dialogueOpen);
    EXPECT_TRUE(game.GetState().questStage == RPGStarterQuestStage::FindRelic);
    host.Key('E');
    host.Key('A', 2);
    host.Key('E');
    ASSERT_TRUE(game.GetState().questStage == RPGStarterQuestStage::DefeatWarden);
    EXPECT_FALSE(host.Find<MeshRenderer>("Lost Relic").visible);
    host.Key('D', 5);
    host.Key('W', 2);
    EXPECT_LT(game.GetState().health, 100.f);
    for (int i = 0; i < 3; ++i)
    {
        host.Key(Spark::TemplateKey::Space);
    }
    ASSERT_TRUE(game.GetState().enemyDefeated);
    EXPECT_FALSE(host.Find<MeshRenderer>("Training Warden").visible);
    host.Key('A');
    host.Key('E');
    ASSERT_TRUE(game.IsRewardClaimed());
    EXPECT_EQ(game.GetState().gold, 50u);
    EXPECT_EQ(game.GetState().experience, 100u);
}

TEST(RpgCiderwake_LongStepStopsAtWellAndCameraClearsElder)
{
    VillageHost host;
    auto& game = host.game;
    ASSERT_TRUE(game.OnLoad(&host.context));
    game.Move(-1.f, 0.f, .55f);
    game.Move(0.f, 1.f, 7.f);
    EXPECT_LT(game.GetState().z, 1.f);
    game.NewGame();
    game.TalkToElder();
    game.CloseDialogue();
    ASSERT_TRUE(game.PickUpRelic());
    game.Move(-1.f, 0.f, .55f);
    game.Move(0.f, 1.f, 7.f);
    EXPECT_GT(game.GetState().z, 4.f);
    EXPECT_LT(game.GetState().z, 4.81f);
    EXPECT_NEAR(game.GetHeroYawDegrees(), 0.f, .001f);
    game.NewGame();
    game.Move(0.f, 1.f, .775f);
    game.Move(1.f, 0.f, .6f);
    game.OnUpdate(.1f);
    const auto& camera = host.Find<Transform>("Main Camera");
    EXPECT_NEAR(game.GetState().x, 2.4f, .001f);
    EXPECT_NEAR(game.GetState().z, 3.1f, .001f);
    EXPECT_GT(camera.rotation.x, 40.f);
    EXPECT_GT(camera.position.z, 0.f);
    const float atElder = (game.GetState().z - 1.5f) / (game.GetState().z - camera.position.z);
    EXPECT_GT(atElder * camera.position.y, 2.f);
    host.Key('R');
    EXPECT_NEAR(camera.position.z, -9.f, .001f);
    EXPECT_NEAR(camera.rotation.x, 18.f, .001f);
}

TEST(RpgCiderwake_SavesInsideNewSceneryRecoverAtSpawn)
{
    VillageHost host;
    fs::create_directory(host.root / "Saves");
    {
        std::ofstream slot(host.root / "Saves/rpg_slot0.spark_save", std::ios::binary);
        ASSERT_TRUE(slot.good());
        slot << "version=1\nx=-7.7\nz=4.58\nhealth=85\nenemyHealth=60\ngold=15\nexperience=40\n"
                "questStage=1\ndialogueOpen=0\nenemyDefeated=0\nrewardClaimed=0\n"
                "heroYaw=15\nwardenYaw=45\nenemyAttackCooldown=0\n";
    }
    ASSERT_TRUE(host.game.OnLoad(&host.context));
    ASSERT_TRUE(host.game.LoadFromSlot());
    const auto& state = host.game.GetState();
    EXPECT_NEAR(state.x, 0.f, .001f);
    EXPECT_NEAR(state.z, 0.f, .001f);
    EXPECT_EQ(state.gold, 15u);
    EXPECT_NEAR(state.health, 85.f, .001f);
    EXPECT_TRUE(state.questStage == RPGStarterQuestStage::FindRelic);
    host.Key('D');
    EXPECT_GT(state.x, .9f);
}

TEST(RpgCiderwake_ActorContactAndTourRestoration)
{
    VillageHost host;
    auto& game = host.game;
    const auto& zones = RPGStarterModule::GetShowcase().zones;
    for (const auto& zone : zones)
    {
        for (const auto& prop : zone.props)
        {
            const fs::path asset(prop.mesh);
            ASSERT_TRUE(prop.mesh.starts_with("Assets/Models/Ciderwake/"));
            fs::create_directories((host.root / asset).parent_path());
            fs::copy_file(project / asset, host.root / asset);
            auto palette = asset;
            palette.replace_extension(".mtl");
            fs::copy_file(project / palette, host.root / palette);
        }
    }
    ASSERT_TRUE(game.OnLoad(&host.context));
    for (const char* name :
         {"Hero", "Village Elder", "Lost Relic", "Training Warden", "Village Merchant", "Gate Sentinel"})
    {
        const auto& mesh = host.Find<MeshRenderer>(name);
        const auto& pose = host.Find<Transform>(name);
        EXPECT_TRUE(mesh.meshPath.starts_with("Assets/Models/Ciderwake/"));
        EXPECT_NEAR(host.Height(mesh.meshPath) * pose.scale.y + pose.position.y, 0.f, .001f);
    }
    const auto& plinth = zones[1].props[0];
    const auto& relic = zones[1].props[1];
    EXPECT_NEAR(host.Height(fs::path(plinth.mesh), true) * plinth.pose.scaleY + plinth.pose.posY,
                host.Height(fs::path(relic.mesh)) * relic.pose.scaleY + relic.pose.posY, .001f);
    game.TalkToElder();
    game.CloseDialogue();
    ASSERT_TRUE(game.PickUpRelic());
    game.OnUpdate(.01f);
    for (std::size_t i = 0; i < zones.size(); ++i)
    {
        ASSERT_TRUE(game.SelectShowcaseView(i + 1));
        for (const auto& prop : zones[i].props)
        {
            EXPECT_TRUE(host.Find<MeshRenderer>(prop.name).meshPath == prop.mesh);
        }
        game.OnRender();
        EXPECT_NEAR(host.Find<Transform>("Main Camera").position.z, -9.f, .001f);
        EXPECT_TRUE(host.Find<MeshRenderer>("Hero").visible);
        EXPECT_FALSE(host.Find<MeshRenderer>("Lost Relic").visible);
        EXPECT_EQ(host.world.GetEntityCount(), std::size_t{16});
    }
    ASSERT_TRUE(game.SelectShowcaseView(0));
    EXPECT_EQ(host.world.GetEntityCount(), std::size_t{14});
}

TEST(RpgCiderwake_OriginalVillageLoadsFromStartupWithoutBorrowingNewFootprints)
{
    VillageHost host;
    // Leave the current fallback scene present. Reading the legacy transforms below proves
    // startup succeeded rather than silently falling back to the new village.
    const fs::path previous =
        fs::path(SPARK_TEST_SOURCE_DIR) / "Tests/Fixtures/RPGStarter/VillageBeforeCiderwake.sparkscene";
    fs::copy_file(previous, host.root / "Startup.sparkscene");
    auto& game = host.game;
    ASSERT_TRUE(game.OnLoad(&host.context));
    const auto check = [&](const char* name, float x, float z, float yaw, float scale)
    {
        const auto& pose = host.Find<Transform>(name);
        EXPECT_NEAR(pose.position.x, x, .001f);
        EXPECT_NEAR(pose.position.z, z, .001f);
        EXPECT_NEAR(pose.rotation.y, yaw, .001f);
        EXPECT_NEAR(pose.scale.x, scale, .001f);
    };
    check("Village House A", -7.2f, 4.5f, 18.f, 4.6f);
    check("Village House B", 7.2f, 4.f, -22.f, 4.4f);
    check("Village Inn", -1.4f, 10.f, 5.f, 3.8f);
    EXPECT_NEAR(game.GetState().x, 0.f, .001f);
    EXPECT_NEAR(game.GetState().z, 0.f, .001f);
    game.Move(0.f, 1.f, 2.f);
    EXPECT_NEAR(game.GetState().z, 8.f, .001f);
    game.NewGame();
    host.Key('D');
    host.Key('E');
    EXPECT_TRUE(game.GetState().dialogueOpen);
}

TEST(RpgCiderwake_EachAssemblyBlocksItsOwnSideOfTheSquare)
{
    VillageHost host;
    auto& game = host.game;
    ASSERT_TRUE(game.OnLoad(&host.context));
    const auto check = [&](const char* owner, const char* asset)
    { EXPECT_TRUE(host.Find<MeshRenderer>(owner).meshPath == asset); };
    check("Ciderwake Orchard", "Assets/Models/Ciderwake/orchard.obj");
    check("Ciderwake Bakery", "Assets/Models/Ciderwake/bakery.obj");
    check("Ciderwake Inn", "Assets/Models/Ciderwake/inn.obj");
    game.Move(-1.f, 0.f, 7.f);
    EXPECT_NEAR(game.GetState().x, -3.70f, .02f);
    game.NewGame();
    game.Move(1.f, 0.f, 7.f);
    EXPECT_NEAR(game.GetState().x, 4.775f, .02f);
    game.NewGame();
    game.Move(0.f, 1.f, 7.f);
    EXPECT_NEAR(game.GetState().z, 6.608f, .02f);
}
