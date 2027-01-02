/**
 * @file TestWave4PublicSdkTemplatesB.cpp
 * @brief Exercise SDK consumers against the headless host. Only the fixture inspects ECS state.
 */
#include "TestFramework.h"

#include "../Templates/PlatformerKit/Source/GameModule.h"
#include "../Templates/RPGStarter/Source/GameModule.h"
#include "../Templates/ThirdPersonStarter/Source/GameModule.h"
#include "../Templates/TopDownStarter/Source/GameModule.h"

#include "Core/EngineContext.h"
#include "Engine/ECS/Components.h"
#include "Input/InputManager.h"
#include "SceneManager/ReflectedSceneSerializer.h"

#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>

namespace
{
    namespace fs = std::filesystem;

    fs::path TemplateRoot(const char* name)
    {
        return fs::path(SPARK_TEST_SOURCE_DIR) / "Templates" / name;
    }

    class ScratchProject
    {
      public:
        ScratchProject()
        {
            const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
            root = fs::temp_directory_path() / ("spark-sdk-b-" + std::to_string(stamp));
            ASSERT_TRUE(fs::create_directory(root));
            fs::create_directory(root / "Scenes");
            fs::current_path(root);
        }

        ~ScratchProject()
        {
            std::error_code ec;
            fs::current_path(m_previous, ec);
            fs::remove_all(root, ec);
        }

        ScratchProject(const ScratchProject&) = delete;
        ScratchProject& operator=(const ScratchProject&) = delete;

        void Stage(const char* name, const char* scene) const
        {
            fs::copy_file(TemplateRoot(name) / "Scenes" / scene, root / "Scenes" / scene);
        }

        fs::path root;

      private:
        fs::path m_previous = fs::current_path();
    };

    struct HeadlessHost
    {
        World world;
        InputManager input;
        EngineContext context;
        const EntityID sentinel = world.CreateEntity("Host Sentinel");

        HeadlessHost()
        {
            context.SetWorld(&world);
            context.SetInput(&input);
        }

        void CheckCleanup() const
        {
            EXPECT_EQ(world.GetEntityCount(), std::size_t{1});
            EXPECT_TRUE(world.GetRegistry().valid(sentinel));
        }

        EntityID Find(std::string_view name)
        {
            for (const EntityID id : world.GetEntitiesWith<NameComponent>())
            {
                const auto* named = world.GetComponent<NameComponent>(id);
                if (named && named->name == name)
                {
                    return id;
                }
            }
            return entt::null;
        }
    };

    template <class Module>
    void CheckFallback(const char* name, const char* scene, const char* required, std::size_t expectedCount)
    {
        ScratchProject project;
        // A real scene with a Main Camera passes the host's generic load check.
        // The module must reject it, discard its entities and try the authored scene.
        fs::copy_file(TemplateRoot("Blank3D") / "Scenes" / "Default.sparkscene", project.root / "Startup.sparkscene");
        HeadlessHost host;
        Module mod;
        EXPECT_FALSE(mod.OnLoad(&host.context));
        host.CheckCleanup();
        project.Stage(name, scene);
        ASSERT_TRUE(mod.OnLoad(&host.context));
        EXPECT_EQ(host.world.GetEntityCount(), expectedCount);
        EXPECT_TRUE(host.Find(required) != entt::null);
        EXPECT_TRUE(host.Find("Starter Cube") == entt::null);
        mod.OnUnload();
        host.CheckCleanup();
    }

    template <class Module> void CheckLegend(HeadlessHost& host, Module& mod, const char* summary)
    {
        EXPECT_FALSE(mod.SupportsHotReload());
        EXPECT_TRUE(mod.FormatHudSummary().find(summary) != std::string::npos);
        EXPECT_TRUE(mod.IsControlsLegendVisible());
        host.input.HandleMessage(WM_KEYDOWN, Spark::TemplateKey::F1, 0);
        mod.OnUpdate(0.016f);
        EXPECT_FALSE(mod.IsControlsLegendVisible());
        mod.OnUpdate(0.016f);
        EXPECT_FALSE(mod.IsControlsLegendVisible());
        host.input.HandleMessage(WM_KEYUP, Spark::TemplateKey::F1, 0);
        mod.OnUpdate(0.016f);
        host.input.HandleMessage(WM_KEYDOWN, Spark::TemplateKey::F1, 0);
        mod.OnUpdate(0.016f);
        EXPECT_TRUE(mod.IsControlsLegendVisible());
        host.input.HandleMessage(WM_KEYUP, Spark::TemplateKey::F1, 0);
        mod.OnResize(800, 600);
        mod.OnRender();
        mod.OnImGui();
        mod.OnUnload();
        host.CheckCleanup();
    }

    void CheckDirtyAndScale(HeadlessHost& host, Spark::IModule& mod, const char* name)
    {
        const EntityID id = host.Find(name);
        ASSERT_TRUE(id != entt::null);
        auto* mesh = host.world.GetComponent<MeshRenderer>(id);
        auto* transform = host.world.GetComponent<Transform>(id);
        ASSERT_TRUE(mesh && transform);
        // Non-uniform values catch both a zero-initialized write and a reset to unit scale.
        transform->scale = {1.25f, 2.5f, 0.75f};
        mesh->worldMatrixDirty = false;
        mod.OnUpdate(0.05f);
        EXPECT_TRUE(mesh->worldMatrixDirty);
        EXPECT_NEAR(transform->scale.x, 1.25f, 0.001f);
        EXPECT_NEAR(transform->scale.y, 2.5f, 0.001f);
        EXPECT_NEAR(transform->scale.z, 0.75f, 0.001f);
    }
} // namespace

TEST(Wave4PublicSdkB_PlatformerRejectsIncompleteStartup)
{
    CheckFallback<PlatformerKitModule>("PlatformerKit", "Level01.sparkscene", "Checkpoint", 24);
}

TEST(Wave4PublicSdkB_RpgRejectsIncompleteStartup)
{
    CheckFallback<RPGStarterModule>("RPGStarter", "Village.sparkscene", "Village Elder", 15);
}

TEST(Wave4PublicSdkB_ThirdPersonRejectsIncompleteStartup)
{
    CheckFallback<ThirdPersonStarterModule>("ThirdPersonStarter", "Adventure.sparkscene", "Goal Beacon", 17);
}

TEST(Wave4PublicSdkB_TopDownRejectsIncompleteStartup)
{
    CheckFallback<TopDownStarterModule>("TopDownStarter", "Skirmish.sparkscene", "Energy Pickup", 26);
}

TEST(Wave4PublicSdkB_PlatformerSprintAndLegend)
{
    ScratchProject project;
    project.Stage("PlatformerKit", "Level01.sparkscene");
    HeadlessHost host;
    PlatformerKitModule mod;
    ASSERT_TRUE(mod.OnLoad(&host.context));
    const float start = mod.GetState().x;
    host.input.HandleMessage(WM_KEYDOWN, 'D', 0);
    host.input.HandleMessage(WM_KEYDOWN, Spark::TemplateKey::Shift, 0);
    mod.OnUpdate(0.1f);
    EXPECT_TRUE(mod.GetState().x > start);
    EXPECT_TRUE(mod.GetState().sprinting);
    host.input.HandleMessage(WM_KEYUP, 'D', 0);
    host.input.HandleMessage(WM_KEYUP, Spark::TemplateKey::Shift, 0);
    CheckLegend(host, mod, "Lives: 3");
}

TEST(Wave4PublicSdkB_RpgRespawnAndLegend)
{
    ScratchProject project;
    project.Stage("RPGStarter", "Village.sparkscene");
    HeadlessHost host;
    RPGStarterModule mod;
    ASSERT_TRUE(mod.OnLoad(&host.context));
    mod.TalkToElder();
    mod.CloseDialogue();
    mod.DamageHero(100.0f);
    EXPECT_FALSE(mod.SaveToSlot());
    host.input.HandleMessage(WM_KEYDOWN, 'R', 0);
    host.input.Update();
    mod.OnUpdate(0.016f);
    host.input.HandleMessage(WM_KEYUP, 'R', 0);
    host.input.Update();
    EXPECT_NEAR(mod.GetState().health, 100.0f, 0.001f);
    CheckLegend(host, mod, "RecoverRelic");
}

TEST(Wave4PublicSdkB_ThirdPersonJumpAndLegend)
{
    ScratchProject project;
    project.Stage("ThirdPersonStarter", "Adventure.sparkscene");
    HeadlessHost host;
    ThirdPersonStarterModule mod;
    ASSERT_TRUE(mod.OnLoad(&host.context));
    const float start = mod.GetState().y;
    host.input.HandleMessage(WM_KEYDOWN, Spark::TemplateKey::Space, 0);
    mod.OnUpdate(0.1f);
    host.input.HandleMessage(WM_KEYUP, Spark::TemplateKey::Space, 0);
    EXPECT_FALSE(mod.GetState().grounded);
    EXPECT_TRUE(mod.GetState().y > start);
    CheckLegend(host, mod, "Goal Beacon: Locked");
}

TEST(Wave4PublicSdkB_TopDownFirstFrameAttackAndLegend)
{
    ScratchProject project;
    project.Stage("TopDownStarter", "Skirmish.sparkscene");
    HeadlessHost host;
    TopDownStarterModule mod;
    ASSERT_TRUE(mod.OnLoad(&host.context));
    const auto initial = mod.GetState();
    const float dx = initial.enemyX - initial.playerX;
    const float dz = initial.enemyZ - initial.playerZ;
    const float distance = std::hypot(dx, dz);
    ASSERT_TRUE(distance > 0.0f);
    mod.Move(dx / distance, dz / distance, distance / 6.0f);
    host.input.HandleMessage(WM_KEYDOWN, Spark::TemplateKey::Space, 0);
    mod.OnUpdate(0.25f);
    host.input.HandleMessage(WM_KEYUP, Spark::TemplateKey::Space, 0);
    EXPECT_TRUE(mod.GetState().enemyHealth < initial.enemyHealth);
    EXPECT_TRUE(mod.GetEnemyHitFlashRemaining() > 0.0f);
    const EntityID enemy = host.Find("Enemy");
    ASSERT_TRUE(enemy != entt::null);
    const auto* mesh = host.world.GetComponent<MeshRenderer>(enemy);
    ASSERT_TRUE(mesh);
    EXPECT_NEAR(mesh->emissive, 0.95f, 0.001f);
    CheckLegend(host, mod, "Fire: 1/1");
}

TEST(Wave4PublicSdkB_PlatformerDirtyScalesWithoutInput)
{
    ScratchProject project;
    project.Stage("PlatformerKit", "Level01.sparkscene");
    HeadlessHost host;
    host.context.SetInput(nullptr);
    PlatformerKitModule mod;
    ASSERT_TRUE(mod.OnLoad(&host.context));
    const float start = mod.GetState().x;
    mod.SetMoveInput(1.0f);
    for (const char* name : {"Player", "Coin 1", "Coin 2", "Coin 3", "Checkpoint"})
    {
        CheckDirtyAndScale(host, mod, name);
    }
    EXPECT_TRUE(mod.GetState().x > start);
    mod.OnUnload();
    host.CheckCleanup();
}

TEST(Wave4PublicSdkB_RpgDirtyScalesAndRelicVisibility)
{
    ScratchProject project;
    project.Stage("RPGStarter", "Village.sparkscene");
    HeadlessHost host;
    RPGStarterModule mod;
    ASSERT_TRUE(mod.OnLoad(&host.context));
    mod.TalkToElder();
    mod.CloseDialogue();
    ASSERT_TRUE(mod.PickUpRelic());
    CheckDirtyAndScale(host, mod, "Hero");
    CheckDirtyAndScale(host, mod, "Training Warden");
    const EntityID relic = host.Find("Lost Relic");
    ASSERT_TRUE(relic != entt::null);
    const auto* mesh = host.world.GetComponent<MeshRenderer>(relic);
    ASSERT_TRUE(mesh);
    EXPECT_FALSE(mesh->visible);
    mod.OnUnload();
    host.CheckCleanup();
}

TEST(Wave4PublicSdkB_ThirdPersonDirtyScalesAndGoalPulse)
{
    ScratchProject project;
    project.Stage("ThirdPersonStarter", "Adventure.sparkscene");
    HeadlessHost host;
    ThirdPersonStarterModule mod;
    ASSERT_TRUE(mod.OnLoad(&host.context));
    const EntityID goal = host.Find("Goal Beacon");
    ASSERT_TRUE(goal != entt::null);
    auto* mesh = host.world.GetComponent<MeshRenderer>(goal);
    const auto* transform = host.world.GetComponent<Transform>(goal);
    ASSERT_TRUE(mesh && transform);
    const float base = transform->scale.x;
    EXPECT_TRUE(base > 0.0f);
    CheckDirtyAndScale(host, mod, "Player");
    CheckDirtyAndScale(host, mod, "Adventure Pickup");
    mesh->worldMatrixDirty = false;
    mod.OnUpdate(0.25f);
    EXPECT_TRUE(mesh->worldMatrixDirty);
    EXPECT_NEAR(transform->scale.x, base * (1.0f + std::sin(mod.GetState().elapsedSeconds * 1.8f) * 0.035f), 0.001f);
    mod.OnUnload();
    host.CheckCleanup();
}

TEST(Wave4PublicSdkB_TopDownDirtyScales)
{
    ScratchProject project;
    project.Stage("TopDownStarter", "Skirmish.sparkscene");
    HeadlessHost host;
    TopDownStarterModule mod;
    ASSERT_TRUE(mod.OnLoad(&host.context));
    for (const char* name : {"Player", "Enemy", "Energy Pickup"})
    {
        CheckDirtyAndScale(host, mod, name);
    }
    mod.OnUnload();
    host.CheckCleanup();
}

TEST(Wave4PublicSdkB_RpgUtf8DiskSlotSurvivesRelaunch)
{
    ScratchProject project;
    const auto village = project.root / u8"Village-\u96ea";
    fs::create_directories(village / "Scenes");
    fs::copy_file(TemplateRoot("RPGStarter") / "Scenes" / "Village.sparkscene",
                  village / "Scenes" / "Village.sparkscene");
    fs::current_path(village);
    const auto slot = village / "Saves" / "rpg_slot0.spark_save";
    HeadlessHost host;
    RPGStarterModule first;
    ASSERT_TRUE(first.OnLoad(&host.context));
    first.TalkToElder();
    first.CloseDialogue();
    ASSERT_TRUE(first.PickUpRelic());
    first.Move(1.0f, 0.0f, 0.5f);
    const float savedX = first.GetState().x;

    // The service's session root survives a later working-directory change.
    fs::current_path(project.root);
    ASSERT_TRUE(first.SaveToSlot());
    ASSERT_TRUE(fs::is_regular_file(slot));
    EXPECT_TRUE(fs::equivalent(first.GetSaveFilePath(), slot));
    EXPECT_FALSE(fs::exists(project.root / "Saves"));
    first.OnUnload();
    EXPECT_TRUE(first.GetSaveFilePath().empty());
    host.CheckCleanup();

    fs::current_path(village);
    RPGStarterModule second;
    ASSERT_TRUE(second.OnLoad(&host.context));
    EXPECT_TRUE(second.HasDiskSave());
    ASSERT_TRUE(second.LoadFromSlot());
    EXPECT_NEAR(second.GetState().x, savedX, 0.001f);
    EXPECT_TRUE(second.HasItem("Lost Relic"));
    EXPECT_TRUE(second.GetState().questStage == RPGStarterQuestStage::DefeatWarden);
    EXPECT_TRUE(second.FormatHudSummary().find("Save: Disk") != std::string::npos);
    second.OnUnload();
    host.CheckCleanup();
}

TEST(Wave4PublicSdkB_RpgDeadHeroCannotOverwriteDiskSlot)
{
    ScratchProject project;
    project.Stage("RPGStarter", "Village.sparkscene");
    HeadlessHost host;
    RPGStarterModule mod;
    ASSERT_TRUE(mod.OnLoad(&host.context));
    mod.DamageHero(25.0f);
    ASSERT_TRUE(mod.SaveToSlot());
    mod.DamageHero(100.0f);
    EXPECT_FALSE(mod.SaveProgress());
    mod.OnUnload();
    ASSERT_TRUE(mod.OnLoad(&host.context));
    ASSERT_TRUE(mod.LoadFromSlot());
    EXPECT_NEAR(mod.GetState().health, 75.0f, 0.001f);
    mod.OnUnload();
    host.CheckCleanup();
}

TEST(Wave4PublicSdkB_ValidStartupWinsAndAirbornePlayerLandsOnGround)
{
    ScratchProject project;
    project.Stage("PlatformerKit", "Level01.sparkscene");
    float standingHeight = 0.0f;
    {
        HeadlessHost staged;
        ASSERT_TRUE(Spark::LoadWorld(staged.world, "Scenes/Level01.sparkscene"));
        const EntityID player = staged.Find("Player");
        const EntityID ground = staged.Find("Ground");
        ASSERT_TRUE(player != entt::null && ground != entt::null);
        auto* spawn = staged.world.GetComponent<Transform>(player);
        const auto* floor = staged.world.GetComponent<Transform>(ground);
        ASSERT_TRUE(spawn && floor);
        spawn->position.y = 6.0f;
        standingHeight = floor->position.y + 0.5f * (std::abs(floor->scale.y) + std::abs(spawn->scale.y));
        ASSERT_TRUE(Spark::SaveWorld(staged.world, "Startup.sparkscene"));
    }

    HeadlessHost host;
    PlatformerKitModule mod;
    ASSERT_TRUE(mod.OnLoad(&host.context));
    EXPECT_NEAR(mod.GetState().y, 6.0f, 0.001f);
    EXPECT_FALSE(mod.GetState().grounded);
    for (int frame = 0; frame < 12; ++frame)
    {
        mod.OnUpdate(0.1f);
    }
    EXPECT_TRUE(mod.GetState().grounded);
    EXPECT_NEAR(mod.GetState().y, standingHeight, 0.001f);
    mod.OnUnload();
    host.CheckCleanup();
}

TEST(Wave4PublicSdkB_StartupOnlySupportsRepeatedLoadAndUnload)
{
    ScratchProject project;
    fs::copy_file(TemplateRoot("PlatformerKit") / "Scenes" / "Level01.sparkscene", project.root / "Startup.sparkscene");
    HeadlessHost host;
    PlatformerKitModule mod;
    ASSERT_TRUE(mod.OnLoad(&host.context));
    ASSERT_TRUE(mod.CollectCoin(0));
    ASSERT_TRUE(mod.OnLoad(&host.context));
    EXPECT_EQ(host.world.GetEntityCount(), std::size_t{24});
    EXPECT_EQ(mod.GetState().coins, 0u);
    mod.OnUnload();
    mod.OnUnload();
    host.CheckCleanup();
}

TEST(Wave4PublicSdkB_NullContextKeepsGameplayAccessible)
{
    PlatformerKitModule platformer;
    RPGStarterModule rpg;
    ThirdPersonStarterModule adventure;
    TopDownStarterModule skirmish;
    Spark::IModule* modules[] = {&platformer, &rpg, &adventure, &skirmish};
    for (auto* module : modules)
    {
        ASSERT_TRUE(module->OnLoad(nullptr));
        module->OnResize(640, 480);
        module->OnUpdate(0.016f);
        module->OnRender();
        module->OnImGui();
    }
    EXPECT_TRUE(platformer.Jump());
    EXPECT_TRUE(rpg.GetSaveFilePath().empty());
    EXPECT_TRUE(adventure.Jump());
    EXPECT_TRUE(skirmish.TryDash());
    for (auto* module : modules)
    {
        module->OnUnload();
    }
}

TEST(Wave4PublicSdkB_AllTenConsumePublicSdkOnly)
{
    for (const char* name : {"Blank3D", "Cinematic", "EmptyProject", "FPSStarter", "MMOStarter", "MultiplayerArena",
                             "PlatformerKit", "RPGStarter", "ThirdPersonStarter", "TopDownStarter"})
    {
        for (const char* file : {"Source/GameModule.h", "CMakeLists.txt"})
        {
            std::ifstream input(TemplateRoot(name) / file);
            ASSERT_TRUE(input.is_open());
            const std::string source{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
            ASSERT_TRUE(!source.empty() && !input.bad());
            EXPECT_TRUE(source.find("TemplateRuntime.h") == std::string::npos);
            EXPECT_TRUE(source.find("SPARK_ENGINE_INCLUDE_DIR") == std::string::npos);
            EXPECT_TRUE(source.find("ThirdParty/") == std::string::npos);
            const char* required = std::string_view(file) == "CMakeLists.txt"
                                       ? "find_package(SparkEngine CONFIG REQUIRED COMPONENTS GameModules)"
                                       : "<Spark/SparkSDK.h>";
            EXPECT_TRUE(source.find(required) != std::string::npos);
        }
    }
}

TEST(Wave4PublicSdkB_RpgDiskFallbackRefusesLinkedSavesDirectory)
{
    ScratchProject project;
    project.Stage("RPGStarter", "Village.sparkscene");
    const fs::path outside =
        fs::temp_directory_path() /
        ("spark-rpg-outside-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    ASSERT_TRUE(fs::create_directory(outside));
    std::error_code ec;
    fs::create_directory_symlink(outside, project.root / "Saves", ec);
    if (ec)
    {
        fs::remove_all(outside, ec);
        SKIP_TEST("Directory symlinks unavailable on this host");
    }

    HeadlessHost host;
    RPGStarterModule mod;
    ASSERT_TRUE(mod.OnLoad(&host.context));
    EXPECT_FALSE(mod.SaveToSlot());
    EXPECT_FALSE(mod.HasDiskSave());
    EXPECT_TRUE(fs::is_empty(outside, ec));
    mod.OnUnload();
    fs::remove_all(outside, ec);
}
