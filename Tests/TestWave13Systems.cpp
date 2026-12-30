// Boundary cases against the production gameplay systems. No sockets, clocks or GPU are required.
#include "TestFramework.h"
#include "Engine/AI/CoverSystem.h"
#include "Engine/AI/EnvironmentQuery.h"
#include "Engine/AI/GroupAI.h"
#include "Engine/Animation/AnimationCompression.h"
#include "Engine/Animation/AnimationRetargeting.h"
#include "Utils/ScopeGuard.h"

#ifdef SPARK_TEST_HAS_NETWORKING
#include "Engine/Networking/ConnectRateLimiter.h"
#include "Engine/Networking/NetworkSequence.h"
#endif
#ifdef SPARK_TEST_HAS_PHYSICS
#include "Physics/PhysicsSystem.h"
#include "Physics/SoftBodyPhysics.h"
#include <Jolt/Jolt.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/Physics/Body/BodyInterface.h>
#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/SoftBody/SoftBodyMotionProperties.h>
#include <Jolt/Physics/SoftBody/SoftBodySharedSettings.h>
#endif

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <limits>
#include <memory>
#include <string>
#include <vector>

namespace
{
    constexpr float Huge = (std::numeric_limits<float>::max)();
    constexpr float Bad = std::numeric_limits<float>::quiet_NaN();
    using Compressor = Spark::Animation::AnimationCompressor;

    struct Candidates final : Spark::AI::EQSGenerator
    {
        std::string GetName() const override { return "Fixed candidates"; }
        std::vector<Spark::AI::EQSItem> Generate() const override
        {
            return {{{Bad, 0.f, 0.f}, 0.f, false, 7}, {{4.f, 0.f, 0.f}, 0.f, false, 8}};
        }
    };

    Spark::Animation::Skeleton Rig(std::initializer_list<const char*> names)
    {
        Spark::Animation::Skeleton rig;
        for (const char* name : names)
        {
            Spark::Animation::Bone bone;
            bone.name = name;
            bone.parentIndex = -1;
            bone.offsetMatrix = {};
            bone.localBindPose = {};
            bone.offsetMatrix.m[3][1] = 1.f;
            bone.localBindPose.m[3][1] = 3.f;
            rig.boneNameToIndex[bone.name] = static_cast<int>(rig.bones.size());
            rig.bones.push_back(bone);
        }
        return rig;
    }
} // namespace

TEST(Wave13Systems_CoverInvalidRegistrationDoesNotConsumeIds)
{
    auto& cover = Spark::AI::CoverSystem::GetInstance();
    cover.Initialize();
    const auto cleanup = Spark::MakeScopeExit([&] { cover.Shutdown(); });
    Spark::AI::CoverPoint point;
    point.position.y = Bad;
    EXPECT_EQ(cover.RegisterCoverPoint(point), 0u);
    point.position.y = 0.f;
    point.normal = {0.f, 1.f, 0.f};
    EXPECT_EQ(cover.RegisterCoverPoint(point), 0u);
    point.normal = {0.f, 0.f, 1.f};
    point.width = -1.f;
    EXPECT_EQ(cover.RegisterCoverPoint(point), 0u);
    point.width = 1.f;
    EXPECT_EQ(cover.RegisterCoverPoint(point), 1u);
    EXPECT_EQ(cover.GetCoverCount(), 1u);
    EXPECT_TRUE(cover.FindNearestCover({}, {0.f, 0.f, -1.f}, -1.f) == nullptr);
    EXPECT_TRUE(cover.FindCoverFromThreat({}, {0.f, Bad, -1.f}, 1.f, 4).empty());
    EXPECT_TRUE(cover.FindNearestCover({}, {0.f, 0.f, -1.f}, 0.f) != nullptr);
}

TEST(Wave13Systems_CoverBoundaryAndNearestTiesAreStable)
{
    auto& cover = Spark::AI::CoverSystem::GetInstance();
    cover.Initialize();
    const auto cleanup = Spark::MakeScopeExit([&] { cover.Shutdown(); });
    Spark::AI::CoverPoint point;
    point.position.x = 4096.f;
    const auto first = cover.RegisterCoverPoint(point);
    point.position.x = -4096.f;
    const auto second = cover.RegisterCoverPoint(point);
    const DirectX::XMFLOAT3 threat{0.f, 0.f, -1.f};
    const auto* nearest = cover.FindNearestCover({}, threat, 4096.f);
    ASSERT_TRUE(nearest != nullptr);
    EXPECT_EQ(nearest->id, first);
    const auto all = cover.FindCoverFromThreat({}, threat, Huge, 10);
    ASSERT_EQ(all.size(), size_t{2});
    EXPECT_EQ(all[0]->id, first);
    EXPECT_EQ(all[1]->id, second);
    cover.MarkOccupied(first, 12);
    const auto one = cover.FindCoverFromThreat({}, threat, Huge, 1);
    ASSERT_EQ(one.size(), size_t{1});
    EXPECT_EQ(one.front()->id, second);
}

TEST(Wave13Systems_CoverSaturatedBucketsPreserveWorldDistance)
{
    auto& cover = Spark::AI::CoverSystem::GetInstance();
    cover.Initialize();
    const auto cleanup = Spark::MakeScopeExit([&] { cover.Shutdown(); });
    Spark::AI::CoverPoint point;
    point.normal = {1.f, 0.f, 0.f};
    point.position = {Huge, 0.f, Huge};
    const auto id = cover.RegisterCoverPoint(point);
    const auto close = cover.FindCoverFromThreat(point.position, {-Huge, 0.f, Huge}, 0.f, 1);
    ASSERT_EQ(close.size(), size_t{1});
    EXPECT_EQ(close.front()->id, id);
    EXPECT_TRUE(cover.FindNearestCover({-Huge, 0.f, Huge}, {-1.f, 0.f, 0.f}, Huge) == nullptr);
}

TEST(Wave13Systems_QueryRejectsNonfiniteCandidatesBeforeCallbacks)
{
    using namespace Spark::AI;
    EQSQuery query;
    query.AddGenerator(std::make_unique<Candidates>());
    int visits = 0;
    query.AddTest(std::make_unique<PredicateTest>("Count",
                                                  [&](const EQSItem&)
                                                  {
                                                      ++visits;
                                                      return true;
                                                  }));
    const auto result = query.Execute();
    EXPECT_EQ(visits, 1);
    EXPECT_EQ(result.totalGenerated, 2);
    EXPECT_EQ(result.totalFiltered, 1);
    EXPECT_EQ(result.GetBestItem().sourceEntityId, 8u);
    query.AddScorer(std::make_unique<PredicateScorer>("Empty", 1.f, std::function<float(const EQSItem&)>{}));
    EXPECT_FALSE(query.Execute().HasValidItem());
}

TEST(Wave13Systems_QueryRankingStableForNegativeAndEqualScores)
{
    Spark::AI::EQSResult result;
    result.items.push_back({{0, Bad, 0}, 1.f, false, 99});
    EXPECT_FALSE(result.HasValidItem());
    for (uint32_t i = 0; i < 48; ++i)
    {
        result.items.push_back({{}, -2.f, false, i});
    }
    EXPECT_EQ(result.GetBestItem().sourceEntityId, 0u);
    EXPECT_FALSE(result.GetBestItem().filtered);
    const auto ranked = result.GetTopItems(24);
    ASSERT_EQ(ranked.size(), size_t{24});
    for (size_t i = 0; i < ranked.size(); ++i)
    {
        EXPECT_EQ(ranked[i].sourceEntityId, static_cast<uint32_t>(i));
    }
}

TEST(Wave13Systems_QuerySingleCandidateConeUsesCenterline)
{
    const Spark::AI::ConeGenerator cone({1.f, 2.f, 3.f}, {1.f, 0.f, 0.f}, 4.f, 60.f, 1);
    const auto entries = cone.Generate();
    ASSERT_EQ(entries.size(), size_t{1});
    EXPECT_NEAR(entries[0].position.x, 5.f, .0001f);
    EXPECT_NEAR(entries[0].position.z, 3.f, .0001f);
}

TEST(Wave13Systems_QueryConeDistributesRemainderAcrossRings)
{
    for (const int count : {3, 5, 11, 16, 19})
    {
        const Spark::AI::ConeGenerator cone({}, {1.f, 0.f, 0.f}, 8.f, 60.f, count);
        const auto entries = cone.Generate();
        ASSERT_EQ(entries.size(), static_cast<size_t>(count));
        float previous = 0.f;
        float sideSum = 0.f;
        for (const auto& entry : entries)
        {
            const auto& p = entry.position;
            const float radius = std::hypot(p.x, p.z);
            EXPECT_TRUE(radius >= previous - .0001f && radius <= 8.0001f);
            EXPECT_TRUE(p.x >= radius * .5f - .0001f);
            sideSum += p.z;
            previous = radius;
        }
        EXPECT_NEAR(previous, 8.f, .0001f);
        EXPECT_NEAR(sideSum, 0.f, .0001f);
    }
}

TEST(Wave13Systems_GroupInvalidRefreshDoesNotExtendMemory)
{
    auto& groups = Spark::AI::GroupAISystem::GetInstance();
    groups.Initialize();
    const auto cleanup = Spark::MakeScopeExit([&] { groups.Shutdown(); });
    const auto id = groups.CreateGroup(1);
    const auto* group = groups.GetGroup(id);
    ASSERT_TRUE(group != nullptr);
    Spark::AI::ThreatInfo report;
    report.entityID = 52;
    report.threatLevel = 8.f;
    groups.ReportThreat(id, report);
    groups.Update(10.f);
    EXPECT_EQ(group->alertLevel, 1.f);
    report.lastKnownPosition.x = Bad;
    groups.ReportThreat(id, report);
    report.lastKnownPosition.x = 7.f;
    report.threatLevel = Bad;
    groups.ReportThreat(id, report);
    groups.Update(Bad);
    groups.Update(-5.f);
    groups.Update(5.f);
    ASSERT_EQ(group->knownThreats.size(), size_t{1});
    EXPECT_EQ(group->knownThreats[0].lastKnownPosition.x, 0.f);
    EXPECT_EQ(group->knownThreats[0].threatLevel, 1.f);
    groups.Update(.5f);
    EXPECT_TRUE(group->knownThreats.empty());
    EXPECT_NEAR(group->alertLevel, .9f, .0001f);
}

TEST(Wave13Systems_GroupRebasesLiveObservationsAndRecoversFromLongGaps)
{
    auto& groups = Spark::AI::GroupAISystem::GetInstance();
    groups.Initialize();
    const auto cleanup = Spark::MakeScopeExit([&] { groups.Shutdown(); });
    const auto id = groups.CreateGroup(1);
    const auto* group = groups.GetGroup(id);
    ASSERT_TRUE(group != nullptr);
    for (int i = 0; i < 409; ++i)
    {
        groups.Update(10.f);
    }
    groups.ReportThreat(id, {});
    groups.Update(7.f);
    groups.Update(8.f);
    EXPECT_EQ(group->knownThreats.size(), size_t{1});
    groups.Update(.125f);
    EXPECT_TRUE(group->knownThreats.empty());
    groups.Update(Huge);
    groups.ReportThreat(id, {});
    groups.Update(10.f);
    groups.Update(6.f);
    EXPECT_TRUE(group->knownThreats.empty());
}

TEST(Wave13Systems_AnimationVectorAndTimeAcrossFullFloatRange)
{
    Spark::Animation::AnimationClip clip;
    auto& channel = clip.channels.emplace_back();
    channel.positionKeys = {{Huge, {Huge, 0.f, 1.f}}, {Bad, {10.f, 0.f, 0.f}}, {-Huge, {-Huge, 0.f, 1.f}}};
    const auto result = Compressor::CompressClip(clip);
    ASSERT_EQ(result.channels.size(), size_t{1});
    const auto& track = result.channels.front().positionTrack;
    ASSERT_EQ(track.times.size(), size_t{2});
    EXPECT_EQ(track.times.front(), -Huge);
    EXPECT_EQ(track.times.back(), Huge);
    EXPECT_EQ(Compressor::SamplePosition(track, 0.f).x, 0.f);
    EXPECT_EQ(Compressor::SamplePosition(track, Huge).x, Huge);
    EXPECT_EQ(Compressor::SamplePosition(track, -Huge).x, -Huge);
    const auto midpoint = Compressor::QuantizeVector({}, track.rangeMin, track.rangeMax);
    EXPECT_EQ(midpoint.x, 32768u);
}

TEST(Wave13Systems_AnimationReductionBoundsEveryOriginalKey)
{
    Spark::Animation::AnimationClip clip;
    auto& channel = clip.channels.emplace_back();
    // Each local removal costs 0.0009, but removing both misses the first peak by 0.00135.
    const float offsets[] = {0.f, .0009f, 0.f, -.00135f};
    for (int i = 0; i < 4; ++i)
    {
        const float time = static_cast<float>(i);
        const float delta = offsets[i];
        channel.positionKeys.push_back({time, {delta, 0.f, 0.f}});
        channel.scaleKeys.push_back({time, {1.f, 1.f + delta, 1.f}});
        channel.rotationKeys.push_back({time, {0.f, std::sin(.5f * delta), 0.f, std::cos(.5f * delta)}});
    }

    const auto compressed = Compressor::CompressClip(clip);
    ASSERT_EQ(compressed.channels.size(), size_t{1});
    const auto& result = compressed.channels.front();
    for (int i = 0; i < 4; ++i)
    {
        const float time = static_cast<float>(i);
        EXPECT_NEAR(Compressor::SamplePosition(result.positionTrack, time).x, offsets[i], .001001f);
        EXPECT_NEAR(Compressor::SampleScale(result.scaleTrack, time).y, 1.f + offsets[i], .001001f);
        const auto q = Compressor::SampleRotation(result.rotationTrack, time);
        // Allow one additional 15-bit quaternion component's quantization error.
        EXPECT_NEAR(2.f * std::atan2(q.y, q.w), offsets[i], .00105f);
    }
}

TEST(Wave13Systems_AnimationReductionRetainsTinyRotationsAndSteps)
{
    Spark::Animation::AnimationClip clip;
    auto& channel = clip.channels.emplace_back();
    const DirectX::XMFLOAT4 identity{0.f, 0.f, 0.f, 1.f};
    channel.rotationKeys = {{0.f, identity}, {1.f, {0.f, .00005f, 0.f, 1.f}}, {2.f, identity}};
    channel.positionKeys = {{0.f, {}}, {1.f, {}}, {1.f, {.0005f, 0.f, 0.f}}, {2.f, {.0005f, 0.f, 0.f}}};
    Compressor::Settings settings;
    settings.rotationTolerance = .00001f;
    Compressor::ReduceClip(clip, settings);
    ASSERT_EQ(channel.rotationKeys.size(), size_t{3});
    EXPECT_NEAR(channel.rotationKeys[1].value.y, .00005f, .000001f);
    ASSERT_EQ(channel.positionKeys.size(), size_t{4});
    EXPECT_EQ(channel.positionKeys[1].time, channel.positionKeys[2].time);
    EXPECT_TRUE(channel.positionKeys[1].value.x < channel.positionKeys[2].value.x);
}

TEST(Wave13Systems_AnimationPackedHalfTurnPreservesTheMiddleArc)
{
    Spark::Animation::AnimationClip clip;
    auto& channel = clip.channels.emplace_back();
    const DirectX::XMFLOAT4 middle{0.f, -.70710678f, 0.f, .70710678f};
    channel.rotationKeys = {{0.f, {0.f, 0.f, 0.f, 1.f}}, {1.f, middle}, {2.f, {0.f, -1.f, 0.f, 0.f}}};
    const auto compressed = Compressor::CompressClip(clip);
    ASSERT_EQ(compressed.channels.size(), size_t{1});
    const auto& track = compressed.channels.front().rotationTrack;
    const auto actual = Compressor::SampleRotation(track, 1.f);
    const float dot = actual.x * middle.x + actual.y * middle.y + actual.z * middle.z + actual.w * middle.w;
    EXPECT_TRUE(std::abs(dot) > .99999f);
    ASSERT_EQ(track.times.size(), size_t{3});
}

TEST(Wave13Systems_AnimationSamplesUseNeutralFallbacks)
{
    Spark::Animation::CompressedVectorTrack track;
    track.rangeMin = {3.f, 3.f, 3.f};
    track.rangeMax = {6.f, 6.f, 6.f};
    track.times = {0.f, 1.f};
    track.values = {{0, 0, 0}};
    EXPECT_EQ(Compressor::SampleScale(track, .5f).x, 1.f);
    EXPECT_EQ(Compressor::SamplePosition(track, .5f).x, 0.f);
    track.values.push_back({65535, 65535, 65535});
    EXPECT_EQ(Compressor::SampleScale(track, Bad).y, 1.f);
    EXPECT_NEAR(Compressor::SampleScale(track, .5f).x, 4.5f, .0001f);
    track.times.insert(track.times.begin() + 1, Bad);
    track.values.push_back({});
    EXPECT_EQ(Compressor::SamplePosition(track, .5f).x, 0.f);
}

TEST(Wave13Systems_AnimationQuantizationNormalizesInput)
{
    for (const auto& q : {DirectX::XMFLOAT4{0, 0, 0, 0}, DirectX::XMFLOAT4{Bad, 0, 0, 1}})
    {
        const auto unit = Compressor::DequantizeQuaternion(Compressor::QuantizeQuaternion(q));
        EXPECT_NEAR(unit.w, 1.f, .0001f);
    }
    const auto packed = Compressor::QuantizeQuaternion({0.f, Huge, 0.f, Huge});
    const auto unit = Compressor::DequantizeQuaternion(packed);
    EXPECT_NEAR(unit.y, .70710678f, .0001f);
    EXPECT_NEAR(unit.w, .70710678f, .0001f);
    Spark::Animation::CompressedQuatTrack track;
    track.values = {packed, packed};
    track.times = {0.f, 1.f};
    EXPECT_EQ(Compressor::SampleRotation(track, Bad).w, 1.f);
    EXPECT_NEAR(Compressor::SampleRotation(track, .5f).y, .70710678f, .0001f);
}

TEST(Wave13Systems_RetargetAliasesChooseFirstValidSource)
{
    using namespace Spark::Animation;
    const auto source = Rig({"Bone_Root", "Root"});
    const auto target = Rig({"Root"});
    SkeletonMapping mapping;
    ASSERT_EQ(mapping.BuildFromBoneNames(source, target), 2);
    std::vector<BoneLocalTransform> pose(2);
    pose[0].position.x = 4.f;
    pose[0].rotation = {Huge, 0.f, Huge, 0.f};
    pose[1].position.x = 6.f;
    auto result = AnimationRetargeter::Retarget(source, target, mapping, pose);
    EXPECT_EQ(result.mappedBones, 1);
    EXPECT_EQ(result.unmappedBones, 0);
    ASSERT_EQ(result.localTransforms.size(), size_t{1});
    EXPECT_EQ(result.localTransforms[0].position.x, 4.f);
    EXPECT_NEAR(result.localTransforms[0].rotation.x, .70710678f, .0001f);
    pose[0].scale.z = Bad;
    result = AnimationRetargeter::Retarget(source, target, mapping, pose);
    EXPECT_EQ(result.localTransforms[0].position.x, 6.f);
}

TEST(Wave13Systems_RetargetStaleSourceAndUnrepresentableMotionPreserveBindPose)
{
    using namespace Spark::Animation;
    auto source = Rig({"Other", "Root"});
    auto target = Rig({"Root"});
    SkeletonMapping mapping;
    ASSERT_EQ(mapping.BuildFromBoneNames(source, target), 1);
    std::vector<BoneLocalTransform> pose(2);
    pose[1].position.x = Huge;
    target.bones[0].offsetMatrix.m[3][1] = 2.f;
    auto result = AnimationRetargeter::Retarget(source, target, mapping, pose);
    EXPECT_EQ(result.mappedBones, 0);
    EXPECT_EQ(result.unmappedBones, 1);
    ASSERT_EQ(result.localTransforms.size(), size_t{1});
    EXPECT_EQ(result.localTransforms[0].position.y, 3.f);
    source.bones.resize(1);
    result = AnimationRetargeter::Retarget(source, target, mapping, pose);
    EXPECT_EQ(result.mappedBones, 0);
    EXPECT_EQ(result.unmappedBones, 1);
}

#ifdef SPARK_TEST_HAS_NETWORKING
TEST(Wave13Systems_OrderedWindowMeasuresDeliveriesAcrossReservedZero)
{
    using namespace Spark::Net;
    constexpr uint32_t start = UINT32_MAX - 2;
    uint32_t current = start;
    for (uint32_t i = 1; i <= 4; ++i)
    {
        current = NextReliableSequence(current);
        EXPECT_TRUE(InOrderedWindow(current, start, 4));
        EXPECT_FALSE(InOrderedWindow(current, start, i - 1));
    }
    EXPECT_EQ(current, 2u);
    EXPECT_FALSE(InOrderedWindow(NextReliableSequence(current), start, 4));
    EXPECT_FALSE(InOrderedWindow(0, start, 4));
    EXPECT_FALSE(InOrderedWindow(start, start, 4));
    EXPECT_FALSE(InOrderedWindow(start ^ 0x80000000u, start, UINT32_MAX));
}

TEST(Wave13Systems_BudgetMaintenanceIgnoresInvalidClocks)
{
    Spark::Net::ConnectRateLimiter limiter;
    limiter.Configure({1.f, 1.f});
    ASSERT_TRUE(limiter.Allow(1, 10.f));
    limiter.ForgetRefilledSources(Bad);
    limiter.ForgetRefilledSources(std::numeric_limits<float>::infinity());
    limiter.ForgetRefilledSources(-1.f);
    EXPECT_EQ(limiter.TrackedSources(), size_t{1});
    EXPECT_FALSE(limiter.Allow(1, 10.f));
    EXPECT_FALSE(limiter.Allow(1, -1.f));
    EXPECT_TRUE(limiter.Allow(1, 11.f));
    EXPECT_TRUE(limiter.Allow(1, 0.f));
    EXPECT_FALSE(limiter.Allow(1, 0.f));
}

TEST(Wave13Systems_BudgetFractionalRefillPreservesDebits)
{
    Spark::Net::ConnectRateLimiter limiter;
    limiter.Configure({4.f, 1.f});
    for (int i = 0; i < 4; ++i)
    {
        ASSERT_TRUE(limiter.Allow(2, 0.f));
    }
    for (int i = 1; i < 16; ++i)
    {
        EXPECT_FALSE(limiter.Allow(2, static_cast<float>(i) / 16.f));
    }
    ASSERT_TRUE(limiter.Allow(2, 1.f));
    EXPECT_FALSE(limiter.Allow(2, 1.f));
    limiter.Configure({Huge, 1.f});
    EXPECT_FALSE(limiter.Allow(3, 0.f));
    EXPECT_EQ(limiter.TrackedSources(), size_t{0});
}
#endif

#ifdef SPARK_TEST_HAS_PHYSICS
namespace
{
    SoftBodyDesc Triangle()
    {
        SoftBodyDesc desc;
        desc.vertices = {{{0.f, 0.f, 0.f}, 1.f}, {{2.f, 0.f, 0.f}, 1.f}, {{0.f, 3.f, 0.f}, 1.f}};
        desc.triangles = {0, 1, 2};
        desc.edges = {{0, 1, 0.f}, {1, 2, 0.f}, {2, 0, 0.f}};
        return desc;
    }
} // namespace

TEST(Wave13Systems_RejectDegenerateSoftBodiesBeforeJolt)
{
    auto physics = std::make_unique<PhysicsSystem>();
    ASSERT_TRUE(SUCCEEDED(physics->Initialize()));
    const auto invalid = [&](const SoftBodyDesc& desc)
    {
        auto body = physics->CreateSoftBody(desc);
        ASSERT_TRUE(body != nullptr);
        EXPECT_EQ(body->GetJoltBodyID(), UINT32_MAX);
    };
    invalid({});
    auto desc = Triangle();
    desc.triangles[2] = 1;
    invalid(desc);
    desc = Triangle();
    desc.vertices[2].position = {4.f, 0.f, 0.f};
    invalid(desc);
    desc = Triangle();
    desc.edges[0].vertex1 = 3;
    invalid(desc);
    desc = Triangle();
    desc.edges[0].vertex1 = 0;
    invalid(desc);
    desc = Triangle();
    desc.edges[0].compliance = Bad;
    invalid(desc);
    desc = Triangle();
    desc.vertices[0].invMass = -1.f;
    invalid(desc);
    desc = Triangle();
    desc.numIterations = 0;
    invalid(desc);
    desc = Triangle();
    desc.skinnedConstraints.emplace_back();
    desc.invBindMatrices.emplace_back();
    invalid(desc);
    desc.skinnedConstraints.front().weights[1] = {0, 1.f};
    invalid(desc);
    desc.skinnedConstraints.front().weights[0] = {0, 1.f};
    desc.invBindMatrices[0].matrix[1] = Bad;
    invalid(desc);
    physics->Shutdown();
}

TEST(Wave13Systems_SoftBodyRestLengthsAndPinnedWorldCoordinates)
{
    auto physics = std::make_unique<PhysicsSystem>();
    ASSERT_TRUE(SUCCEEDED(physics->Initialize()));
    auto soft = physics->CreateSoftBody(Triangle());
    ASSERT_TRUE(soft && soft->GetJoltBodyID() != UINT32_MAX);
    auto* world = physics->GetJoltSystem();
    ASSERT_TRUE(world != nullptr);
    const JPH::BodyID id(soft->GetJoltBodyID());
    world->GetBodyInterface().SetPosition(id, JPH::RVec3(6.f, 2.f, 0.f), JPH::EActivation::DontActivate);
    soft->SetPinnedVertexPosition(1, {22.f, 0.f, 0.f});
    EXPECT_NEAR(soft->GetVertexPosition(1).x, 8.f, .0001f);
    soft->PinVertex(1);
    soft->SetPinnedVertexPosition(1, {9.f, 4.f, 1.f});
    soft->SetPinnedVertexPosition(1, {Bad, 0.f, 0.f});
    EXPECT_NEAR(soft->GetVertexPosition(1).x, 9.f, .0001f);
    std::vector<DirectX::XMFLOAT3> positions;
    soft->GetAllVertexPositions(positions);
    ASSERT_EQ(positions.size(), size_t{3});
    EXPECT_NEAR(positions[1].y, 4.f, .0001f);
    soft->ApplyWindForce({Bad, 0.f, 0.f}, 1.f);
    soft->ApplyWindForce({Huge, 0.f, 0.f}, Huge);
    soft->ApplyWindForce({1.f, 0.f, 0.f}, 2.f);
    {
        JPH::BodyLockRead lock(world->GetBodyLockInterface(), id);
        ASSERT_TRUE(lock.Succeeded());
        const auto* motion = static_cast<const JPH::SoftBodyMotionProperties*>(lock.GetBody().GetMotionProperties());
        ASSERT_TRUE(motion && motion->GetSettings());
        const auto& edges = motion->GetSettings()->mEdgeConstraints;
        ASSERT_EQ(edges.size(), size_t{3});
        std::vector<float> lengths;
        for (const auto& e : edges)
        {
            lengths.push_back(e.mRestLength);
        }
        std::sort(lengths.begin(), lengths.end());
        EXPECT_NEAR(lengths[0], 2.f, .0001f);
        EXPECT_NEAR(lengths[1], 3.f, .0001f);
        EXPECT_NEAR(lengths[2], std::sqrt(13.f), .0001f);
        EXPECT_EQ(motion->GetInverseMass(), 0.f);
        EXPECT_NEAR(motion->GetVertex(0).mVelocity.GetX(), 2.f, .0001f);
        EXPECT_NEAR(motion->GetVertex(1).mVelocity.GetX(), 0.f, .0001f);
        EXPECT_NEAR(motion->GetVertex(1).mPosition.GetX(), 3.f, .0001f);
    }
    soft->UnpinVertex(1);
    {
        JPH::BodyLockRead lock(world->GetBodyLockInterface(), id);
        ASSERT_TRUE(lock.Succeeded());
        const auto* motion = lock.GetBody().GetMotionProperties();
        ASSERT_TRUE(motion != nullptr);
        EXPECT_NEAR(motion->GetInverseMass(), 1.f / 3.f, .0001f);
    }
    soft.reset();
    physics->Shutdown();
}

TEST(Wave13Systems_ConstraintValidationKeepsWorldUsable)
{
    auto physics = std::make_unique<PhysicsSystem>();
    ASSERT_TRUE(SUCCEEDED(physics->Initialize()));
    PhysicsBodyDesc desc;
    desc.name = "joint_a";
    desc.position = {-2.f, 0.f, 0.f};
    const auto first = physics->CreateBody(desc);
    desc.name = "joint_b";
    desc.position.x = 2.f;
    const auto second = physics->CreateBody(desc);
    ASSERT_TRUE(first && second);
    const DirectX::XMFLOAT3 origin{0.f, 0.f, 0.f}, up{0.f, 1.f, 0.f}, broken{Bad, 0.f, 1.f};
    EXPECT_FALSE(physics->CreateHingeConstraint(first, second, origin, origin, up, origin));
    EXPECT_FALSE(physics->CreateHingeConstraint(first, first, origin, origin, up, up));
    EXPECT_FALSE(physics->CreateConeConstraint(first, second, origin, broken, .5f));
    EXPECT_FALSE(physics->CreateConeConstraint(first, second, origin, up, -.1f));
    EXPECT_FALSE(physics->CreatePoint2PointConstraint(first, nullptr, broken, origin));
    EXPECT_FALSE(physics->CreateDistanceConstraint(first, second, origin, up, 4.f, 2.f));
    EXPECT_FALSE(physics->CreateDistanceConstraint(first, second, origin, up, Bad, 2.f));
    EXPECT_FALSE(physics->CreatePulleyConstraint(first, second, origin, origin, origin, up, 0.f));
    EXPECT_FALSE(physics->CreatePathConstraint(first, {origin, up}, {origin, up}));
    const auto identity = DirectX::XMMatrixIdentity();
    const auto flat = DirectX::XMMatrixScaling(1.f, 0.f, 1.f);
    EXPECT_FALSE(physics->CreateSliderConstraint(first, second, flat, identity));
    EXPECT_FALSE(physics->CreateSixDOFConstraint(first, second, identity, flat));
    auto joint = physics->CreateDistanceConstraint(first, second, origin, up);
    ASSERT_TRUE(joint != nullptr);
    EXPECT_FALSE(physics->CreateGearConstraint(first, second, joint, joint, 1.f));
    physics->RemoveConstraint(joint);
    const DirectX::XMFLOAT3 axis{Huge, Huge, 0.f};
    joint = physics->CreateHingeConstraint(first, second, origin, origin, axis, axis);
    ASSERT_TRUE(joint != nullptr);
    physics->RemoveConstraint(joint);
    physics->RemoveBody(first);
    physics->RemoveBody(second);
    physics->Shutdown();
}
#endif
