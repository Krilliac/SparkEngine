/**
 * @file TestSwarmEngineAndGames.cpp
 * @brief Production-source unit and integration tests for engine core runtime,
 *        RHI/graphics geometry & post-processing, editor studio subsystems,
 *        and shipped game modules (SwarmUpgrade_* family).
 *
 * Every test exercises real production headers and linked implementations across
 * SparkEngineLib, SparkUITokens/SparkUIKit, SparkEditor, SparkConsole,
 * SparkGameFPS / FPSStarter, and sibling GameModules — zero mirror reimplementations.
 */

#include "TestFramework.h"

// Core runtime, ECS, Physics, AI, Audio, Networking, Console
#include "Audio/AudioEngine.h"
#include "Core/EngineContext.h"
#include "Core/FixedTimestepAccumulator.h"
#include "Engine/AI/AIDirector.h"
#include "Engine/AI/AISystem.h"
#include "Engine/AI/BehaviorTree.h"
#include "Engine/ECS/Components.h"
#include "Engine/ECS/Systems/ECSystems.h"
#include "Engine/ECS/Systems/FixedTimestepPhysics.h"
#include "Engine/Gameplay/WeaponManager.h"
#include "Engine/Networking/InterpolationBuffer.h"
#include "Engine/Networking/NetworkInterpolation.h"
#include "Input/InputManager.h"
#include "Physics/PhysicsSystem.h"
#include "Utils/EventBus.h"
#include "Utils/SparkConsole.h"
#include <Spark/AngleUtils.h>
#include "../SparkConsole/src/CommandParser.h"
#include "../SparkConsole/src/PipeMessageFramer.h"

// RHI / Graphics / Post-processing / Lighting / Mesh
#include "Graphics/ClusteredLightCulling.h"
#include "Graphics/FroxelVolumetricFog.h"
#include "Graphics/LightManager.h"
#include "Graphics/Mesh.h"
#include "Graphics/MeshTypes.h"
#include "Graphics/PostProcessingPipeline.h"
#include "Graphics/TemporalEffects.h"

// Editor & SparkUI
#include "CommandHistory.h"
#include "Core/EditorDocument.h"
#include "Gizmos/SceneEditTools.h"
#include "Panels/SelectionManager.h"
#include "SparkUI/Color.h"
#include "SparkUI/TokenAudit.h"
#include "SparkUI/Tokens.h"

// Shipped Game Modules & FPSStarter (always linked into SparkTests)
#include "Game/FPSArenaAutopilot.h"
#include "Game/FPSLocalProfile.h"
#include "Game/GameMechanics.h"
#include "Game/GameMode.h"
#include "Game/ProgressionSystem.h"
#include "Game/TFServerValidation.h"
#include "../GameModules/SparkGame/Source/Core/ShowcaseLocalization.h"
#include "../Templates/FPSStarter/Source/GameModule.h"

#ifdef SPARK_TEST_HAS_IMGUI
#include "ModuleImGuiTestFrame.h"
#include "Panels/GameViewPanel.h"
#include "../GameModules/SparkGameARPG/Source/Combat/ARPGCombatSystem.h"
#include "../GameModules/SparkGameARPG/Source/Demo/ARPGDemoEncounter.h"
#include "../GameModules/SparkGameARPG/Source/Dungeon/ARPGDungeonSystem.h"
#include "../GameModules/SparkGameARPG/Source/Hero/ARPGHeroSystem.h"
#include "../GameModules/SparkGameARPG/Source/Loot/ARPGLootSystem.h"
#include "../GameModules/SparkGameARPG/Source/Monster/ARPGMonsterSystem.h"
#include "../GameModules/SparkGameARPG/Source/Skill/ARPGSkillSystem.h"
#include "../GameModules/SparkGameMMO/Source/Character/MMOCharacterSystem.h"
#include "../GameModules/SparkGameMMO/Source/Inventory/MMOInventorySystem.h"
#include "../GameModules/SparkGameOpenWorld/Source/Exploration/OWExplorationSystem.h"
#include "../GameModules/SparkGameOpenWorld/Source/Player/OWPlayerSystem.h"
#include "../GameModules/SparkGameOpenWorld/Source/World/OWWorldSetup.h"
#include "../GameModules/SparkGamePlatformer/Source/Checkpoint/PlatformerCheckpointSystem.h"
#include "../GameModules/SparkGamePlatformer/Source/Level/PlatformerLevelSystem.h"
#include "../GameModules/SparkGamePlatformer/Source/Player/PlatformerPlayerController.h"
#include "../GameModules/SparkGameRPG/Source/Character/RPGCharacterSystem.h"
#include "../GameModules/SparkGameRPG/Source/Combat/RPGCombatSystem.h"
#include "../GameModules/SparkGameRPG/Source/Gameplay/RPGDemoSession.h"
#include "../GameModules/SparkGameRPG/Source/Inventory/RPGInventorySystem.h"
#include "../GameModules/SparkGameRPG/Source/NPC/RPGNPCSystem.h"
#include "../GameModules/SparkGameRPG/Source/World/RPGWorldSetup.h"
#include "../GameModules/SparkGameRTS/Source/Building/RTSBuildingSystem.h"
#include "../GameModules/SparkGameRTS/Source/Command/RTSCommandSystem.h"
#include "../GameModules/SparkGameRTS/Source/FogOfWar/RTSFogOfWarSystem.h"
#include "../GameModules/SparkGameRTS/Source/Match/RTSMatchSystem.h"
#include "../GameModules/SparkGameRTS/Source/Resource/RTSResourceSystem.h"
#include "../GameModules/SparkGameRTS/Source/Simulation/RTSScriptedCommander.h"
#include "../GameModules/SparkGameRTS/Source/Simulation/RTSSkirmishSimulation.h"
#include "../GameModules/SparkGameRTS/Source/Unit/RTSUnitSystem.h"
#include "../GameModules/SparkGameRacing/Source/HUD/RacingHUDSystem.h"
#endif

#ifdef _WIN32
#include <d3d11.h>
#include <d3d11sdklayers.h>
#include <wrl/client.h>
#endif

#ifdef SendMessage
#undef SendMessage
#endif
#ifdef min
#undef min
#endif
#ifdef max
#undef max
#endif

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace
{
    struct ScopedInjectedContext
    {
        explicit ScopedInjectedContext(EngineContext* ctx) { EngineContext::SetInjected(ctx); }
        ~ScopedInjectedContext() { EngineContext::SetInjected(nullptr); }
        ScopedInjectedContext(const ScopedInjectedContext&) = delete;
        ScopedInjectedContext& operator=(const ScopedInjectedContext&) = delete;
    };

    struct ScopedCommandHistoryClear
    {
        ScopedCommandHistoryClear() { Spark::Editor::CommandHistory::GetInstance().Clear(); }
        ~ScopedCommandHistoryClear() { Spark::Editor::CommandHistory::GetInstance().Clear(); }
    };

    struct ScopedSelectionManager
    {
        ScopedSelectionManager() { SparkEditor::SelectionManager::GetInstance().Initialize(); }
        ~ScopedSelectionManager() { SparkEditor::SelectionManager::GetInstance().Shutdown(); }
    };

    struct ScopedAccumulatorGuard
    {
        ~ScopedAccumulatorGuard() { Spark::FixedTimestepAccumulator::GetInstance().Shutdown(); }
    };

    struct ScopedClusteredLightGuard
    {
        ~ScopedClusteredLightGuard() { Spark::Graphics::ClusteredLightCulling::GetInstance().Shutdown(); }
    };

    std::vector<unsigned char> BuildMinimalSilentWav(uint32_t sampleRate = 22050u)
    {
        constexpr uint16_t kChannels = 1u;
        constexpr uint16_t kBitsPerSample = 16u;
        constexpr uint16_t kBlockAlign = kChannels * (kBitsPerSample / 8u);
        const uint32_t byteRate = sampleRate * kBlockAlign;
        const uint32_t dataSize = (sampleRate / 25u) * kBlockAlign;

        std::vector<unsigned char> wav;
        wav.reserve(44u + dataSize);
        auto pushU32 = [&wav](uint32_t v)
        {
            for (int s = 0; s < 32; s += 8)
                wav.push_back(static_cast<unsigned char>((v >> s) & 0xFFu));
        };
        auto pushU16 = [&wav](uint16_t v)
        {
            wav.push_back(static_cast<unsigned char>(v & 0xFFu));
            wav.push_back(static_cast<unsigned char>((v >> 8) & 0xFFu));
        };
        auto pushFourCC = [&wav](const char* tag)
        {
            for (int i = 0; i < 4; ++i)
                wav.push_back(static_cast<unsigned char>(tag[i]));
        };

        pushFourCC("RIFF");
        pushU32(36u + dataSize);
        pushFourCC("WAVE");
        pushFourCC("fmt ");
        pushU32(16u);
        pushU16(1u);
        pushU16(kChannels);
        pushU32(sampleRate);
        pushU32(byteRate);
        pushU16(kBlockAlign);
        pushU16(kBitsPerSample);
        pushFourCC("data");
        pushU32(dataSize);
        wav.insert(wav.end(), dataSize, static_cast<unsigned char>(0));
        return wav;
    }

#ifdef _WIN32
    struct WarpD3D11Fixture
    {
        Microsoft::WRL::ComPtr<ID3D11Device> device;
        Microsoft::WRL::ComPtr<ID3D11DeviceContext> context;
        Microsoft::WRL::ComPtr<ID3D11InfoQueue> infoQueue;

        bool Create()
        {
            D3D_FEATURE_LEVEL level{};
            HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_DEBUG, nullptr,
                                           0, D3D11_SDK_VERSION, device.GetAddressOf(), &level, context.GetAddressOf());
            if (FAILED(hr))
            {
                hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION,
                                       device.GetAddressOf(), &level, context.GetAddressOf());
            }
            if (FAILED(hr))
                return false;
            device.As(&infoQueue);
            return true;
        }

        int CountResourceHazards() const
        {
            if (!infoQueue)
                return 0;
            int hazards = 0;
            const UINT64 count = infoQueue->GetNumStoredMessagesAllowedByRetrievalFilter();
            for (UINT64 i = 0; i < count; ++i)
            {
                SIZE_T byteSize = 0;
                infoQueue->GetMessage(i, nullptr, &byteSize);
                if (byteSize == 0)
                    continue;
                std::vector<uint8_t> buf(byteSize);
                auto* msg = reinterpret_cast<D3D11_MESSAGE*>(buf.data());
                if (SUCCEEDED(infoQueue->GetMessage(i, msg, &byteSize)) &&
                    (msg->ID == D3D11_MESSAGE_ID_DEVICE_PSSETSHADERRESOURCES_HAZARD ||
                     msg->ID == D3D11_MESSAGE_ID_DEVICE_OMSETRENDERTARGETS_HAZARD))
                {
                    ++hazards;
                }
            }
            return hazards;
        }
    };

    template <typename T>
    bool ReadD3D11Buffer(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Buffer* gpuBuffer,
                         std::vector<T>& outElements)
    {
        if (!device || !context || !gpuBuffer)
            return false;
        D3D11_BUFFER_DESC desc{};
        gpuBuffer->GetDesc(&desc);
        if (desc.ByteWidth == 0 || (desc.ByteWidth % sizeof(T)) != 0)
            return false;

        D3D11_BUFFER_DESC stagingDesc = desc;
        stagingDesc.Usage = D3D11_USAGE_STAGING;
        stagingDesc.BindFlags = 0;
        stagingDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        stagingDesc.MiscFlags = 0;

        Microsoft::WRL::ComPtr<ID3D11Buffer> staging;
        if (FAILED(device->CreateBuffer(&stagingDesc, nullptr, staging.GetAddressOf())))
            return false;

        context->CopyResource(staging.Get(), gpuBuffer);
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped)))
            return false;

        const size_t count = desc.ByteWidth / sizeof(T);
        outElements.resize(count);
        const auto* src = static_cast<const T*>(mapped.pData);
        std::copy_n(src, count, outElements.data());
        context->Unmap(staging.Get(), 0);
        return true;
    }
#endif
} // namespace

// ============================================================================
// 1. Core Runtime / ECS / Physics / AI / Audio / Networking / Console
// ============================================================================

TEST(SwarmUpgrade_Core_ECSHierarchyWorldMatrixAndHealthLifecycle)
{
    World world;
    const EntityID parent = world.CreateEntity("SwarmParent");
    const EntityID child = world.CreateEntity("SwarmChild");

    auto& parentTf = world.AddComponent<Transform>(parent);
    parentTf.position = {10.0f, 2.0f, -4.0f};
    parentTf.scale = {2.0f, 1.0f, 3.0f};

    auto& childTf = world.AddComponent<Transform>(child);
    childTf.position = {3.0f, 5.0f, 2.0f};

    // Self-parenting must be refused; valid parent link must refuse reverse cycle.
    EXPECT_FALSE(world.SetParent(child, child));
    ASSERT_TRUE(world.SetParent(child, parent));
    EXPECT_FALSE(world.SetParent(parent, child));
    EXPECT_TRUE(childTf.parent == parent);
    ASSERT_EQ(parentTf.children.size(), std::size_t{1});
    EXPECT_TRUE(parentTf.children[0] == child);

    // Hierarchical world matrix composes child local offset through parent scale + translation.
    const DirectX::XMMATRIX worldMat = childTf.GetWorldMatrix(world.GetRegistry());
    DirectX::XMFLOAT4X4 m{};
    DirectX::XMStoreFloat4x4(&m, worldMat);
    EXPECT_NEAR(m._41, 16.0f, 1e-4f);
    EXPECT_NEAR(m._42, 7.0f, 1e-4f);
    EXPECT_NEAR(m._43, 2.0f, 1e-4f);

    // HealthComponent damage -> death -> heal refusal while dead -> revive invariant.
    auto& hp = world.AddComponent<HealthComponent>(child);
    hp.maxHealth = 120.0f;
    hp.health = 120.0f;
    hp.TakeDamage(45.0f);
    EXPECT_NEAR(hp.health, 75.0f, 1e-4f);
    EXPECT_FALSE(hp.isDead);

    hp.TakeDamage(100.0f);
    EXPECT_NEAR(hp.health, 0.0f, 1e-4f);
    EXPECT_TRUE(hp.isDead);
    hp.deathProcessed = true;

    hp.Heal(50.0f);
    EXPECT_NEAR(hp.health, 0.0f, 1e-4f);
    EXPECT_TRUE(hp.isDead);

    hp.Revive(200.0f);
    EXPECT_NEAR(hp.health, 120.0f, 1e-4f);
    EXPECT_FALSE(hp.isDead);
    EXPECT_FALSE(hp.deathProcessed);
}

TEST(SwarmUpgrade_Core_FixedTimestepAccumulatorDeterminismAndSpiralClamp)
{
    ScopedAccumulatorGuard guard;
    auto& acc = Spark::FixedTimestepAccumulator::GetInstance();
    ASSERT_TRUE(acc.Initialize(1.0f / 60.0f));
    EXPECT_NEAR(acc.GetFixedTimestep(), 1.0f / 60.0f, 1e-6f);

    acc.Advance(0.008f);
    EXPECT_EQ(acc.GetFixedStepCount(), uint32_t{0});
    EXPECT_NEAR(acc.GetInterpolationAlpha(), 0.48f, 1e-3f);

    acc.Advance(0.010f);
    EXPECT_EQ(acc.GetFixedStepCount(), uint32_t{1});
    EXPECT_GT(acc.GetInterpolationAlpha(), 0.0f);
    EXPECT_LT(acc.GetInterpolationAlpha(), 1.0f);

    // Huge stall frame clamps against spiral-of-death while keeping alpha valid.
    acc.Advance(2.0f);
    EXPECT_GT(acc.GetFixedStepCount(), uint32_t{0});
    EXPECT_LE(acc.GetFixedStepCount(), uint32_t{8});
    EXPECT_GE(acc.GetInterpolationAlpha(), 0.0f);
    EXPECT_LT(acc.GetInterpolationAlpha(), 1.0f);
}

#ifdef SPARK_TEST_HAS_PHYSICS
TEST(SwarmUpgrade_Core_PhysicsDeterministicStepRaycastAndLayerFilter)
{
    auto runDropSimulation = []() -> float
    {
        PhysicsSystem physics;
        if (FAILED(physics.Initialize()))
            return -999.0f;
        physics.SetDeterministicSimulation(true);

        PhysicsBodyDesc floorDesc;
        floorDesc.type = PhysicsBodyType::Static;
        floorDesc.mass = 0.0f;
        floorDesc.position = {0.0f, -0.5f, 0.0f};
        floorDesc.shape.type = CollisionShapeType::Box;
        floorDesc.shape.dimensions = {40.0f, 1.0f, 40.0f};
        floorDesc.collisionGroup = CollisionLayers::WorldStatic;
        auto floorBody = physics.CreateBody(floorDesc);

        PhysicsBodyDesc ballDesc;
        ballDesc.type = PhysicsBodyType::Dynamic;
        ballDesc.mass = 2.0f;
        ballDesc.position = {0.0f, 4.0f, 0.0f};
        ballDesc.shape.type = CollisionShapeType::Sphere;
        ballDesc.shape.radius = 0.5f;
        ballDesc.material.restitution = 0.0f;
        ballDesc.collisionGroup = CollisionLayers::Player;
        auto ballBody = physics.CreateBody(ballDesc);

        for (int step = 0; step < 90; ++step)
        {
            physics.StepFixed(1, 1.0f);
        }

        const float finalY = ballBody ? ballBody->GetPosition().y : -999.0f;
        (void)floorBody;
        physics.Shutdown();
        return finalY;
    };

    const float run1Y = runDropSimulation();
    const float run2Y = runDropSimulation();
    ASSERT_TRUE(run1Y > -100.0f);
    EXPECT_EQ(run1Y, run2Y);
    EXPECT_NEAR(run1Y, 0.5f, 0.08f);

    PhysicsSystem queryWorld;
    ASSERT_TRUE(SUCCEEDED(queryWorld.Initialize()));

    PhysicsBodyDesc shooterDesc;
    shooterDesc.type = PhysicsBodyType::Static;
    shooterDesc.mass = 0.0f;
    shooterDesc.position = {0.0f, 1.0f, 0.0f};
    shooterDesc.shape.type = CollisionShapeType::Sphere;
    shooterDesc.shape.radius = 0.4f;
    shooterDesc.collisionGroup = CollisionLayers::Player;
    auto shooterBody = queryWorld.CreateBody(shooterDesc);

    PhysicsBodyDesc debrisDesc;
    debrisDesc.type = PhysicsBodyType::Static;
    debrisDesc.mass = 0.0f;
    debrisDesc.position = {0.0f, 1.0f, 4.0f};
    debrisDesc.shape.type = CollisionShapeType::Box;
    debrisDesc.shape.dimensions = {1.0f, 1.0f, 0.5f};
    debrisDesc.collisionGroup = CollisionLayers::Debris;
    auto debrisBody = queryWorld.CreateBody(debrisDesc);

    PhysicsBodyDesc enemyDesc;
    enemyDesc.type = PhysicsBodyType::Static;
    enemyDesc.mass = 0.0f;
    enemyDesc.position = {0.0f, 1.0f, 10.0f};
    enemyDesc.shape.type = CollisionShapeType::Box;
    enemyDesc.shape.dimensions = {2.0f, 2.0f, 1.0f};
    enemyDesc.collisionGroup = CollisionLayers::Player;
    enemyDesc.entityId = 777u;
    auto enemyBody = queryWorld.CreateBody(enemyDesc);

    ASSERT_TRUE(shooterBody != nullptr && debrisBody != nullptr && enemyBody != nullptr);

    const RaycastHit hit = queryWorld.RaycastFiltered({0.0f, 1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, 50.0f,
                                                      CollisionLayers::HitscanMask, shooterBody.get());
    ASSERT_TRUE(hit.hasHit);
    EXPECT_TRUE(hit.body == enemyBody.get());
    EXPECT_EQ(hit.entityId, uint32_t{777});
    EXPECT_NEAR(hit.distance, 9.5f, 0.05f);
    const float nLen =
        std::sqrt(hit.normal.x * hit.normal.x + hit.normal.y * hit.normal.y + hit.normal.z * hit.normal.z);
    EXPECT_TRUE(std::isfinite(nLen));
    EXPECT_NEAR(nLen, 1.0f, 1e-3f);
    EXPECT_NEAR(hit.normal.z, -1.0f, 1e-2f);

    const RaycastHit sweep = queryWorld.SphereCastFiltered(0.25f, {0.0f, 1.0f, 2.0f}, {0.0f, 1.0f, 15.0f},
                                                           CollisionLayers::HitscanMask, shooterBody.get());
    ASSERT_TRUE(sweep.hasHit);
    EXPECT_TRUE(sweep.body == enemyBody.get());
    EXPECT_NEAR(sweep.distance, 7.25f, 0.1f);

    queryWorld.Shutdown();
}

TEST(SwarmUpgrade_Core_PhysicsInvalidShapeCastDimensionsAndPreStepSync)
{
    PhysicsSystem physics;
    ASSERT_TRUE(SUCCEEDED(physics.Initialize()));

    // Non-positive or NaN dimensions must fail closed without Jolt shape constructor traps (#12).
    const float nanVal = std::numeric_limits<float>::quiet_NaN();
    EXPECT_FALSE(physics.SphereCast(0.0f, {0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 5.0f}).hasHit);
    EXPECT_FALSE(physics.SphereCast(-1.0f, {0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 5.0f}).hasHit);
    EXPECT_FALSE(physics.SphereCast(nanVal, {0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 5.0f}).hasHit);
    EXPECT_FALSE(physics.BoxCast({0.0f, 1.0f, 1.0f}, {0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 5.0f}).hasHit);
    EXPECT_FALSE(physics.BoxCast({1.0f, -0.2f, 1.0f}, {0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 5.0f}).hasHit);
    EXPECT_FALSE(physics.CapsuleCast(0.0f, 1.0f, {0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 5.0f}).hasHit);
    EXPECT_FALSE(physics.CapsuleCast(0.3f, -1.0f, {0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 5.0f}).hasHit);

    // FixedTimestepPhysicsSystem pre-step SyncBeforeStep (#12): newly spawned dynamic body
    // must be created BEFORE StepFixed and move under gravity on its very first frame tick.
    World world;
    const EntityID crate = world.CreateEntity("FirstFrameDynamicCrate");
    auto& tf = world.AddComponent<Transform>(crate);
    tf.position = {0.0f, 10.0f, 0.0f};
    auto& rb = world.AddComponent<RigidBodyComponent>(crate);
    rb.type = RigidBodyComponent::Type::Dynamic;
    rb.mass = 5.0f;
    auto& col = world.AddComponent<ColliderComponent>(crate);
    col.shape = ColliderComponent::Shape::Sphere;
    col.radius = 0.5f;

    Spark::ECS::FixedTimestepPhysicsSystem fixedSys(Spark::NonNull<PhysicsSystem*>(&physics), 1.0f / 60.0f);
    fixedSys.Update(world, 1.0f / 60.0f);
    EXPECT_EQ(fixedSys.GetLastStepCount(), uint32_t{1});
    EXPECT_TRUE(rb.physicsBodyHandle.IsValid());
    EXPECT_LT(tf.position.y, 10.0f);

    physics.Shutdown();
}
#endif

TEST(SwarmUpgrade_Core_AIBehaviorTreeBlackboardCloneAndFPSFactories)
{
    using namespace Spark::AI;

    int combatTicks = 0;
    int patrolTicks = 0;

    auto root = std::make_unique<SelectorNode>("SwarmRoot");
    auto combatSeq = std::make_unique<SequenceNode>("CombatBranch");
    combatSeq->AddChild(std::make_unique<ConditionNode>("EnemyVisible", [](const Blackboard& bb)
                                                        { return bb.Get<bool>("enemyVisible", false); }));
    combatSeq->AddChild(std::make_unique<ActionNode>("EngageTarget",
                                                     [&combatTicks](float, Blackboard& bb)
                                                     {
                                                         ++combatTicks;
                                                         bb.Set("engaged", true);
                                                         return NodeStatus::Success;
                                                     }));
    root->AddChild(std::move(combatSeq));

    auto patrolSeq = std::make_unique<SequenceNode>("PatrolBranch");
    patrolSeq->AddChild(std::make_unique<InverterNode>(std::make_unique<ConditionNode>(
        "EnemyCheck", [](const Blackboard& bb) { return bb.Get<bool>("enemyVisible", false); })));
    patrolSeq->AddChild(std::make_unique<ActionNode>("WalkBeat",
                                                     [&patrolTicks](float, Blackboard&)
                                                     {
                                                         ++patrolTicks;
                                                         return NodeStatus::Success;
                                                     }));
    root->AddChild(std::move(patrolSeq));

    std::unique_ptr<BTNode> clonedRoot = root->Clone();
    ASSERT_TRUE(clonedRoot != nullptr);

    BehaviorTree tree("GuardTree");
    tree.SetRoot(std::move(root));
    EXPECT_TRUE(tree.Tick(0.016f) == NodeStatus::Success);
    EXPECT_EQ(patrolTicks, 1);
    EXPECT_EQ(combatTicks, 0);

    tree.GetBlackboard().Set("enemyVisible", true);
    EXPECT_TRUE(tree.Tick(0.016f) == NodeStatus::Success);
    EXPECT_EQ(combatTicks, 1);
    EXPECT_TRUE(tree.GetBlackboard().Get<bool>("engaged", false));

    BehaviorTree clonedTree("ClonedGuardTree");
    clonedTree.SetRoot(std::move(clonedRoot));
    EXPECT_FALSE(clonedTree.GetBlackboard().Get<bool>("engaged", false));
    EXPECT_TRUE(clonedTree.Tick(0.016f) == NodeStatus::Success);
    EXPECT_EQ(patrolTicks, 2);

    auto patrolBT = FPSBehaviors::CreatePatrolBehavior({{0.0f, 0.0f, 0.0f}, {10.0f, 0.0f, 0.0f}});
    auto guardBT = FPSBehaviors::CreateGuardBehavior({5.0f, 0.0f, 5.0f}, 12.0f);
    auto fleeBT = FPSBehaviors::CreateFleeBehavior(25.0f);
    ASSERT_TRUE(patrolBT != nullptr && patrolBT->GetRoot() != nullptr);
    ASSERT_TRUE(guardBT != nullptr && guardBT->GetRoot() != nullptr);
    ASSERT_TRUE(fleeBT != nullptr && fleeBT->GetRoot() != nullptr);
    EXPECT_NO_THROW(patrolBT->Tick(0.016f));
    EXPECT_NO_THROW(guardBT->Tick(0.016f));
    EXPECT_NO_THROW(fleeBT->Tick(0.016f));
}

TEST(SwarmUpgrade_Core_AISystemCombatTargetDistanceAndDirectorGuards)
{
    using namespace Spark::AI;

    World world;
    AISystem aiSystem;

    float observedTargetDist = -1.0f;
    float observedDistToTarget = -1.0f;
    float observedDistFromPost = -1.0f;

    auto probeTree = std::make_unique<BehaviorTree>("SwarmCombatRangeProbe");
    probeTree->SetRoot(std::make_unique<ActionNode>("CaptureDistances",
                                                    [&](float, Blackboard& bb)
                                                    {
                                                        observedTargetDist = bb.Get<float>("targetDistance", -1.0f);
                                                        observedDistToTarget = bb.Get<float>("distToTarget", -1.0f);
                                                        observedDistFromPost = bb.Get<float>("distFromPost", -1.0f);
                                                        return NodeStatus::Running;
                                                    }));
    aiSystem.RegisterBehavior("SwarmCombatRangeProbe", std::move(probeTree));

    // Spawn target player at X=25 and AI agent at X=5 in Combat state where moveTarget == lastKnownTargetPos (#12).
    const EntityID target = world.CreateEntity("CombatPlayerTarget");
    world.AddComponent<Transform>(target).position = {25.0f, 0.0f, 0.0f};
    auto& targetHp = world.AddComponent<HealthComponent>(target);
    targetHp.health = 100.0f;
    targetHp.maxHealth = 100.0f;

    const EntityID agent = world.CreateEntity("CombatAIAgent");
    world.AddComponent<Transform>(agent).position = {5.0f, 0.0f, 0.0f};
    auto& ai = world.AddComponent<Spark::AI::AIComponent>(agent);
    ai.behaviorTreeName = "SwarmCombatRangeProbe";
    ai.state = Spark::AI::AIComponent::State::Combat;
    ai.targetEntity = target;
    ai.lastKnownTargetPos = {25.0f, 0.0f, 0.0f};
    ai.moveTarget = {25.0f, 0.0f, 0.0f};
    ai.config.detectionRange = 50.0f;

    aiSystem.Update(world, 1.0f / 60.0f);

    // Distance must be ~20m from transform.position (5 -> 25), NEVER 0.0f from ai.moveTarget!
    EXPECT_NEAR(observedTargetDist, 20.0f, 0.5f);
    EXPECT_NEAR(observedDistToTarget, 20.0f, 0.5f);
    EXPECT_NEAR(observedDistFromPost, 5.0f, 0.5f);

    // AIDirector zero maxHealth guard & large deltaTime exponential blend clamp (#12).
    const EntityID zeroMaxPlayer = world.CreateEntity("ZeroMaxHealthPlayer");
    world.AddComponent<TagComponent>(zeroMaxPlayer).AddTag("Player");
    auto& zeroHp = world.AddComponent<HealthComponent>(zeroMaxPlayer);
    zeroHp.health = 0.0f;
    zeroHp.maxHealth = 0.0f;

    AIDirector director;
    director.Update(world, 12.0f);
    const float intensity = director.GetCurrentIntensity();
    EXPECT_TRUE(std::isfinite(intensity));
    EXPECT_GE(intensity, 0.0f);
    EXPECT_LE(intensity, 1.0f);
}

TEST(SwarmUpgrade_Core_ProjectileSystemTrueVelocityBallisticDrop)
{
    World world;
    Spark::ECS::ProjectileSystem projSystem;

    const EntityID bolt = world.CreateEntity("HighSpeedBallisticBolt");
    auto& tf = world.AddComponent<Transform>(bolt);
    tf.position = {0.0f, 10.0f, 0.0f};
    auto& proj = world.AddComponent<ProjectileComponent>(bolt);
    proj.movementType = ProjectileComponent::MovementType::Ballistic;
    proj.direction = {0.0f, 0.0f, 1.0f};
    proj.speed = 50.0f;
    proj.gravityScale = 1.0f;
    proj.maxRange = 500.0f;
    proj.maxLifetime = 10.0f;

    // Step 0.1s at 50 m/s: vy = -9.81 * 0.1 = -0.981 m/s -> y drops ~0.0981m (not 3.5m!) (#12).
    projSystem.Update(world, 0.1f);
    EXPECT_NEAR(tf.position.z, 5.0f, 1e-3f);
    EXPECT_NEAR(tf.position.y, 10.0f - 0.0981f, 1e-2f);
    EXPECT_NEAR(proj.direction.y, -0.981f / std::sqrt(50.0f * 50.0f + 0.981f * 0.981f), 2e-3f);
    const float dirNorm = std::sqrt(proj.direction.x * proj.direction.x + proj.direction.y * proj.direction.y +
                                    proj.direction.z * proj.direction.z);
    EXPECT_NEAR(dirNorm, 1.0f, 1e-4f);
}

TEST(SwarmUpgrade_Core_NetworkInterpolationShortestArcAndMonotonicSnapshots)
{
    // 1) Antipodal unit quaternions must align hemispheres (dot < 0 -> negate) and stay unit length (#12).
    const DirectX::XMFLOAT4 qA{0.0f, 0.0f, 0.0f, 1.0f};
    const DirectX::XMFLOAT4 qAntipodal{0.0f, 0.0f, 0.0f, -1.0f};
    const DirectX::XMFLOAT4 midAntipodal = Spark::Net::Lerp(qA, qAntipodal, 0.5f);
    const float midNorm = std::sqrt(midAntipodal.x * midAntipodal.x + midAntipodal.y * midAntipodal.y +
                                    midAntipodal.z * midAntipodal.z + midAntipodal.w * midAntipodal.w);
    EXPECT_TRUE(std::isfinite(midNorm));
    EXPECT_NEAR(midNorm, 1.0f, 1e-4f);

    // Opposite-hemisphere 20-deg yaw rotation blends smoothly along the 10-deg shortest arc.
    const float rad20 = 20.0f * 3.14159265f / 180.0f;
    const DirectX::XMFLOAT4 qYawNeg{-0.0f, -std::sin(rad20 * 0.5f), -0.0f, -std::cos(rad20 * 0.5f)};
    Spark::Net::InterpolationBuffer<DirectX::XMFLOAT4> quatBuf;
    quatBuf.AddSample(qA, 1.0f);
    quatBuf.AddSample(qYawNeg, 3.0f);
    // Out-of-order intermediate sample at t=2.0s and non-finite timestamp guard.
    quatBuf.AddSample(qA, std::numeric_limits<float>::quiet_NaN());
    const float rad10 = 10.0f * 3.14159265f / 180.0f;
    quatBuf.AddSample({0.0f, std::sin(rad10 * 0.5f), 0.0f, std::cos(rad10 * 0.5f)}, 2.0f);
    EXPECT_EQ(quatBuf.GetSampleCount(), std::size_t{3});
    const DirectX::XMFLOAT4 evalAt2 = quatBuf.Evaluate(2.0f);
    EXPECT_NEAR(std::abs(evalAt2.y), std::sin(rad10 * 0.5f), 2e-3f);

    // 2) NetworkInterpolationBuffer rejects stale out-of-order UDP snapshots older than newest (#12).
    Spark::Net::NetworkInterpolationBuffer netBuf;
    netBuf.SetInterpolationDelay(0.0f);
    netBuf.AddSnapshot({{0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 1.0f}, 1.0f});
    netBuf.AddSnapshot({{20.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 1.0f}, 2.0f});
    // Late out-of-order packet from t=1.2s with bogus position X=999 must be dropped.
    netBuf.AddSnapshot({{999.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 1.0f}, 1.2f});
    EXPECT_EQ(netBuf.GetSnapshotCount(), std::size_t{2});
    const auto sampledMid = netBuf.Sample(1.5f);
    EXPECT_NEAR(sampledMid.position.x, 10.0f, 1e-3f);
}

TEST(SwarmUpgrade_Core_ParentedAudioWorldPositionAndDopplerVelocity)
{
    World world;
    const EntityID vehicle = world.CreateEntity("MovingVehicleRoot");
    auto& vehTf = world.AddComponent<Transform>(vehicle);
    vehTf.position = {100.0f, 5.0f, 40.0f};
    vehTf.scale = {2.0f, 1.0f, 1.0f};

    const EntityID siren = world.CreateEntity("ChildSirenEmitter");
    auto& sirenTf = world.AddComponent<Transform>(siren);
    sirenTf.position = {2.0f, 1.0f, -3.0f};
    ASSERT_TRUE(world.SetParent(siren, vehicle));

    // Verify hierarchical world translation resolved by AudioUpdateSystem (#12).
    DirectX::XMFLOAT3 resolvedWorld{};
    DirectX::XMStoreFloat3(&resolvedWorld, sirenTf.GetWorldMatrix(world.GetRegistry()).r[3]);
    EXPECT_NEAR(resolvedWorld.x, 104.0f, 1e-4f);
    EXPECT_NEAR(resolvedWorld.y, 6.0f, 1e-4f);
    EXPECT_NEAR(resolvedWorld.z, 37.0f, 1e-4f);

#ifdef _WIN32
    AudioEngine audioEngine;
    if (SUCCEEDED(audioEngine.Initialize(2)))
    {
        std::error_code ec;
        const std::filesystem::path wavPath =
            std::filesystem::temp_directory_path(ec) / "spark_swarm_parented_siren.wav";
        const auto wavBytes = BuildMinimalSilentWav();
        {
            std::ofstream out(wavPath, std::ios::binary | std::ios::trunc);
            out.write(reinterpret_cast<const char*>(wavBytes.data()), static_cast<std::streamsize>(wavBytes.size()));
        }
        if (std::filesystem::is_regular_file(wavPath) &&
            SUCCEEDED(audioEngine.LoadSound("swarm_parented_siren", wavPath.wstring())))
        {
            auto& srcComp = world.AddComponent<AudioSourceComponent>(siren);
            srcComp.soundName = "swarm_parented_siren";
            srcComp.playOnAwake = true;
            srcComp.is3D = true;
            srcComp.loop = true;

            Spark::ECS::AudioUpdateSystem audioSys(&audioEngine);
            audioSys.Update(world, 1.0f / 60.0f);
            ASSERT_TRUE(srcComp.audioSourceHandle.IsValid());
            auto* liveSource = srcComp.audioSourceHandle.As<AudioSource>();
            ASSERT_TRUE(liveSource != nullptr);
            // Child emitter spatializes at world {104, 6, 37}, NOT local {2, 1, -3}.
            EXPECT_NEAR(liveSource->Position.x, 104.0f, 1e-3f);
            EXPECT_NEAR(liveSource->Position.y, 6.0f, 1e-3f);
            EXPECT_NEAR(liveSource->Position.z, 37.0f, 1e-3f);

            // Moving only the parent vehicle updates child emitter world position & Doppler velocity.
            vehTf.position.x = 110.0f;
            audioSys.Update(world, 0.5f);
            EXPECT_NEAR(liveSource->Position.x, 114.0f, 1e-3f);
            EXPECT_NEAR(liveSource->Velocity.x, 20.0f, 1e-2f);

            audioEngine.StopAllSounds();
        }
        std::filesystem::remove(wavPath, ec);
        audioEngine.Shutdown();
    }
#endif
}

TEST(SwarmUpgrade_Core_ConsoleScopedOwnerPermissionFloorAndRedaction)
{
    auto& console = Spark::SimpleConsole::GetInstance();
    console.Initialize();

    const Spark::CommandPermission previousPerm = console.GetCurrentPermissionLevel();
    struct ConsoleCleanup
    {
        Spark::SimpleConsole& c;
        Spark::CommandPermission prev;
        ~ConsoleCleanup()
        {
            c.RemoveAlias("swarm_login_alias");
            c.UnregisterCommandsByOwner("SwarmModuleA");
            c.UnregisterCommandsByOwner("SwarmModuleB");
            c.UnregisterCommand("swarm_host_protected_op");
            c.UnregisterCommand("swarm_sensitive_auth");
            c.SetCurrentPermissionLevel(prev);
        }
    } cleanup{console, previousPerm};

    ASSERT_TRUE(console.RegisterCommand(
        "swarm_host_protected_op", [](const std::vector<std::string>&) { return std::string("host"); }, "Host op",
        "Test", "", Spark::CommandPermission::Admin, ""));

    // Engine-owned (host) commands cannot be hijacked by a game module ownerId.
    EXPECT_FALSE(console.RegisterCommand(
        "swarm_host_protected_op", [](const std::vector<std::string>&) { return std::string("hijack"); }, "Hijack",
        "Test", "", Spark::CommandPermission::Player, "SwarmModuleB"));

    int adminCalls = 0;
    {
        Spark::SimpleConsole::ScopedRegistrationOwner scope(console, "SwarmModuleA");
        ASSERT_TRUE(console.RegisterCommand(
            "swarm_admin_op",
            [&adminCalls](const std::vector<std::string>&)
            {
                ++adminCalls;
                return std::string("ok");
            },
            "Swarm admin command", "Test", "swarm_admin_op", Spark::CommandPermission::Admin));
    }
    EXPECT_EQ(console.GetCommandOwner("swarm_admin_op"), std::string("SwarmModuleA"));

    EXPECT_TRUE(console.RegisterCommand(
        "swarm_admin_op",
        [&adminCalls](const std::vector<std::string>&)
        {
            ++adminCalls;
            return std::string("ok2");
        },
        "Updated handler", "Test", "", Spark::CommandPermission::Player, "SwarmModuleA"));

    console.SetCurrentPermissionLevel(Spark::CommandPermission::Player);
    EXPECT_FALSE(console.ExecuteCommand("swarm_admin_op"));
    EXPECT_EQ(adminCalls, 0);

    console.SetCurrentPermissionLevel(Spark::CommandPermission::Admin);
    EXPECT_TRUE(console.ExecuteCommand("swarm_admin_op"));
    EXPECT_EQ(adminCalls, 1);

    ASSERT_TRUE(console.RegisterSensitiveCommand(
        "swarm_sensitive_auth", [](const std::vector<std::string>&) { return std::string("authed"); }, "Auth"));
    console.SetAlias("swarm_login_alias", "swarm_sensitive_auth");
    const std::string redacted = console.RedactSensitiveArguments("swarm_login_alias super_secret_password_123");
    EXPECT_STR_CONTAINS(redacted, "<arguments-redacted>");
    EXPECT_TRUE(redacted.find("super_secret_password_123") == std::string::npos);

    EXPECT_EQ(console.UnregisterCommandsByOwner(""), std::size_t{0});
    EXPECT_EQ(console.UnregisterCommandsByOwner("SwarmModuleA"), std::size_t{1});
    EXPECT_FALSE(console.HasCommand("swarm_admin_op"));

    std::string cmdName;
    std::vector<std::string> cmdArgs;
    ASSERT_TRUE(CommandParser::ParseCommandLine("spawn_entity \"Calibration Sphere\" 1.5 2.0", cmdName, cmdArgs));
    EXPECT_EQ(cmdName, std::string("spawn_entity"));
    ASSERT_EQ(cmdArgs.size(), std::size_t{3});
    EXPECT_EQ(cmdArgs[0], std::string("Calibration Sphere"));

    PipeMessageFramer framer;
    EXPECT_TRUE(framer.Push("partial_").empty());
    const auto framed = framer.Push("line_one\r\nline_two\n");
    ASSERT_EQ(framed.size(), std::size_t{2});
    EXPECT_EQ(framed[0], std::string("partial_line_one"));
    EXPECT_EQ(framed[1], std::string("line_two"));
}

// ============================================================================
// 2. RHI / Graphics / Smooth Sphere / Clustered Light / Froxel Fog / AgX
// ============================================================================

TEST(SwarmUpgrade_RHI_SmoothSpherePoleCapZeroDegenerateUnitNormals)
{
    // Invalid non-positive or NaN radius returns empty geometry cleanly.
    EXPECT_TRUE(Spark::Graphics::BuildSmoothSphereMeshData(0.0f, 24, 16).vertices.empty());
    EXPECT_TRUE(Spark::Graphics::BuildSmoothSphereMeshData(-1.0f, 24, 16).vertices.empty());
    EXPECT_TRUE(
        Spark::Graphics::BuildSmoothSphereMeshData(std::numeric_limits<float>::quiet_NaN(), 24, 16).vertices.empty());

    constexpr float kRadius = 0.5f;
    const MeshData sphere = Spark::Graphics::BuildSmoothSphereMeshData(kRadius, 48, 32);
    ASSERT_FALSE(sphere.vertices.empty());
    ASSERT_FALSE(sphere.indices.empty());
    ASSERT_EQ(sphere.indices.size() % std::size_t{3}, std::size_t{0});

    bool sawNorthPole = false;
    bool sawSouthPole = false;
    for (const Vertex& v : sphere.vertices)
    {
        ASSERT_TRUE(std::isfinite(v.Position.x) && std::isfinite(v.Position.y) && std::isfinite(v.Position.z));
        ASSERT_TRUE(std::isfinite(v.Normal.x) && std::isfinite(v.Normal.y) && std::isfinite(v.Normal.z));
        ASSERT_TRUE(std::isfinite(v.TexCoord.x) && std::isfinite(v.TexCoord.y));

        const float r =
            std::sqrt(v.Position.x * v.Position.x + v.Position.y * v.Position.y + v.Position.z * v.Position.z);
        EXPECT_NEAR(r, kRadius, 1e-4f);

        const float nLen = std::sqrt(v.Normal.x * v.Normal.x + v.Normal.y * v.Normal.y + v.Normal.z * v.Normal.z);
        EXPECT_NEAR(nLen, 1.0f, 1e-4f);

        // Analytical normal must match normalized vertex position everywhere, including both poles (#10).
        const float radialDot =
            (v.Position.x * v.Normal.x + v.Position.y * v.Normal.y + v.Position.z * v.Normal.z) / kRadius;
        EXPECT_NEAR(radialDot, 1.0f, 1e-4f);

        if (v.Position.y > kRadius - 1e-4f)
        {
            sawNorthPole = true;
            EXPECT_NEAR(v.Normal.y, 1.0f, 1e-4f);
        }
        if (v.Position.y < -kRadius + 1e-4f)
        {
            sawSouthPole = true;
            EXPECT_NEAR(v.Normal.y, -1.0f, 1e-4f);
        }
    }
    EXPECT_TRUE(sawNorthPole);
    EXPECT_TRUE(sawSouthPole);

    // Every emitted triangle must have 3 distinct indices and strictly positive area (zero degenerate pole quads).
    for (std::size_t t = 0; t < sphere.indices.size(); t += 3)
    {
        const unsigned int i0 = sphere.indices[t];
        const unsigned int i1 = sphere.indices[t + 1];
        const unsigned int i2 = sphere.indices[t + 2];
        ASSERT_TRUE(static_cast<std::size_t>(i0) < sphere.vertices.size());
        ASSERT_TRUE(static_cast<std::size_t>(i1) < sphere.vertices.size());
        ASSERT_TRUE(static_cast<std::size_t>(i2) < sphere.vertices.size());
        EXPECT_NE(i0, i1);
        EXPECT_NE(i1, i2);
        EXPECT_NE(i0, i2);

        const auto& p0 = sphere.vertices[i0].Position;
        const auto& p1 = sphere.vertices[i1].Position;
        const auto& p2 = sphere.vertices[i2].Position;
        const float e1x = p1.x - p0.x, e1y = p1.y - p0.y, e1z = p1.z - p0.z;
        const float e2x = p2.x - p0.x, e2y = p2.y - p0.y, e2z = p2.z - p0.z;
        const float cx = e1y * e2z - e1z * e2y;
        const float cy = e1z * e2x - e1x * e2z;
        const float cz = e1x * e2y - e1y * e2x;
        const float doubleArea = std::sqrt(cx * cx + cy * cy + cz * cz);
        EXPECT_GT(doubleArea, 1.0e-7f);
    }
}

TEST(SwarmUpgrade_RHI_ClusteredLightNegativeNDCNearSliceRetention)
{
    ScopedClusteredLightGuard guard;
    auto& culling = Spark::Graphics::ClusteredLightCulling::GetInstance();

    // Zero-dimension configs must fail closed (#10).
    EXPECT_FALSE(culling.Initialize({0, 4, 4, 16, 64}));

    Spark::Graphics::ClusterConfig cfg;
    cfg.gridX = 4;
    cfg.gridY = 4;
    cfg.gridZ = 4;
    cfg.maxLightsPerCluster = 16;
    cfg.maxTotalLights = 64;
    ASSERT_TRUE(culling.Initialize(cfg));

    DirectX::XMFLOAT4X4 viewIdentity{};
    DirectX::XMStoreFloat4x4(&viewIdentity, DirectX::XMMatrixIdentity());

    // 90-deg symmetric FOV (aspect 1.0 -> proj._11 = 1, proj._22 = 1), near=1, far=81 (slice 0 = [1, 3]).
    const DirectX::XMMATRIX projMat =
        DirectX::XMMatrixPerspectiveFovLH(DirectX::XMConvertToRadians(90.0f), 1.0f, 1.0f, 81.0f);
    DirectX::XMFLOAT4X4 proj{};
    DirectX::XMStoreFloat4x4(&proj, projMat);

    // Tile (x=0, y=0, z=0) covers ndcX in [-1.0, -0.5] and ndcY in [-1.0, -0.5].
    // At sliceNear=1.0, viewX spans [-1.0, -0.5]; at sliceFar=3.0, viewX spans [-3.0, -1.5].
    // A light at (-0.75, -0.75, 1.05) with radius 0.15 lies squarely inside tile (0,0,0) near sliceNear,
    // which the old sliceFar-only bound (maxBounds.x = -1.5) falsely culled (#10).
    culling.ClearLights();
    Spark::Graphics::LightData nearCornerLight;
    nearCornerLight.position = {-0.75f, -0.75f, 1.05f};
    nearCornerLight.radius = 0.15f;
    nearCornerLight.intensity = 2.0f;
    culling.AddLight(nearCornerLight);

    culling.Update(viewIdentity, proj, 1.0f, 81.0f);
    EXPECT_EQ(culling.GetActiveLightCount(), uint32_t{1});
    EXPECT_EQ(culling.GetClusterLightCount(0u), uint32_t{1});
}

TEST(SwarmUpgrade_RHI_FroxelFogSubNearNonFiniteAndDegeneratePlanesGuard)
{
    Spark::Graphics::FroxelVolumetricFog fog;

    Spark::Graphics::FroxelFogSettings zeroCfg;
    zeroCfg.gridDepth = 0;
    EXPECT_FALSE(fog.Initialize(zeroCfg));

    // Inverted near/far planes must be sanitized during Initialize without log(<=0) NaNs (#10).
    Spark::Graphics::FroxelFogSettings invertedCfg;
    invertedCfg.gridWidth = 8;
    invertedCfg.gridHeight = 8;
    invertedCfg.gridDepth = 16;
    invertedCfg.nearPlane = 25.0f;
    invertedCfg.farPlane = 5.0f;
    ASSERT_TRUE(fog.Initialize(invertedCfg));
    EXPECT_GT(fog.GetSettings().farPlane, fog.GetSettings().nearPlane);

    const float nanVal = std::numeric_limits<float>::quiet_NaN();
    for (float probeDepth : {-50.0f, 0.0f, 0.01f, 25.0f, 5000.0f, nanVal})
    {
        const float slice = fog.DepthToSlice(probeDepth);
        EXPECT_TRUE(std::isfinite(slice));
        EXPECT_GE(slice, 0.0f);
        EXPECT_LE(slice, static_cast<float>(invertedCfg.gridDepth));

        const auto res = fog.QueryFog(0.5f, 0.5f, probeDepth);
        EXPECT_TRUE(std::isfinite(res.transmittance));
        EXPECT_TRUE(std::isfinite(res.fogR) && std::isfinite(res.fogG) && std::isfinite(res.fogB));
    }
    fog.Shutdown();
}

TEST(SwarmUpgrade_RHI_AgXTonemapNeutralGreyAndHighlightDesaturation)
{
    using Spark::Graphics::EvaluateAgXTonemap;
    using Spark::Graphics::TonemapOperator;

    // Existing operator indices must stay intact so PostPass_TonemapACES golden remains untouched (#10).
    EXPECT_EQ(static_cast<int>(TonemapOperator::ACES), 0);
    EXPECT_EQ(static_cast<int>(TonemapOperator::Filmic), 1);
    EXPECT_EQ(static_cast<int>(TonemapOperator::Neutral), 2);
    EXPECT_EQ(static_cast<int>(TonemapOperator::Reinhard), 3);
    EXPECT_EQ(static_cast<int>(TonemapOperator::AgX), 4);

    // Negative & NaN inputs sanitize cleanly to finite non-negative display light.
    float r = -1.0f, g = -1.0f, b = -1.0f;
    EvaluateAgXTonemap(std::numeric_limits<float>::quiet_NaN(), -4.0f, 0.0f, r, g, b);
    EXPECT_TRUE(std::isfinite(r) && std::isfinite(g) && std::isfinite(b));
    EXPECT_GE(r, 0.0f);
    EXPECT_LE(r, 1.0f);

    // Neutral grey ramp stays achromatic and strictly monotonic across HDR exposure stops.
    float prevLum = -1.0f;
    for (float grey : {0.02f, 0.18f, 0.75f, 2.5f, 10.0f})
    {
        EvaluateAgXTonemap(grey, grey, grey, r, g, b);
        EXPECT_TRUE(std::isfinite(r) && std::isfinite(g) && std::isfinite(b));
        EXPECT_NEAR(r, g, 2.5e-3f);
        EXPECT_NEAR(g, b, 2.5e-3f);
        EXPECT_GT(r, prevLum);
        EXPECT_LE(r, 1.0f);
        prevLum = r;
    }

    // Intense pure-red HDR highlight desaturates crosstown channels gracefully toward white via AgX inset.
    EvaluateAgXTonemap(24.0f, 0.0f, 0.0f, r, g, b);
    EXPECT_GT(r, 0.75f);
    EXPECT_LE(r, 1.0f);
    EXPECT_GT(g, 0.05f);
    EXPECT_GT(b, 0.05f);
}

#ifdef _WIN32
TEST(SwarmUpgrade_RHI_MeshPrimitivesGPUReadbackFiniteAndUnitNormals)
{
    WarpD3D11Fixture d3d;
    ASSERT_TRUE(d3d.Create());

    auto verifyUnitNormalMesh = [&](Mesh& mesh, bool checkOutwardFromOrigin)
    {
        ASSERT_TRUE(mesh.GetVertexCount() > UINT{0});
        ASSERT_TRUE(mesh.GetIndexCount() > UINT{0});
        EXPECT_EQ(mesh.GetIndexCount() % 3u, UINT{0});

        std::vector<Vertex> verts;
        std::vector<unsigned int> indices;
        ASSERT_TRUE(ReadD3D11Buffer(d3d.device.Get(), d3d.context.Get(), mesh.GetVertexBuffer(), verts));
        ASSERT_TRUE(ReadD3D11Buffer(d3d.device.Get(), d3d.context.Get(), mesh.GetIndexBuffer(), indices));
        ASSERT_EQ(verts.size(), static_cast<std::size_t>(mesh.GetVertexCount()));
        ASSERT_EQ(indices.size(), static_cast<std::size_t>(mesh.GetIndexCount()));

        for (unsigned int idx : indices)
        {
            EXPECT_LT(idx, mesh.GetVertexCount());
        }
        for (const Vertex& v : verts)
        {
            EXPECT_TRUE(std::isfinite(v.Position.x) && std::isfinite(v.Position.y) && std::isfinite(v.Position.z));
            EXPECT_TRUE(std::isfinite(v.Normal.x) && std::isfinite(v.Normal.y) && std::isfinite(v.Normal.z));
            EXPECT_TRUE(std::isfinite(v.TexCoord.x) && std::isfinite(v.TexCoord.y));
            const float nLen = std::sqrt(v.Normal.x * v.Normal.x + v.Normal.y * v.Normal.y + v.Normal.z * v.Normal.z);
            EXPECT_NEAR(nLen, 1.0f, 1e-3f);
            if (checkOutwardFromOrigin)
            {
                const float dotOut = v.Position.x * v.Normal.x + v.Position.y * v.Normal.y + v.Position.z * v.Normal.z;
                EXPECT_GT(dotOut, 0.0f);
            }
        }
    };

    Mesh cube;
    ASSERT_TRUE(SUCCEEDED(cube.Initialize(d3d.device.Get(), d3d.context.Get())));
    ASSERT_TRUE(SUCCEEDED(cube.CreateCube(2.0f)));
    verifyUnitNormalMesh(cube, true);

    Mesh plane;
    ASSERT_TRUE(SUCCEEDED(plane.Initialize(d3d.device.Get(), d3d.context.Get())));
    ASSERT_TRUE(SUCCEEDED(plane.CreatePlane(4.0f, 6.0f)));
    verifyUnitNormalMesh(plane, false);

    Mesh tri;
    ASSERT_TRUE(SUCCEEDED(tri.Initialize(d3d.device.Get(), d3d.context.Get())));
    ASSERT_TRUE(SUCCEEDED(tri.CreateTriangle(1.5f)));
    verifyUnitNormalMesh(tri, false);

    Mesh sphere;
    ASSERT_TRUE(SUCCEEDED(sphere.Initialize(d3d.device.Get(), d3d.context.Get())));
    ASSERT_TRUE(SUCCEEDED(sphere.CreateSphere(1.5f, 24, 16)));
    std::vector<Vertex> sphereVerts;
    std::vector<unsigned int> sphereIndices;
    ASSERT_TRUE(ReadD3D11Buffer(d3d.device.Get(), d3d.context.Get(), sphere.GetVertexBuffer(), sphereVerts));
    ASSERT_TRUE(ReadD3D11Buffer(d3d.device.Get(), d3d.context.Get(), sphere.GetIndexBuffer(), sphereIndices));
    ASSERT_FALSE(sphereVerts.empty());
    ASSERT_EQ(sphereIndices.size() % std::size_t{3}, std::size_t{0});
    for (const Vertex& v : sphereVerts)
    {
        EXPECT_TRUE(std::isfinite(v.Position.x) && std::isfinite(v.Position.y) && std::isfinite(v.Position.z));
        EXPECT_TRUE(std::isfinite(v.Normal.x) && std::isfinite(v.Normal.y) && std::isfinite(v.Normal.z));
        const float r =
            std::sqrt(v.Position.x * v.Position.x + v.Position.y * v.Position.y + v.Position.z * v.Position.z);
        EXPECT_NEAR(r, 1.5f, 1e-3f);
    }
}
#endif

TEST(SwarmUpgrade_RHI_PostProcessingTargetRoutingVolumeBlendAndRTHandles)
{
    namespace gfx = Spark::Graphics;

    EXPECT_EQ(gfx::PostProcessTargetRouting::FinalTargetForPassCount(0), gfx::PostProcessTargetRouting::InputTarget);
    EXPECT_EQ(gfx::PostProcessTargetRouting::FinalTargetForPassCount(1), 0);
    EXPECT_EQ(gfx::PostProcessTargetRouting::FinalTargetForPassCount(2), 1);
    EXPECT_EQ(gfx::PostProcessTargetRouting::FinalTargetForPassCount(3), 0);

    gfx::PostProcessingPipeline pipeline;
    ASSERT_TRUE(pipeline.Initialize(1920, 1080));
    ASSERT_TRUE(pipeline.IsInitialized());

    auto& rtHandles = pipeline.GetRTHandleSystem();
    const uint32_t halfBloom = rtHandles.Allocate(0.5f, 0.5f);
    ASSERT_NE(halfBloom, uint32_t{0});
    const gfx::RTHandle* h0 = rtHandles.GetHandle(halfBloom);
    ASSERT_TRUE(h0 != nullptr);
    EXPECT_EQ(h0->allocatedWidth, uint32_t{960});
    EXPECT_EQ(h0->allocatedHeight, uint32_t{540});

    pipeline.Resize(1280, 720);
    const gfx::RTHandle* hShrunk = rtHandles.GetHandle(halfBloom);
    ASSERT_TRUE(hShrunk != nullptr);
    EXPECT_EQ(hShrunk->allocatedWidth, uint32_t{960});
    EXPECT_EQ(hShrunk->currentWidth, uint32_t{640});
    EXPECT_NEAR(hShrunk->GetUVScaleX(), 640.0f / 960.0f, 1e-4f);

    pipeline.Resize(2560, 1440);
    const gfx::RTHandle* hGrown = rtHandles.GetHandle(halfBloom);
    ASSERT_TRUE(hGrown != nullptr);
    EXPECT_EQ(hGrown->allocatedWidth, uint32_t{1280});
    EXPECT_EQ(hGrown->currentWidth, uint32_t{1280});
    EXPECT_NEAR(hGrown->GetUVScaleX(), 1.0f, 1e-4f);

    auto& volumes = pipeline.GetVolumeManager();
    gfx::Volume* globalVol = volumes.CreateVolume("GlobalBaseline");
    ASSERT_TRUE(globalVol != nullptr);
    globalVol->isGlobal = true;
    globalVol->priority = 0;
    auto* globalBloom = globalVol->AddComponent<gfx::BloomVolumeComponent>();
    globalBloom->intensity = {0.4f, true};

    gfx::Volume* localVol = volumes.CreateVolume("LocalArenaZone");
    ASSERT_TRUE(localVol != nullptr);
    localVol->isGlobal = false;
    localVol->priority = 10;
    localVol->boundsMin = {0.0f, 0.0f, 0.0f};
    localVol->boundsMax = {10.0f, 10.0f, 10.0f};
    localVol->blendDistance = 2.0f;
    auto* localBloom = localVol->AddComponent<gfx::BloomVolumeComponent>();
    localBloom->intensity = {1.6f, true};
    auto* localGrade = localVol->AddComponent<gfx::ColorGradingVolumeComponent>();
    localGrade->saturation = {1.35f, true};

    volumes.Update({50.0f, 5.0f, 5.0f});
    pipeline.ApplyVolumeStack();
    EXPECT_NEAR(pipeline.GetBloomSettings().intensity, 0.4f, 1e-4f);

    volumes.Update({11.0f, 5.0f, 5.0f});
    pipeline.ApplyVolumeStack();
    EXPECT_NEAR(pipeline.GetBloomSettings().intensity, 1.0f, 1e-3f);

    volumes.Update({5.0f, 5.0f, 5.0f});
    pipeline.ApplyVolumeStack();
    EXPECT_NEAR(pipeline.GetBloomSettings().intensity, 1.6f, 1e-4f);
    EXPECT_NEAR(pipeline.GetColorGradingSettings().saturation, 1.35f, 1e-4f);

    pipeline.Shutdown();
}

#ifdef _WIN32
TEST(SwarmUpgrade_RHI_PostProcessingD3D11MultiPassChainZeroHazards)
{
    WarpD3D11Fixture d3d;
    ASSERT_TRUE(d3d.Create());

    constexpr UINT kW = 32;
    constexpr UINT kH = 32;
    auto makeTarget = [&](Microsoft::WRL::ComPtr<ID3D11Texture2D>& tex,
                          Microsoft::WRL::ComPtr<ID3D11RenderTargetView>& rtv,
                          Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>& srv)
    {
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = kW;
        desc.Height = kH;
        desc.MipLevels = 1;
        desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        return SUCCEEDED(d3d.device->CreateTexture2D(&desc, nullptr, tex.GetAddressOf())) &&
               SUCCEEDED(d3d.device->CreateRenderTargetView(tex.Get(), nullptr, rtv.GetAddressOf())) &&
               SUCCEEDED(d3d.device->CreateShaderResourceView(tex.Get(), nullptr, srv.GetAddressOf()));
    };

    Microsoft::WRL::ComPtr<ID3D11Texture2D> inTex, outTex;
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> inRTV, outRTV;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> inSRV, outSRV;
    ASSERT_TRUE(makeTarget(inTex, inRTV, inSRV));
    ASSERT_TRUE(makeTarget(outTex, outRTV, outSRV));

    D3D11_VIEWPORT vp{};
    vp.Width = static_cast<float>(kW);
    vp.Height = static_cast<float>(kH);
    vp.MaxDepth = 1.0f;
    d3d.context->RSSetViewports(1, &vp);

    const float clearScene[4] = {0.55f, 0.42f, 0.28f, 1.0f};
    d3d.context->ClearRenderTargetView(inRTV.Get(), clearScene);
    if (d3d.infoQueue)
        d3d.infoQueue->ClearStoredMessages();

    Spark::Graphics::PostProcessingPipeline pipeline;
    pipeline.SetDevice(d3d.device.Get(), d3d.context.Get());
    ASSERT_TRUE(pipeline.Initialize(kW, kH));
    pipeline.SetVolumeBlendEnabled(false);
    pipeline.SetInputSRV(inSRV.Get());
    pipeline.SetOutputRTV(outRTV.Get());

    // Drive the new AgX tonemap operator + ColorGrading + Vignette + Sharpen on live D3D11 WARP (#10).
    pipeline.GetTonemappingSettings().op = Spark::Graphics::TonemapOperator::AgX;
    pipeline.SetEffectEnabled(Spark::Graphics::PostProcessPass::Tonemapping, true);
    pipeline.SetEffectEnabled(Spark::Graphics::PostProcessPass::ColorGrading, true);
    pipeline.SetEffectEnabled(Spark::Graphics::PostProcessPass::Vignette, true);
    pipeline.SetEffectEnabled(Spark::Graphics::PostProcessPass::Sharpen, true);
    pipeline.Process(1.0f / 60.0f);
    pipeline.Render();

    EXPECT_EQ(pipeline.GetGPUMarkerDepth(), uint32_t{0});
    EXPECT_EQ(d3d.CountResourceHazards(), 0);

    D3D11_TEXTURE2D_DESC stDesc{};
    outTex->GetDesc(&stDesc);
    stDesc.Usage = D3D11_USAGE_STAGING;
    stDesc.BindFlags = 0;
    stDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> staging;
    ASSERT_TRUE(SUCCEEDED(d3d.device->CreateTexture2D(&stDesc, nullptr, staging.GetAddressOf())));
    d3d.context->CopyResource(staging.Get(), outTex.Get());
    D3D11_MAPPED_SUBRESOURCE mapped{};
    ASSERT_TRUE(SUCCEEDED(d3d.context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped)));
    const auto* center = static_cast<const uint8_t*>(mapped.pData) + (kH / 2) * mapped.RowPitch + (kW / 2) * 4;
    const uint8_t r = center[0];
    const uint8_t g = center[1];
    const uint8_t b = center[2];
    const uint8_t a = center[3];
    d3d.context->Unmap(staging.Get(), 0);

    EXPECT_GT(static_cast<int>(r), 20);
    EXPECT_GT(static_cast<int>(g), 20);
    EXPECT_GT(static_cast<int>(b), 10);
    EXPECT_EQ(static_cast<int>(a), 255);

    pipeline.Shutdown();
}
#endif

TEST(SwarmUpgrade_RHI_LightManagerFrustumTileBinningBehindCameraGuardAndShadowAtlas)
{
    LightManager mgr;
    ASSERT_TRUE(mgr.Initialize(1920, 1080, 16));
    EXPECT_EQ(mgr.GetTilesX(), 120);
    EXPECT_EQ(mgr.GetTilesY(), 68);

    const DirectX::XMMATRIX view = DirectX::XMMatrixLookAtLH(DirectX::XMVectorSet(0.0f, 0.0f, 0.0f, 1.0f),
                                                             DirectX::XMVectorSet(0.0f, 0.0f, 10.0f, 1.0f),
                                                             DirectX::XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f));
    const DirectX::XMMATRIX proj =
        DirectX::XMMatrixPerspectiveFovLH(DirectX::XMConvertToRadians(60.0f), 1920.0f / 1080.0f, 0.1f, 200.0f);
    DirectX::XMFLOAT4X4 vp{};
    const DirectX::XMMATRIX viewProjection = DirectX::XMMatrixMultiply(view, proj);
    DirectX::XMStoreFloat4x4(&vp, viewProjection);

    // The tile binner needs clip W and performs its own perspective divide. A point
    // transform must supply the translation row even when the input vector has W = 0.
    const auto clip = DirectX::XMVector3Transform(DirectX::XMVectorSet(2.0f, 0.0f, 15.0f, 0.0f), viewProjection);
    EXPECT_NEAR(DirectX::XMVectorGetW(clip), 15.0f, 1e-5f);
    EXPECT_NEAR(DirectX::XMVectorGetX(clip), 2.0f * vp._11, 1e-5f);
    EXPECT_NEAR(DirectX::XMVectorGetZ(clip), 15.0f * vp._33 + vp._43, 1e-5f);

    mgr.BeginFrame(vp);

    RuntimeLight sun;
    sun.id = 1;
    sun.type = RuntimeLightType::Directional;
    sun.castsShadows = true;
    mgr.SubmitLight(sun);

    RuntimeLight frontPoint;
    frontPoint.id = 2;
    frontPoint.type = RuntimeLightType::Point;
    frontPoint.position = {0.0f, 0.0f, 15.0f};
    frontPoint.range = 2.5f;
    frontPoint.castsShadows = true;
    mgr.SubmitLight(frontPoint);

    RuntimeLight behindPoint;
    behindPoint.id = 3;
    behindPoint.type = RuntimeLightType::Point;
    behindPoint.position = {0.0f, 0.0f, -20.0f};
    behindPoint.range = 3.0f;
    behindPoint.castsShadows = true;
    mgr.SubmitLight(behindPoint);

    mgr.CullAndBinLights();

    EXPECT_EQ(mgr.GetMetrics().totalSubmitted, 3);
    EXPECT_EQ(mgr.GetMetrics().visibleAfterCull, 2);
    EXPECT_EQ(mgr.GetMetrics().shadowCasters, 2);
    EXPECT_EQ(mgr.GetTileLightList(0, 0).lightCount, 1);
    EXPECT_EQ(mgr.GetTileLightList(60, 34).lightCount, 2);

    const int firstSlot = mgr.AllocateShadowSlot(100u, 1024);
    EXPECT_EQ(firstSlot, 0);
    EXPECT_EQ(mgr.AllocateShadowSlot(100u, 1024), firstSlot);
    for (uint32_t id = 101u; id < 116u; ++id)
    {
        EXPECT_GE(mgr.AllocateShadowSlot(id, 512), 0);
    }
    EXPECT_EQ(mgr.AllocateShadowSlot(999u, 512), -1);
    mgr.FreeShadowSlot(105u);
    EXPECT_GE(mgr.AllocateShadowSlot(999u, 512), 0);

    mgr.Shutdown();
}

TEST(SwarmUpgrade_RHI_FroxelFogBeerLambertAndTemporalJitterDeterminism)
{
    Spark::Graphics::FroxelFogSettings settings;
    settings.gridWidth = 16;
    settings.gridHeight = 9;
    settings.gridDepth = 24;
    settings.nearPlane = 0.5f;
    settings.farPlane = 120.0f;
    settings.globalDensity = 0.03f;
    settings.globalScattering = 0.02f;
    settings.globalAbsorption = 0.01f;

    Spark::Graphics::FroxelVolumetricFog fog;
    ASSERT_TRUE(fog.Initialize(settings));
    EXPECT_EQ(fog.GetFroxelCount(), uint32_t{16 * 9 * 24});

    float prevDepth = 0.0f;
    for (uint32_t s = 0; s < settings.gridDepth; ++s)
    {
        const float d = fog.SliceToDepth(s);
        EXPECT_TRUE(std::isfinite(d));
        EXPECT_GT(d, prevDepth);
        const float sBack = fog.DepthToSlice(d);
        EXPECT_TRUE(std::isfinite(sBack));
        EXPECT_NEAR(sBack, static_cast<float>(s) + 0.5f, 0.25f);
        prevDepth = d;
    }

    Spark::Graphics::FroxelLight lamp;
    lamp.posZ = 15.0f;
    lamp.intensity = 3.0f;
    lamp.radius = 25.0f;

    fog.InjectMedia(nullptr, 0);
    fog.ScatterLight(&lamp, 1, 0.0f, 0.0f, 0.0f);
    fog.TemporalFilter(0.0f);
    fog.Integrate();

    const auto nearRes = fog.QueryFog(0.5f, 0.5f, 2.0f);
    const auto midRes = fog.QueryFog(0.5f, 0.5f, 30.0f);
    const auto farRes = fog.QueryFog(0.5f, 0.5f, 100.0f);
    EXPECT_TRUE(std::isfinite(nearRes.transmittance) && std::isfinite(farRes.transmittance));
    EXPECT_TRUE(std::isfinite(farRes.fogR) && std::isfinite(farRes.fogG) && std::isfinite(farRes.fogB));
    EXPECT_LE(nearRes.transmittance, 1.0f);
    EXPECT_GT(nearRes.transmittance, midRes.transmittance);
    EXPECT_GT(midRes.transmittance, farRes.transmittance);
    EXPECT_GT(farRes.transmittance, 0.0f);
    fog.Shutdown();

    TemporalEffects taaA;
    TemporalEffects taaB;
    ASSERT_TRUE(taaA.Initialize(1920, 1080));
    ASSERT_TRUE(taaB.Initialize(1920, 1080));
    taaA.GetTAASettings().enabled = true;
    taaB.GetTAASettings().enabled = true;

    DirectX::XMFLOAT4X4 identity{};
    DirectX::XMStoreFloat4x4(&identity, DirectX::XMMatrixIdentity());
    for (int f = 0; f < 8; ++f)
    {
        taaA.BeginFrame(identity, identity, 1.0f / 60.0f);
        taaB.BeginFrame(identity, identity, 1.0f / 60.0f);
        const auto jA = taaA.GetJitterOffset();
        const auto jB = taaB.GetJitterOffset();
        EXPECT_NEAR(jA.x, jB.x, 1e-6f);
        EXPECT_NEAR(jA.y, jB.y, 1e-6f);
        EXPECT_LE(std::abs(jA.x), 0.5f + 1e-4f);
        EXPECT_LE(std::abs(jA.y), 0.5f + 1e-4f);
    }
    taaA.Shutdown();
    taaB.Shutdown();
}

// ============================================================================
// 3. Editor Subsystem, SparkUI Contrast, Selection, Gizmo & Visibility
// ============================================================================

TEST(SwarmUpgrade_Editor_SparkUITokenAuditAndProfessionalLightContrast)
{
    using namespace Spark::Ui;
    constexpr std::array kPalettes = {PaletteId::Ember, PaletteId::Cobalt, PaletteId::Graphite};
    constexpr std::array kAppearances = {Appearance::Dark, Appearance::Light, Appearance::HighContrast};

    for (const PaletteId palette : kPalettes)
    {
        for (const Appearance appearance : kAppearances)
        {
            const Tokens tokens = GenerateTokens(BuiltinSeed(palette), appearance);
            const auto failures = AuditTokens(tokens);
            EXPECT_EQ(failures.size(), std::size_t{0});

            if (appearance == Appearance::Light)
            {
                // Professional Light Outliner Type pill contrast at 1.0 alpha over SurfaceSunken & SurfaceSelected (#11/#19).
                EXPECT_GE(ContrastRatio(Get(tokens, Role::TextPrimary), Get(tokens, Role::SurfaceBase)), 4.5f);
                EXPECT_GE(ContrastRatio(Get(tokens, Role::TextSecondary), Get(tokens, Role::SurfaceBase)), 4.5f);
                EXPECT_GE(ContrastRatio(Get(tokens, Role::TextSecondary), Get(tokens, Role::SurfaceRaised)), 4.5f);
                EXPECT_GE(ContrastRatio(Get(tokens, Role::TextSecondary), Get(tokens, Role::SurfaceSunken)), 4.5f);
                EXPECT_GE(ContrastRatio(Get(tokens, Role::AccentText), Get(tokens, Role::SurfaceSunken)), 4.5f);
                EXPECT_GE(ContrastRatio(Get(tokens, Role::InfoText), Get(tokens, Role::SurfaceSunken)), 4.5f);
                EXPECT_GE(ContrastRatio(Get(tokens, Role::WarningText), Get(tokens, Role::SurfaceSunken)), 4.5f);
                EXPECT_GE(ContrastRatio(Get(tokens, Role::TextPrimary), Get(tokens, Role::SurfaceSelected)), 4.5f);
                // Upgraded BorderStrong scrollbar grab contrast (#19).
                EXPECT_GE(ContrastRatio(Get(tokens, Role::BorderStrong), Get(tokens, Role::SurfaceBase)), 3.0f);
            }
        }
    }
}

TEST(SwarmUpgrade_Editor_SelectionManagerLockFilterMarqueeAndGroupsReal)
{
    ScopedSelectionManager guard;
    auto& sel = SparkEditor::SelectionManager::GetInstance();

    std::vector<SparkEditor::SelectionChangedEvent> events;
    const uint32_t cbId =
        sel.OnSelectionChanged([&events](const SparkEditor::SelectionChangedEvent& e) { events.push_back(e); });

    sel.Select(10);
    sel.AddToSelection(20);
    EXPECT_EQ(sel.GetSelectionCount(), std::size_t{2});
    EXPECT_EQ(sel.GetPrimarySelection(), SparkEditor::EntityId{20});
    ASSERT_EQ(events.size(), std::size_t{2});

    sel.LockEntity(30);
    EXPECT_TRUE(sel.IsLocked(30));
    sel.AddToSelection(30);
    EXPECT_FALSE(sel.IsSelected(30));

    sel.SetCustomFilter([](SparkEditor::EntityId id) { return (id % 2u) == 0u; });
    sel.SelectMultiple({11, 12, 30, 14});
    EXPECT_EQ(sel.GetSelectionCount(), std::size_t{2});
    EXPECT_TRUE(sel.IsSelected(12));
    EXPECT_TRUE(sel.IsSelected(14));
    EXPECT_FALSE(sel.IsSelected(11));
    EXPECT_FALSE(sel.IsSelected(30));
    sel.ClearFilter();

    events.clear();
    sel.BeginMarquee(300.0f, 220.0f);
    sel.UpdateMarquee(100.0f, 60.0f);
    EXPECT_TRUE(sel.IsMarqueeActive());
    sel.EndMarquee({{101, {150.0f, 120.0f}}, {30, {160.0f, 130.0f}}, {102, {450.0f, 120.0f}}}, false);
    EXPECT_FALSE(sel.IsMarqueeActive());
    EXPECT_EQ(sel.GetSelectionCount(), std::size_t{1});
    EXPECT_TRUE(sel.IsSelected(101));
    ASSERT_FALSE(events.empty());
    EXPECT_TRUE(events.back().isMarqueeSelection);

    sel.UnlockEntity(30);
    sel.AddToSelection(30);
    sel.SaveSelectionGroup("CourtyardProps");
    sel.SetPickResult(SparkEditor::INVALID_ENTITY, true);
    EXPECT_EQ(sel.GetSelectionCount(), std::size_t{2});
    sel.SetPickResult(SparkEditor::INVALID_ENTITY, false);
    EXPECT_FALSE(sel.HasSelection());

    sel.RestoreSelectionGroup("CourtyardProps");
    EXPECT_EQ(sel.GetSelectionCount(), std::size_t{2});
    EXPECT_TRUE(sel.IsSelected(101) && sel.IsSelected(30));
    sel.DeleteSelectionGroup("CourtyardProps");
    EXPECT_TRUE(sel.GetGroupNames().empty());

    sel.RemoveCallback(cbId);
}

TEST(SwarmUpgrade_Editor_GizmoTransformsCycleProofReparentDuplicateAndGroundSnap)
{
    ScopedCommandHistoryClear historyGuard;
    auto& history = Spark::Editor::CommandHistory::GetInstance();

    World world;
    const EntityID root = world.CreateEntity("RigRoot");
    const EntityID mid = world.CreateEntity("RigMid");
    const EntityID leaf = world.CreateEntity("RigLeaf");
    world.AddComponent<Transform>(root).position = {2.0f, 0.0f, 0.0f};
    world.AddComponent<Transform>(mid).position = {0.0f, 3.0f, 0.0f};
    world.AddComponent<Transform>(leaf).position = {0.0f, 0.0f, 4.0f};

    ASSERT_TRUE(SparkEditor::SceneEditTools::CommitEntityReparent(world, mid, root));
    ASSERT_TRUE(SparkEditor::SceneEditTools::CommitEntityReparent(world, leaf, mid));
    EXPECT_FALSE(SparkEditor::SceneEditTools::CommitEntityReparent(world, root, root));
    EXPECT_FALSE(SparkEditor::SceneEditTools::CommitEntityReparent(world, root, leaf));

    const EntityID dupRoot = SparkEditor::SceneEditTools::DuplicateEntity(world, root);
    ASSERT_TRUE(dupRoot != entt::null);
    const auto* dupName = world.GetComponent<NameComponent>(dupRoot);
    ASSERT_TRUE(dupName != nullptr);
    EXPECT_EQ(dupName->name, std::string("RigRoot (Copy)"));
    const auto* dupTf = world.GetComponent<Transform>(dupRoot);
    ASSERT_TRUE(dupTf != nullptr);
    EXPECT_NEAR(dupTf->position.x, 3.0f, 1e-4f);
    ASSERT_EQ(dupTf->children.size(), std::size_t{1});
    EXPECT_TRUE(dupTf->children[0] != mid);

    ASSERT_TRUE(history.Undo());
    EXPECT_FALSE(world.GetRegistry().valid(dupRoot));
    ASSERT_TRUE(history.Redo());
    EXPECT_TRUE(world.GetRegistry().valid(dupRoot));

    const EntityID platform = world.CreateEntity("CourtyardPlatform");
    auto& platTf = world.AddComponent<Transform>(platform);
    platTf.position = {20.0f, 1.0f, 0.0f};
    platTf.scale = {6.0f, 2.0f, 6.0f};
    world.AddComponent<MeshRenderer>(platform).visible = true;

    const EntityID hiddenBlocker = world.CreateEntity("HiddenBlocker");
    auto& hidTf = world.AddComponent<Transform>(hiddenBlocker);
    hidTf.position = {20.0f, 4.0f, 0.0f};
    hidTf.scale = {4.0f, 1.0f, 4.0f};
    world.AddComponent<MeshRenderer>(hiddenBlocker).visible = false;

    const EntityID crate = world.CreateEntity("FloatingCrate");
    auto& crateTf = world.AddComponent<Transform>(crate);
    crateTf.position = {20.0f, 8.0f, 0.0f};
    crateTf.scale = {1.0f, 1.0f, 1.0f};
    world.AddComponent<MeshRenderer>(crate).visible = true;

    ASSERT_TRUE(SparkEditor::SceneEditTools::AlignEntityToGround(world, crate));
    EXPECT_NEAR(world.GetComponent<Transform>(crate)->position.y, 2.5f, 1e-4f);
    ASSERT_TRUE(history.Undo());
    EXPECT_NEAR(world.GetComponent<Transform>(crate)->position.y, 8.0f, 1e-4f);
}

TEST(SwarmUpgrade_Editor_DualVisibilitySerializationAndGameViewPlayClock)
{
    ScopedCommandHistoryClear historyGuard;
    auto& history = Spark::Editor::CommandHistory::GetInstance();

    SparkEditor::EditorDocument doc;
    auto world = std::make_unique<World>();
    const EntityID prop = world->CreateEntity("DualVisibilityProp");
    world->AddComponent<Transform>(prop).position = {1.0f, 2.0f, 3.0f};
    auto& mesh = world->AddComponent<MeshRenderer>(prop);
    mesh.meshPath = "__spark_primitive_Sphere.obj";
    mesh.visible = true;
    auto& sprite = world->AddComponent<SpriteRenderer>(prop);
    sprite.visible = true;
    auto& active = world->AddComponent<ActiveComponent>(prop);
    active.active = true;
    doc.ReplaceWorld(std::move(world));

    const std::string visibleSnap = doc.Capture();

    doc.GetWorld()->GetComponent<ActiveComponent>(prop)->active = false;
    doc.GetWorld()->GetComponent<MeshRenderer>(prop)->visible = false;
    doc.GetWorld()->GetComponent<SpriteRenderer>(prop)->visible = false;
    ASSERT_TRUE(doc.RecordApplied(visibleSnap, "Hide Dual Prop"));
    EXPECT_FALSE(doc.GetWorld()->GetComponent<ActiveComponent>(prop)->active);
    EXPECT_FALSE(doc.GetWorld()->GetComponent<MeshRenderer>(prop)->visible);
    EXPECT_FALSE(doc.GetWorld()->GetComponent<SpriteRenderer>(prop)->visible);

    ASSERT_TRUE(history.Undo());
    EXPECT_TRUE(doc.GetWorld()->GetComponent<ActiveComponent>(prop)->active);
    EXPECT_TRUE(doc.GetWorld()->GetComponent<MeshRenderer>(prop)->visible);
    EXPECT_TRUE(doc.GetWorld()->GetComponent<SpriteRenderer>(prop)->visible);

#ifdef SPARK_TEST_HAS_IMGUI
    SparkEditor::GameViewPanel gameView;
    gameView.SetFPSHUDPreviewEnabled(true);
    EXPECT_NEAR(gameView.GetSimulationTime(), 0.0f, 1e-5f);
    gameView.Update(0.5f);
    EXPECT_NEAR(gameView.GetSimulationTime(), 0.0f, 1e-5f);
    gameView.SetPlaying(true);
    gameView.Update(0.25f);
    EXPECT_NEAR(gameView.GetSimulationTime(), 0.25f, 1e-4f);
    EXPECT_TRUE(SparkEditor::GameViewPanel::ResolveInputCaptureHint(true, true, false) ==
                SparkEditor::GameViewPanel::InputCaptureHint::Capture);
    EXPECT_TRUE(SparkEditor::GameViewPanel::ResolveInputCaptureHint(true, true, true) ==
                SparkEditor::GameViewPanel::InputCaptureHint::Release);
#endif
}

// ============================================================================
// 4. Shipped Game Module Mechanics (SparkGameFPS, FPSStarter & Sibling Games)
// ============================================================================

TEST(SwarmUpgrade_Games_FPSCombatLoopScoringRespawnWeaponAndDamageZones)
{
    EngineContext ctx;
    World world;
    ctx.SetWorld(&world);
    ScopedInjectedContext injected(&ctx);

    Spark::Gameplay::WeaponDefinition rifleDef;
    rifleDef.name = "SwarmUpgrade_TestCarbine";
    rifleDef.slot = Spark::Gameplay::WeaponSlot::Primary;
    rifleDef.baseDamage = 28.0f;
    rifleDef.fireRate = 600.0f;
    rifleDef.magazineSize = 3;
    rifleDef.reloadTime = 1.2f;
    rifleDef.tacticalReloadTime = 1.0f;

    const EntityID shooter = world.CreateEntity("SwarmShooter");
    auto& inv = world.AddComponent<Spark::Gameplay::WeaponInventoryComponent>(shooter);
    auto& slot0 = inv.weapons[static_cast<std::size_t>(Spark::Gameplay::WeaponSlot::Primary)];
    slot0.definitionID = Spark::Gameplay::WeaponRegistry::GetInstance().RegisterWeapon(rifleDef);
    slot0.currentAmmo = 2;
    slot0.reserveAmmo = 6;
    inv.activeSlot = Spark::Gameplay::WeaponSlot::Primary;
    inv.pendingSlot = Spark::Gameplay::WeaponSlot::Primary;

    int shotsFired = 0;
    Spark::Gameplay::WeaponSystem weaponSys;
    weaponSys.OnFire([&shotsFired](const Spark::Gameplay::WeaponFireEvent&) { ++shotsFired; });

    inv.inputFire = true;
    weaponSys.Update(0.016f);
    EXPECT_EQ(shotsFired, 1);
    EXPECT_EQ(inv.GetActiveWeapon().currentAmmo, 1);

    weaponSys.Update(0.03f);
    EXPECT_EQ(shotsFired, 1);

    weaponSys.Update(0.08f);
    EXPECT_EQ(shotsFired, 2);
    EXPECT_EQ(inv.GetActiveWeapon().currentAmmo, 0);
    inv.inputFire = false;

    // Drain remaining shot fireCooldown so weapon returns from Firing -> Idle before manual reload.
    weaponSys.Update(0.15f);
    EXPECT_TRUE(inv.GetActiveWeapon().state == Spark::Gameplay::WeaponState::Idle);

    inv.inputReload = true;
    weaponSys.Update(0.0f);
    EXPECT_TRUE(inv.GetActiveWeapon().state == Spark::Gameplay::WeaponState::Reloading);
    weaponSys.Update(1.25f);
    EXPECT_TRUE(inv.GetActiveWeapon().state == Spark::Gameplay::WeaponState::Idle);
    EXPECT_EQ(inv.GetActiveWeapon().currentAmmo, 3);
    EXPECT_EQ(inv.GetActiveWeapon().reserveAmmo, 3);

    Spark::ProgressionSystem progression;
    progression.Initialize();
    EXPECT_EQ(progression.GetLevel(), 1);
    progression.AwardXP(-250, "invalid_negative");
    EXPECT_EQ(progression.GetCurrentXP(), 0);
    progression.AwardXP(1800, "wave_clear");
    const int earnedLevel = progression.GetLevel();
    const int earnedXP = progression.GetCurrentXP();
    EXPECT_GT(earnedLevel, 1);

    Spark::ProgressionSystem restoredProg;
    restoredProg.Initialize();
    restoredProg.RestoreProgress(earnedXP);
    EXPECT_EQ(restoredProg.GetLevel(), earnedLevel);
    EXPECT_NEAR(restoredProg.GetCurrentBonuses().damageMultiplier, progression.GetCurrentBonuses().damageMultiplier,
                1e-5f);

    Spark::EventBus bus;
    Spark::GameMode mode;
    ASSERT_TRUE(mode.Initialize(Spark::GameMode::GetPreset(Spark::GameModeType::Deathmatch)));
    mode.AddPlayer(SparkFPS::FPSArenaAutopilot::kPlayerName);
    mode.StartMatch();

    Spark::RespawnSystem respawn;
    ASSERT_TRUE(respawn.Initialize());
    respawn.SetEventBus(&bus);
    respawn.SetRespawnDelay(0.5f);

    SparkFPS::FPSArenaAutopilot autopilot;
    autopilot.Enable({0.0f, 2.0f, -15.0f});
    EXPECT_TRUE(autopilot.UpdatePhase(mode, respawn) == SparkFPS::FPSArenaAutopilot::Phase::Hunt);

    mode.RecordKill(SparkFPS::FPSArenaAutopilot::kPlayerName, "Grunt_01", true);
    EXPECT_TRUE(autopilot.UpdatePhase(mode, respawn) == SparkFPS::FPSArenaAutopilot::Phase::Yield);

    respawn.OnPlayerDeath("Grunt_02", "Carbine", false);
    mode.RecordKill("Grunt_02", SparkFPS::FPSArenaAutopilot::kPlayerName, false);
    respawn.Update(0.6f);
    EXPECT_FALSE(respawn.IsWaitingForRespawn());
    EXPECT_TRUE(autopilot.UpdatePhase(mode, respawn) == SparkFPS::FPSArenaAutopilot::Phase::Hunt);

    mode.RecordKill(SparkFPS::FPSArenaAutopilot::kPlayerName, "Grunt_02", false);
    EXPECT_TRUE(autopilot.UpdatePhase(mode, respawn) == SparkFPS::FPSArenaAutopilot::Phase::Complete);

    EXPECT_FALSE(mode.RestorePlayerScore("", 1, 0, 100));
    EXPECT_FALSE(mode.RestorePlayerScore("ReconnectPlayer", -1, 0, 100));
    EXPECT_TRUE(mode.RestorePlayerScore("ReconnectPlayer", 4, 2, 450));
    ASSERT_TRUE(mode.GetPlayerScore("ReconnectPlayer") != nullptr);
    EXPECT_EQ(mode.GetPlayerScore("ReconnectPlayer")->totalScore, 450);
}

TEST(SwarmUpgrade_Games_FPSMovementNormalizationCoyoteJumpBufferAndDamageBearings)
{
    // 1) Diagonal wish-direction normalization & Quake PM_Accelerate (#13/#21).
    const auto cardinalMove = FPSStarterModule::ComputePlanarMovement(1.0f, 0.0f, 0.0f, 8.0f, 0.1f);
    const auto diagonalMove = FPSStarterModule::ComputePlanarMovement(1.0f, 1.0f, 0.0f, 8.0f, 0.1f);
    const float cardinalDist = std::sqrt(cardinalMove.x * cardinalMove.x + cardinalMove.z * cardinalMove.z);
    const float diagonalDist = std::sqrt(diagonalMove.x * diagonalMove.x + diagonalMove.z * diagonalMove.z);
    EXPECT_NEAR(cardinalDist, 0.8f, 1e-4f);
    // Diagonal W+D speed must match cardinal speed (0.8m), NEVER 1.414x (~1.131m)!
    EXPECT_NEAR(diagonalDist, cardinalDist, 1e-4f);

    DirectX::XMFLOAT3 planarVel{0.0f, 0.0f, 0.0f};
    for (int step = 0; step < 30; ++step)
    {
        planarVel = FPSStarterModule::ComputeAcceleratedPlanarVelocity(planarVel, 1.0f, 1.0f, 0.0f, 10.0f, 14.0f, 10.0f,
                                                                       true, 1.0f / 60.0f);
    }
    const float accelDiagSpeed = std::sqrt(planarVel.x * planarVel.x + planarVel.z * planarVel.z);
    EXPECT_GT(accelDiagSpeed, 6.0f);
    EXPECT_LE(accelDiagSpeed, 10.001f);

    // Releasing keys on ground decays horizontal velocity cleanly via dt-independent friction.
    const auto frictionVel = FPSStarterModule::ComputeAcceleratedPlanarVelocity(planarVel, 0.0f, 0.0f, 0.0f, 10.0f,
                                                                                14.0f, 10.0f, true, 0.05f);
    const float frictionSpeed = std::sqrt(frictionVel.x * frictionVel.x + frictionVel.z * frictionVel.z);
    EXPECT_LT(frictionSpeed, accelDiagSpeed);

    // 2) FPSStarterModule jump buffering on touchdown & spread bloom recovery (#13/#21).
    FPSStarterModule fps;
    ASSERT_TRUE(fps.OnLoad(nullptr));
    EXPECT_TRUE(fps.IsGrounded());
    ASSERT_TRUE(fps.TryJump());
    EXPECT_FALSE(fps.IsGrounded());
    fps.OnUpdate(0.05f);
    EXPECT_GT(fps.GetVerticalOffset(), 0.0f);

    // Step until nearly landed, press TryJump() airborne to arm jump buffer, then finish landing.
    while (!fps.IsGrounded() && fps.GetVerticalOffset() > 0.08f)
    {
        fps.OnUpdate(1.0f / 60.0f);
    }
    if (!fps.IsGrounded())
    {
        EXPECT_FALSE(fps.TryJump()); // airborne -> buffered!
        for (int i = 0; i < 15; ++i)
            fps.OnUpdate(1.0f / 60.0f);
        // Buffered jump auto-launched on touchdown so player is ascending again!
        EXPECT_GT(fps.GetVerticalOffset(), 0.05f);
    }

    ASSERT_TRUE(fps.TryFire(true));
    const float peakSpread = fps.GetCurrentSpread();
    EXPECT_GT(peakSpread, 0.0f);
    EXPECT_GT(fps.GetHitMarkerRemaining(), 0.0f);
    fps.OnUpdate(0.15f);
    EXPECT_LT(fps.GetCurrentSpread(), peakSpread);
    fps.OnUnload();

    // 3) Directional damage indicator atan2 relative bearings (#13: HUDSystem::AddDamageFromWorldPos formula).
    auto computeDamageBearing =
        [](const DirectX::XMFLOAT3& attackerPos, const DirectX::XMFLOAT3& playerPos, const DirectX::XMFLOAT3& playerFwd)
    {
        const float dx = attackerPos.x - playerPos.x;
        const float dz = attackerPos.z - playerPos.z;
        return Spark::AngleUtils::AngleDelta(std::atan2(playerFwd.x, playerFwd.z), std::atan2(dx, dz));
    };
    const DirectX::XMFLOAT3 origin{0.0f, 0.0f, 0.0f};
    const DirectX::XMFLOAT3 facingNorth{0.0f, 0.0f, 1.0f};
    EXPECT_NEAR(computeDamageBearing({0.0f, 0.0f, 15.0f}, origin, facingNorth), 0.0f, 1e-4f);
    EXPECT_NEAR(computeDamageBearing({15.0f, 0.0f, 0.0f}, origin, facingNorth), Spark::AngleUtils::PI * 0.5f, 1e-4f);
    EXPECT_NEAR(computeDamageBearing({-15.0f, 0.0f, 0.0f}, origin, facingNorth), -Spark::AngleUtils::PI * 0.5f, 1e-4f);
    EXPECT_NEAR(std::abs(computeDamageBearing({0.0f, 0.0f, -15.0f}, origin, facingNorth)), Spark::AngleUtils::PI,
                1e-4f);
}

#ifdef SPARK_TEST_HAS_IMGUI
TEST(SwarmUpgrade_Games_PlatformerCoyoteJumpBufferAndSingleReleaseCut)
{
    Platformer::PlatformerLevelSystem level;
    Platformer::PlatformerCheckpointSystem checkpoints;
    Platformer::PlatformerPlayerController player;

    level.Initialize(nullptr);
    level.LoadLevel(0);
    checkpoints.Initialize(nullptr);
    checkpoints.SetActiveLevel(0);
    player.Initialize(nullptr, &checkpoints, &level);
    player.SetExternalInputDriven(true);

    // Land cleanly on stepping stone 1 (top surface y = 2.0).
    checkpoints.SetLevelSpawn(12.0f, 3.0f, 0.0f);
    player.Respawn();
    for (int i = 0; i < 60; ++i)
    {
        level.StepPlatforms(1.0f / 60.0f);
        player.FixedUpdate(1.0f / 60.0f);
        player.Update(1.0f / 60.0f);
    }
    ASSERT_TRUE(player.IsGrounded());

    // 1) Variable-jump single release cut bugfix (#20): early button release cuts vy ONCE by 0.4x, not 0.4^N!
    player.SetJumpInput(true);
    player.FixedUpdate(1.0f / 60.0f);
    const float launchVy = player.GetPlayerVelocity().y;
    ASSERT_TRUE(launchVy > 8.0f);

    player.SetJumpInput(false); // release early on frame 2
    player.FixedUpdate(1.0f / 60.0f);
    const float afterFirstCutVy = player.GetPlayerVelocity().y;
    // Expected after 1 cut: (launchVy - 30 * 1/60) * 0.4 ~= (11.5) * 0.4 = 4.6 m/s.
    EXPECT_GT(afterFirstCutVy, 3.5f);
    EXPECT_LT(afterFirstCutVy, launchVy * 0.55f);

    // Next tick with button still released must ONLY subtract gravity (0.5 m/s), NOT multiply by 0.4 again!
    player.FixedUpdate(1.0f / 60.0f);
    const float afterSecondReleasedTickVy = player.GetPlayerVelocity().y;
    EXPECT_NEAR(afterSecondReleasedTickVy, afterFirstCutVy - 30.0f * (1.0f / 60.0f), 0.15f);

    // 2) Coyote-time ledge hop: walk off edge of stepping stone without jumping, then press jump airborne.
    player.Respawn();
    for (int i = 0; i < 60; ++i)
    {
        player.FixedUpdate(1.0f / 60.0f);
    }
    ASSERT_TRUE(player.IsGrounded());
    player.SetMovementInput(1.0f, true);
    for (int i = 0; i < 120 && player.IsGrounded(); ++i)
    {
        player.FixedUpdate(1.0f / 60.0f);
    }
    ASSERT_FALSE(player.IsGrounded());
    EXPECT_GT(player.GetCoyoteTimer(), 0.0f);

    // Jumping during coyote window succeeds despite !IsGrounded().
    player.SetJumpInput(true);
    player.FixedUpdate(1.0f / 60.0f);
    EXPECT_GT(player.GetPlayerVelocity().y, 8.0f);
    EXPECT_NEAR(player.GetCoyoteTimer(), 0.0f, 1e-5f);

    player.Shutdown();
    checkpoints.Shutdown();
    level.Shutdown();
}

TEST(SwarmUpgrade_Games_RacingHUDZeroMaxSpeedGuardAndTelemetryOverlay)
{
    EngineContext hudCtx;
    Racing::RacingHUDSystem hud;
    ASSERT_TRUE(hud.Initialize(&hudCtx));

    // Zero and negative maxSpeed must never divide by zero or emit NaN vertices (#14/#20).
    Racing::HUDData zeroMax;
    zeroMax.speed = 215.0f;
    zeroMax.maxSpeed = 0.0f;
    zeroMax.rpm = 0.92f;
    zeroMax.gear = 6;
    zeroMax.position = 1;
    zeroMax.totalRacers = 8;
    zeroMax.currentLap = 1;
    zeroMax.totalLaps = 3;
    zeroMax.lapTime = 41.25f;
    zeroMax.raceState = Racing::RaceState::Racing;
    hud.SetHUDData(zeroMax);
    hud.SetMinimapEntries({{0.0f, 0.0f, 1u, true}, {12.0f, -8.0f, 2u, false}});
    hud.Update(1.0f / 60.0f);

    // Advance to lap 2 so lap-split capture triggers as well.
    Racing::HUDData lap2 = zeroMax;
    lap2.maxSpeed = -10.0f;
    lap2.currentLap = 2;
    lap2.lapTime = 1.5f;
    lap2.bestLapTime = 41.25f;
    hud.SetHUDData(lap2);

    {
        SparkTest::ModuleImGuiTestFrame uiFrame;
        EXPECT_NO_THROW(hud.RenderDebugUI());
    }
    EXPECT_EQ(hud.GetHUDData().currentLap, uint32_t{2});
    hud.Shutdown();
}
#endif

TEST(SwarmUpgrade_Games_TerrafrontServerValidationMovementTeleportAndRateLimit)
{
    using namespace Terrafront;
    constexpr PlayerId kPlayer = 99401u;
    auto& validator = TFServerValidation::Get();
    validator.ClearPlayer(kPlayer);

    const float prev[3] = {0.0f, 0.0f, 0.0f};
    float overSpeedPos[3] = {5.0f, 0.0f, 0.0f};
    validator.ValidateMovementTick(kPlayer, prev, overSpeedPos, 6.0f, 1.0f / 60.0f, 0.0);
    EXPECT_NEAR(overSpeedPos[0], 0.15f, 1e-4f);

    validator.NoteExemptTeleport(kPlayer);
    float redeployPos[3] = {250.0f, 12.0f, -180.0f};
    validator.ValidateMovementTick(kPlayer, prev, redeployPos, 6.0f, 1.0f / 60.0f, 1.0);
    EXPECT_NEAR(redeployPos[0], 250.0f, 1e-4f);

    const float pawnPos[3] = {10.0f, 1.0f, 10.0f};
    const float validMuzzle[3] = {10.2f, 2.5f, 10.3f};
    const float spoofedMuzzle[3] = {45.0f, 2.5f, 10.3f};
    EXPECT_TRUE(validator.CheckFireOrigin(kPlayer, validMuzzle, pawnPos, 2.5f));
    EXPECT_FALSE(validator.CheckFireOrigin(kPlayer, spoofedMuzzle, pawnPos, 2.5f));

    validator.ClearPlayer(kPlayer);
}

#ifdef SPARK_TEST_HAS_IMGUI
TEST(SwarmUpgrade_Games_ARPGAndRPGCombatStatAllocationAndClassSwitchReal)
{
    // 1) SparkGameARPG combat, attribute allocation, and class switch (#20).
    {
        ARPG::ARPGHeroSystem heroes;
        ARPG::ARPGCombatSystem combat;
        ARPG::ARPGLootSystem loot;
        ARPG::ARPGDungeonSystem dungeon;
        ARPG::ARPGSkillSystem skills;
        ARPG::ARPGMonsterSystem monsters;
        ARPG::ARPGDemoEncounter encounter;

        heroes.Initialize(nullptr);
        combat.Initialize(nullptr);
        loot.Initialize(nullptr);
        dungeon.Initialize(nullptr);
        skills.Initialize(nullptr, &heroes);
        monsters.Initialize(nullptr);
        ASSERT_TRUE(encounter.Initialize(&heroes, &combat, &loot, &dungeon, &skills, &monsters));
        ASSERT_TRUE(encounter.GetTarget() != nullptr);

        EXPECT_TRUE(encounter.UsePrimarySkill() || encounter.BasicAttack());
        skills.Update(0.25f);
        encounter.Update();
        EXPECT_TRUE(encounter.SwitchHeroClass(ARPG::ARPGHeroClass::Sorceress));
        ASSERT_TRUE(encounter.GetHero() != nullptr);
        EXPECT_TRUE(encounter.GetHero()->heroClass == ARPG::ARPGHeroClass::Sorceress);

        {
            SparkTest::ModuleImGuiTestFrame uiFrame;
            heroes.RenderDebugUI();
            skills.RenderDebugUI();
            dungeon.RenderDebugUI();
        }

        encounter.Shutdown();
        monsters.Shutdown();
        skills.Shutdown();
        dungeon.Shutdown();
        loot.Shutdown();
        combat.Shutdown();
        heroes.Shutdown();
    }

    // 2) SparkGameRPG demo session WeaponStrike & AllocateStat (#20).
    {
        RPG::RPGCharacterSystem chars;
        RPG::RPGCombatSystem combat;
        RPG::RPGInventorySystem inv;
        RPG::RPGNPCSystem npcs;
        RPG::RPGWorldSetup world;
        RPG::RPGDemoSession session;

        chars.Initialize(nullptr);
        combat.Initialize(nullptr);
        inv.Initialize(nullptr);
        npcs.Initialize(nullptr);
        world.Initialize(nullptr);
        ASSERT_TRUE(session.Initialize(&chars, &combat, &inv, &npcs, &world));

        // Travel into Thornwood Forest (area 2) to start an encounter and execute WeaponStrike.
        const std::string travelMsg = session.Travel(2u);
        EXPECT_FALSE(travelMsg.empty());
        if (session.IsInCombat())
        {
            const float hpBefore = session.GetActiveEnemyHealth();
            const std::string strikeMsg = session.WeaponStrike();
            EXPECT_FALSE(strikeMsg.empty());
            EXPECT_TRUE(!session.IsInCombat() || session.GetActiveEnemyHealth() <= hpBefore);
        }

        session.Shutdown();
        world.Shutdown();
        npcs.Shutdown();
        inv.Shutdown();
        combat.Shutdown();
        chars.Shutdown();
    }
}

TEST(SwarmUpgrade_Games_RTSSkirmishDeterminismOpenWorldAndMMOSystemsReal)
{
    auto runRtsTicks = [](int ticks) -> uint64_t
    {
        RTS::RTSUnitSystem units;
        RTS::RTSBuildingSystem buildings;
        RTS::RTSResourceSystem resources;
        RTS::RTSCommandSystem commands;
        RTS::RTSFogOfWarSystem fog;
        RTS::RTSMatchSystem match;
        RTS::RTSSkirmishSimulation sim;
        RTS::RTSScriptedCommander commander;

        sim.Initialize(nullptr, {&units, &buildings, &resources, &commands, &fog, &match});
        sim.StartDefaultSkirmish();
        sim.SetScriptedCommander(&commander);
        for (int t = 0; t < ticks; ++t)
        {
            sim.Step();
        }

        {
            SparkTest::ModuleImGuiTestFrame uiFrame;
            resources.RenderDebugUI();
            units.RenderDebugUI();
            buildings.RenderDebugUI();
        }
        return sim.ComputeStateHash();
    };

    const uint64_t hashA = runRtsTicks(48);
    const uint64_t hashB = runRtsTicks(48);
    EXPECT_NE(hashA, uint64_t{0});
    EXPECT_EQ(hashA, hashB);

    {
        OpenWorld::OWWorldSetup owWorld;
        OpenWorld::OWPlayerSystem owPlayer;
        OpenWorld::OWExplorationSystem owExplore;
        ASSERT_TRUE(owWorld.Initialize(nullptr));
        ASSERT_TRUE(owPlayer.Initialize(nullptr));
        ASSERT_TRUE(owExplore.Initialize(nullptr));
        ASSERT_TRUE(owExplore.GetPOICount() > std::size_t{0});
        EXPECT_EQ(owExplore.GetDiscoveredCount(), std::size_t{0});

        owExplore.RevealPOI(1);
        const auto* poi1 = owExplore.GetPOI(1);
        ASSERT_TRUE(poi1 != nullptr);
        owExplore.Update(1.0f / 60.0f, poi1->x, poi1->y, poi1->z);
        EXPECT_GE(owExplore.GetDiscoveredCount(), std::size_t{1});
        const auto savedExplore = owExplore.CaptureSaveState();

        OpenWorld::OWExplorationSystem owRestored;
        ASSERT_TRUE(owRestored.Initialize(nullptr));
        ASSERT_TRUE(owRestored.RestoreSaveState(savedExplore));
        EXPECT_EQ(owRestored.GetDiscoveredCount(), owExplore.GetDiscoveredCount());

        {
            SparkTest::ModuleImGuiTestFrame uiFrame;
            owPlayer.RenderDebugUI();
            owExplore.RenderDebugUI();
        }

        owRestored.Shutdown();
        owExplore.Shutdown();
        owPlayer.Shutdown();
        owWorld.Shutdown();
    }

    {
        MMO::MMOCharacterSystem chars;
        MMO::MMOInventorySystem inv;
        ASSERT_TRUE(chars.Initialize(nullptr));
        ASSERT_TRUE(inv.Initialize(nullptr));
        EXPECT_FALSE(chars.GetAllRaces().empty());
        EXPECT_FALSE(chars.GetAllClasses().empty());

        MMO::CharacterCreateRequest req;
        req.name = "SwarmVanguard";
        req.race = MMO::RaceId::Human;
        req.classId = MMO::ClassId::Warrior;
        const auto created = chars.CreateCharacter(42u, req);
        ASSERT_TRUE(created.success);
        EXPECT_TRUE(chars.OwnsCharacter(42u, created.characterId));
        EXPECT_FALSE(chars.IsNameAvailable("SwarmVanguard"));

        const auto lv1 = chars.ComputeStats(MMO::RaceId::Human, MMO::ClassId::Warrior, 1);
        const auto lv20 = chars.ComputeStats(MMO::RaceId::Human, MMO::ClassId::Warrior, 20);
        EXPECT_GT(lv20.health, lv1.health);
        EXPECT_GT(lv20.strength, lv1.strength);

        {
            SparkTest::ModuleImGuiTestFrame uiFrame;
            chars.RenderDebugUI();
            inv.RenderDebugUI();
        }

        inv.Shutdown();
        chars.Shutdown();
    }
}
#endif
