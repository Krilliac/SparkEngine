// Regression tests against the production navigation, HLOD, procedural and world systems.
#include "TestFramework.h"
#include "Engine/AI/NavMeshObstacles.h"
#include "Engine/ECS/Components.h"
#include "Engine/HLOD/HLODSystem.h"
#include "Engine/Procedural/ProceduralGenerator.h"
#include "Engine/World/SpatialGrid.h"
#include "Engine/World/WorldOriginSystem.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <set>

namespace
{
    using namespace Spark::AI;
    using namespace Spark::Procedural;
    namespace H = Spark::HLOD;

    // Construct a fixed two-face fixture independently of the selected Recast backend.
    struct Floor
    {
        NavMeshData mesh;
        NavMeshObstacleManager& manager = NavMeshObstacleManager::GetInstance();
        NavMeshQuery query{&mesh};
        PathRequest route{{-8, 0, 0}, {8, 0, 0}};

        Floor()
        {
            mesh.vertices = {{{-10, 0, -10}}, {{-10, 0, 10}}, {{10, 0, 10}}, {{10, 0, -10}}};
            mesh.triangles = {
                {{0, 1, 2}, {UINT32_MAX, 1, UINT32_MAX}, {-10.f / 3, 0, 10.f / 3}, {0, 1, 0}, 200, 5, {}},
                {{0, 2, 3}, {UINT32_MAX, UINT32_MAX, 0}, {10.f / 3, 0, -10.f / 3}, {0, 1, 0}, 200, 5, {}}};
            mesh.boundsMin = {-10, 0, -10};
            mesh.boundsMax = {10, 0, 10};
            mesh.agentRadius = 0.5f;
            manager.Clear();
            manager.SetNavMesh(&mesh);
        }
        ~Floor() { manager.SetNavMesh(nullptr); }
    };

    ObstacleDesc Crate()
    {
        ObstacleDesc desc;
        desc.halfExtents = {.5f, .5f, .5f};
        desc.radius = .5f;
        return desc;
    }

    void CheckDetour(Floor& floor, ObstacleShape shape)
    {
        auto obstacle = Crate();
        obstacle.shape = shape;
        floor.manager.AddObstacle(obstacle);
        EXPECT_FALSE(floor.query.IsPointOnNavMesh({0, 0, 0}));
        EXPECT_FALSE(floor.query.IsPointOnNavMesh({.8f, 0, 0}));
        EXPECT_TRUE(floor.query.IsPointOnNavMesh({1.1f, 0, 0}));
        EXPECT_FALSE(floor.query.FindPath({floor.route.start, {0, 0, 0}}).found);
        auto path = floor.query.FindPath(floor.route);
        ASSERT_TRUE(path.found);
        ASSERT_TRUE(path.path.size() > 2);
        // Check whole segments, including centroid transitions next to the cut.
        float clearance = 100;
        for (size_t i = 1; i < path.path.size(); ++i)
        {
            auto a = path.path[i - 1].position, b = path.path[i].position;
            for (int step = 0; step <= 100; ++step)
            {
                const float x = std::abs(std::lerp(a.x, b.x, step / 100.f));
                const float z = std::abs(std::lerp(a.z, b.z, step / 100.f));
                const float extent = shape == ObstacleShape::Box ? .5f : 0.f;
                clearance = std::min(clearance, std::hypot(std::max(0.f, x - extent), std::max(0.f, z - extent)));
            }
        }
        EXPECT_GE(clearance, shape == ObstacleShape::Box ? .4999f : .9999f);
        double area = 0;
        for (uint32_t i = 0; i < floor.mesh.triangles.size(); ++i)
        {
            const auto& t = floor.mesh.triangles[i];
            EXPECT_GT(t.area, 0.f);
            EXPECT_EQ(t.flags, 5);
            area += t.area;
            for (auto n : t.neighborTriangles)
            {
                if (n == UINT32_MAX)
                    continue;
                ASSERT_TRUE(n < floor.mesh.triangles.size());
                const auto& reverse = floor.mesh.triangles[n].neighborTriangles;
                EXPECT_TRUE(std::find(std::begin(reverse), std::end(reverse), i) != std::end(reverse));
            }
        }
        const double expectedHole = shape == ObstacleShape::Box ? 3 + std::numbers::pi * .25 : std::numbers::pi;
        EXPECT_NEAR(area, 400 - expectedHole, .05);
    }

    H::HLODBuilder::EntityEntry Tile(uint32_t id, float x)
    {
        H::HLODBuilder::EntityEntry e;
        e.entityId = id;
        e.position = {x, 0, 0};
        for (uint32_t z = 0; z <= 8; ++z)
        {
            for (uint32_t col = 0; col <= 8; ++col)
            {
                e.vertices.push_back({{float(col), 0, float(z)}, {0, 1, 0}, {col / 8.f, z / 8.f}});
                if (col == 8 || z == 8)
                    continue;
                const auto i = z * 9 + col;
                e.indices.insert(e.indices.end(), {i, i + 9, i + 1, i + 1, i + 9, i + 10});
            }
        }
        return e;
    }

    struct LodFixture
    {
        H::HLODSystem& system = H::HLODSystem::GetInstance();
        H::HLODBuildSettings settings;
        LodFixture() { system.Initialize(); }
        ~LodFixture() { system.Shutdown(); }
        void Build(const std::vector<H::HLODBuilder::EntityEntry>& entries)
        {
            system.GetBuilder().BuildClusters(entries, settings);
            system.BuildHLOD(settings);
        }
    };
} // namespace

TEST(Wave3NavHlod_BoxDetour)
{
    Floor floor;
    CheckDetour(floor, ObstacleShape::Box);
}

TEST(Wave3NavHlod_CylinderDetour)
{
    Floor floor;
    CheckDetour(floor, ObstacleShape::Cylinder);
}

TEST(Wave3NavHlod_MoveDisableAndRestore)
{
    Floor f;
    auto desc = Crate();
    const auto handle = f.manager.AddObstacle(desc);
    const auto rev = f.manager.GetRevision();
    desc.position = {4, 0, 4};
    ASSERT_TRUE(f.manager.MarkObstacleDirty(handle, desc));
    EXPECT_FALSE(f.query.IsPointOnNavMesh({0, 0, 0}));
    f.manager.ApplyDirtyObstacles();
    EXPECT_GT(f.manager.GetRevision(), rev);
    EXPECT_TRUE(f.query.IsPointOnNavMesh({0, 0, 0}));
    EXPECT_FALSE(f.query.IsPointOnNavMesh(desc.position));
    desc.enabled = false;
    ASSERT_TRUE(f.manager.UpdateObstacle(handle, desc));
    EXPECT_EQ(f.mesh.triangles.size(), 2u);
    desc.enabled = true;
    ASSERT_TRUE(f.manager.UpdateObstacle(handle, desc));
    EXPECT_TRUE(f.manager.RemoveObstacle(handle));
    EXPECT_EQ(f.mesh.vertices.size(), 4u);
    ASSERT_EQ(f.mesh.triangles.size(), 2u);
    EXPECT_EQ(f.mesh.triangles[0].flags, 5);
    EXPECT_EQ(f.mesh.triangles[0].neighborTriangles[1], 1u);
    EXPECT_EQ(f.mesh.triangles[1].indices[2], 3u);
    EXPECT_NEAR(f.mesh.cellSize, .3f, 1e-6f);
    const auto path = f.query.FindPath(f.route);
    EXPECT_TRUE(path.found);
    EXPECT_EQ(path.path.size(), 2u);
}

TEST(Wave3NavHlod_OverlappingObstaclesAndBridge)
{
    Floor f;
    auto d = Crate();
    d.position.y = 5;
    f.manager.AddObstacle(d);
    EXPECT_EQ(f.mesh.triangles.size(), 2u);
    d.position = {-0.5f, 0, 0};
    auto first = f.manager.AddObstacle(d);
    d.position.x = .5f;
    f.manager.AddObstacle(d);
    EXPECT_FALSE(f.query.IsPointOnNavMesh({-1, 0, 0}));
    EXPECT_FALSE(f.query.IsPointOnNavMesh({1, 0, 0}));
    EXPECT_TRUE(f.query.FindPath(f.route).found);
    f.manager.RemoveObstacle(first);
    EXPECT_TRUE(f.query.IsPointOnNavMesh({-1, 0, 0}));
    EXPECT_FALSE(f.query.IsPointOnNavMesh({0, 0, 0}));
    f.manager.Clear();
    EXPECT_EQ(f.mesh.triangles.size(), 2u);
    EXPECT_EQ(f.mesh.vertices.size(), 4u);
}

TEST(Wave3NavHlod_RotatedBoxInsideOneFaceOnSlope)
{
    Floor f;
    for (auto& v : f.mesh.vertices)
        v.position.y = v.position.x * .1f;
    auto d = Crate();
    d.position = {-4, -.4f, 3};
    d.halfExtents = {2, .5f, .25f};
    d.yawRadians = std::numbers::pi_v<float> * .5f;
    f.manager.AddObstacle(d);
    EXPECT_TRUE(f.manager.IsTriangleCarved(0));
    EXPECT_FALSE(f.manager.IsTriangleCarved(1));
    EXPECT_FALSE(f.query.IsPointOnNavMesh({-4, -.4f, 5}));
    EXPECT_TRUE(f.query.IsPointOnNavMesh({-2, -.2f, 3}));
    EXPECT_TRUE(f.query.FindPath({{-8, -.8f, 3}, {0, 0, 3}}).found);
    EXPECT_TRUE(f.query.FindPath(f.route).found);
    for (const auto& v : f.mesh.vertices)
        EXPECT_NEAR(v.position.y, .1f * v.position.x, 1e-5f);
}

TEST(Wave3NavHlod_DeterministicSignedXYZCells)
{
    LodFixture h;
    h.settings.clusterSize = 10;
    std::vector<H::HLODBuilder::EntityEntry> entries = {
        {5, {0, 0, 12}}, {3, {0, -12, 0}}, {2, {-12, 0, 0}}, {4, {0, 0, 0}}, {1, {1, 1, 1}}};
    h.Build(entries);
    auto clusters = h.system.GetClusters();
    ASSERT_EQ(clusters.size(), 4u);
    EXPECT_EQ(clusters[0].sourceEntities.front(), 2u);
    EXPECT_EQ(clusters[1].sourceEntities.front(), 3u);
    EXPECT_EQ(clusters[2].sourceEntities.front(), 1u);
    EXPECT_EQ(clusters[3].sourceEntities.front(), 5u);
    std::reverse(entries.begin(), entries.end());
    h.Build(entries);
    ASSERT_EQ(h.system.GetClusters().size(), clusters.size());
    for (size_t i = 0; i < clusters.size(); ++i)
    {
        EXPECT_EQ(h.system.GetClusters()[i].clusterId, i + 1);
        EXPECT_TRUE(h.system.GetClusters()[i].sourceEntities == clusters[i].sourceEntities);
    }
}

TEST(Wave3NavHlod_SimplifiedMergedGeometry)
{
    LodFixture h;
    h.settings.targetReductionRatio = .5f;
    h.Build({Tile(2, 18), Tile(1, 10)});
    ASSERT_TRUE(!h.system.GetProxies().empty());
    const auto& mesh = h.system.GetProxies().front().mesh;
    EXPECT_EQ(mesh.sourceTriangleCount, 256u);
    EXPECT_GT(mesh.triangleCount, 0u);
    EXPECT_LE(mesh.triangleCount, 128u);
    EXPECT_EQ(mesh.indices.size(), 3u * mesh.triangleCount);
    EXPECT_NEAR(mesh.boundsMin.x, 10.f, .001f);
    EXPECT_NEAR(mesh.boundsMax.x, 26.f, .001f);
    EXPECT_NEAR(mesh.boundsMax.z, 8.f, .001f);
    EXPECT_NEAR(mesh.radius, std::sqrt(80.f), .001f);
    for (auto index : mesh.indices)
    {
        ASSERT_TRUE(index < mesh.vertices.size());
        auto& v = mesh.vertices[index];
        EXPECT_LE((v.position - mesh.center).Length(), mesh.radius + .001f);
        EXPECT_NEAR(v.normal.y, 1.f, .001f);
        EXPECT_TRUE(v.uv.x >= 0 && v.uv.x <= 1);
    }
}

TEST(Wave3NavHlod_HysteresisAndLiveRenderers)
{
    ::World world;
    const auto a = world.CreateEntity(), b = world.CreateEntity(), proxy = world.CreateEntity();
    for (auto entity : {a, b, proxy})
        world.AddComponent<MeshRenderer>(entity);
    LodFixture h;
    h.Build({Tile(entt::to_integral(a), 0), Tile(entt::to_integral(b), 8)});
    ASSERT_EQ(h.system.GetClusters().size(), 1u);
    const auto& cluster = h.system.GetClusters().front();
    ASSERT_TRUE(h.system.BindProxyEntity(cluster.clusterId, proxy));
    const auto camera = [&](float x) { return cluster.center + H::Vec3{x, 0, 0}; };
    h.system.UpdateVisibility(camera(104));
    EXPECT_FALSE(cluster.proxyVisible);
    h.system.UpdateVisibility(world, camera(106));
    EXPECT_TRUE(cluster.proxyVisible);
    for (float x : {99.f, 101.f, 96.f, 104.f})
    {
        h.system.UpdateVisibility(world, camera(x));
        EXPECT_TRUE(world.GetComponent<MeshRenderer>(proxy)->visible);
        EXPECT_FALSE(world.GetComponent<MeshRenderer>(a)->visible);
        EXPECT_FALSE(world.GetComponent<MeshRenderer>(b)->visible);
    }
    h.system.UpdateVisibility(world, camera(94));
    EXPECT_FALSE(world.GetComponent<MeshRenderer>(proxy)->visible);
    EXPECT_TRUE(world.GetComponent<MeshRenderer>(a)->visible);
    world.GetRegistry().destroy(proxy);
    h.system.UpdateVisibility(world, camera(110));
    EXPECT_TRUE(world.GetComponent<MeshRenderer>(b)->visible);
}

TEST(Wave3NavHlod_PartitionMoveAndReinitialize)
{
    H::WorldPartitionGrid grid;
    H::WorldBounds bounds{{0, 0, 0}, {100, 100, 100}};
    grid.Initialize(bounds, 10);
    grid.AssignEntity(41, {1, 0, 0});
    grid.AssignEntity(41, {21, 0, 0});
    grid.AssignEntity(41, {21, 0, 0});
    ASSERT_TRUE(grid.GetCellAt({1, 0, 0}) != nullptr);
    EXPECT_TRUE(grid.GetCellAt({1, 0, 0})->entities.empty());
    ASSERT_TRUE(grid.GetCellAt({21, 0, 0}) != nullptr);
    EXPECT_EQ(grid.GetCellAt({21, 0, 0})->entities.size(), 1u);
    grid.UpdateStreaming({}, 100, 200);
    EXPECT_FALSE(grid.GetLoadedCells().empty());
    grid.Initialize(bounds, 20);
    EXPECT_TRUE(grid.GetLoadedCells().empty());
    EXPECT_TRUE(grid.GetCellAt({21, 0, 0}) == nullptr);
}

TEST(Wave3NavHlod_TransitiveArcConsistencyWithoutCollapse)
{
    auto& gen = ProceduralGenerator::GetInstance();
    gen.Initialize(123);
    std::vector<WFCTileRule> chain(5);
    for (int i = 0; i < 5; ++i)
    {
        chain[i].tileId = i;
        if (i < 4)
            chain[i].allowedRight.insert(i + 1);
        if (i > 0)
            chain[i].allowedLeft.insert(i - 1);
    }
    const auto result = gen.GenerateWFC(5, 1, chain, 0);
    EXPECT_TRUE(result.success);
    for (int i = 0; i < 5; ++i)
        EXPECT_EQ(result.GetTile(i, 0), i);
    EXPECT_FALSE(gen.GenerateWFC(6, 1, chain).success);
}

TEST(Wave3NavHlod_SeededCheckerboardOneCollapse)
{
    std::vector<WFCTileRule> tiles = {{0, 1, {1}, {1}, {1}, {1}}, {1, 1, {0}, {0}, {0}, {0}}};
    auto& gen = ProceduralGenerator::GetInstance();
    gen.Initialize(0x9E3779B9u);
    const auto result = gen.GenerateWFC(11, 9, tiles, 1);
    ASSERT_TRUE(result.success);
    for (int y = 0; y < 9; ++y)
        for (int x = 0; x < 11; ++x)
            EXPECT_EQ(result.GetTile(x, y), (result.GetTile(0, 0) + x + y) % 2);
    gen.SetSeed(0x9E3779B9u);
    EXPECT_TRUE(gen.GenerateWFC(11, 9, tiles, 1).tiles == result.tiles);
}

TEST(Wave3NavHlod_HighSeedFractionalNoiseAndFBM)
{
    auto& gen = ProceduralGenerator::GetInstance();
    for (bool perlin : {false, true})
    {
        for (int octaves : {1, 6})
        {
            HeightmapParams params;
            params.usePerlinNoise = perlin;
            params.octaves = octaves;
            gen.Initialize(0x9E3779B9u);
            const auto heights = gen.GenerateHeightmap(64, 64, params);
            ASSERT_EQ(heights.size(), 4096u);
            EXPECT_GT(std::set<float>(heights.begin(), heights.end()).size(), 1000u);
            double sum = 0, squares = 0;
            for (float h : heights)
            {
                sum += h;
                squares += h * h;
            }
            const double mean = sum / heights.size();
            EXPECT_GT(squares / heights.size() - mean * mean, .001);
            EXPECT_TRUE(heights == gen.GenerateHeightmap(64, 64, params));
            gen.SetSeed(0x9E3779BAu);
            EXPECT_FALSE(heights == gen.GenerateHeightmap(64, 64, params));
        }
    }
}

TEST(Wave3NavHlod_ExtremeNavMeshWeld)
{
    Floor f;
    RebuildTriangleAdjacency(f.mesh);
    EXPECT_EQ(f.mesh.triangles[0].neighborTriangles[0], 1u);
    // Invalid source vertices must not create portals, even if both triangles
    // share the same out-of-range vertex.
    for (float x : {1e12f, -1e12f, std::numeric_limits<float>::quiet_NaN()})
    {
        f.mesh.vertices[0].position.x = x;
        RebuildTriangleAdjacency(f.mesh);
        for (const auto& t : f.mesh.triangles)
            for (auto n : t.neighborTriangles)
                EXPECT_EQ(n, UINT32_MAX);
    }
}

TEST(Wave3NavHlod_SpatialGridExtremeCells)
{
    Spark::World::SpatialGrid grid(.01f);
    const auto cell = grid.WorldToCell(1e12f, -1e12f);
    EXPECT_EQ(cell.x, INT32_MAX - 1);
    EXPECT_EQ(cell.z, INT32_MIN + 1);
    const auto nan = std::numeric_limits<float>::quiet_NaN();
    EXPECT_EQ(grid.WorldToCell(nan, nan).x, 0);
    grid.AddEntity(static_cast<entt::entity>(1), 1e12f, -1e12f);
    grid.AddEntity(static_cast<entt::entity>(2), -1e12f, 1e12f);
    int count = 0;
    grid.VisitNearby(0, 0, 1e12f, [&](entt::entity) { ++count; });
    EXPECT_EQ(count, 2);
    grid.VisitNearby(nan, 0, 1e12f, [&](entt::entity) { ++count; });
    EXPECT_EQ(count, 2);
}

TEST(Wave3NavHlod_ReentrantSpatialGridVisit)
{
    Spark::World::SpatialGrid grid(10);
    for (uint32_t i = 0; i < 64; ++i)
        grid.AddEntity(static_cast<entt::entity>(i), 1, 1);
    std::set<uint32_t> seen;
    grid.VisitNearby(1, 1, 5,
                     [&](entt::entity e)
                     {
                         const auto id = entt::to_integral(e);
                         EXPECT_TRUE(seen.insert(id).second);
                         if (id % 2)
                             grid.MoveEntity(e, 100.f + id * 10, 1);
                         else
                             grid.RemoveEntity(e);
                         grid.AddEntity(static_cast<entt::entity>(100 + id), 1, 1);
                     });
    ASSERT_EQ(seen.size(), 64u);
    EXPECT_EQ(*seen.rbegin(), 63u);
    EXPECT_EQ(grid.GetTrackedEntityCount(), 96);
}

TEST(Wave3NavHlod_OriginPrecisionParentValidityAndDirtyFlags)
{
    Spark::World::WorldOriginSystem origin;
    entt::registry registry;
    const auto parent = registry.create(), child = registry.create(), orphan = registry.create(),
               stale = registry.create();
    for (auto e : {parent, child, orphan})
    {
        registry.emplace<Transform>(e).position = {7, 0, 0};
        registry.emplace<MeshRenderer>(e).worldMatrixDirty = false;
    }
    registry.get<Transform>(child).parent = parent;
    registry.get<Transform>(orphan).parent = stale;
    registry.destroy(stale);
    for (int i = 0; i < 6; ++i)
        origin.ForceRebase(registry, {10000, 0, 0});
    EXPECT_NEAR(registry.get<Transform>(child).position.x, 7.f, 1e-6f);
    EXPECT_NEAR(registry.get<Transform>(orphan).position.x, -59993.f, 1e-6f);
    for (auto e : {parent, child, orphan})
        EXPECT_TRUE(registry.get<MeshRenderer>(e).worldMatrixDirty);
    for (int i = 0; i < 10; ++i)
        origin.ForceRebase(registry, {.001f, 0, 0});
    EXPECT_NEAR(origin.GetAccumulatedOffsetDouble().x, 60000.010, 1e-8);
    const auto absolute = origin.LocalToAbsoluteDouble({.001f, 0, 0});
    EXPECT_NEAR(absolute.x, 60000.011, 1e-8);
    EXPECT_NEAR(origin.AbsoluteDoubleToLocal(absolute).x, .001f, 1e-8f);
}

TEST(Wave3NavHlod_EqualSizeEditInvalidatesCachedPath)
{
    Floor f;
    auto d = Crate();
    d.position = {-2, 0, 0};
    const auto handle = f.manager.AddObstacle(d);
    auto* query = f.manager.GetQuery();
    ASSERT_TRUE(query != nullptr);
    const auto count = f.mesh.triangles.size();
    PathRequest request{{2, 0, 0}, {8, 0, 0}};
    EXPECT_TRUE(query->FindPathCached(request, 0.f).found);
    EXPECT_EQ(query->GetPathCacheSize(), 1u);
    d.position = {2, 0, 0};
    ASSERT_TRUE(f.manager.UpdateObstacle(handle, d));
    EXPECT_EQ(f.mesh.triangles.size(), count);
    EXPECT_EQ(query->GetPathCacheSize(), 0u);
    EXPECT_FALSE(query->FindPathCached(request, .1f).found);
    f.manager.Clear();
    EXPECT_TRUE(query->FindPathCached(request, .2f).found);
}

TEST(Wave3NavHlod_IncompleteClusterStaysVisible)
{
    LodFixture h;
    H::HLODBuilder::EntityEntry missing;
    missing.entityId = 2;
    h.Build({Tile(1, 0), missing});
    ASSERT_EQ(h.system.GetClusters().size(), 1u);
    EXPECT_TRUE(h.system.GetProxies().empty());
    h.system.UpdateVisibility({1000, 0, 0});
    EXPECT_FALSE(h.system.GetClusters().front().proxyVisible);
}

TEST(Wave3NavHlod_PreservesAuthoredHiddenEntitiesAndRejectsMalformedFaces)
{
    ::World world;
    const auto shown = world.CreateEntity(), hidden = world.CreateEntity(), proxy = world.CreateEntity();
    for (auto entity : {shown, hidden, proxy})
        world.AddComponent<MeshRenderer>(entity);
    world.GetComponent<MeshRenderer>(hidden)->visible = false;

    LodFixture h;
    h.Build({Tile(entt::to_integral(shown), 0), Tile(entt::to_integral(hidden), 8)});
    ASSERT_EQ(h.system.GetClusters().size(), 1u);
    const auto& cluster = h.system.GetClusters().front();
    ASSERT_TRUE(h.system.BindProxyEntity(cluster.clusterId, proxy));
    const auto camera = [&](float x) { return cluster.center + H::Vec3{x, 0, 0}; };

    // Before proxy activates, authored hidden entity stays hidden.
    h.system.UpdateVisibility(world, camera(50));
    EXPECT_FALSE(world.GetComponent<MeshRenderer>(proxy)->visible);
    EXPECT_TRUE(world.GetComponent<MeshRenderer>(shown)->visible);
    EXPECT_FALSE(world.GetComponent<MeshRenderer>(hidden)->visible);

    // Activate proxy, then return to LOD0: authored hidden entity must remain hidden.
    h.system.UpdateVisibility(world, camera(120));
    EXPECT_TRUE(world.GetComponent<MeshRenderer>(proxy)->visible);
    EXPECT_FALSE(world.GetComponent<MeshRenderer>(shown)->visible);
    EXPECT_FALSE(world.GetComponent<MeshRenderer>(hidden)->visible);

    h.system.UpdateVisibility(world, camera(50));
    EXPECT_FALSE(world.GetComponent<MeshRenderer>(proxy)->visible);
    EXPECT_TRUE(world.GetComponent<MeshRenderer>(shown)->visible);
    EXPECT_FALSE(world.GetComponent<MeshRenderer>(hidden)->visible);

    // A source mesh with one valid triangle and one out-of-range face index must reject the cluster proxy.
    auto malformed = Tile(entt::to_integral(hidden), 8);
    malformed.indices.insert(malformed.indices.end(), {0u, 1u, 999999u});
    h.Build({Tile(entt::to_integral(shown), 0), malformed});
    ASSERT_EQ(h.system.GetClusters().size(), 1u);
    EXPECT_FALSE(h.system.GetClusters().front().hasProxyGeometry);
    EXPECT_TRUE(h.system.GetProxies().empty());
}

TEST(Wave3NavHlod_RebaseParentWithoutTransform)
{
    Spark::World::WorldOriginSystem origin;
    entt::registry registry;
    const auto parent = registry.create(), child = registry.create();
    auto& transform = registry.emplace<Transform>(child);
    transform.parent = parent;
    transform.position = {10, 0, 0};
    origin.ForceRebase(registry, {9, 0, 0});
    EXPECT_NEAR(transform.position.x, 1.f, 1e-6f);
}

TEST(Wave3NavHlod_ShortPathAroundSharpCorner)
{
    Floor f;
    f.mesh.agentRadius = 0;
    auto d = Crate();
    d.position = {-4, 0, 8.5f};
    d.halfExtents = {1, .5f, 1};
    f.manager.AddObstacle(d);
    auto path = f.query.FindPath({{-2.99f, 0, 9.492f}, {-3.01f, 0, 9.503f}});
    ASSERT_TRUE(path.found);
    ASSERT_TRUE(path.path.size() > 2);
    for (size_t i = 1; i < path.path.size(); ++i)
    {
        const auto a = path.path[i - 1].position, b = path.path[i].position;
        for (int step = 0; step <= 100; ++step)
        {
            const float x = std::lerp(a.x, b.x, step * .01f);
            const float z = std::lerp(a.z, b.z, step * .01f);
            ASSERT_TRUE(x >= -3 || x <= -5 || z >= 9.5f || z <= 7.5f);
        }
    }
}

TEST(Wave3NavHlod_InvalidEditLeavesOverlayIntact)
{
    Floor f;
    const auto handle = f.manager.AddObstacle(Crate());
    const auto count = f.mesh.triangles.size();
    auto invalid = Crate();
    invalid.position.x = std::numeric_limits<float>::quiet_NaN();
    EXPECT_EQ(f.manager.AddObstacle(invalid), InvalidObstacleHandle);
    EXPECT_FALSE(f.manager.UpdateObstacle(handle, invalid));
    EXPECT_FALSE(f.manager.MarkObstacleDirty(handle, invalid));
    f.manager.ApplyDirtyObstacles();
    EXPECT_EQ(f.mesh.triangles.size(), count);
    EXPECT_TRUE(f.query.FindPath(f.route).found);
}

TEST(Wave3NavHlod_BlockingWallAndFullCoverageRestore)
{
    Floor f;
    auto wall = Crate();
    wall.halfExtents.z = 20;
    const auto handle = f.manager.AddObstacle(wall);
    EXPECT_FALSE(f.query.FindPath(f.route).found);
    const auto vertices = f.mesh.vertices.size();
    const auto triangles = f.mesh.triangles.size();
    for (int i = 0; i < 5; ++i)
    {
        ASSERT_TRUE(f.manager.UpdateObstacle(handle, wall));
        EXPECT_EQ(f.mesh.vertices.size(), vertices);
        EXPECT_EQ(f.mesh.triangles.size(), triangles);
    }
    wall.halfExtents.x = 20;
    ASSERT_TRUE(f.manager.UpdateObstacle(handle, wall));
    EXPECT_TRUE(f.mesh.triangles.empty());
    EXPECT_FALSE(f.query.FindPath(f.route).found);
    f.manager.Clear();
    EXPECT_EQ(f.mesh.vertices.size(), 4u);
    EXPECT_EQ(f.mesh.triangles.size(), 2u);
    EXPECT_TRUE(f.query.FindPath(f.route).found);
}
