// Gameplay and asset regressions for the actual MMOStarter frontier.
#include "TestFramework.h"
#include "Core/EngineContext.h"
#include "Engine/ECS/Components.h"
#include "Input/InputManager.h"
#include "Utils/GoldenImagePng.h"
#include "../Templates/MMOStarter/Source/GameModule.h"
#include <Spark/JsonUtils.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <locale>
#include <numbers>
#include <string_view>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace
{
    namespace fs = std::filesystem;
    const fs::path project = fs::path(SPARK_TEST_SOURCE_DIR) / "Templates" / "MMOStarter";

    struct Frontier
    {
        fs::path previous = fs::current_path();
        World world;
        InputManager input;
        EngineContext context;
        MMOStarterModule game;

        explicit Frontier(const fs::path& directory = project)
        {
            context.SetWorld(&world);
            context.SetInput(&input);
            fs::current_path(directory);
        }
        ~Frontier()
        {
            game.OnUnload();
            context.SetWorld(nullptr);
            std::error_code ec;
            fs::current_path(previous, ec);
        }
        template <class T> T& Find(const char* name)
        {
            for (auto id : world.GetEntitiesWith<NameComponent>())
            {
                if (world.GetComponent<NameComponent>(id)->name == name)
                {
                    T* value = world.GetComponent<T>(id);
                    ASSERT_TRUE(value != nullptr);
                    return *value;
                }
            }
            throw std::runtime_error(std::string("No frontier entity named ") + name);
        }
    };

    Spark::Json::Value ReadJson(const fs::path& path)
    {
        std::ifstream file(path, std::ios::binary);
        ASSERT_TRUE(file.good());
        const std::string data{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
        Spark::Json::JsonLimits limits;
        limits.rejectDuplicateKeys = true;
        Spark::Json::Value doc;
        ASSERT_TRUE(Spark::Json::ParseBounded(data, limits, &doc));
        return doc;
    }

    struct Vertex
    {
        float x, y, z;
    };
    std::vector<Vertex> Vertices(const std::string& path)
    {
        std::ifstream file(project / path);
        ASSERT_TRUE(file.good());
        std::vector<Vertex> points;
        std::string line;
        while (std::getline(file, line))
        {
            if (!line.starts_with("v "))
            {
                continue;
            }
            std::istringstream fields(line.substr(2));
            fields.imbue(std::locale::classic());
            Vertex v{};
            ASSERT_TRUE(static_cast<bool>(fields >> v.x >> v.y >> v.z));
            ASSERT_TRUE(std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z));
            points.push_back(v);
        }
        ASSERT_TRUE(file.eof() && !points.empty());
        return points;
    }
} // namespace

TEST(MmoLumenreach_F2CyclesOncePerPressThroughTheLiveSceneService)
{
    Frontier f;
    ASSERT_TRUE(f.game.OnLoad(&f.context));
    const auto& zones = f.game.GetShowcase().zones;
    const auto tick = [&]
    {
        f.input.Update();
        f.game.OnUpdate(1.f / 60.f);
    };
    tick();
    EXPECT_TRUE(f.game.GetShowcaseView() == nullptr);
    for (size_t i = 0; i <= zones.size(); ++i)
    {
        const auto* expected = i < zones.size() ? &zones[i] : nullptr;
        f.input.HandleMessage(WM_KEYDOWN, VK_F2, 0);
        tick();
        ASSERT_TRUE(f.game.GetShowcaseView() == expected);
        // Held and repeated keydown events cannot advance the tour.
        tick();
        f.input.HandleMessage(WM_KEYDOWN, VK_F2, 0);
        tick();
        EXPECT_TRUE(f.game.GetShowcaseView() == expected);
        f.input.HandleMessage(WM_KEYUP, VK_F2, 0);
        tick();
        EXPECT_TRUE(f.game.GetShowcaseView() == expected);
        EXPECT_EQ(f.world.GetEntityCount(), size_t{19} + (expected ? 2u : 0u));
    }
}

TEST(MmoLumenreach_LegacyWestRelayDoesNotInstallMarketCollision)
{
    Frontier f;
    auto* scene = f.context.GetTemplateSceneService();
    ASSERT_TRUE(scene != nullptr);
    const auto session = scene->OpenLiveWorldSession("MMOStarter");
    ASSERT_TRUE(session != Spark::InvalidTemplateSceneSession);
    const Spark::TemplateTransform anchor{-8, 0, 16, 0, 0, 0, 2.2f, 6, 2.2f};
    const auto legacy = scene->CreateMeshProp(session, "West Relay", "Assets/Models/frontier_relay.obj", anchor);
    ASSERT_TRUE(legacy != Spark::InvalidTemplateEntity);
    Lumenreach::Court court;
    // The original relay used this exact transform, but had no lantern across this path.
    const auto crosses = [&]
    {
        court.Bind(*scene, session);
        return court.Clear({-10.f, -3.5f}, {-7.f, -3.5f});
    };
    EXPECT_TRUE(crosses());
    const auto marker =
        scene->CreateMeshProp(session, "Lumenreach Guild Market", "Assets/Models/Lumenreach/guild_market.obj", anchor);
    ASSERT_TRUE(marker != Spark::InvalidTemplateEntity);
    EXPECT_FALSE(crosses());
    ASSERT_TRUE(scene->DestroyOwnedEntity(session, marker));
    EXPECT_TRUE(crosses());
    scene->CloseSession(session);
    EXPECT_EQ(f.world.GetEntityCount(), size_t{0});
}

TEST(MmoLumenreach_StartupSpawnsRecoverBeforeTheFirstFrameAndAfterReset)
{
    // Stage only scene data in a private project. The checked-in arena stays unchanged.
    struct Scratch
    {
        fs::path root =
            fs::temp_directory_path() /
            ("spark-lumenreach-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));

        Scratch()
        {
            if (!fs::create_directory(root))
            {
                throw std::runtime_error("Could not create temporary Lumenreach project");
            }
        }
        ~Scratch()
        {
            std::error_code ec;
            fs::remove_all(root, ec);
        }
    } scratch;

    auto doc = ReadJson(project / "Scenes/Frontier.sparkscene");
    auto& entities = doc["entities"];
    int moved = 0;
    for (size_t i = 0; i < entities.Size(); ++i)
    {
        const auto name = entities[i]["name"].AsString();
        if (name != "Local Player" && name != "Training Bot")
        {
            continue;
        }
        auto& components = entities[i]["components"];
        for (size_t j = 0; j < components.Size(); ++j)
        {
            if (components[j]["type"].AsString() == "Transform")
            {
                components[j]["fields"]["position"] = name == "Local Player" ? "0,0,7" : "-8.78,0,-3.5";
                ++moved;
            }
        }
    }
    ASSERT_EQ(moved, 2);
    std::ofstream scene(scratch.root / "Startup.sparkscene", std::ios::binary);
    scene << Spark::Json::Stringify(doc);
    scene.close();
    ASSERT_TRUE(scene.good());

    Frontier f(scratch.root);
    ASSERT_TRUE(f.game.OnLoad(&f.context));
    auto& player = f.Find<Transform>("Local Player");
    const auto& bot = f.Find<Transform>("Training Bot");
    const auto safe = player.position;
    EXPECT_GT(std::max(std::abs(safe.x), std::abs(safe.z - 7.f)), 3.25f);
    EXPECT_LT(std::hypot(safe.x, safe.z - 7.f), 4.f);
    EXPECT_GT(std::hypot(bot.position.x + 8.78f, bot.position.z + 3.5f), 1.2f);
    EXPECT_LT(std::hypot(bot.position.x + 8.78f, bot.position.z + 3.5f), 2.f);
    // Leave the recovered spawn through gameplay. Editing its transform would replace the spawn.
    f.input.HandleMessage(WM_KEYDOWN, 'A', 0);
    f.input.HandleMessage(WM_KEYDOWN, 'S', 0);
    f.game.OnUpdate(.25f);
    f.input.HandleMessage(WM_KEYUP, 'A', 0);
    f.input.HandleMessage(WM_KEYUP, 'S', 0);
    EXPECT_LT(player.position.x, safe.x - .9f);
    EXPECT_LT(player.position.z, safe.z - .9f);
    f.input.HandleMessage(WM_KEYDOWN, 'R', 0);
    f.input.Update();
    f.game.OnUpdate(1.f / 60.f);
    EXPECT_EQ(player.position.x, safe.x);
    EXPECT_EQ(player.position.z, safe.z);
}

TEST(MmoLumenreach_PlayerAndDroneEscapeAnOverlappingPlacement)
{
    Frontier f;
    ASSERT_TRUE(f.game.OnLoad(&f.context));
    auto& player = f.Find<Transform>("Local Player");
    auto& bot = f.Find<Transform>("Training Bot");
    player.position = {0.f, 0.f, 7.f};
    bot.position = {4.f, 0.f, 2.f};
    const auto outsideBeacon = [](const auto& p) { return std::max(std::abs(p.x), std::abs(p.z - 7.f)) > 3.25f; };
    f.game.OnUpdate(.016f);
    ASSERT_TRUE(outsideBeacon(player.position));
    const auto restored = player.position;
    f.game.OnUpdate(.016f);
    EXPECT_EQ(player.position.x, restored.x);
    EXPECT_EQ(player.position.z, restored.z);
    // The bot's path finder cannot use a blocked cell as its starting point.
    player.position = {-4.f, 0.f, 2.f};
    bot.position = {0.f, 0.f, 7.f};
    f.game.OnUpdate(.016f);
    ASSERT_TRUE(outsideBeacon(bot.position));
    const auto previous = bot.position;
    f.game.OnUpdate(.1f);
    EXPECT_GT(std::hypot(bot.position.x - previous.x, bot.position.z - previous.z), .20f);
}

TEST(MmoLumenreach_PlayerAndDroneFaceActualMotion)
{
    Frontier f;
    ASSERT_TRUE(f.game.OnLoad(&f.context));
    auto& player = f.Find<Transform>("Local Player");
    auto& bot = f.Find<Transform>("Training Bot");
    const auto start = bot.position;
    f.input.HandleMessage(WM_KEYDOWN, 'W', 0);
    f.game.OnUpdate(.25f);
    f.input.HandleMessage(WM_KEYUP, 'W', 0);
    EXPECT_NEAR(player.position.z, 3.5f, .001f);
    EXPECT_NEAR(std::abs(player.rotation.y), 180.f, .001f);
    const float yaw = bot.rotation.y * std::numbers::pi_v<float> / 180.f;
    // Both meshes face local -Z. The bot travels 2.5 metres per second.
    EXPECT_NEAR(bot.position.x - start.x, -std::sin(yaw) * .625f, .001f);
    EXPECT_NEAR(bot.position.z - start.z, -std::cos(yaw) * .625f, .001f);
    f.input.HandleMessage(WM_KEYDOWN, 'D', 0);
    f.game.OnUpdate(.1f);
    f.input.HandleMessage(WM_KEYUP, 'D', 0);
    EXPECT_NEAR(player.rotation.y, -90.f, .001f);
    f.game.OnUpdate(.1f);
    EXPECT_NEAR(player.rotation.y, -90.f, .001f);
}

TEST(MmoLumenreach_CaptureFromSpawnStopsOutsideThePedestalAndCanRestart)
{
    Frontier f;
    ASSERT_TRUE(f.game.OnLoad(&f.context));
    const auto& player = f.Find<Transform>("Local Player");
    const auto& beacon = f.Find<Transform>("Capture Point");
    f.input.HandleMessage(WM_KEYDOWN, 'E', 0);
    f.game.OnUpdate(.25f);
    EXPECT_EQ(f.game.GetState().captureProgress, 0.f);
    f.input.HandleMessage(WM_KEYUP, 'E', 0);
    // Approach down the west side and then turn directly into the pedestal.
    f.input.HandleMessage(WM_KEYDOWN, 'W', 0);
    for (int i = 0; i < 3; ++i)
    {
        f.game.OnUpdate(.25f);
    }
    f.input.HandleMessage(WM_KEYUP, 'W', 0);
    f.input.HandleMessage(WM_KEYDOWN, 'D', 0);
    for (int i = 0; i < 3; ++i)
    {
        f.game.OnUpdate(.25f);
    }
    f.input.HandleMessage(WM_KEYUP, 'D', 0);
    EXPECT_NEAR(player.position.z, 6.5f, .001f);
    EXPECT_NEAR(player.position.x, -3.251f, .002f);
    float radius = 0.f;
    for (const auto& v : Vertices(f.Find<MeshRenderer>("Capture Point").meshPath))
    {
        radius = std::max(radius, std::abs(v.x * beacon.scale.x));
    }
    EXPECT_GT(beacon.position.x - player.position.x, radius);
    f.input.HandleMessage(WM_KEYDOWN, 'E', 0);
    for (int i = 0; i < 20; ++i)
    {
        f.game.OnUpdate(.25f);
    }
    f.input.HandleMessage(WM_KEYUP, 'E', 0);
    EXPECT_TRUE(f.game.GetState().objectiveCaptured);
    EXPECT_TRUE(f.game.GetState().playerAlive);
    EXPECT_NEAR(f.Find<MeshRenderer>("Capture Point").emissive, .8f, .001f);
    f.input.HandleMessage(WM_KEYDOWN, 'R', 0);
    f.game.OnUpdate(.05f);
    EXPECT_FALSE(f.game.GetState().objectiveCaptured);
    EXPECT_NEAR(player.position.x, -4.f, .001f);
    EXPECT_NEAR(player.position.z, 2.f, .001f);
}

TEST(MmoLumenreach_RimSupportsTheLeadingFootAndCameraHeight)
{
    Frontier f;
    ASSERT_TRUE(f.game.OnLoad(&f.context));
    const auto& player = f.Find<Transform>("Local Player");
    const auto& camera = f.Find<Transform>("Main Camera");
    const auto& ring = f.Find<Transform>("West Objective Ring");
    f.input.HandleMessage(WM_KEYDOWN, 'W', 0);
    f.game.OnUpdate(.25f);
    f.game.OnUpdate(1.f / 6.f);
    EXPECT_NEAR(player.position.x, ring.position.x + 1.f, .001f);
    EXPECT_NEAR(player.position.z, ring.position.z, .001f);
    const float support = ring.position.y + .325f * ring.scale.y;
    EXPECT_NEAR(player.position.y, support, .001f);
    EXPECT_NEAR(camera.position.y, support + 8.f, .001f);
    // The low sightline passes over even the tallest ornament.
    float top = 0.f;
    for (const auto& vertex : Vertices(f.Find<MeshRenderer>("West Objective Ring").meshPath))
    {
        top = std::max(top, ring.position.y + vertex.y * ring.scale.y);
    }
    EXPECT_GT(player.position.y + .35f, top);
    f.game.OnUpdate(.25f);
    f.input.HandleMessage(WM_KEYUP, 'W', 0);
    EXPECT_NEAR(player.position.y, 0.f, .001f);
    EXPECT_NEAR(camera.position.y, 8.f, .001f);
}

TEST(MmoLumenreach_DronePathsAroundBeaconAndReachesMelee)
{
    Frontier f;
    ASSERT_TRUE(f.game.OnLoad(&f.context));
    auto& player = f.Find<Transform>("Local Player");
    auto& bot = f.Find<Transform>("Training Bot");
    player.position.z = 7.f;
    bot.position.z = 7.f;
    float detour = 0.f;
    for (int frame = 0; frame < 32; ++frame)
    {
        const auto start = bot.position;
        f.game.OnUpdate(.25f);
        const float lateral = std::abs(bot.position.z - 7.f);
        EXPECT_TRUE(std::abs(bot.position.x) >= 3.249f || lateral >= 3.249f);
        EXPECT_TRUE(std::hypot(bot.position.z - start.z, bot.position.x - start.x) <= .626f);
        detour = std::max(detour, lateral);
    }
    EXPECT_GT(detour, 3.249f);
    EXPECT_TRUE(std::hypot(bot.position.z - player.position.z, bot.position.x - player.position.x) <= 2.001f);
    EXPECT_LT(f.game.GetState().playerHealth, 100.f);
}

TEST(MmoLumenreach_LanternBlocksMeleeAndCameraDrawsIn)
{
    Frontier f;
    ASSERT_TRUE(f.game.OnLoad(&f.context));
    auto& player = f.Find<Transform>("Local Player");
    auto& bot = f.Find<Transform>("Training Bot");
    auto& camera = f.Find<Transform>("Main Camera");
    player.position = {-10.28f, 0.f, -3.5f};
    bot.position = {-7.28f, 0.f, -3.5f};
    f.input.HandleMessage(WM_KEYDOWN, Spark::TemplateKey::Space, 0);
    f.game.OnUpdate(.05f);
    EXPECT_NEAR(f.game.GetState().botHealth, 75.f, .001f);
    f.input.HandleMessage(WM_KEYUP, Spark::TemplateKey::Space, 0);
    f.game.OnUpdate(.05f);
    bot.position = {-10.28f, 0.f, -1.9f};
    f.input.HandleMessage(WM_KEYDOWN, Spark::TemplateKey::Space, 0);
    f.game.OnUpdate(.05f);
    EXPECT_NEAR(f.game.GetState().botHealth, 50.f, .001f);
    f.input.HandleMessage(WM_KEYUP, Spark::TemplateKey::Space, 0);
    // Move the authored rig together so its (4, 8, -14) boom still crosses the lantern.
    player.position = {-9.f, 0.f, -1.f};
    camera.position = {-5.f, 8.f, -15.f};
    f.game.OnUpdate(.25f);
    // The lantern at (-8.78, -3.5) would block the unrestricted sightline.
    EXPECT_NEAR(camera.position.z, -4.76f, .02f);
    EXPECT_GT(camera.rotation.x, 50.f);
    EXPECT_NEAR(camera.position.y, 8.f, .001f);
    // Walk clear without resetting the camera boom through an authored spawn edit.
    f.input.HandleMessage(WM_KEYDOWN, 'D', 0);
    f.game.OnUpdate(.1f);
    f.input.HandleMessage(WM_KEYUP, 'D', 0);
    EXPECT_NEAR(player.position.x, -8.4f, .001f);
    EXPECT_GT(camera.position.z, player.position.z - 14.f);
    EXPECT_GT(camera.rotation.x, 24.f);
    for (int i = 0; i < 4; ++i)
    {
        f.game.OnUpdate(.25f);
    }
    EXPECT_NEAR(camera.position.x, player.position.x + 4.f, .001f);
    EXPECT_NEAR(camera.position.z, player.position.z - 14.f, .001f);
    EXPECT_NEAR(camera.rotation.x, 24.f, .001f);
}

TEST(MmoLumenreach_TourRemovesRoamingOccludersAndRespectsDefeat)
{
    Frontier f;
    ASSERT_TRUE(f.game.OnLoad(&f.context));
    const auto& zones = MMOStarterModule::GetShowcase().zones;
    // Walked actors can stand at either showcase prop. Neither can obscure the lens.
    f.Find<Transform>("Local Player").position = {-5.35f, 0.f, -2.25f};
    for (size_t index = 1; index <= zones.size(); ++index)
    {
        const auto& zone = zones[index - 1];
        ASSERT_TRUE(f.game.SelectShowcaseView(index));
        EXPECT_EQ(f.world.GetEntityCount(), size_t{21});
        EXPECT_FALSE(f.Find<MeshRenderer>("Local Player").visible);
        EXPECT_FALSE(f.Find<MeshRenderer>("Training Bot").visible);
        for (const auto& prop : zone.props)
        {
            const auto& mesh = f.Find<MeshRenderer>(std::string(prop.name).c_str());
            EXPECT_TRUE(mesh.visible);
            EXPECT_TRUE(mesh.meshPath == prop.mesh);
            EXPECT_TRUE(mesh.meshPath.starts_with("Assets/Models/Lumenreach/"));
            EXPECT_TRUE(fs::is_regular_file(project / mesh.meshPath));
            // The notice boards are behind the new survey and repair stops.
            EXPECT_LT(prop.pose.posZ, -1.f);
        }
        for (int i = 0; i < 8; ++i)
        {
            f.game.OnUpdate(.25f);
        }
        EXPECT_TRUE(f.game.GetShowcaseCamera().has_value());
    }
    ASSERT_TRUE(f.game.SelectShowcaseView(0));
    EXPECT_EQ(f.world.GetEntityCount(), size_t{19});
    EXPECT_TRUE(f.Find<MeshRenderer>("Local Player").visible);
    EXPECT_TRUE(f.Find<MeshRenderer>("Training Bot").visible);
    for (int i = 0; i < 3; ++i)
    {
        ASSERT_TRUE(f.game.AttackBot());
    }
    f.game.OnUpdate(.05f);
    const float remaining = f.game.GetState().botRespawnRemaining;
    ASSERT_TRUE(f.game.SelectShowcaseView(1));
    f.game.OnUpdate(5.f);
    ASSERT_TRUE(f.game.SelectShowcaseView(0));
    EXPECT_NEAR(f.game.GetState().botRespawnRemaining, remaining, .001f);
    EXPECT_FALSE(f.Find<MeshRenderer>("Training Bot").visible);
    f.game.OnUpdate(4.f);
    EXPECT_TRUE(f.Find<MeshRenderer>("Training Bot").visible);
}

TEST(MmoLumenreach_PortalApertureMovesWithRelayAndUsesAtlas)
{
    Frontier f;
    ASSERT_TRUE(f.game.OnLoad(&f.context));
    const auto& gate = f.Find<MeshRenderer>("Frontier Relay");
    const auto& sky = f.Find<MeshRenderer>("East Relay");
    EXPECT_TRUE(gate.meshPath.ends_with("/aether_gate.obj"));
    EXPECT_TRUE(sky.meshPath.ends_with("/northern_sky.obj"));
    EXPECT_TRUE(gate.materialPath.ends_with("/aurora.json"));
    EXPECT_EQ(gate.materialPath, sky.materialPath);
    EXPECT_TRUE(f.Find<MeshRenderer>("Ground").materialPath.ends_with("/royal_court.json"));
    const auto aperture = [](const std::string& path)
    {
        std::ifstream file(project / path);
        ASSERT_TRUE(file.good());
        bool inAperture = false;
        std::string line;
        size_t faces = 0;
        while (std::getline(file, line))
        {
            if (line.starts_with("o "))
            {
                inAperture = line == "o Starwell";
            }
            if (inAperture && line.starts_with("f "))
            {
                ++faces;
            }
        }
        return faces;
    };
    EXPECT_EQ(aperture(gate.meshPath), size_t{80});
    EXPECT_EQ(aperture(sky.meshPath), size_t{0});
    const auto material = ReadJson(project / gate.materialPath);
    uint32_t width{}, height{};
    const auto pixels = Spark::GoldenPng::ReadRGBA(project / material["albedo"].AsString(), width, height);
    ASSERT_EQ(width, 4096u);
    ASSERT_EQ(height, 1408u);
    ASSERT_EQ(pixels.size(), size_t{4} * width * height);
    // Bound albedo replaces the gate's MTL colours. Verify both tiny UV swatches.
    const size_t gold = 4u * (951u * width + 1314u), aqua = 4u * (951u * width + 258u);
    EXPECT_GT(pixels[gold], 220u);
    EXPECT_LT(pixels[gold + 2], 95u);
    EXPECT_LT(pixels[aqua], 40u);
    EXPECT_GT(pixels[aqua + 2], 180u);
}

TEST(MmoLumenreach_ManifestAndLockKeepHudAndCoverEveryLocalBinding)
{
    const auto manifest = ReadJson(project / "Assets/manifest.json");
    const auto lock = ReadJson(project.parent_path() / "assets.lock.json");
    const auto& rows = manifest["assets"];
    ASSERT_TRUE(rows.IsArray());
    std::set<std::string> files;
    for (size_t i = 0; i < rows.Size(); ++i)
    {
        const auto& row = rows[i];
        const auto relative = row["path"].AsString();
        ASSERT_TRUE(files.insert(relative).second);
        EXPECT_TRUE(fs::is_regular_file(project / "Assets" / relative));
        EXPECT_EQ(row["sha256"].AsString().size(), size_t{64});
        EXPECT_EQ(lock["assets"]["MMOStarter/Assets/" + relative].AsString(), row["sha256"].AsString());
    }
    for (const auto path :
         {"Models/astra.obj", "Models/astra.mtl", "Models/frontier_relay.obj", "Models/frontier_relay.mtl",
          "Models/training_bot.obj", "Models/training_bot.mtl", "Models/capture_beacon.obj",
          "Models/capture_beacon.mtl", "mmo_starter_atlas.png", "mmo_starter_runtime_sheet.png", "runtime_sheet.json"})
    {
        EXPECT_TRUE(files.contains(path));
    }
    const auto expectModel = [&](const std::string& path)
    {
        ASSERT_TRUE(path.starts_with("Assets/Models/Lumenreach/") && path.ends_with(".obj"));
        EXPECT_TRUE(files.contains(path.substr(7)));
        EXPECT_TRUE(files.contains(path.substr(7, path.size() - 11) + ".mtl"));
    };
    Frontier f;
    ASSERT_TRUE(f.game.OnLoad(&f.context));
    for (auto id : f.world.GetEntitiesWith<MeshRenderer>())
    {
        const auto& mesh = *f.world.GetComponent<MeshRenderer>(id);
        if (mesh.meshPath != "__spark_primitive_ground__.obj")
        {
            expectModel(mesh.meshPath);
        }
        if (!mesh.materialPath.empty())
        {
            ASSERT_TRUE(mesh.materialPath.starts_with("Assets/Materials/"));
            EXPECT_TRUE(files.contains(mesh.materialPath.substr(7)));
            const auto material = ReadJson(project / mesh.materialPath);
            const auto albedo = material["albedo"].AsString();
            ASSERT_TRUE(albedo.starts_with("Assets/Textures/Lumenreach/"));
            EXPECT_TRUE(files.contains(albedo.substr(7)));
            if (mesh.materialPath.ends_with("royal_court.json"))
            {
                const auto normal = material["normal"].AsString();
                ASSERT_TRUE(normal.starts_with("Assets/Textures/Lumenreach/"));
                EXPECT_TRUE(files.contains(normal.substr(7)));
            }
        }
    }
    for (const auto& zone : MMOStarterModule::GetShowcase().zones)
    {
        for (const auto& prop : zone.props)
        {
            expectModel(std::string(prop.mesh));
        }
    }
}
