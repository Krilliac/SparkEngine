// Regression coverage for character motion, navigation, pose blending and state transfer.
#include "TestFramework.h"
#include "Engine/AI/CollisionAvoidance.h"
#include "Engine/AI/MovementSystem.h"
#include "Engine/AI/NavMesh.h"
#include "Engine/AI/SteeringBehaviors.h"
#include "Engine/Animation/AnimationEvaluator.h"
#include "Engine/Animation/AnimationSystem.h"
#include "Engine/Animation/BlendSpace.h"
#include "Engine/Replay/ReplaySystem.h"
#include "Engine/SaveSystem/SaveFileCodec.h"
#include "Engine/SaveSystem/SaveSystem.h"
#include "Physics/CharacterController.h"
#include "Physics/PhysicsSystem.h"
#include "Physics/VehiclePhysics.h"
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <memory>
#include <random>
#include <string>
#include <utility>
#include <vector>

#ifdef SPARK_TEST_HAS_NETWORKING
#include "Engine/Networking/ClientPrediction.h"
#include "Engine/Networking/DeltaSnapshotManager.h"
#include "Engine/Networking/EntityReplicator.h"
#include "Engine/Networking/NetworkInterpolation.h"
#include "Engine/Networking/NetworkManager.h"
#include "Engine/Networking/PacketValidator.h"
#endif

namespace Wave11Physics
{
    constexpr float Dt = 1.0f / 60.0f;
    float NaN()
    {
        return std::numeric_limits<float>::quiet_NaN();
    }
    float Huge()
    {
        return std::numeric_limits<float>::max();
    }

#ifdef SPARK_TEST_HAS_PHYSICS
    // Test-owned world; reverse member destruction destroys the character before its world.
    struct Rig
    {
        std::unique_ptr<PhysicsSystem> physics = std::make_unique<PhysicsSystem>();
        std::shared_ptr<PhysicsBody> floor;
        std::unique_ptr<CharacterController> character;
        bool ready = false;
        Rig()
        {
            if (FAILED(physics->Initialize()))
            {
                return;
            }
            PhysicsBodyDesc desc;
            desc.type = PhysicsBodyType::Static;
            desc.mass = 0.0f;
            desc.position = {0.0f, -0.5f, 0.0f};
            desc.shape.dimensions = {40.0f, 1.0f, 40.0f};
            floor = physics->CreateBody(desc);
            CharacterControllerDesc controllerDesc;
            controllerDesc.position = {0.0f, 0.05f, 0.0f};
            character = physics->CreateCharacterController(controllerDesc);
            ready = floor && character;
        }
        void Ground()
        {
            for (int i = 0; i < 10; ++i)
            {
                character->SetLinearVelocity({0.0f, -1.0f, 0.0f});
                character->Update(Dt, {0.0f, -9.81f, 0.0f});
            }
        }
        std::shared_ptr<PhysicsBody> Chassis()
        {
            PhysicsBodyDesc desc;
            desc.mass = 1000.0f;
            desc.position = {0.0f, 4.0f, 0.0f};
            return physics->CreateBody(desc);
        }
        static VehicleDesc Car()
        {
            VehicleDesc desc;
            VehicleWheelDesc left;
            left.position = {-0.8f, 0.0f, 1.0f};
            left.maxSteerAngle = 0.5f;
            VehicleWheelDesc right = left;
            right.position.x = 0.8f;
            desc.wheels = {left, right};
            return desc;
        }
    };
#endif
} // namespace Wave11Physics

TEST(Wave11PhysAiAnimSaveNet_PhysicsExtremeRayDistanceRejected)
{
    PhysicsSystem physics;
    (void)physics.Initialize();
    EXPECT_FALSE(physics.Raycast({0, 0, 0}, {0, 0, 1}, Wave11Physics::Huge()).hasHit);
    EXPECT_TRUE(physics.RaycastAllFiltered({0, 0, 0}, {0, 0, 1}, Wave11Physics::Huge(), CollisionLayers::All).empty());
}

TEST(Wave11PhysAiAnimSaveNet_PhysicsExtremeFiniteSweepRejected)
{
    PhysicsSystem physics;
    (void)physics.Initialize();
    EXPECT_FALSE(physics.SphereCast(1.0f, {0, 0, 0}, {Wave11Physics::Huge(), 0, 0}).hasHit);
    EXPECT_FALSE(
        physics.BoxCastFiltered({1, 1, 1}, {0, 0, 0}, {Wave11Physics::Huge(), 0, 0}, CollisionLayers::All).hasHit);
}

TEST(Wave11PhysAiAnimSaveNet_PhysicsExtremeExtentClearsOverlapResults)
{
    PhysicsSystem physics;
    (void)physics.Initialize();
    std::vector<PhysicsBody*> results{nullptr};
    EXPECT_FALSE(physics.SphereOverlap({0, 0, 0}, Wave11Physics::Huge(), results));
    EXPECT_TRUE(results.empty());
    results.push_back(nullptr);
    EXPECT_FALSE(physics.BoxOverlapFiltered({0, 0, 0}, {Wave11Physics::Huge(), 1, 1}, CollisionLayers::All, results));
    EXPECT_TRUE(results.empty());
}

TEST(Wave11PhysAiAnimSaveNet_PhysicsInvalidQueriesPreserveValidWorld)
{
    PhysicsSystem physics;
    (void)physics.Initialize();
    PhysicsBodyDesc desc;
    desc.type = PhysicsBodyType::Static;
    desc.position = {0, 0, 5};
    auto body = physics.CreateBody(desc);
    EXPECT_FALSE(
        physics.CapsuleCastFiltered(Wave11Physics::Huge(), 1, {0, 0, 0}, {0, 0, 10}, CollisionLayers::All).hasHit);
    EXPECT_FALSE(physics.Raycast({0, 0, 0}, {Wave11Physics::NaN(), 0, 1}, 20).hasHit);
#ifdef SPARK_TEST_HAS_PHYSICS
    ASSERT_TRUE(body != nullptr);
    EXPECT_TRUE(physics.Raycast({0, 0, 0}, {0, 0, 2}, 20).hasHit);
#else
    (void)body;
#endif
}

#ifdef SPARK_TEST_HAS_PHYSICS
TEST(Wave11PhysAiAnimSaveNet_PhysicsJumpConsumesOnce)
{
    Wave11Physics::Rig rig;
    ASSERT_TRUE(rig.ready);
    rig.Ground();
    ASSERT_TRUE(rig.character->IsOnGround());
    ASSERT_TRUE(rig.character->RequestJump(5.0f));
    rig.character->Update(Wave11Physics::Dt, {0, -9.81f, 0});
    EXPECT_NEAR(rig.character->GetLinearVelocity().y, 5.0f, 0.01f);
    ASSERT_TRUE(rig.character->RequestJump(9.0f));
    rig.character->Update(Wave11Physics::Dt, {0, -9.81f, 0});
    EXPECT_LE(rig.character->GetLinearVelocity().y, 5.01f);
}

TEST(Wave11PhysAiAnimSaveNet_PhysicsJumpCancelRemovesRequest)
{
    Wave11Physics::Rig rig;
    ASSERT_TRUE(rig.ready);
    rig.Ground();
    ASSERT_TRUE(rig.character->RequestJump(5));
    rig.character->CancelJump();
    rig.character->Update(Wave11Physics::Dt, {0, 0, 0});
    EXPECT_LE(rig.character->GetLinearVelocity().y, 0.01f);
}

TEST(Wave11PhysAiAnimSaveNet_PhysicsInvalidJumpSpeedRejected)
{
    Wave11Physics::Rig rig;
    ASSERT_TRUE(rig.ready);
    EXPECT_FALSE(rig.character->RequestJump(0));
    EXPECT_FALSE(rig.character->RequestJump(-1));
    EXPECT_FALSE(rig.character->RequestJump(Wave11Physics::NaN()));
    EXPECT_FALSE(rig.character->RequestJump(Wave11Physics::Huge()));
}

TEST(Wave11PhysAiAnimSaveNet_PhysicsAirJumpRequiresConfiguration)
{
    Wave11Physics::Rig rig;
    ASSERT_TRUE(rig.ready);
    rig.character->SetPosition({0, 5, 0});
    rig.character->SetLinearVelocity({0, 0, 0});
    ASSERT_TRUE(rig.character->RequestJump(5));
    rig.character->Update(Wave11Physics::Dt, {0, 0, 0});
    EXPECT_NEAR(rig.character->GetLinearVelocity().y, 0, 0.001f);
    rig.character->ConfigureJump(0.1f, 0.1f, 1);
    rig.character->Update(Wave11Physics::Dt, {0, 0, 0});
    EXPECT_NEAR(rig.character->GetLinearVelocity().y, 5, 0.001f);
    ASSERT_TRUE(rig.character->RequestJump(9));
    rig.character->Update(Wave11Physics::Dt, {0, 0, 0});
    EXPECT_NEAR(rig.character->GetLinearVelocity().y, 5, 0.001f);
}

TEST(Wave11PhysAiAnimSaveNet_PhysicsJumpBufferExpires)
{
    Wave11Physics::Rig rig;
    ASSERT_TRUE(rig.ready);
    rig.character->SetPosition({0, 5, 0});
    rig.character->ConfigureJump(0, 0.01f);
    ASSERT_TRUE(rig.character->RequestJump(5));
    rig.character->Update(0.02f, {0, 0, 0});
    rig.character->ConfigureJump(0, 0.1f, 1);
    rig.character->Update(Wave11Physics::Dt, {0, 0, 0});
    EXPECT_NEAR(rig.character->GetLinearVelocity().y, 0, 0.001f);
}

TEST(Wave11PhysAiAnimSaveNet_PhysicsBufferedJumpFiresAfterLanding)
{
    Wave11Physics::Rig rig;
    ASSERT_TRUE(rig.ready);
    rig.character->ConfigureJump(0.1f, 0.5f);
    rig.character->SetPosition({0, 0.08f, 0});
    rig.character->SetLinearVelocity({0, -2, 0});
    ASSERT_TRUE(rig.character->RequestJump(5));
    for (int i = 0; i < 10; ++i)
    {
        rig.character->Update(Wave11Physics::Dt, {0, -9.81f, 0});
    }
    EXPECT_GT(rig.character->GetPosition().y, 0.1f);
    EXPECT_GT(rig.character->GetLinearVelocity().y, 4.9f);
}

TEST(Wave11PhysAiAnimSaveNet_PhysicsGraceAllowsLedgeJump)
{
    Wave11Physics::Rig rig;
    ASSERT_TRUE(rig.ready);
    rig.Ground();
    rig.character->ConfigureJump(0.2f, 0.1f);
    rig.character->SetLinearVelocity({0, 0, 0});
    rig.character->Update(Wave11Physics::Dt, {0, 0, 0});
    rig.character->SetPosition({30, 2, 0});
    rig.character->Update(Wave11Physics::Dt, {0, 0, 0});
    ASSERT_TRUE(rig.character->RequestJump(5));
    rig.character->Update(Wave11Physics::Dt, {0, 0, 0});
    EXPECT_NEAR(rig.character->GetLinearVelocity().y, 5, 0.01f);
}

TEST(Wave11PhysAiAnimSaveNet_PhysicsInvalidStepDoesNotConsumeJump)
{
    Wave11Physics::Rig rig;
    ASSERT_TRUE(rig.ready);
    rig.Ground();
    ASSERT_TRUE(rig.character->RequestJump(5));
    rig.character->Update(Wave11Physics::NaN(), {0, 0, 0});
    rig.character->Update(-1, {0, 0, 0});
    rig.character->Update(Wave11Physics::Dt, {0, Wave11Physics::Huge(), 0});
    rig.character->Update(Wave11Physics::Dt, {0, 0, 0});
    EXPECT_NEAR(rig.character->GetLinearVelocity().y, 5, 0.01f);
}

TEST(Wave11PhysAiAnimSaveNet_PhysicsCallerGravityAndPauseClampPreserved)
{
    Wave11Physics::Rig rig;
    ASSERT_TRUE(rig.ready);
    rig.character->SetPosition({0, 5, 0});
    rig.character->SetLinearVelocity({2, 0, 0});
    rig.character->Update(100, {0, -9.81f, 0});
    EXPECT_NEAR(rig.character->GetPosition().x, 0.5f, 0.01f);
    EXPECT_NEAR(rig.character->GetPosition().y, 5, 0.01f);
    rig.character->SetLinearVelocity({Wave11Physics::Huge(), 0, 0});
    EXPECT_NEAR(rig.character->GetLinearVelocity().x, 2, 0.01f);
}

TEST(Wave11PhysAiAnimSaveNet_PhysicsRisingCharacterDoesNotSnap)
{
    Wave11Physics::Rig rig;
    ASSERT_TRUE(rig.ready);
    rig.Ground();
    const float before = rig.character->GetPosition().y;
    rig.character->SetLinearVelocity({0, 5, 0});
    rig.character->Update(0.05f, {0, -9.81f, 0});
    EXPECT_GT(rig.character->GetPosition().y, before + 0.2f);
}

TEST(Wave11PhysAiAnimSaveNet_PhysicsWallSlideDoesNotAmplifySpeed)
{
    Wave11Physics::Rig rig;
    ASSERT_TRUE(rig.ready);
    PhysicsBodyDesc desc;
    desc.type = PhysicsBodyType::Static;
    desc.position = {1, 2, 0};
    desc.shape.dimensions = {0.2f, 4, 10};
    auto wall = rig.physics->CreateBody(desc);
    ASSERT_TRUE(wall != nullptr);
    rig.character->SetPosition({0, 1, 0});
    for (int i = 0; i < 30; ++i)
    {
        rig.character->SetLinearVelocity({3, 0, 2});
        rig.character->Update(Wave11Physics::Dt, {0, 0, 0});
        const auto velocity = rig.character->GetLinearVelocity();
        EXPECT_LE(velocity.x * velocity.x + velocity.y * velocity.y + velocity.z * velocity.z, 13.001f);
    }
    EXPECT_LT(rig.character->GetPosition().x, 0.8f);
    EXPECT_GT(rig.character->GetPosition().z, 0.5f);
}

TEST(Wave11PhysAiAnimSaveNet_PhysicsAcuteCornerCannotLaunchCharacter)
{
    Wave11Physics::Rig rig;
    ASSERT_TRUE(rig.ready);
    PhysicsBodyDesc wall;
    wall.type = PhysicsBodyType::Static;
    wall.shape.dimensions = {0.2f, 4, 6};
    wall.position = {-1, 2, 1};
    wall.rotation.y = 0.4f;
    auto left = rig.physics->CreateBody(wall);
    wall.position.x = 1;
    wall.rotation.y = -0.4f;
    auto right = rig.physics->CreateBody(wall);
    ASSERT_TRUE(left && right);
    rig.Ground();
    for (int i = 0; i < 120; ++i)
    {
        rig.character->SetLinearVelocity({0, -0.1f, 3});
        rig.character->Update(Wave11Physics::Dt, {0, -9.81f, 0});
        const auto v = rig.character->GetLinearVelocity();
        EXPECT_LE(v.x * v.x + v.y * v.y + v.z * v.z, 9.011f);
    }
    EXPECT_LT(rig.character->GetPosition().y, 0.1f);
    EXPECT_LT(rig.character->GetPosition().z, 3.5f);
}

TEST(Wave11PhysAiAnimSaveNet_PhysicsZeroRadiusVehicleRejected)
{
    Wave11Physics::Rig rig;
    ASSERT_TRUE(rig.ready);
    auto desc = Wave11Physics::Rig::Car();
    desc.wheels[0].radius = 0;
    EXPECT_TRUE(rig.physics->CreateVehicle(rig.Chassis(), desc) == nullptr);
}

TEST(Wave11PhysAiAnimSaveNet_PhysicsInvalidSuspensionVehicleRejected)
{
    Wave11Physics::Rig rig;
    ASSERT_TRUE(rig.ready);
    auto desc = Wave11Physics::Rig::Car();
    desc.wheels[0].suspensionMinLength = 2;
    desc.wheels[0].suspensionMaxLength = 1;
    EXPECT_TRUE(rig.physics->CreateVehicle(rig.Chassis(), desc) == nullptr);
    desc = Wave11Physics::Rig::Car();
    desc.wheels[0].suspensionDir = {0, 0, 0};
    EXPECT_TRUE(rig.physics->CreateVehicle(rig.Chassis(), desc) == nullptr);
}

TEST(Wave11PhysAiAnimSaveNet_PhysicsInvalidTorqueAndSlipVehicleRejected)
{
    Wave11Physics::Rig rig;
    ASSERT_TRUE(rig.ready);
    auto desc = Wave11Physics::Rig::Car();
    desc.maxEngineTorque = Wave11Physics::NaN();
    EXPECT_TRUE(rig.physics->CreateVehicle(rig.Chassis(), desc) == nullptr);
    desc = Wave11Physics::Rig::Car();
    desc.wheels[0].lateralFriction = -1;
    EXPECT_TRUE(rig.physics->CreateVehicle(rig.Chassis(), desc) == nullptr);
}

TEST(Wave11PhysAiAnimSaveNet_PhysicsZeroGearAndSingularSteeringRejected)
{
    Wave11Physics::Rig rig;
    ASSERT_TRUE(rig.ready);
    auto desc = Wave11Physics::Rig::Car();
    desc.gearRatios = {0};
    EXPECT_TRUE(rig.physics->CreateVehicle(rig.Chassis(), desc) == nullptr);
    desc = Wave11Physics::Rig::Car();
    desc.wheels[0].maxSteerAngle = 1.5707964f;
    EXPECT_TRUE(rig.physics->CreateVehicle(rig.Chassis(), desc) == nullptr);
}

TEST(Wave11PhysAiAnimSaveNet_PhysicsStoppedVehicleFiniteWithInvalidInput)
{
    Wave11Physics::Rig rig;
    ASSERT_TRUE(rig.ready);
    auto vehicle = rig.physics->CreateVehicle(rig.Chassis(), Wave11Physics::Rig::Car());
    ASSERT_TRUE(vehicle != nullptr);
    EXPECT_NEAR(vehicle->GetSpeed(), 0, 0.001f);
    vehicle->SetInput(Wave11Physics::NaN(), 0, 0, 0);
    vehicle->SetInput(0, 0, Wave11Physics::NaN(), 0);
    // Step the suspension and tire solver at zero forward speed before releasing the brake.
    vehicle->SetInput(0, 1, 0, 0);
    for (int i = 0; i < 90; ++i)
    {
        ASSERT_EQ(rig.physics->StepFixed(1), 1u);
    }
    vehicle->SetInput(0, 0, 0, 0);
    EXPECT_TRUE(std::isfinite(vehicle->GetWheelRotationAngle(0)));
    EXPECT_TRUE(std::isfinite(vehicle->GetWheelSteerAngle(0)));
    EXPECT_TRUE(std::isfinite(vehicle->GetSpeed()));
    EXPECT_TRUE(std::isfinite(vehicle->GetWheelSuspensionLength(0)));
}

TEST(Wave11PhysAiAnimSaveNet_PhysicsGroundSnapFollowsSmallDrop)
{
    Wave11Physics::Rig rig;
    ASSERT_TRUE(rig.ready);
    PhysicsBodyDesc desc;
    desc.type = PhysicsBodyType::Static;
    desc.position = {0, 0.125f, 0};
    desc.shape.dimensions = {2, 0.25f, 4};
    auto step = rig.physics->CreateBody(desc);
    ASSERT_TRUE(step != nullptr);
    rig.character->SetPosition({0, 0.3f, 0});
    rig.Ground();
    ASSERT_TRUE(rig.character->GetPosition().y > 0.2f);
    for (int i = 0; i < 60; ++i)
    {
        rig.character->SetLinearVelocity({2, 0, 0});
        rig.character->Update(Wave11Physics::Dt, {0, -9.81f, 0});
    }
    EXPECT_LT(rig.character->GetPosition().y, 0.1f);
    EXPECT_TRUE(rig.character->IsOnGround());
}

TEST(Wave11PhysAiAnimSaveNet_PhysicsStepUpTraversesLowObstacle)
{
    Wave11Physics::Rig rig;
    ASSERT_TRUE(rig.ready);
    PhysicsBodyDesc desc;
    desc.type = PhysicsBodyType::Static;
    desc.position = {0, 0.1f, 1.5f};
    desc.shape.dimensions = {4, 0.2f, 1};
    auto step = rig.physics->CreateBody(desc);
    ASSERT_TRUE(step != nullptr);
    rig.Ground();
    float maxHeight = rig.character->GetPosition().y;
    for (int i = 0; i < 90; ++i)
    {
        rig.character->SetLinearVelocity({0, -0.1f, 2});
        rig.character->Update(Wave11Physics::Dt, {0, -9.81f, 0});
        const float height = rig.character->GetPosition().y;
        if (height > maxHeight)
        {
            maxHeight = height;
        }
    }
    EXPECT_GT(maxHeight, 0.15f);
    EXPECT_GT(rig.character->GetPosition().z, 2.5f);
}

TEST(Wave11PhysAiAnimSaveNet_PhysicsWalkableRampMaintainsSpeedLimit)
{
    Wave11Physics::Rig rig;
    ASSERT_TRUE(rig.ready);
    PhysicsBodyDesc desc;
    desc.type = PhysicsBodyType::Static;
    desc.position = {2, 0.5f, 0};
    desc.rotation = {0, 0, 0.52359878f};
    desc.shape.dimensions = {4, 0.2f, 4};
    auto slope = rig.physics->CreateBody(desc);
    ASSERT_TRUE(slope != nullptr);
    rig.Ground();
    for (int i = 0; i < 90; ++i)
    {
        rig.character->SetLinearVelocity({2, -0.2f, 0});
        rig.character->Update(Wave11Physics::Dt, {0, -9.81f, 0});
        const auto v = rig.character->GetLinearVelocity();
        EXPECT_LE(v.x * v.x + v.y * v.y + v.z * v.z, 4.041f);
    }
    EXPECT_GT(rig.character->GetPosition().y, 0.5f);
    EXPECT_GT(rig.character->GetPosition().x, 1.5f);
}

TEST(Wave11PhysAiAnimSaveNet_PhysicsSteepSlopeRejectsUphillSpeedGain)
{
    Wave11Physics::Rig rig;
    ASSERT_TRUE(rig.ready);
    PhysicsBodyDesc desc;
    desc.type = PhysicsBodyType::Static;
    desc.position = {2, 1, 0};
    // CreateBody forwards radians to Jolt's sEulerAngles.
    desc.rotation = {0, 0, 1.04719755f};
    desc.shape.dimensions = {4, 0.2f, 4};
    auto slope = rig.physics->CreateBody(desc);
    ASSERT_TRUE(slope != nullptr);
    rig.Ground();
    for (int i = 0; i < 120; ++i)
    {
        rig.character->SetLinearVelocity({2, -0.2f, 0});
        rig.character->Update(Wave11Physics::Dt, {0, -9.81f, 0});
        const auto velocity = rig.character->GetLinearVelocity();
        EXPECT_LE(velocity.x * velocity.x + velocity.y * velocity.y + velocity.z * velocity.z, 4.041f);
    }
    EXPECT_LT(rig.character->GetPosition().y, 0.25f);
    EXPECT_LT(rig.character->GetPosition().x, 1.5f);
}
#endif

namespace
{
    namespace W11AI = Spark::AI;
    using W11Vec = DirectX::XMFLOAT3;
    constexpr float w11AiNaN = std::numeric_limits<float>::quiet_NaN();

    bool W11AiFinite(const W11Vec& value)
    {
        return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
    }

    W11AI::NavMeshData W11AiFloor()
    {
        W11AI::NavMeshData mesh;
        mesh.vertices = {{{0, 0, 0}}, {{0, 0, 10}}, {{10, 0, 0}}};
        W11AI::NavTriangle triangle{};
        triangle.indices[0] = 0;
        triangle.indices[1] = 1;
        triangle.indices[2] = 2;
        for (auto& neighbor : triangle.neighborTriangles)
        {
            neighbor = UINT32_MAX;
        }
        triangle.centroid = {10.0f / 3.0f, 0, 10.0f / 3.0f};
        triangle.normal = {0, 1, 0};
        triangle.area = 50;
        triangle.flags = 1;
        mesh.triangles.push_back(triangle);
        mesh.boundsMax = {10, 0, 10};
        return mesh;
    }

    // Game-thread fixture borrows the singleton and owns its test registration lifetime.
    struct W11AiAvoidanceFixture
    {
        W11AI::CollisionAvoidanceSystem& system = W11AI::CollisionAvoidanceSystem::GetInstance();
        W11AiAvoidanceFixture() { system.Initialize(); }
        ~W11AiAvoidanceFixture() { system.Shutdown(); }
        W11AiAvoidanceFixture(const W11AiAvoidanceFixture&) = delete;
        W11AiAvoidanceFixture& operator=(const W11AiAvoidanceFixture&) = delete;
    };
} // namespace

TEST(Wave11PhysAiAnimSaveNet_AISeekCoincidentStops)
{
    const auto value = W11AI::SteeringBehaviors::Seek({1, 2, 3}, {1, 2, 3}, 5);
    EXPECT_NEAR(value.x, 0.0f, 0.00001f);
    EXPECT_TRUE(W11AiFinite(value));
}

TEST(Wave11PhysAiAnimSaveNet_AIFleeCoincidentEscapesDeterministically)
{
    const auto value = W11AI::SteeringBehaviors::Flee({1, 2, 3}, {1, 2, 3}, 5, {1, 0, 0});
    const auto again = W11AI::SteeringBehaviors::Flee({1, 2, 3}, {1, 2, 3}, 5, {1, 0, 0});
    EXPECT_NEAR(value.x, 5.0f, 0.00001f);
    EXPECT_NEAR(value.x, again.x, 0.00001f);
}

TEST(Wave11PhysAiAnimSaveNet_AIArriveZeroRadiusStops)
{
    const auto value = W11AI::SteeringBehaviors::Arrive({0, 0, 0}, {5, 0, 0}, 5, 0);
    EXPECT_NEAR(value.x, 0.0f, 0.00001f);
}

TEST(Wave11PhysAiAnimSaveNet_AIPursueInvalidVelocityStops)
{
    const auto value = W11AI::SteeringBehaviors::Pursue({0, 0, 0}, {5, 0, 0}, {w11AiNaN, 0, 0}, 5);
    EXPECT_NEAR(value.x, 0.0f, 0.00001f);
    EXPECT_TRUE(W11AiFinite(value));
}

TEST(Wave11PhysAiAnimSaveNet_AIEvadeCoincidentWithoutIdentityStops)
{
    const auto value = W11AI::SteeringBehaviors::Evade({0, 0, 0}, {0, 0, 0}, {0, 0, 0}, 3);
    EXPECT_NEAR(value.x, 0.0f, 0.00001f);
}

TEST(Wave11PhysAiAnimSaveNet_AIWanderZeroRadiusPreservesRng)
{
    std::mt19937 rng(11);
    const auto before = rng;
    const auto value = W11AI::SteeringBehaviors::Wander({0, 0, 0}, {1, 0, 0}, 0, 2, 1, rng);
    EXPECT_NEAR(value.x, 0.0f, 0.00001f);
    EXPECT_TRUE(rng == before);
}

TEST(Wave11PhysAiAnimSaveNet_AISeparationCoincidentEscapes)
{
    const auto value = W11AI::SteeringBehaviors::Separation({0, 0, 0}, {{0, 0, 0}, {0, 0, 0}}, 2, {1, 0, 0});
    EXPECT_NEAR(value.x, 1.0f, 0.00001f);
    EXPECT_TRUE(W11AiFinite(value));
}

TEST(Wave11PhysAiAnimSaveNet_AISeparationInvalidNeighborsIgnored)
{
    const auto value = W11AI::SteeringBehaviors::Separation({0, 0, 0}, {{w11AiNaN, 0, 0}, {1, 0, 0}}, 2);
    EXPECT_NEAR(value.x, -1.0f, 0.00001f);
}

TEST(Wave11PhysAiAnimSaveNet_AIAlignmentEmptyPreservesVelocity)
{
    const auto value = W11AI::SteeringBehaviors::Alignment({1, 0, 2}, {});
    EXPECT_NEAR(value.x, 1.0f, 0.00001f);
    EXPECT_NEAR(value.z, 2.0f, 0.00001f);
}

TEST(Wave11PhysAiAnimSaveNet_AICohesionEmptyStops)
{
    const auto value = W11AI::SteeringBehaviors::Cohesion({1, 0, 2}, {});
    EXPECT_NEAR(value.x, 0.0f, 0.00001f);
}

TEST(Wave11PhysAiAnimSaveNet_AIZeroSpeedSteeringStops)
{
    EXPECT_NEAR(W11AI::SteeringBehaviors::Seek({0, 0, 0}, {1, 0, 0}, 0).x, 0.0f, 0.00001f);
    EXPECT_NEAR(W11AI::SteeringBehaviors::Flee({0, 0, 0}, {0, 0, 0}, 0).x, 0.0f, 0.00001f);
}

TEST(Wave11PhysAiAnimSaveNet_AIAvoidanceCoincidentReciprocal)
{
    W11AiAvoidanceFixture fixture;
    fixture.system.RegisterAgent(17, 0.5f, 5);
    fixture.system.RegisterAgent(29, 0.5f, 5);
    const auto result = fixture.system.Solve(0.02f);
    EXPECT_EQ(result.size(), size_t{2});
    if (result.size() == 2)
    {
        EXPECT_NEAR(result[0].safeVelocity.x, -result[1].safeVelocity.x, 0.00001f);
        EXPECT_NEAR(result[0].safeVelocity.z, -result[1].safeVelocity.z, 0.00001f);
        EXPECT_TRUE(std::hypot(result[0].safeVelocity.x, result[0].safeVelocity.z) > 0.1f);
        const auto repeat = fixture.system.Solve(0.02f);
        EXPECT_NEAR(result[0].safeVelocity.x, repeat[0].safeVelocity.x, 0.00001f);
    }
}

TEST(Wave11PhysAiAnimSaveNet_AIAvoidanceZeroSpeedIncludesVertical)
{
    W11AiAvoidanceFixture fixture;
    fixture.system.RegisterAgent(1, 0.5f, 0);
    fixture.system.SetPreferredVelocity(1, {0.000001f, 7, 0.000001f});
    const auto result = fixture.system.Solve(0);
    EXPECT_EQ(result.size(), size_t{1});
    if (!result.empty())
    {
        EXPECT_NEAR(result[0].safeVelocity.x, 0.0f, 0.00000001f);
        EXPECT_NEAR(result[0].safeVelocity.y, 0.0f, 0.00000001f);
    }
}

TEST(Wave11PhysAiAnimSaveNet_AIAvoidanceVelocityObstacleCenterDeflects)
{
    W11AiAvoidanceFixture fixture;
    fixture.system.RegisterAgent(1, 0.5f, 5);
    fixture.system.RegisterAgent(2, 0.5f, 5);
    fixture.system.UpdateAgentState(2, {4, 0, 0}, {0, 0, 0});
    fixture.system.SetPreferredVelocity(1, {2, 0, 0});
    const auto result = fixture.system.Solve(0);
    EXPECT_EQ(result.size(), size_t{2});
    if (result.size() == 2)
    {
        EXPECT_TRUE(std::abs(result[0].safeVelocity.z) > 0.1f);
        EXPECT_TRUE(W11AiFinite(result[0].safeVelocity));
    }
}

TEST(Wave11PhysAiAnimSaveNet_AIAvoidanceInvalidDtRejected)
{
    W11AiAvoidanceFixture fixture;
    fixture.system.RegisterAgent(1);
    EXPECT_TRUE(fixture.system.Solve(w11AiNaN).empty());
    EXPECT_TRUE(fixture.system.Solve(-1).empty());
}

TEST(Wave11PhysAiAnimSaveNet_AIAvoidanceInvalidRadiusRejected)
{
    W11AiAvoidanceFixture fixture;
    fixture.system.RegisterAgent(1, 0, 5);
    EXPECT_FALSE(fixture.system.HasAgent(1));
}

TEST(Wave11PhysAiAnimSaveNet_AIPathIdenticalEndpointsSinglePoint)
{
    const auto mesh = W11AiFloor();
    W11AI::NavMeshQuery query(&mesh);
    W11AI::PathRequest request{};
    request.start = request.end = {1, 0, 1};
    const auto result = query.FindPath(request);
    EXPECT_TRUE(result.found);
    EXPECT_EQ(result.path.size(), size_t{1});
}

TEST(Wave11PhysAiAnimSaveNet_AIPathOffMeshFails)
{
    const auto mesh = W11AiFloor();
    W11AI::NavMeshQuery query(&mesh);
    W11AI::PathRequest request{};
    request.start = {1, 0, 1};
    request.end = {100, 0, 100};
    const auto result = query.FindPath(request);
    EXPECT_FALSE(result.found);
    EXPECT_TRUE(result.path.empty());
}

TEST(Wave11PhysAiAnimSaveNet_AIPathCacheNearbyEndpointsStayExact)
{
    const auto mesh = W11AiFloor();
    W11AI::NavMeshQuery query(&mesh);
    W11AI::PathRequest request{};
    request.start = {1.1f, 0, 1.1f};
    request.end = {2.1f, 0, 1.1f};
    EXPECT_TRUE(query.FindPathCached(request, 1).found);
    request.start.x = 1.2f;
    request.end.x = 2.2f;
    const auto result = query.FindPathCached(request, 2);
    EXPECT_TRUE(result.found);
    if (!result.path.empty())
    {
        EXPECT_NEAR(result.path.front().position.x, 1.2f, 0.00001f);
        EXPECT_NEAR(result.path.back().position.x, 2.2f, 0.00001f);
    }
}

TEST(Wave11PhysAiAnimSaveNet_AIPathInvalidTimeFails)
{
    const auto mesh = W11AiFloor();
    W11AI::NavMeshQuery query(&mesh);
    W11AI::PathRequest request{};
    request.start = request.end = {1, 0, 1};
    EXPECT_FALSE(query.FindPathCached(request, w11AiNaN).found);
}

TEST(Wave11PhysAiAnimSaveNet_AIChargeInvalidDtPreservesTimer)
{
    W11AI::ChargeGenerator generator;
    generator.Initialize(1);
    EXPECT_TRUE(generator.Update(1, w11AiNaN));
    EXPECT_TRUE(generator.Update(1, -1));
    EXPECT_NEAR(generator.elapsed, 0.0f, 0.00001f);
}

TEST(Wave11PhysAiAnimSaveNet_AIFleeZeroDtPreservesTimer)
{
    W11AI::FleeGenerator generator;
    generator.Initialize(1);
    EXPECT_TRUE(generator.Update(1, 0));
    EXPECT_TRUE(generator.Update(1, w11AiNaN));
    EXPECT_NEAR(generator.elapsed, 0.0f, 0.00001f);
}

TEST(Wave11PhysAiAnimSaveNet_AIWanderInvalidDtPreservesTarget)
{
    W11AI::RandomWanderGenerator generator;
    generator.Initialize(1);
    EXPECT_TRUE(generator.Update(1, w11AiNaN));
    EXPECT_FALSE(generator.hasTarget);
    EXPECT_NEAR(generator.waitTimer, 0.0f, 0.00001f);
}

namespace W11Anim
{
    using Matrix = DirectX::XMFLOAT4X4;
    using Pose = std::vector<Matrix>;
    constexpr float eps = 1.0e-4f;

    Matrix Translation(float x)
    {
        Matrix result{};
        DirectX::XMStoreFloat4x4(&result, DirectX::XMMatrixTranslation(x, 0.0f, 0.0f));
        return result;
    }

    Matrix Rotation(float degrees)
    {
        Matrix result{};
        const float halfAngle = degrees * 0.008726646259971648f;
        const DirectX::XMFLOAT4 q{0.0f, std::sin(halfAngle), 0.0f, std::cos(halfAngle)};
        DirectX::XMStoreFloat4x4(&result, DirectX::XMMatrixRotationQuaternion(DirectX::XMLoadFloat4(&q)));
        return result;
    }

    Spark::Animation::AnimationStateMachine Machine()
    {
        Spark::Animation::AnimationStateMachine machine;
        machine.AddState({"A", "w11_a", 1.0f, true});
        machine.AddState({"B", "w11_b", 1.0f, true});
        machine.AddState({"C", "w11_c", 1.0f, true});
        return machine;
    }

    // Game-thread test helper; skeleton and instance are stack-owned, clips remain cache-owned.
    // No concurrent cache access. Duplicate masks are set membership, never repeated application.
    void CheckDuplicateMask(Spark::Animation::BlendMode mode)
    {
        Spark::Animation::Skeleton skeleton;
        Spark::Animation::Bone root;
        root.name = "w11_root";
        root.localBindPose = Translation(0.0f);
        root.offsetMatrix = Translation(0.0f);
        skeleton.bones.push_back(root);
        Spark::Animation::Bone child = root;
        child.name = "w11_child";
        child.parentIndex = 0;
        child.localBindPose = Translation(3.0f);
        skeleton.bones.push_back(child);
        auto clip = std::make_shared<Spark::Animation::AnimationClip>();
        clip->duration = 1.0f;
        Spark::Animation::BoneAnimation channel;
        channel.boneIndex = 0;
        channel.positionKeys = {{0.0f, {10.0f, 0.0f, 0.0f}}};
        clip->channels.push_back(channel);
        const std::string name = "w11_duplicate_mask_" + std::to_string(static_cast<int>(mode));
        Spark::Animation::AnimationManager::GetInstance().RegisterClip(name, clip);
        Spark::Animation::AnimationInstance instance;
        instance.skeleton = &skeleton;
        Spark::Animation::AnimationLayer layer;
        layer.clipName = name;
        layer.weight = 0.5f;
        layer.playing = false;
        layer.blendMode = mode;
        layer.boneMask = {-1, 0, 0, 1000, 0};
        instance.layers.push_back(layer);
        instance.UpdateLayers(0.0f);
        ASSERT_EQ(instance.blendResult.localTransforms.size(), size_t{2});
        EXPECT_NEAR(instance.blendResult.localTransforms[0].m[3][0], 5.0f, eps);
        EXPECT_NEAR(instance.blendResult.localTransforms[1].m[3][0], 3.0f, eps);
    }
} // namespace W11Anim

TEST(Wave11PhysAiAnimSaveNet_AnimNormalizeRejectsNonfiniteAndNegative)
{
    std::vector<Spark::Animation::WeightedAnimation> entries = {{"bad", -2.0f, 1.0f},
                                                                {"nan", std::numeric_limits<float>::quiet_NaN(), 1.0f},
                                                                {"inf", std::numeric_limits<float>::infinity(), 1.0f},
                                                                {"a", 2.0f, 1.0f},
                                                                {"b", 6.0f, 1.0f}};
    EXPECT_NEAR(Spark::Animation::BlendSpace2D::NormalizeWeights(entries), 8.0f, W11Anim::eps);
    ASSERT_EQ(entries.size(), size_t{2});
    EXPECT_NEAR(entries[0].weight, 0.25f, W11Anim::eps);
    EXPECT_NEAR(entries[1].weight, 0.75f, W11Anim::eps);
}

TEST(Wave11PhysAiAnimSaveNet_AnimNormalizeAllZeroIsEmpty)
{
    std::vector<Spark::Animation::WeightedAnimation> entries = {{"a", 0.0f, 1.0f}, {"b", -1.0f, 1.0f}};
    EXPECT_EQ(Spark::Animation::BlendSpace2D::NormalizeWeights(entries), 0.0f);
    EXPECT_TRUE(entries.empty());
}

TEST(Wave11PhysAiAnimSaveNet_AnimNormalizeExtremeSumStaysFinite)
{
    const float large = (std::numeric_limits<float>::max)();
    std::vector<Spark::Animation::WeightedAnimation> entries = {{"a", large, 1.0f}, {"b", large, 1.0f}};
    EXPECT_TRUE(std::isfinite(Spark::Animation::BlendSpace2D::NormalizeWeights(entries)));
    ASSERT_EQ(entries.size(), size_t{2});
    EXPECT_NEAR(entries[0].weight, 0.5f, W11Anim::eps);
    EXPECT_NEAR(entries[1].weight, 0.5f, W11Anim::eps);
}

TEST(Wave11PhysAiAnimSaveNet_AnimWeightedInvalidWeightsPreserveBase)
{
    W11Anim::Pose result;
    Spark::Animation::AnimationEvaluator::BlendWeightedTransforms(
        {W11Anim::Translation(7.0f)}, {{W11Anim::Translation(90.0f)}, {W11Anim::Translation(100.0f)}},
        {-1.0f, std::numeric_limits<float>::quiet_NaN()}, result);
    ASSERT_EQ(result.size(), size_t{1});
    EXPECT_NEAR(result[0].m[3][0], 7.0f, W11Anim::eps);
}

TEST(Wave11PhysAiAnimSaveNet_AnimWeightedExtremeWeightsKeepRatios)
{
    W11Anim::Pose result;
    const float large = (std::numeric_limits<float>::max)();
    Spark::Animation::AnimationEvaluator::BlendWeightedTransforms(
        {W11Anim::Translation(0.0f)}, {{W11Anim::Translation(3.0f)}, {W11Anim::Translation(12.0f)}},
        {large, large * 0.5f}, result);
    ASSERT_EQ(result.size(), size_t{1});
    EXPECT_NEAR(result[0].m[3][0], 6.0f, W11Anim::eps);
}

TEST(Wave11PhysAiAnimSaveNet_AnimWeightedIncompletePoseIsIgnored)
{
    W11Anim::Pose result;
    Spark::Animation::AnimationEvaluator::BlendWeightedTransforms(
        {W11Anim::Translation(7.0f)}, {{}, {W11Anim::Translation(12.0f)}}, {100.0f, 1.0f}, result);
    ASSERT_EQ(result.size(), size_t{1});
    EXPECT_NEAR(result[0].m[3][0], 12.0f, W11Anim::eps);
}

TEST(Wave11PhysAiAnimSaveNet_AnimWeightedNoCandidatesPreservesBase)
{
    W11Anim::Pose result;
    Spark::Animation::AnimationEvaluator::BlendWeightedTransforms({W11Anim::Translation(7.0f)}, {}, {}, result);
    ASSERT_EQ(result.size(), size_t{1});
    EXPECT_NEAR(result[0].m[3][0], 7.0f, W11Anim::eps);
}

TEST(Wave11PhysAiAnimSaveNet_AnimCrossfadeUsesShortArcAcrossHalfTurn)
{
    W11Anim::Pose result;
    Spark::Animation::AnimationEvaluator::BlendTransforms({W11Anim::Rotation(170.0f)}, {W11Anim::Rotation(-170.0f)},
                                                          0.5f, result);
    ASSERT_EQ(result.size(), size_t{1});
    EXPECT_NEAR(result[0].m[0][0], -1.0f, W11Anim::eps);
    EXPECT_NEAR(result[0].m[2][2], -1.0f, W11Anim::eps);
}

TEST(Wave11PhysAiAnimSaveNet_AnimMulticlipUsesAlignedHemisphere)
{
    W11Anim::Pose result;
    Spark::Animation::AnimationEvaluator::BlendWeightedTransforms(
        {W11Anim::Translation(0.0f)},
        {{W11Anim::Rotation(170.0f)}, {W11Anim::Rotation(-170.0f)}, {W11Anim::Rotation(180.0f)}}, {1.0f, 1.0f, 1.0f},
        result);
    ASSERT_EQ(result.size(), size_t{1});
    EXPECT_NEAR(result[0].m[0][0], -1.0f, W11Anim::eps);
}

TEST(Wave11PhysAiAnimSaveNet_AnimAntipodalQuaternionKeysPreserveRotation)
{
    Spark::Animation::BoneAnimation channel;
    channel.rotationKeys = {{0.0f, {0.0f, 1.0f, 0.0f, 0.0f}}, {1.0f, {0.0f, -1.0f, 0.0f, 0.0f}}};
    const auto result = channel.InterpolateRotation(0.5f);
    EXPECT_TRUE(std::isfinite(result.y));
    EXPECT_NEAR(std::abs(result.y), 1.0f, W11Anim::eps);
    EXPECT_NEAR(result.w, 0.0f, W11Anim::eps);
}

TEST(Wave11PhysAiAnimSaveNet_AnimLayeredDuplicateMaskAppliedOnce)
{
    W11Anim::CheckDuplicateMask(Spark::Animation::BlendMode::Layered);
}

TEST(Wave11PhysAiAnimSaveNet_AnimOverrideDuplicateMaskAppliedOnce)
{
    W11Anim::CheckDuplicateMask(Spark::Animation::BlendMode::Override);
}

TEST(Wave11PhysAiAnimSaveNet_AnimAdditiveDuplicateMaskAppliedOnce)
{
    W11Anim::CheckDuplicateMask(Spark::Animation::BlendMode::Additive);
}

TEST(Wave11PhysAiAnimSaveNet_AnimSelfTransitionDoesNotResetPlayback)
{
    auto machine = W11Anim::Machine();
    machine.AddTransition({"A", "A", 0.0f, {}});
    machine.Update(0.25f);
    EXPECT_EQ(machine.GetCurrentStateName(), std::string("A"));
    EXPECT_NEAR(machine.GetCurrentPlaybackTime(), 0.25f, W11Anim::eps);
    EXPECT_FALSE(machine.IsTransitioning());
}

TEST(Wave11PhysAiAnimSaveNet_AnimWildcardSelfDoesNotBlockNextTransition)
{
    auto machine = W11Anim::Machine();
    machine.AddTransition({"*", "A", 0.0f, {}});
    machine.AddTransition({"A", "B", 0.0f, {}});
    machine.Update(0.25f);
    EXPECT_EQ(machine.GetCurrentStateName(), std::string("B"));
}

TEST(Wave11PhysAiAnimSaveNet_AnimMissingTargetDoesNotBlockValidEdge)
{
    auto machine = W11Anim::Machine();
    machine.AddTransition({"A", "missing", 0.0f, {}});
    machine.AddTransition({"A", "B", 0.0f, {}});
    machine.Update(0.25f);
    EXPECT_EQ(machine.GetCurrentStateName(), std::string("B"));
}

TEST(Wave11PhysAiAnimSaveNet_AnimInstantCycleFiresOneEdgePerTick)
{
    auto machine = W11Anim::Machine();
    int predicates = 0;
    machine.AddTransition({"A", "B", 0.0f, [&predicates]()
                           {
                               ++predicates;
                               return true;
                           }});
    machine.AddTransition({"B", "A", 0.0f, [&predicates]()
                           {
                               ++predicates;
                               return true;
                           }});
    for (int tick = 0; tick < 20; ++tick)
    {
        machine.Update(0.01f);
        EXPECT_EQ(predicates, tick + 1);
        EXPECT_EQ(machine.GetCurrentStateName(), std::string((tick % 2 == 0) ? "B" : "A"));
    }
}

TEST(Wave11PhysAiAnimSaveNet_AnimInstantChainYieldsAtEachEdge)
{
    auto machine = W11Anim::Machine();
    machine.AddTransition({"A", "B", 0.0f, {}});
    machine.AddTransition({"B", "C", 0.0f, {}});
    machine.Update(0.0f);
    EXPECT_EQ(machine.GetCurrentStateName(), std::string("B"));
    machine.Update(0.0f);
    EXPECT_EQ(machine.GetCurrentStateName(), std::string("C"));
}

TEST(Wave11PhysAiAnimSaveNet_AnimCrossfadeCompletionYieldsBeforeNextEdge)
{
    auto machine = W11Anim::Machine();
    machine.AddTransition({"A", "B", 0.1f, {}});
    machine.AddTransition({"B", "C", 0.0f, {}});
    machine.Update(0.01f);
    EXPECT_TRUE(machine.IsTransitioning());
    machine.Update(0.1f);
    EXPECT_EQ(machine.GetCurrentStateName(), std::string("B"));
    EXPECT_FALSE(machine.IsTransitioning());
    machine.Update(0.0f);
    EXPECT_EQ(machine.GetCurrentStateName(), std::string("C"));
}

TEST(Wave11PhysAiAnimSaveNet_AnimMissingDefaultCannotPoisonEntryState)
{
    Spark::Animation::AnimationStateMachine machine;
    machine.SetDefaultState("missing");
    machine.Update(0.1f);
    EXPECT_TRUE(machine.GetCurrentStateName().empty());
    machine.AddState({"A", "w11_a", 1.0f, true});
    machine.Update(0.1f);
    EXPECT_EQ(machine.GetCurrentStateName(), std::string("A"));
    EXPECT_NEAR(machine.GetCurrentPlaybackTime(), 0.1f, W11Anim::eps);
}

TEST(Wave11PhysAiAnimSaveNet_AnimNonfiniteDurationRemainsInstantAndBounded)
{
    auto machine = W11Anim::Machine();
    machine.AddTransition({"A", "B", std::numeric_limits<float>::infinity(), {}});
    machine.AddTransition({"B", "A", 0.0f, {}});
    machine.Update(0.1f);
    EXPECT_EQ(machine.GetCurrentStateName(), std::string("B"));
    EXPECT_FALSE(machine.IsTransitioning());
    EXPECT_TRUE(std::isfinite(machine.GetBlendFactor()));
}

namespace
{
    // Version 3 uses the same records without a checksum. Corruptions below must
    // reach the count and string checks, even when the envelope itself is valid.
    struct Wave11Save
    {
        std::vector<uint8_t> bytes;
        size_t records = 0;

        Wave11Save()
        {
            Spark::SaveData data;
            data.entities.push_back({0, "e", {{"Transform", {{"px", "123"}}}}});
            data.customState.emplace("k", "v");
            std::string image;
            ASSERT_TRUE(Spark::EncodeSaveFileBytes(data, image));
            ASSERT_TRUE(image.size() > 16);
            bytes.assign(image.begin(), image.end() - 4);
            bytes[4] = 3;
            uint32_t metadataLength = 0;
            std::memcpy(&metadataLength, bytes.data() + 8, sizeof(metadataLength));
            records = 12 + static_cast<size_t>(metadataLength);
            ASSERT_TRUE(records + 41 == bytes.size());
        }

        void ExpectInvalid() const
        {
            Spark::SaveData live;
            live.metadata.saveName = "original";
            live.entities.push_back({87, "survivor", {}});
            live.customState.emplace("guard", "original");
            EXPECT_FALSE(Spark::DecodeSaveFileBytes(bytes, "wave11", live));
            EXPECT_EQ(live.metadata.saveName, std::string("original"));
            ASSERT_EQ(live.entities.size(), size_t{1});
            EXPECT_EQ(live.entities.front().entityID, 87u);
            EXPECT_EQ(live.customState.at("guard"), std::string("original"));
        }
    };
} // namespace

TEST(Wave11PhysAiAnimSaveNet_SaveValidNestedRecordsMigrate)
{
    Wave11Save fixture;
    Spark::SaveData loaded;
    ASSERT_TRUE(Spark::DecodeSaveFileBytes(fixture.bytes, "wave11", loaded));
    EXPECT_EQ(loaded.metadata.version, Spark::kCurrentSaveVersion);
    ASSERT_EQ(loaded.entities.size(), size_t{1});
    ASSERT_EQ(loaded.entities[0].components.size(), size_t{1});
    EXPECT_EQ(loaded.entities[0].components[0].properties.at("px"), std::string("123"));
    EXPECT_EQ(loaded.customState.at("k"), std::string("v"));
}

TEST(Wave11PhysAiAnimSaveNet_SaveTruncatedRecordTailsNeverCommit)
{
    Wave11Save fixture;
    while (fixture.bytes.size() > fixture.records)
    {
        fixture.bytes.pop_back();
        fixture.ExpectInvalid();
    }
}

TEST(Wave11PhysAiAnimSaveNet_SaveEntityCountWithinCapMustFitWire)
{
    Wave11Save fixture;
    fixture.bytes[fixture.records + 2] = 1;
    fixture.ExpectInvalid();
}

TEST(Wave11PhysAiAnimSaveNet_SaveComponentCountMustLeaveCustomStateTail)
{
    Wave11Save fixture;
    fixture.bytes[fixture.records + 7] = 8;
    fixture.ExpectInvalid();
}

TEST(Wave11PhysAiAnimSaveNet_SavePropertyCountCheckedBeforeReading)
{
    Wave11Save fixture;
    fixture.bytes[fixture.records + 20] = 0xff;
    fixture.ExpectInvalid();
}

TEST(Wave11PhysAiAnimSaveNet_SaveLengthsCannotConsumeRemainingHeaders)
{
    for (size_t field : {4u, 9u, 22u, 26u, 35u, 38u})
    {
        Wave11Save fixture;
        ASSERT_TRUE(fixture.records + field + 1 < fixture.bytes.size());
        fixture.bytes[fixture.records + field + 1] = 0xff;
        fixture.ExpectInvalid();
    }
}

TEST(Wave11PhysAiAnimSaveNet_SaveCustomCountWithinCapMustFitWire)
{
    Wave11Save fixture;
    fixture.bytes[fixture.records + 33] = 1;
    fixture.ExpectInvalid();
}

TEST(Wave11PhysAiAnimSaveNet_SaveNonfiniteTransformRejectedBeforeCommit)
{
    for (const char* text : {"nan", "inf", "1e9"})
    {
        Wave11Save fixture;
        std::memcpy(fixture.bytes.data() + fixture.records + 28, text, 3);
        if (text[0] == '1')
        {
            Spark::SaveData data;
            EXPECT_TRUE(Spark::DecodeSaveFileBytes(fixture.bytes, "wave11", data));
        }
        else
        {
            fixture.ExpectInvalid();
        }
    }
}

TEST(Wave11PhysAiAnimSaveNet_SaveRejectsNonfiniteAxisWithoutReplacingBytes)
{
    for (const char* key : {"px", "py", "pz", "rx", "ry", "rz", "sx", "sy", "sz"})
    {
        Spark::SaveData data;
        data.entities.push_back({0, "hero", {{"Transform", {{key, "-inf"}}}}});
        std::string image = "original";
        EXPECT_FALSE(Spark::EncodeSaveFileBytes(data, image));
        EXPECT_EQ(image, std::string("original"));
    }
}

TEST(Wave11PhysAiAnimSaveNet_SaveWorldRejectsNonfiniteTransformBeforeRetirement)
{
    ::World world;
    const auto hero = world.CreateEntity("hero");
    world.AddComponent<Transform>(hero).position.x = 42.0f;
    Spark::SaveData data;
    data.entities.push_back({0, "replacement", {{"Transform", {{"sx", "nan"}}}}});
    EXPECT_FALSE(Spark::SaveSystem::GetInstance().DeserializeWorld(data, world));
    const auto* transform = world.GetComponent<Transform>(hero);
    ASSERT_TRUE(transform != nullptr);
    EXPECT_NEAR(transform->position.x, 42.0f, 0.0001f);
}

TEST(Wave11PhysAiAnimSaveNet_SaveMaximumValueRoundTripsWithChecksum)
{
    Spark::SaveData source;
    source.customState["key"].assign(65535, 'a');
    std::string encoded;
    ASSERT_TRUE(Spark::EncodeSaveFileBytes(source, encoded));
    Spark::SaveData target;
    ASSERT_TRUE(Spark::DecodeSaveFileBytes({encoded.begin(), encoded.end()}, "wave11", target));
    EXPECT_TRUE(target.customState == source.customState);
}

namespace
{
    struct Wave11ReplayFile
    {
        std::filesystem::path dir;
        std::filesystem::path file;
        std::string name;
        std::vector<uint8_t> bytes;

        Wave11ReplayFile()
        {
            const auto tick = std::chrono::steady_clock::now().time_since_epoch().count();
            dir = std::filesystem::temp_directory_path() / ("spark_w11_replay_" + std::to_string(tick));
            ASSERT_TRUE(std::filesystem::create_directory(dir));
            file = dir / "sample.replay";
            const auto utf8 = file.u8string();
            name.assign(utf8.begin(), utf8.end());
            Spark::ReplaySystem replay;
            replay.StartRecording();
            replay.RecordFrame({Spark::ReplayEntityState{}}, 0.0f);
            Spark::ReplayEvent event;
            event.timestamp = 1.0f;
            event.type = "hit";
            event.data = "payload";
            replay.RecordEvent(event);
            replay.StopRecording();
            ASSERT_TRUE(replay.SaveToFile(name));
            std::ifstream input(file, std::ios::binary);
            bytes.assign(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
            ASSERT_TRUE(bytes.size() == 138);
        }

        ~Wave11ReplayFile()
        {
            std::error_code ec;
            std::filesystem::remove(file, ec);
            std::filesystem::remove(dir, ec);
        }

        void ExpectRejected() const
        {
            Spark::ReplaySystem live;
            live.StartRecording();
            live.RecordFrame({}, 0.0f);
            live.RecordFrame({}, 3.0f);
            live.StartPlayback();
            live.SeekTo(2.0f);
            std::ofstream output(file, std::ios::binary | std::ios::trunc);
            output.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
            output.close();
            ASSERT_TRUE(output.good());
            EXPECT_FALSE(live.LoadFromFile(name));
            EXPECT_EQ(live.GetFrameCount(), size_t{2});
            EXPECT_NEAR(live.GetDuration(), 3.0f, 0.0001f);
            EXPECT_NEAR(live.GetPlaybackTime(), 2.0f, 0.0001f);
            EXPECT_TRUE(live.GetPlaybackState() == Spark::PlaybackState::Playing);
        }
    };
} // namespace

TEST(Wave11PhysAiAnimSaveNet_ReplayNegativeFirstTimestampRejected)
{
    Wave11ReplayFile sample;
    const float negative = -0.5f;
    std::memcpy(sample.bytes.data() + 24, &negative, sizeof(negative));
    sample.ExpectRejected();
}

TEST(Wave11PhysAiAnimSaveNet_ReplayNonfiniteEntityDoesNotChangePlayback)
{
    Wave11ReplayFile sample;
    const float invalid = std::numeric_limits<float>::infinity();
    std::memcpy(sample.bytes.data() + 40, &invalid, sizeof(invalid));
    sample.ExpectRejected();
}

TEST(Wave11PhysAiAnimSaveNet_ReplayEntityCountMustLeaveEventCount)
{
    Wave11ReplayFile sample;
    sample.bytes.resize(92);
    sample.ExpectRejected();
}

TEST(Wave11PhysAiAnimSaveNet_ReplayEventCountCannotExceedTail)
{
    Wave11ReplayFile sample;
    sample.bytes[92] = 0xff;
    sample.ExpectRejected();
}

TEST(Wave11PhysAiAnimSaveNet_ReplayEventNameMustLeaveFixedFields)
{
    Wave11ReplayFile sample;
    sample.bytes[100] = 20;
    sample.ExpectRejected();
}

TEST(Wave11PhysAiAnimSaveNet_ReplayTruncatedLastEventPreservesPlayback)
{
    Wave11ReplayFile sample;
    sample.bytes.pop_back();
    sample.ExpectRejected();
}

TEST(Wave11PhysAiAnimSaveNet_ReplaySeekClampsAndIgnoresNaN)
{
    Wave11ReplayFile sample;
    Spark::ReplaySystem replay;
    ASSERT_TRUE(replay.LoadFromFile(sample.name));
    replay.SeekTo(9.0f);
    EXPECT_NEAR(replay.GetPlaybackTime(), 1.0f, 0.0001f);
    replay.SeekTo(std::numeric_limits<float>::quiet_NaN());
    EXPECT_NEAR(replay.GetPlaybackTime(), 1.0f, 0.0001f);
    replay.SeekTo(-1.0f);
    EXPECT_NEAR(replay.GetPlaybackTime(), 0.0f, 0.0001f);
}

TEST(Wave11PhysAiAnimSaveNet_ReplayOppositeExtremeSamplesRemainFinite)
{
    Spark::ReplaySystem replay;
    Spark::ReplayEntityState entity;
    replay.StartRecording();
    entity.position.x = entity.health = (std::numeric_limits<float>::max)();
    replay.RecordFrame({entity}, 0);
    entity.position.x = entity.health = -entity.health;
    replay.RecordFrame({entity}, 2);
    replay.StopRecording();
    const auto frame = replay.SampleInterpolatedFrame(1);
    ASSERT_TRUE(frame.has_value());
    ASSERT_EQ(frame->entities.size(), size_t{1});
    EXPECT_NEAR(frame->entities[0].position.x, 0.0f, 0.01f);
    EXPECT_NEAR(frame->entities[0].health, 0.0f, 0.01f);
}

#ifdef SPARK_TEST_HAS_NETWORKING
namespace
{
    struct Wave11Delta
    {
        Spark::Net::DeltaSnapshotManager& manager = Spark::Net::DeltaSnapshotManager::GetInstance();
        static constexpr uint32_t peer = 617;
        static constexpr uint32_t entity = 602;
        uint32_t sequence = 777;
        std::vector<Spark::Net::FieldSnapshot> fields{{7, {9}}};
        std::vector<uint8_t> packet;

        Wave11Delta()
        {
            manager.RegisterConnection(peer);
            manager.RecordEntityState(entity, {{0, {1, 2}}, {1, {}}});
            packet = manager.BuildDeltaPacket(peer, entity);
            ASSERT_EQ(packet.size(), size_t{18});
        }

        ~Wave11Delta() { manager.Shutdown(); }

        void Reject(const std::vector<uint8_t>& record)
        {
            EXPECT_FALSE(manager.GetPendingFields(peer, entity, 2, record, sequence, fields));
            EXPECT_EQ(sequence, 777u);
            ASSERT_EQ(fields.size(), size_t{1});
            EXPECT_EQ(fields.front().fieldIndex, uint8_t{7});
        }
    };
} // namespace

TEST(Wave11PhysAiAnimSaveNet_DeltaUnknownSequencePreservesPending)
{
    Wave11Delta d;
    auto wrong = d.packet;
    wrong[4] = 2;
    d.Reject(wrong);
    d.manager.AcknowledgeSequence(d.peer, 2);
    EXPECT_EQ(d.manager.GetPendingDeltaCount(d.peer), size_t{1});
    ASSERT_TRUE(d.manager.GetPendingFields(d.peer, d.entity, 2, d.packet, d.sequence, d.fields));
    EXPECT_EQ(d.sequence, 1u);
    ASSERT_EQ(d.fields.size(), size_t{2});
    EXPECT_TRUE(d.fields.back().serializedValue.empty());
}

TEST(Wave11PhysAiAnimSaveNet_DeltaRetiredSequenceCannotDecodeAgain)
{
    Wave11Delta d;
    d.manager.AcknowledgeSequence(d.peer, 1);
    d.Reject(d.packet);
    EXPECT_TRUE(d.manager.BuildDeltaPacket(d.peer, d.entity).empty());
}

TEST(Wave11PhysAiAnimSaveNet_DeltaEvictionDoesNotAcceptStaleAck)
{
    Wave11Delta d;
    for (size_t i = 0; i < d.manager.kMaxPendingDeltasPerConnection; ++i)
    {
        ASSERT_FALSE(d.manager.BuildDeltaPacket(d.peer, d.entity).empty());
    }
    d.Reject(d.packet);
    d.manager.AcknowledgeSequence(d.peer, 1);
    EXPECT_EQ(d.manager.GetPendingDeltaCount(d.peer), d.manager.kMaxPendingDeltasPerConnection);
    EXPECT_FALSE(d.manager.BuildDeltaPacket(d.peer, d.entity).empty());
}

TEST(Wave11PhysAiAnimSaveNet_DeltaEveryTruncationRejects)
{
    Wave11Delta d;
    while (!d.packet.empty())
    {
        d.packet.pop_back();
        d.Reject(d.packet);
    }
}

TEST(Wave11PhysAiAnimSaveNet_DeltaRejectsWrongEntityCountLengthAndValue)
{
    Wave11Delta d;
    for (size_t index : {0u, 8u, 10u, 11u, 13u, 15u})
    {
        auto corrupt = d.packet;
        corrupt[index] ^= 0xffu;
        d.Reject(corrupt);
    }
    d.packet.push_back(0);
    d.Reject(d.packet);
}

TEST(Wave11PhysAiAnimSaveNet_DeltaSchemaAndPeerMustMatch)
{
    Wave11Delta d;
    EXPECT_FALSE(d.manager.GetPendingFields(d.peer, d.entity, 1, d.packet, d.sequence, d.fields));
    EXPECT_FALSE(d.manager.GetPendingFields(d.peer + 1, d.entity, 2, d.packet, d.sequence, d.fields));
    EXPECT_EQ(d.sequence, 777u);
}

TEST(Wave11PhysAiAnimSaveNet_DeltaDuplicateIndexCannotOverwriteBaseline)
{
    Wave11Delta d;
    d.manager.AcknowledgeSequence(d.peer, 1);
    EXPECT_FALSE(d.manager.RecordEntityState(d.entity, {{0, {7}}, {0, {8}}}));
    EXPECT_TRUE(d.manager.BuildDeltaPacket(d.peer, d.entity).empty());
}

TEST(Wave11PhysAiAnimSaveNet_DeltaOversizedValueCannotPublishPartialState)
{
    Wave11Delta d;
    d.manager.AcknowledgeSequence(d.peer, 1);
    EXPECT_FALSE(d.manager.RecordEntityState(d.entity, {{0, {4}}, {1, std::vector<uint8_t>(65536)}}));
    EXPECT_TRUE(d.manager.BuildDeltaPacket(d.peer, d.entity).empty());
    EXPECT_EQ(d.manager.GetPendingDeltaCount(d.peer), size_t{0});
}

TEST(Wave11PhysAiAnimSaveNet_EntityCursorWrapRejected)
{
    Spark::Net::EntityReplicator replicator;
    size_t offset = (std::numeric_limits<size_t>::max)() - 1;
    EXPECT_FALSE(replicator.ProcessIncoming(std::vector<uint8_t>(16), offset));
    EXPECT_EQ(offset, (std::numeric_limits<size_t>::max)() - 1);
}

TEST(Wave11PhysAiAnimSaveNet_EntityMaskCheckedBeforeCallbacks)
{
    Spark::Net::ReplicatedFieldSet schema;
    schema.RegisterField(0, Spark::Net::FieldVisibility::Public);
    Spark::Net::EntityReplicator replicator;
    size_t calls = 0;
    replicator.RegisterEntity(1, schema, {}, [&](uint8_t, const auto&, size_t) { return ++calls; });
    std::vector<uint8_t> bytes(14);
    bytes[0] = 1;
    bytes[4] = 3;
    size_t offset = 0;
    EXPECT_FALSE(replicator.ProcessIncoming(bytes, offset));
    EXPECT_EQ(offset, size_t{0});
    EXPECT_EQ(calls, size_t{0});
}

TEST(Wave11PhysAiAnimSaveNet_EntityDeserializerCannotOverflowCursor)
{
    Spark::Net::ReplicatedFieldSet schema;
    schema.RegisterField(0, Spark::Net::FieldVisibility::Public);
    Spark::Net::EntityReplicator replicator;
    replicator.RegisterEntity(1, schema, {},
                              [](uint8_t, const auto&, size_t) { return (std::numeric_limits<size_t>::max)(); });
    std::vector<uint8_t> bytes(13);
    bytes[0] = bytes[4] = 1;
    size_t offset = 0;
    EXPECT_FALSE(replicator.ProcessIncoming(bytes, offset));
    EXPECT_EQ(offset, size_t{0});
}

TEST(Wave11PhysAiAnimSaveNet_PredictionDuplicateAckCannotChangePosition)
{
    Spark::ClientPrediction prediction;
    Spark::Net::PredictionAckWindow window(prediction);
    Spark::PredictedState state;
    state.lastProcessedInput = prediction.RecordInput({});
    state.position.x = 12;
    ASSERT_TRUE(window.TryReconcile(state, 0.02f));
    state.position.x = 44;
    EXPECT_FALSE(window.TryReconcile(state, 0.02f));
    EXPECT_NEAR(prediction.GetState().position.x, 12.0f, 0.001f);
}

TEST(Wave11PhysAiAnimSaveNet_PredictionFirstAckMustCoverEvictedInputs)
{
    Spark::ClientPrediction prediction;
    Spark::Net::PredictionAckWindow window(prediction);
    prediction.SetMaxPendingInputs(2);
    Spark::PredictedInput input;
    input.moveDirection.x = 1;
    for (int i = 0; i < 4; ++i)
    {
        prediction.RecordInput(input);
    }
    Spark::PredictedState state;
    state.position.x = 7.0f;
    state.lastProcessedInput = 1;
    EXPECT_FALSE(window.TryReconcile(state, 0.1f));
    EXPECT_EQ(prediction.GetPendingInputCount(), size_t{2});
    EXPECT_NEAR(prediction.GetState().position.x, 0.0f, 0.00001f);
    state.lastProcessedInput = 2;
    ASSERT_TRUE(window.TryReconcile(state, 0.1f));
    EXPECT_NEAR(prediction.GetState().position.x, 8.0f, 0.00001f);
}

TEST(Wave11PhysAiAnimSaveNet_PredictionOldAndFutureAcksPreserveRing)
{
    Spark::ClientPrediction prediction;
    Spark::Net::PredictionAckWindow window(prediction);
    prediction.SetMaxPendingInputs(2);
    for (int i = 0; i < 4; ++i)
    {
        prediction.RecordInput({});
    }
    Spark::PredictedState state;
    state.lastProcessedInput = 3;
    ASSERT_TRUE(window.TryReconcile(state, 0.02f));
    for (uint32_t ack : {2u, 5u, 0u})
    {
        state.lastProcessedInput = ack;
        EXPECT_FALSE(window.TryReconcile(state, 0.02f));
        EXPECT_EQ(prediction.GetPendingInputCount(), size_t{1});
    }
    state.lastProcessedInput = 4;
    EXPECT_TRUE(window.TryReconcile(state, 0.02f));
    EXPECT_EQ(prediction.GetPendingInputCount(), size_t{0});
}

TEST(Wave11PhysAiAnimSaveNet_PredictionNonfiniteCorrectionDoesNotRetireInput)
{
    Spark::ClientPrediction prediction;
    Spark::Net::PredictionAckWindow window(prediction);
    Spark::PredictedState state;
    state.lastProcessedInput = prediction.RecordInput({});
    for (float* value : {&state.position.y, &state.velocity.z, &state.pitch, &state.yaw})
    {
        *value = std::numeric_limits<float>::infinity();
        EXPECT_FALSE(window.TryReconcile(state, 0.02f));
        EXPECT_EQ(prediction.GetPendingInputCount(), size_t{1});
        *value = 0;
    }
    EXPECT_FALSE(window.TryReconcile(state, std::numeric_limits<float>::quiet_NaN()));
    EXPECT_TRUE(window.TryReconcile(state, 0.02f));
}

TEST(Wave11PhysAiAnimSaveNet_PredictionFirstZeroAckReplaysOnce)
{
    Spark::ClientPrediction prediction;
    Spark::Net::PredictionAckWindow window(prediction);
    Spark::PredictedInput input;
    input.moveDirection.x = 1;
    input.simulationDeltaTime = 0.25f;
    prediction.RecordInput(input);
    EXPECT_TRUE(window.TryReconcile({}, 0.02f));
    EXPECT_FALSE(window.TryReconcile({}, 0.02f));
    EXPECT_NEAR(prediction.GetState().position.x, 1.25f, 0.001f);
}

TEST(Wave11PhysAiAnimSaveNet_InterpolationDuplicateZeroTimestampReplacesInPlace)
{
    Spark::Net::NetworkInterpolationBuffer buffer;
    buffer.AddSnapshot({{1, 0, 0}, {0, 0, 0, 1}, 0});
    buffer.AddSnapshot({{3, 0, 0}, {0, 0, 0, 1}, 0});
    EXPECT_EQ(buffer.GetSnapshotCount(), size_t{1});
    EXPECT_NEAR(buffer.Sample(0).position.x, 3.0f, 0.001f);
}

TEST(Wave11PhysAiAnimSaveNet_InterpolationTinyIntervalAndAntipodes)
{
    Spark::Net::NetworkInterpolationBuffer buffer;
    buffer.SetInterpolationDelay(0);
    buffer.AddSnapshot({{0, 0, 0}, {0, 0, 0, 2}, 0});
    buffer.AddSnapshot({{4, 0, 0}, {0, 0, 0, -3}, 0.00002f});
    const auto sample = buffer.Sample(0.00001f);
    EXPECT_NEAR(sample.position.x, 2.0f, 0.001f);
    EXPECT_NEAR(std::abs(sample.rotation.w), 1.0f, 0.001f);
}

TEST(Wave11PhysAiAnimSaveNet_InterpolationInvalidReplacementLeavesNewest)
{
    Spark::Net::NetworkInterpolationBuffer buffer;
    const float nan = std::numeric_limits<float>::quiet_NaN();
    buffer.AddSnapshot({{5, 0, 0}, {0, 0, 0, 1}, 2});
    buffer.AddSnapshot({{nan, 0, 0}, {0, 0, 0, 1}, 2});
    buffer.AddSnapshot({{6, 0, 0}, {0, 0, 0, 0}, 3});
    buffer.AddSnapshot({{7, 0, 0}, {0, nan, 0, 1}, 4});
    EXPECT_EQ(buffer.GetSnapshotCount(), size_t{1});
    EXPECT_NEAR(buffer.Sample(20).position.x, 5.0f, 0.001f);
}

TEST(Wave11PhysAiAnimSaveNet_InterpolationStaleAfterRingWrap)
{
    Spark::Net::NetworkInterpolationBuffer buffer;
    for (int i = 0; i < 100; ++i)
    {
        const float value = static_cast<float>(i);
        buffer.AddSnapshot({{value, 0, 0}, {0, 0, 0, 1}, value});
    }
    buffer.AddSnapshot({{-2, 0, 0}, {0, 0, 0, 1}, 77});
    buffer.SetInterpolationDelay(0.25f);
    buffer.SetInterpolationDelay(std::numeric_limits<float>::quiet_NaN());
    EXPECT_NEAR(buffer.Sample(99).position.x, 98.75f, 0.001f);
}

TEST(Wave11PhysAiAnimSaveNet_InterpolationOppositeExtremeTimestamps)
{
    Spark::Net::NetworkInterpolationBuffer buffer;
    buffer.SetInterpolationDelay(0);
    const float large = (std::numeric_limits<float>::max)();
    buffer.AddSnapshot({{-large, 0, 0}, {0, 0, 0, 1}, -large});
    buffer.AddSnapshot({{large, 0, 0}, {0, 0, 0, 1}, large});
    EXPECT_NEAR(buffer.Sample(0).position.x, 0.0f, 0.001f);
}

TEST(Wave11PhysAiAnimSaveNet_PacketValidatorRejectsInvalidTimestamp)
{
    Spark::Net::PacketValidator validator;
    Spark::Net::NetworkMessage message;
    message.type = Spark::Net::MessageType::DeltaAck;
    message.payload.resize(4);
    ASSERT_TRUE(validator.ValidatePacket(message, true, true).valid);
    message.timestamp = std::numeric_limits<float>::quiet_NaN();
    EXPECT_FALSE(validator.ValidatePacket(message, true, true).valid);
}
#endif
