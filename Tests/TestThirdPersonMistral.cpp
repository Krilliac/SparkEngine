// Exercise the real ThirdPersonStarter module against a scratch session, with access to the shipped geometry.
#include "TestFramework.h"
#include "Core/EngineContext.h"
#include "Engine/ECS/Components.h"
#include "Input/InputManager.h"
#include "../Templates/ThirdPersonStarter/Source/GameModule.h"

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
    const fs::path project = fs::path(SPARK_TEST_SOURCE_DIR) / "Templates" / "ThirdPersonStarter";

    struct SummitHost
    {
        fs::path previous = fs::current_path(), root;
        World world;
        InputManager input;
        EngineContext context;
        ThirdPersonStarterModule game;

        SummitHost()
        {
            const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
            root = fs::temp_directory_path() / ("spark-mistral-" + std::to_string(stamp));
            ASSERT_TRUE(fs::create_directory(root));
            fs::create_directory(root / "Scenes");
            fs::copy_file(project / "Scenes/Adventure.sparkscene", root / "Scenes/Adventure.sparkscene");
            context.SetWorld(&world);
            context.SetInput(&input);
            fs::current_path(root);
        }
        ~SummitHost()
        {
            game.OnUnload();
            context.SetWorld(nullptr);
            std::error_code ec;
            fs::current_path(previous, ec);
            fs::remove_all(root, ec);
        }
        SummitHost(const SummitHost&) = delete;
        SummitHost& operator=(const SummitHost&) = delete;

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
            throw std::runtime_error("Missing Mistral component on " + std::string(name));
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

        // Probe the central socket under the instrument. The outer rim is taller.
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

TEST(ThirdPersonMistral_KeyboardCompletesBothStopsAndRestarts)
{
    SummitHost host;
    auto& game = host.game;
    ASSERT_TRUE(game.OnLoad(&host.context));
    const auto& state = game.GetState();
    EXPECT_NEAR(state.z, -2.f, .001f);
    host.Key('E');
    EXPECT_FALSE(state.pickupCollected);
    host.Key('W', 4);
    ASSERT_TRUE(game.IsObjectiveInReach());
    EXPECT_NEAR(state.z, 1.164f, .004f);
    EXPECT_NEAR(host.Find<Transform>("Player").rotation.y, 0.f, .001f);
    host.Key('E');
    ASSERT_TRUE(state.pickupCollected);
    EXPECT_FALSE(host.Find<MeshRenderer>("Adventure Pickup").visible);
    host.Key('W', 8);
    ASSERT_TRUE(game.IsObjectiveInReach());
    EXPECT_NEAR(state.z, 9.654f, .004f);
    host.Key('E');
    EXPECT_TRUE(state.goalReached);
    EXPECT_TRUE(host.Find<MeshRenderer>("Goal Beacon").visible);
    host.Key('R');
    EXPECT_NEAR(state.z, -2.f, .001f);
    EXPECT_FALSE(state.goalReached);
    EXPECT_TRUE(host.Find<MeshRenderer>("Adventure Pickup").visible);
}

TEST(ThirdPersonMistral_SweptStepsStopAtRotatingAmberThenAtIris)
{
    SummitHost host;
    auto& game = host.game;
    ASSERT_TRUE(game.OnLoad(&host.context));
    game.Move(0, 1, 10.f);
    ASSERT_TRUE(game.TryCollectPickup());
    game.Move(0, 1, 10.f);
    ASSERT_TRUE(game.TryReachGoal());
    game.ResetAdventure();
    // Approach the yawed scout head-on, three metres along the prop's local forward axis.
    const float angle = 35.f * std::numbers::pi_v<float> / 180.f;
    game.Move(1, 0, (4.8f - 3.f * std::sin(angle)) / 5.f);
    game.Move(0, 1, (8.f - 3.f * std::cos(angle)) / 5.f);
    game.Orbit(35.f, 0, 0);
    game.Move(0, 1, 1.6f);
    EXPECT_NEAR(game.GetState().x, 4.8f - .91525f * std::sin(angle), .003f);
    EXPECT_NEAR(game.GetState().z, 6.f - .91525f * std::cos(angle), .003f);
    EXPECT_FALSE(game.TryCollectPickup());
}

TEST(ThirdPersonMistral_OrbitClearsFloorAndRetractsAtObstructions)
{
    SummitHost host;
    auto& game = host.game;
    ASSERT_TRUE(game.OnLoad(&host.context));
    const auto& camera = host.Find<Transform>("Main Camera");
    EXPECT_NEAR(camera.position.y, 4.44f, .001f);
    EXPECT_NEAR(camera.position.z, -8.4f, .001f);
    EXPECT_NEAR(camera.rotation.x, 18.890305f, .001f);
    game.Orbit(0, -100, 99);
    game.OnUpdate(.1f);
    EXPECT_NEAR(game.GetState().orbitPitchDegrees, -10.f, .001f);
    EXPECT_NEAR(game.GetState().orbitDistance, 14.f, .001f);
    EXPECT_GT(camera.position.y, .649f);
    host.Key('C');
    game.Move(0, 1, 2.f);
    game.Orbit(180, 0, 0);
    game.OnUpdate(.1f);
    EXPECT_GT(camera.rotation.x, 70.f);
    EXPECT_GT(camera.position.z, game.GetState().z);
    EXPECT_LT(camera.position.z, 2.2f);
    ASSERT_TRUE(game.TryCollectPickup());
    game.OnUpdate(.1f);
    EXPECT_GT(camera.position.z, 2.2f);
    host.Key('C');
    EXPECT_TRUE(game.GetState().pickupCollected);
    EXPECT_NEAR(camera.rotation.x, 18.890305f, .001f);
    EXPECT_NEAR(camera.position.z, game.GetState().z - 6.4f, .001f);
}

TEST(ThirdPersonMistral_GroundContactsAndTourRestoration)
{
    SummitHost host;
    auto& game = host.game;
    const auto& zones = ThirdPersonStarterModule::GetShowcase().zones;
    for (const auto& zone : zones)
    {
        for (const auto& prop : zone.props)
        {
            const fs::path asset(prop.mesh);
            ASSERT_TRUE(prop.mesh.starts_with("Assets/Models/Mistral/"));
            fs::create_directories((host.root / asset).parent_path());
            fs::copy_file(project / asset, host.root / asset, fs::copy_options::skip_existing);
            auto palette = asset;
            palette.replace_extension(".mtl");
            fs::copy_file(project / palette, host.root / palette, fs::copy_options::skip_existing);
        }
    }
    ASSERT_TRUE(game.OnLoad(&host.context));
    for (const char* name :
         {"Player", "Trail Guide", "Ridge Scout", "West Wayfinder", "East Wayfinder", "Summit Wayfinder"})
    {
        const auto& mesh = host.Find<MeshRenderer>(name);
        const auto& pose = host.Find<Transform>(name);
        EXPECT_TRUE(mesh.meshPath.starts_with("Assets/Models/Mistral/"));
        EXPECT_NEAR(host.Height(mesh.meshPath) * pose.scale.y + pose.position.y, 0.f, .001f);
    }
    const auto& plinth = zones[2].props[0];
    const auto& instrument = zones[2].props[1];
    EXPECT_NEAR(host.Height(fs::path(plinth.mesh), true) * plinth.pose.scaleY + plinth.pose.posY,
                host.Height(fs::path(instrument.mesh)) * instrument.pose.scaleY + instrument.pose.posY, .001f);
    const auto& crystal = host.Find<Transform>("Adventure Pickup");
    EXPECT_GT(host.Height(host.Find<MeshRenderer>("Adventure Pickup").meshPath) * crystal.scale.y + crystal.position.y -
                  .10f,
              .9f);
    game.Move(0, 1, .6f);
    ASSERT_TRUE(game.TryCollectPickup());
    game.OnUpdate(.01f);
    const auto lens = host.Find<Transform>("Main Camera").position;
    for (std::size_t i = 0; i < zones.size(); ++i)
    {
        ASSERT_TRUE(game.SelectShowcaseView(i + 1));
        for (const auto& prop : zones[i].props)
        {
            EXPECT_TRUE(host.Find<MeshRenderer>(prop.name).meshPath == prop.mesh);
        }
        game.OnRender();
        EXPECT_NEAR(host.Find<Transform>("Main Camera").position.z, lens.z, .001f);
        EXPECT_TRUE(host.Find<MeshRenderer>("Player").visible);
        EXPECT_FALSE(host.Find<MeshRenderer>("Adventure Pickup").visible);
        EXPECT_EQ(host.world.GetEntityCount(), std::size_t{18});
    }
    ASSERT_TRUE(game.SelectShowcaseView(0));
    EXPECT_EQ(host.world.GetEntityCount(), std::size_t{16});
}
