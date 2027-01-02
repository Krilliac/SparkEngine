/** @file TestWave20Switchyard.cpp @brief Relay in real TopDownStarter sessions, no display or device required. */
#include "TestFramework.h"
#include "Audio/AudioEngine.h"
#include "Core/EngineContext.h"
#include "Engine/ECS/Components.h"
#include "Graphics/GraphicsEngine.h"
#include "Graphics/OBJStaticMeshLoader.h"
#include "Utils/GoldenImagePng.h"
#include "../Templates/TopDownStarter/Source/GameModule.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <numbers>
#include <set>
#include <string>
#include <string_view>

namespace
{
    namespace fs = std::filesystem;
    const fs::path relayModels = "Assets/Models/Switchyard/Relay";
    const fs::path relayAtlas = "Assets/Textures/Switchyard/relay.png";

    struct RelayContext final : EngineContext
    {
        bool headless = false;
        bool IsHeadless() const override { return headless; }
    };

    struct RelayHost
    {
        const fs::path repo = fs::path(SPARK_TEST_SOURCE_DIR);
        const fs::path project = repo / "Templates/TopDownStarter";
        const fs::path previous = fs::current_path();
        fs::path scratch;
        World world;
        GraphicsEngine graphics;
        RelayContext context;
        TopDownStarterModule game;

        RelayHost()
        {
            context.SetWorld(&world);
            context.SetGraphics(&graphics);
            fs::current_path(project);
        }
        ~RelayHost()
        {
            game.OnUnload();
            context.SetWorld(nullptr);
            context.SetGraphics(nullptr);
            std::error_code ec;
            fs::current_path(previous, ec);
            if (!scratch.empty())
            {
                fs::remove_all(scratch, ec);
            }
        }
        RelayHost(const RelayHost&) = delete;
        RelayHost& operator=(const RelayHost&) = delete;

        // A package-shaped project under temp with no fallback to another template root.
        void Stage()
        {
            const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
            const auto temp = fs::temp_directory_path() / ("spark-relay-" + std::to_string(stamp));
            ASSERT_TRUE(fs::create_directory(temp));
            scratch = temp;
            fs::create_directories(scratch / relayModels);
            fs::create_directories((scratch / relayAtlas).parent_path());
            for (const auto& file : fs::directory_iterator(project / relayModels))
            {
                fs::copy_file(file.path(), scratch / relayModels / file.path().filename());
            }
            fs::copy_file(project / relayAtlas, scratch / relayAtlas);
            fs::copy_file(project / "Scenes/Skirmish.sparkscene", scratch / "Startup.sparkscene");
            fs::current_path(scratch);
        }

        void Start()
        {
            ASSERT_TRUE(game.OnLoad(&context));
            game.OnResize(1280, 720);
        }

        EntityID Find(std::string_view label)
        {
            for (auto id : world.GetEntitiesWith<NameComponent>())
            {
                if (world.GetComponent<NameComponent>(id)->name == label)
                {
                    return id;
                }
            }
            return entt::null;
        }
        template <class T> const T& Part(std::string_view label)
        {
            const auto id = Find(label);
            ASSERT_TRUE(id != entt::null);
            const auto* data = world.GetComponent<T>(id);
            ASSERT_TRUE(data);
            return *data;
        }
        bool Visible(const char* name) { return Part<MeshRenderer>(name).visible; }
        void Fallback()
        {
            EXPECT_TRUE(Find("Kite Airframe") == entt::null);
            EXPECT_TRUE(Find("Razor Port Fan") == entt::null);
            EXPECT_TRUE(Find("Relay Objective") == entt::null);
            EXPECT_TRUE(Visible("Player") && Visible("Enemy"));
            EXPECT_TRUE(Part<SpriteRenderer>("TopDown Enemy HUD").visible);
        }

        // Apply the real pose, lens, renderer's UV width and pixels-per-unit scale.
        struct Rect
        {
            float x, y, w, h;
        };
        Rect Project(const char* name, float w, float h)
        {
            using namespace DirectX;
            const auto& renderer = Part<SpriteRenderer>(name);
            const auto& registry = world.GetRegistry();
            const auto view = XMMatrixInverse(nullptr, Part<Transform>("Main Camera").GetWorldMatrix(registry));
            const auto& lens = Part<Camera>("Main Camera");
            const auto& pose = Part<Transform>(name);
            const auto local = pose.GetWorldMatrix(registry) * view;
            XMFLOAT3 center{};
            XMStoreFloat3(&center, XMVector3TransformCoord(XMVectorSet(0, 0, 0, 1), local));
            ASSERT_TRUE(center.z > lens.nearPlane && center.z < lens.farPlane);
            const float px = h / (2.f * center.z * std::tan(lens.fov * std::numbers::pi_v<float> / 360.f));
            const auto& uv = renderer.sourceRect;
            const float width =
                pose.scale.x * px * (uv.z - uv.x) * static_cast<float>(renderer.textureWidth) / renderer.pixelsPerUnit;
            const float height =
                pose.scale.y * px * (uv.w - uv.y) * static_cast<float>(renderer.textureHeight) / renderer.pixelsPerUnit;
            return {(w - width) * .5f + px * center.x, (h - height) * .5f - px * center.y, width, height};
        }
    };
} // namespace

TEST(Wave20Switchyard_ShippedArtworkAndActorsTrackTheRealSession)
{
    RelayHost h;
    h.Start();
    EXPECT_FALSE(h.Visible("Player") || h.Visible("Enemy"));
    EXPECT_TRUE(h.Visible("Kite Airframe") && h.Visible("Razor Airframe"));
    EXPECT_FALSE(h.Part<SpriteRenderer>("TopDown Enemy HUD").visible);
    std::set<std::string> paths;
    for (const auto id : h.world.GetEntitiesWith<MeshRenderer>())
    {
        const auto& path = h.world.GetComponent<MeshRenderer>(id)->meshPath;
        if (path.starts_with("Assets/Models/Switchyard/Relay/"))
        {
            paths.insert(path);
        }
    }
    ASSERT_EQ(paths.size(), std::size_t{13});
    for (const auto& path : paths)
    {
        Spark::Graphics::Detail::OBJStaticMeshData geometry;
        std::string error;
        ASSERT_TRUE(Spark::Graphics::Detail::LoadOBJStaticMesh(path, geometry, error));
        ASSERT_FALSE(geometry.vertices.empty());
        ASSERT_FALSE(geometry.submeshes.empty());
        EXPECT_TRUE(std::all_of(geometry.submeshes.begin(), geometry.submeshes.end(),
                                [](const auto& s) { return s.materialId >= 0 && s.indexCount > 0; }));
    }

    const float fan = h.Part<Transform>("Razor Port Fan").rotation.y;
    const float train = h.Part<Transform>("Switchyard Local").position.z;
    h.game.Move(1, 0, .125f);
    h.game.OnUpdate(.1f);
    const auto& state = h.game.GetState();
    EXPECT_NEAR(h.Part<Transform>("Kite Airframe").position.x, state.playerX, .001f);
    EXPECT_NEAR(h.Part<Transform>("Kite Heading").rotation.y, 90.f, .001f);
    const auto& a = h.Part<Transform>("Razor Port Fan");
    const auto& b = h.Part<Transform>("Razor Starboard Fan");
    EXPECT_GT(std::abs(a.rotation.y - fan), 10.f);
    EXPECT_NEAR(std::hypot(a.position.x - b.position.x, a.position.z - b.position.z), .88f, .001f);
    EXPECT_NEAR(h.Part<Transform>("Razor Airframe").position.z, state.enemyZ, .001f);
    const auto& moving = h.Part<Transform>("Switchyard Local");
    EXPECT_GT(moving.position.z, train + .1f);
    EXPECT_NEAR(h.Part<Transform>("Local Transformers").position.z, moving.position.z, .001f);
    const auto& guard = h.Part<Transform>("East Guards");
    const auto& wall = h.Part<Transform>("Switchyard East Baffle");
    EXPECT_NEAR(guard.position.x, wall.position.x, .001f);
    EXPECT_NEAR(guard.rotation.y, wall.rotation.y, .001f);
    EXPECT_NEAR(guard.scale.x, wall.scale.x, .001f);
}

TEST(Wave20Switchyard_OpenShotAndUpgradeDriveLockBeamHitAndReplay)
{
    ::AudioEngine audio;
    Spark::Detail::InitializeHeadlessAudioPoolForTesting(audio, 8);
    RelayHost h;
    h.context.SetAudio(&audio);
    h.Stage();
    const fs::path cues = "Assets/Audio/Showcase";
    fs::create_directories(cues);
    for (const auto* file : {"pulse.wav", "impact.wav"})
    {
        fs::copy_file(h.project / cues / file, cues / file);
    }
    // Start across the solid uncollected battery, inside weapon range.
    std::ifstream input("Startup.sparkscene", std::ios::binary);
    std::string text{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
    input.close();
    constexpr std::string_view spawn = "2.500000,0.000000,3.800000";
    const auto start = text.find(spawn);
    ASSERT_TRUE(start != std::string::npos);
    text.replace(start, spawn.size(), "0.000000,0.000000,1.200000");
    std::ofstream output("Startup.sparkscene", std::ios::binary);
    output << text;
    output.close();
    ASSERT_TRUE(output.good());
    h.Start();
    h.game.Move(0, 1, .5f);
    h.game.OnResize(1280, 720);
    EXPECT_TRUE(h.Visible("Cell Beacon"));
    EXPECT_FALSE(h.game.AttackEnemy());
    EXPECT_EQ(audio.GetActiveSourceCount(), std::size_t{0});
    const auto prompt = [&] { return h.Part<SpriteRenderer>("Relay Objective").sourceRect.y; };
    EXPECT_NEAR(prompt(), 176.f / 512.f, .0001f);
    EXPECT_FALSE(h.Visible("Razor Lock") || h.Visible("Kite Discharge"));
    ASSERT_TRUE(h.game.TryCollectPickup());
#ifdef _WIN32
    EXPECT_EQ(audio.GetActiveSourceCount(), std::size_t{1});
#endif
    h.game.OnResize(1280, 720);
    EXPECT_TRUE(h.Visible("Kite Boost") && h.Visible("Razor Lock"));
    EXPECT_NEAR(prompt(), 280.f / 512.f, .0001f);
    EXPECT_FALSE(h.Visible("Energy Pickup") || h.Visible("Cell Beacon"));
    ASSERT_TRUE(h.game.AttackEnemy());
#ifdef _WIN32
    EXPECT_EQ(audio.GetActiveSourceCount(), std::size_t{2});
#endif
    h.game.OnUpdate(.04f);
    EXPECT_TRUE(h.Visible("Razor Impact") && h.Visible("Kite Discharge"));
    const auto& trace = h.Part<Transform>("Kite Discharge");
    EXPECT_NEAR(trace.position.z, -1.f, .001f);
    EXPECT_NEAR(trace.scale.z, 2.2f, .001f);
    EXPECT_LT(h.game.GetState().enemyZ, 1.2f);
    EXPECT_NEAR(h.Project("Razor Health", 1280, 720).w, 102.f, .05f);
    h.game.OnUpdate(.2f);
    EXPECT_FALSE(h.Visible("Razor Impact") || h.Visible("Kite Discharge"));
    ASSERT_TRUE(h.game.AttackEnemy());
    ASSERT_TRUE(h.game.AttackEnemy());
    h.game.OnUpdate(.01f);
    EXPECT_TRUE(h.game.GetState().won);
    EXPECT_EQ(h.game.GetScore(), 125u);
    EXPECT_NEAR(prompt(), 332.f / 512.f, .0001f);
    EXPECT_FALSE(h.Visible("Razor Airframe") || h.Visible("Razor Starboard Fan") || h.Visible("Razor Lock"));
    EXPECT_FALSE(h.Part<SpriteRenderer>("Razor Health").visible);
    h.game.Restart();
    EXPECT_TRUE(h.Visible("Razor Airframe") && h.Visible("Cell Beacon"));
    EXPECT_FALSE(h.Visible("Kite Boost") || h.Visible("Kite Discharge"));
    EXPECT_NEAR(prompt(), 124.f / 512.f, .0001f);
    EXPECT_NEAR(h.Project("Razor Health", 1280, 720).w, 170.f, .05f);
    h.game.OnUnload();
    EXPECT_EQ(audio.GetActiveSourceCount(), std::size_t{0});
    h.context.SetAudio(nullptr);
}

TEST(Wave20Switchyard_DashAndTourRestoreOnlyTheCurrentEffects)
{
    RelayHost h;
    const auto other = h.world.CreateEntity("Unowned marker");
    h.Start();
    const auto count = h.world.GetEntityCount();
    ASSERT_TRUE(h.game.TryDash());
    ASSERT_FALSE(h.game.TryDash());
    h.game.OnUpdate(.05f);
    const auto& after = h.Part<Transform>("Kite Wake");
    EXPECT_TRUE(h.Visible("Kite Wake"));
    EXPECT_NEAR(after.position.z, -4.f, .001f);
    EXPECT_NEAR(after.scale.z, 2.f, .001f);
    const float progress = h.Project("Kite Dash", 1280, 720).w;
    EXPECT_NEAR(progress, 113.f * .05f / 1.5f, .05f);
    const float train = h.Part<Transform>("Switchyard Local").position.z;
    ASSERT_TRUE(h.game.SelectShowcaseView(1));
    h.game.OnUpdate(.25f);
    h.game.OnResize(960, 720);
    EXPECT_FALSE(h.Visible("Kite Wake") || h.Visible("Razor Port Fan") || h.Visible("Local Transformers"));
    EXPECT_FALSE(h.Part<SpriteRenderer>("Relay Objective").visible);
    EXPECT_NEAR(h.Part<Transform>("Switchyard Local").position.z, -1.2f, .001f);
    ASSERT_TRUE(h.game.SelectShowcaseView(0));
    EXPECT_EQ(h.world.GetEntityCount(), count);
    EXPECT_NEAR(h.Part<Transform>("Switchyard Local").position.z, train, .001f);
    EXPECT_TRUE(h.Visible("Kite Wake") && h.Visible("Kite Airframe"));
    EXPECT_NEAR(h.Project("Kite Dash", 960, 720).w, progress, .05f);
    h.game.OnUpdate(.2f);
    EXPECT_FALSE(h.Visible("Kite Wake"));
    for (int i = 0; i < 140 && h.game.GetState().playerHealth >= 100.f; ++i)
    {
        h.game.OnUpdate(.1f);
    }
    EXPECT_NEAR(h.game.GetState().playerHealth, 88.f, .001f);
    EXPECT_TRUE(h.Visible("Kite Impact"));
    EXPECT_FALSE(h.Part<SpriteRenderer>("Razor Strike").visible);
    h.game.OnUpdate(.2f);
    EXPECT_NEAR(h.Project("Razor Strike", 960, 720).w, 113.f * .25f, .05f);
    EXPECT_NEAR(h.Project("Kite Health", 960, 720).w, 170.f * .88f, .05f);
    h.game.OnUnload();
    EXPECT_TRUE(h.world.GetRegistry().valid(other));
    EXPECT_EQ(h.world.GetEntityCount(), std::size_t{1});
}

TEST(Wave20Switchyard_AtlasAndProjectionKeepCardsSeparateAtBothExtremes)
{
    RelayHost h;
    h.Start();
    std::uint32_t w{}, ht{};
    const auto rgba = Spark::GoldenPng::ReadRGBA(h.project / relayAtlas, w, ht);
    ASSERT_EQ(w, 1024u);
    ASSERT_EQ(ht, 1024u);
    ASSERT_EQ(rgba.size(), std::size_t{4} * w * ht);
    for (unsigned y : {174u, 210u})
    {
        unsigned cuts = 0;
        bool bright = false;
        for (unsigned x = 16; x < 356; ++x)
        {
            const auto i = (y * w + x) * 4u;
            const bool on = rgba[i + 3] && (rgba[i] > 200 || rgba[i + 1] > 200);
            if (on && !bright)
            {
                ++cuts;
            }
            bright = on;
        }
        EXPECT_EQ(cuts, 10u);
    }

    for (int width : {320, 640, 960, 1280, 1920})
    {
        h.game.OnResize(width, 720);
        const float span = static_cast<float>(width);
        const auto a = h.Project("Kite Panel", span, 720);
        const auto b = h.Project("Razor Panel", span, 720);
        const auto prompt = h.Project("Relay Objective", span, 720);
        EXPECT_GT(a.x, 0.f);
        EXPECT_LT(a.x + a.w, b.x);
        EXPECT_LT(b.x + b.w, span);
        EXPECT_GT(prompt.y, 0.f);
        EXPECT_LT(prompt.y + prompt.h, 720.f);
        EXPECT_NEAR(prompt.x + prompt.w * .5f, span * .5f, .1f);
        EXPECT_TRUE((a.x + a.w < prompt.x && prompt.x + prompt.w < b.x) || prompt.y + prompt.h < a.y);
        const float guideBottom = 720.f - Switchyard::Relay::Reserve(span, 720.f);
        EXPECT_NEAR(guideBottom, std::min(a.y, prompt.y), .1f);
        const auto hp = h.Project("Kite Health", span, 720);
        EXPECT_GT(hp.x, a.x);
        EXPECT_LT(hp.x + hp.w, a.x + a.w);
        EXPECT_GT(hp.y, a.y);
        EXPECT_LT(hp.y + hp.h, a.y + a.h);
    }

    // Hold Right and Up during the opening sweep. Each tick stays below the simulation's stall cap.
    h.game.OnResize(400, 720);
    const auto start = h.game.GetState();
    for (int tick = 0; tick < 8; ++tick)
    {
        h.game.PanCamera(.6f, .6f);
        h.game.OnUpdate(.1f);
    }
    EXPECT_NEAR(h.game.GetState().cameraX - start.cameraX, start.cameraHeight * .25f, .001f);
    EXPECT_NEAR(h.game.GetState().cameraZ - start.cameraZ, start.cameraHeight * .25f, .001f);

    // Project the visible airframe through the rendered camera, including its opening offset.
    using namespace DirectX;
    ASSERT_TRUE(h.Visible("Kite Airframe"));
    const auto& registry = h.world.GetRegistry();
    const auto& lens = h.Part<Camera>("Main Camera");
    const auto view = XMMatrixInverse(nullptr, h.Part<Transform>("Main Camera").GetWorldMatrix(registry));
    const auto projection =
        XMMatrixPerspectiveFovLH(XMConvertToRadians(lens.fov), 400.f / 720.f, lens.nearPlane, lens.farPlane);
    const auto pilot = h.Part<Transform>("Kite Airframe").GetWorldMatrix(registry);
    XMFLOAT3 center{};
    XMStoreFloat3(&center, XMVector3TransformCoord(XMVectorSet(0, 0, 0, 1), pilot * view * projection));
    EXPECT_LT(std::abs(center.x), 1.f);
    EXPECT_LT(std::abs(center.y), 1.f);
    EXPECT_GT(center.z, 0.f);
    EXPECT_LT(center.z, 1.f);
}

TEST(Wave20Switchyard_MissingArtLegacyHeadlessAndRecycledEntityFallBackCleanly)
{
    RelayHost h;
    h.Stage();
    const auto fan = relayModels / "turbine.mtl";
    ASSERT_TRUE(fs::remove(fan));
    h.Start();
    h.Fallback();
    h.game.OnUnload();
    fs::copy_file(h.project / fan, fan);
    ASSERT_TRUE(fs::remove(relayAtlas));
    h.Start();
    h.Fallback();
    h.game.OnUnload();
    fs::copy_file(h.project / relayAtlas, relayAtlas);
    h.context.headless = true;
    h.Start();
    h.Fallback();
    h.game.OnUnload();
    h.context.headless = false;
    h.Start();
    h.game.OnUpdate(.2f);
    const auto fanId = h.Find("Razor Port Fan");
    ASSERT_TRUE(fanId != entt::null);
    h.world.DestroyEntity(fanId);
    const auto replacement = h.world.CreateEntity("Other session");
    h.game.OnUpdate(.01f);
    h.Fallback();
    EXPECT_NEAR(h.Part<Transform>("Switchyard Local").position.z, -1.2f, .001f);
    h.game.OnUnload();
    EXPECT_TRUE(h.world.GetRegistry().valid(replacement));
    fs::copy_file(h.repo / "Tests/Fixtures/TopDownStarter/SkirmishBeforeSwitchyard.sparkscene", "Startup.sparkscene",
                  fs::copy_options::overwrite_existing);
    h.Start();
    h.Fallback();
    EXPECT_NEAR(h.game.GetState().cameraZ, -12.f, .001f);
    EXPECT_NEAR(h.game.GetState().playerZ, -4.f, .001f);
    ASSERT_TRUE(h.game.TryDash());
    EXPECT_NEAR(h.game.GetState().playerZ, -6.f, .001f);
}
