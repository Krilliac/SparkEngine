// Exercise the real asset importer and the live scene service. No renderer is required.
#include "TestFramework.h"
#include "Graphics/OBJStaticMeshLoader.h"

#ifdef SPARK_TEST_HAS_IMGUI
#include "Core/EngineContext.h"
#include "Engine/ECS/Components.h"
#include "../GameModules/SparkGameRTS/Source/Building/RTSBuildingSystem.h"
#include "../GameModules/SparkGameRTS/Source/Command/RTSCommandSystem.h"
#include "../GameModules/SparkGameRTS/Source/Demo/RTSDemoPresentation.h"
#include "../GameModules/SparkGameRTS/Source/FogOfWar/RTSFogOfWarSystem.h"
#include "../GameModules/SparkGameRTS/Source/Match/RTSMatchSystem.h"
#include "../GameModules/SparkGameRTS/Source/Resource/RTSResourceSystem.h"
#include "../GameModules/SparkGameRTS/Source/Simulation/RTSSkirmishSimulation.h"
#include "../GameModules/SparkGameRTS/Source/Unit/RTSUnitSystem.h"
#endif

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <set>
#include <string>
#include <string_view>

namespace Wave14Rts
{
    constexpr char BasinPath[] = "Assets/Models/RTS/Battlefield/saltwind_basin.obj";
    constexpr int Cells = 96;
    constexpr float Step = 2.5f;
    constexpr float Half = Cells * Step * 0.5f;
    constexpr float Earth = -0.040f;
    constexpr float Apron = -0.014f;
    constexpr float Road = -0.023f;
    using Point = std::array<float, 3>;
    using Mesh = Spark::Graphics::Detail::OBJStaticMeshData;

    Mesh LoadTerrain()
    {
        Mesh mesh;
        std::string error;
        ASSERT_TRUE(Spark::Graphics::Detail::LoadOBJStaticMesh(std::filesystem::path(SPARK_TEST_SOURCE_DIR) / BasinPath,
                                                               mesh, error));
        ASSERT_TRUE(!mesh.indices.empty() && mesh.indices.size() % 3 == 0);
        ASSERT_TRUE(std::all_of(mesh.indices.begin(), mesh.indices.end(),
                                [&](uint32_t i) { return i < mesh.vertices.size(); }));
        return mesh;
    }

    float UpwardArea(const Point& a, const Point& b, const Point& p)
    {
        return (b[2] - a[2]) * (p[0] - a[0]) - (b[0] - a[0]) * (p[2] - a[2]);
    }

    struct BasinFace
    {
        const Point& a;
        const Point& b;
        const Point& c;

        BasinFace(const Mesh& mesh, size_t i)
            : a(mesh.vertices[mesh.indices[i]].position), b(mesh.vertices[mesh.indices[i + 1]].position),
              c(mesh.vertices[mesh.indices[i + 2]].position)
        {
        }

        bool Contains(float x, float z) const
        {
            const Point p{x, 0.0f, z};
            return UpwardArea(a, b, p) >= -0.0001f && UpwardArea(b, c, p) >= -0.0001f &&
                   UpwardArea(c, a, p) >= -0.0001f;
        }

        bool FlatAt(float y) const
        {
            return std::abs(a[1] - y) < 0.0001f && std::abs(b[1] - y) < 0.0001f && std::abs(c[1] - y) < 0.0001f;
        }

        float Low(size_t axis) const { return std::min({a[axis], b[axis], c[axis]}); }
        float High(size_t axis) const { return std::max({a[axis], b[axis], c[axis]}); }
    };

    bool HasSurface(const Mesh& mesh, float x, float z, float height)
    {
        for (size_t i = 0; i < mesh.indices.size(); i += 3)
        {
            const BasinFace tri(mesh, i);
            if (tri.FlatAt(height) && tri.Contains(x - Half, z - Half))
            {
                return true;
            }
        }
        return false;
    }
} // namespace Wave14Rts

TEST(Wave14RtsBattlefield_ImportsBoundedGroupedMaterialsAndUpwardTerrain)
{
    using namespace Wave14Rts;
    const auto mesh = LoadTerrain();
    EXPECT_TRUE(mesh.indices.size() / 3 <= 40000);
    ASSERT_TRUE(mesh.submeshes.size() >= 8 && mesh.submeshes.size() <= 32);
    std::set<int> palette;
    size_t first = 0;
    for (const auto& group : mesh.submeshes)
    {
        ASSERT_TRUE(group.materialId >= 0 && palette.insert(group.materialId).second);
        EXPECT_EQ(static_cast<size_t>(group.indexStart), first);
        EXPECT_TRUE(group.indexCount > 0 && group.indexCount % 3 == 0);
        first += group.indexCount;
    }
    EXPECT_EQ(first, mesh.indices.size());
    EXPECT_TRUE(std::all_of(mesh.vertices.begin(), mesh.vertices.end(),
                            [](const auto& v)
                            {
                                const auto& n = v.normal;
                                return n[1] > 0 && std::abs(n[0] * n[0] + n[1] * n[1] + n[2] * n[2] - 1.0f) < 0.001f;
                            }));

    // Cover every grid point, including edges, with the earth layer itself.
    // Decorative roads and the old fallback plane must not mask missing terrain.
    std::array<std::array<bool, Cells + 1>, Cells + 1> covered{};
    bool hasHills = false;
    bool hasClearance = true;
    bool upward = true;
    for (size_t i = 0; i < mesh.indices.size(); i += 3)
    {
        const BasinFace tri(mesh, i);
        upward = upward && UpwardArea(tri.a, tri.b, tri.c) > 0.0f;
        if (tri.Low(0) > Half || tri.High(0) < -Half || tri.Low(2) > Half || tri.High(2) < -Half)
        {
            hasHills = hasHills || tri.High(1) > 4.0f;
            continue;
        }
        // Keep above the fallback plane (-50 mm) and below the 40 mm selection ring.
        hasClearance = hasClearance && tri.Low(1) > -0.05f && tri.High(1) < 0.02f;
        if (!tri.FlatAt(Earth))
        {
            continue;
        }
        const auto grid = [](float p)
        { return static_cast<size_t>(std::clamp((p + Half) / Step, 0.0f, static_cast<float>(Cells))); };
        for (size_t x = grid(tri.Low(0)); x <= grid(tri.High(0)); ++x)
        {
            for (size_t z = grid(tri.Low(2)); z <= grid(tri.High(2)); ++z)
            {
                covered[x][z] = covered[x][z] ||
                                tri.Contains(static_cast<float>(x) * Step - Half, static_cast<float>(z) * Step - Half);
            }
        }
    }
    EXPECT_TRUE(upward);
    EXPECT_TRUE(hasHills);
    EXPECT_TRUE(hasClearance);
    for (const auto& row : covered)
    {
        ASSERT_TRUE(std::all_of(row.begin(), row.end(), [](bool b) { return b; }));
    }
    EXPECT_TRUE(HasSurface(mesh, 120, 120, Apron));
    EXPECT_TRUE(HasSurface(mesh, 100, 99, Road));
    EXPECT_TRUE(HasSurface(mesh, 140, 141, Road));
}

#ifdef SPARK_TEST_HAS_IMGUI
namespace Wave14Rts
{
    struct SaltwindFixture
    {
        World world;
        EngineContext context;
        RTS::RTSUnitSystem units;
        RTS::RTSBuildingSystem buildings;
        RTS::RTSResourceSystem resources;
        RTS::RTSCommandSystem commands;
        RTS::RTSFogOfWarSystem fog;
        RTS::RTSMatchSystem match;
        RTS::RTSSkirmishSimulation simulation;
        RTS::RTSDemoPresentation demo;

        bool Start()
        {
            context.SetWorld(&world);
            return simulation.Initialize(&context, {&units, &buildings, &resources, &commands, &fog, &match}) &&
                   demo.Initialize(&context, &units, &buildings, &resources, &commands, &fog, &match, &simulation);
        }

        ~SaltwindFixture() { demo.Shutdown(); }
    };

    EntityID FindUnique(World& world, std::string_view name)
    {
        EntityID found = entt::null;
        for (auto id : world.GetEntitiesWith<NameComponent>())
        {
            if (world.GetComponent<NameComponent>(id)->name == name)
            {
                ASSERT_TRUE(found == entt::null);
                found = id;
            }
        }
        return found;
    }
} // namespace Wave14Rts

TEST(Wave14RtsBattlefield_AlignsWithRealSkirmishAndKeepsSimulationIndependent)
{
    using namespace Wave14Rts;
    SaltwindFixture game;
    ASSERT_TRUE(game.Start());
    const auto id = FindUnique(game.world, "RTS_SaltwindBasin");
    ASSERT_TRUE(id != entt::null);
    ASSERT_TRUE(FindUnique(game.world, "RTS_BattlefieldGround") != entt::null);
    ASSERT_TRUE(FindUnique(game.world, "RTS_BattlefieldCamera") != entt::null);
    const auto* renderer = game.world.GetComponent<MeshRenderer>(id);
    ASSERT_TRUE(renderer && renderer->meshPath == BasinPath);
    const auto* transform = game.world.GetComponent<Transform>(id);
    ASSERT_TRUE(transform != nullptr);
    EXPECT_EQ(RTS::RTSSkirmishSimulation::MAP_SIZE, Cells);
    EXPECT_NEAR(transform->position.x, Half, 0.0001f);
    EXPECT_NEAR(transform->position.z, Half, 0.0001f);
    EXPECT_NEAR(transform->position.y, 0.0f, 0.0001f);
    EXPECT_NEAR(transform->scale.x, 1.0f, 0.0001f);
    EXPECT_NEAR(transform->scale.y, 1.0f, 0.0001f);
    EXPECT_NEAR(transform->scale.z, 1.0f, 0.0001f);
    const auto mesh = LoadTerrain();
    size_t yards = 0;
    for (const auto faction : {RTS::RTSFaction::Human, RTS::RTSFaction::Swarm})
    {
        for (const auto buildingId : game.buildings.GetBuildingsByFaction(faction))
        {
            const auto* building = game.buildings.GetBuilding(buildingId);
            ASSERT_TRUE(building != nullptr);
            EXPECT_TRUE(HasSurface(mesh, building->posX * Step, building->posY * Step, Apron));
            ++yards;
        }
    }
    EXPECT_EQ(yards, size_t{4});
    EXPECT_EQ(game.resources.GetNodeCount(), size_t{4});
    for (const auto& entry : game.resources.GetNodes())
    {
        EXPECT_TRUE(HasSurface(mesh, entry.second.posX * Step, entry.second.posY * Step, Apron));
    }
    const auto count = game.world.GetEntityCount();
    const auto selected = game.commands.GetSelection();
    ASSERT_TRUE(!selected.empty());
    game.demo.SyncKitProps();
    EXPECT_TRUE(FindUnique(game.world, "RTS_SaltwindBasin") == id);
    EXPECT_EQ(game.world.GetEntityCount(), count);
    EXPECT_TRUE(game.commands.GetSelection() == selected);
    EXPECT_EQ(game.units.GetUnitCount(), size_t{9});
    EXPECT_EQ(game.buildings.GetBuildingCount(), yards);
}

TEST(Wave14RtsBattlefield_RepairsLostTerrainAndPreservesHostAcrossWorldReplacement)
{
    using namespace Wave14Rts;
    World replacement;
    SaltwindFixture game;
    const auto host = game.world.CreateEntity("Host");
    game.world.AddComponent<Transform>(host, Transform{{11, 22, 33}, {}, {1, 1, 1}});
    game.world.AddComponent<Camera>(host).isMainCamera = true;
    ASSERT_TRUE(game.Start());
    ASSERT_TRUE(FindUnique(game.world, "RTS_BattlefieldCamera") == entt::null);
    const auto terrain = FindUnique(game.world, "RTS_SaltwindBasin");
    ASSERT_TRUE(terrain != entt::null);
    const auto live = game.demo.GetLiveKitPropCount();
    game.world.DestroyEntity(terrain);
    EXPECT_EQ(game.demo.GetLiveKitPropCount() + size_t{1}, live);
    const auto resident = game.world.CreateEntity("Resident");
    game.demo.SyncKitProps();
    ASSERT_TRUE(FindUnique(game.world, "RTS_SaltwindBasin") != entt::null);
    EXPECT_EQ(game.demo.GetLiveKitPropCount(), live);
    ASSERT_TRUE(game.demo.Reset());
    ASSERT_TRUE(FindUnique(game.world, "RTS_SaltwindBasin") != entt::null);
    EXPECT_EQ(game.demo.GetLiveKitPropCount(), live);
    game.context.SetWorld(&replacement);
    EXPECT_EQ(game.world.GetEntityCount(), size_t{2});
    ASSERT_TRUE(game.world.GetRegistry().valid(host) && game.world.GetRegistry().valid(resident));
    const auto* camera = game.world.GetComponent<Camera>(host);
    EXPECT_TRUE(camera && camera->isMainCamera);
    const auto* pose = game.world.GetComponent<Transform>(host);
    ASSERT_TRUE(pose != nullptr);
    EXPECT_NEAR(pose->position.y, 22.0f, 0.0001f);
    game.demo.SyncKitProps();
    ASSERT_TRUE(FindUnique(replacement, "RTS_SaltwindBasin") != entt::null);
    EXPECT_EQ(game.demo.GetLiveKitPropCount(), live);
    game.demo.Shutdown();
    EXPECT_EQ(replacement.GetEntityCount(), size_t{0});
}
#endif
