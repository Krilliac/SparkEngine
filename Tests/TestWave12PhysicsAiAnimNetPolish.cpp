// Production boundary and recovery checks for the Wave 12 engine systems.
#include "TestFramework.h"

#include "Engine/AI/AIBudgetLimiter.h"
#include "Engine/AI/AIDirector.h"
#include "Engine/AI/EnvironmentQuery.h"
#include "Engine/Animation/AnimNotify.h"
#include "Engine/Animation/BlendSpace.h"
#include "Engine/Replay/ReplaySystem.h"
#include "Engine/SaveSystem/FreezeSystem.h"
#include "Engine/SaveSystem/SaveFileCodec.h"
#include "Physics/ClothSimulation.h"
#include "Physics/CollisionSystem.h"

#ifdef SPARK_TEST_HAS_NETWORKING
#include "Engine/Networking/ConnectionScope.h"
#include "Engine/Networking/ConnectionScopeFilter.h"
#include "Engine/Networking/DatablockRegistry.h"
#include "Engine/Networking/InstabilitySimulator.h"
#include "Engine/Networking/SubTickInput.h"
#include "Utils/ScopeGuard.h"
#ifdef ENABLE_NETWORKING
#include "Engine/Networking/AreaServer.h"
#include "Engine/Networking/DedicatedServer.h"
#include "Engine/Networking/INetworkRuntime.h"
#include "Engine/Networking/WorldServer.h"
#endif
#endif

#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace Wave12Physics
{
    constexpr float Huge = (std::numeric_limits<float>::max)();
    constexpr float NaN = std::numeric_limits<float>::quiet_NaN();
    Spark::Physics::ClothDescriptor SmallCloth()
    {
        Spark::Physics::ClothDescriptor desc;
        desc.width = 2;
        desc.height = 2;
        return desc;
    }
    bool Finite(const DirectX::XMFLOAT3& value)
    {
        return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
    }
} // namespace Wave12Physics

TEST(Wave12EngineSystems_PhysicsLargeBoxCenterAvoidsOverflow)
{
    const ::BoundingBox box({Wave12Physics::Huge * 0.5f, 0, 0}, {Wave12Physics::Huge, 2, 2});
    const auto center = box.GetCenter();
    EXPECT_TRUE(Wave12Physics::Finite(center));
    EXPECT_EQ(center.x, Wave12Physics::Huge * 0.75f);
}

TEST(Wave12EngineSystems_PhysicsOppositeBoxExtentsRemainFinite)
{
    const ::BoundingBox box({-Wave12Physics::Huge, -1, -1}, {Wave12Physics::Huge, 1, 1});
    EXPECT_EQ(box.GetExtents().x, Wave12Physics::Huge);
    EXPECT_EQ(box.GetCenter().x, 0.0f);
}

TEST(Wave12EngineSystems_PhysicsRayLargeProductCancellation)
{
    const ::Ray ray({-Wave12Physics::Huge, 0, 0}, {Wave12Physics::Huge, 0, 0});
    const auto point = ray.GetPoint(2.0f);
    EXPECT_TRUE(Wave12Physics::Finite(point));
    EXPECT_EQ(point.x, Wave12Physics::Huge);
}

TEST(Wave12EngineSystems_PhysicsRayUnrepresentablePointPreservesOrigin)
{
    const ::Ray ray({Wave12Physics::Huge, 2, 3}, {Wave12Physics::Huge, 0, 0});
    const auto point = ray.GetPoint(2.0f);
    EXPECT_EQ(point.x, ray.Origin.x);
    EXPECT_EQ(point.y, ray.Origin.y);
}

TEST(Wave12EngineSystems_PhysicsLerpOppositeExtremeEndpoints)
{
    const auto point = CollisionSystem::Vector3Lerp({-Wave12Physics::Huge, 1, 3}, {Wave12Physics::Huge, 3, 5}, 0.5f);
    EXPECT_TRUE(Wave12Physics::Finite(point));
    EXPECT_NEAR(point.x, 0.0f, 0.001f);
    EXPECT_EQ(point.y, 2.0f);
}

TEST(Wave12EngineSystems_PhysicsClothRejectsNonFiniteMass)
{
    Spark::Physics::ClothSimulation cloth;
    auto desc = Wave12Physics::SmallCloth();
    desc.mass = Wave12Physics::NaN;
    EXPECT_EQ(cloth.CreateCloth(desc), 0u);
    EXPECT_EQ(cloth.GetInstanceCount(), size_t{0});
}

TEST(Wave12EngineSystems_PhysicsClothRejectsReciprocalMassOverflow)
{
    Spark::Physics::ClothSimulation cloth;
    auto desc = Wave12Physics::SmallCloth();
    desc.mass = std::numeric_limits<float>::denorm_min();
    EXPECT_EQ(cloth.CreateCloth(desc), 0u);
}

TEST(Wave12EngineSystems_PhysicsClothRejectsNonFiniteOrigin)
{
    Spark::Physics::ClothSimulation cloth;
    auto desc = Wave12Physics::SmallCloth();
    desc.origin.z = Wave12Physics::NaN;
    EXPECT_EQ(cloth.CreateCloth(desc), 0u);
}

TEST(Wave12EngineSystems_PhysicsClothRejectsOverflowingGrid)
{
    Spark::Physics::ClothSimulation cloth;
    auto desc = Wave12Physics::SmallCloth();
    desc.origin.x = Wave12Physics::Huge;
    desc.spacing = Wave12Physics::Huge;
    EXPECT_EQ(cloth.CreateCloth(desc), 0u);
}

TEST(Wave12EngineSystems_PhysicsClothRejectsUnboundedSolverIterations)
{
    Spark::Physics::ClothSimulation cloth;
    auto desc = Wave12Physics::SmallCloth();
    desc.solverIterations = (std::numeric_limits<int>::max)();
    EXPECT_EQ(cloth.CreateCloth(desc), 0u);
}

TEST(Wave12EngineSystems_PhysicsClothRejectsNaNDamping)
{
    Spark::Physics::ClothSimulation cloth;
    auto desc = Wave12Physics::SmallCloth();
    desc.damping = Wave12Physics::NaN;
    EXPECT_EQ(cloth.CreateCloth(desc), 0u);
}

TEST(Wave12EngineSystems_PhysicsClothInvalidPinPreservesParticle)
{
    Spark::Physics::ClothSimulation cloth;
    const auto id = cloth.CreateCloth(Wave12Physics::SmallCloth());
    ASSERT_NE(id, 0u);
    const auto original = cloth.GetParticles(id)[0].position;
    cloth.PinParticle(id, 0, {Wave12Physics::NaN, 0, 0});
    EXPECT_FALSE(cloth.GetParticles(id)[0].pinned);
    EXPECT_EQ(cloth.GetParticles(id)[0].position.x, original.x);
}

TEST(Wave12EngineSystems_PhysicsClothNaNTickPreservesMotion)
{
    Spark::Physics::ClothSimulation cloth;
    const auto id = cloth.CreateCloth(Wave12Physics::SmallCloth());
    ASSERT_NE(id, 0u);
    cloth.Update(0.016f);
    const auto original = cloth.GetParticles(id)[0];
    cloth.Update(Wave12Physics::NaN);
    EXPECT_EQ(cloth.GetParticles(id)[0].position.y, original.position.y);
    EXPECT_EQ(cloth.GetParticles(id)[0].velocity.y, original.velocity.y);
    cloth.Update(0.016f);
    EXPECT_TRUE(Wave12Physics::Finite(cloth.GetParticles(id)[0].position));
}

TEST(Wave12EngineSystems_PhysicsClothExtremeTickUsesBoundedCatchup)
{
    Spark::Physics::ClothSimulation cloth;
    Spark::Physics::ClothSimulation reference;
    const auto id = cloth.CreateCloth(Wave12Physics::SmallCloth());
    const auto referenceId = reference.CreateCloth(Wave12Physics::SmallCloth());
    ASSERT_NE(id, 0u);
    ASSERT_NE(referenceId, 0u);
    cloth.Update(Wave12Physics::Huge);
    reference.Update(0.1f);
    EXPECT_TRUE(Wave12Physics::Finite(cloth.GetParticles(id)[0].position));
    EXPECT_EQ(cloth.GetParticles(id)[0].position.y, reference.GetParticles(referenceId)[0].position.y);
}

TEST(Wave12EngineSystems_PhysicsClothPlaneNormalIsNormalized)
{
    Spark::Physics::ClothSimulation cloth;
    const auto id = cloth.CreateCloth(Wave12Physics::SmallCloth());
    ASSERT_NE(id, 0u);
    Spark::Physics::ClothCollider plane;
    plane.type = Spark::Physics::ClothCollider::Type::Plane;
    plane.position = {0, 1, 0};
    plane.normal = {0, 2, 0};
    cloth.AddCollider(id, plane);
    cloth.Update(0.016f);
    EXPECT_NEAR(cloth.GetParticles(id)[0].position.y, 1.0f, 0.001f);
}

TEST(Wave12EngineSystems_PhysicsCollapsedLongConstraintMovesBothEndpoints)
{
    Spark::Physics::ClothSimulation cloth;
    auto desc = Wave12Physics::SmallCloth();
    desc.height = 1;
    desc.spacing = Wave12Physics::Huge / 4.0f;
    const auto id = cloth.CreateCloth(desc);
    ASSERT_NE(id, 0u);
    cloth.PinParticle(id, 1, {0.01f, 0, 0});
    cloth.UnpinParticle(id, 1);
    cloth.Update(0.016f);
    const auto& particles = cloth.GetParticles(id);
    ASSERT_EQ(particles.size(), size_t{2});
    EXPECT_TRUE(Wave12Physics::Finite(particles[0].position));
    EXPECT_TRUE(Wave12Physics::Finite(particles[1].position));
    EXPECT_LT(particles[0].position.x, 0.0f);
    EXPECT_GT(particles[1].position.x, 0.01f);
}

TEST(Wave12EngineSystems_PhysicsSphereProjectionLargeFiniteDistance)
{
    Spark::Physics::ClothSimulation cloth;
    auto desc = Wave12Physics::SmallCloth();
    desc.origin.x = 1.0e25f;
    desc.solverIterations = 0;
    const auto id = cloth.CreateCloth(desc);
    ASSERT_NE(id, 0u);
    Spark::Physics::ClothCollider sphere;
    sphere.radius = 2.0e25f;
    cloth.AddCollider(id, sphere);
    cloth.Update(0.016f);
    const auto& position = cloth.GetParticles(id).front().position;
    EXPECT_TRUE(Wave12Physics::Finite(position));
    EXPECT_NEAR(position.x / sphere.radius, 1.0f, 0.0001f);
}

TEST(Wave12EngineSystems_PhysicsInvalidWindDoesNotReplaceValidAcceleration)
{
    Spark::Physics::ClothSimulation cloth;
    const auto id = cloth.CreateCloth(Wave12Physics::SmallCloth());
    ASSERT_NE(id, 0u);
    cloth.SetWind(id, {2, 0, 0});
    cloth.SetWind(id, {3, Wave12Physics::NaN, 0});
    cloth.Update(0.016f);
    const auto& particle = cloth.GetParticles(id).front();
    EXPECT_EQ(particle.acceleration.x, 2.0f);
    EXPECT_TRUE(Wave12Physics::Finite(particle.position));
}

namespace Wave12AI
{
    constexpr float NaN = std::numeric_limits<float>::quiet_NaN();
    constexpr float Infinity = std::numeric_limits<float>::infinity();
    constexpr float Huge = (std::numeric_limits<float>::max)();
} // namespace Wave12AI

TEST(Wave12EngineSystems_AI_DirectorNaNIntensityIgnored)
{
    Spark::AI::AIDirector director;
    director.Console_SetIntensity(0.4f);
    director.Console_SetIntensity(Wave12AI::NaN);
    EXPECT_NEAR(director.GetCurrentIntensity(), 0.4f, 0.0001f);
}

TEST(Wave12EngineSystems_AI_DirectorInfiniteIntensityIgnored)
{
    Spark::AI::AIDirector director;
    director.Console_SetIntensity(0.6f);
    director.Console_SetIntensity(Wave12AI::Infinity);
    EXPECT_NEAR(director.GetCurrentIntensity(), 0.6f, 0.0001f);
}

TEST(Wave12EngineSystems_AI_DirectorInvalidTickDoesNotAdvance)
{
    World world;
    Spark::AI::AIDirector director;
    director.Console_SetIntensity(0.5f);
    director.Update(world, Wave12AI::NaN);
    director.Update(world, Wave12AI::Infinity);
    director.Update(world, -1.0f);
    EXPECT_NEAR(director.GetCurrentIntensity(), 0.5f, 0.0001f);
    EXPECT_TRUE(director.GetCurrentPhase() == Spark::AI::DirectorPhase::BuildUp);
}

TEST(Wave12EngineSystems_AI_DirectorRejectsNaNRange)
{
    World world;
    Spark::AI::AIDirector director;
    director.SetDesiredIntensityRange(0.3f, 0.3f);
    director.SetDesiredIntensityRange(Wave12AI::NaN, 0.9f);
    director.Update(world, 1.0f);
    EXPECT_NEAR(director.GetCurrentIntensity(), 0.3f * (1.0f - std::exp(-0.5f)), 0.0001f);
}

TEST(Wave12EngineSystems_AI_DirectorInvalidDurationsPreservePhase)
{
    World world;
    Spark::AI::AIDirector director;
    director.SetBuildUpDuration(Wave12AI::NaN);
    director.SetPeakDuration(Wave12AI::Infinity);
    director.SetRelaxDuration(-1.0f);
    director.Update(world, 61.0f);
    director.Update(world, 0.0f);
    EXPECT_TRUE(director.GetCurrentPhase() == Spark::AI::DirectorPhase::Peak);
    director.Update(world, 21.0f);
    director.Update(world, 0.0f);
    EXPECT_TRUE(director.GetCurrentPhase() == Spark::AI::DirectorPhase::Relax);
    director.Update(world, 1.0f);
    director.Update(world, 0.0f);
    EXPECT_TRUE(director.GetCurrentPhase() == Spark::AI::DirectorPhase::Relax);
}

TEST(Wave12EngineSystems_AI_DirectorExtremeTicksKeepDifficultyFinite)
{
    World world;
    Spark::AI::AIDirector director;
    director.SetDesiredIntensityRange(0.4f, 0.4f);
    for (int i = 0; i < 6; ++i)
    {
        director.Update(world, Wave12AI::Huge);
        EXPECT_TRUE(std::isfinite(director.GetCurrentIntensity()));
        EXPECT_TRUE(std::isfinite(director.GetCurrentSpawnRate()));
        EXPECT_GE(director.GetMaxConcurrentEnemies(), 0);
        EXPECT_LE(director.GetCurrentIntensity(), 1.0f);
    }
}

TEST(Wave12EngineSystems_AI_BudgetRejectsNonfiniteConfiguration)
{
    Spark::AI::AIBudgetLimiter limiter;
    limiter.SetBudgetMs(7.0f);
    limiter.SetBudgetMs(Wave12AI::NaN);
    limiter.SetBudgetMs(Wave12AI::Infinity);
    limiter.SetBudgetMs(-1.0f);
    EXPECT_NEAR(limiter.GetBudgetMs(), 7.0f, 0.0001f);
}

TEST(Wave12EngineSystems_AI_BudgetZeroStillDefers)
{
    World world;
    Spark::AI::AIBudgetLimiter limiter;
    limiter.SetBudgetMs(0.0f);
    limiter.BeginFrame({0.0f, 0.0f, 0.0f}, world);
    EXPECT_FALSE(limiter.HasBudgetRemaining());
    EXPECT_FALSE(limiter.GetNextAgent().has_value());
    limiter.EndFrame();
    EXPECT_NEAR(limiter.GetLastFrameStats().budgetMs, 0.0f, 0.0001f);
}

TEST(Wave12EngineSystems_AI_GridRejectsNaNRadius)
{
    Spark::AI::GridGenerator generator({0.0f, 0.0f, 0.0f}, Wave12AI::NaN, 1.0f);
    EXPECT_TRUE(generator.Generate().empty());
}

TEST(Wave12EngineSystems_AI_GridRejectsUnrepresentableLoopCount)
{
    Spark::AI::GridGenerator generator({0.0f, 0.0f, 0.0f}, Wave12AI::Huge, 0.001f);
    EXPECT_TRUE(generator.Generate().empty());
}

TEST(Wave12EngineSystems_AI_GridBoundsStoredPositionsAtLargeCoordinates)
{
    constexpr float radius = 0.1f;
    for (const auto center : {DirectX::XMFLOAT3{1000000.0f, 2.0f, 0.0f}, DirectX::XMFLOAT3{0.0f, 2.0f, -1000000.0f}})
    {
        const auto items = Spark::AI::GridGenerator(center, radius, radius).Generate();
        // One axis rounds both offsets to +/-0.125. The other keeps its two boundary points.
        ASSERT_EQ(items.size(), size_t{3});
        for (const auto& item : items)
        {
            const double dx = static_cast<double>(item.position.x) - center.x;
            const double dz = static_cast<double>(item.position.z) - center.z;
            EXPECT_LE(dx * dx + dz * dz, static_cast<double>(radius) * radius);
            EXPECT_EQ(item.position.y, center.y);
        }
    }
}

TEST(Wave12EngineSystems_AI_GridRejectsInvalidSpacing)
{
    Spark::AI::GridGenerator zero({0.0f, 0.0f, 0.0f}, 3.0f, 0.0f);
    Spark::AI::GridGenerator negative({0.0f, 0.0f, 0.0f}, 3.0f, -1.0f);
    EXPECT_TRUE(zero.Generate().empty());
    EXPECT_TRUE(negative.Generate().empty());
}

TEST(Wave12EngineSystems_AI_RingRejectsUnrepresentableRadius)
{
    Spark::AI::RingGenerator generator({0.0f, 0.0f, 0.0f}, 0.0f, Wave12AI::Huge, 16);
    EXPECT_TRUE(generator.Generate().empty());
}

TEST(Wave12EngineSystems_AI_RingRejectsReversedRadii)
{
    Spark::AI::RingGenerator generator({0.0f, 0.0f, 0.0f}, 5.0f, 1.0f, 16);
    EXPECT_TRUE(generator.Generate().empty());
}

TEST(Wave12EngineSystems_AI_ConeRejectsInvalidGeometry)
{
    Spark::AI::ConeGenerator generator({0.0f, 0.0f, 0.0f}, {Wave12AI::NaN, 0.0f, 1.0f}, 10.0f, 45.0f, 16);
    EXPECT_TRUE(generator.Generate().empty());
}

TEST(Wave12EngineSystems_AI_ConeExtremeDistanceProducesFiniteCandidates)
{
    Spark::AI::ConeGenerator generator({0.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, Wave12AI::Huge, 10.0f, 16);
    const auto candidates = generator.Generate();
    ASSERT_FALSE(candidates.empty());
    for (const auto& candidate : candidates)
    {
        EXPECT_TRUE(std::isfinite(candidate.position.x));
        EXPECT_TRUE(std::isfinite(candidate.position.y));
        EXPECT_TRUE(std::isfinite(candidate.position.z));
    }
}

TEST(Wave12EngineSystems_AI_TopItemsRejectsNegativeCount)
{
    Spark::AI::EQSResult result;
    result.items.push_back(Spark::AI::EQSItem{});
    EXPECT_TRUE(result.GetTopItems(-1).empty());
}

TEST(Wave12EngineSystems_AI_TopItemsSkipsNaNScoreBeforeSorting)
{
    Spark::AI::EQSResult result;
    Spark::AI::EQSItem invalid;
    invalid.score = Wave12AI::NaN;
    Spark::AI::EQSItem valid;
    valid.score = 0.75f;
    result.items = {invalid, valid};
    const auto top = result.GetTopItems(2);
    ASSERT_EQ(top.size(), size_t{1});
    EXPECT_NEAR(top.front().score, 0.75f, 0.0001f);
}

TEST(Wave12EngineSystems_AI_GeneratorWorkBoundBeforeAllocation)
{
    const int count = Spark::AI::EQSGenerator::kMaxCandidates + 1;
    Spark::AI::RingGenerator ring({}, 0.0f, 1.0f, count);
    Spark::AI::ConeGenerator cone({}, {1, 0, 0}, 2.0f, 1.0f, count);
    Spark::AI::GridGenerator grid({}, 1000.0f, 1.0f);
    EXPECT_TRUE(ring.Generate().empty());
    EXPECT_TRUE(cone.Generate().empty());
    EXPECT_TRUE(grid.Generate().empty());
}

TEST(Wave12EngineSystems_AI_ExtremeRangeRetainsFractionalDistance)
{
    Spark::AI::EQSItem item;
    item.position = {Wave12AI::Huge * 0.5f, 0, 0};
    Spark::AI::DistanceTest test({}, 0.0f, Wave12AI::Huge);
    Spark::AI::DistanceScorer scorer({}, Wave12AI::Huge);
    EXPECT_TRUE(test.Test(item));
    EXPECT_NEAR(scorer.Score(item), 0.5f, 0.0001f);
}

TEST(Wave12EngineSystems_AI_OppositeExtremePointsPreserveDirection)
{
    Spark::AI::EQSItem item;
    item.position = {Wave12AI::Huge, 0, 0};
    Spark::AI::DirectionScorer scorer({-Wave12AI::Huge, 0, 0}, {Wave12AI::Huge, 0, 0});
    EXPECT_NEAR(scorer.Score(item), 1.0f, 0.0001f);
}

TEST(Wave12EngineSystems_AI_ExtremeCoverLineRetainsPerpendicularDistance)
{
    Spark::AI::EQSItem item;
    item.position = {0, 0, 2};
    Spark::AI::CoverTest test({-Wave12AI::Huge, 0, 0}, {Wave12AI::Huge, 0, 0}, 1.0f);
    EXPECT_TRUE(test.Test(item));
}

TEST(Wave12EngineSystems_AI_NonfiniteScoreNeverBecomesBest)
{
    Spark::AI::EQSResult result;
    result.items.emplace_back().score = Wave12AI::Infinity;
    EXPECT_FALSE(result.HasValidItem());
    EXPECT_TRUE(result.GetBestItem().filtered);
    EXPECT_TRUE(result.GetTopItems(1).empty());
}

TEST(Wave12EngineSystems_AI_ScorerRejectsNaNFromPredicate)
{
    Spark::AI::EQSQuery query;
    query.AddGenerator(std::make_unique<Spark::AI::GridGenerator>(DirectX::XMFLOAT3{0, 0, 0}, 0.0f, 1.0f));
    query.AddScorer(std::make_unique<Spark::AI::PredicateScorer>("invalid", 1.0f, [](const Spark::AI::EQSItem&)
                                                                 { return Wave12AI::NaN; }));
    const auto result = query.Execute();
    EXPECT_EQ(result.totalGenerated, 1);
    EXPECT_EQ(result.totalFiltered, 0);
    EXPECT_FALSE(result.HasValidItem());
}

TEST(Wave12EngineSystems_AI_PredicateRejectsBothInfinitiesBeforeClamping)
{
    Spark::AI::EQSQuery query;
    query.AddGenerator(std::make_unique<Spark::AI::GridGenerator>(DirectX::XMFLOAT3{}, 1.0f, 1.0f));
    const auto score = [](const Spark::AI::EQSItem& item)
    {
        if (item.position.x != 0.0f)
        {
            return std::copysign(Wave12AI::Infinity, item.position.x);
        }
        return 2.0f * item.position.z;
    };
    query.AddScorer(std::make_unique<Spark::AI::PredicateScorer>("mixed", 1.0f, score));
    const auto result = query.Execute();
    EXPECT_EQ(result.totalGenerated, 5);
    const auto ranked = result.GetTopItems(5);
    ASSERT_EQ(ranked.size(), size_t{3});
    EXPECT_EQ(ranked.front().position.z, 1.0f);
    EXPECT_EQ(ranked.front().score, 1.0f);
    EXPECT_EQ(ranked.back().score, 0.0f);
    for (const auto& item : result.items)
    {
        EXPECT_EQ(item.filtered, item.position.x != 0.0f);
    }
}

TEST(Wave12EngineSystems_AI_ExtremeScorerWeightsKeepRelativeContribution)
{
    Spark::AI::EQSQuery query;
    query.AddGenerator(std::make_unique<Spark::AI::GridGenerator>(DirectX::XMFLOAT3{0, 0, 0}, 0.0f, 1.0f));
    query.AddScorer(std::make_unique<Spark::AI::PredicateScorer>("full", Wave12AI::Huge,
                                                                 [](const Spark::AI::EQSItem&) { return 1.0f; }));
    query.AddScorer(std::make_unique<Spark::AI::PredicateScorer>("empty", Wave12AI::Huge,
                                                                 [](const Spark::AI::EQSItem&) { return 0.0f; }));
    const auto result = query.Execute();
    ASSERT_TRUE(result.HasValidItem());
    EXPECT_NEAR(result.GetBestItem().score, 0.5f, 0.0001f);
}

namespace Wave12Animation
{
    // Main-thread test scope owns the singleton's test registrations and clears callbacks on exit.
    struct NotifyScope
    {
        Spark::Animation::AnimNotifyManager& manager = Spark::Animation::AnimNotifyManager::GetInstance();
        NotifyScope()
        {
            manager.Shutdown();
            manager.Initialize();
        }
        ~NotifyScope() { manager.Shutdown(); }
        NotifyScope(const NotifyScope&) = delete;
        NotifyScope& operator=(const NotifyScope&) = delete;
    };

    float NaN()
    {
        return std::numeric_limits<float>::quiet_NaN();
    }
    float Infinity()
    {
        return std::numeric_limits<float>::infinity();
    }
    float Extent()
    {
        return (std::numeric_limits<float>::max)() / 4.0f;
    }

    // Allocation-free lookup over a test-owned blend result.
    float Weight(const Spark::Animation::BlendSpaceResult& result, const std::string& clip)
    {
        float total = 0.0f;
        for (const auto& animation : result.animations)
        {
            EXPECT_TRUE(std::isfinite(animation.weight));
            EXPECT_GE(animation.weight, 0.0f);
            total += animation.weight;
        }
        EXPECT_NEAR(total, 1.0f, 0.0001f);
        for (const auto& animation : result.animations)
        {
            if (animation.animationName == clip)
            {
                return animation.weight;
            }
        }
        return 0.0f;
    }
} // namespace Wave12Animation

TEST(Wave12EngineSystems_AnimationNotifyRejectsNaNTimestamp)
{
    Wave12Animation::NotifyScope scope;
    Spark::Animation::AnimNotifyEvent event;
    event.triggerTime = Wave12Animation::NaN();
    scope.manager.AddNotify("invalid", event);
    EXPECT_EQ(scope.manager.GetTrackCount(), size_t{0});
}

TEST(Wave12EngineSystems_AnimationNotifyRejectsInfiniteTimestamp)
{
    Wave12Animation::NotifyScope scope;
    Spark::Animation::AnimNotifyEvent event;
    event.triggerTime = Wave12Animation::Infinity();
    scope.manager.AddNotify("invalid", event);
    EXPECT_EQ(scope.manager.GetTrackCount(), size_t{0});
}

TEST(Wave12EngineSystems_AnimationNotifyRejectsNegativeTimestamp)
{
    Wave12Animation::NotifyScope scope;
    Spark::Animation::AnimNotifyEvent event;
    event.triggerTime = -1.0f;
    scope.manager.AddNotify("invalid", event);
    EXPECT_EQ(scope.manager.GetTrackCount(), size_t{0});
}

TEST(Wave12EngineSystems_AnimationNotifyRejectsInvalidDuration)
{
    Wave12Animation::NotifyScope scope;
    Spark::Animation::AnimNotifyEvent event;
    event.duration = Wave12Animation::NaN();
    scope.manager.AddNotify("invalid", event);
    event.duration = -1.0f;
    scope.manager.AddNotify("invalid", event);
    EXPECT_EQ(scope.manager.GetTrackCount(), size_t{0});
}

TEST(Wave12EngineSystems_AnimationNotifyRejectsNonFiniteMagnitude)
{
    Wave12Animation::NotifyScope scope;
    Spark::Animation::AnimNotifyEvent event;
    event.magnitude = Wave12Animation::Infinity();
    scope.manager.AddNotify("invalid", event);
    event.magnitude = Wave12Animation::NaN();
    scope.manager.AddNotify("invalid", event);
    EXPECT_EQ(scope.manager.GetTrackCount(), size_t{0});
}

TEST(Wave12EngineSystems_AnimationNotifyInvalidTimesDoNotDispatch)
{
    Wave12Animation::NotifyScope scope;
    Spark::Animation::AnimNotifyEvent event;
    event.triggerTime = 0.5f;
    scope.manager.AddNotify("clip", event);
    int fired = 0;
    scope.manager.OnNotifyTriggered([&fired](const Spark::Animation::AnimNotifyTrigger&) { ++fired; });
    EXPECT_EQ(scope.manager.Evaluate("clip", 1, Wave12Animation::NaN(), 1.0f), 0);
    EXPECT_EQ(scope.manager.Evaluate("clip", 1, 0.0f, Wave12Animation::Infinity()), 0);
    EXPECT_EQ(scope.manager.Evaluate("clip", 1, 0.0f, 1.0f, Wave12Animation::Infinity()), 0);
    EXPECT_EQ(scope.manager.Evaluate("clip", 1, 0.0f, 1.0f, -1.0f), 0);
    EXPECT_EQ(fired, 0);
    EXPECT_EQ(scope.manager.Evaluate("clip", 1, 0.0f, 1.0f), 1);
    EXPECT_EQ(fired, 1);
}

TEST(Wave12EngineSystems_AnimationNotifyEmptyCallbackDoesNotThrow)
{
    Wave12Animation::NotifyScope scope;
    Spark::Animation::AnimNotifyEvent event;
    event.triggerTime = 0.5f;
    scope.manager.AddNotify("clip", event);
    scope.manager.OnNotifyTriggered({});
    EXPECT_EQ(scope.manager.Evaluate("clip", 1, 0.0f, 1.0f), 1);
}

TEST(Wave12EngineSystems_AnimationNotifyTrackRemovesInvalidSortKeys)
{
    Spark::Animation::AnimNotifyTrack track;
    Spark::Animation::AnimNotifyEvent event;
    event.triggerTime = 0.75f;
    track.events.push_back(event);
    event.triggerTime = Wave12Animation::NaN();
    track.events.push_back(event);
    event.triggerTime = -1.0f;
    track.events.push_back(event);
    event.triggerTime = 0.25f;
    track.events.push_back(event);
    event.triggerTime = Wave12Animation::Infinity();
    track.events.push_back(event);
    track.SortByTime();
    ASSERT_EQ(track.events.size(), size_t{2});
    EXPECT_EQ(track.events[0].triggerTime, 0.25f);
    EXPECT_EQ(track.events[1].triggerTime, 0.75f);
}

TEST(Wave12EngineSystems_AnimationExtremeLineMidpoint)
{
    const float h = Wave12Animation::Extent();
    Spark::Animation::BlendSpace2D blend("extreme");
    blend.AddSample({-h, 0.0f}, "left");
    blend.AddSample({h, 0.0f}, "right");
    const auto result = blend.Evaluate(0.0f, 0.0f);
    EXPECT_NEAR(Wave12Animation::Weight(result, "left"), 0.5f, 0.0001f);
    EXPECT_NEAR(Wave12Animation::Weight(result, "right"), 0.5f, 0.0001f);
}

TEST(Wave12EngineSystems_AnimationExtremeLineQuarter)
{
    const float h = Wave12Animation::Extent();
    Spark::Animation::BlendSpace2D blend("extreme");
    blend.AddSample({-h, 0.0f}, "left");
    blend.AddSample({h, 0.0f}, "right");
    const auto result = blend.Evaluate(h / 2.0f, 0.0f);
    EXPECT_NEAR(Wave12Animation::Weight(result, "left"), 0.25f, 0.0001f);
    EXPECT_NEAR(Wave12Animation::Weight(result, "right"), 0.75f, 0.0001f);
}

TEST(Wave12EngineSystems_AnimationExtremeLineEndpoint)
{
    const float h = (std::numeric_limits<float>::max)();
    Spark::Animation::BlendSpace2D blend("extreme");
    blend.AddSample({-h, -h}, "left");
    blend.AddSample({h, h}, "right");
    const auto result = blend.Evaluate(h, h);
    EXPECT_NEAR(Wave12Animation::Weight(result, "right"), 1.0f, 0.0001f);
}

TEST(Wave12EngineSystems_AnimationExtremeCollinearInterpolation)
{
    const float h = Wave12Animation::Extent();
    Spark::Animation::BlendSpace2D blend("extreme");
    blend.AddSample({-h, 0.0f}, "left");
    blend.AddSample({0.0f, 0.0f}, "center");
    blend.AddSample({h, 0.0f}, "right");
    const auto result = blend.Evaluate(h / 2.0f, 0.0f);
    EXPECT_NEAR(Wave12Animation::Weight(result, "center"), 0.5f, 0.0001f);
    EXPECT_NEAR(Wave12Animation::Weight(result, "right"), 0.5f, 0.0001f);
}

TEST(Wave12EngineSystems_AnimationExtremeTriangleInterior)
{
    const float h = Wave12Animation::Extent();
    Spark::Animation::BlendSpace2D blend("extreme");
    blend.AddSample({-h, -h}, "left");
    blend.AddSample({h, -h}, "right");
    blend.AddSample({0.0f, h}, "top");
    const auto result = blend.Evaluate(0.0f, 0.0f);
    EXPECT_NEAR(Wave12Animation::Weight(result, "left"), 0.25f, 0.0001f);
    EXPECT_NEAR(Wave12Animation::Weight(result, "right"), 0.25f, 0.0001f);
    EXPECT_NEAR(Wave12Animation::Weight(result, "top"), 0.5f, 0.0001f);
}

TEST(Wave12EngineSystems_AnimationExtremeTriangleHullProjection)
{
    const float h = Wave12Animation::Extent();
    Spark::Animation::BlendSpace2D blend("extreme");
    blend.AddSample({-h, -h}, "left");
    blend.AddSample({h, -h}, "right");
    blend.AddSample({0.0f, h}, "top");
    const auto result = blend.Evaluate(0.0f, -2.0f * h);
    EXPECT_NEAR(Wave12Animation::Weight(result, "left"), 0.5f, 0.0001f);
    EXPECT_NEAR(Wave12Animation::Weight(result, "right"), 0.5f, 0.0001f);
    EXPECT_NEAR(Wave12Animation::Weight(result, "top"), 0.0f, 0.0001f);
}

TEST(Wave12EngineSystems_AnimationOrdinaryLineInterpolationPreserved)
{
    Spark::Animation::BlendSpace2D blend("ordinary");
    blend.AddSample({0.0f, 0.0f}, "idle");
    blend.AddSample({2.0f, 0.0f}, "run", 1.5f);
    const auto result = blend.Evaluate(0.5f, 1.0f);
    EXPECT_NEAR(Wave12Animation::Weight(result, "idle"), 0.75f, 0.0001f);
    EXPECT_NEAR(Wave12Animation::Weight(result, "run"), 0.25f, 0.0001f);
}

namespace Wave12Save
{
    // v3 has the same metadata fields as v4, without a checksum trailer.
    std::vector<uint8_t> LegacyImage(const std::string& timestamp, const std::string& playTime = "1")
    {
        const std::string metadata = "slot\nmap\nclass\nshot\n" + timestamp + "\n" + playTime + "\n2\n3\n4 5 6\n7\n8\n";
        std::vector<uint8_t> image{'S', 'P', 'R', 'K', 3, 0, 0, 0};
        const auto length = static_cast<uint32_t>(metadata.size());
        for (unsigned shift = 0; shift < 32; shift += 8)
        {
            image.push_back(static_cast<uint8_t>(length >> shift));
        }
        image.insert(image.end(), metadata.begin(), metadata.end());
        image.insert(image.end(), 8, uint8_t{0}); // Empty entity and custom state tables.
        return image;
    }

    struct Record final : Spark::IFreezable
    {
        uint32_t value = 123;
        bool accept = true;
        bool ignoreError = false;
        std::string tag = "physics";

        const char* GetFreezeTag() const override { return tag.c_str(); }

        bool Freeze(Spark::FreezeBuffer& buffer) override
        {
            if (ignoreError)
            {
                buffer.FreezeTag(std::string(Spark::FreezeBuffer::kMaxTagLength + 1u, 'x'));
                return true;
            }
            return buffer.Freeze(value) && accept;
        }
    };

    struct Snapshot
    {
        Spark::FreezeSystem& system = Spark::FreezeSystem::GetInstance();
        Record record;
        Snapshot()
        {
            system.Shutdown();
            system.Initialize();
            system.RegisterSubsystem(&record);
        }
        ~Snapshot() { system.Shutdown(); }
        Snapshot(const Snapshot&) = delete;
        Snapshot& operator=(const Snapshot&) = delete;
    };
} // namespace Wave12Save

TEST(Wave12EngineSystems_SaveRejectsNegativeUnsignedTimestamp)
{
    const auto bytes = Wave12Save::LegacyImage("-1");
    Spark::SaveMetadata metadata;
    metadata.timestamp = 17;
    EXPECT_FALSE(Spark::DecodeSaveMetadataBytes(bytes, "wave12", metadata));
    EXPECT_EQ(metadata.timestamp, uint64_t{17});
    Spark::SaveData data;
    data.metadata.timestamp = 42;
    EXPECT_FALSE(Spark::DecodeSaveFileBytes(bytes, "wave12", data));
    EXPECT_EQ(data.metadata.timestamp, uint64_t{42});
}

TEST(Wave12EngineSystems_SaveTimestampOverflowPreservesOutput)
{
    Spark::SaveData data;
    data.metadata.saveName = "previous";
    EXPECT_FALSE(Spark::DecodeSaveFileBytes(Wave12Save::LegacyImage("18446744073709551616"), "wave12", data));
    EXPECT_EQ(data.metadata.saveName, std::string("previous"));
}

TEST(Wave12EngineSystems_SaveTimestampCannotConsumeAdjacentPlayTime)
{
    Spark::SaveMetadata metadata;
    // A permissive stream could interpret 42.5 as two fields, 42 and .5.
    EXPECT_FALSE(Spark::DecodeSaveMetadataBytes(Wave12Save::LegacyImage("42.5", ""), "wave12", metadata));
}

TEST(Wave12EngineSystems_SaveMaximumTimestampSurvivesMigrationAndChecksum)
{
    Spark::SaveData data;
    ASSERT_TRUE(Spark::DecodeSaveFileBytes(Wave12Save::LegacyImage("18446744073709551615"), "wave12", data));
    EXPECT_EQ(data.metadata.timestamp, (std::numeric_limits<uint64_t>::max)());
    std::string encoded;
    ASSERT_TRUE(Spark::EncodeSaveFileBytes(data, encoded));
    Spark::SaveMetadata metadata;
    const std::vector<uint8_t> bytes(encoded.begin(), encoded.end());
    ASSERT_TRUE(Spark::DecodeSaveMetadataBytes(bytes, "wave12", metadata));
    EXPECT_EQ(metadata.timestamp, data.metadata.timestamp);
}

TEST(Wave12EngineSystems_SaveAggregateMetadataBudgetPreservesBytes)
{
    Spark::SaveData data;
    data.metadata.saveName.assign(Spark::SaveRepresentationLimits::maxMetadataBytes / 2, 'a');
    data.metadata.sceneName = data.metadata.saveName;
    data.metadata.screenshotPath = "x";
    std::string output = "unchanged";
    EXPECT_FALSE(Spark::EncodeSaveFileBytes(data, output));
    EXPECT_EQ(output, std::string("unchanged"));
}

TEST(Wave12EngineSystems_SaveSubsystemRefusalDoesNotPublishPartialSnapshot)
{
    Wave12Save::Snapshot fixture;
    fixture.record.accept = false;
    EXPECT_TRUE(fixture.system.FreezeAll().empty());
    fixture.record.accept = true;
    EXPECT_FALSE(fixture.system.FreezeAll().empty());
}

TEST(Wave12EngineSystems_SaveSubsystemCannotHideWriteFailure)
{
    Wave12Save::Snapshot fixture;
    fixture.record.ignoreError = true;
    EXPECT_TRUE(fixture.system.FreezeAll().empty());
}

TEST(Wave12EngineSystems_SaveRejectsOversizedSubsystemTag)
{
    Wave12Save::Snapshot fixture;
    fixture.record.tag.assign(Spark::FreezeBuffer::kMaxTagLength + 1u, 'x');
    EXPECT_TRUE(fixture.system.FreezeAll().empty());
}

TEST(Wave12EngineSystems_SaveSnapshotWriterRespectsReaderCountLimit)
{
    Wave12Save::Snapshot fixture;
    for (uint32_t i = 0; i < Spark::FreezeSystem::kMaxSubsystemCount; ++i)
    {
        fixture.system.RegisterSubsystem(&fixture.record);
    }
    EXPECT_TRUE(fixture.system.FreezeAll().empty());
}

TEST(Wave12EngineSystems_SaveEverySnapshotPrefixPreservesValue)
{
    Wave12Save::Snapshot fixture;
    auto data = fixture.system.FreezeAll();
    ASSERT_FALSE(data.empty());
    fixture.record.value = 456;
    while (!data.empty())
    {
        data.pop_back();
        EXPECT_FALSE(fixture.system.ThawAll(data));
        EXPECT_EQ(fixture.record.value, 456u);
    }
}

TEST(Wave12EngineSystems_SaveShortFieldCannotBorrowEndTag)
{
    Wave12Save::Snapshot fixture;
    auto data = fixture.system.FreezeAll();
    ASSERT_TRUE(data.size() > 8u);
    data.erase(data.end() - 8); // Final byte of the value, directly before the seven-byte END tag.
    fixture.record.value = 456;
    EXPECT_FALSE(fixture.system.ThawAll(data));
    EXPECT_EQ(fixture.record.value, 456u);
}

TEST(Wave12EngineSystems_SaveDuplicateEndTagRejected)
{
    Wave12Save::Snapshot fixture;
    auto data = fixture.system.FreezeAll();
    ASSERT_TRUE(data.size() > 7u);
    const std::vector<uint8_t> footer(data.end() - 7, data.end());
    data.insert(data.end(), footer.begin(), footer.end());
    EXPECT_FALSE(fixture.system.ThawAll(data));
}

TEST(Wave12EngineSystems_SaveSnapshotValidRoundTripAfterBadFooter)
{
    Wave12Save::Snapshot fixture;
    auto data = fixture.system.FreezeAll();
    ASSERT_FALSE(data.empty());
    data.push_back(0);
    fixture.record.value = 456;
    EXPECT_FALSE(fixture.system.ThawAll(data));
    EXPECT_EQ(fixture.record.value, 456u);
    data.pop_back();
    ASSERT_TRUE(fixture.system.ThawAll(data));
    EXPECT_EQ(fixture.record.value, 123u);
}

TEST(Wave12EngineSystems_SaveFailedReadCannotReinterpretShorterField)
{
    Spark::FreezeBuffer reader(Spark::FreezeBuffer::Mode::Read, {12, 34});
    uint32_t wideField = 1;
    uint16_t narrowField = 2;
    EXPECT_FALSE(reader.Freeze(wideField));
    EXPECT_TRUE(reader.HasError());
    EXPECT_EQ(wideField, 1u);
    EXPECT_FALSE(reader.FreezeLegacy(narrowField, sizeof(narrowField)));
    EXPECT_EQ(narrowField, uint16_t{2});
    EXPECT_FALSE(reader.Freeze(narrowField));
    EXPECT_EQ(narrowField, uint16_t{2});
    EXPECT_EQ(reader.GetReadPosition(), size_t{0});
}

TEST(Wave12EngineSystems_SaveMismatchedCheckpointStopsFollowingReads)
{
    Spark::FreezeBuffer writer(Spark::FreezeBuffer::Mode::Write);
    ASSERT_TRUE(writer.FreezeTag("source"));
    uint32_t value = 11;
    ASSERT_TRUE(writer.Freeze(value));
    Spark::FreezeBuffer reader(Spark::FreezeBuffer::Mode::Read, writer.GetData());
    EXPECT_FALSE(reader.FreezeTag("other"));
    EXPECT_TRUE(reader.HasTagMismatch());
    value = 22;
    EXPECT_FALSE(reader.Freeze(value));
    EXPECT_EQ(value, 22u);
    EXPECT_EQ(reader.GetMismatchFound(), std::string("source"));
}

TEST(Wave12EngineSystems_ReplayRejectedTickCannotAdvanceClock)
{
    Spark::ReplaySystem replay;
    replay.StartRecording();
    replay.RecordFrameTick({}, 0.5f);
    Spark::ReplayEntityState bad;
    bad.velocity.y = std::numeric_limits<float>::infinity();
    replay.RecordFrameTick({bad}, (std::numeric_limits<float>::max)());
    replay.RecordFrameTick({}, 0.25f);
    EXPECT_EQ(replay.GetFrameCount(), size_t{2});
    EXPECT_EQ(replay.GetDuration(), 0.25f);
}

TEST(Wave12EngineSystems_ReplayThrottledTicksAccumulate)
{
    Spark::ReplaySystem replay;
    replay.SetRecordInterval(0.5f);
    replay.StartRecording();
    replay.RecordFrameTick({}, 10.0f);
    replay.RecordFrameTick({}, 0.25f);
    EXPECT_EQ(replay.GetFrameCount(), size_t{1});
    replay.RecordFrameTick({}, 0.25f);
    EXPECT_EQ(replay.GetFrameCount(), size_t{2});
    EXPECT_EQ(replay.GetDuration(), 0.5f);
}

TEST(Wave12EngineSystems_ReplayExplicitFrameEstablishesTickClock)
{
    Spark::ReplaySystem replay;
    replay.StartRecording();
    replay.RecordFrame({}, 5.0f);
    replay.RecordFrame({}, 4.0f);
    replay.RecordFrameTick({}, 0.25f);
    EXPECT_EQ(replay.GetFrameCount(), size_t{2});
    EXPECT_EQ(replay.GetDuration(), 5.25f);
}

TEST(Wave12EngineSystems_ReplayOverflowTickPreservesLastValidTime)
{
    Spark::ReplaySystem replay;
    const float limit = (std::numeric_limits<float>::max)();
    replay.StartRecording();
    replay.RecordFrame({}, limit * 0.5f);
    replay.RecordFrameTick({}, limit);
    EXPECT_EQ(replay.GetFrameCount(), size_t{1});
    replay.RecordFrameTick({}, limit * 0.25f);
    EXPECT_EQ(replay.GetDuration(), limit * 0.75f);
}

TEST(Wave12EngineSystems_ReplayRestartDoesNotInheritExtremeClock)
{
    Spark::ReplaySystem replay;
    replay.StartRecording();
    replay.RecordFrame({}, (std::numeric_limits<float>::max)());
    replay.StartRecording();
    replay.RecordFrameTick({}, 2.0f);
    const auto frame = replay.GetCurrentFrameCopy();
    ASSERT_TRUE(frame.has_value());
    EXPECT_EQ(frame->timestamp, 0.0f);
    EXPECT_EQ(frame->frameNumber, 0u);
}

TEST(Wave12EngineSystems_ReplayHugeReverseStepFreezesAtStart)
{
    Spark::ReplaySystem replay;
    replay.StartRecording();
    replay.RecordFrame({}, 0.0f);
    replay.RecordFrame({}, 8.0f);
    replay.StartPlayback();
    replay.SeekTo(4.0f);
    replay.SetPlaybackSpeed(-64.0f);
    replay.UpdatePlayback((std::numeric_limits<float>::max)());
    EXPECT_EQ(replay.GetPlaybackTime(), 0.0f);
    EXPECT_TRUE(replay.GetPlaybackState() == Spark::PlaybackState::Stopped);
}

TEST(Wave12EngineSystems_ReplayHugeForwardStepSelectsLastFrame)
{
    Spark::ReplaySystem replay;
    replay.StartRecording();
    replay.RecordFrame({}, 0.0f);
    replay.RecordFrame({}, 8.0f);
    replay.StartPlayback();
    replay.SetPlaybackSpeed(64.0f);
    replay.UpdatePlayback((std::numeric_limits<float>::max)());
    EXPECT_EQ(replay.GetPlaybackTime(), 8.0f);
    const auto frame = replay.GetCurrentFrameCopy();
    ASSERT_TRUE(frame.has_value());
    EXPECT_EQ(frame->frameNumber, 1u);
}

TEST(Wave12EngineSystems_ReplaySmallPositiveIntervalInterpolates)
{
    Spark::ReplaySystem replay;
    replay.SetRecordInterval(1.0e-11f);
    replay.StartRecording();
    Spark::ReplayEntityState entity;
    entity.entityId = 17;
    replay.RecordFrame({entity}, 0.0f);
    entity.position.x = 10.0f;
    replay.RecordFrame({entity}, 2.0e-10f);
    const auto frame = replay.SampleInterpolatedFrame(1.0e-10f);
    ASSERT_TRUE(frame.has_value());
    ASSERT_EQ(frame->entities.size(), size_t{1});
    EXPECT_NEAR(frame->entities.front().position.x, 5.0f, 0.001f);
}

TEST(Wave12EngineSystems_ReplayExtremeQuaternionPreservesAxis)
{
    Spark::ReplaySystem replay;
    replay.StartRecording();
    Spark::ReplayEntityState entity;
    entity.entityId = 17;
    entity.rotation = {0, (std::numeric_limits<float>::max)(), 0, 0};
    replay.RecordFrame({entity}, 0.0f);
    entity.rotation.y = -entity.rotation.y;
    replay.RecordFrame({entity}, 1.0f);
    const auto frame = replay.SampleInterpolatedFrame(0.5f);
    ASSERT_TRUE(frame.has_value());
    ASSERT_EQ(frame->entities.size(), size_t{1});
    EXPECT_NEAR(std::abs(frame->entities.front().rotation.y), 1.0f, 0.0001f);
    EXPECT_NEAR(frame->entities.front().rotation.w, 0.0f, 0.0001f);
}

TEST(Wave12EngineSystems_ReplayDegenerateRotationUsesIdentity)
{
    Spark::ReplaySystem replay;
    replay.StartRecording();
    Spark::ReplayEntityState entity;
    entity.entityId = 17;
    entity.rotation = {0, 0, 0, 0};
    replay.RecordFrame({entity}, 0.0f);
    replay.RecordFrame({entity}, 1.0f);
    const auto frame = replay.SampleInterpolatedFrame(0.25f);
    ASSERT_TRUE(frame.has_value());
    ASSERT_EQ(frame->entities.size(), size_t{1});
    EXPECT_EQ(frame->entities.front().rotation.w, 1.0f);
}

#ifdef SPARK_TEST_HAS_NETWORKING
namespace Wave12Net
{
    constexpr float NaN = std::numeric_limits<float>::quiet_NaN();
    constexpr float Infinity = std::numeric_limits<float>::infinity();
    constexpr float Huge = (std::numeric_limits<float>::max)();

    struct RegistryScope
    {
        Spark::Net::DatablockRegistry& registry = Spark::Net::DatablockRegistry::Get();
        RegistryScope() { registry.Clear(); }
        ~RegistryScope() { registry.Clear(); }
    };

    struct ImpairmentScope
    {
        Spark::Net::InstabilitySimulator& simulator = Spark::Net::InstabilitySimulator::GetInstance();
        Spark::Net::InstabilitySettings settings;
        ImpairmentScope()
        {
            simulator.Shutdown();
            settings.enabled = true;
            settings.seed = 42;
            simulator.SetSettings(settings);
        }
        ~ImpairmentScope() { simulator.Shutdown(); }
    };
} // namespace Wave12Net

TEST(Wave12EngineSystems_NetInvalidSubTickCannotConsumeWrappedSequence)
{
    Spark::Net::SubTickInputBuffer buffer;
    Spark::Net::SubTickInputSample sample;
    sample.sequenceNumber = UINT32_MAX;
    buffer.RecordInput(sample);
    sample.sequenceNumber = 0;
    sample.tickFraction = Wave12Net::NaN;
    buffer.RecordInput(sample);
    sample.tickFraction = 0.0f;
    buffer.RecordInput(sample);
    ASSERT_EQ(buffer.GetSampleCount(), size_t{2});
    EXPECT_EQ(buffer.GetSamples().front().sequenceNumber, UINT32_MAX);
    EXPECT_EQ(buffer.GetSamples().back().sequenceNumber, 1u);
}

TEST(Wave12EngineSystems_NetBadAimCannotMoveExplicitSequence)
{
    Spark::Net::SubTickInputBuffer buffer;
    Spark::Net::SubTickInputSample invalid;
    invalid.sequenceNumber = 123;
    invalid.aimDirection.z = -Wave12Net::Infinity;
    buffer.RecordInput(invalid);
    buffer.RecordInput({});
    ASSERT_EQ(buffer.GetSampleCount(), size_t{1});
    EXPECT_EQ(buffer.GetSamples().front().sequenceNumber, 1u);
}

TEST(Wave12EngineSystems_NetNonfiniteInputTimeRejectedBeforeOrdering)
{
    Spark::Net::SubTickInputBuffer buffer;
    Spark::Net::SubTickInputSample sample;
    sample.timestamp = Wave12Net::NaN;
    buffer.RecordInput(sample);
    sample.timestamp = 0.0f;
    sample.tickFraction = Wave12Net::Infinity;
    buffer.RecordInput(sample);
    EXPECT_EQ(buffer.GetSampleCount(), size_t{0});
}

TEST(Wave12EngineSystems_NetBadDurationSkipsDispatchButPreservesBuffer)
{
    Spark::Net::SubTickInputBuffer buffer;
    Spark::Net::SubTickInputSample sample;
    sample.tickFraction = 0.5f;
    buffer.RecordInput(sample);
    std::vector<float> times;
    const auto collect = [&times](const Spark::Net::SubTickInputSample&, float time) { times.push_back(time); };
    buffer.ProcessInputsForTick(42, Wave12Net::Infinity, collect);
    buffer.ProcessInputsForTick(42, Wave12Net::NaN, collect);
    EXPECT_TRUE(times.empty());
    buffer.ProcessInputsForTick(42, Wave12Net::Huge, collect);
    ASSERT_EQ(times.size(), size_t{1});
    EXPECT_EQ(times.front(), Wave12Net::Huge * 0.5f);
}

TEST(Wave12EngineSystems_NetDatablockNonfiniteRegistrationPreservesId)
{
    Wave12Net::RegistryScope scope;
    EXPECT_EQ(scope.registry.Register("bad", {{"health", Wave12Net::NaN}}), Spark::Net::INVALID_DATABLOCK);
    EXPECT_EQ(scope.registry.Register("good", {{"health", 10.0f}}), 1u);
}

TEST(Wave12EngineSystems_NetDatablockIdentifiersCannotAliasByTruncation)
{
    Wave12Net::RegistryScope scope;
    const std::string oversized(65536, 'a');
    EXPECT_EQ(scope.registry.Register(oversized, {}), Spark::Net::INVALID_DATABLOCK);
    EXPECT_EQ(scope.registry.Register("short", {{oversized, true}}), Spark::Net::INVALID_DATABLOCK);
    EXPECT_EQ(scope.registry.Count(), size_t{0});
}

TEST(Wave12EngineSystems_NetDatablockFieldLimitMatchesDecoder)
{
    Wave12Net::RegistryScope scope;
    std::unordered_map<std::string, Spark::Net::DatablockValue> fields;
    for (uint32_t i = 0; i < Spark::Net::DatablockRegistry::kMaxFieldsPerDatablock; ++i)
    {
        fields.emplace(std::to_string(i), true);
    }
    ASSERT_EQ(scope.registry.Register("full", fields), 1u);
    fields.emplace("overflow", false);
    EXPECT_EQ(scope.registry.Register("bad", fields), Spark::Net::INVALID_DATABLOCK);
    ASSERT_TRUE(scope.registry.DeserializeAll(scope.registry.SerializeAll()));
    EXPECT_EQ(scope.registry.Count(), size_t{1});
}

TEST(Wave12EngineSystems_NetDatablockRejectsNonfiniteWireValueTransactionally)
{
    Wave12Net::RegistryScope scope;
    ASSERT_EQ(scope.registry.Register("good", {{"damage", 17.0f}}), 1u);
    auto bytes = scope.registry.SerializeAll();
    ASSERT_TRUE(bytes.size() >= sizeof(float));
    std::memcpy(bytes.data() + bytes.size() - sizeof(float), &Wave12Net::Infinity, sizeof(float));
    EXPECT_FALSE(scope.registry.DeserializeAll(bytes));
    const auto* entry = scope.registry.Find("good");
    ASSERT_TRUE(entry != nullptr);
    EXPECT_EQ(entry->GetFloat("damage"), 17.0f);
}

TEST(Wave12EngineSystems_NetDatablockRejectsDuplicateProperty)
{
    Wave12Net::RegistryScope scope;
    ASSERT_EQ(scope.registry.Register("previous", {}), 1u);
    // One block named x with two boolean properties, both named k.
    const std::vector<uint8_t> image{1, 0, 0, 0, 9, 0, 0, 0, 1, 0, 'x', 2, 0, 1, 0, 'k', 2, 1, 1, 0, 'k', 2, 0};
    EXPECT_FALSE(scope.registry.DeserializeAll(image));
    EXPECT_EQ(scope.registry.GetID("previous"), 1u);
}

TEST(Wave12EngineSystems_NetDatablockTruncatedValuesPreserveLiveTable)
{
    Wave12Net::RegistryScope scope;
    ASSERT_EQ(scope.registry.Register("wire", {{"value", 19.0f}, {"text", std::string("item")}}), 1u);
    auto bytes = scope.registry.SerializeAll();
    scope.registry.Clear();
    ASSERT_EQ(scope.registry.Register("live", {}), 1u);
    ASSERT_FALSE(bytes.empty());
    while (!bytes.empty())
    {
        bytes.pop_back();
        EXPECT_FALSE(scope.registry.DeserializeAll(bytes));
        EXPECT_EQ(scope.registry.GetID("live"), 1u);
    }
}

TEST(Wave12EngineSystems_NetDatablockLastIdCannotWrapToZero)
{
    Wave12Net::RegistryScope scope;
    const std::vector<uint8_t> image{1, 0, 0, 0, 254, 255, 255, 255, 1, 0, 'x', 0, 0};
    ASSERT_TRUE(scope.registry.DeserializeAll(image));
    EXPECT_EQ(scope.registry.GetID("x"), UINT32_MAX - 1u);
    EXPECT_EQ(scope.registry.Register("y", {}), Spark::Net::INVALID_DATABLOCK);
    EXPECT_EQ(scope.registry.Count(), size_t{1});
}

TEST(Wave12EngineSystems_NetInvalidDeliveryTimesCannotBlockLaterPackets)
{
    Wave12Net::ImpairmentScope scope;
    scope.simulator.QueuePacket({1}, Wave12Net::NaN);
    scope.simulator.QueuePacket({2}, Wave12Net::Infinity);
    scope.simulator.QueuePacket({3}, 1.0f);
    ASSERT_EQ(scope.simulator.GetQueuedPacketCount(), size_t{1});
    const auto ready = scope.simulator.GetReadyPackets(1.0f);
    ASSERT_EQ(ready.size(), size_t{1});
    ASSERT_EQ(ready.front().data.size(), size_t{1});
    EXPECT_EQ(ready.front().data.front(), uint8_t{3});
}

TEST(Wave12EngineSystems_NetImpairmentSettingsNeutralizeNonfiniteFields)
{
    Wave12Net::ImpairmentScope scope;
    scope.settings.latencyMs = Wave12Net::Infinity;
    scope.settings.packetLossPercent = Wave12Net::NaN;
    scope.settings.reorderHoldMs = -Wave12Net::Infinity;
    scope.settings.duplicatePercent = Wave12Net::Infinity;
    scope.settings.jitterMs = Wave12Net::NaN;
    scope.settings.reorderPercent = Wave12Net::NaN;
    scope.simulator.SetSettings(scope.settings);
    const auto clean = scope.simulator.GetSettings();
    EXPECT_EQ(clean.latencyMs, 0.0f);
    EXPECT_EQ(clean.jitterMs, 0.0f);
    EXPECT_EQ(clean.reorderHoldMs, 0.0f);
    EXPECT_EQ(clean.packetLossPercent, 0.0f);
    EXPECT_EQ(clean.duplicatePercent, 0.0f);
    EXPECT_EQ(clean.reorderPercent, 0.0f);
}

TEST(Wave12EngineSystems_NetExtremeJitterRemainsFinite)
{
    Wave12Net::ImpairmentScope scope;
    scope.settings.latencyMs = Wave12Net::Huge;
    scope.settings.jitterMs = Wave12Net::Huge;
    scope.simulator.SetSettings(scope.settings);
    for (int i = 0; i < 16; ++i)
    {
        const float delay = scope.simulator.GetDelayMs();
        EXPECT_TRUE(std::isfinite(delay));
        EXPECT_GE(delay, 0.0f);
    }
}

TEST(Wave12EngineSystems_NetScopeOppositeExtremesRemainOutside)
{
    Spark::Net::SpatialConnectionScope scope;
    scope.SetScopeRadius(Wave12Net::Huge);
    scope.AddClient(1);
    scope.SetClientViewpoint(1, -Wave12Net::Huge, 0, 0);
    scope.AddEntity(2, Wave12Net::Huge, 0, 0);
    EXPECT_TRUE(scope.EvaluateScope(1).inScope.empty());
    scope.SetEntityPriorityBias(2, 2.0f);
    EXPECT_EQ(scope.EvaluateScope(1).entered.size(), size_t{1});
}

TEST(Wave12EngineSystems_NetInvalidBiasExitsButAlwaysRelevantRemains)
{
    Spark::Net::SpatialConnectionScope scope;
    scope.AddClient(1);
    scope.AddEntity(2, 1, 0, 0);
    scope.AddEntity(3, 1, 0, 0, true);
    ASSERT_EQ(scope.EvaluateScope(1).inScope.size(), size_t{2});
    scope.SetEntityPriorityBias(2, Wave12Net::Infinity);
    scope.SetEntityPriorityBias(3, Wave12Net::NaN);
    const auto changes = scope.EvaluateScope(1);
    ASSERT_EQ(changes.exited.size(), size_t{1});
    EXPECT_EQ(changes.exited.front(), 2u);
    ASSERT_EQ(changes.inScope.size(), size_t{1});
    EXPECT_EQ(changes.inScope.front(), 3u);
}

TEST(Wave12EngineSystems_NetFilterRejectsUnrepresentableDistance)
{
    auto& filter = Spark::Net::ConnectionScopeFilter::GetInstance();
    const auto cleanup = Spark::MakeScopeExit([&filter] { filter.RemoveConnection(1212); });
    Spark::Net::ConnectionScope scope;
    scope.radius = Wave12Net::Huge;
    scope.position.x = -Wave12Net::Huge;
    filter.SetScope(1212, scope);
    EXPECT_FALSE(filter.IsEntityInScope(1212, {Wave12Net::Huge, 0, 0}, 0, 1, 1));
    EXPECT_TRUE(filter.IsEntityInScope(1212, {0, 0, 0}, 0, 1, 1));
    EXPECT_TRUE(filter.Console_GetStatus().find("[1212]") != std::string::npos);
}

TEST(Wave12EngineSystems_NetFilterInvalidRadiusDoesNotBecomeUnbounded)
{
    auto& filter = Spark::Net::ConnectionScopeFilter::GetInstance();
    const auto cleanup = Spark::MakeScopeExit([&filter] { filter.RemoveConnection(1212); });
    Spark::Net::ConnectionScope scope;
    for (const float radius : {-2.0f, Wave12Net::Infinity, Wave12Net::NaN})
    {
        scope.radius = radius;
        filter.SetScope(1212, scope);
        EXPECT_FALSE(filter.IsEntityInScope(1212, {1, 0, 0}, 0, 1, 1));
    }
}

#ifdef ENABLE_NETWORKING
namespace Wave12Net
{
    // Exercise the real external tick path without starting a socket or worker thread.
    class TickRuntime final : public Spark::Net::INetworkRuntime
    {
      public:
        int updates = 0;
        bool Initialize() override { return true; }
        bool StartServer(uint16_t, int, const Spark::Net::NetworkEndpointPolicy&, bool) override { return true; }
        void StopServer() override {}
        void Shutdown() override {}
        void Update(float) override { ++updates; }
        void SendToClient(Spark::Net::ClientID, const Spark::Net::NetworkMessage&) override {}
        void SendToAll(const Spark::Net::NetworkMessage&) override {}
        void SendToAllExcept(Spark::Net::ClientID, const Spark::Net::NetworkMessage&) override {}
        void RegisterHandler(Spark::Net::MessageType, MessageHandler) override {}
        void ClearHandlers() override {}
        std::unordered_map<Spark::Net::ClientID, Spark::Net::ClientInfo> GetClients() const override { return {}; }
        Spark::Net::NetworkStats GetStats() const override { return {}; }
        void KickClient(Spark::Net::ClientID, const std::string&) override {}
    };

    Spark::Net::ServerConfig TickConfig()
    {
        Spark::Net::ServerConfig config;
        config.endpointPolicy = Spark::Net::NetworkEndpointPolicy::Loopback();
        config.enableLogging = false;
        config.enableLanBroadcast = false;
        return config;
    }

    Spark::Net::MigratingEntity Migration(float embeddedX = 3.0f, float embeddedSpeed = 1.0f)
    {
        Spark::Net::MigratingEntity entity;
        entity.networkID = 17;
        entity.position = {3, 4, 5};
        entity.velocity = {1, 0, 0};
        entity.entityType = "runner";
        Spark::Net::NetBuffer buffer;
        buffer.WriteVector3({embeddedX, 4, 5});
        buffer.WriteVector3({embeddedSpeed, 0, 0});
        buffer.WriteString(entity.entityType);
        entity.serializedState = buffer.GetData();
        return entity;
    }
} // namespace Wave12Net

TEST(Wave12EngineSystems_NetDedicatedInvalidTicksNeverReachRuntime)
{
    Wave12Net::TickRuntime runtime;
    Spark::Net::DedicatedServer server(runtime);
    ASSERT_TRUE(server.InitializeOnly(Wave12Net::TickConfig()));
    server.Tick(Wave12Net::NaN);
    server.Tick(-1.0f);
    server.Tick(Wave12Net::Infinity);
    EXPECT_EQ(runtime.updates, 0);
    EXPECT_EQ(server.GetStats().totalTicksProcessed, uint64_t{0});
    server.Tick(0.25f);
    EXPECT_EQ(runtime.updates, 1);
    EXPECT_EQ(server.GetStats().currentTickRate, 4.0f);
}

TEST(Wave12EngineSystems_NetDedicatedSubnormalTickRateStaysFinite)
{
    Wave12Net::TickRuntime runtime;
    Spark::Net::DedicatedServer server(runtime);
    ASSERT_TRUE(server.InitializeOnly(Wave12Net::TickConfig()));
    server.Tick(std::numeric_limits<float>::denorm_min());
    EXPECT_EQ(runtime.updates, 1);
    EXPECT_TRUE(std::isfinite(server.GetStats().currentTickRate));
}

TEST(Wave12EngineSystems_NetAreaMigrationRejectsNonfiniteMetadata)
{
    Spark::Net::AreaServer area;
    auto entity = Wave12Net::Migration();
    entity.velocity.y = Wave12Net::NaN;
    EXPECT_FALSE(area.AcceptMigratingEntity(entity));
    entity.velocity.y = 0;
    entity.timestamp = Wave12Net::Infinity;
    EXPECT_FALSE(area.AcceptMigratingEntity(entity));
    EXPECT_EQ(area.GetStats().entitiesMigratedIn, 0u);
}

TEST(Wave12EngineSystems_NetAreaMigrationRejectsNonfiniteEncodedVectors)
{
    Spark::Net::AreaServer area;
    EXPECT_FALSE(area.AcceptMigratingEntity(Wave12Net::Migration(Wave12Net::NaN)));
    EXPECT_FALSE(area.AcceptMigratingEntity(Wave12Net::Migration(3, Wave12Net::Infinity)));
    EXPECT_EQ(area.GetStats().entityCount, 0u);
}

TEST(Wave12EngineSystems_NetAreaShortTypeCannotReplaceTrackedEntity)
{
    Spark::Net::AreaServer area;
    auto entity = Wave12Net::Migration();
    ASSERT_TRUE(area.AcceptMigratingEntity(entity));
    entity.position.x = 99.0f;
    entity.serializedState.pop_back();
    EXPECT_FALSE(area.AcceptMigratingEntity(entity));
    EXPECT_EQ(area.GetStats().entitiesMigratedIn, 1u);
    ASSERT_TRUE(area.MigrateEntityOut(17, 2));
    const auto pending = area.DrainPendingMigrations();
    ASSERT_EQ(pending.size(), size_t{1});
    EXPECT_EQ(pending.front().position.x, 3.0f);
}

TEST(Wave12EngineSystems_NetAreaOverflowDoesNotPartiallyMoveOrMigrate)
{
    Spark::Net::AreaServer area;
    auto entity = Wave12Net::Migration(3, Wave12Net::Huge);
    entity.velocity = {Wave12Net::Huge, 1, 0};
    ASSERT_TRUE(area.AcceptMigratingEntity(entity));
    area.Tick(2.0f);
    EXPECT_TRUE(area.GetPendingMigrations().empty());
    ASSERT_TRUE(area.MigrateEntityOut(17, 2));
    const auto pending = area.DrainPendingMigrations();
    ASSERT_EQ(pending.size(), size_t{1});
    EXPECT_EQ(pending.front().position.x, 3.0f);
    EXPECT_EQ(pending.front().position.y, 4.0f);
}

TEST(Wave12EngineSystems_NetAreaInvalidTicksThenOrdinaryIntegration)
{
    Spark::Net::AreaServer area;
    ASSERT_TRUE(area.AcceptMigratingEntity(Wave12Net::Migration()));
    area.Tick(Wave12Net::NaN);
    area.Tick(Wave12Net::Infinity);
    area.Tick(-1.0f);
    EXPECT_EQ(area.GetStats().totalTicks, uint64_t{0});
    area.Tick(0.5f);
    ASSERT_TRUE(area.MigrateEntityOut(17, 2));
    const auto pending = area.DrainPendingMigrations();
    ASSERT_EQ(pending.size(), size_t{1});
    EXPECT_EQ(pending.front().position.x, 3.5f);
}

TEST(Wave12EngineSystems_NetWorldExplicitPlacementRequiresFiniteSpawn)
{
    Spark::Net::WorldServer world;
    const auto area = world.RegisterAreaServer({});
    ASSERT_TRUE(world.HandlePlayerConnectToArea(42, "original", {3, 4, 5}, area));
    EXPECT_FALSE(world.HandlePlayerConnectToArea(42, "replacement", {0, Wave12Net::Infinity, 0}, area));
    const auto player = world.GetPlayerSessionSnapshot(42);
    ASSERT_TRUE(player.has_value());
    EXPECT_EQ(player->playerName, std::string("original"));
    EXPECT_EQ(player->lastKnownPosition.y, 4.0f);
}

TEST(Wave12EngineSystems_NetWorldInvalidUpdatePreservesPositionAndScope)
{
    Spark::Net::WorldServer world;
    const auto area = world.RegisterAreaServer({});
    ASSERT_TRUE(world.HandlePlayerConnectToArea(42, "runner", {}, area));
    ASSERT_TRUE(world.UpdatePlayerPosition(42, {10, 0, 0}, 1.0f));
    EXPECT_FALSE(world.UpdatePlayerPosition(42, {Wave12Net::NaN, 0, 0}, 1.0f));
    EXPECT_FALSE(world.UpdatePlayerPosition(42, {0, 0, 0}, Wave12Net::Infinity));
    const auto player = world.GetPlayerSessionSnapshot(42);
    ASSERT_TRUE(player.has_value());
    EXPECT_EQ(player->lastKnownPosition.x, 10.0f);
    const auto& filter = Spark::Net::ConnectionScopeFilter::GetInstance();
    EXPECT_TRUE(filter.IsEntityInScope(42, {10, 0, 0}, area, 1, 1));
    EXPECT_FALSE(filter.IsEntityInScope(42, {0, 0, 0}, area, 1, 1));
}

TEST(Wave12EngineSystems_NetWorldNearestAreaHandlesExtremeCoordinates)
{
    Spark::Net::WorldServer world;
    const auto area = world.RegisterAreaServer({});
    ASSERT_NE(area, Spark::Net::INVALID_AREA);
    EXPECT_EQ(world.GetAreaForPosition({Wave12Net::Huge, -Wave12Net::Huge, 0}), area);
}

TEST(Wave12EngineSystems_NetWorldInvalidTicksPreserveSessionClock)
{
    Spark::Net::WorldServer world;
    const auto area = world.RegisterAreaServer({});
    ASSERT_TRUE(world.HandlePlayerConnectToArea(42, "runner", {}, area));
    world.Tick(Wave12Net::NaN);
    world.Tick(-2.0f);
    world.Tick(Wave12Net::Infinity);
    world.Tick(0.25f);
    const auto player = world.GetPlayerSessionSnapshot(42);
    ASSERT_TRUE(player.has_value());
    EXPECT_EQ(player->sessionDuration, 0.25f);
}

TEST(Wave12EngineSystems_NetWorldSessionClockSaturates)
{
    Spark::Net::WorldServer world;
    const auto area = world.RegisterAreaServer({});
    ASSERT_TRUE(world.HandlePlayerConnectToArea(42, "runner", {}, area));
    world.Tick(Wave12Net::Huge);
    world.Tick(Wave12Net::Huge);
    const auto player = world.GetPlayerSessionSnapshot(42);
    ASSERT_TRUE(player.has_value());
    EXPECT_EQ(player->sessionDuration, Wave12Net::Huge);
}
#endif // ENABLE_NETWORKING
#endif // SPARK_TEST_HAS_NETWORKING
