/**
 * @file TestWave9AiStreamingWorld.cpp
 * @brief Production AI, streaming and world lifecycle regressions.
 */
#include "TestFramework.h"

#include "Engine/AI/AISystem.h"
#include "Engine/AI/BehaviorTree.h"
#include "Engine/AI/BehaviorTreeNodes.h"
#include "Engine/AI/CollisionAvoidance.h"
#include "Engine/AI/NavMesh.h"
#include "Engine/AI/NavMeshObstacles.h"
#include "Engine/AI/ParallelPerception.h"
#include "Engine/AI/PerceptionSystem.h"
#include "Engine/AI/SteeringBehaviors.h"
#include "Engine/Streaming/DirectStorageLoader.h"
#include "Engine/Streaming/SeamlessAreaManager.h"
#include "Engine/World/ProximityTriggerSystem.h"
#include "Engine/World/SpatialGrid.h"
#include "Engine/World/TimeOfDaySystem.h"
#include "Engine/World/WorldOriginSystem.h"
#include "Utils/ScopeGuard.h"
#include <Spark/NativeDiagnostics.h>

#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <thread>
#include <utility>
#include <vector>

namespace
{
    namespace AI = Spark::AI;
    namespace Stream = Spark::Streaming;
    using Vec = DirectX::XMFLOAT3;
    constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();
    constexpr float kInf = std::numeric_limits<float>::infinity();
    constexpr float kMaxFloat = std::numeric_limits<float>::max();

    bool FiniteVector(const Vec& v)
    {
        return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
    }

    std::unique_ptr<AI::BehaviorTree> NestedTree(size_t depth)
    {
        auto tree = std::make_unique<AI::BehaviorTree>();
        std::unique_ptr<AI::BTNode> node = std::make_unique<AI::WaitNode>(0.0f);
        for (size_t i = 1; i < depth; ++i)
        {
            if (i % 2 == 0)
            {
                node = std::make_unique<AI::InverterNode>(std::move(node));
            }
            else
            {
                auto sequence = std::make_unique<AI::SequenceNode>();
                sequence->AddChild(std::move(node));
                node = std::move(sequence);
            }
        }
        tree->SetRoot(std::move(node));
        return tree;
    }

    std::unique_ptr<AI::NavMeshData> WalkableFloor()
    {
        return AI::NavMeshBuilder::Build({{0, 0, 0}, {0, 0, 20}, {20, 0, 0}, {20, 0, 20}}, {0, 1, 2, 2, 1, 3}, {});
    }

    struct StreamingFixture
    {
        Stream::SeamlessAreaManager& manager = Stream::SeamlessAreaManager::GetInstance();
        Stream::AreaDefinition area{};
        int loads = 0;
        int unloads = 0;

        StreamingFixture()
        {
            manager.Shutdown();
            manager.Initialize();
            Stream::StreamingConfig config{};
            config.loadRadius = 100.0f;
            config.unloadRadius = 90.0f;
            config.hysteresisMargin = 10.0f;
            config.directionalBias = 0.0f;
            config.lookaheadTime = 0.0f;
            config.updateInterval = 0.0f;
            manager.SetConfig(config);
            area.areaId = 903;
            area.name = "Wave9";
            area.boundsMin = {-1, -1, -1};
            area.boundsMax = {1, 1, 1};
            manager.RegisterArea(area, Stream::SceneManifest{});
            manager.RegisterStateCallback(
                [this](Stream::AreaID, Stream::AreaState state)
                {
                    if (state == Stream::AreaState::Loaded)
                    {
                        ++loads;
                    }
                    if (state == Stream::AreaState::Unloaded)
                    {
                        ++unloads;
                    }
                });
        }

        ~StreamingFixture() { manager.Shutdown(); }

        void Move(float x)
        {
            manager.SetPlayerState({x, 0, 0}, {}, {});
            manager.Update(1.0f);
        }
    };
} // namespace

TEST(Wave9AiStreamingWorld_DepthBoundBeforeClone)
{
    AI::AISystem system{};
    system.RegisterBehavior("at_limit", NestedTree(AI::kMaxBehaviorTreeDepth));
    system.RegisterBehavior("too_deep", NestedTree(AI::kMaxBehaviorTreeDepth + 1));
    EXPECT_EQ(system.GetRegisteredBehaviorCount(), 1u);
    auto* instance = system.CreateBehaviorInstance("at_limit");
    ASSERT_TRUE(instance != nullptr);
    EXPECT_NO_THROW(instance->Tick(0.01f));
    EXPECT_TRUE(system.CreateBehaviorInstance("too_deep") == nullptr);
}

TEST(Wave9AiStreamingWorld_DiagnosticsCountsOnlyAcceptedBehaviorTemplates)
{
    using Spark::NativeDiagnostics;
    AI::AISystem system{};
    constexpr char key[] = "w9_diagnostics";
    const float origin[3]{};
    EXPECT_FALSE(NativeDiagnostics::RegisterCustomBehaviorTree(&system, key, std::make_unique<AI::BehaviorTree>()));
    EXPECT_FALSE(NativeDiagnostics::RegisterGuardBehaviorTree(&system, key, origin, 0.0f));
    EXPECT_FALSE(NativeDiagnostics::RegisterFleeBehaviorTree(&system, key, 0.0f));
    EXPECT_EQ(system.GetRegisteredBehaviorCount(), 0u);

    ASSERT_TRUE(NativeDiagnostics::RegisterCustomBehaviorTree(&system, key, NestedTree(2)));
    const auto* accepted = system.GetBehaviorTemplate(key);
    ASSERT_TRUE(accepted != nullptr);
    EXPECT_FALSE(NativeDiagnostics::RegisterCustomBehaviorTree(&system, key, std::make_unique<AI::BehaviorTree>()));
    EXPECT_FALSE(
        NativeDiagnostics::RegisterCustomBehaviorTree(&system, key, NestedTree(AI::kMaxBehaviorTreeDepth + 1)));
    EXPECT_TRUE(system.GetBehaviorTemplate(key) == accepted);
    NativeDiagnostics::UnregisterBehaviorTree(&system, key);
    EXPECT_TRUE(system.GetBehaviorTemplate(key) == nullptr);
    EXPECT_EQ(system.GetRegisteredBehaviorCount(), 0u);
}

TEST(Wave9AiStreamingWorld_NullChildrenAndInvalidWait)
{
    AI::SelectorNode selector{};
    selector.AddChild(nullptr);
    EXPECT_FALSE(AI::ValidateBehaviorTree(&selector));
    AI::RepeaterNode repeater(nullptr);
    EXPECT_FALSE(AI::ValidateBehaviorTree(&repeater));
    for (const float duration : {-1.0f, kNaN, kInf})
    {
        AI::WaitNode wait(duration);
        EXPECT_FALSE(AI::ValidateBehaviorTree(&wait));
    }
}

TEST(Wave9AiStreamingWorld_MutatingBoundTreeDoesNotBypassDepthCheck)
{
    ::World world{};
    AI::AISystem system{};
    int ticks = 0;
    auto tree = std::make_unique<AI::BehaviorTree>();
    auto sequence = std::make_unique<AI::SequenceNode>();
    sequence->AddChild(std::make_unique<AI::ActionNode>("Count",
                                                        [&ticks](float, AI::Blackboard&)
                                                        {
                                                            ++ticks;
                                                            return AI::NodeStatus::Success;
                                                        }));
    tree->SetRoot(std::move(sequence));
    system.RegisterBehavior("mutable", std::move(tree));
    const auto id = world.CreateEntity("wave9-mutable");
    world.AddComponent<Transform>(id);
    auto& ai = world.AddComponent<AI::AIComponent>(id);
    ai.behaviorTreeName = "mutable";
    system.Update(world, 0.1f);
    ASSERT_EQ(ticks, 1);
    auto* instance = ai.behaviorTreeHandle.As<AI::BehaviorTree>();
    ASSERT_TRUE(instance != nullptr);
    auto* root = static_cast<AI::SequenceNode*>(instance->GetRoot());
    std::unique_ptr<AI::BTNode> child = std::make_unique<AI::WaitNode>(0.0f);
    for (size_t i = 0; i < AI::kMaxBehaviorTreeDepth; ++i)
    {
        child = std::make_unique<AI::InverterNode>(std::move(child));
    }
    root->AddChild(std::move(child));
    system.Update(world, 0.1f);
    EXPECT_EQ(ticks, 1);
}

TEST(Wave9AiStreamingWorld_PatrolMissingAndWrongTypeClearCommands)
{
    auto tree = AI::FPSBehaviors::CreatePatrolBehavior({{3, 0, 0}});
    auto& board = tree->GetBlackboard();
    ASSERT_TRUE(tree->Tick(0.1f) == AI::NodeStatus::Running);
    EXPECT_TRUE(board.Has("pathGoal"));
    board.Remove("patrol_0");
    EXPECT_TRUE(tree->Tick(0.1f) == AI::NodeStatus::Failure);
    EXPECT_FALSE(board.Has("pathGoal"));
    board.Set("patrol_0", 42);
    EXPECT_NO_THROW(tree->Tick(0.1f));
    EXPECT_TRUE(tree->Tick(0.1f) == AI::NodeStatus::Failure);
    EXPECT_FALSE(board.Get<bool>("newPathRequested", true));
}

TEST(Wave9AiStreamingWorld_InvalidFactoryPositionsAndDistances)
{
    for (const float bad : {kNaN, kInf})
    {
        auto patrol = AI::FPSBehaviors::CreatePatrolBehavior({{1, 0, 0}, {0, bad, 0}});
        EXPECT_TRUE(patrol->Tick(0.1f) == AI::NodeStatus::Failure);
        auto guard = AI::FPSBehaviors::CreateGuardBehavior({0, 0, bad}, 5.0f);
        EXPECT_TRUE(guard->Tick(0.1f) == AI::NodeStatus::Failure);
    }
    for (const float bad : {0.0f, -1.0f, kNaN, kInf})
    {
        auto patrol = AI::FPSBehaviors::CreatePatrolBehavior({{0, 0, 1}});
        patrol->GetBlackboard().Set("patrolRadius", bad);
        EXPECT_TRUE(patrol->Tick(0.1f) == AI::NodeStatus::Failure);
        EXPECT_TRUE(AI::FPSBehaviors::CreateGuardBehavior({}, bad)->Tick(0.1f) == AI::NodeStatus::Failure);
        EXPECT_TRUE(AI::FPSBehaviors::CreateFleeBehavior(bad)->Tick(0.1f) == AI::NodeStatus::Failure);
    }
}

TEST(Wave9AiStreamingWorld_CombatRejectsInvalidTargetAliases)
{
    auto tree = AI::FPSBehaviors::CreateCombatBehavior({});
    auto& board = tree->GetBlackboard();
    EXPECT_TRUE(tree->Tick(0.1f) == AI::NodeStatus::Failure);
    board.Set("targetPos", Vec{5, 0, 1});
    EXPECT_TRUE(tree->Tick(0.1f) == AI::NodeStatus::Running);
    EXPECT_NEAR(board.Get<Vec>("pathGoal").x, 5.0f, 0.001f);
    board.Set("targetPosition", Vec{kInf, 0, 0});
    EXPECT_TRUE(tree->Tick(0.1f) == AI::NodeStatus::Failure);
    board.Set("targetPosition", Vec{5, 0, 1});
    board.Set("targetPos", Vec{0, kNaN, 0});
    EXPECT_TRUE(tree->Tick(0.1f) == AI::NodeStatus::Failure);
    board.Set("targetPos", false);
    EXPECT_TRUE(tree->Tick(0.1f) == AI::NodeStatus::Failure);
    EXPECT_FALSE(board.Has("pathGoal"));
}

TEST(Wave9AiStreamingWorld_AgentRejectsCorruptWaypointAndThreat)
{
    ::World world{};
    AI::AISystem system{};
    const auto id = world.CreateEntity("wave9-agent");
    auto& transform = world.AddComponent<Transform>(id);
    transform.position = {4, 0, 0};
    auto& ai = world.AddComponent<AI::AIComponent>(id);
    ai.state = AI::AIComponent::State::Patrolling;
    ai.currentPath.push_back({kNaN, 0, 1});
    system.Update(world, 0.1f);
    EXPECT_TRUE(ai.currentPath.empty());
    ai.state = AI::AIComponent::State::Combat;
    ai.lastKnownTargetPos = {kInf, 0, 1};
    system.Update(world, 0.1f);
    EXPECT_TRUE(FiniteVector(ai.moveTarget));
    EXPECT_NEAR(transform.position.x, 4.0f, 0.001f);
    EXPECT_TRUE(FiniteVector(transform.position));
}

TEST(Wave9AiStreamingWorld_AgentDiscardsFailedOrMalformedMovement)
{
    ::World world{};
    AI::AISystem system{};
    auto tree = std::make_unique<AI::BehaviorTree>();
    int tick = 0;
    tree->SetRoot(std::make_unique<AI::ActionNode>("Goal",
                                                   [&tick](float, AI::Blackboard& bb)
                                                   {
                                                       bb.Set("requestedState",
                                                              static_cast<int>(AI::AIComponent::State::Patrolling));
                                                       bb.Set("newPathRequested", true);
                                                       if (++tick == 1)
                                                       {
                                                           bb.Set("pathGoal", Vec{20, 0, 0});
                                                           return AI::NodeStatus::Failure;
                                                       }
                                                       if (tick == 2)
                                                       {
                                                           bb.Set("pathGoal", 9);
                                                       }
                                                       return AI::NodeStatus::Running;
                                                   }));
    system.RegisterBehavior("invalid", std::move(tree));
    const auto id = world.CreateEntity("wave9-goals");
    auto& transform = world.AddComponent<Transform>(id);
    transform.position = {3, 0, 0};
    auto& ai = world.AddComponent<AI::AIComponent>(id);
    ai.behaviorTreeName = "invalid";
    for (int i = 0; i < 3; ++i)
    {
        system.Update(world, 0.1f);
        EXPECT_NEAR(transform.position.x, 3.0f, 0.001f);
        EXPECT_TRUE(ai.currentPath.empty());
    }
    EXPECT_EQ(tick, 3);
}

TEST(Wave9AiStreamingWorld_DegenerateAndBadIndexGeometry)
{
    const std::vector<Vec> line{{0, 0, 0}, {1, 0, 0}, {2, 0, 0}};
    for (const auto& indices : std::vector<std::vector<uint32_t>>{{0, 1, 2}, {0, 0, 0}, {0, 1, 3}})
    {
        const auto mesh = AI::NavMeshBuilder::Build(line, indices, {});
        EXPECT_TRUE(!mesh || mesh->triangles.empty());
    }
}

TEST(Wave9AiStreamingWorld_ValidFloorPath)
{
    const auto mesh = WalkableFloor();
    ASSERT_TRUE(mesh && !mesh->triangles.empty());
    const AI::NavMeshQuery query(mesh.get());
    EXPECT_TRUE(query.FindNearestPoint({4, 1, 4}, 3.0f).hit);
    const auto result = query.FindPath({{4, 0, 4}, {16, 0, 16}});
    ASSERT_TRUE(result.found);
    ASSERT_TRUE(result.path.size() >= 2u);
    EXPECT_NEAR(result.path.front().position.x, 4.0f, 0.01f);
    EXPECT_NEAR(result.path.back().position.z, 16.0f, 0.01f);
}

TEST(Wave9AiStreamingWorld_InvalidEndpointsDoNotEnterCache)
{
    const auto mesh = WalkableFloor();
    ASSERT_TRUE(mesh && !mesh->triangles.empty());
    const AI::NavMeshQuery query(mesh.get());
    for (const float bad : {kNaN, kInf})
    {
        EXPECT_FALSE(query.FindNearestPoint({bad, 1, 4}).hit);
        EXPECT_FALSE(query.FindPath({{4, bad, 4}, {16, 0, 16}}).found);
        EXPECT_FALSE(query.FindPathCached({{4, 0, 4}, {16, 0, bad}}, 1.0f).found);
    }
    EXPECT_EQ(query.GetPathCacheSize(), 0u);
}

TEST(Wave9AiStreamingWorld_ConnectedTrianglesRequireIntermediateWaypoint)
{
    // A fixed corridor keeps this test independent of optional Recast polygon simplification.
    AI::NavMeshData mesh{};
    mesh.vertices = {{{0, 0, 0}}, {{0, 0, 4}}, {{4, 0, 0}}, {{4, 0, 4}}, {{8, 0, 0}}};
    mesh.triangles.resize(3);
    for (uint32_t i = 0; i < 3; ++i)
    {
        auto& triangle = mesh.triangles[i];
        triangle.indices[0] = i;
        triangle.indices[1] = i + 1;
        triangle.indices[2] = i + 2;
        triangle.neighborTriangles[0] = i == 0 ? UINT32_MAX : i - 1;
        triangle.neighborTriangles[1] = i == 2 ? UINT32_MAX : i + 1;
        triangle.neighborTriangles[2] = UINT32_MAX;
        triangle.normal = {0, 1, 0};
        triangle.area = 8.0f;
        triangle.flags = 1;
        const auto& a = mesh.vertices[i].position;
        const auto& b = mesh.vertices[i + 1].position;
        const auto& c = mesh.vertices[i + 2].position;
        triangle.centroid = {(a.x + b.x + c.x) / 3.0f, 0, (a.z + b.z + c.z) / 3.0f};
    }
    const AI::NavMeshQuery query(&mesh);
    const AI::PathRequest request{{1, 0, 1}, {6, 0, 1}};
    const auto result = query.FindPath(request);
    ASSERT_TRUE(result.found);
    ASSERT_EQ(result.path.size(), 3u);
    EXPECT_EQ(result.path[1].triangleIndex, 1u);
    mesh.triangles[1].neighborTriangles[1] = 77;
    EXPECT_FALSE(query.FindPath(request).found);
}

TEST(Wave9AiStreamingWorld_InvalidObstacleIsNotRegistered)
{
    auto& obstacles = AI::NavMeshObstacleManager::GetInstance();
    const auto before = obstacles.GetObstacleCount();
    AI::ObstacleDesc obstacle{};
    obstacle.shape = AI::ObstacleShape::Cylinder;
    obstacle.radius = -1.0f;
    EXPECT_EQ(obstacles.AddObstacle(obstacle), AI::InvalidObstacleHandle);
    obstacle.radius = kMaxFloat;
    obstacle.position.x = kMaxFloat;
    EXPECT_EQ(obstacles.AddObstacle(obstacle), AI::InvalidObstacleHandle);
    EXPECT_EQ(obstacles.GetObstacleCount(), before);
}

TEST(Wave9AiStreamingWorld_InvalidSearchAndAgentRadii)
{
    const auto mesh = WalkableFloor();
    ASSERT_TRUE(mesh && !mesh->triangles.empty());
    const AI::NavMeshQuery query(mesh.get());
    for (const float bad : {-1.0f, kNaN, kInf})
    {
        EXPECT_FALSE(query.FindNearestPoint({4, 0, 4}, bad).hit);
        EXPECT_FALSE(query.FindPath({{4, 0, 4}, {16, 0, 16}, bad}).found);
    }
}

TEST(Wave9AiStreamingWorld_CorruptTriangleCannotProject)
{
    auto mesh = WalkableFloor();
    ASSERT_TRUE(mesh && !mesh->triangles.empty());
    for (auto& triangle : mesh->triangles)
    {
        triangle.indices[0] = UINT32_MAX;
    }
    const AI::NavMeshQuery query(mesh.get());
    EXPECT_FALSE(query.FindNearestPoint({4, 0, 4}).hit);
    EXPECT_FALSE(query.FindPath({{4, 0, 4}, {16, 0, 16}}).found);
}

TEST(Wave9AiStreamingWorld_PerceptionRejectsBadStimuli)
{
    const Vec forward{0, 0, 1};
    EXPECT_TRUE(AI::Perception::CanSee({}, forward, forward, 90.0f, 2.0f));
    EXPECT_FALSE(AI::Perception::CanSee({kInf, 0, 0}, forward, forward, 90.0f, 2.0f));
    EXPECT_FALSE(AI::Perception::CanSee({}, forward, {0, 0, kNaN}, 90.0f, 2.0f));
    EXPECT_FALSE(AI::Perception::CanHear({}, {kNaN, 0, 0}, 2.0f));
    for (const float bad : {-1.0f, 0.0f, kNaN, kInf})
    {
        EXPECT_FALSE(AI::Perception::CanSee({}, forward, forward, bad, 2.0f));
        EXPECT_FALSE(AI::Perception::CanSee({}, forward, forward, 90.0f, bad));
    }
}

TEST(Wave9AiStreamingWorld_InvalidMemoryIsNotRecorded)
{
    AI::PerceptionComponent perception{};
    perception.Remember(7, {0, kNaN, 0}, 1.0f);
    EXPECT_TRUE(perception.GetMemory(7) == nullptr);
    perception.Remember(7, {3, 0, 0}, 2.0f);
    perception.Remember(7, {kInf, 0, 0}, 3.0f);
    ASSERT_TRUE(perception.GetMemory(7) != nullptr);
    EXPECT_NEAR(perception.GetMemory(7)->lastSeenPosition.x, 3.0f, 0.001f);
}

TEST(Wave9AiStreamingWorld_ParallelPerceptionRejectsInvalidSnapshots)
{
    ::World world{};
    const auto id = world.CreateEntity("wave9-observer");
    auto& transform = world.AddComponent<Transform>(id);
    transform.position = {};
    auto& perception = world.AddComponent<AI::PerceptionComponent>(id);
    AI::ParallelPerceptionSystem system{};
    system.Initialize({-50, -50, -50}, {50, 50, 50});
    system.RebuildSpatialIndex(world);
    system.AddActiveSound(101, {kInf, 0, 0}, 5.0f);
    system.AddActiveSound(102, {1, 0, 0}, 5.0f);
    system.UpdateAllAgents(world, 1.0f);
    EXPECT_EQ(system.GetLastAgentCount(), 1u);
    EXPECT_TRUE(perception.GetMemory(101) == nullptr);
    EXPECT_TRUE(perception.GetMemory(102) != nullptr);
    transform.position.z = kNaN;
    system.RebuildSpatialIndex(world);
    system.UpdateAllAgents(world, 2.0f);
    EXPECT_EQ(system.GetLastAgentCount(), 0u);
    EXPECT_EQ(system.GetSpatialEntityCount(), 0u);
}

TEST(Wave9AiStreamingWorld_CoincidentSteering)
{
    const Vec point{3, 0, 1};
    for (const Vec velocity :
         {AI::SteeringBehaviors::Seek(point, point, 4.0f), AI::SteeringBehaviors::Flee(point, point, 4.0f),
          AI::SteeringBehaviors::Separation(point, {point, {kNaN, 0, 0}}, 3.0f)})
    {
        EXPECT_TRUE(FiniteVector(velocity));
        EXPECT_NEAR(velocity.x, 0.0f, 0.001f);
        EXPECT_NEAR(velocity.z, 0.0f, 0.001f);
    }
}

TEST(Wave9AiStreamingWorld_CoincidentAvoidance)
{
    auto& solver = AI::CollisionAvoidanceSystem::GetInstance();
    solver.Initialize();
    for (uint32_t id : {1u, 2u})
    {
        solver.RegisterAgent(id);
        solver.UpdateAgentState(id, {2, 0, 1}, {});
        solver.SetPreferredVelocity(id, {1, 0, 0});
    }
    const auto results = solver.Solve(0.016f);
    solver.Shutdown();
    EXPECT_EQ(results.size(), 2u);
    for (const auto& result : results)
    {
        EXPECT_TRUE(FiniteVector(result.safeVelocity));
    }
}

TEST(Wave9AiStreamingWorld_LoadBoundaryHysteresis)
{
    StreamingFixture fixture{};
    EXPECT_GE(fixture.manager.GetConfig().unloadRadius, 110.0f);
    for (int i = 0; i < 8; ++i)
    {
        fixture.Move(100.0f);
        fixture.Move(102.0f);
        EXPECT_TRUE(fixture.manager.GetAreaState(fixture.area.areaId) == Stream::AreaState::Loaded);
    }
    EXPECT_EQ(fixture.loads, 1);
    EXPECT_EQ(fixture.unloads, 0);
    fixture.Move(112.0f);
    EXPECT_EQ(fixture.unloads, 1);
    EXPECT_TRUE(fixture.manager.GetLoadedAreas().empty());
}

TEST(Wave9AiStreamingWorld_DirectionalPreloadStaysLoaded)
{
    StreamingFixture fixture{};
    auto config = fixture.manager.GetConfig();
    config.directionalBias = 0.5f;
    fixture.manager.SetConfig(config);
    fixture.manager.SetPlayerState({150, 0, 0}, {-1, 0, 0}, {-1, 0, 0});
    for (int i = 0; i < 4; ++i)
    {
        fixture.manager.Update(1.0f);
    }
    EXPECT_EQ(fixture.loads, 1);
    EXPECT_EQ(fixture.unloads, 0);
}

TEST(Wave9AiStreamingWorld_InvalidStreamingConfig)
{
    StreamingFixture fixture{};
    auto config = fixture.manager.GetConfig();
    config.loadRadius = -1;
    config.unloadRadius = kInf;
    config.hysteresisMargin = kNaN;
    fixture.manager.SetConfig(config);
    const auto& safe = fixture.manager.GetConfig();
    EXPECT_TRUE(std::isfinite(safe.unloadRadius));
    EXPECT_GE(safe.loadRadius, 0.0f);
    EXPECT_GT(safe.hysteresisMargin, 0.0f);
    EXPECT_GE(safe.unloadRadius, safe.loadRadius + safe.hysteresisMargin);
}

TEST(Wave9AiStreamingWorld_InvalidPlayerStateIsAtomic)
{
    StreamingFixture fixture{};
    fixture.Move(0.0f);
    for (const float bad : {kNaN, kInf})
    {
        fixture.manager.SetPlayerState({bad, 0, 0}, {}, {});
        fixture.manager.Update(1.0f);
        fixture.manager.SetPlayerState({5000, 0, 0}, {0, bad, 0}, {});
        fixture.manager.Update(1.0f);
        EXPECT_EQ(fixture.manager.GetCurrentArea(), fixture.area.areaId);
        EXPECT_TRUE(fixture.manager.GetAreaState(fixture.area.areaId) == Stream::AreaState::Loaded);
    }
    EXPECT_EQ(fixture.unloads, 0);
}

TEST(Wave9AiStreamingWorld_UnregisterRetiresPendingLoad)
{
    StreamingFixture fixture{};
    Stream::SceneManifest manifest{};
    manifest.meshPaths.push_back("wave9_missing_area_asset.mesh");
    const auto id = fixture.area.areaId;
    fixture.manager.SetManifest(id, std::move(manifest));
    fixture.Move(0.0f);
    ASSERT_TRUE(fixture.manager.GetAreaState(id) == Stream::AreaState::Loading);
    fixture.manager.UnregisterArea(id);
    EXPECT_EQ(Stream::DirectStorageLoader::GetInstance().GetStats().pendingRequests, 0u);
    EXPECT_FALSE(fixture.manager.GetAssetLoader().HasManifest(id));
    EXPECT_FALSE(fixture.manager.GetAssetLoader().IsAreaLoadComplete(id));
    EXPECT_EQ(fixture.manager.GetCurrentArea(), Stream::INVALID_AREA_ID);
    fixture.manager.RegisterArea(fixture.area, Stream::SceneManifest{});
    fixture.Move(0.0f);
    EXPECT_EQ(fixture.loads, 1);
    fixture.manager.UnregisterArea(id);
    EXPECT_TRUE(fixture.manager.GetLoadedAreas().empty());
}

TEST(Wave9AiStreamingWorld_ShutdownClearsPendingLoadedAndCallbacks)
{
    StreamingFixture fixture{};
    fixture.Move(0.0f);
    ASSERT_EQ(fixture.loads, 1);
    auto pending = fixture.area;
    ++pending.areaId;
    Stream::SceneManifest manifest{};
    manifest.texturePaths.push_back("wave9_missing_area_asset.texture");
    fixture.manager.RegisterArea(pending, std::move(manifest));
    fixture.Move(0.0f);
    ASSERT_TRUE(fixture.manager.GetAreaState(pending.areaId) == Stream::AreaState::Loading);
    fixture.manager.Shutdown();
    fixture.manager.Initialize();
    fixture.Move(0.0f);
    EXPECT_EQ(fixture.manager.GetCurrentArea(), Stream::INVALID_AREA_ID);
    EXPECT_TRUE(fixture.manager.GetLoadedAreas().empty());
    EXPECT_FALSE(fixture.manager.GetAssetLoader().HasManifest(pending.areaId));
    EXPECT_EQ(Stream::DirectStorageLoader::GetInstance().GetStats().pendingRequests, 0u);
    fixture.manager.RegisterArea(fixture.area, Stream::SceneManifest{});
    fixture.Move(0.0f);
    EXPECT_TRUE(fixture.manager.GetAreaState(fixture.area.areaId) == Stream::AreaState::Loaded);
    EXPECT_EQ(fixture.loads, 1);
}

TEST(Wave9AiStreamingWorld_UnregisterAndShutdownReleaseCompletedBuffers)
{
    namespace fs = std::filesystem;
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const fs::path directory = "wave9_area_" + std::to_string(stamp);
    const auto asset = directory / "fixture.mesh";
    ASSERT_TRUE(fs::create_directory(directory));
    auto cleanup = Spark::MakeScopeExit(
        [&]()
        {
            std::error_code error{};
            fs::remove(asset, error);
            fs::remove(directory, error);
        });
    {
        std::ofstream output(asset, std::ios::binary);
        output << "wave9";
        output.close();
        ASSERT_TRUE(output.good());
    }

    StreamingFixture fixture{};
    auto& loader = Stream::DirectStorageLoader::GetInstance();
    Stream::SceneManifest manifest{};
    manifest.meshPaths.push_back(asset.generic_string());
    const auto id = fixture.area.areaId;
    const auto baseline = loader.GetRetainedBufferCount();
    for (int cycle = 0; cycle < 2; ++cycle)
    {
        fixture.manager.RegisterArea(fixture.area, manifest);
        fixture.Move(0.0f);
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (fixture.manager.GetAreaState(id) == Stream::AreaState::Loading &&
               std::chrono::steady_clock::now() < deadline)
        {
            fixture.manager.Update(0.05f);
            std::this_thread::yield();
        }
        ASSERT_TRUE(fixture.manager.GetAreaState(id) == Stream::AreaState::Loaded);
        ASSERT_EQ(fixture.manager.GetAssetLoader().GetLoadedAssetCount(id), 1u);
        EXPECT_EQ(loader.GetRetainedBufferCount(), baseline + 1);
        if (cycle == 0)
        {
            fixture.manager.UnregisterArea(id);
        }
        else
        {
            fixture.manager.Shutdown();
        }
        EXPECT_EQ(loader.GetRetainedBufferCount(), baseline);
        EXPECT_EQ(fixture.manager.GetAssetLoader().GetLoadedAssetCount(id), 0u);
    }
}

TEST(Wave9AiStreamingWorld_OriginThresholdAndInvalidReference)
{
    Spark::World::WorldOriginSystem origin{};
    entt::registry registry{};
    for (const float bad : {0.0f, -1.0f, kNaN, kInf})
    {
        origin.SetRebasingThreshold(bad);
        EXPECT_TRUE(std::isfinite(origin.GetRebasingThreshold()));
        EXPECT_GE(origin.GetRebasingThreshold(), 1.0f);
        EXPECT_FALSE(origin.Update(registry, {0.25f, 0, 0}));
    }
    EXPECT_FALSE(origin.Update(registry, {kNaN, 0, 0}));
    EXPECT_FALSE(origin.Update(registry, {0, 0, kInf}));
    EXPECT_EQ(origin.GetStats().totalRebases, 0u);
    EXPECT_TRUE(FiniteVector(origin.LocalToAbsolute({kNaN, 0, 0})));
    EXPECT_TRUE(FiniteVector(origin.AbsoluteToLocal({0, 0, kInf})));
    EXPECT_TRUE(FiniteVector(origin.AbsoluteDoubleToLocal({1e300, 0, 0})));
}

TEST(Wave9AiStreamingWorld_OriginPreservesSubMeterPrecision)
{
    Spark::World::WorldOriginSystem origin{};
    entt::registry registry{};
    ASSERT_TRUE(origin.Update(registry, {20000000, 0, 0}));
    ASSERT_TRUE(origin.Update(registry, {100000.125f, 0, -150000}));
    EXPECT_NEAR(origin.GetAccumulatedOffsetDouble().x, 20100000.125, 1e-8);
    const Vec local{0.03125f, 3, 0.0625f};
    const auto absolute = origin.LocalToAbsoluteDouble(local);
    EXPECT_NEAR(absolute.x, 20100000.15625, 1e-8);
    const auto restored = origin.AbsoluteDoubleToLocal(absolute);
    EXPECT_NEAR(restored.x, local.x, 1e-6f);
    EXPECT_NEAR(restored.z, local.z, 1e-6f);
    origin.Reset();
    origin.ForceRebase(registry, {150000, 0, 0});
    EXPECT_NEAR(origin.AbsoluteToLocal(origin.LocalToAbsolute(local)).x, local.x, 1e-6f);
}

TEST(Wave9AiStreamingWorld_OverflowRejectsWholeShift)
{
    Spark::World::WorldOriginSystem origin{};
    entt::registry registry{};
    auto& extreme = registry.emplace<Transform>(registry.create());
    extreme.position = {-kMaxFloat, 0, 0};
    auto& other = registry.emplace<Transform>(registry.create());
    other.position = {40, 0, 0};
    int calls = 0;
    origin.RegisterRebaseCallback([&calls](const Vec&) { ++calls; });
    EXPECT_FALSE(origin.Update(registry, {kMaxFloat, 0, 0}));
    EXPECT_EQ(calls, 0);
    EXPECT_NEAR(other.position.x, 40.0f, 0.01f);
    EXPECT_EQ(origin.GetStats().totalRebases, 0u);
    registry.clear();
    origin.ForceRebase(registry, {kMaxFloat, 0, 0});
    origin.ForceRebase(registry, {kMaxFloat, 0, 0});
    EXPECT_EQ(calls, 1);
    EXPECT_TRUE(FiniteVector(origin.GetAccumulatedOffset()));
}

TEST(Wave9AiStreamingWorld_ReferenceMayAliasTransformAndResetDropsCallbacks)
{
    Spark::World::WorldOriginSystem origin{};
    entt::registry registry{};
    auto& reference = registry.emplace<Transform>(registry.create());
    reference.position = {120000, 0, 0};
    float shift = 0.0f;
    origin.RegisterRebaseCallback([&shift](const Vec& offset) { shift = offset.x; });
    ASSERT_TRUE(origin.Update(registry, reference.position));
    EXPECT_NEAR(reference.position.x, 0.0f, 0.01f);
    EXPECT_NEAR(shift, 120000.0f, 0.01f);
    origin.Reset();
    origin.ForceRebase(registry, {10, 0, 0});
    EXPECT_NEAR(shift, 120000.0f, 0.01f);
    EXPECT_NEAR(origin.GetAccumulatedOffset().x, 10.0f, 0.01f);
}

TEST(Wave9AiStreamingWorld_ExtremeGridCells)
{
    for (const float size : {0.0f, -1.0f, kNaN, 0.001f})
    {
        Spark::World::SpatialGrid grid(size);
        const auto coord = grid.WorldToCell(1e15f, -1e15f);
        EXPECT_GT(coord.x, 0);
        EXPECT_LT(coord.z, 0);
        EXPECT_EQ(grid.WorldToCell(kNaN, kInf).x, 0);
        const auto entity = static_cast<entt::entity>(9);
        grid.AddEntity(entity, 1e15f, -1e15f);
        grid.MoveEntity(entity, kNaN, 1.0f);
        EXPECT_TRUE(grid.GetEntityCell(entity) == grid.GetCell(coord));
        EXPECT_EQ(grid.GetEntitiesInRadius(0, 0, kMaxFloat).size(), 1u);
    }
}

TEST(Wave9AiStreamingWorld_InvalidGridSnapshotPreservesActiveCell)
{
    Spark::World::SpatialGrid grid(10.0f, 1.0f);
    const auto entity = static_cast<entt::entity>(3);
    grid.AddEntity(entity, 1000, 0);
    grid.UpdateCellStates({{kInf, 0}}, 10.0f, 2.0f);
    EXPECT_EQ(grid.GetActiveCellCount(), 1);
    grid.UpdateCellStates({{0, 0}}, 10.0f, 2.0f);
    EXPECT_EQ(grid.GetActiveCellCount(), 0);
}

TEST(Wave9AiStreamingWorld_InvalidTriggerGeometry)
{
    auto& triggers = Spark::World::ProximityTriggerSystem::GetInstance();
    triggers.Initialize();
    EXPECT_EQ(triggers.CreateSphereTrigger({}, kNaN, {}, {}), 0u);
    EXPECT_EQ(triggers.CreateAABBTrigger({kInf, 0, 0}, {1, 1, 1}, {}, {}), 0u);
    EXPECT_EQ(triggers.GetTotalTriggerCount(), 0u);
    triggers.Shutdown();
}

TEST(Wave9AiStreamingWorld_InvalidClockInputPreservesTime)
{
    auto clock = Spark::TimeOfDaySystem::GetInstance();
    clock.SetPaused(false);
    clock.SetTimeScale(60.0f);
    clock.SetTimeOfDay(12.5f);
    for (const float bad : {kInf, kNaN})
    {
        clock.SetTimeOfDay(bad);
        clock.SetTimeScale(bad);
        clock.Update(bad);
    }
    clock.Update(-1.0f);
    EXPECT_EQ(clock.GetTimeString(), std::string("12:30"));
    EXPECT_NEAR(clock.GetTimeScale(), 60.0f, 0.001f);
}

TEST(Wave9AiStreamingWorld_HugeClockStepWrapsAndSaturates)
{
    auto clock = Spark::TimeOfDaySystem::GetInstance();
    clock.SetPaused(false);
    clock.SetTimeOfDay(3.0f);
    clock.SetTimeScale(1.0f);
    const int before = clock.GetDayCount();
    clock.Update(1e8f);
    EXPECT_NEAR(clock.GetTimeOfDay(), 3.0 + std::fmod(1e8, 86400.0) / 3600.0, 0.0001);
    EXPECT_EQ(clock.GetDayCount() - before, 1157);
    clock.SetTimeScale(kMaxFloat);
    clock.Update(kMaxFloat);
    EXPECT_EQ(clock.GetDayCount(), std::numeric_limits<int>::max());
    EXPECT_GE(clock.GetTimeOfDay(), 0.0f);
    EXPECT_LT(clock.GetTimeOfDay(), 24.0f);
    EXPECT_TRUE(FiniteVector(clock.GetSunDirection()));
    EXPECT_EQ(clock.GetTimeString().size(), 5u);
}
