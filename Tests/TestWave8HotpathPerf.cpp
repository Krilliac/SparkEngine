/**
 * @file TestWave8HotpathPerf.cpp
 * @brief Wave 8 regressions and performance invariants for ECS hot paths:
 *        Transform::GetLocalMatrix NaN/Inf sanitization, Transform::GetWorldMatrix
 *        destroyed-parent & cycle guards, PhysicsUpdateSystem zero-alloc sorted live-body
 *        scratch & dirty-hierarchy propagation (S4-CRIT-04 lifetime semantics),
 *        deltaTime/parameter sanitization across ECS 3D/2D systems & managers,
 *        ReactiveSystem persistent buffer reuse, RuntimePrefab stack lineage,
 *        and multi-thousand-entity deterministic update stability.
 */

#include "TestFramework.h"
#include "TestWarnings.h"

#include "Engine/ECS/Components.h"
#include "Engine/ECS/ReactiveSystem.h"
#include "Engine/ECS/RuntimePrefab.h"
#include "Engine/ECS/Systems/ECSystems.h"
#include "Engine/ECS/Systems/FixedTimestepPhysics.h"
#include "Engine/ECS/Systems/PhaseSystemManager.h"
#include "Engine/ECS/Systems/Systems2D.h"
#include "Physics/PhysicsBody.h"
#include "Physics/PhysicsSystem.h"

#include <chrono>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <string>
#include <vector>

namespace
{
    constexpr float kFixedDt = 1.0f / 60.0f;

    bool IsMatrixFinite(const DirectX::XMMATRIX& matrix)
    {
        DirectX::XMFLOAT4X4 m{};
        DirectX::XMStoreFloat4x4(&m, matrix);
        const float values[16] = {
            m._11, m._12, m._13, m._14, m._21, m._22, m._23, m._24,
            m._31, m._32, m._33, m._34, m._41, m._42, m._43, m._44,
        };
        for (float v : values)
        {
            if (!std::isfinite(v))
            {
                return false;
            }
        }
        return true;
    }

    DirectX::XMFLOAT4X4 ToFloat4x4(const DirectX::XMMATRIX& matrix)
    {
        DirectX::XMFLOAT4X4 out{};
        DirectX::XMStoreFloat4x4(&out, matrix);
        return out;
    }

    float MatrixBasisXLength(const DirectX::XMMATRIX& matrix)
    {
        const DirectX::XMFLOAT4X4 m = ToFloat4x4(matrix);
        return std::sqrt(m._11 * m._11 + m._12 * m._12 + m._13 * m._13);
    }

    class DeltaCaptureSystem final : public Spark::ECS::ISystem
    {
      public:
        explicit DeltaCaptureSystem(const char* name) : m_name(name) {}

        void Update(World& /*world*/, float deltaTime) override
        {
            m_lastDeltaTime = deltaTime;
            ++m_callCount;
        }

        const char* GetName() const override { return m_name; }

        float GetLastDeltaTime() const { return m_lastDeltaTime; }
        int GetCallCount() const { return m_callCount; }

      private:
        const char* m_name = "DeltaCaptureSystem";
        float m_lastDeltaTime = -1.0f;
        int m_callCount = 0;
    };

    class ReentrantReactiveProbe final : public Spark::ECS::ReactiveSystem<MeshRenderer>
    {
      public:
        void OnComponentChanged(World& world, EntityID /*entity*/, MeshRenderer& renderer,
                                Spark::ECS::ChangeType type) override
        {
            renderer.worldMatrixDirty = true;
            ++m_changedCount;
            if (m_spawnOnFirst && type == Spark::ECS::ChangeType::Constructed)
            {
                m_spawnOnFirst = false;
                const EntityID extra = world.CreateEntity("ReactiveSpawned");
                world.AddComponent<MeshRenderer>(extra);
            }
        }

        void OnComponentDestroyed(World& /*world*/, EntityID /*entity*/) override { ++m_destroyedCount; }

        const char* GetName() const override { return "ReentrantReactiveProbe"; }

        int m_changedCount = 0;
        int m_destroyedCount = 0;
        bool m_spawnOnFirst = true;
    };
} // namespace

// ============================================================================
// 1-4. Transform::GetWorldMatrix & GetLocalMatrix Safety & Cycle Guards
// ============================================================================

TEST(Wave8HotpathPerf_TransformWorldMatrixDestroyedParentFallsBackToLocal)
{
    World world;
    const EntityID parent = world.CreateEntity("DestroyedParent");
    auto& parentTf = world.AddComponent<Transform>(parent);
    parentTf.position = {100.0f, 200.0f, 300.0f};
    parentTf.scale = {5.0f, 5.0f, 5.0f};

    const EntityID child = world.CreateEntity("OrphanChild");
    auto& childTf = world.AddComponent<Transform>(child);
    childTf.position = {3.0f, 4.0f, 5.0f};
    childTf.scale = {2.0f, 2.0f, 2.0f};
    // Assign parent directly without SetParent so parent.children does not clear childTf.parent on destroy.
    childTf.parent = parent;

    world.DestroyEntity(parent);
    EXPECT_FALSE(world.GetRegistry().valid(parent));
    EXPECT_TRUE(childTf.parent == parent);

    const DirectX::XMMATRIX worldMtx = childTf.GetWorldMatrix(world.GetRegistry());
    const DirectX::XMMATRIX localMtx = childTf.GetLocalMatrix();
    ASSERT_TRUE(IsMatrixFinite(worldMtx));

    const DirectX::XMFLOAT4X4 w = ToFloat4x4(worldMtx);
    const DirectX::XMFLOAT4X4 l = ToFloat4x4(localMtx);
    EXPECT_NEAR(w._41, l._41, 1.0e-5f);
    EXPECT_NEAR(w._42, l._42, 1.0e-5f);
    EXPECT_NEAR(w._43, l._43, 1.0e-5f);
    EXPECT_NEAR(MatrixBasisXLength(worldMtx), 2.0f, 1.0e-5f);
}

TEST(Wave8HotpathPerf_TransformWorldMatrixSelfCycleBreaksImmediately)
{
    World world;
    const EntityID node = world.CreateEntity("SelfCycle");
    auto& tf = world.AddComponent<Transform>(node);
    tf.position = {1.0f, 2.0f, 3.0f};
    tf.scale = {2.0f, 2.0f, 2.0f};
    tf.parent = node;

    const DirectX::XMMATRIX worldMtx = tf.GetWorldMatrix(world.GetRegistry());
    ASSERT_TRUE(IsMatrixFinite(worldMtx));

    // Must break immediately without compounding scale^64 or even scale^2.
    EXPECT_NEAR(MatrixBasisXLength(worldMtx), 2.0f, 1.0e-4f);
    const DirectX::XMFLOAT4X4 w = ToFloat4x4(worldMtx);
    EXPECT_NEAR(w._41, 1.0f, 1.0e-4f);
    EXPECT_NEAR(w._42, 2.0f, 1.0e-4f);
    EXPECT_NEAR(w._43, 3.0f, 1.0e-4f);
}

TEST(Wave8HotpathPerf_TransformWorldMatrixTwoAndThreeNodeCyclesNoScaleExplosion)
{
    World world;
    const EntityID a = world.CreateEntity("CycleA");
    const EntityID b = world.CreateEntity("CycleB");
    const EntityID c = world.CreateEntity("CycleC");
    const EntityID d = world.CreateEntity("LassoD");

    auto& tfA = world.AddComponent<Transform>(a);
    auto& tfB = world.AddComponent<Transform>(b);
    auto& tfC = world.AddComponent<Transform>(c);
    auto& tfD = world.AddComponent<Transform>(d);

    tfA.scale = {2.0f, 2.0f, 2.0f};
    tfB.scale = {2.0f, 2.0f, 2.0f};
    tfC.scale = {2.0f, 2.0f, 2.0f};
    tfD.scale = {2.0f, 2.0f, 2.0f};

    // 2-node cycle: A -> B -> A
    tfA.parent = b;
    tfB.parent = a;
    const DirectX::XMMATRIX m2 = tfA.GetWorldMatrix(world.GetRegistry());
    ASSERT_TRUE(IsMatrixFinite(m2));
    EXPECT_NEAR(MatrixBasisXLength(m2), 4.0f, 1.0e-4f);

    // 3-node cycle: A -> B -> C -> A
    tfA.parent = b;
    tfB.parent = c;
    tfC.parent = a;
    const DirectX::XMMATRIX m3 = tfA.GetWorldMatrix(world.GetRegistry());
    ASSERT_TRUE(IsMatrixFinite(m3));
    EXPECT_NEAR(MatrixBasisXLength(m3), 8.0f, 1.0e-4f);

    // Lasso cycle (D not in cycle): D -> A -> B -> A
    tfA.parent = b;
    tfB.parent = a;
    tfD.parent = a;
    const DirectX::XMMATRIX mLasso = tfD.GetWorldMatrix(world.GetRegistry());
    ASSERT_TRUE(IsMatrixFinite(mLasso));
    EXPECT_NEAR(MatrixBasisXLength(mLasso), 8.0f, 1.0e-4f);
}

TEST(Wave8HotpathPerf_TransformLocalMatrixSanitizesNaNAndInf)
{
    const float nanVal = std::numeric_limits<float>::quiet_NaN();
    const float infVal = std::numeric_limits<float>::infinity();

    // Non-finite position falls back to {0, 0, 0} while preserving valid scale.
    {
        Transform tf;
        tf.position = {nanVal, 5.0f, 6.0f};
        tf.scale = {2.0f, 3.0f, 4.0f};
        const DirectX::XMMATRIX mtx = tf.GetLocalMatrix();
        ASSERT_TRUE(IsMatrixFinite(mtx));
        const DirectX::XMFLOAT4X4 m = ToFloat4x4(mtx);
        EXPECT_NEAR(m._41, 0.0f, 1.0e-5f);
        EXPECT_NEAR(m._42, 0.0f, 1.0e-5f);
        EXPECT_NEAR(m._43, 0.0f, 1.0e-5f);
        EXPECT_NEAR(m._11, 2.0f, 1.0e-5f);
        EXPECT_NEAR(m._22, 3.0f, 1.0e-5f);
        EXPECT_NEAR(m._33, 4.0f, 1.0e-5f);
    }

    // Non-finite rotation falls back to {0, 0, 0} while preserving valid position and scale.
    {
        Transform tf;
        tf.position = {7.0f, 8.0f, 9.0f};
        tf.rotation = {infVal, 45.0f, 0.0f};
        tf.scale = {2.0f, 2.0f, 2.0f};
        const DirectX::XMMATRIX mtx = tf.GetLocalMatrix();
        ASSERT_TRUE(IsMatrixFinite(mtx));
        const DirectX::XMFLOAT4X4 m = ToFloat4x4(mtx);
        EXPECT_NEAR(m._11, 2.0f, 1.0e-5f);
        EXPECT_NEAR(m._41, 7.0f, 1.0e-5f);
        EXPECT_NEAR(m._42, 8.0f, 1.0e-5f);
        EXPECT_NEAR(m._43, 9.0f, 1.0e-5f);
    }

    // Non-finite scale falls back to {1, 1, 1} while preserving valid position.
    {
        Transform tf;
        tf.position = {-3.0f, 2.0f, 1.0f};
        tf.scale = {-infVal, 2.0f, 2.0f};
        const DirectX::XMMATRIX mtx = tf.GetLocalMatrix();
        ASSERT_TRUE(IsMatrixFinite(mtx));
        const DirectX::XMFLOAT4X4 m = ToFloat4x4(mtx);
        EXPECT_NEAR(m._11, 1.0f, 1.0e-5f);
        EXPECT_NEAR(m._22, 1.0f, 1.0e-5f);
        EXPECT_NEAR(m._33, 1.0f, 1.0e-5f);
        EXPECT_NEAR(m._41, -3.0f, 1.0e-5f);
        EXPECT_NEAR(m._42, 2.0f, 1.0e-5f);
        EXPECT_NEAR(m._43, 1.0f, 1.0e-5f);
    }
}

// ============================================================================
// 5-10. PhysicsUpdateSystem Scratch Buffers, Dirty Hierarchy & S4-CRIT-04
// ============================================================================

TEST(Wave8HotpathPerf_PhysicsUpdateStandaloneSyncBeforeAndAfterStep)
{
    PhysicsSystem physics;
    ASSERT_TRUE(SUCCEEDED(physics.Initialize()));

    World world;
    const EntityID dynEnt = world.CreateEntity("Dynamic");
    auto& dynTf = world.AddComponent<Transform>(dynEnt);
    dynTf.position = {0.0f, 10.0f, 0.0f};
    RigidBodyComponent dynRb;
    dynRb.type = RigidBodyComponent::Type::Dynamic;
    dynRb.mass = 2.0f;
    world.AddComponent<RigidBodyComponent>(dynEnt, dynRb);

    const EntityID kinEnt = world.CreateEntity("Kinematic");
    auto& kinTf = world.AddComponent<Transform>(kinEnt);
    kinTf.position = {1.0f, 2.0f, 3.0f};
    RigidBodyComponent kinRb;
    kinRb.type = RigidBodyComponent::Type::Kinematic;
    world.AddComponent<RigidBodyComponent>(kinEnt, kinRb);

    const EntityID statEnt = world.CreateEntity("Static");
    auto& statTf = world.AddComponent<Transform>(statEnt);
    statTf.position = {-5.0f, 0.0f, -5.0f};
    RigidBodyComponent statRb;
    statRb.type = RigidBodyComponent::Type::Static;
    world.AddComponent<RigidBodyComponent>(statEnt, statRb);

    Spark::ECS::PhysicsUpdateSystem sys(Spark::NonNull<PhysicsSystem*>(&physics), kFixedDt);
    sys.SyncBeforeStep(world);
    sys.SyncAfterStep(world);

    ASSERT_EQ(physics.GetBodies().size(), 3u);
    auto* dynBody = world.GetComponent<RigidBodyComponent>(dynEnt)->physicsBodyHandle.As<PhysicsBody>();
    auto* kinBody = world.GetComponent<RigidBodyComponent>(kinEnt)->physicsBodyHandle.As<PhysicsBody>();
    ASSERT_TRUE(dynBody != nullptr);
    ASSERT_TRUE(kinBody != nullptr);

    const size_t warmedCap = sys.GetLiveBodiesScratchCapacity();
    EXPECT_GE(warmedCap, 3u);

    // Move kinematic ECS transform and dynamic physics body, verify standalone SyncBeforeStep/SyncAfterStep.
    for (int frame = 0; frame < 20; ++frame)
    {
        kinTf.position.x = 1.0f + static_cast<float>(frame + 1);
        sys.SyncBeforeStep(world);
        EXPECT_NEAR(kinBody->GetPosition().x, kinTf.position.x, 1.0e-4f);

        dynBody->SetPosition({0.0f, 10.0f - static_cast<float>(frame + 1) * 0.25f, 0.0f});
        sys.SyncAfterStep(world);
        EXPECT_NEAR(dynTf.position.y, 10.0f - static_cast<float>(frame + 1) * 0.25f, 1.0e-4f);
        EXPECT_NEAR(statTf.position.x, -5.0f, 1.0e-5f);
        EXPECT_EQ(sys.GetLiveBodiesScratchCapacity(), warmedCap);
    }

    physics.Shutdown();
}

TEST(Wave8HotpathPerf_PhysicsUpdateFullUpdateSteadyStateZeroRealloc)
{
    PhysicsSystem physics;
    ASSERT_TRUE(SUCCEEDED(physics.Initialize()));

    World world;
    constexpr int kBodyCount = 64;
    std::vector<EntityID> entities;
    entities.reserve(kBodyCount);
    for (int i = 0; i < kBodyCount; ++i)
    {
        const EntityID e = world.CreateEntity("Body_" + std::to_string(i));
        auto& tf = world.AddComponent<Transform>(e);
        tf.position = {static_cast<float>(i), 5.0f, 0.0f};
        RigidBodyComponent rb;
        if (i % 3 == 0)
        {
            rb.type = RigidBodyComponent::Type::Dynamic;
        }
        else if (i % 3 == 1)
        {
            rb.type = RigidBodyComponent::Type::Kinematic;
        }
        else
        {
            rb.type = RigidBodyComponent::Type::Static;
        }
        world.AddComponent<RigidBodyComponent>(e, rb);
        entities.push_back(e);
    }

    Spark::ECS::PhysicsUpdateSystem sys(Spark::NonNull<PhysicsSystem*>(&physics), kFixedDt);
    // Warm-up frame auto-creates all 64 bodies and establishes scratch buffer capacity.
    sys.Update(world, kFixedDt);
    ASSERT_EQ(physics.GetBodies().size(), static_cast<size_t>(kBodyCount));

    const size_t steadyCap = sys.GetLiveBodiesScratchCapacity();
    EXPECT_GE(steadyCap, static_cast<size_t>(kBodyCount));

    const float nanVal = std::numeric_limits<float>::quiet_NaN();
    const float infVal = std::numeric_limits<float>::infinity();
    for (int frame = 0; frame < 30; ++frame)
    {
        const float dt = (frame == 5)    ? nanVal
                         : (frame == 10) ? infVal
                         : (frame == 15) ? -infVal
                         : (frame == 20) ? -0.5f
                                         : kFixedDt;
        sys.Update(world, dt);
        EXPECT_EQ(sys.GetLiveBodiesScratchCapacity(), steadyCap);
    }

    for (const EntityID e : entities)
    {
        const auto* rb = world.GetComponent<RigidBodyComponent>(e);
        ASSERT_TRUE(rb != nullptr);
        EXPECT_TRUE(static_cast<bool>(rb->physicsBodyHandle));
    }

    physics.Shutdown();
}

TEST(Wave8HotpathPerf_PhysicsMarkDirtyPropagatesFourLevelsAndCyclicChildrenSafe)
{
    PhysicsSystem physics;
    ASSERT_TRUE(SUCCEEDED(physics.Initialize()));

    World world;
    const EntityID root = world.CreateEntity("RootBody");
    auto& rootTf = world.AddComponent<Transform>(root);
    rootTf.position = {0.0f, 10.0f, 0.0f};
    RigidBodyComponent rb;
    rb.type = RigidBodyComponent::Type::Dynamic;
    world.AddComponent<RigidBodyComponent>(root, rb);
    world.AddComponent<MeshRenderer>(root).worldMatrixDirty = false;

    std::vector<EntityID> chain;
    chain.push_back(root);
    for (int lvl = 1; lvl <= 4; ++lvl)
    {
        const EntityID child = world.CreateEntity("Level_" + std::to_string(lvl));
        world.AddComponent<Transform>(child);
        world.AddComponent<MeshRenderer>(child).worldMatrixDirty = false;
        ASSERT_TRUE(world.SetParent(child, chain.back()));
        chain.push_back(child);
    }

    // Add a destroyed child handle and cyclic child back-edges directly to test resilience.
    const EntityID destroyedGhost = world.CreateEntity("DestroyedGhost");
    world.DestroyEntity(destroyedGhost);
    world.GetComponent<Transform>(chain[2])->children.push_back(destroyedGhost);
    world.GetComponent<Transform>(chain[4])->children.push_back(root);
    world.GetComponent<Transform>(chain[2])->children.push_back(chain[1]);

    Spark::ECS::PhysicsUpdateSystem sys(Spark::NonNull<PhysicsSystem*>(&physics), kFixedDt);
    sys.SyncBeforeStep(world);

    auto* physBody = world.GetComponent<RigidBodyComponent>(root)->physicsBodyHandle.As<PhysicsBody>();
    ASSERT_TRUE(physBody != nullptr);

    // Move root body -> SyncAfterStep must mark all 5 levels dirty and break cleanly on cycle + invalid child.
    for (const EntityID e : chain)
    {
        world.GetComponent<MeshRenderer>(e)->worldMatrixDirty = false;
    }
    physBody->SetPosition({2.0f, 9.0f, 0.0f});
    sys.SyncAfterStep(world);

    for (const EntityID e : chain)
    {
        EXPECT_TRUE(world.GetComponent<MeshRenderer>(e)->worldMatrixDirty);
    }

    const size_t warmedDirtyCap = sys.GetDirtyStackScratchCapacity();
    EXPECT_GE(warmedDirtyCap, 1u);

    // Steady-state repeated moves must keep dirty scratch capacity stable.
    for (int step = 0; step < 10; ++step)
    {
        for (const EntityID e : chain)
        {
            world.GetComponent<MeshRenderer>(e)->worldMatrixDirty = false;
        }
        physBody->SetPosition({2.0f + static_cast<float>(step + 1), 9.0f, 0.0f});
        sys.SyncAfterStep(world);
        for (const EntityID e : chain)
        {
            EXPECT_TRUE(world.GetComponent<MeshRenderer>(e)->worldMatrixDirty);
        }
        EXPECT_EQ(sys.GetDirtyStackScratchCapacity(), warmedDirtyCap);
    }

    physics.Shutdown();
}

TEST(Wave8HotpathPerf_PhysicsMarkDirtyLargeHierarchyZeroReallocSteadyState)
{
    PhysicsSystem physics;
    ASSERT_TRUE(SUCCEEDED(physics.Initialize()));

    World world;
    const EntityID root = world.CreateEntity("WideParent");
    world.AddComponent<Transform>(root).position = {0.0f, 5.0f, 0.0f};
    RigidBodyComponent rb;
    rb.type = RigidBodyComponent::Type::Dynamic;
    world.AddComponent<RigidBodyComponent>(root, rb);
    world.AddComponent<MeshRenderer>(root).worldMatrixDirty = false;

    constexpr int kChildCount = 64;
    std::vector<EntityID> children;
    children.reserve(kChildCount);
    for (int i = 0; i < kChildCount; ++i)
    {
        const EntityID c = world.CreateEntity("WideChild_" + std::to_string(i));
        world.AddComponent<Transform>(c);
        world.AddComponent<MeshRenderer>(c).worldMatrixDirty = false;
        ASSERT_TRUE(world.SetParent(c, root));
        children.push_back(c);
    }
    // Inject a cycle back to root from the last child to verify large stamped-table cycle safety.
    world.GetComponent<Transform>(children.back())->children.push_back(root);

    Spark::ECS::PhysicsUpdateSystem sys(Spark::NonNull<PhysicsSystem*>(&physics), kFixedDt);
    sys.SyncBeforeStep(world);
    auto* physBody = world.GetComponent<RigidBodyComponent>(root)->physicsBodyHandle.As<PhysicsBody>();
    ASSERT_TRUE(physBody != nullptr);

    // Warm-up move
    physBody->SetPosition({1.0f, 5.0f, 0.0f});
    sys.SyncAfterStep(world);
    const size_t warmedCap = sys.GetDirtyStackScratchCapacity();
    EXPECT_GE(warmedCap, static_cast<size_t>(kChildCount));

    for (int iter = 0; iter < 10; ++iter)
    {
        world.GetComponent<MeshRenderer>(root)->worldMatrixDirty = false;
        for (const EntityID c : children)
        {
            world.GetComponent<MeshRenderer>(c)->worldMatrixDirty = false;
        }

        physBody->SetPosition({2.0f + static_cast<float>(iter), 5.0f, 0.0f});
        sys.SyncAfterStep(world);

        EXPECT_TRUE(world.GetComponent<MeshRenderer>(root)->worldMatrixDirty);
        for (const EntityID c : children)
        {
            EXPECT_TRUE(world.GetComponent<MeshRenderer>(c)->worldMatrixDirty);
        }
        EXPECT_EQ(sys.GetDirtyStackScratchCapacity(), warmedCap);
    }

    physics.Shutdown();
}

TEST(Wave8HotpathPerf_PhysicsS4Crit04BorrowedVsAutoCreatedDestruction)
{
    PhysicsSystem physics;
    ASSERT_TRUE(SUCCEEDED(physics.Initialize()));

    PhysicsBodyDesc borrowedDesc;
    borrowedDesc.name = "gameplay_borrowed";
    borrowedDesc.type = PhysicsBodyType::Dynamic;
    borrowedDesc.mass = 1.0f;
    auto borrowedBody = physics.CreateBody(borrowedDesc);
    ASSERT_TRUE(borrowedBody != nullptr);

    World world;
    const EntityID borrowedEnt = world.CreateEntity("BorrowedEntity");
    world.AddComponent<Transform>(borrowedEnt);
    world.AddComponent<RigidBodyComponent>(borrowedEnt).physicsBodyHandle = Spark::PhysicsHandle(borrowedBody.get());

    const EntityID autoEnt = world.CreateEntity("AutoEntity");
    world.AddComponent<Transform>(autoEnt);
    world.AddComponent<RigidBodyComponent>(autoEnt);

    Spark::ECS::PhysicsUpdateSystem sys(Spark::NonNull<PhysicsSystem*>(&physics), kFixedDt);
    sys.Update(world, kFixedDt);
    ASSERT_EQ(physics.GetBodies().size(), 2u);

    // Destroying auto-created entity removes its body from PhysicsSystem.
    world.DestroyEntity(autoEnt);
    EXPECT_EQ(physics.GetBodies().size(), 1u);
    EXPECT_TRUE(borrowedBody->GetOwningSystem() == &physics);

    // Destroying borrowed entity must NOT destroy the gameplay-owned PhysicsBody.
    world.DestroyEntity(borrowedEnt);
    EXPECT_EQ(physics.GetBodies().size(), 1u);
    EXPECT_TRUE(borrowedBody->GetOwningSystem() == &physics);

    // Verify stale handle pointing to a removed body is cleared safely without dereferencing.
    const EntityID staleEnt = world.CreateEntity("StaleHandleEntity");
    world.AddComponent<Transform>(staleEnt);
    world.AddComponent<RigidBodyComponent>(staleEnt).physicsBodyHandle = Spark::PhysicsHandle(borrowedBody.get());
    physics.RemoveBody(borrowedBody);
    EXPECT_TRUE(physics.GetBodies().empty());

    sys.SyncAfterStep(world);
    EXPECT_FALSE(static_cast<bool>(world.GetComponent<RigidBodyComponent>(staleEnt)->physicsBodyHandle));

    physics.Shutdown();
}

TEST(Wave8HotpathPerf_PhysicsInPlaceHandleResetEvictsOldAutoBody)
{
    PhysicsSystem physics;
    ASSERT_TRUE(SUCCEEDED(physics.Initialize()));

    World world;
    const EntityID e = world.CreateEntity("Resettable");
    world.AddComponent<Transform>(e);
    world.AddComponent<RigidBodyComponent>(e);

    Spark::ECS::PhysicsUpdateSystem sys(Spark::NonNull<PhysicsSystem*>(&physics), kFixedDt);
    sys.Update(world, kFixedDt);
    ASSERT_EQ(physics.GetBodies().size(), 1u);
    const auto oldBody = physics.GetBodies().front();

    // Reset handle in place and run full Update(); old auto-created body must be evicted and replaced cleanly.
    world.GetComponent<RigidBodyComponent>(e)->physicsBodyHandle = nullptr;
    sys.Update(world, kFixedDt);

    ASSERT_EQ(physics.GetBodies().size(), 1u);
    EXPECT_TRUE(oldBody->GetOwningSystem() == nullptr);
    EXPECT_TRUE(physics.GetBodies().front() != oldBody);
    EXPECT_TRUE(world.GetComponent<RigidBodyComponent>(e)->physicsBodyHandle.As<PhysicsBody>() ==
                physics.GetBodies().front().get());

    world.DestroyEntity(e);
    EXPECT_TRUE(physics.GetBodies().empty());
    physics.Shutdown();
}

// ============================================================================
// 11-18. deltaTime & Parameter Sanitization Across ECS Systems & Managers
// ============================================================================

TEST(Wave8HotpathPerf_AnimationSystemSanitizesInvalidDeltaAndParams)
{
    World world;
    const EntityID healthy = world.CreateEntity("HealthyAnim");
    world.AddComponent<Transform>(healthy);
    auto& hAnim = world.AddComponent<AnimationController>(healthy);
    hAnim.playing = true;
    hAnim.loop = true;
    hAnim.duration = 2.0f;
    hAnim.playbackSpeed = 1.0f;
    hAnim.currentTime = 0.5f;

    const EntityID badSpeed = world.CreateEntity("BadSpeedAnim");
    world.AddComponent<Transform>(badSpeed);
    auto& bsAnim = world.AddComponent<AnimationController>(badSpeed);
    bsAnim.playing = true;
    bsAnim.duration = 2.0f;
    bsAnim.playbackSpeed = std::numeric_limits<float>::quiet_NaN();
    bsAnim.currentTime = 0.25f;

    const EntityID badDur = world.CreateEntity("BadDurAnim");
    world.AddComponent<Transform>(badDur);
    auto& bdAnim = world.AddComponent<AnimationController>(badDur);
    bdAnim.playing = true;
    bdAnim.duration = std::numeric_limits<float>::infinity();
    bdAnim.playbackSpeed = 1.0f;
    bdAnim.currentTime = 0.25f;

    Spark::ECS::AnimationUpdateSystem animSys;
    const float invalidDts[] = {std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(),
                                -std::numeric_limits<float>::infinity(), -0.5f};
    for (float dt : invalidDts)
    {
        animSys.Update(world, dt);
        EXPECT_NEAR(hAnim.currentTime, 0.5f, 1.0e-5f);
        EXPECT_NEAR(hAnim.normalizedTime, 0.25f, 1.0e-5f);
        EXPECT_TRUE(std::isfinite(bsAnim.currentTime));
        EXPECT_TRUE(std::isfinite(bsAnim.normalizedTime));
        EXPECT_TRUE(std::isfinite(bdAnim.currentTime));
        EXPECT_TRUE(std::isfinite(bdAnim.normalizedTime));
    }

    // Valid frame advances healthy entity cleanly while keeping bad-param entities finite.
    animSys.Update(world, 0.5f);
    EXPECT_NEAR(hAnim.currentTime, 1.0f, 1.0e-5f);
    EXPECT_NEAR(hAnim.normalizedTime, 0.5f, 1.0e-5f);
    EXPECT_NEAR(bsAnim.currentTime, 0.25f, 1.0e-5f);
    EXPECT_TRUE(std::isfinite(bdAnim.normalizedTime));
}

TEST(Wave8HotpathPerf_AISystemSanitizesInvalidDeltaAndPrunesDestroyedTarget)
{
    World world;
    const EntityID deadTarget = world.CreateEntity("DeadTarget");
    world.AddComponent<Transform>(deadTarget);
    const EntityID liveTarget = world.CreateEntity("LiveTarget");
    world.AddComponent<Transform>(liveTarget);

    const EntityID agentA = world.CreateEntity("AgentWithDestroyedTarget");
    world.AddComponent<Transform>(agentA).position = {0.0f, 0.0f, 0.0f};
    auto& aiA = world.AddComponent<AIComponent>(agentA);
    aiA.state = AIComponent::State::Alert;
    aiA.targetEntity = deadTarget;
    aiA.alertTimer = 1.0f;
    aiA.timeSinceLastSeen = 2.0f;
    aiA.currentPath = {{10.0f, 0.0f, 0.0f}};
    aiA.config.moveSpeed = 5.0f;

    const EntityID agentB = world.CreateEntity("AgentWithLiveTargetAndBadSpeed");
    world.AddComponent<Transform>(agentB).position = {1.0f, 2.0f, 3.0f};
    auto& aiB = world.AddComponent<AIComponent>(agentB);
    aiB.state = AIComponent::State::Alert;
    aiB.targetEntity = liveTarget;
    aiB.alertTimer = 0.5f;
    aiB.timeSinceLastSeen = 0.25f;
    aiB.currentPath = {{20.0f, 2.0f, 3.0f}};
    aiB.config.moveSpeed = std::numeric_limits<float>::quiet_NaN();

    world.DestroyEntity(deadTarget);

    // Erasing a Transform can move the last packed component into its slot.
    const auto* tfA = world.GetComponent<Transform>(agentA);
    const auto* tfB = world.GetComponent<Transform>(agentB);
    ASSERT_TRUE(tfA != nullptr);
    ASSERT_TRUE(tfB != nullptr);

    Spark::ECS::AIUpdateSystem aiSys;
    const float invalidDts[] = {std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(),
                                -std::numeric_limits<float>::infinity(), -1.0f};
    for (float dt : invalidDts)
    {
        aiSys.Update(world, dt);
        EXPECT_TRUE(aiA.targetEntity == entt::null);
        EXPECT_NEAR(aiA.alertTimer, 1.0f, 1.0e-5f);
        EXPECT_NEAR(tfA->position.x, 0.0f, 1.0e-5f);
        EXPECT_TRUE(aiB.targetEntity == liveTarget);
        EXPECT_NEAR(aiB.alertTimer, 0.5f, 1.0e-5f);
        EXPECT_NEAR(aiB.timeSinceLastSeen, 0.25f, 1.0e-5f);
        EXPECT_TRUE(std::isfinite(tfB->position.x));
    }

    // Valid tick advances timers and moves agentA without poisoning agentB.
    aiSys.Update(world, 0.5f);
    EXPECT_NEAR(aiA.alertTimer, 1.5f, 1.0e-5f);
    EXPECT_NEAR(tfA->position.x, 2.5f, 1.0e-4f);
    EXPECT_NEAR(aiB.timeSinceLastSeen, 0.75f, 1.0e-5f);
    EXPECT_NEAR(tfB->position.x, 1.0f, 1.0e-5f);
}

TEST(Wave8HotpathPerf_SplineFollowerSanitizesInvalidDeltaSpeedAndDestroyedSpline)
{
    World world;
    const EntityID splineEnt = world.CreateEntity("Track");
    auto& spline = world.AddComponent<SplineComponent>(splineEnt);
    spline.path.SetSplineType(SplineType::Linear);
    spline.path.AddPoint({0.0f, 0.0f, 0.0f});
    spline.path.AddPoint({10.0f, 0.0f, 0.0f});

    const EntityID followerEnt = world.CreateEntity("Cart");
    auto& tf = world.AddComponent<Transform>(followerEnt);
    auto& follower = world.AddComponent<SplineFollowerComponent>(followerEnt);
    follower.splineEntity = splineEnt;
    follower.speed = 2.0f;
    follower.loopMode = SplineLoopMode::Once;

    Spark::ECS::SplineFollowerSystem splineSys;
    splineSys.Update(world, 1.0f);
    EXPECT_EQ(splineSys.GetActiveFollowerCount(), 1);
    EXPECT_NEAR(follower.currentDistance, 2.0f, 1.0e-4f);
    EXPECT_NEAR(tf.position.x, 2.0f, 1.0e-3f);

    // Invalid deltaTimes must leave distance & transform unchanged and finite.
    const float invalidDts[] = {std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(),
                                -std::numeric_limits<float>::infinity(), -1.0f};
    for (float dt : invalidDts)
    {
        splineSys.Update(world, dt);
        EXPECT_NEAR(follower.currentDistance, 2.0f, 1.0e-4f);
        EXPECT_TRUE(std::isfinite(tf.position.x));
    }

    // NaN/Inf follower speed must not poison currentDistance.
    follower.speed = std::numeric_limits<float>::quiet_NaN();
    splineSys.Update(world, 0.5f);
    EXPECT_NEAR(follower.currentDistance, 2.0f, 1.0e-4f);
    follower.speed = std::numeric_limits<float>::infinity();
    splineSys.Update(world, 0.5f);
    EXPECT_NEAR(follower.currentDistance, 2.0f, 1.0e-4f);

    // Destroying the referenced spline entity must not assert/crash and must prune splineEntity.
    follower.speed = 2.0f;
    world.DestroyEntity(splineEnt);
    splineSys.Update(world, 0.5f);
    EXPECT_TRUE(follower.splineEntity == entt::null);
    EXPECT_EQ(splineSys.GetActiveFollowerCount(), 0);
}

TEST(Wave8HotpathPerf_DecalSystemSanitizesInvalidDeltaAndExpiresDeterministically)
{
    World world;
    const EntityID timed = world.CreateEntity("TimedDecal");
    world.AddComponent<Transform>(timed);
    auto& timedDecal = world.AddComponent<DecalComponent>(timed);
    timedDecal.lifetime = 5.0f;
    timedDecal.remainingLifetime = 2.0f;

    const EntityID permanent = world.CreateEntity("PermanentDecal");
    world.AddComponent<Transform>(permanent);
    auto& permDecal = world.AddComponent<DecalComponent>(permanent);
    permDecal.lifetime = 0.0f;
    permDecal.remainingLifetime = 0.0f;

    std::vector<EntityID> expired;
    Spark::ECS::DecalSystem decalSys;
    decalSys.SetExpiredCallback([&](EntityID e) { expired.push_back(e); });

    const float invalidDts[] = {std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(),
                                -std::numeric_limits<float>::infinity(), -3.0f};
    for (float dt : invalidDts)
    {
        decalSys.Update(world, dt);
        EXPECT_NEAR(timedDecal.remainingLifetime, 2.0f, 1.0e-5f);
        EXPECT_EQ(decalSys.GetActiveDecalCount(), 2);
        EXPECT_TRUE(expired.empty());
    }

    // Advance past lifetime -> expires deterministically once.
    decalSys.Update(world, 2.5f);
    EXPECT_NEAR(timedDecal.remainingLifetime, 0.0f, 1.0e-5f);
    EXPECT_EQ(decalSys.GetActiveDecalCount(), 1);
    ASSERT_EQ(expired.size(), 1u);
    EXPECT_TRUE(expired[0] == timed);
}

TEST(Wave8HotpathPerf_ProjectileSystemSanitizesInvalidDeltaAndCorruptFields)
{
    World world;
    const EntityID healthy = world.CreateEntity("HealthyProj");
    auto& hTf = world.AddComponent<Transform>(healthy);
    hTf.position = {0.0f, 10.0f, 0.0f};
    auto& hProj = world.AddComponent<ProjectileComponent>(healthy);
    hProj.direction = {0.0f, 0.0f, 1.0f};
    hProj.speed = 50.0f;
    hProj.gravityScale = 0.0f;
    hProj.maxRange = 200.0f;
    hProj.maxLifetime = 5.0f;

    const EntityID corrupt = world.CreateEntity("CorruptProj");
    auto& cTf = world.AddComponent<Transform>(corrupt);
    cTf.position = {1.0f, 2.0f, 3.0f};
    auto& cProj = world.AddComponent<ProjectileComponent>(corrupt);
    cProj.direction = {std::numeric_limits<float>::quiet_NaN(), 0.0f, 1.0f};
    cProj.speed = std::numeric_limits<float>::infinity();
    cProj.gravityScale = std::numeric_limits<float>::quiet_NaN();
    cProj.maxRange = 100.0f;
    cProj.maxLifetime = 5.0f;

    Spark::ECS::ProjectileSystem projSys;
    const float invalidDts[] = {std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(),
                                -std::numeric_limits<float>::infinity(), -0.5f};
    for (float dt : invalidDts)
    {
        projSys.Update(world, dt);
        EXPECT_NEAR(hProj.age, 0.0f, 1.0e-5f);
        EXPECT_NEAR(hProj.distanceTraveled, 0.0f, 1.0e-5f);
        EXPECT_NEAR(hTf.position.z, 0.0f, 1.0e-5f);
        EXPECT_TRUE(std::isfinite(cTf.position.x));
        EXPECT_TRUE(std::isfinite(cTf.position.y));
        EXPECT_TRUE(std::isfinite(cTf.position.z));
        EXPECT_TRUE(std::isfinite(cProj.age));
    }

    // Valid tick advances healthy projectile deterministically and keeps corrupt projectile finite.
    projSys.Update(world, 0.5f);
    EXPECT_NEAR(hProj.age, 0.5f, 1.0e-5f);
    EXPECT_NEAR(hTf.position.z, 25.0f, 1.0e-3f);
    EXPECT_NEAR(hProj.distanceTraveled, 25.0f, 1.0e-3f);
    EXPECT_NEAR(cTf.position.x, 1.0f, 1.0e-5f);
    EXPECT_NEAR(cTf.position.y, 2.0f, 1.0e-5f);
    EXPECT_NEAR(cTf.position.z, 3.0f, 1.0e-5f);
}

TEST(Wave8HotpathPerf_AbilitySystemSanitizesInvalidDeltaAndDirectComponentUpdate)
{
    World world;
    const EntityID hero = world.CreateEntity("Hero");
    auto& ability = world.AddComponent<AbilityComponent>(hero);
    ability.primaryCooldown.Reset(2.0f);
    ability.secondaryCooldown.Reset(4.0f);
    ability.sprintCooldown.Reset(1.0f);

    Spark::ECS::AbilityUpdateSystem abilitySys;
    const float invalidDts[] = {std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(),
                                -std::numeric_limits<float>::infinity(), -1.0f};
    for (float dt : invalidDts)
    {
        abilitySys.Update(world, dt);
        EXPECT_EQ(abilitySys.GetActiveAbilityCount(), 1);
        EXPECT_NEAR(ability.primaryCooldown.GetElapsed(), 0.0f, 1.0e-5f);
        EXPECT_NEAR(ability.secondaryCooldown.GetElapsed(), 0.0f, 1.0e-5f);
        EXPECT_NEAR(ability.sprintCooldown.GetElapsed(), 0.0f, 1.0e-5f);

        // Direct component call must also reject invalid dt.
        ability.Update(dt);
        EXPECT_NEAR(ability.primaryCooldown.GetElapsed(), 0.0f, 1.0e-5f);
    }

    abilitySys.Update(world, 1.0f);
    EXPECT_NEAR(ability.primaryCooldown.GetElapsed(), 1.0f, 1.0e-5f);
    EXPECT_FALSE(ability.primaryCooldown.IsReady());
    EXPECT_TRUE(ability.sprintCooldown.IsReady());
}

TEST(Wave8HotpathPerf_Systems2DSanitizeInvalidDeltaAndCameraShakeNoExplosion)
{
    World world;
    const EntityID target = world.CreateEntity("Target2D");
    world.AddComponent<Transform>(target).position = {10.0f, 5.0f, 0.0f};

    const EntityID camEnt = world.CreateEntity("Cam2D");
    auto& camTf = world.AddComponent<Transform>(camEnt);
    camTf.position = {0.0f, 0.0f, 0.0f};
    auto& cam = world.AddComponent<Camera2D>(camEnt);
    cam.isMain2DCamera = true;
    cam.followTarget = static_cast<uint32_t>(target);
    cam.followSmoothing = 0.2f;
    cam.shakeOffset = {1.0f, -0.5f};

    const EntityID spriteEnt = world.CreateEntity("AnimatedSprite");
    auto& spriteAnim = world.AddComponent<SpriteAnimator>(spriteEnt);
    SpriteAnimationClip clip;
    clip.name = "run";
    clip.loop = true;
    clip.frames = {{{0.0f, 0.0f, 0.5f, 1.0f}, 0.1f}, {{0.5f, 0.0f, 1.0f, 1.0f}, 0.1f}};
    spriteAnim.clips.push_back(clip);
    ASSERT_TRUE(spriteAnim.Play("run"));

    const EntityID bgEnt = world.CreateEntity("ParallaxBG");
    auto& parallax = world.AddComponent<ParallaxBackground>(bgEnt);
    parallax.autoScroll = true;
    parallax.autoScrollSpeed = {2.0f, 1.0f};
    parallax.layers.push_back(ParallaxLayer{});

    Spark::ECS::Camera2DFollowSystem camSys;
    Spark::ECS::SpriteAnimatorSystem spriteSys;
    Spark::ECS::ParallaxSystem parallaxSys;

    const float invalidDts[] = {std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(),
                                -std::numeric_limits<float>::infinity(), -5.0f};
    for (float dt : invalidDts)
    {
        camSys.Update(world, dt);
        spriteSys.Update(world, dt);
        parallaxSys.Update(world, dt);

        // Shake offset must remain exact and finite (never NaN or exp(+300) explosion!).
        EXPECT_NEAR(cam.shakeOffset.x, 1.0f, 1.0e-5f);
        EXPECT_NEAR(cam.shakeOffset.y, -0.5f, 1.0e-5f);
        EXPECT_TRUE(std::isfinite(camTf.position.x));
        EXPECT_TRUE(std::isfinite(camTf.position.y));
        EXPECT_EQ(spriteAnim.currentFrameIndex, 0);
        EXPECT_NEAR(spriteAnim.frameTimer, 0.0f, 1.0e-5f);
        EXPECT_TRUE(std::isfinite(parallax.layers[0].offset.x));
    }

    // Huge finite dt on looping sprite animator must finish in bounded O(frameCount) time with finite timer.
    spriteSys.Update(world, 1.0e6f);
    EXPECT_TRUE(std::isfinite(spriteAnim.frameTimer));
    EXPECT_GE(spriteAnim.currentFrameIndex, 0);
    EXPECT_LT(spriteAnim.currentFrameIndex, 2);
}

TEST(Wave8HotpathPerf_ManagersAndReactiveSystemSanitizeDeltaAndReuseBuffers)
{
    World world;

    Spark::ECS::SystemManager flatMgr;
    auto* flatProbe = flatMgr.AddSystem<DeltaCaptureSystem>("FlatProbe");
    ASSERT_TRUE(flatProbe != nullptr);

    Spark::ECS::PhaseSystemManager phaseMgr;
    auto* phaseProbe = phaseMgr.AddSystem<DeltaCaptureSystem>(Spark::ECS::Phase::Gameplay, "PhaseProbe");
    ASSERT_TRUE(phaseProbe != nullptr);

    const float invalidDts[] = {std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(),
                                -std::numeric_limits<float>::infinity(), -0.5f};
    for (float dt : invalidDts)
    {
        flatMgr.UpdateAll(world, dt);
        phaseMgr.UpdateAll(world, dt);
        EXPECT_NEAR(flatProbe->GetLastDeltaTime(), 0.0f, 1.0e-6f);
        EXPECT_NEAR(phaseProbe->GetLastDeltaTime(), 0.0f, 1.0e-6f);
    }

    // ReactiveSystem persistent buffer drain with re-entrant entity creation.
    ReentrantReactiveProbe reactive;
    reactive.Connect(world.GetRegistry());
    const EntityID first = world.CreateEntity("FirstMesh");
    world.AddComponent<MeshRenderer>(first).worldMatrixDirty = false;
    reactive.Update(world, std::numeric_limits<float>::quiet_NaN());
    EXPECT_EQ(reactive.m_changedCount, 1);
    EXPECT_EQ(reactive.GetPendingChangeCount(), 1u);

    // Second Update drains the re-entrantly spawned entity.
    reactive.Update(world, kFixedDt);
    EXPECT_EQ(reactive.m_changedCount, 2);
    EXPECT_EQ(reactive.GetPendingChangeCount(), 0u);
    reactive.Disconnect();

    // RuntimePrefab stack-allocated lineage handles inheritance + cycle safely.
    Spark::ECS::RuntimePrefab parent("BaseEnemy");
    parent.AddComponent("Health", {{"max", "100"}, {"regen", "1"}});
    Spark::ECS::RuntimePrefab child("EliteEnemy");
    child.AddComponent("Health", {{"max", "250"}});
    child.SetParent(&parent);
    parent.SetParent(&child); // deliberate cycle

    const auto effective = child.GetEffectiveComponents();
    ASSERT_EQ(effective.size(), 1u);
    EXPECT_EQ(effective[0].typeName, std::string("Health"));
    EXPECT_EQ(effective[0].properties.at("max"), std::string("250"));
    EXPECT_EQ(effective[0].properties.at("regen"), std::string("1"));
}

TEST(Wave8HotpathPerf_WorldSetParentCycleRejectionAndDeepHierarchy)
{
    World world;
    constexpr int kDepth = 10;
    std::vector<EntityID> nodes;
    nodes.reserve(kDepth);
    for (int i = 0; i < kDepth; ++i)
    {
        const EntityID e = world.CreateEntity("Node_" + std::to_string(i));
        auto& tf = world.AddComponent<Transform>(e);
        tf.position = {1.0f, 0.0f, 0.0f};
        nodes.push_back(e);
        if (i > 0)
        {
            ASSERT_TRUE(world.SetParent(nodes[static_cast<size_t>(i)], nodes[static_cast<size_t>(i - 1)]));
        }
    }

    // Reject self-parent and ancestor cycle.
    EXPECT_FALSE(world.SetParent(nodes[0], nodes[0]));
    EXPECT_FALSE(world.SetParent(nodes[0], nodes.back()));

    // Leaf world X position must equal sum of 10 unit offsets = 10.0f.
    const DirectX::XMFLOAT4X4 leafWorld =
        ToFloat4x4(world.GetComponent<Transform>(nodes.back())->GetWorldMatrix(world.GetRegistry()));
    EXPECT_NEAR(leafWorld._41, static_cast<float>(kDepth), 1.0e-4f);
}

// ============================================================================
// 20-21. Multi-Thousand-Entity Determinism & FixedTimestep Steady-State
// ============================================================================

TEST(Wave8HotpathPerf_MultiThousandEntityMultiFrameDeterminismAndPerf)
{
    World world;
    constexpr int kEntityCount = 2000;
    std::vector<EntityID> entities;
    entities.reserve(kEntityCount);

    for (int i = 0; i < kEntityCount; ++i)
    {
        const EntityID e = world.CreateEntity();
        auto& tf = world.AddComponent<Transform>(e);
        tf.position = {static_cast<float>(i % 100), 0.0f, 0.0f};

        auto& anim = world.AddComponent<AnimationController>(e);
        anim.playing = true;
        anim.loop = true;
        anim.duration = 1.0f;
        anim.playbackSpeed = 1.0f;

        auto& proj = world.AddComponent<ProjectileComponent>(e);
        proj.direction = {0.0f, 0.0f, 1.0f};
        proj.speed = 10.0f;
        proj.gravityScale = 0.0f;
        proj.maxRange = (i < 500) ? 1.0f : 100.0f;
        proj.maxLifetime = 10.0f;

        auto& decal = world.AddComponent<DecalComponent>(e);
        decal.lifetime = (i < 400) ? 0.1f : 5.0f;
        decal.remainingLifetime = decal.lifetime;

        auto& health = world.AddComponent<HealthComponent>(e);
        if (i < 1000)
        {
            health.TakeDamage(100.0f);
        }

        entities.push_back(e);
    }

    // Create 200 4-level hierarchies (800 nodes total) to exercise Transform::GetWorldMatrix at scale.
    std::vector<EntityID> leaves;
    leaves.reserve(200);
    for (int chainIdx = 0; chainIdx < 200; ++chainIdx)
    {
        EntityID prev = entt::null;
        for (int lvl = 0; lvl < 4; ++lvl)
        {
            const EntityID node = world.CreateEntity();
            world.AddComponent<Transform>(node).position = {1.0f, 0.0f, 0.0f};
            if (prev != entt::null)
            {
                ASSERT_TRUE(world.SetParent(node, prev));
            }
            prev = node;
        }
        leaves.push_back(prev);
    }

    Spark::ECS::AnimationUpdateSystem animSys;
    Spark::ECS::ProjectileSystem projSys;
    Spark::ECS::DecalSystem decalSys;
    Spark::ECS::LifecycleSystem lifecycleSys;

    int expiredDecals = 0;
    decalSys.SetExpiredCallback([&](EntityID /*e*/) { ++expiredDecals; });

    const auto startTime = std::chrono::steady_clock::now();

    // 10 valid frames at 1/60s = 0.1666667s total elapsed, interleaved with invalid deltaTimes.
    constexpr int kValidFrames = 10;
    for (int f = 0; f < kValidFrames; ++f)
    {
        animSys.Update(world, kFixedDt);
        projSys.Update(world, kFixedDt);
        decalSys.Update(world, kFixedDt);
        lifecycleSys.Update(world, kFixedDt);

        if (f == 3)
        {
            const float nanVal = std::numeric_limits<float>::quiet_NaN();
            animSys.Update(world, nanVal);
            projSys.Update(world, -1.0f);
            decalSys.Update(world, std::numeric_limits<float>::infinity());
        }
    }

    for (const EntityID leaf : leaves)
    {
        const DirectX::XMMATRIX mtx = world.GetComponent<Transform>(leaf)->GetWorldMatrix(world.GetRegistry());
        ASSERT_TRUE(IsMatrixFinite(mtx));
        EXPECT_NEAR(ToFloat4x4(mtx)._41, 4.0f, 1.0e-4f);
    }

    const double elapsedSec = std::chrono::duration<double>(std::chrono::steady_clock::now() - startTime).count();
    EXPECT_LT(elapsedSec, 5.0);

    // Exact deterministic state checks after 10 valid frames (total dt = 10/60s ~= 0.166667s):
    // - 500 short-range projectiles traveled 10 * (10/60) = 1.6667m > 1.0m -> expired; 1500 remain active.
    EXPECT_EQ(projSys.GetActiveProjectileCount(), 1500);
    // - 400 short-lived decals (0.1s < 0.1667s) expired; 1600 remain active.
    EXPECT_EQ(decalSys.GetActiveDecalCount(), 1600);
    EXPECT_GE(expiredDecals, 400);

    // - Animation time advanced deterministically to 10/60s without NaN drift.
    const auto* sampleAnim = world.GetComponent<AnimationController>(entities[0]);
    ASSERT_TRUE(sampleAnim != nullptr);
    EXPECT_NEAR(sampleAnim->currentTime, static_cast<float>(kValidFrames) * kFixedDt, 1.0e-4f);
    EXPECT_NEAR(sampleAnim->normalizedTime, static_cast<float>(kValidFrames) * kFixedDt, 1.0e-4f);

    // - Exactly 1000 dead entities latched deathProcessed, 1000 alive entities remain unlatched.
    int processedDeaths = 0;
    for (const EntityID e : entities)
    {
        const auto* hp = world.GetComponent<HealthComponent>(e);
        if (hp && hp->deathProcessed)
        {
            ++processedDeaths;
        }
    }
    EXPECT_EQ(processedDeaths, 1000);
}

TEST(Wave8HotpathPerf_FixedTimestepPhysicsSystemMultiFrameSteadyState)
{
    PhysicsSystem physics;
    ASSERT_TRUE(SUCCEEDED(physics.Initialize()));

    World world;
    const EntityID mover = world.CreateEntity("FixedMover");
    auto& tf = world.AddComponent<Transform>(mover);
    tf.position = {0.0f, 12.0f, 0.0f};
    RigidBodyComponent rb;
    rb.type = RigidBodyComponent::Type::Kinematic;
    world.AddComponent<RigidBodyComponent>(mover, rb);

    Spark::ECS::FixedTimestepPhysicsSystem fixedSys(Spark::NonNull<PhysicsSystem*>(&physics), kFixedDt);

    // Invalid dt must produce 0 steps and never poison accumulator.
    fixedSys.Update(world, std::numeric_limits<float>::quiet_NaN());
    EXPECT_EQ(fixedSys.GetLastStepCount(), 0u);
    fixedSys.Update(world, -kFixedDt);
    EXPECT_EQ(fixedSys.GetLastStepCount(), 0u);
    fixedSys.Update(world, std::numeric_limits<float>::infinity());
    EXPECT_EQ(fixedSys.GetLastStepCount(), 0u);

    // Valid frames step deterministically and push kinematic transforms.
    fixedSys.Update(world, kFixedDt * 1.05f);
    EXPECT_EQ(fixedSys.GetLastStepCount(), 1u);
    ASSERT_EQ(physics.GetBodies().size(), 1u);

    tf.position = {4.0f, 12.0f, -2.0f};
    fixedSys.Update(world, kFixedDt * 2.0f);
    EXPECT_EQ(fixedSys.GetLastStepCount(), 2u);

    auto* physBody = world.GetComponent<RigidBodyComponent>(mover)->physicsBodyHandle.As<PhysicsBody>();
    ASSERT_TRUE(physBody != nullptr);
    EXPECT_NEAR(physBody->GetPosition().x, 4.0f, 1.0e-4f);
    EXPECT_NEAR(physBody->GetPosition().z, -2.0f, 1.0e-4f);

    physics.Shutdown();
}
