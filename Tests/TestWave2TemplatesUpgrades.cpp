/**
 * @file TestWave2TemplatesUpgrades.cpp
 * @brief Regression suite for Wave-2 template runtime, HUD, gameplay, and save upgrades.
 *
 * Covers:
 *  - [P3-2] TemplateRuntimeScene::SetTransform / MarkTransformDirty / PlaceHud dirty flags,
 *           plus ThirdPersonStarter and PlatformerKit MeshRenderer::worldMatrixDirty updates;
 *  - [P3-3] Live headless-safe genre HUDs, FormatHudSummary(), [F1] controls legend toggles,
 *           and headless OnImGui() safety across all upgraded templates;
 *  - [P3-4 / S5-MED-08] PlatformerKit Ground top-face landing from airborne spawn,
 *           FPSStarter ResetRound camera pitch/yaw restoration, and RPGStarter dead-hero guards,
 *           RespawnHero(), hardened save parsing, coordinate clamping, quest-flag reconciliation,
 *           and ISaveService integration.
 */

#include "TestFramework.h"

#include "Core/EngineContext.h"
#include "Engine/ECS/Components.h"
#include "Game/TemplateRuntime.h"
#include "Input/InputManager.h"
#include "SceneManager/ReflectedSceneSerializer.h"
#include <Spark/ISaveService.h>

#include "../Templates/Blank3D/Source/GameModule.h"
#include "../Templates/EmptyProject/Source/GameModule.h"
#include "../Templates/FPSStarter/Source/GameModule.h"
#include "../Templates/MMOStarter/Source/GameModule.h"
#include "../Templates/MultiplayerArena/Source/GameModule.h"
#include "../Templates/PlatformerKit/Source/GameModule.h"
#include "../Templates/RPGStarter/Source/GameModule.h"
#include "../Templates/ThirdPersonStarter/Source/GameModule.h"
#include "../Templates/TopDownStarter/Source/GameModule.h"

#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <string>
#include <unordered_map>
#include <vector>

namespace
{
    std::filesystem::path TemplateRoot(const char* name)
    {
        return std::filesystem::path(SPARK_TEST_SOURCE_DIR) / "Templates" / name;
    }

    class ScopedWorkingDir
    {
      public:
        explicit ScopedWorkingDir(const std::filesystem::path& path) : m_previous(std::filesystem::current_path())
        {
            std::filesystem::current_path(path);
        }

        ~ScopedWorkingDir()
        {
            std::error_code ec;
            std::filesystem::current_path(m_previous, ec);
        }

        ScopedWorkingDir(const ScopedWorkingDir&) = delete;
        ScopedWorkingDir& operator=(const ScopedWorkingDir&) = delete;

      private:
        std::filesystem::path m_previous;
    };

    class ScopedScratchDir
    {
      public:
        explicit ScopedScratchDir(const std::string& label)
            : m_previous(std::filesystem::current_path()),
              m_root(std::filesystem::temp_directory_path() /
                     ("spark-w2-templates-" + label + "-" +
                      std::to_string(std::chrono::high_resolution_clock::now().time_since_epoch().count())))
        {
            std::filesystem::create_directories(m_root / "Scenes");
            std::filesystem::current_path(m_root);
        }

        ~ScopedScratchDir()
        {
            std::error_code ec;
            std::filesystem::current_path(m_previous, ec);
            std::filesystem::remove_all(m_root, ec);
        }

        ScopedScratchDir(const ScopedScratchDir&) = delete;
        ScopedScratchDir& operator=(const ScopedScratchDir&) = delete;

        [[nodiscard]] const std::filesystem::path& GetRoot() const { return m_root; }

      private:
        std::filesystem::path m_previous;
        std::filesystem::path m_root;
    };

    EntityID FindEntityByName(World& world, const char* name)
    {
        for (EntityID entity : world.GetEntitiesWith<NameComponent>())
        {
            const NameComponent* named = world.GetComponent<NameComponent>(entity);
            if (named && named->name == name)
                return entity;
        }
        return entt::null;
    }

    void PressAndReleaseF1(InputManager& input, Spark::IModule& mod)
    {
        input.HandleMessage(WM_KEYDOWN, VK_F1, 0);
        mod.OnUpdate(1.0f / 60.0f);
        input.HandleMessage(WM_KEYUP, VK_F1, 0);
        mod.OnUpdate(1.0f / 60.0f);
    }

    class MockSaveService final : public Spark::ISaveService
    {
      public:
        bool Save(const std::string& slotName, ::World&, const Spark::SaveMetadata& metadata,
                  const std::unordered_map<std::string, std::string>& customState) override
        {
            m_slots[slotName] = customState;
            m_metadata[slotName] = metadata;
            ++saveCount;
            return true;
        }

        bool Load(const std::string& slotName, ::World&, std::unordered_map<std::string, std::string>& outCustomState,
                  const CustomStateValidator& customStateValidator) override
        {
            const auto it = m_slots.find(slotName);
            if (it == m_slots.end())
                return false;
            if (customStateValidator && !customStateValidator(it->second))
                return false;
            outCustomState = it->second;
            ++loadCount;
            return true;
        }

        std::vector<Spark::SaveMetadata> GetSaveSlots() const override
        {
            std::vector<Spark::SaveMetadata> result;
            for (const auto& [slot, meta] : m_metadata)
            {
                Spark::SaveMetadata copy = meta;
                copy.slotName = slot;
                result.push_back(std::move(copy));
            }
            return result;
        }

        bool SaveExists(const std::string& slotName) const override { return m_slots.contains(slotName); }

        const std::string& GetSaveDirectory() const noexcept override { return m_dir; }

        void InjectCorruptSlot(const std::string& slotName, std::unordered_map<std::string, std::string> state)
        {
            m_slots[slotName] = std::move(state);
        }

        uint32_t saveCount = 0;
        uint32_t loadCount = 0;

      private:
        std::unordered_map<std::string, std::unordered_map<std::string, std::string>> m_slots;
        std::unordered_map<std::string, Spark::SaveMetadata> m_metadata;
        std::string m_dir = "mock_saves";
    };

    class SaveServiceContext final : public EngineContext
    {
      public:
        explicit SaveServiceContext(Spark::ISaveService* service) : m_service(service) {}

        Spark::ISaveService* GetSaveService() override { return m_service; }

      private:
        Spark::ISaveService* m_service = nullptr;
    };
} // namespace

TEST(Wave2Templates_TemplateRuntimeSetTransformAndPlaceHudMarkDirty)
{
    ScopedWorkingDir wd(TemplateRoot("Blank3D"));
    World world;
    EngineContext context;
    context.SetWorld(&world);

    Spark::Templates::TemplateRuntimeScene runtime;
    EXPECT_TRUE(runtime.Load(&context, "DirtyProbe", {"Scenes/Default.sparkscene"},
                             [](const Spark::Templates::TemplateRuntimeScene&) { return true; }));

    const uint32_t cube = runtime.Find("Starter Cube");
    const uint32_t camera = runtime.Find("Main Camera");
    ASSERT_TRUE(cube != Spark::Templates::TemplateRuntimeScene::InvalidEntity);
    ASSERT_TRUE(camera != Spark::Templates::TemplateRuntimeScene::InvalidEntity);

    MeshRenderer* cubeMesh = runtime.Get<MeshRenderer>(cube);
    ASSERT_TRUE(cubeMesh != nullptr);
    cubeMesh->worldMatrixDirty = false;

    EXPECT_TRUE(runtime.SetTransform(cube, {3.0f, 4.0f, 5.0f}, {10.0f, 20.0f, 30.0f}));
    EXPECT_TRUE(cubeMesh->worldMatrixDirty);
    const Transform* cubeTransform = runtime.Get<Transform>(cube);
    ASSERT_TRUE(cubeTransform != nullptr);
    EXPECT_NEAR(cubeTransform->position.x, 3.0f, 0.001f);
    EXPECT_NEAR(cubeTransform->rotation.y, 20.0f, 0.001f);

    // EntityID overload + PlaceHud dirty propagation
    cubeMesh->worldMatrixDirty = false;
    EXPECT_TRUE(runtime.SetTransform(static_cast<EntityID>(cube), {1.0f, 2.0f, 3.0f}));
    EXPECT_TRUE(cubeMesh->worldMatrixDirty);

    cubeMesh->worldMatrixDirty = false;
    runtime.PlaceHud(camera, cube, 0.0f, 0.0f, 1.0f, 0.5f, 0.5f);
    EXPECT_TRUE(cubeMesh->worldMatrixDirty);

    runtime.Unload();
}

TEST(Wave2Templates_ThirdPersonStarterMovementMarksMeshesDirty)
{
    ScopedWorkingDir wd(TemplateRoot("ThirdPersonStarter"));
    World world;
    EngineContext context;
    context.SetWorld(&world);

    ThirdPersonStarterModule mod;
    EXPECT_TRUE(mod.OnLoad(&context));

    const EntityID player = FindEntityByName(world, "Player");
    const EntityID pickup = FindEntityByName(world, "Adventure Pickup");
    const EntityID goal = FindEntityByName(world, "Goal Beacon");
    ASSERT_TRUE(player != entt::null);
    ASSERT_TRUE(pickup != entt::null);
    ASSERT_TRUE(goal != entt::null);

    MeshRenderer* playerMesh = world.GetComponent<MeshRenderer>(player);
    MeshRenderer* pickupMesh = world.GetComponent<MeshRenderer>(pickup);
    MeshRenderer* goalMesh = world.GetComponent<MeshRenderer>(goal);
    ASSERT_TRUE(playerMesh != nullptr && pickupMesh != nullptr && goalMesh != nullptr);

    playerMesh->worldMatrixDirty = false;
    pickupMesh->worldMatrixDirty = false;
    goalMesh->worldMatrixDirty = false;

    mod.Move(1.0f, 0.5f, 0.25f);
    mod.OnUpdate(0.25f);

    EXPECT_TRUE(playerMesh->worldMatrixDirty);
    EXPECT_TRUE(pickupMesh->worldMatrixDirty);
    EXPECT_TRUE(goalMesh->worldMatrixDirty);

    mod.OnUnload();
}

TEST(Wave2Templates_PlatformerKitMovementMarksPlayerCoinsAndCheckpointDirty)
{
    ScopedWorkingDir wd(TemplateRoot("PlatformerKit"));
    World world;
    EngineContext context;
    context.SetWorld(&world);

    PlatformerKitModule mod;
    EXPECT_TRUE(mod.OnLoad(&context));

    const EntityID player = FindEntityByName(world, "Player");
    const EntityID coin1 = FindEntityByName(world, "Coin 1");
    const EntityID coin2 = FindEntityByName(world, "Coin 2");
    const EntityID coin3 = FindEntityByName(world, "Coin 3");
    const EntityID checkpoint = FindEntityByName(world, "Checkpoint");
    ASSERT_TRUE(player != entt::null && coin1 != entt::null && coin2 != entt::null && coin3 != entt::null &&
                checkpoint != entt::null);

    for (EntityID entity : {player, coin1, coin2, coin3, checkpoint})
    {
        MeshRenderer* mesh = world.GetComponent<MeshRenderer>(entity);
        ASSERT_TRUE(mesh != nullptr);
        mesh->worldMatrixDirty = false;
    }

    mod.SetMoveInput(1.0f);
    mod.OnUpdate(0.1f);

    for (EntityID entity : {player, coin1, coin2, coin3, checkpoint})
    {
        const MeshRenderer* mesh = world.GetComponent<MeshRenderer>(entity);
        ASSERT_TRUE(mesh != nullptr);
        EXPECT_TRUE(mesh->worldMatrixDirty);
    }

    mod.OnUnload();
}

TEST(Wave2Templates_PlatformerKitAirborneSpawnLandsOnGroundTopFace)
{
    ScopedScratchDir scratch("platformer-airborne");
    const std::filesystem::path authored = TemplateRoot("PlatformerKit") / "Scenes" / "Level01.sparkscene";
    const std::filesystem::path modified = scratch.GetRoot() / "Scenes" / "Level01.sparkscene";

    World staged;
    EXPECT_TRUE(Spark::LoadWorld(staged, authored.string()));
    const EntityID stagedPlayer = FindEntityByName(staged, "Player");
    const EntityID stagedGround = FindEntityByName(staged, "Ground");
    ASSERT_TRUE(stagedPlayer != entt::null && stagedGround != entt::null);

    Transform* playerT = staged.GetComponent<Transform>(stagedPlayer);
    const Transform* groundT = staged.GetComponent<Transform>(stagedGround);
    ASSERT_TRUE(playerT != nullptr && groundT != nullptr);
    playerT->position.y = 6.0f;
    const float expectedStandY =
        groundT->position.y + std::abs(groundT->scale.y) * 0.5f + std::abs(playerT->scale.y) * 0.5f;
    EXPECT_TRUE(Spark::SaveWorld(staged, modified.string()));

    World world;
    EngineContext context;
    context.SetWorld(&world);

    PlatformerKitModule mod;
    EXPECT_TRUE(mod.OnLoad(&context));
    EXPECT_NEAR(mod.GetState().y, 6.0f, 0.001f);
    EXPECT_FALSE(mod.GetState().grounded);

    // Step simulation until the airborne player lands on Ground's top face instead of hovering at y=6.0.
    for (int i = 0; i < 12; ++i)
        mod.OnUpdate(0.1f);

    EXPECT_TRUE(mod.GetState().grounded);
    EXPECT_NEAR(mod.GetState().y, expectedStandY, 0.01f);
    mod.OnUnload();
}

TEST(Wave2Templates_FPSStarterResetRoundRestoresExactCameraPitchAndYaw)
{
    ScopedScratchDir scratch("fps-camera-reset");
    const std::filesystem::path authored = TemplateRoot("FPSStarter") / "Scenes" / "Arena.sparkscene";
    const std::filesystem::path modified = scratch.GetRoot() / "Scenes" / "Arena.sparkscene";

    World staged;
    EXPECT_TRUE(Spark::LoadWorld(staged, authored.string()));
    const EntityID stagedCam = FindEntityByName(staged, "Main Camera");
    const EntityID stagedPlayer = FindEntityByName(staged, "Player");
    ASSERT_TRUE(stagedCam != entt::null && stagedPlayer != entt::null);
    staged.GetComponent<Transform>(stagedCam)->rotation = {14.0f, 32.0f, 0.0f};
    staged.GetComponent<Transform>(stagedPlayer)->rotation = {0.0f, 0.0f, 0.0f};
    EXPECT_TRUE(Spark::SaveWorld(staged, modified.string()));

    World world;
    InputManager input;
    EngineContext context;
    context.SetWorld(&world);
    context.SetInput(&input);

    FPSStarterModule mod;
    EXPECT_TRUE(mod.OnLoad(&context));
    EXPECT_NEAR(mod.GetCameraYawDegrees(), 32.0f, 0.001f);
    EXPECT_NEAR(mod.GetCameraPitchDegrees(), -14.0f, 0.001f);

    const EntityID camEntity = FindEntityByName(world, "Main Camera");
    ASSERT_TRUE(camEntity != entt::null);
    EXPECT_NEAR(world.GetComponent<Transform>(camEntity)->rotation.x, 14.0f, 0.001f);
    EXPECT_NEAR(world.GetComponent<Transform>(camEntity)->rotation.y, 32.0f, 0.001f);

    // ResetRound must restore Main Camera's authored yaw and negated pitch identically to OnLoad.
    mod.ResetRound();
    EXPECT_NEAR(mod.GetCameraYawDegrees(), 32.0f, 0.001f);
    EXPECT_NEAR(mod.GetCameraPitchDegrees(), -14.0f, 0.001f);
    EXPECT_NEAR(world.GetComponent<Transform>(camEntity)->rotation.x, 14.0f, 0.001f);
    EXPECT_NEAR(world.GetComponent<Transform>(camEntity)->rotation.y, 32.0f, 0.001f);
    mod.OnUnload();
}

TEST(Wave2Templates_RPGStarterDeadHeroBlocksInteractionAndSaveThenRespawns)
{
    ScopedScratchDir scratch("rpg-dead-guards");
    std::filesystem::copy_file(TemplateRoot("RPGStarter") / "Scenes" / "Village.sparkscene",
                               scratch.GetRoot() / "Scenes" / "Village.sparkscene",
                               std::filesystem::copy_options::overwrite_existing);

    World world;
    InputManager input;
    EngineContext context;
    context.SetWorld(&world);
    context.SetInput(&input);

    RPGStarterModule mod;
    EXPECT_TRUE(mod.OnLoad(&context));

    // Advance quest and save a valid living checkpoint first.
    mod.TalkToElder();
    mod.CloseDialogue();
    EXPECT_TRUE(mod.GetState().questStage == RPGStarterQuestStage::FindRelic);
    EXPECT_TRUE(mod.SaveToSlot());

    // Kill the hero and verify every dead-hero guard fires.
    mod.Move(1.0f, 0.0f, 1.0f);
    mod.DamageHero(100.0f);
    EXPECT_NEAR(mod.GetState().health, 0.0f, 0.001f);

    mod.TalkToElder();
    EXPECT_FALSE(mod.GetState().dialogueOpen);
    EXPECT_FALSE(mod.PickUpRelic());
    EXPECT_FALSE(mod.ClaimReward());
    EXPECT_FALSE(mod.SaveToSlot());
    EXPECT_FALSE(mod.SaveProgress());

    // RespawnHero restores full health & stamina at spawn while keeping quest progress.
    EXPECT_TRUE(mod.RespawnHero());
    EXPECT_NEAR(mod.GetState().health, 100.0f, 0.001f);
    EXPECT_NEAR(mod.GetStamina(), 100.0f, 0.001f);
    EXPECT_TRUE(mod.GetState().questStage == RPGStarterQuestStage::FindRelic);

    // Pressing R when dead also respawns rather than wiping progress via NewGame.
    mod.DamageHero(100.0f);
    input.HandleMessage(WM_KEYDOWN, 'R', 0);
    input.Update();
    mod.OnUpdate(0.016f);
    input.HandleMessage(WM_KEYUP, 'R', 0);
    input.Update();
    EXPECT_NEAR(mod.GetState().health, 100.0f, 0.001f);
    EXPECT_TRUE(mod.GetState().questStage == RPGStarterQuestStage::FindRelic);

    // Saved slot on disk was NOT overwritten by the dead state.
    EXPECT_TRUE(mod.LoadFromSlot());
    EXPECT_NEAR(mod.GetState().health, 100.0f, 0.001f);
    mod.OnUnload();
}

TEST(Wave2Templates_RPGStarterSaveRefusesOversizedAndMalformedFiles)
{
    ScopedScratchDir scratch("rpg-save-hardening");
    std::filesystem::copy_file(TemplateRoot("RPGStarter") / "Scenes" / "Village.sparkscene",
                               scratch.GetRoot() / "Scenes" / "Village.sparkscene",
                               std::filesystem::copy_options::overwrite_existing);
    std::filesystem::create_directories(scratch.GetRoot() / "Saves");
    const std::filesystem::path slotPath = scratch.GetRoot() / "Saves" / "rpg_slot0.spark_save";

    const auto tryLoadPayload = [&](const std::string& content)
    {
        {
            std::ofstream out(slotPath, std::ios::binary | std::ios::trunc);
            out.write(content.data(), static_cast<std::streamsize>(content.size()));
        }
        World world;
        EngineContext context;
        context.SetWorld(&world);
        RPGStarterModule mod;
        EXPECT_TRUE(mod.OnLoad(&context));
        const bool loaded = mod.LoadFromSlot();
        mod.OnUnload();
        return loaded;
    };

    const std::string validBase = "version=1\nx=1\nz=2\nhealth=90\nenemyHealth=60\ngold=10\nexperience=20\n"
                                  "questStage=1\ndialogueOpen=0\nenemyDefeated=0\nrewardClaimed=0\n"
                                  "heroYaw=0\nwardenYaw=0\nenemyAttackCooldown=0\n";

    // 1. Oversized (> 64 KiB) save must fail closed.
    std::string oversized = validBase;
    oversized.append(70u * 1024u, 'A');
    EXPECT_FALSE(tryLoadPayload(oversized));

    // 2. Negative unsigned field must fail closed.
    EXPECT_FALSE(tryLoadPayload("version=1\nx=1\nz=2\nhealth=90\nenemyHealth=60\ngold=-5\nexperience=20\n"
                                "questStage=1\ndialogueOpen=0\nenemyDefeated=0\nrewardClaimed=0\n"
                                "heroYaw=0\nwardenYaw=0\nenemyAttackCooldown=0\n"));

    // 3. Trailing garbage on numeric field must fail closed.
    EXPECT_FALSE(tryLoadPayload("version=1\nx=1\nz=2\nhealth=90\nenemyHealth=60\ngold=10\nexperience=20xyz\n"
                                "questStage=1\ndialogueOpen=0\nenemyDefeated=0\nrewardClaimed=0\n"
                                "heroYaw=0\nwardenYaw=0\nenemyAttackCooldown=0\n"));

    // 4. Control character inside item= value must fail closed.
    std::string badItem = validBase + "item=Bad";
    badItem.push_back('\x01');
    badItem += "Relic\n";
    EXPECT_FALSE(tryLoadPayload(badItem));
}

TEST(Wave2Templates_RPGStarterSaveClampsCoordinatesAndReconcilesQuestFlags)
{
    ScopedScratchDir scratch("rpg-save-reconcile");
    std::filesystem::copy_file(TemplateRoot("RPGStarter") / "Scenes" / "Village.sparkscene",
                               scratch.GetRoot() / "Scenes" / "Village.sparkscene",
                               std::filesystem::copy_options::overwrite_existing);
    std::filesystem::create_directories(scratch.GetRoot() / "Saves");
    const std::filesystem::path slotPath = scratch.GetRoot() / "Saves" / "rpg_slot0.spark_save";

    // Out-of-bounds x/z + contradictory questStage=DefeatWarden (2) with NO Lost Relic.
    {
        std::ofstream out(slotPath, std::ios::binary | std::ios::trunc);
        out << "version=1\nx=999\nz=-500\nhealth=85\nenemyHealth=60\ngold=15\nexperience=40\n"
               "questStage=2\ndialogueOpen=0\nenemyDefeated=0\nrewardClaimed=0\n"
               "heroYaw=15\nwardenYaw=45\nenemyAttackCooldown=0\n";
    }

    World world;
    EngineContext context;
    context.SetWorld(&world);

    RPGStarterModule mod;
    EXPECT_TRUE(mod.OnLoad(&context));
    EXPECT_TRUE(mod.LoadFromSlot());
    EXPECT_NEAR(mod.GetState().x, 22.0f, 0.001f);
    EXPECT_NEAR(mod.GetState().z, -22.0f, 0.001f);
    EXPECT_TRUE(mod.GetState().questStage == RPGStarterQuestStage::FindRelic);
    mod.OnUnload();

    // Contradictory questStage=Complete (4) with living warden and Lost Relic -> reconciles to DefeatWarden.
    {
        std::ofstream out(slotPath, std::ios::binary | std::ios::trunc);
        out << "version=1\nx=0\nz=0\nhealth=100\nenemyHealth=40\ngold=0\nexperience=0\n"
               "questStage=4\ndialogueOpen=0\nenemyDefeated=0\nrewardClaimed=0\n"
               "heroYaw=0\nwardenYaw=0\nenemyAttackCooldown=0\nitem=Lost Relic\n";
    }

    RPGStarterModule mod2;
    EXPECT_TRUE(mod2.OnLoad(&context));
    EXPECT_TRUE(mod2.LoadFromSlot());
    EXPECT_TRUE(mod2.GetState().questStage == RPGStarterQuestStage::DefeatWarden);
    EXPECT_TRUE(mod2.HasItem("Lost Relic"));
    mod2.OnUnload();
}

TEST(Wave2Templates_RPGStarterSaveServiceIntegration)
{
    ScopedScratchDir scratch("rpg-save-service");
    std::filesystem::copy_file(TemplateRoot("RPGStarter") / "Scenes" / "Village.sparkscene",
                               scratch.GetRoot() / "Scenes" / "Village.sparkscene",
                               std::filesystem::copy_options::overwrite_existing);

    MockSaveService saveService;
    {
        World world;
        SaveServiceContext context(&saveService);
        context.SetWorld(&world);

        RPGStarterModule mod;
        EXPECT_TRUE(mod.OnLoad(&context));
        mod.TalkToElder();
        mod.CloseDialogue();
        EXPECT_TRUE(mod.PickUpRelic());
        EXPECT_TRUE(mod.SaveToSlot());
        EXPECT_EQ(saveService.saveCount, static_cast<uint32_t>(1));
        EXPECT_TRUE(mod.HasDiskSave());
        mod.OnUnload();
    }

    // Second instance restores from ISaveService rather than raw file fallback.
    {
        World world;
        SaveServiceContext context(&saveService);
        context.SetWorld(&world);

        RPGStarterModule mod;
        EXPECT_TRUE(mod.OnLoad(&context));
        EXPECT_TRUE(mod.HasDiskSave());
        EXPECT_TRUE(mod.LoadFromSlot());
        EXPECT_EQ(saveService.loadCount, static_cast<uint32_t>(1));
        EXPECT_TRUE(mod.HasItem("Lost Relic"));
        EXPECT_TRUE(mod.GetState().questStage == RPGStarterQuestStage::DefeatWarden);
        mod.OnUnload();
    }

    // Corrupted customState in ISaveService is rejected by the validator.
    saveService.InjectCorruptSlot("rpg_slot0", {{"version", "1"}, {"gold", "-99"}});
    {
        World world;
        SaveServiceContext context(&saveService);
        context.SetWorld(&world);

        RPGStarterModule mod;
        EXPECT_TRUE(mod.OnLoad(&context));
        EXPECT_FALSE(mod.LoadFromSlot());
        mod.OnUnload();
    }
}

TEST(Wave2Templates_MMOStarterHudAndControlsLegend)
{
    ScopedWorkingDir wd(TemplateRoot("MMOStarter"));
    World world;
    InputManager input;
    EngineContext context;
    context.SetWorld(&world);
    context.SetInput(&input);

    MMOStarterModule mod;
    EXPECT_TRUE(mod.OnLoad(&context));
    EXPECT_TRUE(mod.SubmitChat("Zone online"));
    EXPECT_TRUE(mod.AdvanceCapture(1.0f));

    const std::string summary = mod.FormatHudSummary();
    EXPECT_TRUE(summary.find("Frontier-01") != std::string::npos);
    EXPECT_TRUE(summary.find("Online: 2") != std::string::npos);
    EXPECT_TRUE(summary.find("Replication:") != std::string::npos);
    EXPECT_TRUE(summary.find("MP:") != std::string::npos);
    EXPECT_TRUE(summary.find("Chat: 1") != std::string::npos);

    const bool initialLegend = mod.IsControlsLegendVisible();
    PressAndReleaseF1(input, mod);
    EXPECT_EQ(mod.IsControlsLegendVisible(), !initialLegend);
    PressAndReleaseF1(input, mod);
    EXPECT_EQ(mod.IsControlsLegendVisible(), initialLegend);

    mod.OnImGui();
    EXPECT_EQ(mod.GetChatLog().size(), static_cast<size_t>(1));
    mod.OnUnload();
}

TEST(Wave2Templates_RPGStarterHudAndControlsLegend)
{
    ScopedScratchDir scratch("rpg-hud");
    std::filesystem::copy_file(TemplateRoot("RPGStarter") / "Scenes" / "Village.sparkscene",
                               scratch.GetRoot() / "Scenes" / "Village.sparkscene",
                               std::filesystem::copy_options::overwrite_existing);

    World world;
    InputManager input;
    EngineContext context;
    context.SetWorld(&world);
    context.SetInput(&input);

    RPGStarterModule mod;
    EXPECT_TRUE(mod.OnLoad(&context));
    mod.TalkToElder();

    const std::string summary = mod.FormatHudSummary();
    EXPECT_TRUE(summary.find("Lv.1") != std::string::npos);
    EXPECT_TRUE(summary.find("Gold:0") != std::string::npos);
    EXPECT_TRUE(summary.find("Stamina:") != std::string::npos);
    EXPECT_TRUE(summary.find("RecoverRelic") != std::string::npos);
    EXPECT_TRUE(summary.find("Dialogue: Open") != std::string::npos);

    const bool initialLegend = mod.IsControlsLegendVisible();
    PressAndReleaseF1(input, mod);
    EXPECT_EQ(mod.IsControlsLegendVisible(), !initialLegend);
    mod.OnImGui();
    EXPECT_TRUE(mod.GetState().dialogueOpen);
    mod.OnUnload();
}

TEST(Wave2Templates_MultiplayerArenaHudAndControlsLegend)
{
    ScopedWorkingDir wd(TemplateRoot("MultiplayerArena"));
    World world;
    InputManager input;
    EngineContext context;
    context.SetWorld(&world);
    context.SetInput(&input);

    MultiplayerArenaModule mod;
    EXPECT_TRUE(mod.OnLoad(&context));
    EXPECT_TRUE(mod.FormatHudSummary().find("Phase: Warmup") != std::string::npos);

    mod.OnUpdate(0.1f);
    EXPECT_TRUE(mod.FormatHudSummary().find("Phase: Countdown") != std::string::npos);
    mod.OnUpdate(5.0f);
    const std::string activeSummary = mod.FormatHudSummary();
    EXPECT_TRUE(activeSummary.find("Phase: Active") != std::string::npos);
    EXPECT_TRUE(activeSummary.find("Cyan") != std::string::npos);
    EXPECT_TRUE(activeSummary.find("Magenta") != std::string::npos);
    EXPECT_TRUE(activeSummary.find("Ammo:") != std::string::npos);
    EXPECT_TRUE(activeSummary.find("Respawn:") != std::string::npos);

    const bool initialLegend = mod.IsControlsLegendVisible();
    PressAndReleaseF1(input, mod);
    EXPECT_EQ(mod.IsControlsLegendVisible(), !initialLegend);
    mod.OnImGui();
    EXPECT_EQ(static_cast<int>(mod.GetMatchState().phase), static_cast<int>(MatchPhase::InProgress));
    mod.OnUnload();
}

TEST(Wave2Templates_PlatformerAndThirdPersonHudsAndControlsLegend)
{
    {
        ScopedWorkingDir wd(TemplateRoot("PlatformerKit"));
        World world;
        InputManager input;
        EngineContext context;
        context.SetWorld(&world);
        context.SetInput(&input);

        PlatformerKitModule mod;
        EXPECT_TRUE(mod.OnLoad(&context));
        EXPECT_TRUE(mod.CollectCoin(0));
        const std::string summary = mod.FormatHudSummary();
        EXPECT_TRUE(summary.find("Coins: 1/3") != std::string::npos);
        EXPECT_TRUE(summary.find("Lives: 3") != std::string::npos);
        EXPECT_TRUE(summary.find("Checkpoint:") != std::string::npos);
        EXPECT_TRUE(summary.find("Jump:") != std::string::npos);
        EXPECT_TRUE(summary.find("Goal:") != std::string::npos);

        const bool initialLegend = mod.IsControlsLegendVisible();
        PressAndReleaseF1(input, mod);
        EXPECT_EQ(mod.IsControlsLegendVisible(), !initialLegend);
        mod.OnImGui();
        EXPECT_EQ(mod.GetState().coins, static_cast<uint32_t>(1));
        mod.OnUnload();
    }

    {
        ScopedWorkingDir wd(TemplateRoot("ThirdPersonStarter"));
        World world;
        InputManager input;
        EngineContext context;
        context.SetWorld(&world);
        context.SetInput(&input);

        ThirdPersonStarterModule mod;
        EXPECT_TRUE(mod.OnLoad(&context));
        const std::string summary = mod.FormatHudSummary();
        EXPECT_TRUE(summary.find("Pickups: 0/1") != std::string::npos);
        EXPECT_TRUE(summary.find("Goal Beacon:") != std::string::npos);
        EXPECT_TRUE(summary.find("Orbit:") != std::string::npos);
        EXPECT_TRUE(summary.find("Move:") != std::string::npos);

        const bool initialLegend = mod.IsControlsLegendVisible();
        PressAndReleaseF1(input, mod);
        EXPECT_EQ(mod.IsControlsLegendVisible(), !initialLegend);
        mod.OnImGui();
        EXPECT_FALSE(mod.GetState().goalReached);
        mod.OnUnload();
    }
}

TEST(Wave2Templates_TopDownHudAndControlsLegend)
{
    ScopedWorkingDir wd(TemplateRoot("TopDownStarter"));
    World world;
    InputManager input;
    EngineContext context;
    context.SetWorld(&world);
    context.SetInput(&input);

    TopDownStarterModule mod;
    EXPECT_TRUE(mod.OnLoad(&context));
    EXPECT_TRUE(mod.TryDash());
    EXPECT_TRUE(mod.GetDashCooldown() > 0.0f);

    const std::string summary = mod.FormatHudSummary();
    EXPECT_TRUE(summary.find("Wave: 1") != std::string::npos);
    EXPECT_TRUE(summary.find("Enemies: 1") != std::string::npos);
    EXPECT_TRUE(summary.find("Score:") != std::string::npos);
    EXPECT_TRUE(summary.find("Dash CD:") != std::string::npos);
    EXPECT_TRUE(summary.find("Aim:") != std::string::npos);
    EXPECT_TRUE(summary.find("Fire:") != std::string::npos);

    const bool initialLegend = mod.IsControlsLegendVisible();
    PressAndReleaseF1(input, mod);
    EXPECT_EQ(mod.IsControlsLegendVisible(), !initialLegend);
    mod.OnImGui();
    EXPECT_EQ(mod.GetWaveNumber(), static_cast<uint32_t>(1));
    mod.OnUnload();
}

TEST(Wave2Templates_Blank3DAndEmptyProjectHudsAndControlsLegend)
{
    {
        ScopedWorkingDir wd(TemplateRoot("Blank3D"));
        World world;
        InputManager input;
        EngineContext context;
        context.SetWorld(&world);
        context.SetInput(&input);

        Blank3DModule mod;
        EXPECT_TRUE(mod.OnLoad(&context));
        mod.OnUpdate(1.0f / 60.0f);

        const std::string summary = mod.FormatHudSummary();
        EXPECT_TRUE(summary.find("Frames: 1") != std::string::npos);
        EXPECT_TRUE(summary.find("FPS:") != std::string::npos);
        EXPECT_TRUE(summary.find("Cam:") != std::string::npos);

        const bool initialLegend = mod.IsControlsLegendVisible();
        PressAndReleaseF1(input, mod);
        EXPECT_EQ(mod.IsControlsLegendVisible(), !initialLegend);
        mod.OnImGui();
        EXPECT_TRUE(mod.GetFrameCount() >= static_cast<uint64_t>(1));
        mod.OnUnload();
    }

    {
        ScopedWorkingDir wd(TemplateRoot("EmptyProject"));
        World world;
        InputManager input;
        EngineContext context;
        context.SetWorld(&world);
        context.SetInput(&input);

        EmptyProjectModule mod;
        EXPECT_TRUE(mod.OnLoad(&context));
        mod.OnUpdate(1.0f / 60.0f);

        const std::string summary = mod.FormatHudSummary();
        EXPECT_TRUE(summary.find("Frames: 1") != std::string::npos);
        EXPECT_TRUE(summary.find("FPS:") != std::string::npos);
        EXPECT_TRUE(summary.find("Cam:") != std::string::npos);

        // Pausing still allows [F1] controls toggle without incrementing update count.
        mod.OnPause();
        const uint64_t pausedUpdates = mod.GetUpdateCount();
        const bool initialLegend = mod.IsControlsLegendVisible();
        PressAndReleaseF1(input, mod);
        EXPECT_EQ(mod.IsControlsLegendVisible(), !initialLegend);
        EXPECT_EQ(mod.GetUpdateCount(), pausedUpdates);
        mod.OnImGui();
        mod.OnUnload();
    }
}
