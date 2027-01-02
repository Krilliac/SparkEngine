/** @file TestWave21Ciderwake.cpp @brief Live SDK sessions with real inputs and asset readers, no rendering. */
#include "TestFramework.h"
#include "Audio/AudioEngine.h"
#include "Core/EngineContext.h"
#include "Engine/ECS/Components.h"
#include "Graphics/GraphicsEngine.h"
#include "Graphics/OBJStaticMeshLoader.h"
#include "Input/InputManager.h"
#include "Utils/GoldenImagePng.h"
#include "../Templates/RPGStarter/Source/GameModule.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <numbers>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>

namespace
{
    namespace fs = std::filesystem;
    constexpr auto fairModels = "Assets/Models/Ciderwake/Fair/";
    constexpr auto fairSheet = "Assets/Textures/Ciderwake/applebell.png";

    struct FairContext final : EngineContext
    {
        bool headless = false;
        bool IsHeadless() const override { return headless; }
    };

    struct FairHost
    {
        const fs::path project = fs::path(SPARK_TEST_SOURCE_DIR) / "Templates/RPGStarter";
        const fs::path previous = fs::current_path();
        fs::path scratch;
        World world;
        GraphicsEngine graphics;
        InputManager input;
        FairContext context;
        RPGStarterModule game;

        FairHost()
        {
            context.SetWorld(&world);
            context.SetGraphics(&graphics);
            context.SetInput(&input);
            fs::current_path(project);
        }

        ~FairHost()
        {
            game.OnUnload();
            context.SetInput(nullptr);
            context.SetGraphics(nullptr);
            context.SetWorld(nullptr);
            std::error_code ec;
            fs::current_path(previous, ec);
            if (!scratch.empty())
            {
                fs::remove_all(scratch, ec);
            }
        }
        FairHost(const FairHost&) = delete;
        FairHost& operator=(const FairHost&) = delete;

        void Stage()
        {
            const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
            auto temp = fs::temp_directory_path() / ("spark-applebell-" + std::to_string(stamp));
            ASSERT_TRUE(fs::create_directory(temp));
            scratch = temp;
            fs::create_directories(scratch / fairModels);
            fs::create_directories((scratch / fairSheet).parent_path());
            for (const auto& item : fs::directory_iterator(project / fairModels))
            {
                fs::copy_file(item.path(), scratch / fairModels / item.path().filename());
            }
            fs::copy_file(project / fairSheet, scratch / fairSheet);
            fs::copy_file(project / "Assets/rpg_runtime_sheet.png", scratch / "Assets/rpg_runtime_sheet.png");
            fs::copy_file(project / "Scenes/Village.sparkscene", scratch / "Startup.sparkscene");
            fs::current_path(scratch);
        }

        void Start()
        {
            ASSERT_TRUE(game.OnLoad(&context));
            game.OnResize(1280, 720);
        }

        EntityID Find(std::string_view name)
        {
            for (auto id : world.GetEntitiesWith<NameComponent>())
            {
                if (world.GetComponent<NameComponent>(id)->name == name)
                {
                    return id;
                }
            }
            return entt::null;
        }

        template <class T> const T& Part(std::string_view name)
        {
            const auto id = Find(name);
            if (id != entt::null)
            {
                if (const auto* p = world.GetComponent<T>(id))
                {
                    return *p;
                }
            }
            throw std::runtime_error("Missing Applebell component on " + std::string(name));
        }

        bool Visible(const char* label) { return Part<MeshRenderer>(label).visible; }
        const Transform& Pose(const char* label) { return Part<Transform>(label); }
        const SpriteRenderer& Sprite(const char* label) { return Part<SpriteRenderer>(label); }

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

        void ExpectClassic()
        {
            EXPECT_TRUE(Find("Pip Doublet") == entt::null && Find("Fair Action") == entt::null);
            EXPECT_TRUE(Find("Harvest Spark A") == entt::null);
            EXPECT_TRUE(Visible("Hero") && Visible("Village Merchant") && Visible("Village Elder"));
            EXPECT_TRUE(Sprite("RPG Health And XP HUD").visible);
            EXPECT_TRUE(Sprite("RPG Quest Objective HUD").visible);
        }

        struct Rect
        {
            float x, y, w, h;
        };

        Rect Project(const char* label, float width, float height)
        {
            using namespace DirectX;
            const auto& camera = Part<Camera>("Main Camera");
            const auto& entry = Sprite(label);
            const auto& pose = Pose(label);
            const auto& reg = world.GetRegistry();
            const auto view = XMMatrixInverse(nullptr, Pose("Main Camera").GetWorldMatrix(reg));
            XMFLOAT3 point{};
            XMStoreFloat3(&point, XMVector3TransformCoord(XMLoadFloat3(&pose.position), view));
            ASSERT_TRUE(point.z > camera.nearPlane && point.z < camera.farPlane);
            const float px = height / (2.f * point.z * std::tan(camera.fov * std::numbers::pi_v<float> / 360.f));
            const auto& uv = entry.sourceRect;
            const float w =
                pose.scale.x * px * (uv.z - uv.x) * static_cast<float>(entry.textureWidth) / entry.pixelsPerUnit;
            const float h =
                pose.scale.y * px * (uv.w - uv.y) * static_cast<float>(entry.textureHeight) / entry.pixelsPerUnit;
            return {.5f * (width - w) + px * point.x, .5f * (height - h) - px * point.y, w, h};
        }
    };

    std::size_t LoadTriangles(const fs::path& path)
    {
        Spark::Graphics::Detail::OBJStaticMeshData mesh;
        std::string error;
        ASSERT_TRUE(Spark::Graphics::Detail::LoadOBJStaticMesh(path, mesh, error));
        ASSERT_FALSE(mesh.indices.empty());
        ASSERT_FALSE(mesh.submeshes.empty());
        ASSERT_TRUE(std::all_of(mesh.submeshes.begin(), mesh.submeshes.end(),
                                [](const auto& m) { return m.materialId >= 0 && m.indexCount > 0; }));
        return mesh.indices.size() / 3;
    }
} // namespace

TEST(Wave21Ciderwake_ArticulatedCastPreservesOriginalGeometryAndMaterials)
{
    FairHost h;
    h.Start();
    EXPECT_FALSE(h.Visible("Hero") || h.Visible("Village Elder") || h.Visible("Village Merchant"));
    EXPECT_TRUE(h.Visible("Gate Sentinel") && h.Visible("Pip Doublet"));
    EXPECT_TRUE(h.Part<MeshRenderer>("Gate Sentinel").meshPath == "Assets/Models/Ciderwake/sentry.obj");
    std::set<std::string> used;
    for (const auto id : h.world.GetEntitiesWith<MeshRenderer>())
    {
        const auto& path = h.world.GetComponent<MeshRenderer>(id)->meshPath;
        if (path.starts_with(fairModels))
        {
            used.insert(path);
        }
    }
    std::size_t triangles = 0;
    for (const auto& path : used)
    {
        const auto n = LoadTriangles(path);
        const auto stem = fs::path(path).stem().string();
        if (stem != "bell" && stem != "windfall" && stem != "finial" && stem != "needle" && stem != "pulse")
        {
            triangles += n;
        }
    }
    std::size_t originals = 0;
    for (const auto* name : {"Hero", "Village Elder", "Training Warden", "Village Merchant", "Lost Relic"})
    {
        originals += LoadTriangles(h.Part<MeshRenderer>(name).meshPath);
    }
    EXPECT_EQ(used.size(), std::size_t{25});
    EXPECT_EQ(triangles, originals);
    std::uint32_t w = 0, height = 0;
    const auto pixels = Spark::GoldenPng::ReadRGBA(h.project / fairSheet, w, height);
    ASSERT_EQ(w, 1024u);
    ASSERT_EQ(height, 1024u);
    ASSERT_EQ(pixels.size(), std::size_t{4} * w * height);
    EXPECT_TRUE(h.Sprite("Fair Chapter").texturePath == fairSheet);
    EXPECT_EQ(h.Sprite("Pip Health").textureWidth, static_cast<int>(w));
}

TEST(Wave21Ciderwake_GaitUsesActualDisplacementAndTheSwingLegStaysAttached)
{
    using namespace DirectX;
    FairHost h;
    h.Start();
    const float apple = h.Pose("Trader Windfall").position.y;
    const float bell = h.Pose("Orchard Bell").rotation.z;
    for (int step = 0; step < 2; ++step)
    {
        h.game.Move(0, 1, .015f);
        h.game.OnUpdate(.015f);
        const auto& planted = h.Pose("Pip Left Boot");
        EXPECT_NEAR(planted.position.y, 0.f, .001f);
        EXPECT_NEAR(planted.position.z, -.057f, .001f);
        const auto& moving = h.Pose("Pip Right Boot");
        EXPECT_GT(moving.position.y, .08f);
        const auto& leg = h.Pose("Pip Right Leg");
        EXPECT_NEAR(leg.position.y, moving.position.y + .175f, .001f);
        EXPECT_NEAR(leg.position.z, moving.position.z, .001f);
        const auto hipSocket = XMVectorSet(-.0438f, std::hypot(.548f, .042f), 0, 1);
        XMFLOAT3 hip{};
        XMStoreFloat3(&hip, XMVector3TransformCoord(hipSocket, leg.GetWorldMatrix(h.world.GetRegistry())));
        const auto& body = h.Pose("Pip Doublet");
        EXPECT_NEAR(hip.x, body.position.x + .1022f, .001f);
        EXPECT_NEAR(hip.y, body.position.y + .723f, .001f);
        EXPECT_NEAR(hip.z, body.position.z + .015f, .001f);
    }
    h.game.OnUpdate(.25f);
    EXPECT_GT(h.Pose("Trader Windfall").position.y, apple + .4f);
    EXPECT_GT(std::abs(h.Pose("Orchard Bell").rotation.z - bell), 1.f);
    h.game.Move(-1, 0, 8.f);
    h.game.OnUpdate(.2f);
    const float blocked = h.game.GetState().x;
    h.game.Move(-1, 0, 1.f);
    h.game.OnUpdate(.2f);
    EXPECT_NEAR(h.game.GetState().x, blocked, .001f);
    EXPECT_NEAR(h.Pose("Pip Left Boot").position.y, 0.f, .001f);
    EXPECT_NEAR(h.Pose("Pip Right Boot").position.y, 0.f, .001f);
}


TEST(Wave21Ciderwake_QuestPromptsAndWeaponsFollowThePlayableKeyboardRoute)
{
    ::AudioEngine audio;
    Spark::Detail::InitializeHeadlessAudioPoolForTesting(audio, 8);
    FairHost h;
    h.context.SetAudio(&audio);
    h.Start();
    const auto action = [&] { return h.Sprite("Fair Action").sourceRect.y * 512.f; };
    EXPECT_NEAR(action(), 120.f, .001f);
    EXPECT_NEAR(h.Pose("Harvest Compass").rotation.y, std::atan2(2.4f, 1.5f) * 180.f / std::numbers::pi_v<float>,
                .001f);
    EXPECT_NEAR(h.Pose("Applebell Pin").position.x, 2.4f, .001f);
    EXPECT_TRUE(h.Visible("Harvest Spark A") && h.Visible("Harvest Spark E"));
    EXPECT_GT(h.Pose("Harvest Spark A").position.x, h.Pose("Harvest Star").position.x);
    h.Key('E');
    EXPECT_FALSE(h.game.GetState().dialogueOpen);
    h.Key('D');
    EXPECT_NEAR(action(), 145.f, .001f);
    EXPECT_TRUE(h.Visible("Oath Seal"));
    EXPECT_FALSE(h.Visible("Harvest Compass"));
    h.Key('E');
    EXPECT_TRUE(h.game.GetState().dialogueOpen);
    EXPECT_NEAR(action(), 320.f, .001f);
    EXPECT_FALSE(h.Visible("Applebell Pin"));
    h.Key('E');
    EXPECT_NEAR(h.Pose("Applebell Pin").position.x, -2.2f, .001f);
    EXPECT_NEAR(action(), 170.f, .001f);
    h.Key('A', 2);
    EXPECT_NEAR(action(), 195.f, .001f);
    EXPECT_EQ(audio.GetActiveSourceCount(), std::size_t{0});
    h.Key('E');
    EXPECT_TRUE(h.game.HasItem("Lost Relic"));
    EXPECT_FALSE(h.Visible("Harvest Star") || h.Visible("Star Reliquary"));
#ifdef _WIN32
    EXPECT_EQ(audio.GetActiveSourceCount(), std::size_t{1});
#endif
    EXPECT_TRUE(h.Visible("Harvest Spark A"));
    EXPECT_TRUE(h.Visible("Pip Star"));
    EXPECT_NEAR(h.Pose("Pip Star").position.x, -2.2f, .01f);
    EXPECT_GT(h.Pose("Pip Star").scale.x, .99f);
    EXPECT_NEAR(h.Pose("Applebell Pin").position.x, 4.6f, .001f);
    EXPECT_NEAR(action(), 220.f, .001f);
    h.Key(Spark::TemplateKey::Space);
    EXPECT_NEAR(h.game.GetState().enemyHealth, 60.f, .001f);
#ifdef _WIN32
    EXPECT_EQ(audio.GetActiveSourceCount(), std::size_t{1});
#endif
    EXPECT_GT(h.Pose("Pip Sword").rotation.x, -30.f);
    h.Key('D', 5);
    h.Key('W', 2);
    EXPECT_NEAR(action(), 245.f, .001f);
    EXPECT_NEAR(h.Pose("Pip Star").scale.x, .28f, .001f);
    EXPECT_NEAR(h.Pose("Pip Star").position.x, h.game.GetState().x, .001f);
    EXPECT_LT(h.Pose("Pip Star").position.z, h.game.GetState().z - .35f);
    EXPECT_NEAR(h.game.GetState().health, 90.f, .001f);
    EXPECT_FALSE(h.Visible("Harvest Spark A"));
    EXPECT_TRUE(h.Visible("Pip Impact"));
    EXPECT_GT(h.Pose("Warden Hammer").rotation.x, 50.f);
    h.Key(Spark::TemplateKey::Space);
    EXPECT_NEAR(h.game.GetState().enemyHealth, 40.f, .001f);
#ifdef _WIN32
    EXPECT_EQ(audio.GetActiveSourceCount(), std::size_t{2});
#endif
    EXPECT_TRUE(h.Visible("Harvest Spark A"));
    EXPECT_GT(h.Pose("Harvest Spark A").position.x, h.Pose("Training Warden").position.x);
    EXPECT_LT(h.Pose("Pip Sword").rotation.x, -65.f);
    EXPECT_NEAR(h.Project("Warden Health", 1280, 720).w, 108.f, .05f);
    EXPECT_NEAR(h.Project("Pip Health", 1280, 720).w, 111.6f, .05f);
    h.Key(Spark::TemplateKey::Space);
    h.Key(Spark::TemplateKey::Space);
    EXPECT_FALSE(h.Visible("Warden Hammer") || h.Visible("Warden Cuirass") || h.Sprite("Warden Health").visible);
#ifdef _WIN32
    EXPECT_EQ(audio.GetActiveSourceCount(), std::size_t{4});
#endif
    EXPECT_TRUE(h.Visible("Harvest Spark E"));
    h.Key('A');
    EXPECT_NEAR(action(), 270.f, .001f);
    h.Key('E');
    EXPECT_TRUE(h.game.IsRewardClaimed());
    EXPECT_TRUE(h.Visible("Harvest Spark A"));
    EXPECT_GT(h.Part<MeshRenderer>("Harvest Spark A").baseColorTint.x,
              h.Part<MeshRenderer>("Harvest Spark A").baseColorTint.z);
    EXPECT_FALSE(h.Visible("Pip Star"));
    EXPECT_EQ(h.game.GetState().gold, 50u);
    EXPECT_EQ(h.game.GetState().experience, 100u);
    h.Key('E');
    EXPECT_NEAR(action(), 370.f, .001f);
    EXPECT_FALSE(h.Visible("Applebell Pin") || h.Visible("Harvest Compass") || h.Visible("Oath Seal"));
    for (int i = 0; i < 17; ++i)
    {
        h.game.OnUpdate(.25f);
    }
    EXPECT_NEAR(action(), 295.f, .001f);
    EXPECT_FALSE(h.Visible("Harvest Spark A") || h.Visible("Harvest Spark E"));
#ifdef _WIN32
    EXPECT_EQ(audio.GetActiveSourceCount(), std::size_t{5});
#endif
    h.game.OnUnload();
    EXPECT_EQ(audio.GetActiveSourceCount(), std::size_t{0});
    h.context.SetAudio(nullptr);
}

TEST(Wave21Ciderwake_SpriteBoundsSurvivePortraitAndAnObstructedChaseCamera)
{
    FairHost h;
    h.Start();
    h.game.Move(0, 1, .775f);
    h.game.Move(1, 0, .6f);
    h.game.OnUpdate(.1f);
    const auto boom = h.Pose("Main Camera").position.z;
    EXPECT_GT(h.Pose("Main Camera").rotation.x, 40.f);
    for (int span : {320, 535, 536, 1280, 1920})
    {
        h.game.OnResize(span, 720);
        const float width = static_cast<float>(span);
        const auto left = h.Project("Pip Portrait", width, 720);
        const auto right = h.Project("Fair Journal", width, 720);
        EXPECT_GT(left.x, 0.f);
        EXPECT_LT(right.x + right.w, width);
        EXPECT_TRUE(left.x + left.w < right.x || left.y + left.h < right.y);
        EXPECT_LT(right.y + right.h, 192.f);
        const auto icon = h.Project("RPG Quest Objective HUD", width, 720);
        EXPECT_NEAR(icon.x + icon.w * .5f, right.x + 39.f, .05f);
        EXPECT_NEAR(icon.y + icon.h * .5f, right.y + 40.f, .05f);
        const auto action = h.Project("Fair Action", width, 720);
        EXPECT_GT(action.x, icon.x + icon.w);
        EXPECT_LT(action.x + action.w, right.x + right.w);
        EXPECT_LT(action.y + action.h, right.y + right.h);
        EXPECT_NEAR(h.Pose("Main Camera").position.z, boom, .001f);
    }
}

TEST(Wave21Ciderwake_RespawnReloadAndTourPreserveOwnershipAndResetTransientMotion)
{
    FairHost h;
    h.Stage();
    const auto outside = h.world.CreateEntity("Host light");
    h.Start();
    h.game.TalkToElder();
    h.game.CloseDialogue();
    ASSERT_TRUE(h.game.PickUpRelic());
    h.Key(Spark::TemplateKey::F5);
    ASSERT_TRUE(h.game.HasDiskSave());
    EXPECT_NEAR(h.Sprite("Fair Save").sourceRect.y * 512.f, 140.f, .001f);
    h.game.DamageHero(100.f);
    h.game.OnUpdate(.02f);
    EXPECT_FALSE(h.Visible("Pip Sword") || h.Visible("Pip Contact") || h.Visible("Applebell Pin"));
    EXPECT_NEAR(h.Sprite("Fair Action").sourceRect.y * 512.f, 345.f, .001f);
    h.Key('R');
    EXPECT_TRUE(h.Visible("Pip Doublet") && h.Visible("Warden Cuirass"));
    EXPECT_TRUE(h.Visible("Pip Star"));
    EXPECT_FALSE(h.Visible("Harvest Star") || h.Visible("Pip Impact"));
    h.Key('R');
    EXPECT_TRUE(h.Visible("Harvest Star"));
    h.game.OnUnload();
    h.Start();
    h.Key(Spark::TemplateKey::F9);
    EXPECT_TRUE(h.game.HasItem("Lost Relic"));
    EXPECT_FALSE(h.Visible("Harvest Spark A"));
    EXPECT_FALSE(h.Visible("Harvest Star") || h.Visible("Pip Impact"));
    const auto count = h.world.GetEntityCount();
    const float apple = h.Pose("Trader Windfall").position.y;
    for (std::size_t shot = 1; shot <= 3; ++shot)
    {
        ASSERT_TRUE(h.game.SelectShowcaseView(shot));
        h.game.OnUpdate(.25f);
        h.game.OnResize(960, 720);
        EXPECT_FALSE(h.Visible("Pip Doublet") || h.Visible("Trader Windfall") || h.Visible("Applebell Pin"));
        EXPECT_FALSE(h.Sprite("Fair Journal").visible || h.Sprite("RPG Quest Objective HUD").visible);
        EXPECT_TRUE(h.Visible("Village Merchant"));
    }
    ASSERT_TRUE(h.game.SelectShowcaseView(0));
    EXPECT_EQ(h.world.GetEntityCount(), count);
    EXPECT_TRUE(h.Sprite("Fair Journal").visible && h.Visible("Pip Doublet"));
    EXPECT_FALSE(h.Visible("Village Merchant") || h.Visible("Lost Relic"));
    EXPECT_NEAR(h.Pose("Trader Windfall").position.y, apple, .001f);
    h.context.headless = true;
    h.game.OnUpdate(.01f);
    EXPECT_TRUE(h.Visible("Hero") && !h.Visible("Pip Doublet"));
    EXPECT_TRUE(h.Sprite("RPG Health And XP HUD").visible && !h.Sprite("Pip Portrait").visible);
    h.context.headless = false;
    h.game.OnUpdate(.01f);
    EXPECT_FALSE(h.Visible("Hero") || h.Visible("Lost Relic"));
    EXPECT_TRUE(h.Visible("Pip Doublet"));
    const auto buckler = h.Find("Pip Buckler");
    ASSERT_TRUE(buckler != entt::null);
    h.world.DestroyEntity(buckler);
    const auto recycled = h.world.CreateEntity("Other scene");
    h.game.OnUpdate(.02f);
    h.ExpectClassic();
    EXPECT_FALSE(h.Visible("Lost Relic"));
    h.game.OnUnload();
    EXPECT_TRUE(h.world.GetRegistry().valid(outside));
    EXPECT_TRUE(h.world.GetRegistry().valid(recycled));
    EXPECT_EQ(h.world.GetEntityCount(), std::size_t{2});
}

TEST(Wave21Ciderwake_OptionalKitRequiresAllAssetsStockOptInAndGraphicalContext)
{
    FairHost h;
    h.Stage();
    const auto palette = fs::path(fairModels) / "greeting.mtl";
    ASSERT_TRUE(fs::remove(palette));
    h.Start();
    h.ExpectClassic();
    h.game.OnUnload();
    fs::copy_file(h.project / palette, palette);
    ASSERT_TRUE(fs::remove(fairSheet));
    h.Start();
    h.ExpectClassic();
    h.game.OnUnload();
    fs::copy_file(h.project / fairSheet, fairSheet);
    h.context.headless = true;
    h.Start();
    h.ExpectClassic();
    h.game.OnUnload();
    h.context.headless = false;
    std::ifstream file("Startup.sparkscene", std::ios::binary);
    std::string scene{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    file.close();
    const std::string optIn = "Applebell Hearth";
    const auto pos = scene.find(optIn);
    ASSERT_TRUE(pos != std::string::npos);
    scene.replace(pos, optIn.size(), "Village Hearth Light");
    std::ofstream old("Startup.sparkscene", std::ios::binary);
    old << scene;
    old.close();
    ASSERT_TRUE(old.good());
    h.Start();
    h.ExpectClassic();
    h.Key('D');
    h.Key('E');
    EXPECT_TRUE(h.game.GetState().dialogueOpen);
}
