/**
 * @file TestWave9PhysicsAnimation.cpp
 * @brief Wave 9 Shard 2 production-source regressions for Physics spatial-query fail-closed
 *        sanitization, trigger-overlap destruction purge, pause/resume timestep bounding,
 *        Animation clip/crossfade/BlendSpace/IK determinism hardening, and scratch buffer reuse.
 */

#include "TestFramework.h"

#include "Engine/Animation/AnimationEvaluator.h"
#include "Engine/Animation/AnimationSystem.h"
#include "Engine/Animation/BlendSpace.h"
#include "Engine/Animation/IKSolver.h"
#include "Engine/Animation/PoseModifier.h"
#include "Engine/Events/EventSystem.h"
#include "Physics/CharacterController.h"
#include "Physics/CollisionSystem.h"
#include "Physics/PhysicsSystem.h"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <string>
#include <vector>

namespace
{
    constexpr float kEps = 1.0e-3f;
    constexpr float kFixedDt = 1.0f / 60.0f;

    float QuietNaN() noexcept
    {
        return std::numeric_limits<float>::quiet_NaN();
    }

    float PosInf() noexcept
    {
        return std::numeric_limits<float>::infinity();
    }

    bool IsFiniteVec3(const DirectX::XMFLOAT3& v) noexcept
    {
        return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
    }

    bool IsFiniteVec4(const DirectX::XMFLOAT4& v) noexcept
    {
        return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z) && std::isfinite(v.w);
    }

    bool IsFiniteHit(const RaycastHit& hit) noexcept
    {
        return IsFiniteVec3(hit.point) && IsFiniteVec3(hit.normal) && std::isfinite(hit.distance);
    }

    bool IsFiniteMat4(const DirectX::XMFLOAT4X4& mat) noexcept
    {
        for (int r = 0; r < 4; ++r)
        {
            for (int c = 0; c < 4; ++c)
            {
                if (!std::isfinite(mat.m[r][c]))
                {
                    return false;
                }
            }
        }
        return true;
    }

    bool IsUnitRotationMatrix(const DirectX::XMFLOAT4X4& mat, float tol = 1.0e-2f) noexcept
    {
        if (!IsFiniteMat4(mat))
        {
            return false;
        }
        DirectX::XMVECTOR scale{};
        DirectX::XMVECTOR rot{};
        DirectX::XMVECTOR trans{};
        if (!DirectX::XMMatrixDecompose(&scale, &rot, &trans, DirectX::XMLoadFloat4x4(&mat)))
        {
            return false;
        }
        DirectX::XMFLOAT4 q{};
        DirectX::XMStoreFloat4(&q, rot);
        if (!IsFiniteVec4(q))
        {
            return false;
        }
        const float norm = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
        return std::isfinite(norm) && std::fabs(norm - 1.0f) <= tol;
    }

    DirectX::XMFLOAT4X4 MakeIdentityMatrix() noexcept
    {
        DirectX::XMFLOAT4X4 out{};
        DirectX::XMStoreFloat4x4(&out, DirectX::XMMatrixIdentity());
        return out;
    }

    DirectX::XMFLOAT4X4 MakeTranslationMatrix(float x, float y, float z) noexcept
    {
        DirectX::XMFLOAT4X4 out{};
        DirectX::XMStoreFloat4x4(&out, DirectX::XMMatrixTranslation(x, y, z));
        return out;
    }

    Spark::Animation::Skeleton MakeLinearChainSkeleton(size_t boneCount, float segmentLength = 1.0f)
    {
        Spark::Animation::Skeleton skel;
        skel.name = "wave9_chain";
        skel.bones.resize(boneCount);
        for (size_t i = 0; i < boneCount; ++i)
        {
            Spark::Animation::Bone& b = skel.bones[i];
            b.name = "bone_" + std::to_string(i);
            b.parentIndex = (i == 0) ? -1 : static_cast<int32_t>(i - 1);
            b.localBindPose = (i == 0) ? MakeIdentityMatrix() : MakeTranslationMatrix(segmentLength, 0.0f, 0.0f);
            b.offsetMatrix = MakeIdentityMatrix();
            skel.boneNameToIndex[b.name] = static_cast<int32_t>(i);
        }
        return skel;
    }

    std::vector<DirectX::XMFLOAT4X4> ExtractBindLocals(const Spark::Animation::Skeleton& skel)
    {
        std::vector<DirectX::XMFLOAT4X4> locals(skel.bones.size());
        for (size_t i = 0; i < skel.bones.size(); ++i)
        {
            locals[i] = skel.bones[i].localBindPose;
        }
        return locals;
    }

    struct ScopedAnimCacheCleanup
    {
        ~ScopedAnimCacheCleanup() { Spark::Animation::AnimationManager::GetInstance().Clear(); }
    };
} // namespace

// ============================================================================
// 1-4. Physics Spatial Queries & CollisionSystem Fail-Closed Sanitization
// ============================================================================

TEST(Wave9PhysicsAnimation_RaycastRejectsZeroDirectionNaNOriginAndNegativeMaxDistance)
{
    auto physics = std::make_unique<PhysicsSystem>();
    (void)physics->Initialize();

    PhysicsBodyDesc wallDesc;
    wallDesc.name = "w9_ray_wall";
    wallDesc.type = PhysicsBodyType::Static;
    wallDesc.mass = 0.0f;
    wallDesc.position = {0.0f, 0.0f, 5.0f};
    wallDesc.shape.type = CollisionShapeType::Box;
    wallDesc.shape.dimensions = {4.0f, 4.0f, 1.0f};
    (void)physics->CreateBody(wallDesc);

    const float nanVal = QuietNaN();
    const float infVal = PosInf();

    const RaycastHit zeroDir = physics->Raycast({0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f}, 50.0f);
    const RaycastHit tinyDir = physics->Raycast({0.0f, 0.0f, 0.0f}, {1.0e-8f, 0.0f, 0.0f}, 50.0f);
    const RaycastHit nanOrigin = physics->Raycast({nanVal, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, 50.0f);
    const RaycastHit infDir = physics->Raycast({0.0f, 0.0f, 0.0f}, {0.0f, infVal, 1.0f}, 50.0f);
    const RaycastHit zeroDist = physics->Raycast({0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, 0.0f);
    const RaycastHit negDist = physics->Raycast({0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, -10.0f);
    const RaycastHit nanDist = physics->Raycast({0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, nanVal);
    const RaycastHit infDist = physics->Raycast({0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, infVal);

    EXPECT_FALSE(zeroDir.hasHit);
    EXPECT_FALSE(tinyDir.hasHit);
    EXPECT_FALSE(nanOrigin.hasHit);
    EXPECT_FALSE(infDir.hasHit);
    EXPECT_FALSE(zeroDist.hasHit);
    EXPECT_FALSE(negDist.hasHit);
    EXPECT_FALSE(nanDist.hasHit);
    EXPECT_FALSE(infDist.hasHit);

    EXPECT_TRUE(IsFiniteHit(zeroDir));
    EXPECT_TRUE(IsFiniteHit(nanOrigin));
    EXPECT_TRUE(IsFiniteHit(negDist));

    EXPECT_TRUE(physics->RaycastAll({0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f}, 50.0f).empty());
    EXPECT_TRUE(physics->RaycastAll({nanVal, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, 50.0f).empty());
    EXPECT_TRUE(physics->RaycastAll({0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, -5.0f).empty());

    const RaycastHit filtZero =
        physics->RaycastFiltered({0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f}, 50.0f, CollisionLayers::All);
    const RaycastHit filtNeg =
        physics->RaycastFiltered({0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, -20.0f, CollisionLayers::All);
    EXPECT_FALSE(filtZero.hasHit);
    EXPECT_FALSE(filtNeg.hasHit);
    EXPECT_TRUE(IsFiniteHit(filtZero));
    EXPECT_TRUE(
        physics->RaycastAllFiltered({0.0f, 0.0f, 0.0f}, {nanVal, 0.0f, 1.0f}, 50.0f, CollisionLayers::All).empty());

    physics->Shutdown();
}

TEST(Wave9PhysicsAnimation_ShapeCastsRejectDegenerateDimensionsZeroSweepAndNonFiniteEndpoints)
{
    auto physics = std::make_unique<PhysicsSystem>();
    (void)physics->Initialize();

    PhysicsBodyDesc targetDesc;
    targetDesc.name = "w9_sweep_target";
    targetDesc.type = PhysicsBodyType::Static;
    targetDesc.mass = 0.0f;
    targetDesc.position = {0.0f, 0.0f, 4.0f};
    targetDesc.shape.type = CollisionShapeType::Box;
    targetDesc.shape.dimensions = {2.0f, 2.0f, 2.0f};
    (void)physics->CreateBody(targetDesc);

    const float nanVal = QuietNaN();
    const float infVal = PosInf();
    const DirectX::XMFLOAT3 from{0.0f, 0.0f, 0.0f};
    const DirectX::XMFLOAT3 to{0.0f, 0.0f, 10.0f};

    EXPECT_FALSE(physics->SphereCast(0.0f, from, to).hasHit);
    EXPECT_FALSE(physics->SphereCast(-0.5f, from, to).hasHit);
    EXPECT_FALSE(physics->SphereCast(nanVal, from, to).hasHit);
    EXPECT_FALSE(physics->SphereCast(0.5f, from, from).hasHit);
    EXPECT_FALSE(physics->SphereCast(0.5f, {nanVal, 0.0f, 0.0f}, to).hasHit);
    EXPECT_FALSE(physics->SphereCast(0.5f, from, {0.0f, infVal, 10.0f}).hasHit);

    EXPECT_FALSE(physics->SphereCastFiltered(0.0f, from, to, CollisionLayers::All).hasHit);
    EXPECT_FALSE(physics->SphereCastFiltered(0.5f, from, from, CollisionLayers::All).hasHit);
    EXPECT_FALSE(physics->SphereCastFiltered(0.5f, {0.0f, nanVal, 0.0f}, to, CollisionLayers::All).hasHit);

    EXPECT_FALSE(physics->CapsuleCast(0.0f, 1.0f, from, to).hasHit);
    EXPECT_FALSE(physics->CapsuleCast(-0.25f, 1.0f, from, to).hasHit);
    EXPECT_FALSE(physics->CapsuleCast(0.25f, -1.0f, from, to).hasHit);
    EXPECT_FALSE(physics->CapsuleCast(0.25f, 1.0f, from, from).hasHit);
    EXPECT_FALSE(physics->CapsuleCastFiltered(0.25f, nanVal, from, to, CollisionLayers::All).hasHit);
    EXPECT_FALSE(physics->CapsuleCastFiltered(0.25f, 1.0f, from, {0.0f, 0.0f, nanVal}, CollisionLayers::All).hasHit);

    EXPECT_FALSE(physics->BoxCast({0.0f, 1.0f, 1.0f}, from, to).hasHit);
    EXPECT_FALSE(physics->BoxCast({1.0f, -0.5f, 1.0f}, from, to).hasHit);
    EXPECT_FALSE(physics->BoxCast({0.5f, 0.5f, 0.5f}, from, from).hasHit);
    EXPECT_FALSE(physics->BoxCastFiltered({nanVal, 0.5f, 0.5f}, from, to, CollisionLayers::All).hasHit);

    // Thin positive half-extents (< JPH::cDefaultConvexRadius 0.05f) must clamp convex radius safely without asserting.
    const RaycastHit thinBoxHit = physics->BoxCast({0.01f, 0.01f, 0.01f}, from, to);
    EXPECT_TRUE(IsFiniteHit(thinBoxHit));

    physics->Shutdown();
}

TEST(Wave9PhysicsAnimation_OverlapQueriesRejectInvalidRadiusExtentsAndNonFiniteCenter)
{
    auto physics = std::make_unique<PhysicsSystem>();
    (void)physics->Initialize();

    PhysicsBodyDesc boxDesc;
    boxDesc.name = "w9_overlap_box";
    boxDesc.type = PhysicsBodyType::Static;
    boxDesc.mass = 0.0f;
    boxDesc.position = {0.0f, 0.0f, 0.0f};
    boxDesc.shape.type = CollisionShapeType::Box;
    boxDesc.shape.dimensions = {2.0f, 2.0f, 2.0f};
    std::shared_ptr<PhysicsBody> body = physics->CreateBody(boxDesc);

    const float nanVal = QuietNaN();
    const float infVal = PosInf();

    std::vector<PhysicsBody*> results{body.get()};
    EXPECT_FALSE(physics->SphereOverlap({0.0f, 0.0f, 0.0f}, 0.0f, results));
    EXPECT_TRUE(results.empty());

    results.push_back(body.get());
    EXPECT_FALSE(physics->SphereOverlap({0.0f, 0.0f, 0.0f}, -1.0f, results));
    EXPECT_TRUE(results.empty());

    results.push_back(body.get());
    EXPECT_FALSE(physics->SphereOverlap({nanVal, 0.0f, 0.0f}, 2.0f, results));
    EXPECT_TRUE(results.empty());

    results.push_back(body.get());
    EXPECT_FALSE(physics->SphereOverlapFiltered({0.0f, infVal, 0.0f}, 2.0f, CollisionLayers::All, results));
    EXPECT_TRUE(results.empty());

    results.push_back(body.get());
    EXPECT_FALSE(physics->SphereOverlapFiltered({0.0f, 0.0f, 0.0f}, -0.1f, CollisionLayers::All, results));
    EXPECT_TRUE(results.empty());

    results.push_back(body.get());
    EXPECT_FALSE(physics->BoxOverlap({0.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 1.0f}, results));
    EXPECT_TRUE(results.empty());

    results.push_back(body.get());
    EXPECT_FALSE(physics->BoxOverlapFiltered({0.0f, 0.0f, 0.0f}, {1.0f, -1.0f, 1.0f}, CollisionLayers::All, results));
    EXPECT_TRUE(results.empty());

    physics->Shutdown();
}

TEST(Wave9PhysicsAnimation_CollisionSystemPrimitivesRejectNaNAndZeroDirectionFailClosed)
{
    const float nanVal = QuietNaN();
    const float infVal = PosInf();

    BoundingSphere validSphere{{0.0f, 0.0f, 5.0f}, 1.0f};
    BoundingSphere negSphere{{0.0f, 0.0f, 5.0f}, -1.0f};
    BoundingBox validBox{{-1.0f, -1.0f, 4.0f}, {1.0f, 1.0f, 6.0f}};
    BoundingBox invertedBox{{2.0f, 2.0f, 2.0f}, {-2.0f, -2.0f, -2.0f}};

    EXPECT_FALSE(CollisionSystem::RayVsSphere(Ray{{0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f}}, validSphere).Hit);
    EXPECT_FALSE(CollisionSystem::RayVsSphere(Ray{{nanVal, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}}, validSphere).Hit);
    EXPECT_FALSE(CollisionSystem::RayVsSphere(Ray{{0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}}, negSphere).Hit);

    EXPECT_FALSE(CollisionSystem::RayVsBox(Ray{{0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f}}, validBox).Hit);
    EXPECT_FALSE(CollisionSystem::RayVsBox(Ray{{0.0f, 0.0f, 0.0f}, {nanVal, 0.0f, 1.0f}}, validBox).Hit);
    EXPECT_FALSE(CollisionSystem::RayVsBox(Ray{{0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}}, invertedBox).Hit);

    EXPECT_FALSE(CollisionSystem::RayVsPlane(Ray{{0.0f, 0.0f, 0.0f}, {nanVal, 0.0f, 1.0f}}, {0.0f, 0.0f, 5.0f},
                                             {0.0f, 0.0f, -1.0f})
                     .Hit);
    EXPECT_FALSE(
        CollisionSystem::RayVsPlane(Ray{{0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}}, {0.0f, 0.0f, 5.0f}, {0.0f, 0.0f, 0.0f})
            .Hit);

    EXPECT_FALSE(CollisionSystem::RayVsTriangle(Ray{{0.0f, 0.0f, 0.0f}, {0.0f, infVal, 1.0f}}, {-1.0f, -1.0f, 5.0f},
                                                {1.0f, -1.0f, 5.0f}, {0.0f, 1.0f, 5.0f})
                     .Hit);

    float hitTime = -1.0f;
    EXPECT_FALSE(CollisionSystem::SweepSphereVsSphere(validSphere, {nanVal, 0.0f, 0.0f}, validSphere, hitTime).Hit);
    EXPECT_NEAR(hitTime, 0.0f, kEps);
    EXPECT_FALSE(CollisionSystem::SweepSphereVsBox(validSphere, {0.0f, 0.0f, nanVal}, validBox, hitTime).Hit);
    EXPECT_FALSE(CollisionSystem::SweepBoxVsBox(invertedBox, {0.0f, 0.0f, 1.0f}, validBox, hitTime).Hit);

    const DirectX::XMFLOAT3 zeroNorm = CollisionSystem::Vector3Normalize({0.0f, 0.0f, 0.0f});
    const DirectX::XMFLOAT3 nanNorm = CollisionSystem::Vector3Normalize({nanVal, 1.0f, 0.0f});
    EXPECT_TRUE(IsFiniteVec3(zeroNorm));
    EXPECT_TRUE(IsFiniteVec3(nanNorm));
    EXPECT_NEAR(zeroNorm.x, 0.0f, kEps);
    EXPECT_NEAR(nanNorm.x, 0.0f, kEps);
}

// ============================================================================
// Primitive fallback behavior and valid spatial queries after invalid calls
// ============================================================================

TEST(Wave9PhysicsAnimation_InvalidSphereTransformsAndRayParameterFailClosed)
{
    // The largest scale can overflow the length calculation itself. The smaller one
    // has a finite length but still overflows when multiplied by the radius.
    for (float scale : {0.0f, 1.0e20f, 1.0e15f})
    {
        BoundingSphere sphere{{1.0f, 2.0f, 3.0f}, 1.0e25f};
        sphere.Transform(DirectX::XMMatrixScaling(scale, scale, scale));
        EXPECT_EQ(sphere.Center.x, 1.0f);
        EXPECT_EQ(sphere.Center.y, 2.0f);
        EXPECT_EQ(sphere.Center.z, 3.0f);
        EXPECT_EQ(sphere.Radius, 1.0e25f);
    }

    const Ray ray{{2.0f, 3.0f, 4.0f}, {1.0f, 0.0f, 0.0f}};
    const auto point = ray.GetPoint(QuietNaN());
    EXPECT_TRUE(IsFiniteVec3(point));
    EXPECT_EQ(point.x, ray.Origin.x);
    EXPECT_EQ(point.y, ray.Origin.y);
    EXPECT_EQ(point.z, ray.Origin.z);
}

TEST(Wave9PhysicsAnimation_ValidRaycastAndFilteredCastPreservedAfterInvalidQueries)
{
    auto physics = std::make_unique<PhysicsSystem>();
    const HRESULT hr = physics->Initialize();

    PhysicsBodyDesc debrisDesc;
    debrisDesc.name = "w9_debris_blocker";
    debrisDesc.type = PhysicsBodyType::Static;
    debrisDesc.mass = 0.0f;
    debrisDesc.position = {0.0f, 0.0f, 4.0f};
    debrisDesc.shape.type = CollisionShapeType::Box;
    debrisDesc.shape.dimensions = {2.0f, 2.0f, 1.0f};
    debrisDesc.collisionGroup = CollisionLayers::Debris;
    auto debris = physics->CreateBody(debrisDesc);

    PhysicsBodyDesc targetDesc;
    targetDesc.name = "w9_solid_target";
    targetDesc.type = PhysicsBodyType::Static;
    targetDesc.mass = 0.0f;
    targetDesc.position = {0.0f, 0.0f, 10.0f};
    targetDesc.shape.type = CollisionShapeType::Box;
    targetDesc.shape.dimensions = {2.0f, 2.0f, 1.0f};
    targetDesc.collisionGroup = CollisionLayers::WorldStatic;
    targetDesc.entityId = 901u;
    auto target = physics->CreateBody(targetDesc);

    // Issue invalid queries first on the same PhysicsSystem.
    const float nanVal = QuietNaN();
    EXPECT_FALSE(physics->Raycast({0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f}, 50.0f).hasHit);
    EXPECT_FALSE(
        physics->RaycastFiltered({nanVal, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, 50.0f, CollisionLayers::All).hasHit);
    EXPECT_FALSE(physics->SphereCast(-2.0f, {0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 20.0f}).hasHit);
    EXPECT_FALSE(
        physics->CapsuleCastFiltered(0.0f, 1.0f, {0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 20.0f}, CollisionLayers::HitscanMask)
            .hasHit);

#ifdef SPARK_TEST_HAS_PHYSICS
    ASSERT_TRUE(SUCCEEDED(hr));
    ASSERT_TRUE(debris != nullptr && target != nullptr);

    // Unfiltered raycast hits the closer debris body at z = 3.5.
    const RaycastHit rawHit = physics->Raycast({0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, 50.0f);
    ASSERT_TRUE(rawHit.hasHit);
    EXPECT_TRUE(rawHit.body == debris.get());
    EXPECT_NEAR(rawHit.distance, 3.5f, 0.05f);

    // Hitscan-filtered raycast skips debris and hits the solid target at z = 9.5.
    const RaycastHit filtHit =
        physics->RaycastFiltered({0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, 50.0f, CollisionLayers::HitscanMask);
    ASSERT_TRUE(filtHit.hasHit);
    EXPECT_TRUE(filtHit.body == target.get());
    EXPECT_EQ(filtHit.entityId, uint32_t{901});
    EXPECT_NEAR(filtHit.distance, 9.5f, 0.05f);
    EXPECT_NEAR(filtHit.normal.z, -1.0f, 0.02f);

    // Filtered capsule cast also skips debris and lands cleanly on target.
    const RaycastHit capsuleHit = physics->CapsuleCastFiltered(0.25f, 0.5f, {0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 20.0f},
                                                               CollisionLayers::HitscanMask);
    ASSERT_TRUE(capsuleHit.hasHit);
    EXPECT_TRUE(capsuleHit.body == target.get());
    EXPECT_TRUE(IsFiniteHit(capsuleHit));

    std::vector<PhysicsBody*> overlapBodies;
    EXPECT_TRUE(physics->SphereOverlapFiltered({0.0f, 0.0f, 10.0f}, 1.0f, CollisionLayers::HitscanMask, overlapBodies));
    EXPECT_EQ(overlapBodies.size(), size_t{1});
    EXPECT_TRUE(overlapBodies[0] == target.get());
#else
    (void)hr;
    EXPECT_TRUE(debris != nullptr && target != nullptr);
#endif

    physics->Shutdown();
}

// ============================================================================
// 6-8. Trigger-Overlap Destruction Purge & Lifecycle Across RemoveBody/Shutdown
// ============================================================================

TEST(Wave9PhysicsAnimation_TriggerOverlapPurgedOnRemoveBodyWithImmediateSlotReuse)
{
    auto physics = std::make_unique<PhysicsSystem>();
    const HRESULT hr = physics->Initialize();
    Spark::EventBus bus;
    physics->SetEventBus(&bus);

    std::vector<Spark::TriggerEnterEvent> busEnters;
    std::vector<Spark::TriggerExitEvent> busExits;
    auto enterSub = bus.Subscribe<Spark::TriggerEnterEvent>([&busEnters](const Spark::TriggerEnterEvent& e)
                                                            { busEnters.push_back(e); });
    auto exitSub = bus.Subscribe<Spark::TriggerExitEvent>([&busExits](const Spark::TriggerExitEvent& e)
                                                          { busExits.push_back(e); });

    PhysicsBodyDesc triggerDesc;
    triggerDesc.name = "w9_trigger_zone";
    triggerDesc.type = PhysicsBodyType::Static;
    triggerDesc.mass = 0.0f;
    triggerDesc.isTrigger = true;
    triggerDesc.entityId = 100u;
    triggerDesc.shape.type = CollisionShapeType::Box;
    triggerDesc.shape.dimensions = {6.0f, 6.0f, 6.0f};
    auto triggerBody = physics->CreateBody(triggerDesc);

    int callbackEnters = 0;
    int callbackExits = 0;
    std::vector<uint32_t> enteredEntities;
    std::vector<uint32_t> exitedEntities;

    physics->SetTriggerCallback(
        [&](PhysicsBody* a, PhysicsBody* b, bool entered)
        {
            const PhysicsBody* visitor = (a == triggerBody.get()) ? b : a;
            const uint32_t visitorEntity = visitor ? visitor->GetEntityID() : 0u;
            if (entered)
            {
                ++callbackEnters;
                enteredEntities.push_back(visitorEntity);
            }
            else
            {
                ++callbackExits;
                exitedEntities.push_back(visitorEntity);
            }
        });

    PhysicsBodyDesc descA;
    descA.name = "w9_visitor_A";
    descA.type = PhysicsBodyType::Dynamic;
    descA.gravityFactor = 0.0f;
    descA.entityId = 201u;
    descA.shape.type = CollisionShapeType::Box;
    descA.shape.dimensions = {1.0f, 1.0f, 1.0f};
    auto bodyA = physics->CreateBody(descA);

#ifdef SPARK_TEST_HAS_PHYSICS
    ASSERT_TRUE(SUCCEEDED(hr));
    ASSERT_TRUE(triggerBody != nullptr && bodyA != nullptr);
    const uint32_t slotIndexA = bodyA->GetJoltBodyID() & 0x007FFFFFu;

    physics->StepFixed(2);
    EXPECT_EQ(callbackEnters, 1);
    EXPECT_EQ(callbackExits, 0);
    ASSERT_EQ(enteredEntities.size(), size_t{1});
    EXPECT_EQ(enteredEntities[0], uint32_t{201});
    EXPECT_EQ(busEnters.size(), size_t{1});
    EXPECT_EQ(busExits.size(), size_t{0});

    // Remove body A and immediately spawn body B inside trigger T (reusing Jolt's freed body slot).
    physics->RemoveBody(bodyA);
    bodyA.reset();

    PhysicsBodyDesc descB = descA;
    descB.name = "w9_visitor_B";
    descB.entityId = 202u;
    auto bodyB = physics->CreateBody(descB);
    ASSERT_TRUE(bodyB != nullptr);
    const uint32_t slotIndexB = bodyB->GetJoltBodyID() & 0x007FFFFFu;
    EXPECT_EQ(slotIndexB, slotIndexA);

    physics->StepFixed(2);
    EXPECT_EQ(callbackEnters, 2);
    EXPECT_EQ(callbackExits, 0);
    ASSERT_EQ(enteredEntities.size(), size_t{2});
    EXPECT_EQ(enteredEntities[1], uint32_t{202});
    EXPECT_EQ(busEnters.size(), size_t{2});
    EXPECT_EQ(busExits.size(), size_t{0});

    physics->RemoveBody(bodyB);
#else
    (void)hr;
    ASSERT_TRUE(triggerBody != nullptr && bodyA != nullptr);
    physics->RemoveBody(bodyA);
    EXPECT_EQ(callbackExits, 0);
#endif

    physics->SetTriggerCallback(nullptr);
    physics->SetEventBus(nullptr);
    physics->Shutdown();
}

TEST(Wave9PhysicsAnimation_TriggerReentrantRemoveAndRecreateDuringCallbackPurgesInFlightPair)
{
    auto physics = std::make_unique<PhysicsSystem>();
    const HRESULT hr = physics->Initialize();

    PhysicsBodyDesc triggerDesc;
    triggerDesc.name = "w9_reentrant_trigger";
    triggerDesc.type = PhysicsBodyType::Static;
    triggerDesc.mass = 0.0f;
    triggerDesc.isTrigger = true;
    triggerDesc.entityId = 300u;
    triggerDesc.shape.type = CollisionShapeType::Box;
    triggerDesc.shape.dimensions = {6.0f, 6.0f, 6.0f};
    auto triggerBody = physics->CreateBody(triggerDesc);

    PhysicsBodyDesc visitorDesc;
    visitorDesc.name = "w9_reentrant_A";
    visitorDesc.type = PhysicsBodyType::Dynamic;
    visitorDesc.gravityFactor = 0.0f;
    visitorDesc.entityId = 301u;
    visitorDesc.shape.type = CollisionShapeType::Box;
    visitorDesc.shape.dimensions = {1.0f, 1.0f, 1.0f};
    auto bodyA = physics->CreateBody(visitorDesc);
    std::shared_ptr<PhysicsBody> bodyB;

    std::vector<uint32_t> enterOrder;
    std::vector<uint32_t> exitOrder;

    physics->SetTriggerCallback(
        [&](PhysicsBody* first, PhysicsBody* second, bool entered)
        {
            PhysicsBody* other = (first == triggerBody.get()) ? second : first;
            const uint32_t entityId = other ? other->GetEntityID() : 0u;
            if (entered)
            {
                enterOrder.push_back(entityId);
                if (entityId == 301u && bodyA)
                {
                    physics->RemoveBody(bodyA);
                    bodyA.reset();

                    PhysicsBodyDesc spawnDesc = visitorDesc;
                    spawnDesc.name = "w9_reentrant_B";
                    spawnDesc.entityId = 302u;
                    bodyB = physics->CreateBody(spawnDesc);
                }
            }
            else
            {
                exitOrder.push_back(entityId);
            }
        });

#ifdef SPARK_TEST_HAS_PHYSICS
    ASSERT_TRUE(SUCCEEDED(hr));
    ASSERT_TRUE(triggerBody != nullptr && bodyA != nullptr);

    physics->StepFixed(2);
    ASSERT_EQ(enterOrder.size(), size_t{1});
    EXPECT_EQ(enterOrder[0], uint32_t{301});
    EXPECT_TRUE(exitOrder.empty());
    ASSERT_TRUE(bodyB != nullptr);

    // Next step must fire OnTriggerEnter for newly spawned bodyB (302) with zero phantom exit for 301.
    physics->StepFixed(2);
    ASSERT_EQ(enterOrder.size(), size_t{2});
    EXPECT_EQ(enterOrder[1], uint32_t{302});
    EXPECT_TRUE(exitOrder.empty());

    // Moving bodyB outside trigger T fires clean OnTriggerExit for 302.
    bodyB->SetPosition({50.0f, 50.0f, 50.0f});
    physics->StepFixed(2);
    ASSERT_EQ(exitOrder.size(), size_t{1});
    EXPECT_EQ(exitOrder[0], uint32_t{302});
#else
    (void)hr;
    EXPECT_TRUE(triggerBody != nullptr && bodyA != nullptr);
#endif

    physics->Shutdown();
}

#ifdef SPARK_TEST_HAS_PHYSICS
TEST(Wave9PhysicsAnimation_DrainedContactsRejectRecycledBodyIdBeforeDispatch)
{
    Spark::EventBus bus;
    auto physics = std::make_unique<PhysicsSystem>();
    ASSERT_TRUE(SUCCEEDED(physics->Initialize()));
    physics->SetEventBus(&bus);
    PhysicsBodyDesc sensor;
    sensor.type = PhysicsBodyType::Static;
    sensor.mass = 0.0f;
    sensor.isTrigger = true;
    sensor.entityId = 400u;
    sensor.shape.type = CollisionShapeType::Box;
    sensor.shape.dimensions = {10.0f, 10.0f, 10.0f};
    auto trigger = physics->CreateBody(sensor);

    PhysicsBodyDesc visitor;
    visitor.type = PhysicsBodyType::Dynamic;
    visitor.gravityFactor = 0.0f;
    visitor.shape.type = CollisionShapeType::Box;
    visitor.shape.dimensions = {1.0f, 1.0f, 1.0f};
    visitor.position = {-2.0f, 0.0f, 0.0f};
    visitor.entityId = 401u;
    auto left = physics->CreateBody(visitor);
    visitor.position.x = 2.0f;
    visitor.entityId = 402u;
    auto right = physics->CreateBody(visitor);
    ASSERT_TRUE(trigger && left && right);

    std::vector<uint32_t> callbacks, events;
    auto sub = bus.Subscribe<Spark::TriggerEnterEvent>([&](const Spark::TriggerEnterEvent& event)
                                                       { events.push_back(event.entityId); });
    std::shared_ptr<PhysicsBody> replacement;
    uint32_t pendingId = 0;
    physics->SetTriggerCallback(
        [&](PhysicsBody* a, PhysicsBody* b, bool entered)
        {
            if (!entered)
                return;
            const auto* first = a == trigger.get() ? b : a;
            callbacks.push_back(first->GetEntityID());
            if (callbacks.size() != 1)
                return;

            // Whichever visitor Jolt reports first, the other has a pending overlap.
            // Roll the sequence byte all the way around, keeping the replacement outside.
            auto pending = first == left.get() ? right : left;
            pendingId = pending->GetJoltBodyID();
            physics->RemoveBody(pending);
            visitor.position.x = 50.0f;
            visitor.entityId = 403u;
            for (unsigned i = 0; i < 256; ++i)
            {
                replacement = physics->CreateBody(visitor);
                if (!replacement || replacement->GetJoltBodyID() == pendingId)
                    break;
                physics->RemoveBody(replacement);
            }
        });

    physics->StepFixed(1);
    ASSERT_TRUE(replacement != nullptr);
    ASSERT_EQ(replacement->GetJoltBodyID(), pendingId);
    ASSERT_EQ(callbacks.size(), size_t{1});
    ASSERT_EQ(events.size(), size_t{1});
    EXPECT_EQ(events.front(), callbacks.front());
    EXPECT_TRUE(callbacks.front() == 401u || callbacks.front() == 402u);

    replacement->SetPosition({0.0f, 0.0f, 0.0f});
    physics->StepFixed(1);
    ASSERT_EQ(callbacks.size(), size_t{2});
    ASSERT_EQ(events.size(), size_t{2});
    EXPECT_EQ(callbacks.back(), 403u);
    EXPECT_EQ(events.back(), 403u);
    physics->SetTriggerCallback(nullptr);
    physics->Shutdown();
}
#endif

TEST(Wave9PhysicsAnimation_ShutdownPurgesActiveTriggerPairsCallbacksAndPendingState)
{
    auto physics = std::make_unique<PhysicsSystem>();
    (void)physics->Initialize();

    int triggerCalls = 0;
    physics->SetTriggerCallback([&triggerCalls](PhysicsBody*, PhysicsBody*, bool) { ++triggerCalls; });

    PhysicsBodyDesc sensorDesc;
    sensorDesc.name = "w9_shutdown_sensor";
    sensorDesc.type = PhysicsBodyType::Static;
    sensorDesc.mass = 0.0f;
    sensorDesc.isTrigger = true;
    sensorDesc.shape.dimensions = {4.0f, 4.0f, 4.0f};
    auto sensor = physics->CreateBody(sensorDesc);

    PhysicsBodyDesc boxDesc;
    boxDesc.name = "w9_shutdown_box";
    boxDesc.gravityFactor = 0.0f;
    auto box = physics->CreateBody(boxDesc);

    physics->StepFixed(1);
    const int callsBeforeShutdown = triggerCalls;

    physics->Shutdown();
    EXPECT_TRUE(physics->GetBodies().empty());

    // Re-initialize on the same PhysicsSystem: cleared callbacks and trigger pairs must not fire stale events.
    (void)physics->Initialize();
    auto postBox = physics->CreateBody(boxDesc);
    EXPECT_TRUE(postBox != nullptr);
    physics->StepFixed(1);
    EXPECT_EQ(triggerCalls, callsBeforeShutdown);
    EXPECT_NEAR(physics->GetInterpolationAlpha(), 1.0f, kEps);

    physics->Shutdown();
    (void)sensor;
    (void)box;
}

// ============================================================================
// 9-11. Pause/Resume Bounding & PhysicsBody / CharacterController Finite Guards
// ============================================================================

TEST(Wave9PhysicsAnimation_UpdateAndStepFixedBoundPauseResumeSpikesAndRejectInvalidTimestep)
{
    auto physics = std::make_unique<PhysicsSystem>();
    const HRESULT hr = physics->Initialize();

    PhysicsBodyDesc fallingDesc;
    fallingDesc.name = "w9_pause_spike_body";
    fallingDesc.type = PhysicsBodyType::Dynamic;
    fallingDesc.mass = 2.0f;
    fallingDesc.position = {0.0f, 50.0f, 0.0f};
    fallingDesc.linearVelocity = {0.0f, -6.0f, 0.0f};
    fallingDesc.material.linearDamping = 0.0f;
    fallingDesc.gravityFactor = 0.0f;
    auto body = physics->CreateBody(fallingDesc);
    ASSERT_TRUE(body != nullptr);

    const float nanVal = QuietNaN();
    const float infVal = PosInf();

    physics->SetTimeStep(kFixedDt);
    physics->SetMaxSubsteps(6);

    // Invalid deltaTime values must be complete no-ops and preserve finite interpolation alpha.
    physics->Update(nanVal);
    physics->Update(infVal);
    physics->Update(-infVal);
    physics->Update(-0.5f);
    EXPECT_NEAR(body->GetPosition().y, 50.0f, kEps);
    EXPECT_TRUE(std::isfinite(physics->GetInterpolationAlpha()));

    // Huge 10.0s pause/resume spike must run at most 6 substeps (6 * (1/60) * 6 m/s = 0.6 m), never 60 m.
    physics->Update(10.0f);
    const DirectX::XMFLOAT3 afterSpike = body->GetPosition();
    EXPECT_TRUE(IsFiniteVec3(afterSpike));
    EXPECT_GE(afterSpike.y, 49.0f);
    EXPECT_LE(physics->GetInterpolationAlpha(), 1.0f);
    EXPECT_GE(physics->GetInterpolationAlpha(), 0.0f);

    // Misconfigured huge SetMaxSubsteps(100000) must still be bounded by the hard substep ceiling (<= 64).
    physics->SetMaxSubsteps(100000);
    const uint32_t executedSteps = physics->StepFixed(5000, nanVal);
    EXPECT_LE(executedSteps, uint32_t{64});
    EXPECT_NEAR(physics->GetInterpolationAlpha(), 1.0f, kEps);

    // Pausing and resuming clears accumulated remainder cleanly.
    physics->Console_PausePhysics(true);
    physics->Update(5.0f);
    const float pausedY = body->GetPosition().y;
    physics->Console_PausePhysics(false);
    EXPECT_NEAR(body->GetPosition().y, pausedY, kEps);

#ifdef SPARK_TEST_HAS_PHYSICS
    ASSERT_TRUE(SUCCEEDED(hr));
    EXPECT_EQ(executedSteps, uint32_t{64});
#else
    (void)hr;
#endif

    physics->Shutdown();
}

TEST(Wave9PhysicsAnimation_PhysicsBodyRejectsNonFiniteVelocityForceTorqueAndTransform)
{
    auto physics = std::make_unique<PhysicsSystem>();
    (void)physics->Initialize();
    physics->SetGravity({0.0f, 0.0f, 0.0f});

    const float nanVal = QuietNaN();
    const float infVal = PosInf();

    // CreateBody with non-finite initial position must fail closed.
    PhysicsBodyDesc badDesc;
    badDesc.position = {nanVal, 0.0f, 0.0f};
    EXPECT_TRUE(physics->CreateBody(badDesc) == nullptr);

    PhysicsBodyDesc validDesc;
    validDesc.name = "w9_guarded_body";
    validDesc.type = PhysicsBodyType::Dynamic;
    validDesc.mass = 4.0f;
    validDesc.position = {1.0f, 2.0f, 3.0f};
    validDesc.gravityFactor = 0.0f;
    auto body = physics->CreateBody(validDesc);
    ASSERT_TRUE(body != nullptr);

    body->SetLinearVelocity({2.0f, -1.0f, 0.5f});
    body->SetAngularVelocity({0.0f, 1.0f, 0.0f});

    // Attempt every non-finite mutation.
    body->SetPosition({nanVal, 5.0f, 5.0f});
    body->SetPosition({0.0f, infVal, 0.0f});
    body->SetRotation({0.0f, nanVal, 0.0f});
    body->SetLinearVelocity({nanVal, 0.0f, 0.0f});
    body->SetLinearVelocity({0.0f, -infVal, 0.0f});
    body->SetAngularVelocity({0.0f, 0.0f, nanVal});
    body->ApplyForce({nanVal, 10.0f, 0.0f});
    body->ApplyForce({10.0f, 0.0f, 0.0f}, {0.0f, nanVal, 0.0f});
    body->ApplyImpulse({0.0f, infVal, 0.0f});
    body->ApplyTorque({nanVal, 0.0f, 0.0f});
    body->ApplyTorqueImpulse({0.0f, 0.0f, infVal});
    body->SetMass(-5.0f);
    body->SetMass(nanVal);

    DirectX::XMMATRIX poisonMat = DirectX::XMMatrixIdentity();
    poisonMat.r[3] = DirectX::XMVectorSet(nanVal, 0.0f, 0.0f, 1.0f);
    body->SetTransform(poisonMat);

    const DirectX::XMFLOAT3 pos = body->GetPosition();
    const DirectX::XMFLOAT3 linVel = body->GetLinearVelocity();
    const DirectX::XMFLOAT3 angVel = body->GetAngularVelocity();
    const DirectX::XMFLOAT3 interpPos = body->GetInterpolatedPosition(nanVal);
    EXPECT_TRUE(IsFiniteVec3(pos));
    EXPECT_TRUE(IsFiniteVec3(linVel));
    EXPECT_TRUE(IsFiniteVec3(angVel));
    EXPECT_TRUE(IsFiniteVec3(interpPos));
    EXPECT_NEAR(pos.x, 1.0f, kEps);
    EXPECT_NEAR(pos.y, 2.0f, kEps);
    EXPECT_NEAR(pos.z, 3.0f, kEps);
    EXPECT_NEAR(linVel.x, 2.0f, kEps);
    EXPECT_NEAR(linVel.y, -1.0f, kEps);
    EXPECT_NEAR(body->GetMass(), 4.0f, 0.05f);

    physics->StepFixed(2);
    EXPECT_TRUE(IsFiniteVec3(body->GetPosition()));
    EXPECT_TRUE(IsFiniteVec3(body->GetLinearVelocity()));

    physics->Shutdown();
}

TEST(Wave9PhysicsAnimation_CharacterControllerRejectsNonFiniteMutationsAndBoundsStepSpike)
{
    const float nanVal = QuietNaN();
    const float infVal = PosInf();

    // Null-world controller retains configured safe state across non-finite calls.
    CharacterControllerDesc nullDesc;
    nullDesc.position = {2.0f, 3.0f, 4.0f};
    CharacterController nullController(nullptr, nullDesc);
    nullController.SetPosition({nanVal, 0.0f, 0.0f});
    nullController.SetRotation({0.0f, 0.0f, 0.0f, 0.0f});
    nullController.SetLinearVelocity({infVal, 0.0f, 0.0f});
    nullController.SetUp({0.0f, 0.0f, 0.0f});
    nullController.Update(nanVal, {0.0f, -9.81f, 0.0f});
    nullController.Update(kFixedDt, {0.0f, nanVal, 0.0f});
    EXPECT_NEAR(nullController.GetPosition().x, 2.0f, kEps);

    auto physics = std::make_unique<PhysicsSystem>();
    const HRESULT hr = physics->Initialize();
#ifdef SPARK_TEST_HAS_PHYSICS
    ASSERT_TRUE(SUCCEEDED(hr));

    //Even with degenerate descriptor fields (zero rotation norm, zero up, negative radius), init stays finite.
    CharacterControllerDesc desc;
    desc.radius = -1.0f;
    desc.height = 1.8f;
    desc.position = {0.0f, 5.0f, 0.0f};
    desc.rotation = {0.0f, 0.0f, 0.0f, 0.0f};
    desc.up = {0.0f, 0.0f, 0.0f};

    auto controller = physics->CreateCharacterController(desc);
    ASSERT_TRUE(controller != nullptr);

    controller->SetPosition({1.0f, 4.0f, 2.0f});
    controller->SetLinearVelocity({2.0f, 0.0f, 0.0f});

    // Non-finite / zero-norm mutations must be rejected without corrupting Jolt CharacterVirtual.
    controller->SetPosition({nanVal, 0.0f, 0.0f});
    controller->SetRotation({0.0f, 0.0f, 0.0f, 0.0f});
    controller->SetRotation({nanVal, 0.0f, 0.0f, 1.0f});
    controller->SetLinearVelocity({0.0f, infVal, 0.0f});
    controller->SetUp({0.0f, 0.0f, 0.0f});
    controller->SetUp({nanVal, 1.0f, 0.0f});
    controller->Update(nanVal, {0.0f, -9.81f, 0.0f});
    controller->Update(-1.0f, {0.0f, -9.81f, 0.0f});
    controller->Update(kFixedDt, {0.0f, nanVal, 0.0f});

    EXPECT_NEAR(controller->GetPosition().x, 1.0f, kEps);
    EXPECT_NEAR(controller->GetLinearVelocity().x, 2.0f, kEps);

    // Huge 10.0s pause spike must clamp step dt (<= 0.25s => moves <= ~0.5m along X, not 20m).
    controller->Update(10.0f, {0.0f, 0.0f, 0.0f});
    const DirectX::XMFLOAT3 steppedPos = controller->GetPosition();
    EXPECT_TRUE(IsFiniteVec3(steppedPos));
    EXPECT_GT(steppedPos.x, 1.0f);
    EXPECT_LE(steppedPos.x, 2.0f);

    controller.reset();
#else
    (void)hr;
#endif
    physics->Shutdown();
}

// ============================================================================
// 12-15. AnimationClip & AnimationEvaluator Keyframe Sampling Guards
// ============================================================================

TEST(Wave9PhysicsAnimation_SampleClipHandlesEmptyAndZeroDurationClipsWithoutNaN)
{
    const Spark::Animation::Skeleton skel = MakeLinearChainSkeleton(3, 1.5f);

    Spark::Animation::AnimationClip emptyClip;
    emptyClip.name = "w9_empty";
    emptyClip.duration = 0.0f;
    emptyClip.loop = true;

    std::vector<DirectX::XMFLOAT4X4> locals;
    Spark::Animation::AnimationEvaluator::SampleClip(emptyClip, skel, 2.5f, locals);
    ASSERT_EQ(locals.size(), size_t{3});
    for (size_t i = 0; i < locals.size(); ++i)
    {
        EXPECT_TRUE(IsUnitRotationMatrix(locals[i]));
    }
    EXPECT_NEAR(locals[1].m[3][0], 1.5f, kEps);

    // Zero-duration and negative-duration clips with a channel must sample cleanly without fmod(t, 0).
    Spark::Animation::AnimationClip zeroDurClip;
    zeroDurClip.name = "w9_zero_dur";
    zeroDurClip.duration = 0.0f;
    zeroDurClip.loop = true;

    Spark::Animation::BoneAnimation rootCh;
    rootCh.boneName = "bone_0";
    rootCh.boneIndex = 0;
    rootCh.positionKeys = {{0.0f, {4.0f, 2.0f, -1.0f}}};
    zeroDurClip.channels.push_back(rootCh);

    Spark::Animation::AnimationEvaluator::SampleClip(zeroDurClip, skel, 3.7f, locals);
    EXPECT_TRUE(IsUnitRotationMatrix(locals[0]));
    EXPECT_NEAR(locals[0].m[3][0], 4.0f, kEps);
    EXPECT_NEAR(locals[0].m[3][1], 2.0f, kEps);

    zeroDurClip.duration = -5.0f;
    Spark::Animation::AnimationEvaluator::SampleClip(zeroDurClip, skel, -1.0f, locals);
    EXPECT_TRUE(IsUnitRotationMatrix(locals[0]));
    EXPECT_NEAR(locals[0].m[3][0], 4.0f, kEps);
}

TEST(Wave9PhysicsAnimation_SampleClipHandlesCoincidentTimestampsAndNaNSampleTime)
{
    const Spark::Animation::Skeleton skel = MakeLinearChainSkeleton(2, 1.0f);
    const float nanVal = QuietNaN();
    const float infVal = PosInf();

    Spark::Animation::AnimationClip clip;
    clip.name = "w9_coincident";
    clip.duration = 1.0f;
    clip.loop = true;

    Spark::Animation::BoneAnimation ch;
    ch.boneName = "bone_0";
    ch.boneIndex = 0;
    ch.positionKeys = {{0.5f, {2.0f, 0.0f, 0.0f}}, {0.5f, {8.0f, 0.0f, 0.0f}}, {1.0f, {10.0f, 0.0f, 0.0f}}};
    ch.rotationKeys = {{0.5f, {0.0f, 0.0f, 0.0f, 1.0f}}, {0.5f, {0.0f, 1.0f, 0.0f, 0.0f}}};
    ch.scaleKeys = {{0.5f, {1.0f, 1.0f, 1.0f}}, {0.5f, {2.0f, 2.0f, 2.0f}}};
    clip.channels.push_back(ch);

    std::vector<DirectX::XMFLOAT4X4> locals;
    Spark::Animation::AnimationEvaluator::SampleClip(clip, skel, 0.5f, locals);
    ASSERT_EQ(locals.size(), size_t{2});
    EXPECT_TRUE(IsUnitRotationMatrix(locals[0]));

    Spark::Animation::AnimationEvaluator::SampleClip(clip, skel, nanVal, locals);
    EXPECT_TRUE(IsUnitRotationMatrix(locals[0]));

    Spark::Animation::AnimationEvaluator::SampleClip(clip, skel, infVal, locals);
    EXPECT_TRUE(IsUnitRotationMatrix(locals[0]));

    Spark::Animation::AnimationEvaluator::SampleClip(clip, skel, -infVal, locals);
    EXPECT_TRUE(IsUnitRotationMatrix(locals[0]));
}

TEST(Wave9PhysicsAnimation_SampleClipSanitizesZeroNormAndNonFiniteQuaternionsAndVectors)
{
    const Spark::Animation::Skeleton skel = MakeLinearChainSkeleton(1, 1.0f);
    const float nanVal = QuietNaN();

    Spark::Animation::BoneAnimation ch;
    ch.boneName = "bone_0";
    ch.boneIndex = 0;
    ch.positionKeys = {{0.0f, {nanVal, 2.0f, 3.0f}}, {1.0f, {4.0f, 5.0f, 6.0f}}};
    ch.rotationKeys = {{0.0f, {0.0f, 0.0f, 0.0f, 0.0f}}, {1.0f, {0.0f, 5.0f, 0.0f, 0.0f}}};
    ch.scaleKeys = {{0.0f, {nanVal, 1.0f, 1.0f}}, {1.0f, {2.0f, 2.0f, 2.0f}}};

    const DirectX::XMFLOAT4 rotAtZero = ch.InterpolateRotation(0.0f);
    const DirectX::XMFLOAT4 rotAtMid = ch.InterpolateRotation(0.5f);
    const DirectX::XMFLOAT4 rotAtOne = ch.InterpolateRotation(1.0f);
    EXPECT_TRUE(IsFiniteVec4(rotAtZero));
    EXPECT_TRUE(IsFiniteVec4(rotAtMid));
    EXPECT_TRUE(IsFiniteVec4(rotAtOne));

    const float normZero = std::sqrt(rotAtZero.x * rotAtZero.x + rotAtZero.y * rotAtZero.y + rotAtZero.z * rotAtZero.z +
                                     rotAtZero.w * rotAtZero.w);
    const float normMid = std::sqrt(rotAtMid.x * rotAtMid.x + rotAtMid.y * rotAtMid.y + rotAtMid.z * rotAtMid.z +
                                    rotAtMid.w * rotAtMid.w);
    EXPECT_NEAR(normZero, 1.0f, kEps);
    EXPECT_NEAR(normMid, 1.0f, kEps);

    Spark::Animation::AnimationClip clip;
    clip.name = "w9_zero_quat";
    clip.duration = 1.0f;
    clip.loop = false;
    clip.channels.push_back(ch);

    std::vector<DirectX::XMFLOAT4X4> locals;
    Spark::Animation::AnimationEvaluator::SampleClip(clip, skel, 0.5f, locals);
    ASSERT_EQ(locals.size(), size_t{1});
    EXPECT_TRUE(IsUnitRotationMatrix(locals[0]));
    EXPECT_NEAR(locals[0].m[3][0], 2.0f, kEps);
}

TEST(Wave9PhysicsAnimation_SampleClipInterpolatesUnsortedOutOfOrderKeyframesSafely)
{
    Spark::Animation::BoneAnimation ch;
    ch.boneName = "bone_0";
    ch.boneIndex = 0;
    // Deliberately unsorted keyframe timestamps: 1.0 -> 0.0 -> 0.5
    ch.positionKeys = {{1.0f, {10.0f, 0.0f, 0.0f}}, {0.0f, {0.0f, 0.0f, 0.0f}}, {0.5f, {5.0f, 0.0f, 0.0f}}};

    const DirectX::XMFLOAT3 pQuarter = ch.InterpolatePosition(0.25f);
    const DirectX::XMFLOAT3 pThreeQuarter = ch.InterpolatePosition(0.75f);
    const DirectX::XMFLOAT3 pBefore = ch.InterpolatePosition(-1.0f);
    const DirectX::XMFLOAT3 pAfter = ch.InterpolatePosition(3.0f);

    EXPECT_TRUE(IsFiniteVec3(pQuarter));
    EXPECT_NEAR(pQuarter.x, 2.5f, kEps);
    EXPECT_NEAR(pThreeQuarter.x, 7.5f, kEps);
    EXPECT_NEAR(pBefore.x, 0.0f, kEps);
    EXPECT_NEAR(pAfter.x, 10.0f, kEps);
}

// ============================================================================
// 16-19. StateMachine Crossfade, BlendSpace & Weighted/Layered Blending Guards
// ============================================================================

TEST(Wave9PhysicsAnimation_StateMachineZeroAndNegativeTransitionDurationCompletesCleanly)
{
    const float nanVal = QuietNaN();

    // Case 1: duration = 0.0f instant transition
    {
        Spark::Animation::AnimationStateMachine sm;
        sm.AddState({"Idle", "idle_clip", 1.0f, true});
        sm.AddState({"Run", "run_clip", 1.0f, true});
        sm.SetDefaultState("Idle");

        bool goRun = true;
        Spark::Animation::AnimationTransition t;
        t.fromState = "Idle";
        t.toState = "Run";
        t.duration = 0.0f;
        t.condition = [&goRun]() { return goRun; };
        sm.AddTransition(t);

        sm.Update(kFixedDt);
        EXPECT_EQ(sm.GetCurrentStateName(), std::string("Run"));
        EXPECT_FALSE(sm.IsTransitioning());
        EXPECT_TRUE(std::isfinite(sm.GetBlendFactor()));
        EXPECT_GE(sm.GetBlendFactor(), 0.0f);
        EXPECT_LE(sm.GetBlendFactor(), 1.0f);
    }

    // Case 2: negative duration and NaN duration transitions
    {
        Spark::Animation::AnimationStateMachine sm;
        sm.AddState({"A", "clip_a", 1.0f, true});
        sm.AddState({"B", "clip_b", 1.0f, true});
        sm.AddState({"C", "clip_c", 1.0f, true});
        sm.SetDefaultState("A");

        Spark::Animation::AnimationTransition tNeg;
        tNeg.fromState = "A";
        tNeg.toState = "B";
        tNeg.duration = -0.35f;
        tNeg.condition = []() { return true; };
        sm.AddTransition(tNeg);

        Spark::Animation::AnimationTransition tNan;
        tNan.fromState = "B";
        tNan.toState = "C";
        tNan.duration = nanVal;
        tNan.condition = []() { return true; };
        sm.AddTransition(tNan);

        sm.Update(0.05f);
        EXPECT_EQ(sm.GetCurrentStateName(), std::string("B"));
        EXPECT_FALSE(sm.IsTransitioning());
        EXPECT_TRUE(std::isfinite(sm.GetBlendFactor()));

        sm.Update(0.05f);
        EXPECT_EQ(sm.GetCurrentStateName(), std::string("C"));
        EXPECT_FALSE(sm.IsTransitioning());
        EXPECT_GE(sm.GetBlendFactor(), 0.0f);
        EXPECT_LE(sm.GetBlendFactor(), 1.0f);
    }
}

TEST(Wave9PhysicsAnimation_StateMachineRejectsNaNNegativeDeltaTimeAndNonFiniteSpeed)
{
    const float nanVal = QuietNaN();
    const float infVal = PosInf();

    Spark::Animation::AnimationStateMachine sm;
    sm.AddState({"Idle", "idle_clip", nanVal, true});
    sm.AddState({"Walk", "walk_clip", 1.0f, true});
    sm.SetDefaultState("Idle");

    Spark::Animation::AnimationTransition trans;
    trans.fromState = "Idle";
    trans.toState = "Walk";
    trans.duration = 0.2f;
    trans.condition = []() { return true; };
    sm.AddTransition(trans);

    // Non-finite and negative deltaTime calls must leave clocks and blendFactor finite.
    sm.Update(nanVal);
    sm.Update(-0.5f);
    sm.Update(infVal);
    EXPECT_TRUE(std::isfinite(sm.GetCurrentPlaybackTime()));
    EXPECT_TRUE(std::isfinite(sm.GetBlendFactor()));

    // Start valid 0.2s crossfade, inject NaN/negative ticks mid-crossfade, then finish cleanly.
    sm.Update(0.05f);
    EXPECT_TRUE(sm.IsTransitioning());

    sm.Update(0.05f);
    EXPECT_NEAR(sm.GetBlendFactor(), 0.25f, 0.01f);

    sm.Update(nanVal);
    sm.Update(-1.0f);
    EXPECT_TRUE(sm.IsTransitioning());
    EXPECT_NEAR(sm.GetBlendFactor(), 0.25f, 0.01f);

    sm.Update(0.20f);
    EXPECT_FALSE(sm.IsTransitioning());
    EXPECT_EQ(sm.GetCurrentStateName(), std::string("Walk"));
    EXPECT_TRUE(std::isfinite(sm.GetCurrentPlaybackTime()));
}

TEST(Wave9PhysicsAnimation_BlendSpaceHandlesNaNCoordinatesAndNormalizesWeights)
{
    const float nanVal = QuietNaN();
    const float infVal = PosInf();

    Spark::Animation::BlendSpace2D bs("Wave9Locomotion");
    bs.AddSample({nanVal, 0.0f}, "RejectedNaN", 1.0f);
    bs.AddSample({0.0f, infVal}, "RejectedInf", 1.0f);
    EXPECT_EQ(bs.GetSampleCount(), size_t{0});

    bs.AddSample({0.0f, 0.0f}, "Idle", nanVal);
    bs.AddSample({2.0f, 0.0f}, "Run", 1.25f);
    bs.AddSample({1.0f, 2.0f}, "Strafe", 1.0f);
    EXPECT_EQ(bs.GetSampleCount(), size_t{3});

    for (const auto& coords :
         std::vector<DirectX::XMFLOAT2>{{nanVal, 0.0f}, {0.5f, nanVal}, {infVal, -infVal}, {0.8f, 0.4f}})
    {
        const Spark::Animation::BlendSpaceResult eval = bs.Evaluate(coords.x, coords.y);
        ASSERT_FALSE(eval.animations.empty());
        float sum = 0.0f;
        for (const auto& anim : eval.animations)
        {
            EXPECT_TRUE(std::isfinite(anim.weight));
            EXPECT_TRUE(std::isfinite(anim.playbackSpeed));
            EXPECT_GT(anim.weight, 0.0f);
            EXPECT_LE(anim.weight, 1.0f);
            sum += anim.weight;
        }
        EXPECT_NEAR(sum, 1.0f, 1.0e-3f);
    }

    // NormalizeWeights clamps negative/NaN weights to 0 and normalizes positive weights.
    std::vector<Spark::Animation::WeightedAnimation> weights = {
        {"A", -2.0f, 1.0f}, {"B", nanVal, nanVal}, {"C", 2.0f, 1.0f}, {"D", 6.0f, 1.5f}};
    const float rawPositiveSum = Spark::Animation::BlendSpace2D::NormalizeWeights(weights);
    EXPECT_NEAR(rawPositiveSum, 8.0f, kEps);
    ASSERT_EQ(weights.size(), size_t{2});
    EXPECT_NEAR(weights[0].weight, 0.25f, kEps);
    EXPECT_NEAR(weights[1].weight, 0.75f, kEps);

    std::vector<Spark::Animation::WeightedAnimation> allNonPositive = {{"A", 0.0f, 1.0f}, {"B", -1.0f, 1.0f}};
    EXPECT_NEAR(Spark::Animation::BlendSpace2D::NormalizeWeights(allNonPositive), 0.0f, kEps);
    EXPECT_TRUE(allNonPositive.empty());
}

TEST(Wave9PhysicsAnimation_WeightedAndLayeredTransformBlendingPreservesBaseOnZeroOrNegativeWeights)
{
    ScopedAnimCacheCleanup guard;
    const float nanVal = QuietNaN();

    const std::vector<DirectX::XMFLOAT4X4> basePose = {MakeTranslationMatrix(3.0f, 4.0f, 5.0f)};
    const std::vector<DirectX::XMFLOAT4X4> poseA = {MakeTranslationMatrix(10.0f, 0.0f, 0.0f)};
    const std::vector<DirectX::XMFLOAT4X4> poseB = {MakeTranslationMatrix(20.0f, 0.0f, 0.0f)};

    std::vector<DirectX::XMFLOAT4X4> blended;

    // All-zero, negative, and NaN weights must preserve basePose intact.
    Spark::Animation::BlendSpace2D::BlendPoses(basePose, {poseA, poseB}, {0.0f, 0.0f}, blended);
    ASSERT_EQ(blended.size(), size_t{1});
    EXPECT_NEAR(blended[0].m[3][0], 3.0f, kEps);
    EXPECT_NEAR(blended[0].m[3][1], 4.0f, kEps);

    Spark::Animation::BlendSpace2D::BlendPoses(basePose, {poseA, poseB}, {-3.0f, nanVal}, blended);
    EXPECT_NEAR(blended[0].m[3][0], 3.0f, kEps);
    EXPECT_NEAR(blended[0].m[3][1], 4.0f, kEps);

    // Mixed negative + unnormalized positive weights clamp negative to 0 and normalize {2, 6} -> {0.25, 0.75}.
    Spark::Animation::BlendSpace2D::BlendPoses(basePose, {poseA, poseB}, {2.0f, 6.0f}, blended);
    EXPECT_NEAR(blended[0].m[3][0], 17.5f, kEps);

    // BlendTransforms with NaN / negative / >1 blendFactor clamps safely.
    Spark::Animation::AnimationEvaluator::BlendTransforms(basePose, poseA, nanVal, blended);
    EXPECT_NEAR(blended[0].m[3][0], 3.0f, kEps);
    Spark::Animation::AnimationEvaluator::BlendTransforms(basePose, poseA, -2.0f, blended);
    EXPECT_NEAR(blended[0].m[3][0], 3.0f, kEps);
    Spark::Animation::AnimationEvaluator::BlendTransforms(basePose, poseA, 4.0f, blended);
    EXPECT_NEAR(blended[0].m[3][0], 10.0f, kEps);

    // Multi-layer AnimationInstance with negative / NaN / zero weights preserves bind pose.
    const Spark::Animation::Skeleton skel = MakeLinearChainSkeleton(2, 2.0f);
    auto layerClip = std::make_shared<Spark::Animation::AnimationClip>();
    layerClip->name = "w9_layer_clip";
    layerClip->duration = 1.0f;
    Spark::Animation::BoneAnimation ch;
    ch.boneName = "bone_1";
    ch.boneIndex = 1;
    ch.positionKeys = {{0.0f, {99.0f, 0.0f, 0.0f}}, {1.0f, {99.0f, 0.0f, 0.0f}}};
    layerClip->channels.push_back(ch);
    Spark::Animation::AnimationManager::GetInstance().RegisterClip("w9_layer_clip", layerClip);

    Spark::Animation::AnimationInstance inst;
    inst.skeleton = &skel;
    Spark::Animation::AnimationLayer negLayer;
    negLayer.clipName = "w9_layer_clip";
    negLayer.weight = -0.5f;
    negLayer.blendMode = Spark::Animation::BlendMode::Layered;
    Spark::Animation::AnimationLayer nanLayer = negLayer;
    nanLayer.weight = nanVal;
    inst.layers = {negLayer, nanLayer};

    inst.Update(kFixedDt);
    ASSERT_EQ(inst.blendResult.localTransforms.size(), size_t{2});
    EXPECT_NEAR(inst.blendResult.localTransforms[1].m[3][0], 2.0f, kEps);
}

// ============================================================================
// 20-21. Two-Bone, FABRIK & LookAt IK Degenerate Geometry Guards
// ============================================================================

TEST(Wave9PhysicsAnimation_TwoBoneIKGuardsCollapsedBonesCollinearPoleInvalidIndicesAndNaNTarget)
{
    const float nanVal = QuietNaN();

    // 1. Zero-length collapsed bone segments -> safe no-op, finite unit-rotation transforms.
    {
        const Spark::Animation::Skeleton collapsedSkel = MakeLinearChainSkeleton(3, 0.0f);
        std::vector<DirectX::XMFLOAT4X4> locals = ExtractBindLocals(collapsedSkel);
        Spark::Animation::IKChain chain;
        chain.type = Spark::Animation::IKType::TwoBone;
        chain.boneIndices = {0, 1, 2};
        chain.targetPosition = {1.0f, 1.0f, 0.0f};
        chain.poleVector = {0.0f, 1.0f, 0.0f};
        Spark::Animation::AnimationEvaluator::SolveTwoBoneIK(locals, collapsedSkel, chain);
        for (const auto& mat : locals)
        {
            EXPECT_TRUE(IsUnitRotationMatrix(mat));
        }
    }

    // 2. Duplicate / cyclic bone indices, out-of-range indices, and NaN target/pole -> untouched pose.
    {
        const Spark::Animation::Skeleton skel = MakeLinearChainSkeleton(3, 1.0f);
        const std::vector<DirectX::XMFLOAT4X4> initial = ExtractBindLocals(skel);

        std::vector<DirectX::XMFLOAT4X4> locals = initial;
        Spark::Animation::IKChain dupChain;
        dupChain.boneIndices = {0, 1, 0};
        dupChain.targetPosition = {1.0f, 1.0f, 0.0f};
        Spark::Animation::AnimationEvaluator::SolveTwoBoneIK(locals, skel, dupChain);
        EXPECT_EQ(std::memcmp(locals.data(), initial.data(), locals.size() * sizeof(DirectX::XMFLOAT4X4)), 0);

        Spark::Animation::IKChain nanTargetChain;
        nanTargetChain.boneIndices = {0, 1, 2};
        nanTargetChain.targetPosition = {nanVal, 1.0f, 0.0f};
        Spark::Animation::AnimationEvaluator::SolveTwoBoneIK(locals, skel, nanTargetChain);
        EXPECT_EQ(std::memcmp(locals.data(), initial.data(), locals.size() * sizeof(DirectX::XMFLOAT4X4)), 0);

        Spark::Animation::IKChain nanPoleChain;
        nanPoleChain.boneIndices = {0, 1, 2};
        nanPoleChain.targetPosition = {1.0f, 1.0f, 0.0f};
        nanPoleChain.poleVector = {0.0f, nanVal, 0.0f};
        Spark::Animation::AnimationEvaluator::SolveTwoBoneIK(locals, skel, nanPoleChain);
        EXPECT_EQ(std::memcmp(locals.data(), initial.data(), locals.size() * sizeof(DirectX::XMFLOAT4X4)), 0);
    }

    // 3. Collinear target & pole vector along +Y + unreachable far target -> fallback bend axis, zero NaNs.
    {
        const Spark::Animation::Skeleton skel = MakeLinearChainSkeleton(3, 1.0f);
        std::vector<DirectX::XMFLOAT4X4> locals = ExtractBindLocals(skel);
        Spark::Animation::IKChain collinearChain;
        collinearChain.boneIndices = {0, 1, 2};
        collinearChain.targetPosition = {0.0f, 1.4f, 0.0f};
        collinearChain.poleVector = {0.0f, 5.0f, 0.0f}; // Collinear with root->target along +Y
        Spark::Animation::AnimationEvaluator::SolveTwoBoneIK(locals, skel, collinearChain);
        for (const auto& mat : locals)
        {
            EXPECT_TRUE(IsUnitRotationMatrix(mat));
        }

        collinearChain.targetPosition = {0.0f, 50.0f, 0.0f}; // Unreachable along +Y
        Spark::Animation::AnimationEvaluator::SolveTwoBoneIK(locals, skel, collinearChain);
        for (const auto& mat : locals)
        {
            EXPECT_TRUE(IsUnitRotationMatrix(mat));
        }
    }
}

TEST(Wave9PhysicsAnimation_FABRIKAndLookAtIKGuardCollapsedSegmentsInvalidChainsNaNAndBoundIterations)
{
    const float nanVal = QuietNaN();

    // 1. Partially collapsed 4-joint chain (bone 1 collapsed onto bone 0, bones 2 & 3 length 1) + huge maxIterations.
    Spark::Animation::Skeleton skel = MakeLinearChainSkeleton(4, 1.0f);
    skel.bones[1].localBindPose = MakeIdentityMatrix(); // Zero-length segment 0->1
    std::vector<DirectX::XMFLOAT4X4> locals = ExtractBindLocals(skel);

    Spark::Animation::IKChain fabrik;
    fabrik.type = Spark::Animation::IKType::FABRIK;
    fabrik.boneIndices = {0, 1, 2, 3};
    fabrik.targetPosition = {1.0f, 1.0f, 0.0f};
    fabrik.maxIterations = 1000000; // Bounded deterministically to <= 64
    fabrik.tolerance = -1.0f;       // Sanitized safely
    Spark::Animation::AnimationEvaluator::SolveFABRIK(locals, skel, fabrik);
    for (const auto& mat : locals)
    {
        EXPECT_TRUE(IsUnitRotationMatrix(mat));
    }

    // 2. Duplicate joint indices, out-of-range indices, and NaN targets leave pose untouched.
    const std::vector<DirectX::XMFLOAT4X4> snapshot = locals;

    Spark::Animation::IKChain dupFabrik = fabrik;
    dupFabrik.boneIndices = {0, 1, 1, 3};
    Spark::Animation::AnimationEvaluator::SolveFABRIK(locals, skel, dupFabrik);
    EXPECT_EQ(std::memcmp(locals.data(), snapshot.data(), locals.size() * sizeof(DirectX::XMFLOAT4X4)), 0);

    Spark::Animation::IKChain nanFabrik = fabrik;
    nanFabrik.targetPosition = {0.0f, nanVal, 1.0f};
    Spark::Animation::AnimationEvaluator::SolveFABRIK(locals, skel, nanFabrik);
    EXPECT_EQ(std::memcmp(locals.data(), snapshot.data(), locals.size() * sizeof(DirectX::XMFLOAT4X4)), 0);

    Spark::Animation::IKChain nanLookAt;
    nanLookAt.type = Spark::Animation::IKType::LookAt;
    nanLookAt.boneIndices = {0};
    nanLookAt.targetPosition = {nanVal, 0.0f, 1.0f};
    Spark::Animation::AnimationEvaluator::SolveLookAtIK(locals, skel, nanLookAt);
    EXPECT_EQ(std::memcmp(locals.data(), snapshot.data(), locals.size() * sizeof(DirectX::XMFLOAT4X4)), 0);

    // 3. Cyclic skeleton parent chain rejected safely.
    Spark::Animation::Skeleton cyclicSkel = skel;
    cyclicSkel.bones[0].parentIndex = 2;
    Spark::Animation::AnimationEvaluator::SolveFABRIK(locals, cyclicSkel, fabrik);
    for (const auto& mat : locals)
    {
        EXPECT_TRUE(IsUnitRotationMatrix(mat));
    }

    // 4. PoseModifier NaN weight / zero-norm rotation / nullptr RemoveModifier safety.
    Spark::Animation::PoseContext pose;
    pose.boneTransforms.resize(3);
    pose.boneTransforms[0].rotation = {0.0f, 0.0f, 0.0f, 0.0f};
    Spark::Animation::LookAtModifier lookMod;
    lookMod.SetBoneIndex(0);
    lookMod.SetWeight(nanVal);
    lookMod.SetTargetPosition({5.0f, 0.0f, 0.0f});
    lookMod.Apply(pose);
    EXPECT_TRUE(IsFiniteVec4(pose.boneTransforms[0].rotation));

    Spark::Animation::PoseModifierStack modStack;
    EXPECT_FALSE(modStack.RemoveModifier(nullptr));
}

// ============================================================================
// Root motion, hierarchy resolution and multi-tick skeletal pose evaluation
// ============================================================================

TEST(Wave9PhysicsAnimation_TinyLoopDurationsPreserveFiniteRootMotion)
{
    ScopedAnimCacheCleanup guard;
    const auto skeleton = MakeLinearChainSkeleton(1);
    const auto check = [&](float duration, float dt, float stride, float expectedDistance)
    {
        auto clip = std::make_shared<Spark::Animation::AnimationClip>();
        clip->name = "w9_tiny_loop";
        clip->duration = duration;
        clip->loop = true;
        Spark::Animation::BoneAnimation root;
        root.boneIndex = 0;
        root.boneName = "bone_0";
        root.positionKeys = {{0.0f, {0.0f, 0.0f, 0.0f}}, {duration, {stride, 0.0f, 0.0f}}};
        root.rotationKeys = {{0.0f, {0.0f, 0.0f, 0.0f, 1.0f}}, {duration, {0.0f, 1.0f, 0.0f, 0.0f}}};
        clip->channels.push_back(root);
        Spark::Animation::AnimationManager::GetInstance().RegisterClip(clip->name, clip);
        Spark::Animation::AnimationInstance instance;
        instance.skeleton = &skeleton;
        instance.enableRootMotion = true;
        instance.stateMachine.AddState({"Run", clip->name, 1.0f, true});
        instance.stateMachine.SetDefaultState("Run");
        instance.Update(dt);

        EXPECT_TRUE(IsFiniteVec3(instance.rootMotionDelta));
        EXPECT_NEAR(instance.rootMotionDelta.x, expectedDistance, expectedDistance * 1.0e-5f);
        const auto& q = instance.rootMotionRotationDelta;
        EXPECT_TRUE(IsFiniteVec4(q));
        EXPECT_NEAR(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w, 1.0f, kEps);
        return q;
    };
    const auto even = check(1.0e-7f, 0.05f, 1.0f, 5.0e5f);
    EXPECT_NEAR(std::abs(even.w), 1.0f, kEps);
    check(1.0e-12f, 1.0f, 1.0f, 1.0e12f);
    // Above the rotation power limit and the float translation range, retain just the tail and head.
    const auto fallback = check(1.0e-30f, 1.0f, 1.0e10f, 1.0e10f);
    EXPECT_NEAR(std::abs(fallback.y), 1.0f, kEps);
}

TEST(Wave9PhysicsAnimation_SkinningResolvesLaterParentsAndBreaksCycles)
{
    auto skeleton = MakeLinearChainSkeleton(2);
    skeleton.bones[0].parentIndex = 1;
    skeleton.bones[1].parentIndex = -1;
    const std::vector<DirectX::XMFLOAT4X4> locals{MakeTranslationMatrix(3.0f, 0.0f, 0.0f),
                                                  MakeTranslationMatrix(0.0f, 5.0f, 0.0f)};
    std::vector<DirectX::XMFLOAT4X4> result;
    Spark::Animation::AnimationEvaluator::ComputeSkinningMatrices(skeleton, locals, result);
    ASSERT_EQ(result.size(), size_t{2});
    EXPECT_NEAR(result[0].m[3][0], 3.0f, kEps);
    EXPECT_NEAR(result[0].m[3][1], 5.0f, kEps);
    EXPECT_NEAR(result[1].m[3][0], 0.0f, kEps);

    skeleton.bones[1].parentIndex = 0;
    Spark::Animation::AnimationEvaluator::ComputeSkinningMatrices(skeleton, locals, result);
    ASSERT_EQ(result.size(), size_t{2});
    EXPECT_TRUE(IsFiniteMat4(result[0]));
    EXPECT_TRUE(IsFiniteMat4(result[1]));
    EXPECT_NEAR(result[1].m[3][0], 0.0f, kEps);
    EXPECT_NEAR(result[1].m[3][1], 5.0f, kEps);
    EXPECT_NEAR(result[0].m[3][1], 5.0f, kEps);
}

TEST(Wave9PhysicsAnimation_MultiTickPoseEvaluationReusesScratchBuffersDeterministically)
{
    ScopedAnimCacheCleanup guard;
    auto& mgr = Spark::Animation::AnimationManager::GetInstance();

    const Spark::Animation::Skeleton skel = MakeLinearChainSkeleton(4, 1.0f);

    auto baseClip = std::make_shared<Spark::Animation::AnimationClip>();
    baseClip->name = "w9_reuse_base";
    baseClip->duration = 1.0f;
    baseClip->loop = true;
    Spark::Animation::BoneAnimation baseCh;
    baseCh.boneName = "bone_0";
    baseCh.boneIndex = 0;
    baseCh.positionKeys = {{0.0f, {0.0f, 0.0f, 0.0f}}, {1.0f, {2.0f, 0.0f, 0.0f}}};
    baseClip->channels.push_back(baseCh);
    mgr.RegisterClip("w9_reuse_base", baseClip);

    auto targetClip = std::make_shared<Spark::Animation::AnimationClip>();
    targetClip->name = "w9_reuse_target";
    targetClip->duration = 1.0f;
    targetClip->loop = true;
    Spark::Animation::BoneAnimation targetCh;
    targetCh.boneName = "bone_1";
    targetCh.boneIndex = 1;
    targetCh.positionKeys = {{0.0f, {1.0f, 0.5f, 0.0f}}, {1.0f, {1.0f, 1.5f, 0.0f}}};
    targetClip->channels.push_back(targetCh);
    mgr.RegisterClip("w9_reuse_target", targetClip);

    auto upperClip = std::make_shared<Spark::Animation::AnimationClip>();
    upperClip->name = "w9_reuse_upper";
    upperClip->duration = 1.0f;
    upperClip->loop = true;
    Spark::Animation::BoneAnimation upperCh;
    upperCh.boneName = "bone_2";
    upperCh.boneIndex = 2;
    upperCh.positionKeys = {{0.0f, {1.0f, 0.25f, 0.0f}}, {1.0f, {1.0f, 0.25f, 0.0f}}};
    upperClip->channels.push_back(upperCh);
    mgr.RegisterClip("w9_reuse_upper", upperClip);

    auto configureInstance = [&skel](Spark::Animation::AnimationInstance& inst)
    {
        inst.skeleton = &skel;
        inst.stateMachine.AddState({"Base", "w9_reuse_base", 1.0f, true});
        inst.stateMachine.AddState({"Target", "w9_reuse_target", 1.0f, true});
        inst.stateMachine.SetDefaultState("Base");

        Spark::Animation::AnimationTransition trans;
        trans.fromState = "Base";
        trans.toState = "Target";
        trans.duration = 2.0f; // Stays in crossfade throughout the 64 ticks (64 * 1/60 ~= 1.066s)
        trans.condition = []() { return true; };
        inst.stateMachine.AddTransition(trans);

        Spark::Animation::AnimationLayer layer;
        layer.clipName = "w9_reuse_upper";
        layer.weight = 0.5f;
        layer.blendMode = Spark::Animation::BlendMode::Layered;
        layer.boneMask = {2};
        inst.layers = {layer};

        Spark::Animation::IKChain ik;
        ik.type = Spark::Animation::IKType::TwoBone;
        ik.boneIndices = {1, 2, 3};
        ik.targetPosition = {2.2f, 0.8f, 0.0f};
        ik.poleVector = {0.0f, 1.0f, 0.0f};
        ik.weight = 0.6f;
        inst.ikChains = {ik};
    };

    Spark::Animation::AnimationInstance instA;
    Spark::Animation::AnimationInstance instB;
    configureInstance(instA);
    configureInstance(instB);

    // Warmup tick 0 + tick 1 (tick 0 fires transition, tick 1 allocates crossfade target scratch).
    instA.Update(kFixedDt);
    instB.Update(kFixedDt);
    instA.Update(kFixedDt);
    instB.Update(kFixedDt);

    const size_t capLocal = instA.blendResult.localTransforms.capacity();
    const size_t capFinal = instA.blendResult.finalTransforms.capacity();
    const size_t capTargetScratch = instA.scratchTargetTransforms.capacity();
    const size_t capBaseScratch = instA.scratchBaseTransforms.capacity();
    const size_t capLayerScratch = instA.scratchLayerTransforms.capacity();
    const size_t capPreIKScratch = instA.scratchPreIKTransforms.capacity();
    const DirectX::XMFLOAT4X4* ptrFinal = instA.blendResult.finalTransforms.data();

    EXPECT_GE(capLocal, size_t{4});
    EXPECT_GE(capFinal, size_t{4});
    EXPECT_GE(capTargetScratch, size_t{4});
    EXPECT_GE(capBaseScratch, size_t{4});
    EXPECT_GE(capLayerScratch, size_t{4});
    EXPECT_GE(capPreIKScratch, size_t{4});

    // Run 64 deterministic ticks: capacities and data pointers must remain invariant and bit-identical across runs.
    for (int tick = 0; tick < 64; ++tick)
    {
        instA.Update(kFixedDt);
        instB.Update(kFixedDt);

        EXPECT_EQ(instA.blendResult.localTransforms.capacity(), capLocal);
        EXPECT_EQ(instA.blendResult.finalTransforms.capacity(), capFinal);
        EXPECT_EQ(instA.scratchTargetTransforms.capacity(), capTargetScratch);
        EXPECT_EQ(instA.scratchBaseTransforms.capacity(), capBaseScratch);
        EXPECT_EQ(instA.scratchLayerTransforms.capacity(), capLayerScratch);
        EXPECT_EQ(instA.scratchPreIKTransforms.capacity(), capPreIKScratch);
        EXPECT_TRUE(instA.blendResult.finalTransforms.data() == ptrFinal);

        ASSERT_EQ(instA.blendResult.finalTransforms.size(), size_t{4});
        ASSERT_EQ(instB.blendResult.finalTransforms.size(), size_t{4});
        for (size_t b = 0; b < 4; ++b)
        {
            EXPECT_TRUE(IsFiniteMat4(instA.blendResult.finalTransforms[b]));
        }
        EXPECT_EQ(std::memcmp(instA.blendResult.finalTransforms.data(), instB.blendResult.finalTransforms.data(),
                              4 * sizeof(DirectX::XMFLOAT4X4)),
                  0);
    }
}
