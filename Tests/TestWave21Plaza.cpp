/** @file TestWave21Plaza.cpp @brief Plaza in real MMOStarter sessions, no display or device required. */
#include "TestFramework.h"
#include "Audio/AudioEngine.h"
#include "Core/EngineContext.h"
#include "Engine/ECS/Components.h"
#include "Graphics/GraphicsEngine.h"
#include "Graphics/OBJStaticMeshLoader.h"
#include "Input/InputManager.h"
#include "Utils/GoldenImagePng.h"
#include "../Templates/MMOStarter/Source/GameModule.h"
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
    const fs::path postModels = "Assets/Models/Lumenreach/Post";
    const fs::path postAtlas = "Assets/Textures/Lumenreach/post.png";

    struct PlazaContext final : EngineContext
    {
        bool headless = false;
        bool IsHeadless() const override { return headless; }
    };

    struct PlazaHost
    {
        const fs::path repo = fs::path(SPARK_TEST_SOURCE_DIR);
        const fs::path project = repo / "Templates/MMOStarter";
        const fs::path previous = fs::current_path();
        fs::path scratch;
        World world;
        GraphicsEngine graphics;
        InputManager input;
        PlazaContext context;
        MMOStarterModule game;

        PlazaHost()
        {
            context.SetWorld(&world);
            context.SetGraphics(&graphics);
            context.SetInput(&input);
            fs::current_path(project);
        }
        ~PlazaHost()
        {
            game.OnUnload();
            context.SetWorld(nullptr);
            context.SetGraphics(nullptr);
            context.SetInput(nullptr);
            std::error_code ec;
            fs::current_path(previous, ec);
            if (!scratch.empty())
            {
                fs::remove_all(scratch, ec);
            }
        }
        PlazaHost(const PlazaHost&) = delete;
        PlazaHost& operator=(const PlazaHost&) = delete;

        // A package-shaped project under temp with no fallback to another template root.
        void Stage()
        {
            const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
            const auto temp = fs::temp_directory_path() / ("spark-post-" + std::to_string(stamp));
            ASSERT_TRUE(fs::create_directory(temp));
            scratch = temp;
            fs::create_directories(scratch / postModels);
            fs::create_directories((scratch / postAtlas).parent_path());
            for (const auto& file : fs::directory_iterator(project / postModels))
            {
                fs::copy_file(file.path(), scratch / postModels / file.path().filename());
            }
            fs::copy_file(project / postAtlas, scratch / postAtlas);
            fs::copy_file(project / "Scenes/Frontier.sparkscene", scratch / "Startup.sparkscene");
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
        template <class T> T& Part(std::string_view label)
        {
            const auto id = Find(label);
            ASSERT_TRUE(id != entt::null);
            auto* data = world.GetComponent<T>(id);
            ASSERT_TRUE(data);
            return *data;
        }
        bool Visible(const char* name) { return Part<MeshRenderer>(name).visible; }
        bool Sprite(const char* name) { return Part<SpriteRenderer>(name).visible; }
        float Source(const char* name) { return Part<SpriteRenderer>(name).sourceRect.y * 512.f; }
        void Step(float dt)
        {
            input.Update();
            game.OnUpdate(dt);
        }
        void Press(unsigned key, float dt)
        {
            input.HandleMessage(WM_KEYDOWN, key, 0);
            Step(dt);
            input.HandleMessage(WM_KEYUP, key, 0);
            Step(.01f);
        }
        void Fallback()
        {
            EXPECT_TRUE(Find("Oriole") == entt::null && Find("Fen Right") == entt::null);
            EXPECT_TRUE(Find("Aether Crown") == entt::null && Find("Strike Arc") == entt::null);
            EXPECT_TRUE(Find("Beacon Panel") == entt::null && Find("Guild Vitals") == entt::null);
            EXPECT_TRUE(Visible("Local Player") && Visible("Training Bot"));
            EXPECT_TRUE(Sprite("MMO Faction HUD") && Sprite("MMO Objective HUD"));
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


TEST(Wave21Plaza_CourierHingesAndRoutesFollowTheOwnedActors)
{
    PlazaHost h;
    h.Start();
    EXPECT_EQ(h.game.GetOnlinePlayerCount(), 2u);
    EXPECT_FALSE(h.Sprite("MMO Faction HUD") || h.Sprite("MMO Objective HUD"));
    EXPECT_TRUE(h.Visible("Local Player") && h.Visible("Training Bot"));
    std::set<std::string> paths;
    for (const auto id : h.world.GetEntitiesWith<MeshRenderer>())
    {
        const auto& path = h.world.GetComponent<MeshRenderer>(id)->meshPath;
        if (path.starts_with("Assets/Models/Lumenreach/Post/"))
        {
            paths.insert(path);
        }
    }
    ASSERT_EQ(paths.size(), std::size_t{9});
    for (const auto& path : paths)
    {
        Spark::Graphics::Detail::OBJStaticMeshData data;
        std::string error;
        ASSERT_TRUE(Spark::Graphics::Detail::LoadOBJStaticMesh(path, data, error));
        ASSERT_FALSE(data.vertices.empty());
        ASSERT_FALSE(data.submeshes.empty());
        EXPECT_TRUE(std::all_of(data.submeshes.begin(), data.submeshes.end(),
                                [](const auto& part) { return part.materialId >= 0 && part.indexCount > 0; }));
    }
    const auto oldWing = h.Part<Transform>("Oriole Left").rotation.z;
    const auto oldX = h.Part<Transform>("Fen").position.x;
    h.Step(.12f);
    EXPECT_GT(std::abs(h.Part<Transform>("Oriole Left").rotation.z - oldWing), 15.f);
    EXPECT_GT(h.Part<Transform>("Fen").position.x, oldX + .05f);
    for (const std::string name : {"Oriole", "Thistle", "Fen"})
    {
        ASSERT_TRUE(h.Visible(name.c_str()));
        const auto& body = h.Part<Transform>(name);
        const auto& left = h.Part<Transform>(name + " Left");
        const auto& right = h.Part<Transform>(name + " Right");
        const auto& stamp = h.Part<Transform>(name + " Stamp");
        const float yaw = body.rotation.y * std::numbers::pi_v<float> / 180.f;
        const float hub = body.scale.x * .39f;
        EXPECT_NEAR(left.position.x, body.position.x - std::cos(yaw) * hub, .001f);
        EXPECT_NEAR(right.position.z, body.position.z - std::sin(yaw) * hub, .001f);
        EXPECT_NEAR(left.rotation.y, body.rotation.y, .001f);
        EXPECT_NEAR(left.rotation.z, -right.rotation.z, .001f);
        EXPECT_NEAR(stamp.position.z, body.position.z, .001f);
        EXPECT_GT(body.position.y, stamp.position.y + .65f);
    }
    // A player can walk through a visitor. Neither a floor stamp nor loose wings should remain.
    const auto fen = h.Part<Transform>("Fen").position;
    h.Part<Transform>("Local Player").position = {fen.x, 0, fen.z};
    h.Step(.01f);
    EXPECT_FALSE(h.Visible("Fen") || h.Visible("Fen Left") || h.Visible("Fen Right") || h.Visible("Fen Stamp"));
    EXPECT_NEAR(h.Part<Transform>("Local Player").position.z, fen.z, .001f);
    EXPECT_EQ(h.game.GetOnlinePlayerCount(), 2u);
}

TEST(Wave21Plaza_PostAcknowledgementPausesDuringF2AndExpiresOnce)
{
    PlazaHost h;
    const auto foreign = h.world.CreateEntity("A different session");
    h.Start();
    const auto count = h.world.GetEntityCount();
    ASSERT_FALSE(h.game.SubmitChat(" "));
    h.Step(.04f);
    EXPECT_FALSE(h.Visible("Guild Letter"));
    h.Press('T', .02f);
    ASSERT_EQ(h.game.GetChatLog().size(), std::size_t{1});
    EXPECT_TRUE(h.Visible("Guild Letter"));
    EXPECT_GT(h.Part<Transform>("Guild Letter").position.y, h.Part<Transform>("Local Player").scale.y);
    EXPECT_NEAR(h.Source("Training Prompt"), 176.f, .01f);
    const auto first = h.Part<Transform>("Oriole").position;
    const auto star = h.Part<Transform>("Azure Star").position;
    h.Press(VK_F2, .03f);
    ASSERT_TRUE(h.game.GetShowcaseView() != nullptr);
    h.Step(3.f);
    h.game.OnResize(640, 720);
    EXPECT_FALSE(h.Sprite("Guild Vitals") || h.Sprite("MMO Faction HUD") || h.Sprite("Beacon Panel"));
    EXPECT_FALSE(h.Visible("Guild Seal") || h.Visible("Guild Letter") || h.Visible("Oriole") ||
                 h.Visible("Thistle Left"));
    EXPECT_EQ(h.world.GetEntityCount(), count + 2u);
    EXPECT_FALSE(h.Visible("Aether Crown") || h.Visible("Azure Star") || h.Visible("Ember Tail"));
    ASSERT_TRUE(h.game.SelectShowcaseView(0));
    EXPECT_EQ(h.world.GetEntityCount(), count);
    EXPECT_NEAR(h.Part<Transform>("Oriole").position.x, first.x, .001f);
    EXPECT_TRUE(h.Visible("Aether Crown") && h.Visible("Azure Star") && h.Visible("Ember Tail"));
    EXPECT_NEAR(h.Part<Transform>("Azure Star").position.z, star.z, .001f);
    EXPECT_TRUE(h.Visible("Guild Letter") && h.Sprite("Beacon Panel") && h.Visible("Training Bot"));
    h.Step(1.9f);
    EXPECT_FALSE(h.Visible("Guild Letter"));
    for (int i = 0; i < 9; ++i)
    {
        ASSERT_TRUE(h.game.SubmitChat("A second delivery"));
    }
    h.Step(.05f);
    EXPECT_EQ(h.game.GetChatLog().size(), std::size_t{8});
    EXPECT_TRUE(h.Visible("Guild Letter"));
    h.Press('R', .04f);
    EXPECT_TRUE(h.game.GetChatLog().empty());
    EXPECT_FALSE(h.Visible("Guild Letter"));
    h.game.OnUnload();
    EXPECT_TRUE(h.world.GetRegistry().valid(foreign));
    EXPECT_EQ(h.world.GetEntityCount(), std::size_t{1});
}

TEST(Wave21Plaza_SealLightsFollowRealInputFactionAndRestart)
{
    ::AudioEngine audio;
    Spark::Detail::InitializeHeadlessAudioPoolForTesting(audio, 8);
    PlazaHost h;
    h.context.SetAudio(&audio);
    h.Start();
    EXPECT_NEAR(h.Source("Beacon Prompt"), 242.f, .01f);
    EXPECT_FALSE(h.Visible("Seal Light I") || h.Sprite("Beacon Progress"));
    const auto azure = h.Part<MeshRenderer>("Guild Seal").baseColorTint;
    const float crown = h.Part<Transform>("Aether Crown").scale.x;
    const float azureRed = h.Part<MeshRenderer>("Azure Star").baseColorTint.x;
    EXPECT_GT(h.Part<Transform>("Azure Star").scale.x, h.Part<Transform>("Azure Tail").scale.x);
    EXPECT_GT(h.Part<MeshRenderer>("Ember Star").baseColorTint.x, azureRed);
    h.Press('2', .02f);
    EXPECT_TRUE(h.game.GetState().faction == MMOStarterFaction::Ember);
    EXPECT_GT(h.Part<MeshRenderer>("Guild Seal").baseColorTint.x, azure.x);
    EXPECT_NEAR(h.Part<SpriteRenderer>("Guild Vitals").sourceRect.x, 216.f / 512.f, .0001f);
    h.input.HandleMessage(WM_KEYDOWN, 'W', 0);
    for (int i = 0; i < 3; ++i)
    {
        h.Step(.25f);
    }
    h.input.HandleMessage(WM_KEYUP, 'W', 0);
    EXPECT_NEAR(h.Source("Beacon Prompt"), 265.f, .01f);
    h.input.HandleMessage(WM_KEYDOWN, 'E', 0);
    for (int i = 0; i < 5; ++i)
    {
        h.Step(.25f);
    }
    EXPECT_NEAR(h.game.GetState().captureProgress, 25.f, .001f);
    EXPECT_NEAR(h.Source("Beacon Prompt"), 288.f, .01f);
    EXPECT_NEAR(h.Project("Beacon Progress", 1280, 720).w, 42.5f, .1f);
    EXPECT_NEAR(h.Source("Beacon Progress"), 285.f, .01f);
    EXPECT_TRUE(h.Visible("Seal Light I") && h.Visible("Seal Light II"));
    EXPECT_FALSE(h.Visible("Seal Light III"));
    EXPECT_EQ(audio.GetActiveSourceCount(), std::size_t{0});
    EXPECT_LT(h.Part<Transform>("Aether Crown").scale.x, crown);
    EXPECT_GT(h.Part<Transform>("Seal Light I").scale.x, h.Part<Transform>("Seal Light II").scale.x);
    h.input.HandleMessage(WM_KEYUP, 'E', 0);
    h.Step(.01f);
    EXPECT_NEAR(h.Source("Beacon Prompt"), 265.f, .01f);
    EXPECT_NEAR(h.game.GetState().captureProgress, 25.f, .001f);
    h.input.HandleMessage(WM_KEYDOWN, 'E', 0);
    for (int i = 0; i < 15; ++i)
    {
        h.Step(.25f);
    }
    h.input.HandleMessage(WM_KEYUP, 'E', 0);
    ASSERT_TRUE(h.game.GetState().objectiveCaptured);
    EXPECT_TRUE(h.Visible("Seal Light V"));
    EXPECT_FALSE(h.Visible("Strike Seal"));
    EXPECT_NEAR(h.Source("Beacon Prompt"), 311.f, .01f);
    EXPECT_NEAR(h.Project("Beacon Progress", 1280, 720).w, 170.f, .1f);
    EXPECT_GT(h.Part<MeshRenderer>("Azure Star").baseColorTint.x, azureRed);
    EXPECT_FALSE(h.game.AdvanceCapture(.25f));
    const auto voicesAtVictory = audio.GetActiveSourceCount();
    const float manaAtVictory = h.game.GetPlayerMana();
    const float healthAtVictory = h.game.GetState().botHealth;
    EXPECT_FALSE(h.game.AttackBot());
    EXPECT_EQ(h.game.GetState().botHealth, healthAtVictory);
    EXPECT_EQ(h.game.GetPlayerMana(), manaAtVictory);
    EXPECT_EQ(audio.GetActiveSourceCount(), voicesAtVictory);
    h.Step(.65f);
    EXPECT_GT(h.Part<Transform>("Aether Crown").scale.x, crown);
#ifdef _WIN32
    EXPECT_EQ(audio.GetActiveSourceCount(), std::size_t{1});
#endif
    h.Press('R', .05f);
    EXPECT_FALSE(h.Visible("Seal Light I") || h.Visible("Seal Light V") || h.Sprite("Beacon Progress"));
    EXPECT_TRUE(h.game.GetState().faction == MMOStarterFaction::Azure);
    EXPECT_NEAR(h.Source("Beacon Prompt"), 242.f, .01f);
    EXPECT_NEAR(h.Part<Transform>("Aether Crown").scale.x, crown, .001f);
    EXPECT_NEAR(h.Part<MeshRenderer>("Azure Star").baseColorTint.x, azureRed, .001f);
    h.game.OnUnload();
    EXPECT_EQ(audio.GetActiveSourceCount(), std::size_t{0});
    h.context.SetAudio(nullptr);
}

TEST(Wave21Plaza_StrikeRequiresClearanceAndMetersFollowRespawns)
{
    ::AudioEngine audio;
    Spark::Detail::InitializeHeadlessAudioPoolForTesting(audio, 8);
    PlazaHost h;
    h.context.SetAudio(&audio);
    h.Start();
    auto& player = h.Part<Transform>("Local Player");
    auto& bot = h.Part<Transform>("Training Bot");
    player.position = {-10.28f, 0, -3.5f};
    bot.position = {-7.28f, 0, -3.5f};
    h.game.OnResize(1280, 720);
    EXPECT_FALSE(h.Visible("Strike Seal"));
    EXPECT_NEAR(h.Source("Training Prompt"), 212.f, .01f);
    h.Press(Spark::TemplateKey::Space, .05f);
    EXPECT_NEAR(h.game.GetState().botHealth, 75.f, .001f);
    EXPECT_FALSE(h.Visible("Strike Arc"));
    EXPECT_EQ(audio.GetActiveSourceCount(), std::size_t{0});
    bot.position = {-10.28f, 0, -1.9f};
    h.game.OnResize(1280, 720);
    EXPECT_TRUE(h.Visible("Strike Seal"));
    EXPECT_NEAR(h.Source("Training Prompt"), 86.f, .01f);
    h.Press(Spark::TemplateKey::Space, .05f);
    EXPECT_NEAR(h.game.GetState().botHealth, 50.f, .001f);
    EXPECT_TRUE(h.Visible("Strike Arc"));
    EXPECT_GT(h.Part<Transform>("Strike Arc").position.z, player.position.z);
    EXPECT_LT(h.Part<Transform>("Strike Arc").position.z, bot.position.z);
#ifdef _WIN32
    EXPECT_EQ(audio.GetActiveSourceCount(), std::size_t{1});
#endif
    EXPECT_NEAR(h.Project("Training Health", 1280, 720).w, 108.f, .1f);
    EXPECT_NEAR(h.Project("Guild Mana", 1280, 720).w, h.game.GetPlayerMana(), .1f);
    EXPECT_LT(h.game.GetPlayerMana(), 95.f);
    EXPECT_GT(h.Part<MeshRenderer>("Strike Seal").emissive, .2f);
    h.Press(Spark::TemplateKey::Space, .05f);
    h.Press(Spark::TemplateKey::Space, .05f);
    ASSERT_FALSE(h.Visible("Training Bot"));
    EXPECT_TRUE(h.Visible("Strike Arc"));
#ifdef _WIN32
    EXPECT_EQ(audio.GetActiveSourceCount(), std::size_t{3});
#endif
    EXPECT_FALSE(h.Visible("Strike Seal"));
    EXPECT_NEAR(h.Source("Training Prompt"), 122.f, .01f);
    h.Step(1.f);
    EXPECT_FALSE(h.Visible("Strike Arc"));
    EXPECT_NEAR(h.Source("Training Health"), 300.f, .01f);
    EXPECT_NEAR(h.Project("Training Health", 1280, 720).w, 162.f * (1.f - h.game.GetState().botRespawnRemaining / 4.f),
                .1f);
    h.Step(3.f);
    EXPECT_TRUE(h.Visible("Training Bot"));
    EXPECT_NEAR(h.Source("Training Health"), 270.f, .01f);
    EXPECT_NEAR(h.Project("Training Health", 1280, 720).w, 162.f, .1f);
    h.game.DamagePlayer(100.f);
    h.Step(.01f);
    EXPECT_FALSE(h.Visible("Guild Seal") || h.Sprite("Guild Health") || h.Visible("Local Player"));
    EXPECT_NEAR(h.Source("Beacon Prompt"), 334.f, .01f);
    h.Step(3.f);
    EXPECT_TRUE(h.Visible("Local Player") && h.Visible("Guild Seal"));
    EXPECT_GT(h.game.GetState().spawnProtectionRemaining, 1.f);
    EXPECT_GT(h.Part<MeshRenderer>("Guild Seal").emissive, .2f);
    EXPECT_NEAR(h.Project("Guild Health", 1280, 720).w, 100.f, .1f);
    h.game.OnUnload();
    EXPECT_EQ(audio.GetActiveSourceCount(), std::size_t{0});
    h.context.SetAudio(nullptr);
}

TEST(Wave21Plaza_ScreenSpaceControlsPreserveReadableGapsAcrossBothLayouts)
{
    PlazaHost h;
    h.Start();
    std::uint32_t width{}, height{};
    const auto data = Spark::GoldenPng::ReadRGBA(h.project / postAtlas, width, height);
    ASSERT_EQ(width, 1024u);
    ASSERT_EQ(height, 1024u);
    ASSERT_EQ(data.size(), std::size_t{4} * width * height);
    for (const unsigned y : {576u, 636u})
    {
        int bars = 0;
        bool lit = false;
        for (unsigned x = 464; x < 804; ++x)
        {
            const auto offset = (y * width + x) * 4u;
            const bool on = data[offset + 3] && (data[offset] > 200 || data[offset + 1] > 200);
            if (!lit && on)
            {
                ++bars;
            }
            lit = on;
        }
        EXPECT_EQ(bars, 5);
    }
    for (const int span : {320, 640, 669, 670, 960, 1264, 1920})
    {
        h.game.OnResize(span, 720);
        const float w = static_cast<float>(span);
        const auto left = h.Project("Guild Vitals", w, 720);
        const auto mid = h.Project("Beacon Panel", w, 720);
        const auto right = h.Project("Training Panel", w, 720);
        const auto prompt = h.Project("Beacon Prompt", w, 720);
        EXPECT_GT(left.x, 0.f);
        EXPECT_LT(right.x + right.w, w);
        EXPECT_LT(left.x + left.w, right.x);
        EXPECT_NEAR(mid.x + mid.w * .5f, w * .5f, .1f);
        EXPECT_TRUE((left.x + left.w < mid.x && mid.x + mid.w < right.x) || mid.y + mid.h < left.y);
        EXPECT_GT(prompt.x, mid.x);
        EXPECT_LT(prompt.x + prompt.w, mid.x + mid.w);
        EXPECT_NEAR(720.f - Lumenreach::LanternPost::BottomInset(w, 720.f), mid.y, .1f);
    }
}

TEST(Wave21Plaza_PackageLossAuthorOptOutAndHeadlessDoNotChangeGameplay)
{
    PlazaHost h;
    h.Stage();
    const auto file = postModels / "right.mtl";
    ASSERT_TRUE(fs::remove(file));
    h.Start();
    h.Fallback();
    h.game.OnUnload();
    fs::copy_file(h.project / file, file);
    ASSERT_TRUE(fs::remove(postAtlas));
    h.Start();
    h.Fallback();
    h.game.OnUnload();
    fs::copy_file(h.project / postAtlas, postAtlas);
    h.context.headless = true;
    h.Start();
    h.Fallback();
    h.game.OnUnload();
    h.context.headless = false;
    h.Start();
    const auto wing = h.Find("Thistle Right");
    ASSERT_TRUE(wing != entt::null);
    h.world.DestroyEntity(wing);
    const auto replacement = h.world.CreateEntity("Host-owned after wing loss");
    h.Step(.01f);
    h.Fallback();
    ASSERT_TRUE(h.game.AdvanceCapture(1.25f));
    EXPECT_NEAR(h.game.GetState().captureProgress, 25.f, .001f);
    h.game.OnUnload();
    ASSERT_TRUE(h.world.GetRegistry().valid(replacement));
    const auto oldScene = [](std::string_view before, std::string_view after)
    {
        std::ifstream src("Startup.sparkscene", std::ios::binary);
        std::string scene{std::istreambuf_iterator<char>(src), std::istreambuf_iterator<char>()};
        src.close();
        const auto i = scene.find(before);
        ASSERT_TRUE(i != std::string::npos);
        scene.replace(i, before.size(), after);
        std::ofstream target("Startup.sparkscene", std::ios::binary);
        target << scene;
        target.close();
        ASSERT_TRUE(target.good());
    };
    oldScene("2.200000,6.000000,2.200000", "1.000000,1.000000,1.000000");
    h.Start();
    h.Fallback();
    h.game.OnUnload();
    fs::copy_file(h.project / "Scenes/Frontier.sparkscene", "Startup.sparkscene", fs::copy_options::overwrite_existing);
    oldScene("Lumenreach Guild Market", "West Relay");
    h.Start();
    h.Fallback();
}
