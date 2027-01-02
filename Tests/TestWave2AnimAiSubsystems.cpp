/**
 * @file TestWave2AnimAiSubsystems.cpp
 * @brief Production-source regression suite for Wave 2 Animation, IK, BlendSpace2D,
 *        DestructionSystem, Sequencer, AI/NavMesh, Dialogue, Localization, WorldOrigin,
 *        ReactiveSystem, ParallelSystemExecutor, ProximityTriggerSystem, and SpatialGrid fixes.
 */

#include "TestFramework.h"

#include "Core/EngineContext.h"
#include "Engine/AI/AISystem.h"
#include "Engine/AI/BehaviorTree.h"
#include "Engine/AI/NavMesh.h"
#include "Engine/Animation/AnimationSystem.h"
#include "Engine/Animation/BlendSpace.h"
#include "Engine/Cinematic/Sequencer.h"
#include "Engine/Destruction/DestructionSystem.h"
#include "Engine/Dialogue/DialogueSystem.h"
#include "Engine/ECS/Components.h"
#include "Engine/ECS/ReactiveSystem.h"
#include "Engine/ECS/Systems/ECSystems.h"
#include "Engine/ECS/Systems/ParallelSystemExecutor.h"
#include "Engine/Gameplay/EventResponseSystem.h"
#include "Engine/Localization/LocalizationSystem.h"
#include "Engine/World/ProximityTriggerSystem.h"
#include "Engine/World/SpatialGrid.h"
#include "Engine/World/WorldOriginSystem.h"
#include "Utils/JobSystem.h"

#include <atomic>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <string>
#include <vector>

using namespace DirectX;

namespace
{
    XMFLOAT4X4 MakeIdentity()
    {
        XMFLOAT4X4 m{};
        XMStoreFloat4x4(&m, XMMatrixIdentity());
        return m;
    }

    XMFLOAT4X4 MakeTranslation(float x, float y, float z)
    {
        XMFLOAT4X4 m{};
        XMStoreFloat4x4(&m, XMMatrixTranslation(x, y, z));
        return m;
    }

    XMFLOAT3 ComputeBoneWorldPos(const std::vector<XMFLOAT4X4>& locals, const Spark::Animation::Skeleton& skel,
                                 size_t idx)
    {
        const size_t n = skel.bones.size();
        std::vector<XMMATRIX> globals(n);
        for (size_t i = 0; i < n; ++i)
        {
            XMMATRIX local = XMLoadFloat4x4(&locals[i]);
            int32_t parent = skel.bones[i].parentIndex;
            globals[i] = (parent >= 0 && static_cast<size_t>(parent) < n) ? (local * globals[parent]) : local;
        }
        XMFLOAT3 out{};
        XMStoreFloat3(&out, globals[idx].r[3]);
        return out;
    }

    struct ScopedAnimationManagerClear
    {
        ~ScopedAnimationManagerClear() { Spark::Animation::AnimationManager::GetInstance().Clear(); }
    };

    struct ScopedDestructionReset
    {
        ~ScopedDestructionReset() { Spark::DestructionSystem::GetInstance().Shutdown(); }
    };

    struct ScopedSequencerReset
    {
        ~ScopedSequencerReset()
        {
            auto& mgr = Spark::Cinematic::SequencerManager::GetInstance();
            mgr.SetWorld(nullptr);
            mgr.ClearSequences();
        }
    };

    struct ScopedInjectedContext
    {
        explicit ScopedInjectedContext(EngineContext* ctx) { EngineContext::SetInjected(ctx); }
        ~ScopedInjectedContext() { EngineContext::SetInjected(nullptr); }
    };

    struct ScopedTempFile
    {
        std::filesystem::path path;
        ScopedTempFile(const std::string& filename, const std::string& contents)
            : path(std::filesystem::temp_directory_path() / filename)
        {
            std::ofstream out(path, std::ios::binary | std::ios::trunc);
            out << contents;
        }
        ~ScopedTempFile()
        {
            std::error_code ec;
            std::filesystem::remove(path, ec);
        }
    };

    // Reactive test helper that mutates the registry inside OnComponentChanged (re-entrant)
    class ReentrantTransformReactive final : public Spark::ECS::ReactiveSystem<Transform>
    {
      public:
        int callbackCount = 0;
        bool spawnedInsideCallback = false;

        void OnComponentChanged(World& world, EntityID /*entity*/, Transform& /*comp*/,
                                Spark::ECS::ChangeType /*type*/) override
        {
            ++callbackCount;
            if (!spawnedInsideCallback)
            {
                spawnedInsideCallback = true;
                for (int i = 0; i < 32; ++i)
                {
                    EntityID extra = world.CreateEntity();
                    world.AddComponent<Transform>(extra).position = {static_cast<float>(i), 0.0f, 0.0f};
                }
            }
        }

        const char* GetName() const override { return "ReentrantTransformReactive"; }
    };

    class ParallelViewProbeSystem final : public Spark::ECS::ISystem
    {
      public:
        explicit ParallelViewProbeSystem(const char* name, bool readLights) : m_name(name), m_readLights(readLights) {}

        void Update(World& world, float /*deltaTime*/) override
        {
            if (m_readLights)
            {
                auto view = world.GetEntitiesWith<Transform, LightComponent>();
                for (auto e : view)
                {
                    (void)e;
                    ++visited;
                }
            }
            else
            {
                auto view = world.GetEntitiesWith<Transform, TagComponent>();
                for (auto e : view)
                {
                    (void)e;
                    ++visited;
                }
            }
            ++runs;
        }

        const char* GetName() const override { return m_name; }
        std::atomic<int> runs{0};
        std::atomic<int> visited{0};

      private:
        const char* m_name;
        bool m_readLights;
    };
} // namespace

// ============================================================================
// 1. P0-6: Layered animation preserves state-machine base locomotion pose
// ============================================================================

TEST(Wave2AnimAi_LayeredAnimationPreservesBaseLocomotion)
{
    using namespace Spark::Animation;
    ScopedAnimationManagerClear guard;
    auto& mgr = AnimationManager::GetInstance();

    Skeleton skel;
    Bone lower;
    lower.name = "pelvis";
    lower.parentIndex = -1;
    lower.localBindPose = MakeIdentity();
    lower.offsetMatrix = MakeIdentity();

    Bone upper;
    upper.name = "spine";
    upper.parentIndex = 0;
    upper.localBindPose = MakeTranslation(0.0f, 1.0f, 0.0f);
    upper.offsetMatrix = MakeIdentity();

    skel.bones = {lower, upper};
    skel.boneNameToIndex["pelvis"] = 0;
    skel.boneNameToIndex["spine"] = 1;

    // Base locomotion clip moves pelvis to x = 3.0
    auto walkClip = std::make_shared<AnimationClip>();
    walkClip->name = "w2_walk";
    walkClip->duration = 1.0f;
    walkClip->loop = true;
    BoneAnimation pelvisCh;
    pelvisCh.boneName = "pelvis";
    pelvisCh.boneIndex = 0;
    pelvisCh.positionKeys = {{0.0f, {3.0f, 0.0f, 0.0f}}, {1.0f, {3.0f, 0.0f, 0.0f}}};
    walkClip->channels.push_back(pelvisCh);
    mgr.RegisterClip("w2_walk", walkClip);

    // Upper-body override clip moves spine to y = 5.0
    auto shootClip = std::make_shared<AnimationClip>();
    shootClip->name = "w2_shoot";
    shootClip->duration = 1.0f;
    shootClip->loop = true;
    BoneAnimation spineCh;
    spineCh.boneName = "spine";
    spineCh.boneIndex = 1;
    spineCh.positionKeys = {{0.0f, {0.0f, 5.0f, 0.0f}}, {1.0f, {0.0f, 5.0f, 0.0f}}};
    shootClip->channels.push_back(spineCh);
    mgr.RegisterClip("w2_shoot", shootClip);

    AnimationInstance inst;
    inst.skeleton = &skel;
    inst.stateMachine.AddState({"Walk", "w2_walk", 1.0f, true});
    inst.stateMachine.SetDefaultState("Walk");

    AnimationLayer upperLayer;
    upperLayer.clipName = "w2_shoot";
    upperLayer.weight = 1.0f;
    upperLayer.blendMode = BlendMode::Override;
    upperLayer.boneMask = {1}; // Upper body only
    inst.layers.push_back(upperLayer);

    inst.Update(0.1f);

    // Pelvis (unmasked) MUST retain walk clip's x = 3.0 instead of resetting to bind pose 0.0!
    EXPECT_NEAR(inst.blendResult.localTransforms[0].m[3][0], 3.0f, 1e-3f);
    // Spine (masked) MUST reflect upper-body override y = 5.0!
    EXPECT_NEAR(inst.blendResult.localTransforms[1].m[3][1], 5.0f, 1e-3f);
}

// ============================================================================
// 2. P0-6: Per-frame delta root motion (non-accumulating + loop wrap)
// ============================================================================

TEST(Wave2AnimAi_RootMotionPerFrameDeltaAndLoopWrap)
{
    using namespace Spark::Animation;
    ScopedAnimationManagerClear guard;
    auto& mgr = AnimationManager::GetInstance();

    Skeleton skel;
    Bone root;
    root.name = "root";
    root.parentIndex = -1;
    root.localBindPose = MakeIdentity();
    root.offsetMatrix = MakeIdentity();
    skel.bones = {root};
    skel.boneNameToIndex["root"] = 0;

    // Linear 4 m/s root motion over 1.0s loop: t=0 -> x=0, t=1 -> x=4
    auto runClip = std::make_shared<AnimationClip>();
    runClip->name = "w2_root_run";
    runClip->duration = 1.0f;
    runClip->loop = true;
    BoneAnimation rootCh;
    rootCh.boneName = "root";
    rootCh.boneIndex = 0;
    rootCh.positionKeys = {{0.0f, {0.0f, 0.0f, 0.0f}}, {1.0f, {4.0f, 0.0f, 0.0f}}};
    runClip->channels.push_back(rootCh);
    mgr.RegisterClip("w2_root_run", runClip);

    AnimationInstance inst;
    inst.skeleton = &skel;
    inst.enableRootMotion = true;
    inst.stateMachine.AddState({"Run", "w2_root_run", 1.0f, true});
    inst.stateMachine.SetDefaultState("Run");

    // Frame 1: t = 0.0 -> 0.25 => delta = 1.0m
    inst.Update(0.25f);
    EXPECT_NEAR(inst.rootMotionDelta.x, 1.0f, 1e-3f);

    // Frame 2: t = 0.25 -> 0.50 => per-frame delta MUST be 1.0m (NOT cumulative 2.0m!)
    inst.Update(0.25f);
    EXPECT_NEAR(inst.rootMotionDelta.x, 1.0f, 1e-3f);

    // Frame 3: t = 0.50 -> 0.75 => delta = 1.0m
    inst.Update(0.25f);
    EXPECT_NEAR(inst.rootMotionDelta.x, 1.0f, 1e-3f);

    // Frame 4 (loop wrap): t = 0.75 -> 1.10 => (4 - 3) + (0.4 - 0) = 1.4m (NOT -2.6m!)
    inst.Update(0.35f);
    EXPECT_NEAR(inst.rootMotionDelta.x, 1.4f, 1e-2f);

    // Root bone translation in localTransforms[0] stays cleaned to bind pose
    EXPECT_NEAR(inst.blendResult.localTransforms[0].m[3][0], 0.0f, 1e-4f);
}

// ============================================================================
// 3. P0-6 / AU-HIGH-18: IK weight==0 no-op and weight==0.5 linear (not 0.25)
// ============================================================================

TEST(Wave2AnimAi_IKWeightZeroNoOpAndHalfLinear)
{
    using namespace Spark::Animation;

    Skeleton skel;
    Bone head;
    head.name = "head";
    head.parentIndex = -1;
    head.localBindPose = MakeIdentity();
    head.offsetMatrix = MakeIdentity();
    skel.bones = {head};
    skel.boneNameToIndex["head"] = 0;

    // Test weight == 0.0f is an exact no-op
    {
        AnimationInstance inst;
        inst.skeleton = &skel;
        IKChain look;
        look.type = IKType::LookAt;
        look.enabled = true;
        look.weight = 0.0f;
        look.boneIndices = {0};
        look.targetPosition = {10.0f, 0.0f, 0.0f}; // 90 deg right from +Z
        inst.ikChains.push_back(look);

        inst.Update(0.016f);
        // Forward (+Z) must remain (0, 0, 1) untouched
        EXPECT_NEAR(inst.blendResult.localTransforms[0].m[2][0], 0.0f, 1e-4f);
        EXPECT_NEAR(inst.blendResult.localTransforms[0].m[2][2], 1.0f, 1e-4f);
    }

    // Test weight == 0.5f rotates 45 deg (linear 0.5), NOT 22.5 deg (double-weighted 0.25)!
    {
        AnimationInstance inst;
        inst.skeleton = &skel;
        IKChain look;
        look.type = IKType::LookAt;
        look.enabled = true;
        look.weight = 0.5f;
        look.boneIndices = {0};
        look.targetPosition = {10.0f, 0.0f, 0.0f}; // 90 deg from +Z to +X
        inst.ikChains.push_back(look);

        inst.Update(0.016f);
        const float fx = inst.blendResult.localTransforms[0].m[2][0];
        const float fz = inst.blendResult.localTransforms[0].m[2][2];
        // sin(45 deg) = cos(45 deg) ~= 0.7071; double-weighting would yield sin(22.5 deg) ~= 0.3827!
        EXPECT_NEAR(fx, 0.7071f, 0.03f);
        EXPECT_NEAR(fz, 0.7071f, 0.03f);
    }
}

// ============================================================================
// 4. P0-6 / S4-HIGH-10: Parent-rotated FABRIK local-space solve & OOB guard
// ============================================================================

TEST(Wave2AnimAi_FABRIKParentRotatedLocalSpaceAndOOBGuard)
{
    using namespace Spark::Animation;

    // 4-bone skeleton: bone 0 (hip) rotated +90 deg around Y,
    // bones 1->2->3 form a 2-segment arm along local +X (world -Z).
    Skeleton skel;
    skel.bones.resize(4);
    for (size_t i = 0; i < 4; ++i)
    {
        skel.bones[i].parentIndex = (i == 0) ? -1 : static_cast<int32_t>(i - 1);
        skel.bones[i].localBindPose = (i <= 1) ? MakeIdentity() : MakeTranslation(1.0f, 0.0f, 0.0f);
        skel.bones[i].offsetMatrix = MakeIdentity();
    }

    std::vector<XMFLOAT4X4> locals(4);
    XMStoreFloat4x4(&locals[0], XMMatrixRotationY(XM_PIDIV2));
    locals[1] = MakeIdentity();
    locals[2] = MakeTranslation(1.0f, 0.0f, 0.0f);
    locals[3] = MakeTranslation(1.0f, 0.0f, 0.0f);

    // Target straight up at (0, 2, 0) (reachable at exact full extension = 2.0)
    IKChain chain;
    chain.type = IKType::FABRIK;
    chain.enabled = true;
    chain.weight = 1.0f;
    chain.boneIndices = {1, 2, 3};
    chain.targetPosition = {0.0f, 2.0f, 0.0f};
    chain.maxIterations = 15;
    chain.tolerance = 0.005f;

    AnimationEvaluator::SolveFABRIK(locals, skel, chain);

    const XMFLOAT3 handPos = ComputeBoneWorldPos(locals, skel, 3);
    EXPECT_NEAR(handPos.x, 0.0f, 0.05f);
    EXPECT_NEAR(handPos.y, 2.0f, 0.05f);
    EXPECT_NEAR(handPos.z, 0.0f, 0.05f);

    // S4-HIGH-10 OOB guard: localTransforms smaller than skeleton.bones must safely no-op
    std::vector<XMFLOAT4X4> tooSmall(2, MakeIdentity());
    EXPECT_NO_THROW(AnimationEvaluator::SolveFABRIK(tooSmall, skel, chain));
    EXPECT_NO_THROW(AnimationEvaluator::SolveTwoBoneIK(tooSmall, skel, chain));
    EXPECT_NO_THROW(AnimationEvaluator::SolveLookAtIK(tooSmall, skel, chain));

    // Zero-length target == rootPos must produce finite transforms (no NaN)
    chain.targetPosition = ComputeBoneWorldPos(locals, skel, 1);
    AnimationEvaluator::SolveFABRIK(locals, skel, chain);
    EXPECT_TRUE(std::isfinite(locals[1].m[0][0]));
}

// ============================================================================
// 5. P0-6: BlendSpace2D CCW triangulation, 1D collinear, and out-of-hull clamp
// ============================================================================

TEST(Wave2AnimAi_BlendSpaceCollinearAndOutOfHullClamp)
{
    using namespace Spark::Animation;

    // 1D collinear samples must interpolate smoothly instead of failing triangulation
    BlendSpace2D linearBS("LinearSpeed");
    linearBS.AddSample({0.0f, 0.0f}, "Idle", 1.0f);
    linearBS.AddSample({1.0f, 0.0f}, "Walk", 1.0f);
    linearBS.AddSample({2.0f, 0.0f}, "Run", 1.5f);

    const auto mid = linearBS.Evaluate(1.5f, 0.0f);
    ASSERT_EQ(mid.animations.size(), static_cast<size_t>(2));
    float wSum = 0.0f;
    for (const auto& a : mid.animations)
    {
        wSum += a.weight;
        EXPECT_NEAR(a.weight, 0.5f, 0.02f);
    }
    EXPECT_NEAR(wSum, 1.0f, 0.01f);

    // 2D triangle: out-of-hull query midway past edge (0,0)-(2,0) must blend 50/50 along that edge
    BlendSpace2D triBS("TriLocomotion");
    triBS.AddSample({0.0f, 0.0f}, "A", 1.0f);
    triBS.AddSample({2.0f, 0.0f}, "B", 1.0f);
    triBS.AddSample({1.0f, 2.0f}, "C", 1.0f);

    const auto outside = triBS.Evaluate(1.0f, -5.0f);
    ASSERT_EQ(outside.animations.size(), static_cast<size_t>(2));
    float wA = 0.0f;
    float wB = 0.0f;
    for (const auto& a : outside.animations)
    {
        if (a.animationName == "A")
            wA = a.weight;
        if (a.animationName == "B")
            wB = a.weight;
    }
    EXPECT_NEAR(wA, 0.5f, 0.02f);
    EXPECT_NEAR(wB, 0.5f, 0.02f);
}

// ============================================================================
// 6. P1-3 / AU-HIGH-20 / S4-MED-05: DestructionSystem entity 0 + colliders + hide
// ============================================================================

TEST(Wave2AnimAi_DestructionEntityZeroColliderAndReflectedComponent)
{
    ScopedDestructionReset guard;
    World world;
    auto& sys = Spark::DestructionSystem::GetInstance();
    sys.Shutdown();
    sys.Initialize();
    sys.SetWorld(&world);

    // First entity in a fresh EnTT World has ID 0!
    const EntityID crate = world.CreateEntity("CrateZero");
    ASSERT_EQ(static_cast<uint32_t>(crate), 0u);
    auto& tf = world.AddComponent<Transform>(crate);
    tf.position = {12.0f, 3.0f, -4.0f};
    auto& mr = world.AddComponent<MeshRenderer>(crate);
    mr.meshPath = "crate.mesh";
    mr.visible = true;
    world.AddComponent<ColliderComponent>(crate);

    // Use reflected ::DestructibleComponent (AU-HIGH-20)
    auto& dest = world.AddComponent<::DestructibleComponent>(crate);
    dest.health = 50.0f;
    dest.maxHealth = 50.0f;
    dest.fracturePattern = "wooden_crate";
    dest.generateColliders = true;

    DirectX::XMFLOAT3 eventPos{0, 0, 0};
    sys.OnDestruction([&](const Spark::DestructionEvent& ev) { eventPos = ev.position; });

    // ForceDestroy must read entity's Transform::position (12, 3, -4), NOT {0,0,0}!
    sys.ForceDestroy(static_cast<uint32_t>(crate), 25.0f);

    EXPECT_NEAR(eventPos.x, 12.0f, 1e-3f);
    EXPECT_NEAR(eventPos.y, 3.0f, 1e-3f);
    EXPECT_NEAR(eventPos.z, -4.0f, 1e-3f);

    // Intact crate mesh hidden & collider removed
    EXPECT_FALSE(mr.visible);
    EXPECT_FALSE(world.HasComponent<ColliderComponent>(crate));

    // Spawned debris pieces must carry ColliderComponent alongside RigidBodyComponent
    EXPECT_EQ(sys.GetActiveDebrisCount(), static_cast<size_t>(4));
    int debrisWithCollider = 0;
    auto debrisView = world.GetEntitiesWith<RigidBodyComponent, ColliderComponent>();
    for (auto e : debrisView)
    {
        if (e != crate)
            ++debrisWithCollider;
    }
    EXPECT_EQ(debrisWithCollider, 4);

    // Expire all debris and confirm ECS debris entities are destroyed cleanly
    sys.Update(30.0f);
    EXPECT_EQ(sys.GetActiveDebrisCount(), static_cast<size_t>(0));
}

// ============================================================================
// 7. P1-4: Sequencer EntityTransformTrack & EntityPropertyTrack wiring
// ============================================================================

TEST(Wave2AnimAi_SequencerEntityTransformAndPropertyTracks)
{
    ScopedSequencerReset guard;
    World world;
    const EntityID actor = world.CreateEntity("CutsceneActor");
    auto& tf = world.AddComponent<Transform>(actor);
    tf.position = {0.0f, 0.0f, 0.0f};
    auto& mr = world.AddComponent<MeshRenderer>(actor);
    mr.worldMatrixDirty = false;
    mr.emissive = 0.0f;

    auto& mgr = Spark::Cinematic::SequencerManager::GetInstance();
    mgr.SetWorld(&world);
    auto* seq = mgr.CreateSequence("w2_entity_tracks");

    auto* tfTrack = seq->AddEntityTransformTrack("ActorMove", static_cast<uint32_t>(actor));
    tfTrack->AddPositionKeyframe({0.0f, {0.0f, 0.0f, 0.0f}});
    tfTrack->AddPositionKeyframe({2.0f, {10.0f, 4.0f, -6.0f}});

    auto* propTrack = seq->AddEntityPropertyTrack("ActorEmissive", static_cast<uint32_t>(actor), "emissive");
    propTrack->AddKeyframe({0.0f, 0.0f});
    propTrack->AddKeyframe({2.0f, 4.0f});

    seq->Play();
    mgr.Update(1.0f);

    EXPECT_NEAR(tf.position.x, 5.0f, 1e-3f);
    EXPECT_NEAR(tf.position.y, 2.0f, 1e-3f);
    EXPECT_NEAR(tf.position.z, -3.0f, 1e-3f);
    EXPECT_TRUE(mr.worldMatrixDirty);
    EXPECT_NEAR(mr.emissive, 2.0f, 1e-3f);
}

// ============================================================================
// 8. P1-4 / AU-MED-41 / S4-HIGH-01: Sequencer t==0 cue, loop wrap, paused SetTime
// ============================================================================

TEST(Wave2AnimAi_SequencerZeroCueLoopWrapAndPausedSetTimeCamera)
{
    ScopedSequencerReset guard;
    auto& mgr = Spark::Cinematic::SequencerManager::GetInstance();
    auto* seq = mgr.CreateSequence("w2_cues_loop");
    seq->SetLooping(true);

    auto* camTrack = seq->AddCameraTrack("Cam");
    camTrack->AddKeyframe(
        {0.0f, {0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, 60.0f, 0.0f, Spark::Cinematic::InterpolationMode::Linear});
    camTrack->AddKeyframe(
        {1.0f, {10.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, 90.0f, 0.0f, Spark::Cinematic::InterpolationMode::Linear});

    auto* evTrack = seq->AddEventTrack("Events");
    evTrack->AddCue({0.0f, "start_cue", ""});
    evTrack->AddCue({0.2f, "early_cue", ""});
    evTrack->AddCue({0.9f, "late_cue", ""});

    std::vector<std::string> fired;
    seq->SetEventCallback(
        [&](const std::string& name, const std::string&)
        {
            fired.push_back(name);
            // Re-entrant mutation of SequencerManager during Update must not crash (S4-HIGH-01)
            if (name == "start_cue")
            {
                mgr.CreateSequence("w2_spawned_reentrantly");
            }
        });

    // Paused / Stopped SetTime must still update cached camera state (AU-MED-41)
    seq->SetTime(0.5f);
    const auto* scrubbedCam = seq->GetCurrentCameraState();
    ASSERT_TRUE(scrubbedCam != nullptr);
    EXPECT_NEAR(scrubbedCam->position.x, 5.0f, 1e-3f);
    EXPECT_NEAR(scrubbedCam->fov, 75.0f, 1e-3f);

    // Start playback: first tick [0.0, 0.5] must fire t==0.0 "start_cue" and "early_cue"
    seq->Play();
    mgr.Update(0.5f);
    ASSERT_EQ(fired.size(), static_cast<size_t>(2));
    EXPECT_EQ(fired[0], std::string("start_cue"));
    EXPECT_EQ(fired[1], std::string("early_cue"));

    // Cross loop boundary [0.5 -> 1.3 => wrapped 0.3]: must fire late_cue (0.9), start_cue (0.0), early_cue (0.2)!
    fired.clear();
    mgr.Update(0.8f);
    ASSERT_EQ(fired.size(), static_cast<size_t>(3));
    EXPECT_EQ(fired[0], std::string("late_cue"));
    EXPECT_EQ(fired[1], std::string("start_cue"));
    EXPECT_EQ(fired[2], std::string("early_cue"));
    EXPECT_NEAR(seq->GetCurrentPlaybackTime(), 0.3f, 1e-3f);
}

// ============================================================================
// 9. DB-SEC-06 / S4-MED-04: NavMeshFormat 1e20f finite coordinate UB-free welding
// ============================================================================

TEST(Wave2AnimAi_NavMeshFormatExtremeFiniteCoordinatesSafe)
{
    using namespace Spark::AI;

    NavMeshData mesh;
    // Two normal adjacent triangles plus two triangles with extreme 1e20f coordinates
    mesh.vertices = {
        {{0.0f, 0.0f, 0.0f}},  {{1.0f, 0.0f, 0.0f}},  {{0.0f, 0.0f, 1.0f}},  {{1.0f, 0.0f, 1.0f}},
        {{1e20f, 0.0f, 0.0f}}, {{1e20f, 1.0f, 0.0f}}, {{1e20f, 0.0f, 1.0f}}, {{-1e20f, 0.0f, 0.0f}},
    };

    NavTriangle t0{};
    t0.indices[0] = 0;
    t0.indices[1] = 1;
    t0.indices[2] = 2;
    NavTriangle t1{};
    t1.indices[0] = 1;
    t1.indices[1] = 3;
    t1.indices[2] = 2;
    NavTriangle tHuge{};
    tHuge.indices[0] = 4;
    tHuge.indices[1] = 5;
    tHuge.indices[2] = 6;
    NavTriangle tNegHuge{};
    tNegHuge.indices[0] = 7;
    tNegHuge.indices[1] = 5;
    tNegHuge.indices[2] = 6;
    mesh.triangles = {t0, t1, tHuge, tNegHuge};

    EXPECT_NO_THROW(RebuildTriangleAdjacency(mesh));
    // Normal quad triangles must still weld and link cleanly
    EXPECT_EQ(mesh.triangles[0].neighborTriangles[0], 1u);
    EXPECT_EQ(mesh.triangles[1].neighborTriangles[0], 0u);
    // Out-of-range (>1e7f) triangles must be safely rejected without UB or bogus links
    EXPECT_EQ(mesh.triangles[2].neighborTriangles[0], UINT32_MAX);
    EXPECT_EQ(mesh.triangles[3].neighborTriangles[0], UINT32_MAX);
}

// ============================================================================
// 10. AU-MED-42 / AU-HIGH-16 / S4-HIGH-07: AISystem UnregisterBehavior & NavQuery ownership
// ============================================================================

TEST(Wave2AnimAi_AISystemUnregisterBehaviorAndOwnedNavQueries)
{
    using namespace Spark::AI;

    World world;
    AISystem aiSystem;

    int tickCount = 0;
    auto tree = std::make_unique<BehaviorTree>("w2_guard");
    tree->SetRoot(std::make_unique<ActionNode>("TickProbe",
                                               [&](float, Blackboard&)
                                               {
                                                   ++tickCount;
                                                   return NodeStatus::Success;
                                               }));
    aiSystem.RegisterBehavior("w2_guard", std::move(tree));
    EXPECT_EQ(aiSystem.GetRegisteredBehaviorCount(), static_cast<size_t>(1));

    const EntityID agent = world.CreateEntity("GuardA");
    world.AddComponent<Transform>(agent).position = {0.0f, 0.0f, 0.0f};
    auto& ai = world.AddComponent<Spark::AI::AIComponent>(agent);
    ai.behaviorTreeName = "w2_guard";

    aiSystem.Update(world, 0.016f);
    EXPECT_EQ(tickCount, 1);
    EXPECT_TRUE(ai.behaviorTreeHandle.IsValid());

    // Inline UnregisterBehavior removes template and retires instances cleanly
    EXPECT_TRUE(aiSystem.UnregisterBehavior("w2_guard"));
    EXPECT_FALSE(aiSystem.UnregisterBehavior("w2_guard"));
    EXPECT_EQ(aiSystem.GetRegisteredBehaviorCount(), static_cast<size_t>(0));

    // Next Update must safely invalidate the stale handle instead of dereferencing freed memory
    aiSystem.Update(world, 0.016f);
    EXPECT_FALSE(ai.behaviorTreeHandle.IsValid());
    EXPECT_EQ(tickCount, 1);

    // Also verify ECS::AIUpdateSystem lazily instantiates behaviorTreeName via EngineContext (AU-HIGH-16)
    int ecsTickCount = 0;
    auto ecsTree = std::make_unique<BehaviorTree>("w2_ecs_patrol");
    ecsTree->SetRoot(std::make_unique<ActionNode>("EcsProbe",
                                                  [&](float, Blackboard&)
                                                  {
                                                      ++ecsTickCount;
                                                      return NodeStatus::Success;
                                                  }));
    aiSystem.RegisterBehavior("w2_ecs_patrol", std::move(ecsTree));

    EngineContext ctx;
    ctx.SetAI(&aiSystem);
    ScopedInjectedContext inject(&ctx);

    const EntityID ecsAgent = world.CreateEntity("EcsGuard");
    world.AddComponent<Transform>(ecsAgent);
    auto& ecsAi = world.AddComponent<::AIComponent>(ecsAgent);
    ecsAi.behaviorTreeName = "w2_ecs_patrol";

    Spark::ECS::AIUpdateSystem ecsAiSys;
    ecsAiSys.Update(world, 0.016f);
    EXPECT_TRUE(ecsAi.behaviorTreeHandle.IsValid());
    EXPECT_EQ(ecsTickCount, 1);
}

// ============================================================================
// 11. Inline DialogueSystem::UnregisterTree ends active conversation safely
// ============================================================================

TEST(Wave2AnimAi_DialogueUnregisterTreeEndsActiveConversation)
{
    Spark::DialogueSystem dlg;
    auto tree = std::make_unique<Spark::DialogueTree>();
    tree->SetStartNodeId("n1");
    Spark::DialogueNode n1;
    n1.id = "n1";
    n1.type = Spark::DialogueNodeType::Text;
    n1.text = "Greetings";
    tree->AddNode(n1);

    dlg.RegisterTree("w2_merchant", std::move(tree));
    ASSERT_TRUE(dlg.StartConversation("w2_merchant"));
    EXPECT_TRUE(dlg.IsConversationActive());

    std::string endedTree;
    dlg.OnConversationEnded([&](const std::string& id) { endedTree = id; });

    EXPECT_TRUE(dlg.UnregisterTree("w2_merchant"));
    EXPECT_FALSE(dlg.IsConversationActive());
    EXPECT_EQ(endedTree, std::string("w2_merchant"));
    EXPECT_FALSE(dlg.UnregisterTree("w2_merchant"));
    EXPECT_FALSE(dlg.StartConversation("w2_merchant"));
}

// ============================================================================
// 12. LocalizationSystem regional fallback chain: fr-CA -> fr -> en
// ============================================================================

TEST(Wave2AnimAi_LocalizationLocaleFallbackChain)
{
    auto& loc = Spark::LocalizationSystem::Get();
    const std::string prevLang = loc.GetCurrentLanguage();

    ScopedTempFile enFile("spark_w2_loc_en.json",
                          R"({"w2.only_en":"EnglishOnly","w2.fr_base":"BaseEn","w2.fr_ca":"RegionEn"})");
    ScopedTempFile frFile("spark_w2_loc_fr.json", R"({"w2.fr_base":"BonjourBase","w2.fr_ca":"BonjourBase"})");
    ScopedTempFile frCaFile("spark_w2_loc_fr_ca.json", R"({"w2.fr_ca":"AlloQuebec"})");

    ASSERT_TRUE(loc.LoadLanguage("en", enFile.path.string()));
    ASSERT_TRUE(loc.LoadLanguage("fr", frFile.path.string()));
    ASSERT_TRUE(loc.LoadLanguage("fr-CA", frCaFile.path.string()));

    loc.SetFallbackLanguage("en");
    ASSERT_TRUE(loc.SetCurrentLanguage("fr-CA"));

    // Exact regional match
    EXPECT_EQ(loc.GetString("w2.fr_ca"), std::string("AlloQuebec"));
    // Region-stripped parent match (fr-CA -> fr)
    EXPECT_EQ(loc.GetString("w2.fr_base"), std::string("BonjourBase"));
    // Default fallback match (fr-CA -> fr -> en)
    EXPECT_EQ(loc.GetString("w2.only_en"), std::string("EnglishOnly"));
    // Unknown key falls back to key itself
    EXPECT_EQ(loc.GetString("w2.missing"), std::string("w2.missing"));

    if (!prevLang.empty())
    {
        loc.SetCurrentLanguage(prevLang);
    }
}

// ============================================================================
// 13. P1-7.1: WorldOriginSystem > 50 km double precision, invalid parent, dirty flag
// ============================================================================

TEST(Wave2AnimAi_WorldOriginDoublePrecisionInvalidParentAndDirtyFlag)
{
    Spark::World::WorldOriginSystem origin;
    entt::registry registry;

    // Entity with an invalid/destroyed parent handle must be treated as a root and shifted!
    const auto deadParent = registry.create();
    registry.destroy(deadParent);

    const auto orphan = registry.create();
    auto& orphanTf = registry.emplace<Transform>(orphan);
    orphanTf.position = {100.0f, 0.0f, 0.0f};
    orphanTf.parent = deadParent;
    auto& orphanMr = registry.emplace<MeshRenderer>(orphan);
    orphanMr.worldMatrixDirty = false;

    // Accumulate > 50 km using 500 rebases of 100.001f (would drift noticeably in float)
    for (int i = 0; i < 500; ++i)
    {
        origin.ForceRebase(registry, {100.001f, 0.0f, 0.0f});
    }

    const auto accD = origin.GetAccumulatedOffsetDouble();
    const double expectedX = 500.0 * static_cast<double>(100.001f);
    EXPECT_NEAR(accD.x, expectedX, 1e-4);
    EXPECT_GT(accD.x, 50000.0);

    // Double round-trip at > 50 km stays sub-millimeter accurate
    const Spark::World::Double3 absPos = origin.LocalToAbsoluteDouble({1.25f, -2.5f, 3.75f});
    const XMFLOAT3 backLocal = origin.AbsoluteDoubleToLocal(absPos);
    EXPECT_NEAR(backLocal.x, 1.25f, 1e-4f);
    EXPECT_NEAR(backLocal.y, -2.5f, 1e-4f);
    EXPECT_NEAR(backLocal.z, 3.75f, 1e-4f);

    // Orphan entity was shifted and its MeshRenderer marked dirty
    EXPECT_TRUE(orphanMr.worldMatrixDirty);
    EXPECT_LT(orphanTf.position.x, -49000.0f);
}

// ============================================================================
// 14. S4-HIGH-01: ReactiveSystem re-entrant callback safety & Connect auto-disconnect
// ============================================================================

TEST(Wave2AnimAi_ReactiveSystemReentrantCallbackAndReconnectSafe)
{
    World world;
    ReentrantTransformReactive reactive;

    // Calling Connect twice must auto-disconnect first (no duplicate callbacks)
    reactive.Connect(world.GetRegistry());
    reactive.Connect(world.GetRegistry());

    const EntityID first = world.CreateEntity("First");
    world.AddComponent<Transform>(first);

    // Only 1 pending change (proving Connect disconnected the previous binding)
    EXPECT_EQ(reactive.GetPendingChangeCount(), static_cast<size_t>(1));

    // Update spawns 32 new Transform entities re-entrantly inside OnComponentChanged
    EXPECT_NO_THROW(reactive.Update(world, 0.016f));
    EXPECT_EQ(reactive.callbackCount, 1);
    // The 32 re-entrantly created components were preserved in m_changes for the next frame!
    EXPECT_EQ(reactive.GetPendingChangeCount(), static_cast<size_t>(32));

    reactive.Update(world, 0.016f);
    EXPECT_EQ(reactive.callbackCount, 33);
    EXPECT_EQ(reactive.GetPendingChangeCount(), static_cast<size_t>(0));
}

// ============================================================================
// 15. S4-HIGH-06: ParallelSystemExecutor duplicate rejection & pool pre-warming
// ============================================================================

TEST(Wave2AnimAi_ParallelSystemExecutorDuplicateRejectAndPoolPrewarm)
{
    Spark::ECS::ParallelSystemExecutor executor;
    ParallelViewProbeSystem sysA("ProbeA", true);
    ParallelViewProbeSystem sysB("ProbeB", false);

    EXPECT_TRUE(executor.DeclareAccess(
        &sysA, {std::type_index(typeid(Transform)), std::type_index(typeid(LightComponent))}, {}));
    // Duplicate registration of same system pointer must be rejected
    EXPECT_FALSE(executor.DeclareAccess(
        &sysA, {std::type_index(typeid(Transform)), std::type_index(typeid(LightComponent))}, {}));
    EXPECT_FALSE(executor.DeclareAccess(static_cast<Spark::ECS::ISystem*>(nullptr), {}, {}));
    EXPECT_TRUE(
        executor.DeclareAccess(&sysB, {std::type_index(typeid(Transform)), std::type_index(typeid(TagComponent))}, {}));
    EXPECT_EQ(executor.GetRegisteredSystemCount(), static_cast<size_t>(2));

    // Both are read-only so they schedule into 1 parallel batch
    executor.BuildSchedule();
    EXPECT_EQ(executor.GetBatchCount(), static_cast<size_t>(1));

    auto& jobs = Spark::JobSystem::Get();
    const bool initializedHere = !jobs.IsInitialized();
    if (initializedHere)
    {
        jobs.Initialize(2);
    }

    // Fresh World with ZERO LightComponent/TagComponent pools yet: PrewarmPools runs on main thread
    World world;
    const EntityID e = world.CreateEntity("PrewarmEntity");
    world.AddComponent<Transform>(e);

    EXPECT_NO_THROW(executor.Execute(world, 0.016f));
    EXPECT_EQ(sysA.runs.load(), 1);
    EXPECT_EQ(sysB.runs.load(), 1);

    if (initializedHere)
    {
        jobs.Shutdown();
    }
}

// ============================================================================
// 17. S4-HIGH-01 / S4-MED-05: EventResponseSystem nested Delay & re-entrant safety
// ============================================================================

TEST(Wave2AnimAi_EventResponseNestedDelayAndNullEntitySafe)
{
    auto& ers = Spark::Gameplay::EventResponseSystem::GetInstance();
    ers.Shutdown();
    ers.Initialize();
    ers.ClearRules();

    // A rule with two chained Delay actions exercises delayed-batch extraction while pushing a new batch
    Spark::Gameplay::EventResponseRule rule;
    rule.name = "w2_chained_delay";
    rule.trigger = Spark::Gameplay::EventTriggerType::OnCustom;
    rule.triggerParam = "start_chain";
    rule.actions.push_back({Spark::Gameplay::ActionType::Delay, {0.1}});
    rule.actions.push_back({Spark::Gameplay::ActionType::SetWorldFlag, {std::string("w2_step1"), int64_t{1}}});
    rule.actions.push_back({Spark::Gameplay::ActionType::Delay, {0.1}});
    rule.actions.push_back({Spark::Gameplay::ActionType::SetWorldFlag, {std::string("w2_step2"), int64_t{1}}});
    ers.AddRule(std::move(rule));

    Spark::Gameplay::ConditionSystem::GetInstance().SetFlag("w2_step1", false);
    Spark::Gameplay::ConditionSystem::GetInstance().SetFlag("w2_step2", false);

    ers.FireCustomEvent("start_chain", static_cast<uint32_t>(entt::null));
    EXPECT_NO_THROW(ers.Update(0.15f));
    EXPECT_TRUE(Spark::Gameplay::ConditionSystem::GetInstance().GetFlag("w2_step1"));
    EXPECT_FALSE(Spark::Gameplay::ConditionSystem::GetInstance().GetFlag("w2_step2"));

    EXPECT_NO_THROW(ers.Update(0.15f));
    EXPECT_TRUE(Spark::Gameplay::ConditionSystem::GetInstance().GetFlag("w2_step2"));

    ers.ClearRules();
    ers.Shutdown();
}

// ============================================================================
// 16. S4-HIGH-01 / S4-MED-04: ProximityTriggerSystem & SpatialGrid re-entrancy + clamp
// ============================================================================

TEST(Wave2AnimAi_ProximityTriggerAndSpatialGridReentrantAndNonFiniteSafe)
{
    // ProximityTriggerSystem::EnableTrigger(id, false) must be safe if onExit removes the trigger
    auto& triggers = Spark::World::ProximityTriggerSystem::GetInstance();
    triggers.Initialize();

    uint32_t tid = 0;
    int exitCount = 0;
    tid = triggers.CreateSphereTrigger({0.0f, 0.0f, 0.0f}, 5.0f, nullptr,
                                       [&](uint32_t triggerId, uint32_t /*entityId*/)
                                       {
                                           ++exitCount;
                                           triggers.RemoveTrigger(triggerId);
                                       });

    triggers.Update({{1u, {0.0f, 0.0f, 0.0f}}, {2u, {1.0f, 0.0f, 0.0f}}});
    EXPECT_NO_THROW(triggers.EnableTrigger(tid, false));
    EXPECT_EQ(exitCount, 2);
    EXPECT_EQ(triggers.GetTotalTriggerCount(), 0u);
    triggers.Shutdown();

    // SpatialGrid: non-finite coords clamp safely and re-entrant RemoveEntity in VisitNearby is safe
    Spark::World::SpatialGrid grid(10.0f);
    const float nanVal = std::numeric_limits<float>::quiet_NaN();
    const float infVal = std::numeric_limits<float>::infinity();
    EXPECT_EQ(grid.WorldToCell(nanVal, infVal).x, 0);
    EXPECT_EQ(grid.WorldToCell(nanVal, infVal).z, 0);

    const auto e1 = static_cast<entt::entity>(10);
    const auto e2 = static_cast<entt::entity>(11);
    grid.AddEntity(e1, 1.0f, 1.0f);
    grid.AddEntity(e2, 2.0f, 2.0f);

    int visited = 0;
    grid.VisitNearby(0.0f, 0.0f, 10.0f,
                     [&](entt::entity entity)
                     {
                         ++visited;
                         grid.RemoveEntity(entity);
                     });
    EXPECT_EQ(visited, 2);
    EXPECT_EQ(grid.GetTrackedEntityCount(), 0);
}
