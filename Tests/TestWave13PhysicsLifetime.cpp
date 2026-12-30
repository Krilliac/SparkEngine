// Test real Jolt ownership across clear, restart and coupled-constraint teardown.
#include "TestFramework.h"

#ifdef SPARK_TEST_HAS_PHYSICS
#include "Physics/PhysicsSystem.h"
#include "Physics/SoftBodyPhysics.h"
#include <Jolt/Jolt.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/Physics/Body/Body.h>
#include <Jolt/Physics/Body/BodyInterface.h>
#include <Jolt/Physics/Constraints/RackAndPinionConstraint.h>

#include <cmath>
#include <cstdint>
#include <memory>

namespace
{
    SoftBodyDesc ClothTriangle()
    {
        SoftBodyDesc desc;
        desc.vertices = {{{0.f, 0.f, 0.f}, 1.f}, {{2.f, 0.f, 0.f}, 1.f}, {{0.f, 3.f, 0.f}, 1.f}};
        desc.triangles = {0, 1, 2};
        desc.edges = {{0, 1, 0.f}, {1, 2, 0.f}, {2, 0, 0.f}};
        return desc;
    }

    std::shared_ptr<PhysicsBody> MakeJointBody(PhysicsSystem& physics, const char* name, DirectX::XMFLOAT3 p,
                                               bool fixed = false)
    {
        PhysicsBodyDesc desc;
        desc.name = name;
        desc.position = p;
        desc.type = fixed ? PhysicsBodyType::Static : PhysicsBodyType::Dynamic;
        desc.mass = fixed ? 0.f : 1.f;
        desc.gravityFactor = 0.f;
        return physics.CreateBody(desc);
    }
} // namespace

TEST(Wave13PhysicsLifetime_SoftBodiesDetachOnClearAndUnregisterOnDestruction)
{
    auto physics = std::make_unique<PhysicsSystem>();
    ASSERT_TRUE(SUCCEEDED(physics->Initialize()));
    auto* world = physics->GetJoltSystem();
    ASSERT_TRUE(world != nullptr);
    auto first = physics->CreateSoftBody(ClothTriangle());
    auto second = std::make_unique<SoftBody>(physics.get(), ClothTriangle());
    ASSERT_TRUE(first && second);
    ASSERT_EQ(world->GetNumBodies(), 2u);
    first.reset();
    ASSERT_EQ(world->GetNumBodies(), 1u);
    physics->RemoveAllBodies();
    EXPECT_EQ(world->GetNumBodies(), 0u);
    EXPECT_EQ(second->GetJoltBodyID(), UINT32_MAX);
    auto replacement = physics->CreateSoftBody(ClothTriangle());
    ASSERT_TRUE(replacement && replacement->GetJoltBodyID() != UINT32_MAX);
    second->SetPinnedVertexPosition(0, {7.f, 8.f, 9.f});
    second.reset();
    EXPECT_EQ(world->GetNumBodies(), 1u);
    physics->RemoveAllBodies();
    EXPECT_EQ(replacement->GetJoltBodyID(), UINT32_MAX);
    EXPECT_EQ(world->GetNumBodies(), 0u);
}

TEST(Wave13PhysicsLifetime_SoftHandleCannotRemoveAReusedIdOrAccessDeadOwner)
{
    auto physics = std::make_unique<PhysicsSystem>();
    ASSERT_TRUE(SUCCEEDED(physics->Initialize()));
    auto old = physics->CreateSoftBody(ClothTriangle());
    ASSERT_TRUE(old && old->GetJoltBodyID() != UINT32_MAX);
    const auto firstId = old->GetJoltBodyID();
    physics->Shutdown();
    ASSERT_EQ(old->GetJoltBodyID(), UINT32_MAX);
    ASSERT_TRUE(SUCCEEDED(physics->Initialize()));
    auto replacement = MakeJointBody(*physics, "replacement", {4.f, 0.f, 0.f});
    ASSERT_TRUE(replacement != nullptr);
    ASSERT_EQ(replacement->GetJoltBodyID(), firstId);
    old->PinVertex(0);
    old.reset();
    ASSERT_TRUE(physics->GetJoltSystem()->GetBodyInterface().IsAdded(JPH::BodyID(firstId)));
    auto survivor = physics->CreateSoftBody(ClothTriangle());
    ASSERT_TRUE(survivor && survivor->GetJoltBodyID() != UINT32_MAX);
    auto invalidDesc = ClothTriangle();
    invalidDesc.edges.front().vertex0 = 99;
    auto invalid = physics->CreateSoftBody(invalidDesc);
    ASSERT_TRUE(invalid && invalid->GetJoltBodyID() == UINT32_MAX);
    physics.reset();
    ASSERT_EQ(survivor->GetJoltBodyID(), UINT32_MAX);
    survivor->ApplyWindForce({1.f, 0.f, 0.f}, 1.f);
    EXPECT_EQ(survivor->GetVertexPosition(1).x, 0.f);
    EXPECT_EQ(invalid->GetVertexPosition(1).x, 0.f);
}

TEST(Wave13PhysicsLifetime_RackDrivesAlongSliderAndDropsWithSupport)
{
    auto physics = std::make_unique<PhysicsSystem>();
    ASSERT_TRUE(SUCCEEDED(physics->Initialize()));
    const DirectX::XMFLOAT3 rackPos{-4.f, 0.f, 0.f}, pinionPos{4.f, 0.f, 0.f}, up{0.f, 1.f, 0.f};
    const auto rack = MakeJointBody(*physics, "rack", rackPos);
    const auto pinion = MakeJointBody(*physics, "pinion", pinionPos);
    const auto support = MakeJointBody(*physics, "bearing", {0.f, -6.f, 0.f}, true);
    ASSERT_TRUE(rack && pinion && support);
    const auto frame = DirectX::XMMatrixTranslation(rackPos.x, rackPos.y, rackPos.z);
    const auto slider = physics->CreateSliderConstraint(support, rack, frame, frame);
    const auto hinge = physics->CreateHingeConstraint(support, pinion, pinionPos, pinionPos, up, up);
    ASSERT_TRUE(slider && hinge);
    EXPECT_FALSE(physics->CreateRackAndPinionConstraint(pinion, rack, slider, hinge));
    EXPECT_FALSE(physics->CreateRackAndPinionConstraint(support, pinion, slider, hinge));
    EXPECT_FALSE(physics->CreateRackAndPinionConstraint(rack, pinion, slider, hinge, 0.f));
    const auto joint = physics->CreateRackAndPinionConstraint(rack, pinion, slider, hinge, .5f);
    ASSERT_TRUE(joint && joint->GetJoltConstraint());
    const auto* coupling = static_cast<const JPH::RackAndPinionConstraint*>(joint->GetJoltConstraint());
    EXPECT_EQ(coupling->GetBody1()->GetID().GetIndexAndSequenceNumber(), pinion->GetJoltBodyID());
    EXPECT_EQ(coupling->GetBody2()->GetID().GetIndexAndSequenceNumber(), rack->GetJoltBodyID());
    auto* world = physics->GetJoltSystem();
    auto& bodies = world->GetBodyInterface();
    const JPH::BodyID wheelId(pinion->GetJoltBodyID()), rackId(rack->GetJoltBodyID());
    bodies.SetAngularVelocity(wheelId, JPH::Vec3(0.f, 2.f, 0.f));
    ASSERT_EQ(physics->StepFixed(1), 1u);
    const float omega = bodies.GetAngularVelocity(wheelId).GetY();
    EXPECT_TRUE(std::abs(omega) > .01f);
    EXPECT_NEAR(bodies.GetLinearVelocity(rackId).GetX(), .5f * omega, .002f);
    physics->RemoveBody(support);
    EXPECT_TRUE(joint->GetJoltConstraint() == nullptr);
    EXPECT_TRUE(hinge->GetJoltConstraint() == nullptr);
    EXPECT_TRUE(slider->GetJoltConstraint() == nullptr);
    EXPECT_TRUE(world->GetConstraints().empty());
    EXPECT_EQ(physics->StepFixed(1), 1u);
}

TEST(Wave13PhysicsLifetime_RemovingHingeDropsOnlyItsDependentCouplings)
{
    auto physics = std::make_unique<PhysicsSystem>();
    ASSERT_TRUE(SUCCEEDED(physics->Initialize()));
    const DirectX::XMFLOAT3 a{-4.f, 0.f, 0.f}, b{4.f, 0.f, 0.f}, up{0.f, 1.f, 0.f};
    auto first = MakeJointBody(*physics, "first", a);
    auto second = MakeJointBody(*physics, "second", b);
    auto anchor = MakeJointBody(*physics, "anchor", {0.f, -6.f, 0.f}, true);
    ASSERT_TRUE(first && second && anchor);
    auto hingeA = physics->CreateHingeConstraint(anchor, first, a, a, up, up);
    auto hingeB = physics->CreateHingeConstraint(second, anchor, b, b, up, up);
    ASSERT_TRUE(hingeA && hingeB);
    EXPECT_FALSE(physics->CreateGearConstraint(first, second, hingeB, hingeA));
    // Exercise ownership and dependency removal without changing Jolt's gear solver.
    auto gear = physics->CreateGearConstraint(first, second, hingeA, hingeB);
    ASSERT_TRUE(gear && gear->GetJoltConstraint());
    auto* world = physics->GetJoltSystem();
    const auto reusedId = first->GetJoltBodyID();
    auto foreign = std::make_shared<PhysicsBody>(PhysicsBodyDesc{}, reusedId);
    physics->RemoveBody(foreign);
    EXPECT_EQ(foreign->GetJoltBodyID(), reusedId);
    EXPECT_TRUE(world->GetBodyInterface().IsAdded(JPH::BodyID(reusedId)));
    EXPECT_TRUE(hingeA->GetJoltConstraint() != nullptr);
    EXPECT_TRUE(gear->GetJoltConstraint() != nullptr);
    EXPECT_EQ(world->GetConstraints().size(), 3u);
    physics->RemoveConstraint(hingeA);
    EXPECT_TRUE(gear->GetJoltConstraint() == nullptr);
    EXPECT_TRUE(hingeA->GetJoltConstraint() == nullptr);
    EXPECT_TRUE(hingeB->GetJoltConstraint() != nullptr);
    EXPECT_EQ(world->GetConstraints().size(), 1u);
    EXPECT_FALSE(physics->CreateGearConstraint(first, second, hingeA, hingeB));
    EXPECT_EQ(physics->StepFixed(1), 1u);
}
#endif
