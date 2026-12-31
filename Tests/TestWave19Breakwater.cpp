/** @file TestWave19Breakwater.cpp @brief The actual FPSStarter module, session, ECS poses and shipped OBJ data. */
#include "TestFramework.h"
#include "Audio/AudioEngine.h"
#include "Core/EngineContext.h"
#include "Engine/ECS/Components.h"
#include "Graphics/GraphicsEngine.h"
#include "Graphics/OBJStaticMeshLoader.h"
#include "../Templates/FPSStarter/Source/GameModule.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>

namespace
{
    namespace fs = std::filesystem;
    constexpr auto kBody = "Gull 07 Frame";
    constexpr auto kSlide = "Gull 07 Slide";
    constexpr auto kPack = "Gull 07 Cassette";
    constexpr auto kStrip = "Gull 07 Charge";
    constexpr auto kSprite = "FPS HUD Weapon";
    constexpr auto kEye = "Main Camera";
    constexpr std::array kParts{kBody, kSlide, kPack, kStrip};
    const fs::path modelPath = "Assets/Models/Breakwater";

    struct RangeHost final : EngineContext
    {
        bool headless = false;
        bool IsHeadless() const override { return headless; }
    };

    struct RangeProject
    {
        fs::path source = fs::path(SPARK_TEST_SOURCE_DIR) / "Templates/FPSStarter";
        fs::path previous = fs::current_path();
        fs::path root = fs::temp_directory_path() /
                        ("spark-gull-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        bool created = false;
        World world;
        GraphicsEngine graphics; // No device or window required.
        RangeHost context;
        FPSStarterModule game;

        void Stage(bool angled = false)
        {
            created = fs::create_directory(root);
            ASSERT_TRUE(created);
            fs::create_directories(root / modelPath);
            for (const auto* stem : {"gull_frame", "gull_slide", "gull_pack", "gull_charge"})
            {
                for (const auto* suffix : {".obj", ".mtl"})
                {
                    const auto path = modelPath / (std::string(stem) + suffix);
                    ASSERT_TRUE(fs::copy_file(source / path, root / path));
                }
            }
            std::ifstream scene(source / "Scenes/Arena.sparkscene", std::ios::binary);
            ASSERT_TRUE(scene.good());
            std::string data{std::istreambuf_iterator<char>(scene), std::istreambuf_iterator<char>()};
            if (angled)
            {
                const auto camera = data.find("\"Main Camera\"");
                ASSERT_TRUE(camera != std::string::npos);
                const auto rotation = data.rfind("\"rotation\"", camera);
                ASSERT_TRUE(rotation != std::string::npos);
                const auto start = data.find('"', rotation + 10);
                ASSERT_TRUE(start != std::string::npos);
                const auto end = data.find('"', start + 1);
                ASSERT_TRUE(end != std::string::npos);
                data.replace(start + 1, end - start - 1, "23.000000,116.000000,0.000000");
            }
            // Exercise the installed project's startup candidate, without the optional HUD atlas.
            std::ofstream installed(root / "Startup.sparkscene", std::ios::binary);
            installed << data;
            installed.close();
            ASSERT_TRUE(installed.good());
            fs::current_path(root);
            context.SetWorld(&world);
            context.SetGraphics(&graphics);
        }

        void Start()
        {
            ASSERT_TRUE(game.OnLoad(&context));
            game.OnResize(1280, 720);
        }

        ~RangeProject()
        {
            game.OnUnload();
            context.SetGraphics(nullptr);
            context.SetWorld(nullptr);
            std::error_code ec;
            fs::current_path(previous, ec);
            if (created)
            {
                fs::remove_all(root, ec);
            }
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

        template <class T> const T& Get(std::string_view name)
        {
            const auto id = Find(name);
            ASSERT_TRUE(id != entt::null);
            const auto* item = world.GetComponent<T>(id);
            ASSERT_TRUE(item != nullptr);
            return *item;
        }

        void CheckFallback()
        {
            for (const auto* name : kParts)
            {
                EXPECT_TRUE(Find(name) == entt::null);
            }
            EXPECT_TRUE(Get<SpriteRenderer>(kSprite).visible);
            EXPECT_TRUE(Get<SpriteRenderer>("FPS HUD Crosshair").visible);
            EXPECT_TRUE(game.TryFire());
            game.OnUpdate(0.01f);
            EXPECT_NEAR(game.GetTargetState().health, 75.f, 0.001f);
            EXPECT_EQ(game.GetWeaponState().magazine, 7u);
        }
    };

    void CheckFit(RangeProject& project)
    {
        using namespace DirectX;
        using namespace Spark::Graphics::Detail;
        const auto& registry = project.world.GetRegistry();
        const auto view = XMMatrixInverse(nullptr, project.Get<Transform>(kEye).GetWorldMatrix(registry));
        const auto sprite = project.Get<Transform>("FPS HUD Crosshair").GetWorldMatrix(registry) * view;
        const float hudDepth = XMVectorGetZ(XMVector3TransformCoord(XMVectorSet(0, 0, 0, 1), sprite));
        EXPECT_GT(hudDepth, project.Get<Camera>(kEye).nearPlane);

        // Inspect production geometry after the actual ECS scale and rotation. Everything must
        // stay behind the HUD, below the aim lane and within the 30 cm controller + 8 cm skin.
        for (const auto* name : kParts)
        {
            const auto& renderer = project.Get<MeshRenderer>(name);
            EXPECT_TRUE(renderer.visible);
            OBJStaticMeshData mesh;
            std::string error;
            ASSERT_TRUE(LoadOBJStaticMesh(renderer.meshPath, mesh, error));
            ASSERT_FALSE(mesh.vertices.empty());
            ASSERT_FALSE(mesh.submeshes.empty());
            EXPECT_TRUE(std::all_of(mesh.submeshes.begin(), mesh.submeshes.end(),
                                    [](const auto& m) { return m.materialId >= 0 && m.indexCount > 0; }));
            if (std::string_view(name) != kStrip)
            {
                EXPECT_TRUE(std::any_of(mesh.submeshes.begin(), mesh.submeshes.end(),
                                        [](const auto& m) { return m.diffuseColor[0] < 0.4f; }));
            }

            const auto pose = project.Get<Transform>(name).GetWorldMatrix(registry) * view;
            float minDepth = 10.f, minSlope = 10.f, maxDistance = 0.f;
            const bool valid = std::all_of(
                mesh.vertices.begin(), mesh.vertices.end(),
                [&](const auto& vertex)
                {
                    const auto& p = vertex.position;
                    XMFLOAT3 eye{};
                    XMStoreFloat3(&eye, XMVector3TransformCoord(XMVectorSet(p[0], p[1], p[2], 1.f), pose));
                    if (!std::isfinite(eye.x) || !std::isfinite(eye.y) || !std::isfinite(eye.z) || eye.z <= 0.f)
                    {
                        return false;
                    }
                    minDepth = std::min(minDepth, eye.z);
                    minSlope = std::min(minSlope, -eye.y / eye.z);
                    maxDistance = std::max(maxDistance, std::hypot(eye.x, eye.y, eye.z));
                    return true;
                });
            ASSERT_TRUE(valid);
            EXPECT_GT(minDepth, hudDepth + .005f);
            EXPECT_GT(minSlope, .07f);
            EXPECT_LT(maxDistance, .38f);
        }
    }
} // namespace

TEST(Wave19Breakwater_CameraSpaceKeepsEveryPartClearOfAimAndHud)
{
    RangeProject p;
    p.Stage(true);
    p.Start();
    const auto& eye = p.Get<Transform>(kEye);
    EXPECT_NEAR(eye.rotation.x, 23.f, .001f);
    EXPECT_NEAR(eye.rotation.y, 116.f, .001f);
    CheckFit(p);
    ASSERT_TRUE(p.game.TryFire(false));
    p.game.OnResize(1280, 720); // Sample full kick before any simulation time elapses.
    CheckFit(p);
    p.game.OnResize(960, 720);
    CheckFit(p);
    p.game.OnResize(1280, 720);
    ASSERT_TRUE(p.game.BeginReload());
    p.game.OnUpdate(.5f);
    CheckFit(p);
    EXPECT_NEAR(p.Get<Transform>(kEye).rotation.x, 23.f, .001f);
    EXPECT_NEAR(p.Get<Transform>(kEye).rotation.y, 116.f, .001f);
}

TEST(Wave19Breakwater_ShotFeedbackMagLockAndMovingCassetteFollowTheWeapon)
{
    ::AudioEngine audio;
    Spark::Detail::InitializeHeadlessAudioPoolForTesting(audio, 16);
    RangeProject p;
    p.Stage();
    const fs::path cues = "Assets/Audio/Showcase";
    fs::create_directories(cues);
    for (const auto* file : {"shot.wav", "reload.wav"})
    {
        ASSERT_TRUE(fs::copy_file(p.source / cues / file, cues / file));
    }
    p.context.SetAudio(&audio);
    p.Start();
    EXPECT_EQ(audio.GetActiveSourceCount(), std::size_t{0});
    const float launch = p.Get<Transform>("Spotter Hull").position.x;
    const float target = p.Get<Transform>("Damageable Target").position.z;
    EXPECT_GT(p.Get<MeshRenderer>("Spotter Eye").baseColorTint.z, .9f);
    EXPECT_NEAR(p.Get<MeshRenderer>("Damageable Target").emissive, 0.f, .001f);
    EXPECT_FALSE(p.Get<SpriteRenderer>(kSprite).visible);
    const float rest = p.Get<Transform>(kSlide).position.z;
    const float seated = p.Get<Transform>(kPack).position.x;
    EXPECT_NEAR(p.Get<Transform>(kStrip).scale.x, 1.f, .001f);
    EXPECT_GT(p.Get<MeshRenderer>(kStrip).baseColorTint.z, .9f);

    ASSERT_TRUE(p.game.TryFire());
    const auto shotVoices = audio.GetActiveSourceCount();
#ifdef _WIN32
    EXPECT_EQ(shotVoices, std::size_t{1});
#endif
    ASSERT_FALSE(p.game.TryFire());
    EXPECT_EQ(audio.GetActiveSourceCount(), shotVoices);
    p.game.OnUpdate(.001f);
    EXPECT_GT(p.Get<MeshRenderer>(kSlide).emissive, .7f);
    EXPECT_GT(p.Get<MeshRenderer>("Damageable Target").emissive, .8f);
    EXPECT_LT(p.Get<MeshRenderer>("Spotter Eye").baseColorTint.z, .1f);
    EXPECT_LT(p.Get<Transform>(kBody).rotation.x, -4.f);
    EXPECT_LT(p.Get<Transform>(kSlide).position.z, rest - .015f);
    EXPECT_NEAR(p.Get<Transform>(kStrip).scale.x, 7.f / 8.f, .001f);
    EXPECT_LT(p.Get<MeshRenderer>(kStrip).baseColorTint.z, .1f);
    p.game.OnUpdate(.2f);
    EXPECT_GT(p.Get<Transform>("Spotter Hull").position.x, launch + .4f);
    EXPECT_NEAR(p.Get<Transform>("Damageable Target").position.z, target, .001f);
    EXPECT_LT(p.Get<MeshRenderer>(kSlide).emissive, .2f);
    for (unsigned rounds = 6;; --rounds)
    {
        ASSERT_TRUE(p.game.TryFire(false));
        p.game.OnUpdate(.001f);
        EXPECT_EQ(p.game.GetWeaponState().magazine, rounds);
        EXPECT_NEAR(p.Get<MeshRenderer>("Damageable Target").emissive, 0.f, .001f);
        EXPECT_GT(p.Get<MeshRenderer>("Spotter Eye").baseColorTint.z, .9f);
        EXPECT_GT(p.Get<MeshRenderer>(kStrip).baseColorTint.z, .9f);
        if (rounds == 0)
        {
            break;
        }
        EXPECT_NEAR(p.Get<Transform>(kStrip).scale.x, static_cast<float>(rounds) / 8.f, .001f);
        p.game.OnUpdate(.2f);
    }
    p.game.OnUpdate(.25f);
    EXPECT_FALSE(p.Get<MeshRenderer>(kStrip).visible);
    EXPECT_LT(p.Get<Transform>(kSlide).position.z, rest - .01f);
    EXPECT_FALSE(p.game.TryFire());
    EXPECT_NEAR(p.game.GetTargetState().health, 75.f, .001f);
#ifdef _WIN32
    // The device-free pool retains each shot until unload, including misses.
    EXPECT_EQ(audio.GetActiveSourceCount(), std::size_t{8});
#endif
    ASSERT_TRUE(p.game.BeginReload());
    const auto reloadVoices = audio.GetActiveSourceCount();
#ifdef _WIN32
    EXPECT_EQ(reloadVoices, std::size_t{9});
#endif
    ASSERT_FALSE(p.game.BeginReload());
    EXPECT_EQ(audio.GetActiveSourceCount(), reloadVoices);
    p.game.OnUpdate(.5f);
    EXPECT_LT(p.Get<Transform>(kPack).position.x, seated - .03f);
    EXPECT_GT(p.Get<Transform>(kBody).rotation.z, 18.f);
    EXPECT_TRUE(p.Get<SpriteRenderer>("FPS HUD Reload").visible);
    p.game.OnUpdate(.5f);
    EXPECT_NEAR(p.Get<Transform>(kSlide).position.z, rest, .001f);
    EXPECT_NEAR(p.Get<Transform>(kPack).position.x, seated, .001f);
    EXPECT_TRUE(p.Get<MeshRenderer>(kStrip).visible);
    EXPECT_NEAR(p.Get<Transform>(kStrip).scale.x, 1.f, .001f);
    EXPECT_EQ(p.game.GetWeaponState().reserve, 16u);
    p.game.ResetRound();
    EXPECT_NEAR(p.Get<Transform>("Spotter Hull").position.x, launch, .001f);
    p.game.OnUnload();
    EXPECT_EQ(audio.GetActiveSourceCount(), std::size_t{0});
    p.context.SetAudio(nullptr);
}


TEST(Wave19Breakwater_TourResizeDeathAndLostPartRespectSessionOwnership)
{
    RangeProject p;
    p.Stage();
    const auto host = p.world.CreateEntity("Unrelated host marker");
    p.Start();
    ASSERT_TRUE(p.game.TryFire(false));
    p.game.OnUpdate(.05f);
    const auto count = p.world.GetEntityCount();
    const auto shot = p.Get<Transform>(kSlide).position.z;
    const float patrol = p.Get<Transform>("Spotter Hull").position.x;
    ASSERT_TRUE(p.game.SelectShowcaseView(1));
    p.game.OnResize(960, 720);
    p.game.OnUpdate(.25f);
    for (const auto* name : kParts)
    {
        EXPECT_FALSE(p.Get<MeshRenderer>(name).visible);
    }
    EXPECT_FALSE(p.Get<SpriteRenderer>(kSprite).visible);
    EXPECT_FALSE(p.Get<SpriteRenderer>("FPS HUD Crosshair").visible);
    EXPECT_FALSE(p.Get<SpriteRenderer>("FPS HUD Ammo Background").visible);
    p.game.OnResize(1280, 720);
    ASSERT_TRUE(p.game.SelectShowcaseView(0));
    EXPECT_EQ(p.world.GetEntityCount(), count);
    EXPECT_TRUE(p.Get<SpriteRenderer>("FPS HUD Crosshair").visible);
    EXPECT_FALSE(p.Get<SpriteRenderer>("FPS HUD Reload").visible);
    EXPECT_NEAR(p.Get<Transform>(kSlide).position.z, shot, .0001f);
    EXPECT_NEAR(p.Get<Transform>("Spotter Hull").position.x, patrol, .0001f);
    p.game.OnResize(360, 720);
    for (const auto* name : kParts)
    {
        EXPECT_FALSE(p.Get<MeshRenderer>(name).visible);
    }
    EXPECT_TRUE(p.Get<SpriteRenderer>(kSprite).visible);
    p.game.OnResize(1280, 720);
    EXPECT_FALSE(p.Get<SpriteRenderer>(kSprite).visible);
    for (const auto* name : kParts)
    {
        EXPECT_TRUE(p.Get<MeshRenderer>(name).visible);
    }
    p.game.DamagePlayer(100.f);
    p.game.OnUpdate(.01f);
    EXPECT_FALSE(p.Get<MeshRenderer>(kBody).visible);
    EXPECT_FALSE(p.Get<SpriteRenderer>(kSprite).visible);
    p.game.OnUpdate(2.f);
    EXPECT_TRUE(p.Get<MeshRenderer>(kBody).visible);
    EXPECT_NEAR(p.Get<Transform>(kStrip).scale.x, 1.f, .001f);

    // A host can remove one owned part between updates. Retire the kit, never a recycled handle.
    const auto id = p.Find(kPack);
    ASSERT_TRUE(id != entt::null);
    p.world.DestroyEntity(id);
    const auto replacement = p.world.CreateEntity("Host replacement");
    p.game.OnUpdate(.01f);
    p.CheckFallback();
    p.game.OnUnload();
    EXPECT_TRUE(p.world.GetRegistry().valid(host));
    EXPECT_TRUE(p.world.GetRegistry().valid(replacement));
    EXPECT_EQ(p.world.GetEntityCount(), 2u);
}

TEST(Wave19Breakwater_IncompleteProjectHeadlessAndLegacyScenesKeepTheSprite)
{
    RangeProject p;
    p.Stage();
    const auto model = modelPath / "gull_pack.obj";
    const auto material = modelPath / "gull_slide.mtl";
    ASSERT_TRUE(fs::remove(material));
    p.Start();
    p.CheckFallback();
    p.game.OnUnload();
    ASSERT_TRUE(fs::copy_file(p.source / material, material));
    std::ofstream(model, std::ios::trunc).close();
    ASSERT_TRUE(fs::file_size(model) == 0u);
    p.Start();
    p.CheckFallback();
    p.game.OnUnload();
    ASSERT_TRUE(fs::copy_file(p.source / model, model, fs::copy_options::overwrite_existing));
    p.context.headless = true;
    p.Start();
    EXPECT_TRUE(p.Find("Spotter Hull") == entt::null);
    p.CheckFallback();
    p.game.OnUnload();
    p.context.headless = false;
    p.Start();
    EXPECT_TRUE(p.Get<MeshRenderer>(kBody).visible);
    p.game.OnUnload();

    // The files alone cannot opt a pre-Breakwater arena into new camera geometry.
    std::ifstream old("Startup.sparkscene", std::ios::binary);
    std::string data{std::istreambuf_iterator<char>(old), std::istreambuf_iterator<char>()};
    old.close();
    const auto marker = data.find("\"Breakwater 07\"");
    ASSERT_TRUE(marker != std::string::npos);
    data.replace(marker, std::string_view("\"Breakwater 07\"").size(), "\"Legacy Harbor\"");
    std::ofstream legacy("Startup.sparkscene", std::ios::binary);
    legacy << data;
    legacy.close();
    ASSERT_TRUE(legacy.good());
    p.Start();
    EXPECT_TRUE(p.Find("Spotter Hull") == entt::null);
    p.CheckFallback();
}
