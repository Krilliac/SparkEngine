// Exercise the graphical template session without submitting GPU commands.
#include "TestFramework.h"
#include "Audio/AudioEngine.h"
#include "Core/EngineContext.h"
#include "Engine/ECS/Components.h"
#include "Graphics/GraphicsEngine.h"
#include "../Templates/ThirdPersonStarter/Source/GameModule.h"

#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <string_view>

namespace
{
    namespace fs = std::filesystem;

    class FlightContext final : public EngineContext
    {
      public:
        bool headless = false;
        bool IsHeadless() const override { return headless; }
    };

    struct FlightHost
    {
        const fs::path project = fs::path(SPARK_TEST_SOURCE_DIR) / "Templates/ThirdPersonStarter";
        const fs::path previous = fs::current_path();
        fs::path temporary;
        World world;
        GraphicsEngine graphics;
        FlightContext context;
        ThirdPersonStarterModule game;

        FlightHost()
        {
            context.SetWorld(&world);
            context.SetGraphics(&graphics);
            fs::current_path(project);
        }

        ~FlightHost()
        {
            game.OnUnload();
            context.SetGraphics(nullptr);
            context.SetWorld(nullptr);
            std::error_code ec;
            fs::current_path(previous, ec);
            if (!temporary.empty())
            {
                fs::remove_all(temporary, ec);
            }
        }
        FlightHost(const FlightHost&) = delete;
        FlightHost& operator=(const FlightHost&) = delete;

        void StageFallback(bool legacy)
        {
            const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
            const fs::path candidate = fs::temp_directory_path() / ("spark-wind-" + std::to_string(stamp));
            ASSERT_TRUE(fs::create_directory(candidate));
            temporary = candidate;
            fs::create_directory(temporary / "Scenes");
            const fs::path kit = "Assets/Models/Mistral/Flight";
            fs::create_directories(temporary / kit);
            for (const auto& file : fs::directory_iterator(project / kit))
            {
                if (legacy || file.path().filename() != "shin.mtl")
                {
                    fs::copy_file(file.path(), temporary / kit / file.path().filename());
                }
            }
            std::ifstream input(project / "Scenes/Adventure.sparkscene");
            ASSERT_TRUE(input.good());
            std::string data{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
            const std::string tag = "Mistral Wind Rose";
            const auto start = data.find(tag);
            ASSERT_TRUE(start != std::string::npos);
            if (legacy)
            {
                data.replace(start, tag.size(), "Trail Light");
            }
            std::ofstream output(temporary / "Scenes/Adventure.sparkscene");
            output << data;
            output.close();
            ASSERT_TRUE(output.good());
            fs::current_path(temporary);
        }

        template <class T> T* Lookup(std::string_view label)
        {
            for (auto entity : world.GetEntitiesWith<NameComponent>())
            {
                if (world.GetComponent<NameComponent>(entity)->name == label)
                {
                    return world.GetComponent<T>(entity);
                }
            }
            return nullptr;
        }

        template <class T> T& Part(std::string_view label)
        {
            auto* value = Lookup<T>(label);
            if (!value)
            {
                throw std::runtime_error("Missing flight component on " + std::string(label));
            }
            return *value;
        }
    };
} // namespace

TEST(Wave19Mistral_StridePlantsBootAndStopsAtSolidAmber)
{
    FlightHost host;
    auto& game = host.game;
    ASSERT_TRUE(game.OnLoad(&host.context));
    EXPECT_FALSE(host.Part<MeshRenderer>("Player").visible);
    EXPECT_TRUE(host.Part<MeshRenderer>("Iona Coat").visible);
    const float initialSloop = host.Part<Transform>("Kestrel Wind Sloop").position.x;

    game.Move(0, 1, .05f);
    game.OnUpdate(.10f);
    const auto planted = host.Part<Transform>("Iona Left Boot").position;
    EXPECT_NEAR(planted.y, .15f, .001f);
    EXPECT_GT(host.Part<Transform>("Iona Right Boot").position.y, .24f);
    game.Move(0, 1, .035f);
    game.OnUpdate(.035f);
    EXPECT_NEAR(host.Part<Transform>("Iona Left Boot").position.z, planted.z, .001f);
    EXPECT_GT(std::abs(initialSloop - host.Part<Transform>("Kestrel Wind Sloop").position.x), .01f);

    game.Move(0, 1, 2.f);
    game.OnUpdate(.12f);
    ASSERT_TRUE(game.IsObjectiveInReach());
    const float stop = game.GetState().z;
    for (int i = 0; i < 3; ++i)
    {
        game.Move(0, 1, .15f);
        game.OnUpdate(.15f);
    }
    EXPECT_NEAR(game.GetState().z, stop, .001f);
    EXPECT_NEAR(host.Part<Transform>("Iona Left Boot").position.z, stop - .064f, .001f);
    EXPECT_NEAR(host.Part<Transform>("Iona Right Boot").position.z, stop + .064f, .001f);
    EXPECT_NEAR(host.Part<Transform>("Iona Right Boot").position.y, .15f, .001f);

    // The compass must fly to the portal even if the player stays behind.
    ASSERT_TRUE(game.TryCollectPickup());
    for (int i = 0; i < 5; ++i)
    {
        game.OnUpdate(.25f);
    }
    const float iris = host.Part<Transform>("Goal Beacon").position.z;
    for (const auto* name : {"Mistral North", "Mistral NW"})
    {
        EXPECT_LT(std::abs(host.Part<Transform>(name).position.z - iris), 1.f);
    }
}

TEST(Wave19Mistral_JumpBearingAndGroundContactTrackActualPlayer)
{
    ::AudioEngine audio;
    Spark::Detail::InitializeHeadlessAudioPoolForTesting(audio, 8);
    FlightHost host;
    host.context.SetAudio(&audio);
    auto& game = host.game;
    ASSERT_TRUE(game.OnLoad(&host.context));
    EXPECT_EQ(audio.GetActiveSourceCount(), std::size_t{0});
    game.SetSprintInput(true);
    game.Move(1, 0, .125f);
    game.OnUpdate(.125f);
    const auto& state = game.GetState();
    EXPECT_TRUE(state.sprinting);
    EXPECT_NEAR(state.x, 1.f, .001f);
    EXPECT_NEAR(host.Part<Transform>("Iona Coat").rotation.y, 90.f, .001f);
    EXPECT_NEAR(host.Part<Transform>("Iona Bearing").rotation.z, 103.3925f, .03f);
    ASSERT_TRUE(game.Jump());
    const auto jumpVoices = audio.GetActiveSourceCount();
#ifdef _WIN32
    EXPECT_EQ(jumpVoices, std::size_t{1});
#endif
    ASSERT_FALSE(game.Jump());
    EXPECT_EQ(audio.GetActiveSourceCount(), jumpVoices);
    game.OnUpdate(.12f);
    EXPECT_GT(host.Part<Transform>("Iona Left Boot").position.y, state.y + .18f);
    EXPECT_NEAR(host.Part<Transform>("Iona Contact").position.y, 0.f, .0001f);
    EXPECT_LT(host.Part<Transform>("Iona Contact").scale.x, .8f);
    ASSERT_FALSE(state.grounded);
    for (int i = 0; i < 8; ++i)
    {
        const bool airborne = !state.grounded;
        game.OnUpdate(.13f);
        if (airborne && state.grounded)
        {
            EXPECT_LT(host.Part<Transform>("Iona Coat").position.y, state.y + .78f);
            EXPECT_NEAR(host.Part<Transform>("Iona Left Boot").position.y, .15f, .001f);
        }
    }
    ASSERT_TRUE(state.grounded);
    EXPECT_GT(host.Part<Transform>("Iona Coat").position.y, state.y + .83f);
    EXPECT_NEAR(host.Part<Transform>("Iona Left Boot").position.y, .15f, .001f);
    EXPECT_NEAR(host.Part<Transform>("Iona Contact").scale.x, 1.f, .001f);
    // Detaching the world must silence stale controls before the module unloads.
    host.context.SetWorld(nullptr);
    ASSERT_TRUE(game.Jump());
    EXPECT_EQ(audio.GetActiveSourceCount(), jumpVoices);
    game.OnUnload();
    EXPECT_EQ(audio.GetActiveSourceCount(), std::size_t{0});
    host.context.SetAudio(nullptr);
}

TEST(Wave19Mistral_ActualCollectionChangesLightSequenceAndResetRewinds)
{
    ::AudioEngine audio;
    Spark::Detail::InitializeHeadlessAudioPoolForTesting(audio, 8);
    FlightHost host;
    host.context.SetAudio(&audio);
    auto& game = host.game;
    ASSERT_TRUE(game.OnLoad(&host.context));
    EXPECT_EQ(audio.GetActiveSourceCount(), std::size_t{0});
    const auto nearLight = [&] { return host.Part<MeshRenderer>("Amber Wake A").emissive; };
    const auto farLight = [&] { return host.Part<MeshRenderer>("Iris Wake A").emissive; };
    EXPECT_GT(nearLight(), .1f);
    EXPECT_NEAR(farLight(), 0.f, .001f);
    const auto north = host.Part<Transform>("Mistral North").position;
    const float idle = host.Part<MeshRenderer>("Mistral NW").emissive;
    game.Move(0, 1, 2.f);
    ASSERT_TRUE(game.TryCollectPickup());
    const auto pickupVoices = audio.GetActiveSourceCount();
#ifdef _WIN32
    EXPECT_EQ(pickupVoices, std::size_t{1});
#endif
    ASSERT_FALSE(game.TryCollectPickup());
    EXPECT_EQ(audio.GetActiveSourceCount(), pickupVoices);
    game.OnUpdate(.1f);
    // The first point has left the pickup while the last still orbits it.
    EXPECT_GT(host.Part<Transform>("Mistral North").position.z, north.z + .2f);
    EXPECT_GT(host.Part<MeshRenderer>("Mistral North").emissive, idle + .02f);
    EXPECT_NEAR(host.Part<MeshRenderer>("Mistral NW").emissive, idle, .001f);
    EXPECT_NEAR(nearLight(), 0.f, .001f);
    EXPECT_GT(farLight(), .1f);
    EXPECT_FALSE(host.Part<MeshRenderer>("Adventure Pickup").visible);
    const float unlocked = host.Part<MeshRenderer>("Iris Escapement").emissive;
    game.Move(0, 1, 2.f);
    ASSERT_TRUE(game.TryReachGoal());
    const auto goalVoices = audio.GetActiveSourceCount();
#ifdef _WIN32
    EXPECT_EQ(goalVoices, std::size_t{2});
#endif
    ASSERT_FALSE(game.TryReachGoal());
    EXPECT_EQ(audio.GetActiveSourceCount(), goalVoices);
    game.OnUpdate(.25f);
    EXPECT_GT(host.Part<MeshRenderer>("Mistral NW").emissive, idle + .35f);
    EXPECT_GT(host.Part<MeshRenderer>("Iris Escapement").emissive, unlocked);
    EXPECT_GT(host.Part<Transform>("Iona Right Glove").position.y,
              host.Part<Transform>("Iona Right Sleeve").position.y);
    game.ResetAdventure();
    EXPECT_NEAR(host.Part<MeshRenderer>("Mistral NW").emissive, idle, .001f);
    EXPECT_NEAR(host.Part<Transform>("Mistral North").position.z, north.z, .001f);
    EXPECT_NEAR(host.Part<Transform>("Mistral North").position.y, north.y, .001f);
    EXPECT_GT(nearLight(), .1f);
    EXPECT_NEAR(farLight(), 0.f, .001f);
    EXPECT_NEAR(host.Part<Transform>("Iris Escapement").rotation.z, 0.f, .001f);
    EXPECT_TRUE(host.Part<MeshRenderer>("Adventure Pickup").visible);
    EXPECT_LT(host.Part<Transform>("Iona Right Glove").position.y,
              host.Part<Transform>("Iona Right Sleeve").position.y);
    game.OnUnload();
    EXPECT_EQ(audio.GetActiveSourceCount(), std::size_t{0});
    host.context.SetAudio(nullptr);
}

TEST(Wave19Mistral_TourRestoresRigAndRetiresOnlySessionPieces)
{
    FlightHost host;
    const auto sentinel = host.world.CreateEntity("Host Sentinel");
    auto& game = host.game;
    ASSERT_TRUE(game.OnLoad(&host.context));
    const auto actors = host.world.GetEntityCount();
    game.Move(0, 1, .08f);
    game.OnUpdate(.08f);
    const float sole = host.Part<Transform>("Iona Left Boot").position.y;
    ASSERT_TRUE(game.SelectShowcaseView(1));
    // The scene service has no renderer during this call. Exercise the camera
    // borrow and visibility restoration around the skipped submission.
    host.context.SetGraphics(nullptr);
    game.OnUpdate(.2f);
    game.OnRender();
    host.context.SetGraphics(&host.graphics);
    EXPECT_TRUE(host.Part<MeshRenderer>("Iona Left Boot").visible);
    EXPECT_FALSE(host.Part<MeshRenderer>("Player").visible);
    EXPECT_NEAR(host.Part<Transform>("Iona Left Boot").position.y, sole, .001f);
    ASSERT_TRUE(game.SelectShowcaseView(0));
    EXPECT_EQ(host.world.GetEntityCount(), actors);
    game.OnUnload();
    EXPECT_EQ(host.world.GetEntityCount(), std::size_t{1});
    EXPECT_TRUE(host.world.GetRegistry().valid(sentinel));
}

TEST(Wave19Mistral_LegacyLightOrMissingMaterialKeepsAuthoredMesh)
{
    for (bool legacy : {true, false})
    {
        FlightHost host;
        host.StageFallback(legacy);
        ASSERT_TRUE(host.game.OnLoad(&host.context));
        EXPECT_TRUE(host.Part<MeshRenderer>("Player").visible);
        EXPECT_TRUE(host.Lookup<Transform>("Iona Coat") == nullptr);
        EXPECT_TRUE(host.Lookup<Transform>("Beacon Islets") == nullptr);
        EXPECT_TRUE(host.Lookup<Transform>("Mistral North") == nullptr);
        host.game.Move(0, 1, 2.f);
        EXPECT_TRUE(host.game.TryCollectPickup());
    }
}

TEST(Wave19Mistral_HeadlessGraphicsStubAndMissingPortalDoNotHideThePlayer)
{
    FlightHost host;
    host.context.headless = true;
    ASSERT_TRUE(host.game.OnLoad(&host.context));
    EXPECT_TRUE(host.Part<MeshRenderer>("Player").visible);
    EXPECT_TRUE(host.Lookup<Transform>("Iona Helm") == nullptr);
    EXPECT_TRUE(host.Lookup<Transform>("Mistral North") == nullptr);
    host.game.OnUnload();
    host.context.headless = false;
    ASSERT_TRUE(host.game.OnLoad(&host.context));
    ASSERT_TRUE(host.Lookup<Transform>("Iona Helm"));
    for (const auto id : host.world.GetEntitiesWith<NameComponent>())
    {
        if (host.world.GetComponent<NameComponent>(id)->name == "Goal Beacon")
        {
            host.world.RemoveComponent<Transform>(id);
            break;
        }
    }
    ASSERT_TRUE(host.Lookup<Transform>("Goal Beacon") == nullptr);
    host.game.OnUpdate(.01f);
    EXPECT_TRUE(host.Part<MeshRenderer>("Player").visible);
    EXPECT_TRUE(host.Lookup<Transform>("Iona Helm") == nullptr);
    EXPECT_TRUE(host.Lookup<Transform>("Mistral North") == nullptr);
}
