/**
 * @file TestWave4PhysicsEcsTransforms.cpp
 * @brief Wave 4 regressions for Physics/ECS Euler degrees-vs-radians transform sync,
 *        MeshRenderer::worldMatrixDirty propagation, PhysicsBody::SetTransform consistency,
 *        and fixed-step PhysicsSystem::Update hardening (S4-HIGH-12).
 */

#include "TestFramework.h"
#include "Core/EngineContext.h"
#include "Engine/ECS/Components.h"
#include "Engine/ECS/Systems/ECSystems.h"
#include "Engine/ECS/Systems/FixedTimestepPhysics.h"
#include "Physics/PhysicsBody.h"
#include "Physics/PhysicsSystem.h"

#include <cmath>
#include <limits>
#include <memory>

#ifdef SPARK_TEST_HAS_PHYSICS
#include <Jolt/Jolt.h>
#include <Jolt/Physics/Body/BodyInterface.h>
#include <Jolt/Physics/PhysicsSystem.h>
#endif

namespace
{
    constexpr float kFixedDt = 1.0f / 60.0f;
    constexpr float kPi = 3.14159265358979323846f;

    DirectX::XMFLOAT3 TransformForwardVector(const DirectX::XMMATRIX& matrix)
    {
        const DirectX::XMVECTOR localForward = DirectX::XMVectorSet(0.0f, 0.0f, 1.0f, 0.0f);
        const DirectX::XMVECTOR worldForward = DirectX::XMVector3TransformNormal(localForward, matrix);
        DirectX::XMFLOAT3 out{};
        DirectX::XMStoreFloat3(&out, worldForward);
        return out;
    }

#ifdef SPARK_TEST_HAS_PHYSICS
    struct Wave4PhysicsRig
    {
        std::unique_ptr<PhysicsSystem> physics = std::make_unique<PhysicsSystem>();
        std::unique_ptr<Spark::ECS::PhysicsUpdateSystem> ecsPhysics;
        EngineContext* context = nullptr;
        PhysicsSystem* previousPhysics = nullptr;
        bool ready = false;

        Wave4PhysicsRig()
        {
            if (!EngineContext::Get())
            {
                EngineContext::SetOwned(std::make_unique<EngineContext>());
            }
            context = EngineContext::Get();
            if (!context || FAILED(physics->Initialize()))
            {
                return;
            }
            previousPhysics = context->GetPhysics();
            context->SetPhysics(physics.get());
            physics->SetDeterministicSimulation(true);
            ecsPhysics = std::make_unique<Spark::ECS::PhysicsUpdateSystem>(
                Spark::NonNull<PhysicsSystem*>(physics.get()), kFixedDt);
            ready = true;
        }

        ~Wave4PhysicsRig()
        {
            ecsPhysics.reset();
            physics->Shutdown();
            if (context)
            {
                context->SetPhysics(previousPhysics);
            }
        }

        Wave4PhysicsRig(const Wave4PhysicsRig&) = delete;
        Wave4PhysicsRig& operator=(const Wave4PhysicsRig&) = delete;

        void StepEcsAndPhysics(World& world, float dt)
        {
            ecsPhysics->SyncBeforeStep(world);
            physics->Update(dt);
            ecsPhysics->SyncAfterStep(world);
        }
    };
#endif
} // namespace

TEST(Wave4PhysicsEcs_Transform90DegreesYawForwardPointsPlusX)
{
    Transform tf;
    tf.position = {2.0f, 3.0f, 4.0f};
    tf.rotation = {0.0f, 90.0f, 0.0f};

    const DirectX::XMFLOAT3 fwd = TransformForwardVector(tf.GetWorldMatrix());
    EXPECT_NEAR(fwd.x, 1.0f, 1.0e-4f);
    EXPECT_NEAR(fwd.y, 0.0f, 1.0e-4f);
    EXPECT_NEAR(fwd.z, 0.0f, 1.0e-4f);
}

TEST(Wave4PhysicsEcs_StubSafeUpdateRejectsInvalidDeltaAndTimestep)
{
    auto physics = std::make_unique<PhysicsSystem>();
    (void)physics->Initialize();

    const float nanVal = std::numeric_limits<float>::quiet_NaN();
    const float infVal = std::numeric_limits<float>::infinity();

    physics->Update(nanVal);
    physics->Update(infVal);
    physics->Update(-infVal);
    physics->Update(-1.0f);
    physics->Update(0.0f);

    physics->SetTimeStep(0.0f);
    physics->Update(kFixedDt);
    EXPECT_EQ(physics->StepFixed(2), 0u);

    physics->SetTimeStep(-kFixedDt);
    physics->Update(kFixedDt);
    EXPECT_EQ(physics->StepFixed(2), 0u);

    physics->SetTimeStep(nanVal);
    physics->Update(kFixedDt);
    EXPECT_EQ(physics->StepFixed(2), 0u);

    physics->SetTimeStep(kFixedDt);
    physics->SetMaxSubsteps(8);
    physics->Update(10.0f);
    EXPECT_TRUE(std::isfinite(physics->GetInterpolationAlpha()));
    EXPECT_GE(physics->GetInterpolationAlpha(), 0.0f);
    EXPECT_LE(physics->GetInterpolationAlpha(), 1.0f);

    physics->Shutdown();
}

#ifdef SPARK_TEST_HAS_PHYSICS

TEST(Wave4PhysicsEcs_StaticEntity90YawPreservesDegreesAndForwardPlusX)
{
    Wave4PhysicsRig rig;
    ASSERT_TRUE(rig.ready);
    rig.physics->SetGravity({0.0f, 0.0f, 0.0f});

    World world;
    const EntityID entity = world.CreateEntity("Static90Yaw");
    auto& tf = world.AddComponent<Transform>(entity);
    tf.position = {1.0f, 2.0f, 3.0f};
    tf.rotation = {0.0f, 90.0f, 0.0f};

    RigidBodyComponent rb;
    rb.type = RigidBodyComponent::Type::Static;
    world.AddComponent<RigidBodyComponent>(entity, rb);

    rig.StepEcsAndPhysics(world, kFixedDt);

    const auto* syncedRb = world.GetComponent<RigidBodyComponent>(entity);
    ASSERT_TRUE(syncedRb != nullptr);
    auto* physBody = syncedRb->physicsBodyHandle.As<PhysicsBody>();
    ASSERT_TRUE(physBody != nullptr);

    // Transform remains ~90 degrees; underlying PhysicsBody stores pi/2 radians (NOT 90 radians).
    EXPECT_NEAR(tf.rotation.y, 90.0f, 0.05f);
    EXPECT_NEAR(physBody->GetRotation().y, kPi * 0.5f, 1.0e-3f);

    const JPH::Quat joltQuat =
        rig.physics->GetJoltSystem()->GetBodyInterface().GetRotation(JPH::BodyID(physBody->GetJoltBodyID()));
    const float sin45 = std::sin(DirectX::XMConvertToRadians(45.0f));
    const float cos45 = std::cos(DirectX::XMConvertToRadians(45.0f));
    EXPECT_NEAR(std::abs(joltQuat.GetY()), sin45, 1.0e-3f);
    EXPECT_NEAR(std::abs(joltQuat.GetW()), cos45, 1.0e-3f);

    const DirectX::XMFLOAT3 fwd = TransformForwardVector(tf.GetWorldMatrix());
    EXPECT_NEAR(fwd.x, 1.0f, 1.0e-3f);
    EXPECT_NEAR(fwd.y, 0.0f, 1.0e-3f);
    EXPECT_NEAR(fwd.z, 0.0f, 1.0e-3f);
}

TEST(Wave4PhysicsEcs_KinematicEntity90YawPreservesDegreesAndForwardPlusX)
{
    Wave4PhysicsRig rig;
    ASSERT_TRUE(rig.ready);
    rig.physics->SetGravity({0.0f, 0.0f, 0.0f});

    World world;
    const EntityID entity = world.CreateEntity("Kinematic90Yaw");
    auto& tf = world.AddComponent<Transform>(entity);
    tf.position = {-4.0f, 5.0f, 6.0f};
    tf.rotation = {0.0f, 90.0f, 0.0f};

    RigidBodyComponent rb;
    rb.type = RigidBodyComponent::Type::Kinematic;
    world.AddComponent<RigidBodyComponent>(entity, rb);

    rig.StepEcsAndPhysics(world, kFixedDt);
    rig.StepEcsAndPhysics(world, kFixedDt);

    auto* physBody = world.GetComponent<RigidBodyComponent>(entity)->physicsBodyHandle.As<PhysicsBody>();
    ASSERT_TRUE(physBody != nullptr);
    EXPECT_TRUE(physBody->IsKinematic());

    EXPECT_NEAR(tf.rotation.y, 90.0f, 0.05f);
    EXPECT_NEAR(physBody->GetRotation().y, kPi * 0.5f, 1.0e-3f);

    const DirectX::XMFLOAT3 fwd = TransformForwardVector(tf.GetWorldMatrix());
    EXPECT_NEAR(fwd.x, 1.0f, 1.0e-3f);
    EXPECT_NEAR(fwd.y, 0.0f, 1.0e-3f);
    EXPECT_NEAR(fwd.z, 0.0f, 1.0e-3f);
}

TEST(Wave4PhysicsEcs_DynamicEntity90YawZeroGravityPreservesDegreesAndForwardPlusX)
{
    Wave4PhysicsRig rig;
    ASSERT_TRUE(rig.ready);
    rig.physics->SetGravity({0.0f, 0.0f, 0.0f});

    World world;
    const EntityID entity = world.CreateEntity("Dynamic90Yaw");
    auto& tf = world.AddComponent<Transform>(entity);
    tf.position = {0.0f, 8.0f, 0.0f};
    tf.rotation = {0.0f, 90.0f, 0.0f};

    RigidBodyComponent rb;
    rb.type = RigidBodyComponent::Type::Dynamic;
    rb.mass = 2.0f;
    rb.gravityFactor = 0.0f;
    world.AddComponent<RigidBodyComponent>(entity, rb);

    rig.StepEcsAndPhysics(world, kFixedDt);

    auto* physBody = world.GetComponent<RigidBodyComponent>(entity)->physicsBodyHandle.As<PhysicsBody>();
    ASSERT_TRUE(physBody != nullptr);

    // Must remain ~90.0f degrees (NOT overwritten with 1.5708f radians and NOT created at 90.0f radians!).
    EXPECT_NEAR(tf.rotation.x, 0.0f, 0.05f);
    EXPECT_NEAR(tf.rotation.y, 90.0f, 0.05f);
    EXPECT_NEAR(tf.rotation.z, 0.0f, 0.05f);
    EXPECT_NEAR(physBody->GetRotation().y, kPi * 0.5f, 1.0e-3f);

    const DirectX::XMFLOAT3 fwd = TransformForwardVector(tf.GetWorldMatrix());
    EXPECT_NEAR(fwd.x, 1.0f, 1.0e-3f);
    EXPECT_NEAR(fwd.y, 0.0f, 1.0e-3f);
    EXPECT_NEAR(fwd.z, 0.0f, 1.0e-3f);
}

TEST(Wave4PhysicsEcs_Kinematic45DegPitchPropagatesTrueHalfAngleQuat)
{
    Wave4PhysicsRig rig;
    ASSERT_TRUE(rig.ready);
    rig.physics->SetGravity({0.0f, 0.0f, 0.0f});

    World world;
    const EntityID entity = world.CreateEntity("KinematicPitch45");
    auto& tf = world.AddComponent<Transform>(entity);
    RigidBodyComponent rb;
    rb.type = RigidBodyComponent::Type::Kinematic;
    world.AddComponent<RigidBodyComponent>(entity, rb);

    // First frame creates the Jolt kinematic body at 0 deg; second frame pushes the 45 deg pitch update.
    rig.StepEcsAndPhysics(world, kFixedDt);
    tf.rotation = {45.0f, 0.0f, 0.0f};
    rig.StepEcsAndPhysics(world, kFixedDt);

    auto* physBody = world.GetComponent<RigidBodyComponent>(entity)->physicsBodyHandle.As<PhysicsBody>();
    ASSERT_TRUE(physBody != nullptr);

    const JPH::Quat joltQuat =
        rig.physics->GetJoltSystem()->GetBodyInterface().GetRotation(JPH::BodyID(physBody->GetJoltBodyID()));
    const float sin22_5 = std::sin(DirectX::XMConvertToRadians(22.5f));
    const float cos22_5 = std::cos(DirectX::XMConvertToRadians(22.5f));
    const float sign = (joltQuat.GetW() >= 0.0f) ? 1.0f : -1.0f;

    EXPECT_NEAR(joltQuat.GetX() * sign, sin22_5, 1.0e-4f);
    EXPECT_NEAR(joltQuat.GetY() * sign, 0.0f, 1.0e-4f);
    EXPECT_NEAR(joltQuat.GetZ() * sign, 0.0f, 1.0e-4f);
    EXPECT_NEAR(joltQuat.GetW() * sign, cos22_5, 1.0e-4f);

    EXPECT_NEAR(DirectX::XMConvertToDegrees(physBody->GetRotation().x), 45.0f, 0.05f);
    EXPECT_NEAR(tf.rotation.x, 45.0f, 0.05f);
}

TEST(Wave4PhysicsEcs_Kinematic45DegYawAndRollPropagateTrueHalfAngleQuat)
{
    Wave4PhysicsRig rig;
    ASSERT_TRUE(rig.ready);
    rig.physics->SetGravity({0.0f, 0.0f, 0.0f});

    World world;
    const EntityID entity = world.CreateEntity("KinematicYawRoll45");
    auto& tf = world.AddComponent<Transform>(entity);
    RigidBodyComponent rb;
    rb.type = RigidBodyComponent::Type::Kinematic;
    world.AddComponent<RigidBodyComponent>(entity, rb);

    rig.StepEcsAndPhysics(world, kFixedDt);

    const float sin22_5 = std::sin(DirectX::XMConvertToRadians(22.5f));
    const float cos22_5 = std::cos(DirectX::XMConvertToRadians(22.5f));
    auto* physBody = world.GetComponent<RigidBodyComponent>(entity)->physicsBodyHandle.As<PhysicsBody>();
    ASSERT_TRUE(physBody != nullptr);
    auto& bi = rig.physics->GetJoltSystem()->GetBodyInterface();

    // 45 degrees Yaw
    tf.rotation = {0.0f, 45.0f, 0.0f};
    rig.StepEcsAndPhysics(world, kFixedDt);
    {
        const JPH::Quat q = bi.GetRotation(JPH::BodyID(physBody->GetJoltBodyID()));
        const float sign = (q.GetW() >= 0.0f) ? 1.0f : -1.0f;
        EXPECT_NEAR(q.GetX() * sign, 0.0f, 1.0e-4f);
        EXPECT_NEAR(q.GetY() * sign, sin22_5, 1.0e-4f);
        EXPECT_NEAR(q.GetZ() * sign, 0.0f, 1.0e-4f);
        EXPECT_NEAR(q.GetW() * sign, cos22_5, 1.0e-4f);
        EXPECT_NEAR(DirectX::XMConvertToDegrees(physBody->GetRotation().y), 45.0f, 0.05f);
    }

    // 45 degrees Roll
    tf.rotation = {0.0f, 0.0f, 45.0f};
    rig.StepEcsAndPhysics(world, kFixedDt);
    {
        const JPH::Quat q = bi.GetRotation(JPH::BodyID(physBody->GetJoltBodyID()));
        const float sign = (q.GetW() >= 0.0f) ? 1.0f : -1.0f;
        EXPECT_NEAR(q.GetX() * sign, 0.0f, 1.0e-4f);
        EXPECT_NEAR(q.GetY() * sign, 0.0f, 1.0e-4f);
        EXPECT_NEAR(q.GetZ() * sign, sin22_5, 1.0e-4f);
        EXPECT_NEAR(q.GetW() * sign, cos22_5, 1.0e-4f);
        EXPECT_NEAR(DirectX::XMConvertToDegrees(physBody->GetRotation().z), 45.0f, 0.05f);
    }
}

TEST(Wave4PhysicsEcs_DynamicMultiAxisEulerRoundTripsAcrossFrames)
{
    Wave4PhysicsRig rig;
    ASSERT_TRUE(rig.ready);
    rig.physics->SetGravity({0.0f, 0.0f, 0.0f});

    World world;
    const EntityID entity = world.CreateEntity("DynamicMultiAxis");
    auto& tf = world.AddComponent<Transform>(entity);
    tf.position = {3.0f, 4.0f, -2.0f};
    tf.rotation = {20.0f, -35.0f, 15.0f};

    RigidBodyComponent rb;
    rb.type = RigidBodyComponent::Type::Dynamic;
    rb.mass = 3.0f;
    rb.gravityFactor = 0.0f;
    world.AddComponent<RigidBodyComponent>(entity, rb);

    for (int i = 0; i < 12; ++i)
    {
        rig.StepEcsAndPhysics(world, kFixedDt);
    }

    EXPECT_NEAR(tf.rotation.x, 20.0f, 0.05f);
    EXPECT_NEAR(tf.rotation.y, -35.0f, 0.05f);
    EXPECT_NEAR(tf.rotation.z, 15.0f, 0.05f);
}

TEST(Wave4PhysicsEcs_DynamicFallingBodyMarksMeshRendererWorldMatrixDirty)
{
    Wave4PhysicsRig rig;
    ASSERT_TRUE(rig.ready);
    rig.physics->SetGravity({0.0f, -9.81f, 0.0f});

    World world;
    const EntityID crate = world.CreateEntity("FallingMeshCrate");
    auto& tf = world.AddComponent<Transform>(crate);
    tf.position = {0.0f, 15.0f, 0.0f};

    RigidBodyComponent rb;
    rb.type = RigidBodyComponent::Type::Dynamic;
    rb.mass = 2.0f;
    world.AddComponent<RigidBodyComponent>(crate, rb);

    auto& mesh = world.AddComponent<MeshRenderer>(crate);
    mesh.meshPath = "models/crate.mesh";

    // Create the Jolt body, then simulate RenderSystem clearing worldMatrixDirty.
    rig.ecsPhysics->SyncBeforeStep(world);
    mesh.worldMatrixDirty = false;

    rig.physics->Update(kFixedDt);
    rig.ecsPhysics->SyncAfterStep(world);

    EXPECT_LT(tf.position.y, 15.0f);
    EXPECT_TRUE(mesh.worldMatrixDirty);
}

TEST(Wave4PhysicsEcs_DynamicRotatingBodyMarksSelfAndChildMeshRendererDirty)
{
    Wave4PhysicsRig rig;
    ASSERT_TRUE(rig.ready);
    rig.physics->SetGravity({0.0f, 0.0f, 0.0f});

    World world;
    const EntityID spinner = world.CreateEntity("SpinningMesh");
    auto& tf = world.AddComponent<Transform>(spinner);
    tf.position = {0.0f, 5.0f, 0.0f};

    RigidBodyComponent rb;
    rb.type = RigidBodyComponent::Type::Dynamic;
    rb.mass = 1.0f;
    rb.angularDamping = 0.0f;
    rb.gravityFactor = 0.0f;
    world.AddComponent<RigidBodyComponent>(spinner, rb);

    auto& parentMesh = world.AddComponent<MeshRenderer>(spinner);

    const EntityID child = world.CreateEntity("SpinningAttachment");
    world.AddComponent<Transform>(child);
    auto& childMesh = world.AddComponent<MeshRenderer>(child);
    ASSERT_TRUE(world.SetParent(child, spinner));

    rig.ecsPhysics->SyncBeforeStep(world);
    auto* physBody = world.GetComponent<RigidBodyComponent>(spinner)->physicsBodyHandle.As<PhysicsBody>();
    ASSERT_TRUE(physBody != nullptr);

    parentMesh.worldMatrixDirty = false;
    childMesh.worldMatrixDirty = false;

    physBody->ApplyTorqueImpulse({0.0f, 5.0f, 0.0f});
    rig.physics->Update(kFixedDt);
    rig.ecsPhysics->SyncAfterStep(world);

    EXPECT_GT(std::abs(tf.rotation.y), 0.1f);
    EXPECT_TRUE(parentMesh.worldMatrixDirty);
    EXPECT_TRUE(childMesh.worldMatrixDirty);
}

TEST(Wave4PhysicsEcs_StationaryDynamicBodyPreservesCleanMeshUntilMoved)
{
    Wave4PhysicsRig rig;
    ASSERT_TRUE(rig.ready);
    rig.physics->SetGravity({0.0f, 0.0f, 0.0f});

    World world;
    const EntityID bodyEnt = world.CreateEntity("RestingMesh");
    auto& tf = world.AddComponent<Transform>(bodyEnt);
    tf.position = {1.0f, 2.0f, 3.0f};

    RigidBodyComponent rb;
    rb.type = RigidBodyComponent::Type::Dynamic;
    rb.mass = 1.0f;
    rb.gravityFactor = 0.0f;
    world.AddComponent<RigidBodyComponent>(bodyEnt, rb);
    auto& mesh = world.AddComponent<MeshRenderer>(bodyEnt);

    rig.StepEcsAndPhysics(world, kFixedDt);
    mesh.worldMatrixDirty = false;

    // No forces, zero gravity, zero velocity -> pose unchanged -> dirty stays false.
    rig.StepEcsAndPhysics(world, kFixedDt);
    EXPECT_FALSE(mesh.worldMatrixDirty);

    // Apply impulse -> pose changes -> dirty flips to true.
    auto* physBody = world.GetComponent<RigidBodyComponent>(bodyEnt)->physicsBodyHandle.As<PhysicsBody>();
    ASSERT_TRUE(physBody != nullptr);
    physBody->ApplyImpulse({4.0f, 0.0f, 0.0f});
    rig.StepEcsAndPhysics(world, kFixedDt);
    EXPECT_TRUE(mesh.worldMatrixDirty);
}

TEST(Wave4PhysicsEcs_PhysicsBodySetTransformActiveBroadphaseConsistency)
{
    Wave4PhysicsRig rig;
    ASSERT_TRUE(rig.ready);

    PhysicsBodyDesc desc;
    desc.name = "wave4_set_transform_live";
    desc.type = PhysicsBodyType::Kinematic;
    desc.isKinematic = true;
    desc.mass = 0.0f;
    auto body = rig.physics->CreateBody(desc);
    ASSERT_TRUE(body != nullptr);

    const float yawRad = DirectX::XMConvertToRadians(90.0f);
    const DirectX::XMMATRIX targetMtx =
        DirectX::XMMatrixRotationRollPitchYaw(0.0f, yawRad, 0.0f) * DirectX::XMMatrixTranslation(3.0f, 4.0f, -5.0f);
    body->SetTransform(targetMtx);

    const DirectX::XMFLOAT3 pos = body->GetPosition();
    EXPECT_NEAR(pos.x, 3.0f, 1.0e-4f);
    EXPECT_NEAR(pos.y, 4.0f, 1.0e-4f);
    EXPECT_NEAR(pos.z, -5.0f, 1.0e-4f);

    // GetRotation() returns Euler radians (~pi/2), NOT raw quaternion y (~0.7071).
    const DirectX::XMFLOAT3 eulerRad = body->GetRotation();
    EXPECT_NEAR(eulerRad.x, 0.0f, 1.0e-3f);
    EXPECT_NEAR(eulerRad.y, yawRad, 1.0e-3f);
    EXPECT_NEAR(eulerRad.z, 0.0f, 1.0e-3f);

    const DirectX::XMFLOAT3 worldFwd = TransformForwardVector(body->GetTransform());
    EXPECT_NEAR(worldFwd.x, 1.0f, 1.0e-3f);
    EXPECT_NEAR(worldFwd.y, 0.0f, 1.0e-3f);
    EXPECT_NEAR(worldFwd.z, 0.0f, 1.0e-3f);

    const DirectX::XMFLOAT3 interpFwd = TransformForwardVector(body->GetInterpolatedTransform(1.0f));
    EXPECT_NEAR(interpFwd.x, 1.0f, 1.0e-3f);
    EXPECT_NEAR(interpFwd.y, 0.0f, 1.0e-3f);
    EXPECT_NEAR(interpFwd.z, 0.0f, 1.0e-3f);
}

TEST(Wave4PhysicsEcs_PhysicsBodySetTransformDetachedFallbackConsistency)
{
    Wave4PhysicsRig rig;
    ASSERT_TRUE(rig.ready);

    PhysicsBodyDesc desc;
    desc.name = "wave4_set_transform_detached";
    auto body = rig.physics->CreateBody(desc);
    ASSERT_TRUE(body != nullptr);

    // Detach from Jolt broadphase so all methods exercise the fallback path (!bi).
    rig.physics->RemoveBody(body);

    const float yawRad = DirectX::XMConvertToRadians(60.0f);
    const DirectX::XMMATRIX targetMtx =
        DirectX::XMMatrixRotationRollPitchYaw(0.0f, yawRad, 0.0f) * DirectX::XMMatrixTranslation(-7.0f, 2.5f, 9.0f);
    body->SetTransform(targetMtx);

    const DirectX::XMFLOAT3 pos = body->GetPosition();
    EXPECT_NEAR(pos.x, -7.0f, 1.0e-4f);
    EXPECT_NEAR(pos.y, 2.5f, 1.0e-4f);
    EXPECT_NEAR(pos.z, 9.0f, 1.0e-4f);

    // Fallback m_desc.rotation must store Euler radians (pi/3 ~= 1.0472), NOT quaternion sin(30 deg) = 0.5!
    const DirectX::XMFLOAT3 eulerRad = body->GetRotation();
    EXPECT_NEAR(eulerRad.x, 0.0f, 1.0e-3f);
    EXPECT_NEAR(eulerRad.y, yawRad, 1.0e-3f);
    EXPECT_NEAR(eulerRad.z, 0.0f, 1.0e-3f);

    const float expectedFwdX = std::sin(yawRad);
    const float expectedFwdZ = std::cos(yawRad);
    const DirectX::XMFLOAT3 fallbackFwd = TransformForwardVector(body->GetTransform());
    EXPECT_NEAR(fallbackFwd.x, expectedFwdX, 1.0e-3f);
    EXPECT_NEAR(fallbackFwd.y, 0.0f, 1.0e-3f);
    EXPECT_NEAR(fallbackFwd.z, expectedFwdZ, 1.0e-3f);

    const DirectX::XMFLOAT3 interpFwd = TransformForwardVector(body->GetInterpolatedTransform(1.0f));
    EXPECT_NEAR(interpFwd.x, expectedFwdX, 1.0e-3f);
    EXPECT_NEAR(interpFwd.y, 0.0f, 1.0e-3f);
    EXPECT_NEAR(interpFwd.z, expectedFwdZ, 1.0e-3f);
}

TEST(Wave4PhysicsEcs_UpdateRejectsNaNAndNegativeDeltaWithoutPoisoningAccumulator)
{
    Wave4PhysicsRig rig;
    ASSERT_TRUE(rig.ready);
    rig.physics->SetGravity({0.0f, -9.81f, 0.0f});

    PhysicsBodyDesc desc;
    desc.name = "wave4_nan_dt_guard";
    desc.type = PhysicsBodyType::Dynamic;
    desc.position = {0.0f, 20.0f, 0.0f};
    desc.mass = 1.0f;
    auto body = rig.physics->CreateBody(desc);
    ASSERT_TRUE(body != nullptr);

    const float nanVal = std::numeric_limits<float>::quiet_NaN();
    const float infVal = std::numeric_limits<float>::infinity();

    rig.physics->Update(nanVal);
    rig.physics->Update(infVal);
    rig.physics->Update(-infVal);
    rig.physics->Update(-0.25f);
    rig.physics->Update(0.0f);

    EXPECT_NEAR(body->GetPosition().y, 20.0f, 1.0e-5f);

    // Accumulator must still be clean so the very next valid frame advances normally.
    rig.physics->Update(kFixedDt);
    EXPECT_LT(body->GetPosition().y, 20.0f);
    EXPECT_EQ(rig.physics->GetMetrics().substeps, 1u);
}

TEST(Wave4PhysicsEcs_UpdateGuardsInvalidTimeStepAndClampsHugeDeltaSpiralOfDeath)
{
    Wave4PhysicsRig rig;
    ASSERT_TRUE(rig.ready);
    rig.physics->SetGravity({0.0f, 0.0f, 0.0f});

    PhysicsBodyDesc desc;
    desc.name = "wave4_spiral_guard";
    desc.type = PhysicsBodyType::Dynamic;
    desc.position = {0.0f, 100.0f, 0.0f};
    desc.linearVelocity = {0.0f, -10.0f, 0.0f};
    desc.material.linearDamping = 0.0f;
    desc.mass = 1.0f;
    desc.gravityFactor = 0.0f;
    auto body = rig.physics->CreateBody(desc);
    ASSERT_TRUE(body != nullptr);

    // Invalid timesteps (0, negative, NaN) must be safely ignored without infinite loops or division-by-zero.
    rig.physics->SetTimeStep(0.0f);
    rig.physics->Update(kFixedDt);
    rig.physics->SetTimeStep(-kFixedDt);
    rig.physics->Update(kFixedDt);
    rig.physics->SetTimeStep(std::numeric_limits<float>::quiet_NaN());
    rig.physics->Update(kFixedDt);
    EXPECT_NEAR(body->GetPosition().y, 100.0f, 1.0e-5f);

    // Restore 60 Hz timestep and cap substeps at 8; a huge 10.0s frame hitch must run at most 8 substeps
    // (dropping 8 * (1/60) * 10 = 1.3333m, NOT 100m across 600 steps) and clamp leftover accumulator.
    rig.physics->SetTimeStep(kFixedDt);
    rig.physics->SetMaxSubsteps(8);
    rig.physics->SetInterpolationEnabled(true);
    rig.physics->Update(10.0f);

    EXPECT_EQ(rig.physics->GetMetrics().substeps, 8u);
    const float expectedAfterCap = 100.0f - (8.0f * kFixedDt * 10.0f);
    EXPECT_NEAR(body->GetPosition().y, expectedAfterCap, 0.05f);
    EXPECT_NEAR(rig.physics->GetInterpolationAlpha(), 0.0f, 1.0e-4f);

    // Also verify non-interpolated mode and fallback cap when SetMaxSubsteps(0) is passed.
    rig.physics->SetMaxSubsteps(0);
    rig.physics->SetInterpolationEnabled(false);
    const float beforeSecondHitch = body->GetPosition().y;
    rig.physics->Update(10.0f);

    EXPECT_EQ(rig.physics->GetMetrics().substeps, 8u);
    EXPECT_NEAR(body->GetPosition().y, beforeSecondHitch - (8.0f * kFixedDt * 10.0f), 0.05f);
}

TEST(Wave4PhysicsEcs_FixedTimestepPhysicsSystemDegreesAndDirtySync)
{
    Wave4PhysicsRig rig;
    ASSERT_TRUE(rig.ready);
    rig.physics->SetGravity({0.0f, -9.81f, 0.0f});

    World world;
    const EntityID entity = world.CreateEntity("FixedStepRotatedDynamic");
    auto& tf = world.AddComponent<Transform>(entity);
    tf.position = {0.0f, 12.0f, 0.0f};
    tf.rotation = {0.0f, 90.0f, 0.0f};

    RigidBodyComponent rb;
    rb.type = RigidBodyComponent::Type::Dynamic;
    rb.mass = 2.0f;
    world.AddComponent<RigidBodyComponent>(entity, rb);

    auto& mesh = world.AddComponent<MeshRenderer>(entity);
    mesh.worldMatrixDirty = false;

    Spark::ECS::FixedTimestepPhysicsSystem fixedSys(Spark::NonNull<PhysicsSystem*>(rig.physics.get()), kFixedDt);
    fixedSys.Update(world, kFixedDt);

    EXPECT_EQ(fixedSys.GetLastStepCount(), 1u);
    EXPECT_LT(tf.position.y, 12.0f);
    EXPECT_NEAR(tf.rotation.y, 90.0f, 0.05f);
    EXPECT_TRUE(mesh.worldMatrixDirty);

    const DirectX::XMFLOAT3 fwd = TransformForwardVector(tf.GetWorldMatrix());
    EXPECT_NEAR(fwd.x, 1.0f, 1.0e-3f);
    EXPECT_NEAR(fwd.y, 0.0f, 1.0e-3f);
    EXPECT_NEAR(fwd.z, 0.0f, 1.0e-3f);
}

TEST(Wave4PhysicsEcs_FixedTimestepGuardsZeroTimestepAndPropagatesPast256Children)
{
    Wave4PhysicsRig rig;
    ASSERT_TRUE(rig.ready);
    rig.physics->SetGravity({0.0f, -9.81f, 0.0f});

    World world;
    const EntityID parent = world.CreateEntity("DeepParent");
    auto& parentTf = world.AddComponent<Transform>(parent);
    parentTf.position = {0.0f, 20.0f, 0.0f};
    RigidBodyComponent rb;
    rb.type = RigidBodyComponent::Type::Dynamic;
    rb.mass = 1.0f;
    world.AddComponent<RigidBodyComponent>(parent, rb);

    std::vector<EntityID> children;
    children.reserve(300);
    for (int i = 0; i < 300; ++i)
    {
        const EntityID child = world.CreateEntity("Child_" + std::to_string(i));
        world.AddComponent<Transform>(child);
        auto& mesh = world.AddComponent<MeshRenderer>(child);
        mesh.worldMatrixDirty = false;
        ASSERT_TRUE(world.SetParent(child, parent));
        children.push_back(child);
    }

    Spark::ECS::FixedTimestepPhysicsSystem fixedSys(Spark::NonNull<PhysicsSystem*>(rig.physics.get()), kFixedDt);
    fixedSys.SetFixedTimestep(0.0f);
    fixedSys.SetFixedTimestep(-kFixedDt);
    fixedSys.SetFixedTimestep(std::numeric_limits<float>::quiet_NaN());
    EXPECT_NEAR(fixedSys.GetFixedTimestep(), kFixedDt, 1.0e-6f);

    fixedSys.Update(world, std::numeric_limits<float>::quiet_NaN());
    EXPECT_EQ(fixedSys.GetLastStepCount(), 0u);

    for (const EntityID child : children)
    {
        world.GetComponent<MeshRenderer>(child)->worldMatrixDirty = false;
    }

    fixedSys.Update(world, kFixedDt);
    EXPECT_EQ(fixedSys.GetLastStepCount(), 1u);
    for (const EntityID child : children)
    {
        EXPECT_TRUE(world.GetComponent<MeshRenderer>(child)->worldMatrixDirty);
    }
}

#endif // SPARK_TEST_HAS_PHYSICS
