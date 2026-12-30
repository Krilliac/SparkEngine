/**
 * @file TestWave5PublicSdkPlatformer.cpp
 * @brief Wave 5 (SDK-250 / W2-P3-2): verify SparkGamePlatformer's pure SparkPublicSDK ABI v15 migration.
 *
 * Covers:
 * - Zero private SparkEngine/Source includes across GameModules/SparkGamePlatformer/Source
 * - Pure SparkPublicSDK CMakeLists.txt structure and negative INCLUDE_DIRECTORIES guard
 * - Live-world 3D kit prop + Platformer_MainCamera staging via ITemplateSceneService v15
 * - Moving/disappearing platform sync and clean teardown on level switch / destruction
 * - Collectible coin staging, bob/spin animation, destruction on pickup, and reset
 * - Hazard spike tile staging and teardown
 * - NativeInput keyboard driving of PlatformerPlayerController
 * - PlatformerEngineSystems wiring via IMusicService, IDestructionService, IReplayService, ISaveService, EventBus
 * - Save/load progress round-trip via ISaveService
 * - Builtin state-validation rule registration via ITemplateSceneService::AddBuiltinStateRule
 * - Graceful headless behavior when ITemplateSceneService is null
 */

#include "TestFramework.h"

#include "Audio/MusicManager.h"
#include "Core/EngineContext.h"
#include "Engine/Destruction/DestructionSystem.h"
#include "Engine/ECS/Components.h"
#include "Engine/Replay/ReplaySystem.h"
#include "Engine/SaveSystem/SaveSystem.h"
#include "Input/InputManager.h"

#include <Spark/EventSystem.h>
#include <Spark/IStateValidation.h>
#include <Spark/ITemplateSceneService.h>

#ifdef SPARK_TEST_HAS_IMGUI
#include "../GameModules/SparkGamePlatformer/Source/Checkpoint/PlatformerCheckpointSystem.h"
#include "../GameModules/SparkGamePlatformer/Source/Collectible/PlatformerCollectibleSystem.h"
#include "../GameModules/SparkGamePlatformer/Source/Core/PlatformerEngineSystems.h"
#include "../GameModules/SparkGamePlatformer/Source/Core/PlatformerLevelFlow.h"
#include "../GameModules/SparkGamePlatformer/Source/Core/PlatformerProgress.h"
#include "../GameModules/SparkGamePlatformer/Source/Hazard/PlatformerHazardSystem.h"
#include "../GameModules/SparkGamePlatformer/Source/Level/PlatformerLevelSystem.h"
#include "../GameModules/SparkGamePlatformer/Source/Player/PlatformerPlayerController.h"
#endif

#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace
{
    namespace fs = std::filesystem;

    std::string ReadWholeFile(const fs::path& path)
    {
        std::ifstream input(path, std::ios::in | std::ios::binary);
        if (!input.is_open())
        {
            return {};
        }
        return std::string{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
    }

    bool ExtractIncludePath(std::string_view line, std::string& outHeader)
    {
        size_t pos = 0;
        while (pos < line.size() && (line[pos] == ' ' || line[pos] == '\t'))
        {
            ++pos;
        }
        if (pos >= line.size() || line[pos] != '#')
        {
            return false;
        }
        ++pos;
        while (pos < line.size() && (line[pos] == ' ' || line[pos] == '\t'))
        {
            ++pos;
        }
        constexpr std::string_view kInclude = "include";
        if (line.substr(pos, kInclude.size()) != kInclude)
        {
            return false;
        }
        pos += kInclude.size();
        while (pos < line.size() && (line[pos] == ' ' || line[pos] == '\t'))
        {
            ++pos;
        }
        if (pos >= line.size() || (line[pos] != '"' && line[pos] != '<'))
        {
            return false;
        }
        const char closeChar = (line[pos] == '"') ? '"' : '>';
        ++pos;
        const size_t end = line.find(closeChar, pos);
        if (end == std::string_view::npos || end <= pos)
        {
            return false;
        }
        outHeader.assign(line.substr(pos, end - pos));
        return true;
    }

    struct ScopedTempWorkingDir
    {
        fs::path previous = fs::current_path();
        fs::path root;

        explicit ScopedTempWorkingDir(const char* tag)
        {
            const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
            root =
                fs::temp_directory_path() / (std::string("spark-w5-platformer-") + tag + "-" + std::to_string(stamp));
            fs::create_directories(root);
            fs::current_path(root);
        }

        ~ScopedTempWorkingDir()
        {
            std::error_code ec;
            fs::current_path(previous, ec);
            fs::remove_all(root, ec);
        }

        ScopedTempWorkingDir(const ScopedTempWorkingDir&) = delete;
        ScopedTempWorkingDir& operator=(const ScopedTempWorkingDir&) = delete;
    };

    size_t CountNamedEntities(World& world, std::string_view name)
    {
        size_t count = 0;
        for (const EntityID entity : world.GetEntitiesWith<NameComponent>())
        {
            const auto* comp = world.GetComponent<NameComponent>(entity);
            if (comp && comp->name == name)
            {
                ++count;
            }
        }
        return count;
    }

    EntityID FindNamedEntity(World& world, std::string_view name)
    {
        for (const EntityID entity : world.GetEntitiesWith<NameComponent>())
        {
            const auto* comp = world.GetComponent<NameComponent>(entity);
            if (comp && comp->name == name)
            {
                return entity;
            }
        }
        return entt::null;
    }

    size_t CountMeshAssetProps(World& world, std::string_view meshPath)
    {
        size_t count = 0;
        for (const EntityID entity : world.GetEntitiesWith<MeshRenderer>())
        {
            const auto* mesh = world.GetComponent<MeshRenderer>(entity);
            if (mesh && mesh->meshPath == meshPath)
            {
                ++count;
            }
        }
        return count;
    }
} // namespace

TEST(Wave5PublicSdkPlatformer_ZeroPrivateEngineIncludesInSources)
{
    const fs::path repoRoot(SPARK_TEST_SOURCE_DIR);
    const fs::path moduleSource = repoRoot / "GameModules" / "SparkGamePlatformer" / "Source";
    const fs::path engineSource = repoRoot / "SparkEngine" / "Source";
    const fs::path sdkInclude = repoRoot / "SparkSDK" / "Include";

    ASSERT_TRUE(fs::is_directory(moduleSource));
    ASSERT_TRUE(fs::is_directory(engineSource));
    ASSERT_TRUE(fs::is_directory(sdkInclude));

    size_t scannedFiles = 0;
    std::vector<std::string> privateIncludeViolations;

    for (const auto& entry : fs::recursive_directory_iterator(moduleSource))
    {
        if (!entry.is_regular_file())
        {
            continue;
        }
        const std::string ext = entry.path().extension().string();
        if (ext != ".h" && ext != ".hpp" && ext != ".cpp")
        {
            continue;
        }
        ++scannedFiles;

        std::ifstream file(entry.path());
        ASSERT_TRUE(file.is_open());

        std::string line;
        size_t lineNumber = 0;
        while (std::getline(file, line))
        {
            ++lineNumber;
            std::string header;
            if (!ExtractIncludePath(line, header))
            {
                continue;
            }

            const bool resolvesLocally =
                fs::exists(entry.path().parent_path() / header) || fs::exists(moduleSource / header);
            const bool resolvesInPublicSdk =
                fs::exists(sdkInclude / header) || fs::exists(sdkInclude / "Spark" / header);
            const bool resolvesInPrivateEngine = fs::exists(engineSource / header);

            if (resolvesInPrivateEngine && !resolvesLocally && !resolvesInPublicSdk)
            {
                privateIncludeViolations.push_back(entry.path().filename().string() + ":" + std::to_string(lineNumber) +
                                                   " -> " + header);
            }
        }
    }

    EXPECT_GE(scannedFiles, size_t{20});
    EXPECT_EQ(privateIncludeViolations.size(), size_t{0});
}

TEST(Wave5PublicSdkPlatformer_CMakeListsUsesPurePublicSdkAndGuard)
{
    const fs::path cmakePath =
        fs::path(SPARK_TEST_SOURCE_DIR) / "GameModules" / "SparkGamePlatformer" / "CMakeLists.txt";
    const std::string content = ReadWholeFile(cmakePath);
    ASSERT_FALSE(content.empty());

    EXPECT_STR_CONTAINS(content, "COMPONENTS GameModules");
    EXPECT_STR_CONTAINS(content, "spark_add_game_module(SparkGamePlatformer");
    EXPECT_STR_CONTAINS(content, "INCLUDE_DIRECTORIES");
    EXPECT_STR_CONTAINS(content, "FATAL_ERROR");
    EXPECT_STR_CONTAINS(content, "spark_stage_game_module_content(SparkGamePlatformer");

    EXPECT_EQ(content.find("ENGINE_SOURCE_DIR"), std::string::npos);
    EXPECT_EQ(content.find("THIRDPARTY_INCLUDE_DIRS"), std::string::npos);
    EXPECT_EQ(content.find("SparkEngineInterface"), std::string::npos);
    EXPECT_EQ(content.find("Jolt"), std::string::npos);
    EXPECT_EQ(content.find("miniz"), std::string::npos);
    EXPECT_EQ(content.find("tinyobjloader"), std::string::npos);
}

#ifdef SPARK_TEST_HAS_IMGUI

namespace
{
    using namespace Platformer;

    struct LivePlatformerHost
    {
        World world;
        InputManager input;
        EngineContext context;
        EntityID sentinel = entt::null;

        LivePlatformerHost()
        {
            sentinel = world.CreateEntity("Host_Sentinel");
            context.SetWorld(&world);
            context.SetInput(&input);
        }

        ~LivePlatformerHost() { context.SetWorld(nullptr); }

        LivePlatformerHost(const LivePlatformerHost&) = delete;
        LivePlatformerHost& operator=(const LivePlatformerHost&) = delete;
    };
} // namespace

TEST(Wave5PublicSdkPlatformer_LevelFlowStagesKitPropsAndMainCamera)
{
    LivePlatformerHost host;

    PlatformerLevelSystem level;
    PlatformerCheckpointSystem checkpoints;
    PlatformerPlayerController player;
    PlatformerCollectibleSystem collectibles;
    PlatformerHazardSystem hazards;

    ASSERT_TRUE(level.Initialize(&host.context));
    ASSERT_TRUE(checkpoints.Initialize(&host.context));
    ASSERT_TRUE(player.Initialize(&host.context, &checkpoints, &level));
    ASSERT_TRUE(collectibles.Initialize(nullptr));
    ASSERT_TRUE(hazards.Initialize(nullptr));

    {
        PlatformerLevelFlow flow(level, player, collectibles, hazards, checkpoints);
        ASSERT_TRUE(flow.StartLevel(0));

        // Main camera staged via ITemplateSceneService::CreateMainCamera
        const EntityID camEntity = FindNamedEntity(host.world, "Platformer_MainCamera");
        ASSERT_TRUE(camEntity != entt::null);
        const auto* cam = host.world.GetComponent<Camera>(camEntity);
        const auto* camTransform = host.world.GetComponent<Transform>(camEntity);
        ASSERT_TRUE(cam != nullptr);
        ASSERT_TRUE(camTransform != nullptr);
        EXPECT_TRUE(cam->isMainCamera);
        EXPECT_NEAR(cam->fov, 60.0f, 1e-3f);
        EXPECT_LT(camTransform->position.z, 0.0f);

        // Level 0 (Green Hills): 10 standard platforms + 1 bouncy spring pad + 1 goal flag
        EXPECT_EQ(CountNamedEntities(host.world, "Platformer_Platform"), size_t{10});
        EXPECT_EQ(CountNamedEntities(host.world, "Platformer_SpringPad"), size_t{1});
        EXPECT_EQ(CountNamedEntities(host.world, "Platformer_GoalFlag"), size_t{1});
        EXPECT_EQ(CountNamedEntities(host.world, "Platformer_SkyIsland"), size_t{5});
        EXPECT_EQ(CountNamedEntities(host.world, "Platformer_SkySpring"), size_t{2});
        EXPECT_EQ(CountNamedEntities(host.world, "Platformer_SkyGem"), size_t{5});
        EXPECT_EQ(CountNamedEntities(host.world, "Platformer_SpringLauncher"), size_t{1});
        EXPECT_EQ(CountNamedEntities(host.world, "Platformer_GoalArch"), size_t{1});
        EXPECT_EQ(CountNamedEntities(host.world, "Platformer_CheckpointBeacon"), size_t{3});
        EXPECT_EQ(CountNamedEntities(host.world, "Platformer_BellTower"), size_t{1});
        EXPECT_EQ(CountNamedEntities(host.world, "Platformer_GearBridge"), size_t{1});
        EXPECT_EQ(CountNamedEntities(host.world, "Platformer_WindmillLift"), size_t{1});
        // Sky islands and sky springs reuse the playable meshes but have no platform collider.
        EXPECT_EQ(CountMeshAssetProps(host.world, "Assets/Models/Platformer/Kit/floating_platform.obj"), size_t{15});
        EXPECT_EQ(CountMeshAssetProps(host.world, "Assets/Models/Platformer/Kit/spring_pad.obj"), size_t{3});
        EXPECT_EQ(CountMeshAssetProps(host.world, "Assets/Models/Platformer/Kit/goal_flag.obj"), size_t{1});
    }

    // Destroying PlatformerLevelFlow cleans up all staged props and camera while leaving host sentinel intact
    EXPECT_EQ(host.world.GetEntityCount(), size_t{1});
    EXPECT_TRUE(host.world.GetRegistry().valid(host.sentinel));

    hazards.Shutdown();
    collectibles.Shutdown();
    player.Shutdown();
    checkpoints.Shutdown();
    level.Shutdown();
}

TEST(Wave5PublicSdkPlatformer_LevelFlowSyncsMovingPlatformsAndCamera)
{
    LivePlatformerHost host;

    PlatformerLevelSystem level;
    PlatformerCheckpointSystem checkpoints;
    PlatformerPlayerController player;
    PlatformerCollectibleSystem collectibles;
    PlatformerHazardSystem hazards;

    ASSERT_TRUE(level.Initialize(&host.context));
    ASSERT_TRUE(checkpoints.Initialize(&host.context));
    ASSERT_TRUE(player.Initialize(&host.context, &checkpoints, &level));
    ASSERT_TRUE(collectibles.Initialize(nullptr));
    ASSERT_TRUE(hazards.Initialize(nullptr));

    PlatformerLevelFlow flow(level, player, collectibles, hazards, checkpoints);
    ASSERT_TRUE(flow.StartLevel(0));

    // Find the moving platform entity (collider 3 starts at centre x = 28, top y = 4 -> mesh pos (28, 3, 0))
    EntityID movingEntity = entt::null;
    for (const EntityID entity : host.world.GetEntitiesWith<NameComponent, Transform>())
    {
        const auto* name = host.world.GetComponent<NameComponent>(entity);
        const auto* tr = host.world.GetComponent<Transform>(entity);
        if (name && tr && name->name == "Platformer_Platform" && std::abs(tr->position.x - 28.0f) < 0.05f)
        {
            movingEntity = entity;
            break;
        }
    }
    ASSERT_TRUE(movingEntity != entt::null);

    const float initialX = host.world.GetComponent<Transform>(movingEntity)->position.x;
    const EntityID camEntity = FindNamedEntity(host.world, "Platformer_MainCamera");
    ASSERT_TRUE(camEntity != entt::null);
    const float initialCamX = host.world.GetComponent<Transform>(camEntity)->position.x;

    player.SetExternalInputDriven(true);
    player.SetMovementInput(1.0f, false);
    for (int step = 0; step < 60; ++step)
    {
        flow.StepFixed(1.0f / 60.0f);
        flow.StepFrame(1.0f / 60.0f);
    }

    const float movedX = host.world.GetComponent<Transform>(movingEntity)->position.x;
    const auto& movingCollider = level.GetActiveColliders().at(3);
    const float expectedColliderCenterX = (movingCollider.minX + movingCollider.maxX) * 0.5f;
    EXPECT_GT(movedX, initialX + 0.5f);
    EXPECT_NEAR(movedX, expectedColliderCenterX, 1e-3f);

    const float updatedCamX = host.world.GetComponent<Transform>(camEntity)->position.x;
    EXPECT_GT(updatedCamX, initialCamX + 0.5f);

    hazards.Shutdown();
    collectibles.Shutdown();
    player.Shutdown();
    checkpoints.Shutdown();
    level.Shutdown();
}

TEST(Wave5PublicSdkPlatformer_LevelFlowSwitchReplacesKitWithoutLeak)
{
    LivePlatformerHost host;

    PlatformerLevelSystem level;
    PlatformerCheckpointSystem checkpoints;
    PlatformerPlayerController player;
    PlatformerCollectibleSystem collectibles;
    PlatformerHazardSystem hazards;

    ASSERT_TRUE(level.Initialize(&host.context));
    ASSERT_TRUE(checkpoints.Initialize(&host.context));
    ASSERT_TRUE(player.Initialize(&host.context, &checkpoints, &level));
    ASSERT_TRUE(collectibles.Initialize(nullptr));
    ASSERT_TRUE(hazards.Initialize(nullptr));

    PlatformerLevelFlow flow(level, player, collectibles, hazards, checkpoints);
    ASSERT_TRUE(flow.StartLevel(0));
    const size_t level0Entities = host.world.GetEntityCount();
    // Three landmarks, five islands and gems, three decorative springs, a goal flag and an arch.
    constexpr size_t sharedScenery = 3 + 5 + 5 + 3 + 2;
    constexpr size_t hostAndCamera = 2;
    constexpr size_t courierAndBackdrop = 7; // body, two boots, landing marker, sky, coast, airship
    ASSERT_EQ(level.GetActiveColliders().size(), size_t{11});
    EXPECT_EQ(CountNamedEntities(host.world, "Platformer_CheckpointBeacon"), size_t{3});
    EXPECT_EQ(CountNamedEntities(host.world, "Platformer_Deck"), size_t{10});
    EXPECT_EQ(level0Entities, hostAndCamera + size_t{11} + sharedScenery + size_t{3} + courierAndBackdrop + size_t{10});

    // Unlock level 1 via 3-star completion of level 0
    level.CompleteLevel(10.0f, 0);
    ASSERT_TRUE(flow.StartLevel(1));

    // Scorching Sands has nine platforms, no playable spring and two checkpoints.
    ASSERT_EQ(level.GetActiveColliders().size(), size_t{9});
    EXPECT_EQ(CountNamedEntities(host.world, "Platformer_Platform"), size_t{9});
    EXPECT_EQ(CountNamedEntities(host.world, "Platformer_SpringPad"), size_t{0});
    EXPECT_EQ(CountNamedEntities(host.world, "Platformer_CheckpointBeacon"), size_t{2});
    EXPECT_EQ(CountNamedEntities(host.world, "Platformer_SkyIsland"), size_t{5});
    EXPECT_EQ(CountNamedEntities(host.world, "Platformer_SkySpring"), size_t{2});
    EXPECT_EQ(CountNamedEntities(host.world, "Platformer_Deck"), size_t{9});
    EXPECT_EQ(host.world.GetEntityCount(),
              hostAndCamera + size_t{9} + sharedScenery + size_t{2} + courierAndBackdrop + size_t{9});
    EXPECT_EQ(CountNamedEntities(host.world, "Platformer_MainCamera"), size_t{1});
    EXPECT_EQ(CountNamedEntities(host.world, "Platformer_GoalFlag"), size_t{1});

    hazards.Shutdown();
    collectibles.Shutdown();
    player.Shutdown();
    checkpoints.Shutdown();
    level.Shutdown();
}

TEST(Wave5PublicSdkPlatformer_CollectiblesStageAnimateAndDestroyOnPickup)
{
    LivePlatformerHost host;
    PlatformerCollectibleSystem collectibles;
    ASSERT_TRUE(collectibles.Initialize(&host.context));

    // Demo builds 8 coins in a line along x = 5, 7, 9, 11, 13, 15, 17, 19
    EXPECT_EQ(CountNamedEntities(host.world, "Platformer_Coin"), size_t{8});
    EXPECT_EQ(CountMeshAssetProps(host.world, "Assets/Models/Platformer/Kit/coin.obj"), size_t{8});

    const EntityID firstCoin = FindNamedEntity(host.world, "Platformer_Coin");
    ASSERT_TRUE(firstCoin != entt::null);
    const float initialRotY = host.world.GetComponent<Transform>(firstCoin)->rotation.y;

    collectibles.Update(0.25f);
    collectibles.Render();
    const float animatedRotY = host.world.GetComponent<Transform>(firstCoin)->rotation.y;
    EXPECT_NE(animatedRotY, initialRotY);

    // Collecting the first coin at (5, 1, 0) destroys its owned World entity
    const auto initialProgress = collectibles.CaptureProgress();
    const auto pickups = collectibles.CheckCollection(5.0f, 1.0f, 0.0f, false);
    ASSERT_EQ(pickups.size(), size_t{1});
    EXPECT_EQ(collectibles.GetCoinsCollected(), 1);
    EXPECT_EQ(CountNamedEntities(host.world, "Platformer_Coin"), size_t{7});

    // Restoring an earlier save where the coin was uncollected recreates its visual mesh prop
    ASSERT_TRUE(collectibles.RestoreProgress(initialProgress));
    EXPECT_EQ(collectibles.GetCoinsCollected(), 0);
    EXPECT_EQ(CountNamedEntities(host.world, "Platformer_Coin"), size_t{8});

    // ResetLevel re-stages all 8 coins cleanly without leaking duplicates
    collectibles.ResetLevel(0);
    EXPECT_EQ(CountNamedEntities(host.world, "Platformer_Coin"), size_t{8});

    // Shutdown destroys all owned coin entities and closes the session
    collectibles.Shutdown();
    EXPECT_EQ(CountNamedEntities(host.world, "Platformer_Coin"), size_t{0});
    EXPECT_EQ(host.world.GetEntityCount(), size_t{1});
    EXPECT_TRUE(host.world.GetRegistry().valid(host.sentinel));
}

TEST(Wave5PublicSdkPlatformer_HazardsStageSpikeTilesAndDestroyOnShutdown)
{
    LivePlatformerHost host;
    PlatformerHazardSystem hazards;
    ASSERT_TRUE(hazards.Initialize(&host.context));

    // Demo spike pit is 20 m wide x 4 m deep = 80 spike tiles
    EXPECT_EQ(CountNamedEntities(host.world, "Platformer_SpikeTile"), size_t{80});
    EXPECT_EQ(CountMeshAssetProps(host.world, "Assets/Models/Platformer/Kit/spike_hazard.obj"), size_t{80});

    hazards.Shutdown();
    EXPECT_EQ(CountNamedEntities(host.world, "Platformer_SpikeTile"), size_t{0});
    EXPECT_EQ(host.world.GetEntityCount(), size_t{1});
    EXPECT_TRUE(host.world.GetRegistry().valid(host.sentinel));
}

TEST(Wave5PublicSdkPlatformer_PlayerControllerReadsNativeInput)
{
    LivePlatformerHost host;

    PlatformerLevelSystem level;
    PlatformerCheckpointSystem checkpoints;
    PlatformerPlayerController player;

    ASSERT_TRUE(level.Initialize(&host.context));
    ASSERT_TRUE(level.LoadLevel(0));
    ASSERT_TRUE(checkpoints.Initialize(&host.context));
    checkpoints.SetLevelSpawn(0.0f, 0.0f, 0.0f);
    ASSERT_TRUE(player.Initialize(&host.context, &checkpoints, &level));
    player.Respawn();

    // Hold 'D' via InputManager -> read through Spark::NativeInput inside PlatformerPlayerController::ProcessInput
    host.input.HandleMessage(WM_KEYDOWN, 'D', 0);
    host.input.Update();
    for (int i = 0; i < 6; ++i)
    {
        player.Update(1.0f / 60.0f);
        player.FixedUpdate(1.0f / 60.0f);
    }
    EXPECT_GT(player.GetPlayerVelocity().x, 1.0f);
    EXPECT_GT(player.GetPlayerPosition().x, 0.05f);

    // Release 'D', press Space -> buffered jump executes through NativeInput
    host.input.HandleMessage(WM_KEYUP, 'D', 0);
    host.input.HandleMessage(WM_KEYDOWN, ' ', 0);
    host.input.Update();
    player.Update(1.0f / 60.0f);
    player.FixedUpdate(1.0f / 60.0f);
    EXPECT_GT(player.GetPlayerVelocity().y, 5.0f);
    EXPECT_EQ(player.GetStateString(), std::string("Jumping"));

    player.Shutdown();
    checkpoints.Shutdown();
    level.Shutdown();
}

TEST(Wave5PublicSdkPlatformer_EngineSystemsWireServicesViaPublicSdk)
{
    ScopedTempWorkingDir tempDir("services");

    LivePlatformerHost host;
    Spark::EventBus eventBus;
    Spark::ReplaySystem replay;
    auto& music = Spark::Audio::MusicManager::GetInstance();
    auto& destruction = Spark::DestructionSystem::GetInstance();
    auto& saveSystem = Spark::SaveSystem::GetInstance();
    const std::string previousSaveDir = saveSystem.GetSaveDirectory();

    music.Shutdown();
    music.Initialize();
    destruction.Shutdown();
    destruction.Initialize();

    host.context.SetEventBus(&eventBus);
    host.context.SetMusic(&music);
    host.context.SetDestruction(&destruction);
    host.context.SetReplay(&replay);
    host.context.SetSaveSystem(&saveSystem);

    PlatformerLevelSystem level;
    PlatformerCheckpointSystem checkpoints;
    PlatformerCollectibleSystem collectibles;
    PlatformerPlayerController player;
    ASSERT_TRUE(level.Initialize(&host.context));
    ASSERT_TRUE(checkpoints.Initialize(&host.context));
    ASSERT_TRUE(collectibles.Initialize(nullptr));
    ASSERT_TRUE(player.Initialize(&host.context, &checkpoints, &level));

    PlatformerEngineSystems engineSystems;
    const PlatformerProgressSystems progress{&level, &collectibles, &checkpoints, &player};
    ASSERT_TRUE(engineSystems.Initialize(&host.context, progress));

    // Verify MusicService registered all 5 tracks
    EXPECT_TRUE(music.GetTrack("world_1_theme") != nullptr);
    EXPECT_TRUE(music.GetTrack("world_2_theme") != nullptr);
    EXPECT_TRUE(music.GetTrack("boss_theme") != nullptr);
    EXPECT_TRUE(music.GetTrack("victory_jingle") != nullptr);
    EXPECT_TRUE(music.GetTrack("game_over") != nullptr);

    // Verify DestructionService registered all 3 fracture patterns
    EXPECT_TRUE(destruction.GetPattern("breakable_platform") != nullptr);
    EXPECT_TRUE(destruction.GetPattern("item_crate") != nullptr);
    EXPECT_TRUE(destruction.GetPattern("crumbly_wall") != nullptr);

    // Verify EventBus bridge translates CollisionEvent -> ItemPickedUpEvent
    int pickupEvents = 0;
    uint32_t lastEntity = 0;
    uint32_t lastItem = 0;
    auto sub = eventBus.Subscribe<Spark::ItemPickedUpEvent>(
        [&](const Spark::ItemPickedUpEvent& e)
        {
            ++pickupEvents;
            lastEntity = e.entityId;
            lastItem = e.itemDefId;
        });
    eventBus.Publish(Spark::CollisionEvent{42u, 99u, 3.0f});
    EXPECT_EQ(pickupEvents, 1);
    EXPECT_EQ(lastEntity, 42u);
    EXPECT_EQ(lastItem, 99u);

    // Verify ReplayService recording lifecycle
    engineSystems.StartReplayRecording();
    EXPECT_TRUE(replay.IsRecording());
    fs::create_directories(tempDir.root / "Replays");
    engineSystems.StopReplayRecording();
    EXPECT_FALSE(replay.IsRecording());

    // Shutdown unsubscribes EventBus handlers cleanly
    engineSystems.Shutdown();
    eventBus.Publish(Spark::CollisionEvent{7u, 8u, 1.0f});
    EXPECT_EQ(pickupEvents, 1);

    player.Shutdown();
    collectibles.Shutdown();
    checkpoints.Shutdown();
    level.Shutdown();
    destruction.Shutdown();
    music.Shutdown();
    saveSystem.SetSaveDirectory(previousSaveDir);
}

TEST(Wave5PublicSdkPlatformer_EngineSystemsSaveAndLoadRoundTripViaISaveService)
{
    ScopedTempWorkingDir tempDir("save_roundtrip");

    LivePlatformerHost host;
    auto& saveSystem = Spark::SaveSystem::GetInstance();
    const std::string previousSaveDir = saveSystem.GetSaveDirectory();
    saveSystem.SetFileCache(nullptr);
    host.context.SetSaveSystem(&saveSystem);
    int savedCoins = 0;

    // Source session: earn progress and save via PlatformerEngineSystems (pure ISaveService)
    {
        PlatformerLevelSystem level;
        PlatformerCheckpointSystem checkpoints;
        PlatformerCollectibleSystem collectibles;
        PlatformerHazardSystem hazards;
        PlatformerPlayerController player;
        ASSERT_TRUE(level.Initialize(&host.context));
        ASSERT_TRUE(checkpoints.Initialize(&host.context));
        ASSERT_TRUE(player.Initialize(&host.context, &checkpoints, &level));
        ASSERT_TRUE(collectibles.Initialize(&host.context));
        ASSERT_TRUE(hazards.Initialize(&host.context));

        PlatformerLevelFlow flow(level, player, collectibles, hazards, checkpoints);
        ASSERT_TRUE(flow.StartLevel(0));

        // Collect two coins + a star + DoubleJump ability orb, activate checkpoint, complete level 0
        ASSERT_EQ(collectibles.CheckCollection(5.0f, 1.0f, 0.0f, false).size(), size_t{1});
        ASSERT_EQ(collectibles.CheckCollection(7.0f, 1.0f, 0.0f, false).size(), size_t{1});
        ASSERT_EQ(collectibles.CheckCollection(30.0f, 8.0f, 0.0f, false).size(), size_t{1});
        for (const auto& pickup : collectibles.CheckCollection(20.0f, 1.0f, 0.0f, false))
        {
            if (pickup.type == CollectibleType::AbilityOrb)
            {
                player.UnlockAbility(pickup.abilityType);
            }
        }
        savedCoins = collectibles.GetCoinsCollected();
        ASSERT_TRUE(savedCoins >= 2);
        checkpoints.CheckActivation(25.0f, 5.0f, 0.0f);
        level.CompleteLevel(50.0f, 0);

        PlatformerEngineSystems engineSystems;
        const PlatformerProgressSystems progress{&level, &collectibles, &checkpoints, &player, &flow};
        ASSERT_TRUE(engineSystems.Initialize(&host.context, progress));
        const auto beforeSave = host.world.GetEntityCount();
        ASSERT_TRUE(engineSystems.SaveProgress("w5_sdk15_slot"));
        EXPECT_EQ(host.world.GetEntityCount(), beforeSave);
        EXPECT_EQ(CountNamedEntities(host.world, "Platformer_Courier"), size_t{1});
        EXPECT_EQ(CountNamedEntities(host.world, "Platformer_Star"), size_t{2});

        engineSystems.Shutdown();
        hazards.Shutdown();
        collectibles.Shutdown();
        player.Shutdown();
        checkpoints.Shutdown();
        level.Shutdown();
    }

    // Restored session: fresh systems load via ISaveService and match saved progress + staged coins
    {
        PlatformerLevelSystem level;
        PlatformerCheckpointSystem checkpoints;
        PlatformerCollectibleSystem collectibles;
        PlatformerHazardSystem hazards;
        PlatformerPlayerController player;
        ASSERT_TRUE(level.Initialize(&host.context));
        ASSERT_TRUE(checkpoints.Initialize(&host.context));
        ASSERT_TRUE(player.Initialize(&host.context, &checkpoints, &level));
        ASSERT_TRUE(collectibles.Initialize(&host.context));
        ASSERT_TRUE(hazards.Initialize(&host.context));

        PlatformerLevelFlow flow(level, player, collectibles, hazards, checkpoints);
        ASSERT_TRUE(flow.StartLevel(0));
        EXPECT_FALSE(level.LoadLevel(1)); // Locked before loading save

        PlatformerEngineSystems engineSystems;
        const PlatformerProgressSystems progress{&level, &collectibles, &checkpoints, &player, &flow};
        ASSERT_TRUE(engineSystems.Initialize(&host.context, progress));
        ASSERT_TRUE(engineSystems.LoadProgress("w5_sdk15_slot"));

        EXPECT_EQ(collectibles.GetCoinsCollected(), savedCoins);
        EXPECT_EQ(collectibles.GetStarsCollected(), 1);
        EXPECT_TRUE(player.GetAbilities().doubleJump);
        EXPECT_EQ(checkpoints.GetActivatedCount(), size_t{1});
        // 8 demo coins minus collected coins = remaining staged coin meshes in World
        EXPECT_EQ(CountNamedEntities(host.world, "Platformer_Coin"), static_cast<size_t>(8 - savedCoins));
        // Repeated loads must leave one live, movable generation of props, plus the host sentinel.
        ASSERT_TRUE(engineSystems.LoadProgress("w5_sdk15_slot"));
        flow.StepFrame(1.0f / 60.0f);
        EXPECT_EQ(CountNamedEntities(host.world, "Host_Sentinel"), size_t{1});
        EXPECT_EQ(CountNamedEntities(host.world, "Platformer_Courier"), size_t{1});
        EXPECT_EQ(CountNamedEntities(host.world, "Platformer_MainCamera"), size_t{1});
        EXPECT_EQ(CountNamedEntities(host.world, "Platformer_Coin"), static_cast<size_t>(8 - savedCoins));
        EXPECT_EQ(CountNamedEntities(host.world, "Platformer_Star"), size_t{2});
        EXPECT_EQ(CountNamedEntities(host.world, "Platformer_SpikeTile"), size_t{80});
        ASSERT_EQ(collectibles.CheckCollection(48, 5, 0, false).size(), size_t{1});
        EXPECT_EQ(CountNamedEntities(host.world, "Platformer_Key"), size_t{0});
        EXPECT_TRUE(level.LoadLevel(1)); // Unlocked by restored stars

        engineSystems.Shutdown();
        hazards.Shutdown();
        collectibles.Shutdown();
        player.Shutdown();
        checkpoints.Shutdown();
        level.Shutdown();
    }

    saveSystem.SetSaveDirectory(previousSaveDir);
}

TEST(Wave5PublicSdkPlatformer_BuiltinStateRuleRegistrationViaSceneService)
{
    LivePlatformerHost host;
    Spark::ITemplateSceneService* sceneService = host.context.GetTemplateSceneService();
    ASSERT_TRUE(sceneService != nullptr);

    const bool registered = sceneService->AddBuiltinStateRule(
        "Platformer.DeadEntityPhysics", "Platformer", static_cast<uint8_t>(Spark::StateViolationSeverity::Error),
        Spark::BuiltinStateRuleKind::DeadEntityHasDynamicRigidBody);
    EXPECT_TRUE(registered);

    Spark::IStateValidation* stateValidation = host.context.GetStateValidation();
    ASSERT_TRUE(stateValidation != nullptr);
    stateValidation->RemoveRulesByCategory("Platformer");
}

TEST(Wave5PublicSdkPlatformer_HeadlessNullSceneServiceSkipsPropStagingGracefully)
{
    PlatformerLevelSystem level;
    PlatformerCheckpointSystem checkpoints;
    PlatformerPlayerController player;
    PlatformerCollectibleSystem collectibles;
    PlatformerHazardSystem hazards;

    ASSERT_TRUE(level.Initialize(nullptr));
    ASSERT_TRUE(checkpoints.Initialize(nullptr));
    ASSERT_TRUE(player.Initialize(nullptr, &checkpoints, &level));
    ASSERT_TRUE(collectibles.Initialize(nullptr));
    ASSERT_TRUE(hazards.Initialize(nullptr));

    PlatformerLevelFlow flow(level, player, collectibles, hazards, checkpoints);
    ASSERT_TRUE(flow.StartLevel(0));

    flow.StepFixed(1.0f / 60.0f);
    flow.StepFrame(1.0f / 60.0f);
    collectibles.Render();
    hazards.Render();

    EXPECT_EQ(collectibles.CheckCollection(5.0f, 1.0f, 0.0f, false).size(), size_t{1});
    EXPECT_EQ(collectibles.GetCoinsCollected(), 1);
    EXPECT_GT(hazards.GetHazardCount(), size_t{0});

    hazards.Shutdown();
    collectibles.Shutdown();
    player.Shutdown();
    checkpoints.Shutdown();
    level.Shutdown();
}

TEST(Wave5PublicSdkPlatformer_LiveWorldSessionRejectsRecycledEntityIdAfterInPlaceRegistryReset)
{
    LivePlatformerHost host;
    auto* sceneService = host.context.GetTemplateSceneService();
    ASSERT_TRUE(sceneService != nullptr);

    const auto session = sceneService->OpenLiveWorldSession("PlatformerSaveReloadSafety");
    ASSERT_NE(session, Spark::InvalidTemplateSceneSession);

    const Spark::TemplateTransform initialTransform{4.0f, 2.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f};
    const auto ownedProp = sceneService->CreateMeshProp(session, "OldSessionProp",
                                                        "Assets/Models/Platformer/Kit/coin.obj", initialTransform);
    ASSERT_NE(ownedProp, Spark::InvalidTemplateEntity);
    EXPECT_EQ(sceneService->GetOwnedEntityCount(session), size_t{1});

    // Simulate an in-place SaveSystem world reload that wipes the EnTT registry and creates unrelated entities.
    host.world.GetRegistry().clear();
    EntityID unrelatedReplacement = entt::null;
    for (int attempt = 0; attempt < 16; ++attempt)
    {
        const EntityID candidate = host.world.CreateEntity("LoadedFromSave_" + std::to_string(attempt));
        host.world.AddComponent<Transform>(candidate, Transform{{99.0f, 88.0f, 77.0f}, {0.0f, 0.0f, 0.0f}, {1, 1, 1}});
        if (static_cast<Spark::TemplateEntityId>(candidate) == ownedProp)
        {
            unrelatedReplacement = candidate;
            break;
        }
    }

    // Even if EnTT recycled the exact same EntityID (or not), the stale session must report 0 owned entities
    // and refuse to read, mutate, or destroy any post-reload entity.
    EXPECT_EQ(sceneService->GetOwnedEntityCount(session), size_t{0});
    Spark::TemplateTransform readBack{};
    EXPECT_FALSE(sceneService->GetTransform(session, ownedProp, readBack));
    EXPECT_FALSE(sceneService->SetTransform(session, ownedProp, {0, 0, 0, 0, 0, 0, 1, 1, 1}));
    EXPECT_FALSE(sceneService->DestroyOwnedEntity(session, ownedProp));

    if (unrelatedReplacement != entt::null)
    {
        ASSERT_TRUE(host.world.GetRegistry().valid(unrelatedReplacement));
        const auto* t = host.world.GetComponent<Transform>(unrelatedReplacement);
        ASSERT_TRUE(t != nullptr);
        EXPECT_NEAR(t->position.x, 99.0f, 1.0e-4f);
    }

    sceneService->CloseSession(session);
    if (unrelatedReplacement != entt::null)
    {
        EXPECT_TRUE(host.world.GetRegistry().valid(unrelatedReplacement));
    }
}

TEST(Wave16Platformer_CourierAndLandingTrackTheLiveWorld)
{
    LivePlatformerHost host;
    PlatformerLevelSystem level;
    PlatformerCheckpointSystem checkpoints;
    PlatformerPlayerController player;
    PlatformerCollectibleSystem collectibles;
    PlatformerHazardSystem hazards;
    ASSERT_TRUE(level.Initialize(&host.context));
    ASSERT_TRUE(checkpoints.Initialize(&host.context));
    ASSERT_TRUE(player.Initialize(&host.context, &checkpoints, &level));
    ASSERT_TRUE(collectibles.Initialize(&host.context));
    ASSERT_TRUE(hazards.Initialize(&host.context));
    player.SetExternalInputDriven(true);
    constexpr float dt = 1.0f / 60.0f;
    {
        PlatformerLevelFlow flow(level, player, collectibles, hazards, checkpoints);
        ASSERT_TRUE(flow.StartLevel(0));
        EXPECT_EQ(CountMeshAssetProps(host.world, "Assets/Models/Platformer/Quay/rill.obj"), size_t{1});
        EXPECT_EQ(CountMeshAssetProps(host.world, "Assets/Models/Platformer/Quay/boot.obj"), size_t{2});
        const auto body = FindNamedEntity(host.world, "Platformer_Courier");
        const auto marker = FindNamedEntity(host.world, "Platformer_Landing");
        const auto nearBoot = FindNamedEntity(host.world, "Platformer_NearBoot");
        const auto farBoot = FindNamedEntity(host.world, "Platformer_FarBoot");
        ASSERT_TRUE(body != entt::null && marker != entt::null && nearBoot != entt::null && farBoot != entt::null);
        ASSERT_TRUE(host.world.GetComponent<MeshRenderer>(marker) != nullptr);
        EXPECT_TRUE(host.world.GetComponent<MeshRenderer>(marker)->visible);
        EXPECT_NEAR(host.world.GetComponent<Transform>(marker)->position.y, 0.021f, 1e-4f);
        EXPECT_NEAR(host.world.GetComponent<Transform>(body)->position.y, player.GetPlayerPosition().y + 0.018f, 1e-4f);

        player.SetMovementInput(-1.0f);
        flow.StepFixed(dt);
        flow.StepFrame(dt);
        EXPECT_NEAR(host.world.GetComponent<Transform>(body)->rotation.y, 180.0f, 1e-4f);
        EXPECT_NEAR(host.world.GetComponent<Transform>(body)->position.x, player.GetPlayerPosition().x, 1e-4f);
        const float left = host.world.GetComponent<Transform>(nearBoot)->rotation.z;
        EXPECT_GT(std::abs(left), 10.0f);
        EXPECT_NEAR(left, -host.world.GetComponent<Transform>(farBoot)->rotation.z, 1e-4f);

        // Collision permits a narrow foot overhang. The landing cue must remain entirely on the deck.
        player.SetMovementInput(0.0f);
        for (const float side : {-1.0f, 1.0f})
        {
            checkpoints.SetLevelSpawn(5.2f * side, 0.0f, 2.2f * side);
            player.Respawn();
            flow.StepFixed(dt);
            flow.StepFrame(dt);
            ASSERT_TRUE(player.IsGrounded());
            EXPECT_TRUE(host.world.GetComponent<MeshRenderer>(marker)->visible);
            const auto* contact = host.world.GetComponent<Transform>(marker);
            ASSERT_TRUE(contact != nullptr);
            EXPECT_NEAR(contact->position.x * side + 0.49f * contact->scale.x, 5.0f, 1e-4f);
            EXPECT_NEAR(contact->position.z * side + 0.49f * contact->scale.z, 2.0f, 1e-4f);
        }
        checkpoints.SetLevelSpawn(5.2f, 0.0f, 0.0f);
        player.Respawn();
        flow.StepFixed(dt);
        flow.StepFrame(dt);
        EXPECT_TRUE(player.IsGrounded());
        EXPECT_TRUE(host.world.GetComponent<MeshRenderer>(marker)->visible);
        checkpoints.SetLevelSpawn(5.41f, 0.0f, 0.0f);
        player.Respawn();
        flow.StepFixed(dt);
        flow.StepFrame(dt);
        EXPECT_FALSE(player.IsGrounded());
        EXPECT_FALSE(host.world.GetComponent<MeshRenderer>(marker)->visible);

        // Deliberately use the void between the first two colliders.
        checkpoints.SetLevelSpawn(8.0f, 3.0f, 0.0f);
        player.Respawn();
        flow.StepFrame(dt);
        EXPECT_FALSE(host.world.GetComponent<MeshRenderer>(marker)->visible);
        auto* scene = host.context.GetTemplateSceneService();
        ASSERT_TRUE(scene != nullptr);
        const auto session = scene->OpenLiveWorldSession("CameraOwner");
        ASSERT_NE(session, Spark::InvalidTemplateSceneSession);
        const auto camera =
            scene->CreateMainCamera(session, "HostCamera", {2, 3, -12, 0, 0, 0, 1, 1, 1}, 55, 0.1f, 200);
        ASSERT_NE(camera, Spark::InvalidTemplateEntity);
        checkpoints.SetLevelSpawn(12.0f, 3.0f, 0.0f);
        player.Respawn();
        flow.StepFrame(dt);
        EXPECT_EQ(CountNamedEntities(host.world, "Platformer_MainCamera"), size_t{0});
        EXPECT_TRUE(scene->HasCamera(session, camera));
        EXPECT_TRUE(host.world.GetComponent<MeshRenderer>(marker)->visible);
        EXPECT_NEAR(host.world.GetComponent<Transform>(marker)->position.y, 2.021f, 1e-4f);
        EXPECT_NEAR(host.world.GetComponent<Transform>(body)->position.x, 12.0f, 1e-4f);
        ASSERT_TRUE(scene->DestroyOwnedEntity(session, camera));
        scene->CloseSession(session);
        flow.StepFrame(dt);
        EXPECT_EQ(CountNamedEntities(host.world, "Platformer_MainCamera"), size_t{1});

        // In-place replacement preserves the World pointer but invalidates old session ownership.
        host.world.GetRegistry().clear();
        host.sentinel = host.world.CreateEntity("RestoredHost");
        flow.StepFrame(dt);
        EXPECT_EQ(CountNamedEntities(host.world, "Platformer_Courier"), size_t{1});
        EXPECT_EQ(CountNamedEntities(host.world, "Platformer_Coin"), size_t{8});
        EXPECT_EQ(CountNamedEntities(host.world, "Platformer_SpikeTile"), size_t{80});
        const auto restoredCount = host.world.GetEntityCount();
        flow.StepFrame(dt);
        EXPECT_EQ(host.world.GetEntityCount(), restoredCount);
    }
    hazards.Shutdown();
    collectibles.Shutdown();
    player.Shutdown();
    checkpoints.Shutdown();
    level.Shutdown();
    EXPECT_EQ(host.world.GetEntityCount(), size_t{1});
    EXPECT_TRUE(host.world.GetRegistry().valid(host.sentinel));
}

TEST(Wave16Platformer_DemotedCameraRecoversAndSameNameHostKeepsControl)
{
    LivePlatformerHost host;
    PlatformerLevelSystem level;
    PlatformerCheckpointSystem checkpoints;
    PlatformerPlayerController player;
    PlatformerCollectibleSystem collectibles;
    PlatformerHazardSystem hazards;
    ASSERT_TRUE(level.Initialize(&host.context));
    ASSERT_TRUE(checkpoints.Initialize(&host.context));
    ASSERT_TRUE(player.Initialize(&host.context, &checkpoints, &level));
    ASSERT_TRUE(collectibles.Initialize(nullptr));
    ASSERT_TRUE(hazards.Initialize(nullptr));
    player.SetExternalInputDriven(true);
    constexpr float dt = 1.0f / 60.0f;
    EntityID observer = entt::null;
    {
        PlatformerLevelFlow flow(level, player, collectibles, hazards, checkpoints);
        ASSERT_TRUE(flow.StartLevel(0));
        const auto original = FindNamedEntity(host.world, "Platformer_MainCamera");
        ASSERT_TRUE(original != entt::null);
        auto* camera = host.world.GetComponent<Camera>(original);
        ASSERT_TRUE(camera != nullptr && camera->isMainCamera);
        camera->isMainCamera = false;

        flow.StepFrame(dt);
        EXPECT_EQ(CountNamedEntities(host.world, "Platformer_MainCamera"), size_t{1});
        const auto restored = FindNamedEntity(host.world, "Platformer_MainCamera");
        ASSERT_TRUE(restored != entt::null);
        const auto* main = host.world.GetComponent<Camera>(restored);
        ASSERT_TRUE(main != nullptr && main->isMainCamera);
        checkpoints.SetLevelSpawn(3.0f, 1.0f, 0.0f);
        player.Respawn();
        flow.StepFrame(dt);
        ASSERT_TRUE(host.world.GetRegistry().valid(restored));
        const auto* view = host.world.GetComponent<Transform>(restored);
        ASSERT_TRUE(view != nullptr);
        EXPECT_NEAR(view->position.x, player.GetPlayerPosition().x + 3.9f, 0.001f);

        // An externally restored camera may share the label but carries no session ownership.
        observer = host.world.CreateEntity("Platformer_MainCamera");
        host.world.AddComponent<Transform>(observer, Transform{{91, 22, -31}, {}, {1, 1, 1}});
        host.world.AddComponent<Camera>(observer, Camera{73.0f, 0.1f, 500.0f, true});
        flow.StepFrame(dt);
        EXPECT_EQ(CountNamedEntities(host.world, "Platformer_MainCamera"), size_t{1});
        ASSERT_TRUE(host.world.GetRegistry().valid(observer));
        EXPECT_FALSE(host.world.GetRegistry().valid(restored));
        const auto* hostView = host.world.GetComponent<Transform>(observer);
        ASSERT_TRUE(hostView != nullptr);
        EXPECT_EQ(hostView->position.x, 91.0f);
        const auto* hostCamera = host.world.GetComponent<Camera>(observer);
        ASSERT_TRUE(hostCamera != nullptr && hostCamera->isMainCamera);
        EXPECT_EQ(hostCamera->fov, 73.0f);
    }
    hazards.Shutdown();
    collectibles.Shutdown();
    player.Shutdown();
    checkpoints.Shutdown();
    level.Shutdown();
    EXPECT_EQ(host.world.GetEntityCount(), size_t{2});
    EXPECT_TRUE(host.world.GetRegistry().valid(observer));
    EXPECT_TRUE(host.world.GetRegistry().valid(host.sentinel));
}

TEST(Wave16Platformer_DeckVisibilityTracksTheDisappearingCollider)
{
    LivePlatformerHost host;
    PlatformerLevelSystem level;
    PlatformerCheckpointSystem checkpoints;
    PlatformerPlayerController player;
    PlatformerCollectibleSystem collectibles;
    PlatformerHazardSystem hazards;
    ASSERT_TRUE(level.Initialize(&host.context));
    ASSERT_TRUE(checkpoints.Initialize(&host.context));
    ASSERT_TRUE(player.Initialize(nullptr, &checkpoints, &level));
    ASSERT_TRUE(collectibles.Initialize(nullptr));
    ASSERT_TRUE(hazards.Initialize(nullptr));
    PlatformerLevelFlow flow(level, player, collectibles, hazards, checkpoints);
    ASSERT_TRUE(flow.StartLevel(0));
    level.CompleteLevel(10.0f, 0);
    ASSERT_TRUE(flow.StartLevel(1));
    EntityID deck = entt::null;
    for (const auto entity : host.world.GetEntitiesWith<NameComponent, Transform>())
    {
        if (host.world.GetComponent<NameComponent>(entity)->name == "Platformer_Deck" &&
            std::abs(host.world.GetComponent<Transform>(entity)->position.x - 35.0f) < 1e-4f)
        {
            deck = entity;
        }
    }
    ASSERT_TRUE(deck != entt::null);
    ASSERT_TRUE(host.world.GetComponent<MeshRenderer>(deck) != nullptr);
    EXPECT_TRUE(host.world.GetComponent<MeshRenderer>(deck)->visible);
    for (int i = 0; i < 9; ++i)
    {
        flow.StepFixed(0.25f);
    }
    EXPECT_FALSE(level.GetActiveColliders().at(3).solid);
    EXPECT_FALSE(host.world.GetComponent<MeshRenderer>(deck)->visible);
    for (int i = 0; i < 6; ++i)
    {
        flow.StepFixed(0.25f);
    }
    EXPECT_TRUE(level.GetActiveColliders().at(3).solid);
    EXPECT_TRUE(host.world.GetComponent<MeshRenderer>(deck)->visible);
}

TEST(Wave16Platformer_PickupVisualsRemainBoundToProgress)
{
    LivePlatformerHost host;
    PlatformerCollectibleSystem pickups;
    ASSERT_TRUE(pickups.Initialize(&host.context));
    const auto before = pickups.CaptureProgress();
    EXPECT_EQ(CountNamedEntities(host.world, "Platformer_Opal"), size_t{2});
    EXPECT_EQ(CountNamedEntities(host.world, "Platformer_Star"), size_t{3});
    EXPECT_EQ(CountNamedEntities(host.world, "Platformer_Flight"), size_t{3});
    EXPECT_EQ(CountNamedEntities(host.world, "Platformer_Key"), size_t{1});
    EXPECT_EQ(CountNamedEntities(host.world, "Platformer_Heart"), size_t{1});
    ASSERT_EQ(pickups.CheckCollection(48, 5, 0, false).size(), size_t{1});
    ASSERT_EQ(pickups.CheckCollection(40, 1, 0, false).size(), size_t{1});
    ASSERT_EQ(pickups.CheckCollection(55, 14, 0, false).size(), size_t{1});
    ASSERT_EQ(pickups.CheckCollection(30, 8, 0, false).size(), size_t{1});
    EXPECT_EQ(CountNamedEntities(host.world, "Platformer_Key"), size_t{0});
    EXPECT_EQ(CountNamedEntities(host.world, "Platformer_Flight"), size_t{2});
    EXPECT_EQ(CountNamedEntities(host.world, "Platformer_Opal"), size_t{1});
    EXPECT_EQ(CountNamedEntities(host.world, "Platformer_Star"), size_t{2});
    const auto after = pickups.CaptureProgress();
    ASSERT_TRUE(pickups.RestoreProgress(before));
    ASSERT_TRUE(pickups.RestoreProgress(before));
    EXPECT_EQ(CountNamedEntities(host.world, "Platformer_Key"), size_t{1});
    EXPECT_EQ(CountNamedEntities(host.world, "Platformer_Flight"), size_t{3});
    ASSERT_TRUE(pickups.RestoreProgress(after));
    EXPECT_EQ(CountNamedEntities(host.world, "Platformer_Key"), size_t{0});
    EXPECT_EQ(CountNamedEntities(host.world, "Platformer_Flight"), size_t{2});
    pickups.Shutdown();
    EXPECT_EQ(host.world.GetEntityCount(), size_t{1});
}

TEST(Wave16Platformer_MovingHazardsMatchDamageAndExpire)
{
    LivePlatformerHost host;
    PlatformerHazardSystem hazards;
    ASSERT_TRUE(hazards.Initialize(&host.context));
    const auto blade = FindNamedEntity(host.world, "Platformer_Blade");
    const auto press = FindNamedEntity(host.world, "Platformer_Press");
    const auto beam = FindNamedEntity(host.world, "Platformer_Beam");
    ASSERT_TRUE(blade != entt::null && press != entt::null && beam != entt::null);
    EXPECT_EQ(CountNamedEntities(host.world, "Platformer_Launcher"), size_t{1});
    EXPECT_EQ(CountNamedEntities(host.world, "Platformer_Updraft"), size_t{1});
    EXPECT_EQ(CountNamedEntities(host.world, "Platformer_Lava"), size_t{1});
    float dx = 0, dy = 0;
    EXPECT_TRUE(host.world.GetComponent<MeshRenderer>(beam)->visible);
    EXPECT_GT(hazards.CheckHazardCollision(60, 8, 0, dx, dy), 0);
    hazards.Update(0.25f);
    const auto* saw = host.world.GetComponent<Transform>(blade);
    ASSERT_TRUE(saw != nullptr);
    EXPECT_NEAR(saw->position.x, 56.0f, 1e-4f);
    EXPECT_NEAR(saw->scale.x, 1.5f, 1e-4f);
    EXPECT_GT(std::abs(saw->rotation.z), 0.1f);
    EXPECT_GT(hazards.CheckHazardCollision(saw->position.x, saw->position.y, 0, dx, dy), 0);
    EXPECT_NEAR(host.world.GetComponent<Transform>(press)->position.y, 13.0f, 1e-4f);
    for (int i = 0; i < 9; ++i)
    {
        hazards.Update(0.25f);
    }
    EXPECT_FALSE(host.world.GetComponent<MeshRenderer>(beam)->visible);
    EXPECT_EQ(hazards.CheckHazardCollision(60, 8, 0, dx, dy), 0);
    EXPECT_EQ(CountNamedEntities(host.world, "Platformer_Shot"), size_t{1});
    const auto shot = FindNamedEntity(host.world, "Platformer_Shot");
    ASSERT_TRUE(shot != entt::null);
    const auto* projectile = host.world.GetComponent<Transform>(shot);
    ASSERT_TRUE(projectile != nullptr);
    EXPECT_NEAR(projectile->position.x, 47.0f, 1e-4f);
    EXPECT_NEAR(projectile->scale.x, 0.3f, 1e-4f);
    EXPECT_GT(hazards.CheckHazardCollision(47, 5, 0, dx, dy), 0);
    for (int i = 0; i < 19; ++i)
    {
        hazards.Update(0.25f);
    }
    // At 7.25 seconds the first shot has expired. The second is the only active shot.
    ASSERT_EQ(CountNamedEntities(host.world, "Platformer_Shot"), size_t{1});
    EXPECT_NEAR(host.world.GetComponent<Transform>(FindNamedEntity(host.world, "Platformer_Shot"))->position.x, 65.0f,
                1e-4f);
    EXPECT_TRUE(host.world.GetComponent<MeshRenderer>(beam)->visible);
    hazards.Shutdown();
    EXPECT_EQ(host.world.GetEntityCount(), size_t{1});
    EXPECT_TRUE(host.world.GetRegistry().valid(host.sentinel));
}

TEST(Wave16Platformer_HeadlessTransitionReleasesViewsAndPreservesSimulation)
{
    struct ToggleContext final : EngineContext
    {
        bool headless = false;
        bool IsHeadless() const override { return headless; }
    };
    World world;
    ToggleContext context;
    context.SetWorld(&world);
    const auto sentinel = world.CreateEntity("HeadlessHost");
    PlatformerLevelSystem level;
    PlatformerCheckpointSystem checkpoints;
    PlatformerPlayerController player;
    PlatformerCollectibleSystem collectibles;
    PlatformerHazardSystem hazards;
    ASSERT_TRUE(level.Initialize(&context));
    ASSERT_TRUE(checkpoints.Initialize(&context));
    ASSERT_TRUE(player.Initialize(&context, &checkpoints, &level));
    ASSERT_TRUE(collectibles.Initialize(&context));
    ASSERT_TRUE(hazards.Initialize(&context));
    constexpr float dt = 1.0f / 60.0f;
    {
        PlatformerLevelFlow flow(level, player, collectibles, hazards, checkpoints);
        ASSERT_TRUE(flow.StartLevel(0));
        ASSERT_EQ(collectibles.CheckCollection(48, 5, 0, false).size(), size_t{1});
        const auto visibleCount = world.GetEntityCount();
        ASSERT_TRUE(visibleCount > 1);
        const auto stageCount = flow.GetLiveKitPropCount();
        ASSERT_TRUE(stageCount > 0);
        for (bool fixedFirst : {false, true})
        {
            const float time = level.GetLevelTimer();
            context.headless = true;
            if (fixedFirst)
            {
                flow.StepFixed(dt);
            }
            else
            {
                flow.StepFrame(dt);
            }
            EXPECT_EQ(world.GetEntityCount(), size_t{1});
            EXPECT_EQ(flow.GetLiveKitPropCount(), size_t{0});
            EXPECT_TRUE(world.GetRegistry().valid(sentinel));
            flow.StepFrame(dt);
            EXPECT_GT(level.GetLevelTimer(), time);
            EXPECT_EQ(world.GetEntityCount(), size_t{1});
            context.headless = false;
            flow.StepFrame(dt);
            EXPECT_EQ(world.GetEntityCount(), visibleCount);
            EXPECT_EQ(flow.GetLiveKitPropCount(), stageCount);
            EXPECT_EQ(CountNamedEntities(world, "Platformer_MainCamera"), size_t{1});
            EXPECT_EQ(CountNamedEntities(world, "Platformer_Courier"), size_t{1});
            EXPECT_EQ(CountNamedEntities(world, "Platformer_SpikeTile"), size_t{80});
            EXPECT_EQ(CountNamedEntities(world, "Platformer_Key"), size_t{0});
        }
    }
    hazards.Shutdown();
    collectibles.Shutdown();
    player.Shutdown();
    checkpoints.Shutdown();
    level.Shutdown();
    EXPECT_EQ(world.GetEntityCount(), size_t{1});
    EXPECT_TRUE(world.GetRegistry().valid(sentinel));
    context.SetWorld(nullptr);
}

TEST(Wave16Platformer_RuntimeSpikeTilesMatchDamageAndActivation)
{
    LivePlatformerHost host;
    PlatformerHazardSystem hazards;
    ASSERT_TRUE(hazards.Initialize(&host.context));
    ASSERT_EQ(CountNamedEntities(host.world, "Platformer_SpikeTile"), size_t{80});
    HazardInstance trap{};
    trap.type = HazardType::Spikes;
    trap.posX = 150.0f;
    trap.posY = 7.0f;
    trap.posZ = -2.0f;
    trap.width = 2.0f;
    trap.height = 1.28f;
    trap.depth = 1.0f;
    trap.damage = 2;
    trap.active = true;
    const auto activeId = hazards.AddHazard(trap);
    EXPECT_EQ(CountNamedEntities(host.world, "Platformer_SpikeTile"), size_t{82});
    trap.posX = 180.0f;
    trap.active = false;
    const auto inactiveId = hazards.AddHazard(trap);
    EXPECT_NE(activeId, inactiveId);
    EXPECT_EQ(CountNamedEntities(host.world, "Platformer_SpikeTile"), size_t{84});
    float dx = 0.0f, dy = 0.0f;
    EXPECT_EQ(hazards.CheckHazardCollision(150, 7, -2, dx, dy), 2);
    EXPECT_EQ(hazards.CheckHazardCollision(180, 7, -2, dx, dy), 0);

    // Subsequent syncs must neither create duplicate tiles nor reactivate hidden ones.
    for (int step = 0; step < 3; ++step)
    {
        hazards.Update(1.0f / 60.0f);
    }
    EXPECT_EQ(CountNamedEntities(host.world, "Platformer_SpikeTile"), size_t{84});
    int visible = 0;
    int hidden = 0;
    for (const auto id : host.world.GetEntitiesWith<NameComponent, Transform, MeshRenderer>())
    {
        const auto* pose = host.world.GetComponent<Transform>(id);
        if (host.world.GetComponent<NameComponent>(id)->name != "Platformer_SpikeTile" || pose->position.x < 100)
        {
            continue;
        }
        const bool active = pose->position.x < 165;
        const float centerX = active ? 150.0f : 180.0f;
        EXPECT_NEAR(std::abs(pose->position.x - centerX), 0.5f, 1e-4f);
        EXPECT_NEAR(pose->position.y, 6.36f, 1e-4f);
        EXPECT_NEAR(pose->position.z, -2.0f, 1e-4f);
        EXPECT_NEAR(pose->scale.y, 2.0f, 1e-4f);
        const bool drawn = host.world.GetComponent<MeshRenderer>(id)->visible;
        EXPECT_EQ(drawn, active);
        if (drawn)
        {
            ++visible;
        }
        else
        {
            ++hidden;
        }
    }
    EXPECT_EQ(visible, 2);
    EXPECT_EQ(hidden, 2);
    hazards.Shutdown();
    EXPECT_EQ(host.world.GetEntityCount(), size_t{1});
    EXPECT_TRUE(host.world.GetRegistry().valid(host.sentinel));
}

#endif // SPARK_TEST_HAS_IMGUI
