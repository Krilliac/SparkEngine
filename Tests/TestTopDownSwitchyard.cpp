// Exercise the real TopDownStarter module against a scratch session, with access to the shipped geometry.
#include "TestFramework.h"
#include "Core/EngineContext.h"
#include "Engine/ECS/Components.h"
#include "Input/InputManager.h"
#include "../Templates/TopDownStarter/Source/GameModule.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <locale>
#include <numbers>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>

namespace
{
    namespace fs = std::filesystem;
    const fs::path project = fs::path(SPARK_TEST_SOURCE_DIR) / "Templates" / "TopDownStarter";

    struct CourtHost
    {
        fs::path previous = fs::current_path(), root;
        World world;
        InputManager input;
        EngineContext context;
        TopDownStarterModule game;

        CourtHost()
        {
            const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
            root = fs::temp_directory_path() / ("spark-switchyard-" + std::to_string(stamp));
            ASSERT_TRUE(fs::create_directory(root));
            fs::create_directory(root / "Scenes");
            fs::copy_file(project / "Scenes/Skirmish.sparkscene", root / "Scenes/Skirmish.sparkscene");
            context.SetWorld(&world);
            context.SetInput(&input);
            fs::current_path(root);
        }
        ~CourtHost()
        {
            game.OnUnload();
            context.SetWorld(nullptr);
            std::error_code ec;
            fs::current_path(previous, ec);
            fs::remove_all(root, ec);
        }
        CourtHost(const CourtHost&) = delete;
        CourtHost& operator=(const CourtHost&) = delete;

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
            throw std::runtime_error("Missing Switchyard component on " + std::string(name));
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

        void StageModel(const fs::path& path)
        {
            fs::create_directories((root / path).parent_path());
            fs::copy_file(project / path, root / path, fs::copy_options::skip_existing);
            auto mtl = path;
            mtl.replace_extension(".mtl");
            fs::copy_file(project / mtl, root / mtl, fs::copy_options::skip_existing);
        }
    };
} // namespace

TEST(TopDownSwitchyard_EnergyCombatAndReplayByKeyboard)
{
    CourtHost host;
    auto& game = host.game;
    ASSERT_TRUE(game.OnLoad(&host.context));
    const auto& state = game.GetState();
    host.Key('F');
    EXPECT_FALSE(state.pickupCollected);
    host.Key('W', 2);
    EXPECT_NEAR(state.playerZ, -1.f, .001f);
    host.Key('F');
    ASSERT_TRUE(state.pickupCollected);
    EXPECT_FALSE(host.Find<MeshRenderer>("Energy Pickup").visible);
    EXPECT_EQ(game.GetScore(), 25u);
    host.Key('W');
    for (int i = 0; i < 40 && !game.CanHitEnemy(); ++i)
    {
        game.OnUpdate(.1f);
    }
    ASSERT_TRUE(game.CanHitEnemy());
    host.Key(Spark::TemplateKey::Space);
    EXPECT_NEAR(state.enemyHealth, 45.f, .001f);
    host.Key(Spark::TemplateKey::Space);
    host.Key(Spark::TemplateKey::Space);
    EXPECT_TRUE(state.won);
    EXPECT_FALSE(host.Find<MeshRenderer>("Enemy").visible);
    EXPECT_EQ(game.GetScore(), 125u);
    EXPECT_EQ(game.GetShotsHit(), 3u);
    host.Key('R');
    EXPECT_FALSE(state.won);
    EXPECT_TRUE(host.Find<MeshRenderer>("Energy Pickup").visible);
    EXPECT_TRUE(host.Find<MeshRenderer>("Enemy").visible);
    EXPECT_EQ(game.GetScore(), 0u);
    EXPECT_NEAR(state.playerZ, -4.f, .001f);
}

TEST(TopDownSwitchyard_DashAndLongStepsCannotTunnelThroughCover)
{
    CourtHost host;
    auto& game = host.game;
    ASSERT_TRUE(game.OnLoad(&host.context));
    const auto& state = game.GetState();
    game.Move(0, 1, .42f);
    game.Move(1, 0, .45f);
    ASSERT_TRUE(game.TryDash());
    EXPECT_GT(state.playerX, 3.0f);
    EXPECT_LT(state.playerX, 3.03f);
    EXPECT_GT(game.GetDashCooldown(), 0.f);
    game.Restart();
    game.Move(0, 1, .42f);
    game.Move(1, 0, 8.f);
    EXPECT_LT(state.playerX, 3.03f);
    EXPECT_FALSE(game.TryDash());
    EXPECT_TRUE(game.CanDash());
    game.Restart();
    game.Move(0, 1, 10.f);
    EXPECT_NEAR(state.playerZ, -.942f, .005f);
    ASSERT_TRUE(game.TryCollectPickup());
    game.Move(0, 1, 10.f);
    EXPECT_NEAR(state.playerZ, 4.523f, .005f);
}

TEST(TopDownSwitchyard_HunterGoesAroundWestBaffleAndStopsAtMeleeRange)
{
    CourtHost host;
    auto& game = host.game;
    ASSERT_TRUE(game.OnLoad(&host.context));
    const auto& state = game.GetState();
    game.Move(-1, 0, 1.22f);
    game.Move(0, 1, .8f);
    ASSERT_TRUE(state.playerX < -7.f && state.playerZ > .7f);
    bool detour = false;
    for (int i = 0; i < 160 && state.playerHealth > 99.f; ++i)
    {
        game.OnUpdate(.125f);
        if (std::abs(state.enemyX + 4.5f) < 1.45f)
        {
            EXPECT_GT(std::abs(state.enemyZ - .8f), 3.14f);
            detour = true;
        }
    }
    EXPECT_TRUE(detour);
    EXPECT_NEAR(state.playerHealth, 88.f, .001f);
    const float range = std::hypot(state.playerX - state.enemyX, state.playerZ - state.enemyZ);
    EXPECT_GT(range, 1.11f);
    EXPECT_LT(range, 1.2f);
    EXPECT_TRUE(game.CanHitEnemy());
    game.OnUpdate(.25f);
    EXPECT_NEAR(state.playerHealth, 88.f, .001f);
}

TEST(TopDownSwitchyard_OriginalStartupRetainsFreeMovementCameraAndModels)
{
    CourtHost host;
    const auto fixture =
        fs::path(SPARK_TEST_SOURCE_DIR) / "Tests/Fixtures/TopDownStarter/SkirmishBeforeSwitchyard.sparkscene";
    fs::copy_file(fixture, host.root / "Startup.sparkscene");
    for (auto file : {"skirmish_wall.obj", "hunter_drone.obj", "energy_cell.obj", "tactician.obj"})
    {
        host.StageModel(fs::path("Assets/Models") / file);
    }
    auto& game = host.game;
    ASSERT_TRUE(game.OnLoad(&host.context));
    const auto& state = game.GetState();
    EXPECT_TRUE(host.Find<MeshRenderer>("Tactician Left Wing").meshPath == "Assets/Models/tactician.obj");
    EXPECT_NEAR(state.cameraZ, -12.f, .001f);
    ASSERT_TRUE(game.TryDash());
    EXPECT_NEAR(state.playerZ, -6.f, .001f);
    game.Move(0, 1, 10.f);
    EXPECT_NEAR(state.playerZ, 9.f, .001f);
    EXPECT_NEAR(state.cameraZ, 1.f, .001f);
    ASSERT_TRUE(game.SelectShowcaseView(1));
    EXPECT_TRUE(host.Find<MeshRenderer>("Supply Cache Cell").meshPath == "Assets/Models/energy_cell.obj");
    ASSERT_TRUE(game.SelectShowcaseView(0));
}

TEST(TopDownSwitchyard_ZoomAndTourRestoreTheCurrentRound)
{
    CourtHost host;
    const auto& stage = TopDownStarterModule::GetShowcase();
    for (const auto& zone : stage.zones)
    {
        for (const auto& prop : zone.props)
        {
            host.StageModel(fs::path(prop.mesh));
        }
    }
    auto& game = host.game;
    ASSERT_TRUE(game.OnLoad(&host.context));
    const auto& state = game.GetState();
    game.Move(0, 1, .5f);
    ASSERT_TRUE(game.TryCollectPickup());
    game.PanCamera(99.f, -99.f);
    game.ZoomCamera(-100);
    game.OnUpdate(.02f);
    EXPECT_NEAR(state.cameraHeight, 8.f, .001f);
    EXPECT_NEAR(state.cameraX - state.playerX, 2.f, .001f);
    EXPECT_NEAR(state.cameraZ - state.playerZ, -2.f - 5.85f * 8.f / 18.675f, .001f);
    const float drone = state.enemyZ;
    for (std::size_t i = 0; i < stage.zones.size(); ++i)
    {
        ASSERT_TRUE(game.SelectShowcaseView(i + 1));
        game.OnUpdate(.25f);
        game.OnRender();
        for (const auto& prop : stage.zones[i].props)
        {
            EXPECT_TRUE(host.Find<MeshRenderer>(prop.name).meshPath == prop.mesh);
        }
        EXPECT_NEAR(host.Find<Transform>("Main Camera").position.z, state.cameraZ, .001f);
        EXPECT_NEAR(state.enemyZ, drone, .001f);
        EXPECT_TRUE(host.Find<MeshRenderer>("Player").visible);
        EXPECT_TRUE(host.Find<MeshRenderer>("Enemy").visible);
        EXPECT_FALSE(host.Find<MeshRenderer>("Energy Pickup").visible);
        EXPECT_EQ(host.world.GetEntityCount(), std::size_t{27});
    }
    ASSERT_TRUE(game.SelectShowcaseView(0));
    EXPECT_EQ(host.world.GetEntityCount(), std::size_t{25});
}

TEST(TopDownSwitchyard_CoverMeshMatchesItsAuthoredFootprint)
{
    CourtHost host;
    ASSERT_TRUE(host.game.OnLoad(&host.context));
    const auto& wall = host.Find<MeshRenderer>("Switchyard East Baffle");
    ASSERT_TRUE(wall.meshPath == "Assets/Models/Switchyard/baffle.obj");
    std::ifstream file(project / wall.meshPath);
    ASSERT_TRUE(file.good());
    float extentX = 0, extentZ = 0, base = std::numeric_limits<float>::max();
    std::string line;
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
        extentX = std::max(extentX, std::abs(x));
        extentZ = std::max(extentZ, std::abs(z));
        base = std::min(base, y);
    }
    EXPECT_NEAR(base, 0.f, .0001f);
    EXPECT_NEAR(extentX, .5f, .0001f);
    EXPECT_NEAR(extentZ, .5f, .0001f);
}

TEST(TopDownSwitchyard_UncollectedCellBlocksAnInRangeShot)
{
    CourtHost host;
    // Place the hunter directly across the battery before binding, leaving both actors outside the rim.
    const auto path = host.root / "Scenes/Skirmish.sparkscene";
    std::ostringstream scene;
    {
        std::ifstream file(path);
        ASSERT_TRUE(file.good());
        scene << file.rdbuf();
    }
    auto text = scene.str();
    constexpr std::string_view stock = "2.500000,0.000000,3.800000";
    const auto at = text.find(stock);
    ASSERT_TRUE(at != std::string::npos);
    ASSERT_TRUE(text.find(stock, at + stock.size()) == std::string::npos);
    text.replace(at, stock.size(), "0.000000,0.000000,1.200000");
    {
        std::ofstream file(path);
        file << text;
        file.close();
        ASSERT_TRUE(file.good());
    }
    auto& game = host.game;
    ASSERT_TRUE(game.OnLoad(&host.context));
    game.Move(0, 1, .5f);
    const auto& state = game.GetState();
    ASSERT_TRUE(std::hypot(state.playerX - state.enemyX, state.playerZ - state.enemyZ) < 2.5f);
    EXPECT_NEAR(state.enemyZ, 1.2f, .001f);
    EXPECT_NEAR(state.playerZ, -1.f, .001f);
    EXPECT_FALSE(game.CanHitEnemy());
    EXPECT_FALSE(game.AttackEnemy());
    EXPECT_NEAR(state.enemyHealth, 75.f, .001f);
    EXPECT_EQ(game.GetShotsFired(), 1u);
    EXPECT_EQ(game.GetShotsHit(), 0u);
    ASSERT_TRUE(game.TryCollectPickup());
    ASSERT_TRUE(game.CanHitEnemy());
    EXPECT_TRUE(game.AttackEnemy());
    EXPECT_NEAR(state.enemyHealth, 45.f, .001f);
    EXPECT_EQ(game.GetShotsFired(), 2u);
    EXPECT_NEAR(game.GetAccuracyPercent(), 50.f, .001f);
}

TEST(TopDownSwitchyard_TerminalRoundFreezesShotsAndUnclaimedPickup)
{
    CourtHost host;
    auto& game = host.game;
    ASSERT_TRUE(game.OnLoad(&host.context));
    const auto& state = game.GetState();
    for (bool victory : {true, false})
    {
        game.Restart();
        game.Move(0, 1, .5f);
        EXPECT_NEAR(state.playerZ, -1.f, .001f);
        for (int i = 0; i < 240 && !state.playerDefeated && !(victory && game.CanHitEnemy()); ++i)
        {
            game.OnUpdate(.125f);
        }
        if (victory)
        {
            ASSERT_TRUE(game.CanHitEnemy());
            for (int hit = 0; hit < 4; ++hit)
            {
                ASSERT_TRUE(game.AttackEnemy());
            }
        }
        ASSERT_TRUE(state.won == victory && state.playerDefeated == !victory);
        EXPECT_EQ(game.GetScore(), victory ? 100u : 0u);
        EXPECT_EQ(game.GetShotsFired(), victory ? 4u : 0u);
        const float health = state.playerHealth;
        EXPECT_FALSE(game.TryCollectPickup());
        EXPECT_FALSE(game.AttackEnemy());
        host.Key('F');
        host.Key(Spark::TemplateKey::Space);
        EXPECT_FALSE(state.pickupCollected);
        EXPECT_NEAR(state.playerHealth, health, .001f);
        EXPECT_EQ(game.GetScore(), victory ? 100u : 0u);
        EXPECT_EQ(game.GetShotsFired(), victory ? 4u : 0u);
        EXPECT_EQ(game.GetShotsHit(), victory ? 4u : 0u);
    }
}
