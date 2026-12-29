/**
 * @file TestWave6PublicSdkOpenWorld.cpp
 * @brief OpenWorld SDK boundary and production system integration with the host World.
 */
#include "TestFramework.h"
#include <Spark/Version.h>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string_view>

#ifdef SPARK_TEST_HAS_IMGUI
#include "../GameModules/SparkGameOpenWorld/Source/Core/OWEngineSystems.h"
#include "../GameModules/SparkGameOpenWorld/Source/Player/OWPlayerController.h"
#include "../GameModules/SparkGameOpenWorld/Source/World/OWWorldSetup.h"
#include "Core/EngineContext.h"
#include "Engine/ECS/Components.h"
#include "Engine/AI/AISystem.h"
#include "Engine/SaveSystem/SaveSystem.h"
#include "Engine/Streaming/SeamlessAreaManager.h"
#include <Spark/EventSystem.h>
#include <Spark/IWeatherService.h>
#include <Spark/NativeDiagnostics.h>
#endif

namespace
{
    namespace fs = std::filesystem;
    const fs::path module = fs::path(SPARK_TEST_SOURCE_DIR) / "GameModules/SparkGameOpenWorld";

#ifdef SPARK_TEST_HAS_IMGUI
    class FrontierContext final : public EngineContext
    {
      public:
        bool headless = false;
        Spark::IWeatherService* weather = nullptr;
        bool IsHeadless() const override { return headless; }
        Spark::IWeatherService* GetWeatherService() override
        {
            return weather ? weather : EngineContext::GetWeatherService();
        }
    };

    struct Frontier
    {
        World world;
        Spark::EventBus bus;
        FrontierContext context;
        OpenWorld::OWPlayerSystem player;
        OpenWorld::OWExplorationSystem exploration;
        OpenWorld::OWGatheringSystem gathering;
        OpenWorld::OWSettlementSystem settlements;
        OpenWorld::OWWildlifeSystem wildlife;
        OpenWorld::OWDynamicEventSystem events;
        OpenWorld::OWEngineSystems engine;

        bool Start(bool live = true)
        {
            if (live)
                context.SetWorld(&world);
            context.SetEventBus(&bus);
            engine.BindGameState(player, exploration, gathering, settlements, wildlife, events);
            return player.Initialize(&context) && exploration.Initialize(&context) && gathering.Initialize(&context) &&
                   settlements.Initialize(&context) && wildlife.Initialize(&context) && events.Initialize(&context) &&
                   engine.Initialize(&context);
        }

        EntityID Find(std::string_view name)
        {
            for (const auto entity : world.GetEntitiesWith<NameComponent>())
                if (world.GetComponent<NameComponent>(entity)->name == name)
                    return entity;
            return entt::null;
        }

        Transform* Pose(std::string_view name)
        {
            const auto entity = Find(name);
            return entity == entt::null ? nullptr : world.GetComponent<Transform>(entity);
        }
    };

    struct Regions
    {
        Spark::Streaming::SeamlessAreaManager& streaming = Spark::Streaming::SeamlessAreaManager::GetInstance();
        EngineContext context;
        OpenWorld::OWWorldSetup setup;

        Regions() { context.SetAreaStreaming(&streaming); }
        ~Regions() { setup.Shutdown(); }
    };

    struct SaveDirectory
    {
        Spark::SaveSystem& saves = Spark::SaveSystem::GetInstance();
        std::string previous = saves.GetSaveDirectory();
        fs::path path = fs::temp_directory_path() /
                        ("spark-w6-ow-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        bool created = fs::create_directory(path);

        ~SaveDirectory()
        {
            saves.SetSaveDirectory(previous);
            std::error_code ec;
            if (created)
                fs::remove_all(path, ec);
        }
    };
#endif
} // namespace

TEST(Wave6PublicSdkOpenWorld_PublicAndLocalIncludesOnly)
{
    static_assert(SPARK_SDK_VERSION >= 16);
    const auto source = module / "Source";
    const auto sdk = fs::path(SPARK_TEST_SOURCE_DIR) / "SparkSDK/Include";
    size_t publicHeaders = 0;
    for (const auto& entry : fs::recursive_directory_iterator(source))
    {
        const auto& path = entry.path();
        if (!entry.is_regular_file())
            continue;
        std::ifstream input(path);
        ASSERT_TRUE(input.good());
        for (std::string line; std::getline(input, line);)
        {
            const auto first = line.find_first_not_of(" \t");
            if (first == std::string::npos || line.compare(first, 8, "#include") != 0)
                continue;
            const auto start = line.find_first_of("\"<", first + 8);
            ASSERT_NE(start, std::string::npos);
            const auto end = line.find_first_of("\">", start + 1);
            ASSERT_NE(end, std::string::npos);
            const std::string name = line.substr(start + 1, end - start - 1);
            if (line[start] == '<' && name.find_first_of("/\\") == std::string::npos)
                continue;
            const fs::path header(name);
            ASSERT_FALSE(header.has_root_path() || std::ranges::find(header, "..") != header.end());
            if (fs::is_regular_file(sdk / header))
                ++publicHeaders;
            else
                EXPECT_TRUE(fs::is_regular_file(path.parent_path() / header) || fs::is_regular_file(source / header));
        }
    }
    EXPECT_GT(publicHeaders, size_t{0});
}

TEST(Wave6PublicSdkOpenWorld_GameModulesPackageAndPrivatePathGuard)
{
    std::ifstream input(module / "CMakeLists.txt");
    ASSERT_TRUE(input.good());
    std::ostringstream contents;
    contents << input.rdbuf();
    const std::string cmake = contents.str();
    EXPECT_TRUE(cmake.contains("find_package(SparkEngine CONFIG REQUIRED COMPONENTS GameModules)"));
    EXPECT_TRUE(cmake.contains("spark_add_game_module(SparkGameOpenWorld "));
    EXPECT_TRUE(cmake.contains("${CMAKE_SOURCE_DIR}/SparkSDK/Include"));
    EXPECT_TRUE(cmake.contains("get_target_property(_ow_includes SparkGameOpenWorld INCLUDE_DIRECTORIES)"));
    EXPECT_TRUE(cmake.contains("SparkEngine/Source|include/SparkEngine|ThirdParty"));
    EXPECT_TRUE(cmake.contains("message(FATAL_ERROR"));
    EXPECT_FALSE(cmake.contains("SparkEngineLib"));
    EXPECT_FALSE(cmake.contains("${CMAKE_SOURCE_DIR}/SparkEngine/Source"));
    EXPECT_FALSE(cmake.contains("${CMAKE_SOURCE_DIR}/ThirdParty"));
}

#ifdef SPARK_TEST_HAS_IMGUI
TEST(Wave6PublicSdkOpenWorld_EightRegionsRegisterExactAssetBundles)
{
    Regions game;
    ASSERT_TRUE(game.setup.Initialize(&game.context));
    ASSERT_EQ(game.setup.GetRegionCount(), size_t{8});
    const auto& loader = game.streaming.GetAssetLoader();
    for (uint32_t id = 1; id <= 8; ++id)
    {
        const auto* region = game.setup.GetRegion(id);
        const auto* manifest = loader.GetManifest(id);
        ASSERT_TRUE(region && manifest);
        EXPECT_EQ(manifest->name, region->name);
        const std::vector<std::string> meshes{region->groundMeshPath,
                                              "Assets/Models/ModuleKits/OpenWorld/ancient_waystone_marker.obj",
                                              "Assets/Models/ModuleKits/OpenWorld/ranger_wayfinding_cairn.obj",
                                              "Assets/Models/ModuleKits/OpenWorld/traveler_camp_firepit.obj",
                                              "Assets/Models/OpenWorld/Kit/watchtower.obj",
                                              "Assets/Models/OpenWorld/Kit/bridge_segment.obj",
                                              "Assets/Models/OpenWorld/Kit/ruined_arch.obj"};
        const std::vector<std::string> textures{region->terrainAlbedoPath, "Assets/Textures/Default/normal_flat.png"};
        EXPECT_TRUE(manifest->meshPaths == meshes);
        EXPECT_TRUE(manifest->texturePaths == textures);
        EXPECT_TRUE(manifest->audioPaths == std::vector<std::string>{"Assets/Audio/ambient_wind.wav"});
    }
}

TEST(Wave6PublicSdkOpenWorld_ShutdownUnregistersEveryRegion)
{
    Regions game;
    ASSERT_TRUE(game.setup.Initialize(&game.context));
    const auto& loader = game.streaming.GetAssetLoader();
    for (uint32_t id = 1; id <= 8; ++id)
        ASSERT_TRUE(loader.HasManifest(id));
    game.setup.Shutdown();
    game.setup.Shutdown();
    EXPECT_EQ(game.setup.GetRegionCount(), size_t{0});
    for (uint32_t id = 1; id <= 8; ++id)
        EXPECT_FALSE(loader.HasManifest(id));
}

TEST(Wave6PublicSdkOpenWorld_OverlappingReloadKeepsAllEightRegions)
{
    Regions outgoing;
    OpenWorld::OWWorldSetup replacement;
    ASSERT_TRUE(outgoing.setup.Initialize(&outgoing.context));
    ASSERT_TRUE(replacement.Initialize(&outgoing.context));
    outgoing.setup.Shutdown();
    const auto& loader = outgoing.streaming.GetAssetLoader();
    for (uint32_t id = 1; id <= 8; ++id)
    {
        EXPECT_TRUE(loader.HasManifest(id));
        EXPECT_TRUE(outgoing.streaming.Console_GetStatus().contains("[" + std::to_string(id) + "] "));
    }
    replacement.Shutdown();
    for (uint32_t id = 1; id <= 8; ++id)
        EXPECT_FALSE(loader.HasManifest(id));
}

TEST(Wave6PublicSdkOpenWorld_CandidateRollbackKeepsOutgoingRegions)
{
    Regions outgoing;
    ASSERT_TRUE(outgoing.setup.Initialize(&outgoing.context));
    {
        OpenWorld::OWWorldSetup candidate;
        ASSERT_TRUE(candidate.Initialize(&outgoing.context));
        candidate.Shutdown();
    }
    // A candidate can change both the definition and its resource bundle before it fails.
    const float minimum[]{0, 0, 0}, maximum[]{1, 1, 1};
    const char* meshes[]{"CandidateOnly.obj"};
    ASSERT_TRUE(Spark::NativeDiagnostics::StreamingRegisterArea(&outgoing.context, 1, "Candidate", minimum, maximum, 1,
                                                                meshes, 1, nullptr, 0, nullptr, 0));
    EXPECT_TRUE(outgoing.streaming.Console_GetStatus().contains("[1] Candidate"));
    Spark::NativeDiagnostics::StreamingUnregisterArea(&outgoing.context, 1);
    const auto* region = outgoing.setup.GetRegion(1);
    const auto* restored = outgoing.streaming.GetAssetLoader().GetManifest(1);
    ASSERT_TRUE(region && restored && !restored->meshPaths.empty());
    EXPECT_TRUE(outgoing.streaming.Console_GetStatus().contains("[1] " + region->name));
    EXPECT_EQ(restored->name, region->name);
    EXPECT_EQ(restored->meshPaths.front(), region->groundMeshPath);
    for (uint32_t id = 1; id <= 8; ++id)
    {
        EXPECT_TRUE(outgoing.streaming.GetAssetLoader().HasManifest(id));
        EXPECT_TRUE(outgoing.streaming.Console_GetStatus().contains("[" + std::to_string(id) + "] "));
    }
}

TEST(Wave6PublicSdkOpenWorld_OverlappingBehaviorTreesRetireWithFinalOwner)
{
    Spark::AI::AISystem ai;
    EngineContext context;
    context.SetAI(&ai);
    OpenWorld::OWEngineSystems outgoing;
    OpenWorld::OWEngineSystems replacement;
    ASSERT_TRUE(outgoing.Initialize(&context));
    EXPECT_EQ(ai.GetRegisteredBehaviorCount(), size_t{5});
    ASSERT_TRUE(replacement.Initialize(&context));
    EXPECT_EQ(ai.GetRegisteredBehaviorCount(), size_t{5});
    outgoing.Shutdown();
    EXPECT_EQ(ai.GetRegisteredBehaviorCount(), size_t{5});
    replacement.Shutdown();
    EXPECT_EQ(ai.GetRegisteredBehaviorCount(), size_t{0});
}

TEST(Wave6PublicSdkOpenWorld_HeadlessPreservesGameplayWithoutFrontierProps)
{
    Frontier game;
    game.context.headless = true;
    ASSERT_TRUE(game.Start());
    game.player.SetPosition(7, 0, 3);
    game.engine.Update(0.1f);
    EXPECT_EQ(game.world.GetEntityCount(), size_t{0});
    EXPECT_NEAR(game.player.GetWorldState().posX, 7, 0.001f);
}

TEST(Wave6PublicSdkOpenWorld_CloudyWeatherCommandUsesPublicPreset)
{
    struct Weather final : Spark::IWeatherService
    {
        Spark::WeatherPreset last = Spark::WeatherPreset::Clear;
        float seconds = 0;
        bool SetWeather(Spark::WeatherPreset preset, float, float transition) override
        {
            last = preset;
            seconds = transition;
            return true;
        }
    } weather;
    Frontier game;
    game.context.weather = &weather;
    ASSERT_TRUE(game.Start());
    EXPECT_TRUE(game.engine.SetWeather("cloudy").starts_with("Weather set to cloudy"));
    EXPECT_TRUE(weather.last == Spark::WeatherPreset::Cloudy);
    EXPECT_NEAR(weather.seconds, 5.0f, 0.001f);
    EXPECT_TRUE(game.engine.SetWeather({}).contains("ow_weather <clear|cloudy|rain|snow|fog|storm>"));
}

TEST(Wave6PublicSdkOpenWorld_NoWorldStillSupportsGameplay)
{
    Frontier game;
    ASSERT_TRUE(game.Start(false));
    game.player.SetPosition(7, 0, 3);
    game.engine.Update(0.1f);
    game.engine.Render();
    EXPECT_EQ(game.world.GetEntityCount(), size_t{0});
    EXPECT_NEAR(game.player.GetWorldState().posX, 7, 0.001f);
    EXPECT_EQ(game.engine.SaveGame("test"), std::string("Save system or world not available"));
}

TEST(Wave6PublicSdkOpenWorld_LateWorldAttachmentOpensOnce)
{
    Frontier game;
    ASSERT_TRUE(game.Start(false));
    game.engine.Update(0.1f);
    game.context.SetWorld(&game.world);
    game.engine.Update(0.1f);
    auto camera = game.Find("OpenWorld_MainCamera");
    ASSERT_TRUE(camera != entt::null);
    game.engine.Update(0.1f);
    EXPECT_TRUE(game.Find("OpenWorld_MainCamera") == camera);
    game.engine.Shutdown();
    EXPECT_EQ(game.world.GetEntityCount(), size_t{0});
}

TEST(Wave6PublicSdkOpenWorld_MainCameraFramesMeadow)
{
    Frontier game;
    ASSERT_TRUE(game.Start());
    const auto camera = game.Find("OpenWorld_MainCamera");
    ASSERT_TRUE(camera != entt::null);
    const auto* lens = game.world.GetComponent<Camera>(camera);
    const auto* pose = game.world.GetComponent<Transform>(camera);
    ASSERT_TRUE(lens && lens->isMainCamera && pose);
    EXPECT_NEAR(lens->fov, 60, 0.001f);
    EXPECT_NEAR(lens->nearPlane, 0.2f, 0.001f);
    EXPECT_NEAR(lens->farPlane, 1200, 0.001f);
    EXPECT_NEAR(pose->rotation.x, 24, 0.001f);
    EXPECT_NEAR(pose->position.y, 18, 0.001f);
    EXPECT_NEAR(pose->position.z, -34, 0.001f);
}

TEST(Wave6PublicSdkOpenWorld_FrontierUsesVisibleOnDiskMeshes)
{
    Frontier game;
    ASSERT_TRUE(game.Start());
    for (const char* name : {"OpenWorld_Watchtower", "OpenWorld_Bridge", "OpenWorld_RuinedArch", "OpenWorld_Waystone",
                             "OpenWorld_WestCairn", "OpenWorld_EastCairn", "OpenWorld_Firepit", "OpenWorld_Pine_0",
                             "OpenWorld_Boulder_0", "OpenWorld_Explorer", "OpenWorld_Deer_0_Body"})
    {
        const auto entity = game.Find(name);
        ASSERT_TRUE(entity != entt::null);
        const auto* mesh = game.world.GetComponent<MeshRenderer>(entity);
        ASSERT_TRUE(mesh && mesh->visible);
        EXPECT_TRUE(mesh->meshPath.ends_with(".obj"));
        EXPECT_TRUE(fs::is_regular_file(fs::path(SPARK_TEST_SOURCE_DIR) / mesh->meshPath));
    }
}

TEST(Wave6PublicSdkOpenWorld_MeadowAndRoadHaveDistinctTints)
{
    Frontier game;
    ASSERT_TRUE(game.Start());
    auto meadow = game.Find("OpenWorld_Meadow");
    auto road = game.Find("OpenWorld_SouthRoad");
    ASSERT_TRUE(meadow != entt::null && road != entt::null);
    const auto* grass = game.world.GetComponent<MeshRenderer>(meadow);
    const auto* stone = game.world.GetComponent<MeshRenderer>(road);
    ASSERT_TRUE(grass && stone);
    EXPECT_EQ(grass->meshPath, std::string("Assets/Models/Plane.obj"));
    EXPECT_NEAR(grass->baseColorTint.x, 0.24f, 0.001f);
    EXPECT_NEAR(grass->baseColorTint.y, 0.52f, 0.001f);
    EXPECT_NEAR(stone->baseColorTint.x, 0.48f, 0.001f);
    EXPECT_NEAR(stone->baseColorTint.z, 0.38f, 0.001f);
}

TEST(Wave6PublicSdkOpenWorld_ControllerMovesHeroAndCameraEases)
{
    Regions regions;
    Frontier game;
    ASSERT_TRUE(regions.setup.Initialize(&regions.context));
    ASSERT_TRUE(game.Start());
    OpenWorld::OWPlayerController input;
    input.Initialize(nullptr, game.player, regions.setup, game.gathering, game.events, game.settlements);
    game.player.SetFacing(90);
    input.SetMoveInput(1, 0, false);
    input.FixedUpdate(0.1f);
    game.engine.Update(0.1f);
    const auto* hero = game.Pose("OpenWorld_Explorer");
    const auto* camera = game.Pose("OpenWorld_MainCamera");
    ASSERT_TRUE(hero && camera);
    EXPECT_GT(hero->position.x, 0.0f);
    EXPECT_NEAR(hero->position.x, game.player.GetWorldState().posX, 0.001f);
    EXPECT_NEAR(hero->rotation.y, 90, 0.001f);
    EXPECT_GT(camera->position.x, 0.0f);
    EXPECT_LT(camera->position.x, hero->position.x);
    game.engine.Update(2);
    EXPECT_NEAR(camera->position.x, hero->position.x, 0.001f);
}

TEST(Wave6PublicSdkOpenWorld_FastTravelImmediatelyReframesHero)
{
    Frontier game;
    ASSERT_TRUE(game.Start());
    game.player.SetPosition(300, 8, -140);
    game.engine.Update(0.016f);
    const auto* hero = game.Pose("OpenWorld_Explorer");
    const auto* camera = game.Pose("OpenWorld_MainCamera");
    ASSERT_TRUE(hero && camera);
    EXPECT_NEAR(hero->position.y, 8, 0.001f);
    EXPECT_NEAR(camera->position.x, 300, 0.001f);
    EXPECT_NEAR(camera->position.z, -174, 0.001f);
}

TEST(Wave6PublicSdkOpenWorld_GrazingAnimatesWithoutEntityChurn)
{
    Frontier game;
    ASSERT_TRUE(game.Start());
    const auto count = game.world.GetEntityCount();
    auto* head = game.Pose("OpenWorld_Deer_0_Head");
    ASSERT_TRUE(head != nullptr);
    const float before = head->position.y;
    game.engine.Update(0.5f);
    EXPECT_GT(head->position.y, before);
    EXPECT_EQ(game.world.GetEntityCount(), count);
}

TEST(Wave6PublicSdkOpenWorld_RoundTripRestoresGameplayAndSinglePresentation)
{
    SaveDirectory temp;
    ASSERT_TRUE(temp.created);
    temp.saves.SetFileCache(nullptr);
    temp.saves.SetSaveDirectory(temp.path.string());
    Frontier game;
    game.context.SetSaveSystem(&temp.saves);
    game.world.CreateEntity("Resident");
    ASSERT_TRUE(game.Start());
    const auto count = game.world.GetEntityCount();
    game.player.SetPosition(19, 0, 4);
    game.gathering.AddResource(OpenWorld::ResourceType::Crystal, 9);
    ASSERT_TRUE(game.engine.SaveGame("frontier").starts_with("Saved OpenWorld"));
    EXPECT_EQ(game.world.GetEntityCount(), count);
    game.player.SetPosition(-30, 0, 0);
    game.gathering.AddResource(OpenWorld::ResourceType::Crystal, 3);
    ASSERT_TRUE(game.engine.LoadGame("frontier").starts_with("Loaded OpenWorld"));
    EXPECT_EQ(game.world.GetEntityCount(), count);
    EXPECT_EQ(game.gathering.GetInventory().Get(OpenWorld::ResourceType::Crystal), 9u);
    EXPECT_NEAR(game.player.GetWorldState().posX, 19, 0.001f);
    const auto* hero = game.Pose("OpenWorld_Explorer");
    ASSERT_TRUE(hero != nullptr);
    EXPECT_NEAR(hero->position.x, 19, 0.001f);
    game.engine.Shutdown();
    EXPECT_EQ(game.world.GetEntityCount(), size_t{1});
    EXPECT_TRUE(game.Find("Resident") != entt::null);
}

TEST(Wave6PublicSdkOpenWorld_RejectsUnsafeSlotWithoutDisturbingScene)
{
    Frontier game;
    ASSERT_TRUE(game.Start());
    const auto before = game.Find("OpenWorld_MainCamera");
    ASSERT_TRUE(before != entt::null);
    EXPECT_TRUE(game.engine.SaveGame("../outside").starts_with("Invalid save slot"));
    EXPECT_TRUE(game.engine.LoadGame("").starts_with("Invalid save slot"));
    EXPECT_TRUE(game.Find("OpenWorld_MainCamera") == before);
}

TEST(Wave6PublicSdkOpenWorld_ShutdownRetiresSubscriptionsAndPreservesResident)
{
    Frontier game;
    auto resident = game.world.CreateEntity("Resident");
    ASSERT_TRUE(game.Start());
    EXPECT_EQ(game.bus.SubscriberCount<Spark::WeatherChangedEvent>(), size_t{1});
    EXPECT_EQ(game.bus.SubscriberCount<Spark::TimeOfDayChangedEvent>(), size_t{1});
    EXPECT_EQ(game.bus.SubscriberCount<Spark::EntityKilledEvent>(), size_t{1});
    game.engine.Shutdown();
    game.engine.Shutdown();
    EXPECT_EQ(game.bus.SubscriberCount<Spark::WeatherChangedEvent>(), size_t{0});
    EXPECT_EQ(game.bus.SubscriberCount<Spark::TimeOfDayChangedEvent>(), size_t{0});
    EXPECT_EQ(game.bus.SubscriberCount<Spark::EntityKilledEvent>(), size_t{0});
    EXPECT_EQ(game.world.GetEntityCount(), size_t{1});
    EXPECT_TRUE(game.world.GetRegistry().valid(resident));
}

TEST(Wave6PublicSdkOpenWorld_WorldReplacementRebuildsAndRetiresScene)
{
    World replacement;
    Frontier game;
    ASSERT_TRUE(game.Start());
    const auto count = game.world.GetEntityCount();
    ASSERT_TRUE(count > 1);
    const auto resident = replacement.CreateEntity("Resident");
    game.context.SetWorld(&replacement);
    game.engine.Update(0.016f);
    EXPECT_EQ(game.world.GetEntityCount(), size_t{0});
    EXPECT_EQ(replacement.GetEntityCount(), count + 1);
    game.engine.Shutdown();
    EXPECT_EQ(replacement.GetEntityCount(), size_t{1});
    EXPECT_TRUE(replacement.GetRegistry().valid(resident));
}
#endif
