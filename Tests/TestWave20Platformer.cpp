// Exercise the graphical template session without submitting GPU commands.
#include "TestFramework.h"
#include "Audio/AudioEngine.h"
#include "Core/EngineContext.h"
#include "Engine/ECS/Components.h"
#include "Graphics/GraphicsEngine.h"
#include "../Templates/PlatformerKit/Source/GameModule.h"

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

    class RailContext final : public EngineContext
    {
      public:
        bool headless = false;
        bool IsHeadless() const override { return headless; }
    };

    struct RailHost
    {
        const fs::path project = fs::path(SPARK_TEST_SOURCE_DIR) / "Templates/PlatformerKit";
        const fs::path previous = fs::current_path();
        fs::path temporary;
        World world;
        GraphicsEngine graphics;
        RailContext context;
        PlatformerKitModule game;

        RailHost()
        {
            context.SetWorld(&world);
            context.SetGraphics(&graphics);
            fs::current_path(project);
        }

        ~RailHost()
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
        RailHost(const RailHost&) = delete;
        RailHost& operator=(const RailHost&) = delete;

        void Tick(int ticks)
        {
            for (int i = 0; i < ticks; ++i)
            {
                game.OnUpdate(1.f / 120.f);
            }
        }

        void StageFallback(bool legacy)
        {
            const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
            const fs::path candidate = fs::temp_directory_path() / ("spark-post-" + std::to_string(stamp));
            ASSERT_TRUE(fs::create_directory(candidate));
            temporary = candidate;
            fs::create_directory(temporary / "Scenes");
            const fs::path kit = "Assets/Models/Windpost";
            fs::create_directories(temporary / kit);
            for (const auto& file : fs::directory_iterator(project / kit))
            {
                if (legacy || file.path().filename() != "pip_brush_west.mtl")
                {
                    fs::copy_file(file.path(), temporary / kit / file.path().filename());
                }
            }
            std::ifstream input(project / "Scenes/Level01.sparkscene");
            ASSERT_TRUE(input.good());
            std::string data{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
            const std::string tag = "Cloudrail Signal";
            const auto start = data.find(tag);
            ASSERT_TRUE(start != std::string::npos);
            if (legacy)
            {
                data.replace(start, tag.size(), "Cool Course Light");
            }
            std::ofstream output(temporary / "Scenes/Level01.sparkscene");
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
                throw std::runtime_error("Missing Cloudrail component on " + std::string(label));
            }
            return *value;
        }
    };
} // namespace

TEST(Wave20Platformer_MirroredCourierFollowsRunAndReturnsWithLevel)
{
    RailHost h;
    const auto outside = h.world.CreateEntity("Host Sentinel");
    ASSERT_TRUE(h.game.OnLoad(&h.context));
    EXPECT_FALSE(h.Part<MeshRenderer>("Player").visible);
    EXPECT_FALSE(h.Part<MeshRenderer>("Windpost Mill").visible);
    const float wheel = h.Part<Transform>("Cloudrail Sail Wheel").rotation.z;
    const float train = h.Part<Transform>("Cloudrail Mail Train").position.x;
    const float tail = h.Part<Transform>("Pip Ringtail").rotation.z;
    h.game.SetMoveInput(-1.f);
    h.Tick(24);
    const auto& state = h.game.GetState();
    EXPECT_TRUE(state.grounded);
    EXPECT_LT(state.x, -.9f);
    EXPECT_TRUE(h.Part<MeshRenderer>("Pip Cap").meshPath.ends_with("pip_mask_west.obj"));
    EXPECT_GT(h.Part<Transform>("Pip Ringtail").position.x, state.x);
    EXPECT_NEAR(h.Part<Transform>("Windpost Left Boot").rotation.y, 180.f, .01f);
    EXPECT_NEAR(h.Part<Transform>("Pip Mailcoat").position.x, state.x, .001f);
    EXPECT_GT(std::abs(h.Part<Transform>("Pip Ringtail").rotation.z - tail), 1.f);
    EXPECT_LT(h.Part<Transform>("Cloudrail Sail Wheel").rotation.z, wheel - 1.f);
    EXPECT_GT(h.Part<Transform>("Cloudrail Mail Train").position.x, train + .2f);
    h.game.SetMoveInput(0);
    h.Tick(2);
    EXPECT_TRUE(h.Part<MeshRenderer>("Pip Cap").meshPath.ends_with("pip_mask_west.obj"));
    h.game.RestartLevel();
    h.Tick(1);
    EXPECT_TRUE(h.Part<MeshRenderer>("Pip Cap").meshPath.ends_with("pip_mask.obj"));
    EXPECT_LT(h.Part<Transform>("Pip Ringtail").position.x, state.x);
    h.game.OnUnload();
    EXPECT_EQ(h.world.GetEntityCount(), std::size_t{1});
    EXPECT_TRUE(h.world.GetRegistry().valid(outside));
}

TEST(Wave20Platformer_ContactsLightTheCorrectTicketGateAndLanding)
{
    RailHost h;
    auto& game = h.game;
    ASSERT_TRUE(game.OnLoad(&h.context));
    const auto& state = game.GetState();
    EXPECT_FALSE(h.Part<MeshRenderer>("Ticket Seal A").visible);
    EXPECT_FALSE(h.Part<MeshRenderer>("Windpost Checkpoint Halo").visible);
    game.SetMoveInput(1.f);
    h.Tick(45);
    ASSERT_EQ(state.coins, 1u);
    EXPECT_TRUE(h.Part<MeshRenderer>("Ticket Seal A").visible);
    EXPECT_FALSE(h.Part<MeshRenderer>("Ticket Seal B").visible);
    EXPECT_TRUE(h.Part<MeshRenderer>("Windpost Starburst").visible);
    EXPECT_GT(h.Part<MeshRenderer>("Gate Seal A").emissive, .1f);
    EXPECT_NEAR(h.Part<MeshRenderer>("Gate Seal B").emissive, 0.f, .001f);
    // Underneath A the guide belongs on the promenade until Pip clears the ledge.
    EXPECT_NEAR(h.Part<Transform>("Pip Landing Spot").position.y, .062f, .001f);
    game.RequestJump();
    h.Tick(45);
    game.SetMoveInput(0.f);
    h.Tick(60);
    ASSERT_EQ(state.coins, 2u);
    EXPECT_NEAR(h.Part<Transform>("Pip Landing Spot").position.y, 1.762f, .001f);
    EXPECT_TRUE(h.Part<MeshRenderer>("Ticket Seal B").visible);
    EXPECT_FALSE(h.Part<MeshRenderer>("Ticket Seal C").visible);
    EXPECT_FALSE(h.Part<MeshRenderer>("Windpost Starburst").visible);
    game.SetMoveInput(1.f);
    game.SetSprintInput(true);
    game.RequestJump();
    h.Tick(27);
    ASSERT_TRUE(state.x > 8.f);
    ASSERT_TRUE(state.x < 9.5f);
    EXPECT_TRUE(h.Part<MeshRenderer>("Pip Hazard Warning").visible);
    EXPECT_FALSE(h.Part<MeshRenderer>("Pip Landing Spot").visible);
    h.Tick(41);
    ASSERT_TRUE(state.grounded);
    EXPECT_EQ(state.coins, 3u);
    EXPECT_TRUE(state.checkpointActive);
    EXPECT_TRUE(h.Part<MeshRenderer>("Windpost Checkpoint Halo").visible);
    EXPECT_TRUE(h.Part<MeshRenderer>("Ticket Seal C").visible);
    EXPECT_GT(h.Part<MeshRenderer>("Gate Seal C").emissive, .1f);
    EXPECT_FALSE(h.Part<MeshRenderer>("Pip Hazard Warning").visible);
    EXPECT_NEAR(h.Part<Transform>("Pip Landing Spot").position.y, 3.762f, .001f);
    h.Tick(90);
    EXPECT_TRUE(state.finished);
    EXPECT_TRUE(h.Part<MeshRenderer>("Windpost Starburst").visible);
    EXPECT_GT(h.Part<Transform>("Pip Near Paw").rotation.z, 120.f);
    game.RestartLevel();
    h.Tick(1);
    EXPECT_FALSE(h.Part<MeshRenderer>("Ticket Seal A").visible);
    EXPECT_FALSE(h.Part<MeshRenderer>("Windpost Checkpoint Halo").visible);
    EXPECT_FALSE(h.Part<MeshRenderer>("Windpost Starburst").visible);
}

TEST(Wave20Platformer_WingsDeployOnSecondJumpAndFoldOnLandingAndDefeat)
{
    ::AudioEngine audio;
    Spark::Detail::InitializeHeadlessAudioPoolForTesting(audio, 8);
    RailHost h;
    h.context.SetAudio(&audio);
    ASSERT_TRUE(h.game.OnLoad(&h.context));
    h.Tick(23);
    EXPECT_EQ(audio.GetActiveSourceCount(), std::size_t{0});
    ASSERT_TRUE(h.game.Jump());
    h.Tick(12);
#ifdef _WIN32
    EXPECT_EQ(audio.GetActiveSourceCount(), std::size_t{1});
#endif
    EXPECT_FALSE(h.Part<MeshRenderer>("Pip Glider").visible);
    ASSERT_TRUE(h.game.Jump());
    h.Tick(1);
    EXPECT_TRUE(h.Part<MeshRenderer>("Pip Glider").visible);
    EXPECT_TRUE(h.Part<MeshRenderer>("Windpost Starburst").visible);
    EXPECT_FALSE(h.game.Jump());
#ifdef _WIN32
    EXPECT_EQ(audio.GetActiveSourceCount(), std::size_t{2});
#endif
    h.Tick(167);
    ASSERT_TRUE(h.game.GetState().grounded);
#ifdef _WIN32
    EXPECT_EQ(audio.GetActiveSourceCount(), std::size_t{3});
#endif
    EXPECT_FALSE(h.Part<MeshRenderer>("Pip Glider").visible);
    for (int i = 0; i < 3; ++i)
    {
        h.game.HitHazard();
    }
    h.Tick(1);
    for (auto name : {"Player", "Pip Cap", "Pip Mailcoat", "Windpost Left Boot", "Pip Landing Spot", "Pip Glider"})
    {
        EXPECT_FALSE(h.Part<MeshRenderer>(name).visible);
    }
    h.game.RestartLevel();
    h.Tick(20);
    EXPECT_TRUE(h.Part<MeshRenderer>("Pip Cap").visible);
    EXPECT_TRUE(h.Part<MeshRenderer>("Windpost Left Boot").visible);
    EXPECT_FALSE(h.Part<MeshRenderer>("Player").visible);
    h.game.OnUnload();
    EXPECT_EQ(audio.GetActiveSourceCount(), std::size_t{0});
    h.context.SetAudio(nullptr);
}

TEST(Wave20Platformer_TourRestoresStampMaskAndProjectedTicket)
{
    RailHost h;
    ASSERT_TRUE(h.game.OnLoad(&h.context));
    ASSERT_TRUE(h.game.CollectCoin(1));
    h.Tick(1);
    for (const int width : {360, 1280})
    {
        h.game.OnResize(width, 720);
        using namespace DirectX;
        const auto& registry = h.world.GetRegistry();
        const auto view = XMMatrixInverse(nullptr, h.Part<Transform>("Main Camera").GetWorldMatrix(registry));
        const auto clip =
            XMMatrixPerspectiveFovLH(XMConvertToRadians(44.f), static_cast<float>(width) / 720.f, .10f, 1000.f);
        const auto point = [&](const char* name, float x, float y, float z)
        {
            XMFLOAT3 result{};
            const auto pose = h.Part<Transform>(name).GetWorldMatrix(registry);
            XMStoreFloat3(&result, XMVector3TransformCoord(XMVectorSet(x, y, z, 1), pose * view * clip));
            return result;
        };
        const auto corner = point("Airmail Ticket", 1.985f, .45f, -.21f);
        EXPECT_GT(corner.x, .81f);
        EXPECT_LT(corner.x, 1.f);
        EXPECT_LT(corner.y, 1.f);
        const auto socket = point("Airmail Ticket", -1.201f, 0, 0);
        const auto badge = point("Platformer Status HUD", 0, 0, 0);
        EXPECT_NEAR(socket.x, badge.x, .001f);
        EXPECT_NEAR(socket.y, badge.y, .001f);
        EXPECT_LT(badge.z, socket.z);
    }
    const auto original = h.world.GetEntityCount();
    ASSERT_TRUE(h.game.SelectShowcaseView(1));
    const float frame = h.game.GetState().elapsedSeconds;
    h.Tick(24);
    h.context.SetGraphics(nullptr);
    h.game.OnRender();
    h.context.SetGraphics(&h.graphics);
    EXPECT_NEAR(h.game.GetState().elapsedSeconds, frame, .00001f);
    EXPECT_TRUE(h.Part<MeshRenderer>("Airmail Ticket").visible);
    EXPECT_TRUE(h.Part<SpriteRenderer>("Platformer Status HUD").visible);
    EXPECT_FALSE(h.Part<MeshRenderer>("Ticket Seal A").visible);
    EXPECT_TRUE(h.Part<MeshRenderer>("Ticket Seal B").visible);
    EXPECT_FALSE(h.Part<MeshRenderer>("Player").visible);
    ASSERT_TRUE(h.game.SelectShowcaseView(0));
    EXPECT_EQ(h.world.GetEntityCount(), original);
}

TEST(Wave20Platformer_FallbackRequiresOptInCompleteKitAndGraphicalSession)
{
    for (int i = 0; i < 3; ++i)
    {
        RailHost h;
        if (i < 2)
        {
            h.StageFallback(i == 0);
        }
        else
        {
            h.context.headless = true;
        }
        ASSERT_TRUE(h.game.OnLoad(&h.context));
        EXPECT_TRUE(h.Part<MeshRenderer>("Player").visible);
        EXPECT_TRUE(h.Part<MeshRenderer>("Windpost Mill").visible);
        EXPECT_TRUE(h.Lookup<Transform>("Cloudrail Mail Train") == nullptr);
        EXPECT_TRUE(h.Lookup<Transform>("Pip Cap") == nullptr);
        h.game.SetMoveInput(1.f);
        h.Tick(45);
        EXPECT_EQ(h.game.GetState().coins, 1u);
    }
}

TEST(Wave20Platformer_LostPieceRetiresOnlyCloudrailProps)
{
    RailHost h;
    ASSERT_TRUE(h.game.OnLoad(&h.context));
    h.game.SetMoveInput(-1.f);
    h.Tick(24);
    ASSERT_TRUE(h.Lookup<Transform>("Pip Ringtail") != nullptr);
    for (const auto id : h.world.GetEntitiesWith<NameComponent>())
    {
        if (h.world.GetComponent<NameComponent>(id)->name == "Pip Ringtail")
        {
            h.world.DestroyEntity(id);
            break;
        }
    }
    const auto other = h.world.CreateEntity("Replacement owner");
    h.Tick(1);
    EXPECT_TRUE(h.Part<MeshRenderer>("Player").visible);
    EXPECT_TRUE(h.Part<MeshRenderer>("Windpost Mill").visible);
    EXPECT_TRUE(h.Lookup<Transform>("Pip Mailcoat") == nullptr);
    EXPECT_NEAR(h.Part<Transform>("Windpost Left Boot").rotation.y, 0.f, .001f);
    h.game.OnUnload();
    EXPECT_TRUE(h.world.GetRegistry().valid(other));
}
