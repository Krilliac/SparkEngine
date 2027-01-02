// Gameplay and asset regressions for the actual FPSStarter arena.
#include "TestFramework.h"
#include "Core/EngineContext.h"
#include "Engine/ECS/Components.h"
#include "Input/InputManager.h"
#include "Utils/GoldenImagePng.h"
#include "../Templates/FPSStarter/Source/GameModule.h"
#include <Spark/JsonUtils.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <locale>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace
{
    namespace fs = std::filesystem;
    const fs::path project = fs::path(SPARK_TEST_SOURCE_DIR) / "Templates" / "FPSStarter";

    struct Arena
    {
        fs::path previous = fs::current_path();
        World world;
        InputManager input;
        EngineContext context;
        FPSStarterModule game;

        Arena()
        {
            context.SetWorld(&world);
            context.SetInput(&input);
            fs::current_path(project);
        }
        ~Arena()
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
            throw std::runtime_error(std::string("No arena entity named ") + name);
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

    std::vector<Breakwater::Vertex> Vertices(const std::string& path)
    {
        std::ifstream file(project / path);
        ASSERT_TRUE(file.good());
        std::vector<Breakwater::Vertex> points;
        std::string line;
        while (std::getline(file, line))
        {
            if (!line.starts_with("v "))
            {
                continue;
            }
            std::istringstream fields(line.substr(2));
            fields.imbue(std::locale::classic());
            Breakwater::Vertex v{};
            ASSERT_TRUE(static_cast<bool>(fields >> v.x >> v.y >> v.z));
            ASSERT_TRUE(std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z));
            points.push_back(v);
        }
        ASSERT_TRUE(file.eof() && !points.empty());
        return points;
    }
} // namespace

TEST(FpsBreakwater_F2CyclesOncePerPressThroughTheLiveSceneService)
{
    Arena f;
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
        EXPECT_EQ(f.world.GetEntityCount(), size_t{27} + (expected ? 2u : 0u));
    }
}

TEST(FpsBreakwater_LegacyPropNamesDoNotInstallRackCollision)
{
    Arena f;
    auto* scene = f.context.GetTemplateSceneService();
    ASSERT_TRUE(scene != nullptr);
    const auto session = scene->OpenLiveWorldSession("FPSStarter");
    ASSERT_TRUE(session != Spark::InvalidTemplateSceneSession);
    const Spark::TemplateTransform pose{0, 0, 0, 0, 0, 0, 1, 1, 1};
    const auto prop =
        scene->CreateMeshProp(session, "Training Rifle Display", "Assets/Models/training_rifle.obj", pose);
    ASSERT_TRUE(prop != Spark::InvalidTemplateEntity);
    Breakwater::Range range;
    const auto cross = [&]
    {
        range.Bind(*scene, session);
        Breakwater::Point velocity{0, 16};
        return range.Move({0, -2}, velocity, .25f, nullptr).z;
    };
    EXPECT_NEAR(cross(), 2.f, .001f);
    const auto marker =
        scene->CreateMeshProp(session, "Breakwater 07", "Assets/Models/Breakwater/breakwater.obj", pose);
    ASSERT_TRUE(marker != Spark::InvalidTemplateEntity);
    ASSERT_TRUE(scene->SetMeshPropAsset(session, prop, "Assets/Models/Breakwater/weapon_rack.obj"));
    EXPECT_NEAR(cross(), -.625f, .001f);
    ASSERT_TRUE(scene->DestroyOwnedEntity(session, marker));
    EXPECT_NEAR(cross(), 2.f, .001f);
    scene->CloseSession(session);
    EXPECT_EQ(f.world.GetEntityCount(), size_t{0});
}

TEST(FpsBreakwater_ActiveCaseStopsMovementUntilDestroyedAndReset)
{
    Arena arena;
    auto& game = arena.game;
    ASSERT_TRUE(game.OnLoad(&arena.context));
    auto& player = arena.Find<Transform>("Player");
    arena.input.HandleMessage(WM_KEYDOWN, 'W', 0);
    for (int frame = 0; frame < 7; ++frame)
    {
        game.OnUpdate(.25f);
    }
    // Center reaches the front of the case minus the player's radius and skin.
    EXPECT_NEAR(player.position.z, 5.62f, .001f);
    EXPECT_TRUE(game.IsTargetUnderCrosshair());
    for (int shot = 0; shot < 4; ++shot)
    {
        ASSERT_TRUE(game.TryFire(game.IsTargetUnderCrosshair()));
        game.OnUpdate(.25f);
    }
    EXPECT_TRUE(game.HasWonRound());
    EXPECT_FALSE(game.IsTargetUnderCrosshair());
    EXPECT_FALSE(arena.Find<MeshRenderer>("Damageable Target").visible);
    game.OnUpdate(.25f);
    EXPECT_GT(player.position.z, 8.f);
    game.ResetRound();
    EXPECT_NEAR(player.position.z, 0.f, .001f);
    EXPECT_TRUE(game.IsTargetUnderCrosshair());
    EXPECT_TRUE(arena.Find<MeshRenderer>("Damageable Target").visible);
}

TEST(FpsBreakwater_SweepSlidesAndStopsAtRotatedThinCover)
{
    Breakwater::Range range;
    range.Add("Left Midfield Cover", {2.f, 0.f, 0.f, 0.f, 90.f, 0.f, 3.8f, 2.f, 1.3f});
    Breakwater::Point velocity{20.f, 2.f};
    const auto stop = range.Move({0.f, 0.f}, velocity, .25f, nullptr);
    EXPECT_NEAR(stop.x, 2.f - .214f * 1.3f - .38f, .001f);
    EXPECT_NEAR(stop.z, .5f, .001f);
    EXPECT_NEAR(velocity.x, 0.f, .001f);
    EXPECT_NEAR(velocity.z, 2.f, .001f);
    velocity = {0.f, 0.f};
    const auto recovered = range.Move({2.f, 0.f}, velocity, .1f, nullptr);
    EXPECT_GT(std::abs(recovered.x - 2.f), .64f);
    velocity = {50.f, -50.f};
    const auto corner = range.Move({23.f, -23.f}, velocity, .25f, nullptr);
    EXPECT_EQ(corner.x, 24.f);
    EXPECT_EQ(corner.z, -24.f);
    EXPECT_EQ(velocity.x, 0.f);
    EXPECT_EQ(velocity.z, 0.f);
}

TEST(FpsBreakwater_TargetRayRequiresNearestUnoccludedSurface)
{
    Breakwater::Range range;
    range.Add("Command Cover", {0.f, 0.f, 13.f, 0.f, 0.f, 0.f, 4.2f, 2.2f, 1.5f});
    const Spark::TemplateTransform target{0.f, 0.f, 7.f, 0.f, 0.f, 0.f, 2.f, 2.6f, 2.f};
    // The same cover beyond the case cannot obstruct fire from spawn.
    EXPECT_TRUE(range.SeesTarget({0.f, 1.7f, 0.f}, {0.f, 0.f, 1.f}, target));
    EXPECT_TRUE(range.SeesTarget({.999f, 1.7f, 0.f}, {0.f, 0.f, 1.f}, target));
    EXPECT_FALSE(range.SeesTarget({1.001f, 1.7f, 0.f}, {0.f, 0.f, 1.f}, target));
    EXPECT_FALSE(range.SeesTarget({0.f, 1.7f, 20.f}, {0.f, -.7f, -13.f}, target));
    EXPECT_TRUE(range.SeesTarget({0.f, 1.7f, 20.f}, {0.f, 0.f, -1.f}, target));
}

TEST(FpsBreakwater_GantryDeckAndOpenPassageAreDistinctFromSupports)
{
    Breakwater::Range range;
    range.Add("Supply Gantry", {0.f, 0.f, 16.f, 0.f, 180.f, 0.f, 1.25f, 1.f, 1.f});
    Breakwater::Point speed{0.f, 20.f};
    auto position = range.Move({0.f, 13.f}, speed, .25f, nullptr);
    EXPECT_NEAR(position.z, 18.f, .001f);
    EXPECT_NEAR(range.Floor(position), 0.f, .001f);
    EXPECT_NEAR(range.Floor({0.f, 16.f}), .16f, .001f);
    position = range.Move({3.75f, 13.f}, speed, .25f, nullptr);
    EXPECT_NEAR(position.z, 15.02f, .001f);
    EXPECT_NEAR(speed.z, 0.f, .001f);
    speed = {0.f, 20.f};
    position = range.Move({1.6f, 13.f}, speed, .25f, nullptr);
    EXPECT_NEAR(position.z, 15.945f, .001f);
}

TEST(FpsBreakwater_GroundedWalkAndJumpReturnToGantryDeck)
{
    Arena arena;
    ASSERT_TRUE(arena.game.OnLoad(&arena.context));
    auto& player = arena.Find<Transform>("Player");
    player.position = {0.f, 1.f, 16.f};
    arena.game.OnUpdate(.02f);
    EXPECT_NEAR(player.position.y, 1.16f, .001f);
    ASSERT_TRUE(arena.game.TryJump());
    arena.game.OnUpdate(.1f);
    EXPECT_GT(player.position.y, 1.4f);
    for (int i = 0; i < 10; ++i)
    {
        arena.game.OnUpdate(.1f);
    }
    EXPECT_TRUE(arena.game.IsGrounded());
    EXPECT_NEAR(player.position.y, 1.16f, .001f);
    // A direct transform edit sets a new spawn. Walk past the deck edge in simulation.
    arena.input.HandleMessage(WM_KEYDOWN, 'W', 0);
    for (int frame = 0; frame < 12 && arena.game.IsGrounded(); ++frame)
    {
        arena.game.OnUpdate(.05f);
    }
    arena.input.HandleMessage(WM_KEYUP, 'W', 0);
    EXPECT_GT(player.position.z, 17.8f);
    EXPECT_FALSE(arena.game.IsGrounded());
    arena.game.OnUpdate(.2f);
    EXPECT_NEAR(player.position.y, 1.f, .001f);
    EXPECT_TRUE(arena.game.IsGrounded());
    arena.game.ResetRound();
    EXPECT_NEAR(arena.game.GetVerticalOffset(), 0.f, .001f);
}

TEST(FpsBreakwater_SceneBindsOneScoringCaseAndFiveLaneMarkers)
{
    Arena arena;
    ASSERT_TRUE(arena.game.OnLoad(&arena.context));
    const auto& active = arena.Find<MeshRenderer>("Damageable Target");
    EXPECT_EQ(active.meshPath, std::string("Assets/Models/Breakwater/scoring_case.obj"));
    EXPECT_EQ(active.materialPath, std::string("Assets/Materials/scoring_case.json"));
    EXPECT_EQ(arena.Find<MeshRenderer>("Ground").materialPath, std::string("Assets/Materials/drydock.json"));
    for (const auto name : {"Left Lane Target", "Right Lane Target", "Left Distance Target", "Right Distance Target",
                            "Close Reflex Target"})
    {
        const auto& marker = arena.Find<MeshRenderer>(name);
        EXPECT_EQ(marker.meshPath, std::string("Assets/Models/Breakwater/lane_marker.obj"));
        EXPECT_TRUE(marker.materialPath.empty());
    }
    const auto& pose = arena.Find<Transform>("Damageable Target");
    std::set<unsigned> corners;
    for (const auto& p : Vertices(active.meshPath))
    {
        EXPECT_NEAR(std::abs(p.x) * pose.scale.x, 1.f, .0001f);
        EXPECT_NEAR(std::abs(p.z) * pose.scale.z, 1.f, .0001f);
        EXPECT_TRUE(p.y == 0.f || p.y == 1.f);
        corners.insert((p.x > 0.f ? 1u : 0u) | (p.y > 0.f ? 2u : 0u) | (p.z > 0.f ? 4u : 0u));
    }
    EXPECT_EQ(corners.size(), size_t{8});
    EXPECT_NEAR(pose.scale.y, 2.6f, .0001f);
    EXPECT_NEAR(pose.position.y, 0.f, .0001f);
    EXPECT_NEAR(pose.position.z, 7.f, .0001f);
    const auto signal = ReadJson(project / active.materialPath);
    uint32_t width{}, height{};
    auto pixels = Spark::GoldenPng::ReadRGBA(project / signal["albedo"].AsString(), width, height);
    ASSERT_EQ(width, 960u);
    ASSERT_EQ(height, 640u);
    ASSERT_EQ(pixels.size(), size_t{4} * width * height);
    // Front atlas occupies the first two thirds. Check eye-height red center and pale annulus.
    const auto center = (222u * width + 320u) * 4u, ring = (222u * width + 440u) * 4u;
    EXPECT_GT(pixels[center], 140u);
    EXPECT_LT(pixels[center + 1], 55u);
    EXPECT_GT(pixels[ring], 200u);
    EXPECT_GT(pixels[ring + 1], 200u);
}

TEST(FpsBreakwater_PerimeterClearsControllerAndJumpEnvelope)
{
    Arena arena;
    ASSERT_TRUE(arena.game.OnLoad(&arena.context));
    const auto& controller = arena.Find<CharacterControllerComponent>("Player");
    const float margin = 24.f + controller.radius + controller.skinWidth;
    EXPECT_NEAR(margin, 24.38f, .0001f);
    const auto& deck = arena.Find<Transform>("Ground");
    EXPECT_GT(deck.scale.x * .5f, margin);
    EXPECT_GT(deck.scale.z * .5f, margin);
    const auto& shell = arena.Find<MeshRenderer>("Breakwater 07");
    float nearest = 1000.f;
    for (const auto& p : Vertices(shell.meshPath))
    {
        if (p.y >= 0.f && p.y <= 4.3f)
        {
            nearest = std::min(nearest, std::max(std::abs(p.x), std::abs(p.z)));
        }
    }
    EXPECT_GT(nearest, margin);
    EXPECT_LT(nearest, 25.f);
}

TEST(FpsBreakwater_TourPropsClearBunkerAndMeetSupports)
{
    Arena arena;
    ASSERT_TRUE(arena.game.OnLoad(&arena.context));
    const auto& zones = FPSStarterModule::GetShowcase().zones;
    for (const auto& zone : zones)
    {
        EXPECT_TRUE(FPSStarterModule::IsValidShowcaseZone(zone));
    }
    const auto& bunker = arena.Find<Transform>("Dispatch Bunker");
    EXPECT_NEAR(bunker.rotation.y, 180.f, .001f);
    float front = 100.f;
    for (const auto& p : Vertices(arena.Find<MeshRenderer>("Dispatch Bunker").meshPath))
    {
        front = std::min(front, bunker.position.z - p.z * bunker.scale.z);
    }
    const auto& head = zones[2].props[1].pose;
    EXPECT_GT(front - (head.posZ + .5f * head.scaleZ), 1.5f);
    const auto& mast = zones[2].props[0].pose;
    EXPECT_GT(mast.posY + mast.scaleY * .5f, head.posY - .5f * head.scaleY);
    for (size_t i = 0; i < 2; ++i)
    {
        const auto& support = zones[i].props[0];
        float top = 0.f;
        for (const auto& p : Vertices(std::string(support.mesh)))
        {
            top = std::max(top, support.pose.posY + p.y * support.pose.scaleY);
        }
        const auto& item = zones[i].props[1];
        const float bottom = item.pose.posY - (i == 0 ? 0.f : .5f * item.pose.scaleY);
        EXPECT_NEAR(bottom, top, .0001f);
    }
    EXPECT_GT(zones[1].camera.posX, zones[1].props[1].pose.posX);
    EXPECT_LT(zones[1].camera.rotY, 0.f);
    for (size_t k = 1; k <= 3; ++k)
    {
        ASSERT_TRUE(arena.game.SelectShowcaseView(k));
        EXPECT_EQ(arena.world.GetEntityCount(), size_t{29});
        EXPECT_TRUE(arena.game.GetShowcaseCamera().has_value());
    }
    ASSERT_TRUE(arena.game.SelectShowcaseView(0));
    EXPECT_EQ(arena.world.GetEntityCount(), size_t{27});
}

TEST(FpsBreakwater_ManifestAndLockIncludeOriginalPropsAndLocalMaterials)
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
        EXPECT_EQ(lock["assets"]["FPSStarter/Assets/" + relative].AsString(), row["sha256"].AsString());
    }
    for (const auto path : {"Models/training_rifle.obj", "Models/training_rifle.mtl", "Models/cover_barrier.obj",
                            "Models/cover_barrier.mtl", "Models/training_target.obj", "Models/training_target.mtl",
                            "Models/arena_wall.obj", "Models/arena_wall.mtl", "fps_starter_atlas.png",
                            "fps_starter_runtime_sheet.png", "runtime_sheet.json"})
    {
        EXPECT_TRUE(files.contains(path));
    }
    for (const auto path : {"Materials/drydock.json", "Materials/strait.json", "Materials/scoring_case.json"})
    {
        ASSERT_TRUE(files.contains(path));
        const auto material = ReadJson(project / "Assets" / path);
        for (const char* property : {"albedo", "normal"})
        {
            if (std::string_view(property) == "normal" && std::string_view(path) == "Materials/strait.json")
            {
                continue;
            }
            const auto texture = material[property].AsString();
            ASSERT_TRUE(texture.starts_with("Assets/Textures/Breakwater/"));
            EXPECT_TRUE(files.contains(texture.substr(7)));
        }
    }
}
