#include "TestFramework.h"

#include "../GameModules/SparkGameFPS/Source/Game/Enemy.h"
#include "../GameModules/SparkGameMMO/Source/Achievement/MMOAchievementSystem.h"
#include "../GameModules/SparkGameMMO/Source/Persistence/MMOPersistenceSystem.h"
#include "../GameModules/SparkGameMMO/Source/Reputation/MMOReputationSystem.h"
#include "../GameModules/SparkGameMMOFPS/Source/Net/TFClientMsgRouting.h"
#include "../SparkLauncher/src/LauncherProcess.h"
#include "AssetPipeline/AssetDatabaseText.h"
#include "Panels/SelectionManager.h"
#include "UIDesigner/UIDesignerSystem.h"

#ifdef SPARK_TEST_HAS_IMGUI
#include "../GameModules/SparkGameARPG/Source/Combat/ARPGCombatSystem.h"
#include "../GameModules/SparkGameARPG/Source/Demo/ARPGDemoEncounter.h"
#include "../GameModules/SparkGameARPG/Source/Dungeon/ARPGDungeonSystem.h"
#include "../GameModules/SparkGameARPG/Source/Hero/ARPGHeroSystem.h"
#include "../GameModules/SparkGameARPG/Source/Loot/ARPGLootSystem.h"
#include "../GameModules/SparkGameARPG/Source/Monster/ARPGMonsterSystem.h"
#include "../GameModules/SparkGameARPG/Source/Skill/ARPGSkillSystem.h"
#include "../GameModules/SparkGameMMO/Source/Chat/MMOChatSystem.h"
#include "../GameModules/SparkGameMMO/Source/Guild/MMOGuildSystem.h"
#include "../GameModules/SparkGameMMO/Source/Inventory/MMOInventorySystem.h"
#include "../GameModules/SparkGameOpenWorld/Source/Player/OWPlayerSystem.h"
#include "../GameModules/SparkGamePlatformer/Source/Collectible/PlatformerCollectibleSystem.h"
#include "../GameModules/SparkGamePlatformer/Source/Hazard/PlatformerHazardSystem.h"
#include "../GameModules/SparkGameRPG/Source/Character/RPGCharacterSystem.h"
#include "../GameModules/SparkGameRPG/Source/Combat/RPGCombatSystem.h"
#include "../GameModules/SparkGameRPG/Source/Gameplay/RPGDemoSession.h"
#include "../GameModules/SparkGameRPG/Source/Inventory/RPGInventorySystem.h"
#include "../GameModules/SparkGameRPG/Source/NPC/RPGNPCSystem.h"
#include "../GameModules/SparkGameRPG/Source/World/RPGWorldSetup.h"
#include "Engine/Gameplay/QuestSystem.h"
#include "../GameModules/SparkGameRTS/Source/Building/RTSBuildingSystem.h"
#include "../GameModules/SparkGameRTS/Source/Resource/RTSResourceSystem.h"
#include "../GameModules/SparkGameRTS/Source/Unit/RTSUnitSystem.h"
#include "../GameModules/SparkGameRacing/Source/Core/RacingEngineSystems.h"
#include "../GameModules/SparkGameRacing/Source/Core/RacingRaceFlow.h"
#include "../GameModules/SparkGameRacing/Source/HUD/RacingHUDSystem.h"
#include "AssetPipeline/AdvancedAssetPipeline.h"
#include "Terrain/TerrainData.h"
#include "../GameModules/SparkGameMMOFPS/Source/UI/TFUiCommon.h"
#include "ModuleImGuiTestFrame.h"
#endif

#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>

namespace
{
    struct Wave3File
    {
        explicit Wave3File(const char* extension)
        {
            static std::atomic<unsigned> sequence{0};
            const auto tick = std::chrono::steady_clock::now().time_since_epoch().count();
            path = std::filesystem::temp_directory_path() /
                   ("spark_wave3_" + std::to_string(tick) + "_" + std::to_string(++sequence) + extension);
        }

        ~Wave3File()
        {
            std::error_code ec;
            std::filesystem::remove(path, ec);
        }

        std::filesystem::path path;
    };

    constexpr int MaxInt = std::numeric_limits<int>::max();
    constexpr int MinInt = std::numeric_limits<int>::min();
} // namespace

TEST(Wave3GamesEditor_PatrolTargetSurvivesShrinkingAndEmptyRoutes)
{
    std::vector<DirectX::XMFLOAT3> route{{1, 2, 3}, {4, 5, 6}, {7, 8, 9}, {10, 11, 12}};
    size_t index = 3;
    EXPECT_TRUE(FPS::PatrolTarget(route, index) == &route[3]);
    route.resize(2);
    EXPECT_TRUE(FPS::PatrolTarget(route, index) == &route[1]);
    EXPECT_EQ(index, size_t{1});
    route.clear();
    EXPECT_TRUE(FPS::PatrolTarget(route, index) == nullptr);
}

TEST(Wave3GamesEditor_InputWrapAndAdmissionTable)
{
    using namespace Terrafront;
    for (const auto id : kTFEnteredWorldGatedMsgs)
    {
        EXPECT_TRUE(IsEnteredWorldGatedMsg(id));
        EXPECT_TRUE(IsServerRoutedClientMsg(id));
    }
    EXPECT_FALSE(IsServerRoutedClientMsg(TFMsg::ContinentHopReply));
    EXPECT_FALSE(IsNewerInputSequence(0, UINT32_MAX));
    EXPECT_TRUE(IsNewerInputSequence(1, UINT32_MAX));
    EXPECT_FALSE(IsNewerInputSequence(UINT32_MAX, 1));
    EXPECT_FALSE(IsNewerInputSequence(1, 1));
}

TEST(Wave3GamesEditor_ReputationSaturatesInBothDirections)
{
    MMO::MMOReputationSystem system;
    MMO::FactionDef def;
    def.id = 101;
    def.allies.emplace_back(102, 1.0f);
    def.enemies.emplace_back(103, 1.0f);
    system.RegisterFaction(def);
    MMO::ReputationState state;
    for (int i = 0; i < 2; ++i)
        system.AddReputation(state, 101, MaxInt);
    EXPECT_EQ(state.GetRep(101), MaxInt);
    EXPECT_EQ(state.GetRep(102), MaxInt);
    EXPECT_EQ(state.GetRep(103), MinInt);
    for (int i = 0; i < 2; ++i)
        system.AddReputation(state, 101, MinInt);
    EXPECT_EQ(state.GetRep(101), MinInt);
    EXPECT_EQ(state.GetRep(102), MinInt);
    EXPECT_EQ(state.GetRep(103), MaxInt);
}

TEST(Wave3GamesEditor_ReputationSpilloverClampsBeforeConversion)
{
    MMO::MMOReputationSystem system;
    MMO::FactionDef def;
    def.id = 1;
    def.allies = {{2, std::numeric_limits<float>::max()}, {3, std::numeric_limits<float>::quiet_NaN()}};
    def.enemies = {{4, 0.5f}};
    system.RegisterFaction(def);
    MMO::ReputationState state;
    system.AddReputation(state, 1, 5);
    EXPECT_EQ(state.GetRep(2), MaxInt);
    EXPECT_EQ(state.GetRep(3), 0);
    EXPECT_EQ(state.GetRep(4), -2);
}

TEST(Wave3GamesEditor_ReloadRebuildsTitlesPointsAndNextAchievement)
{
    Wave3File db(".db");
    MMO::MMOPersistenceSystem persistence;
    ASSERT_TRUE(persistence.Initialize(nullptr, db.path.string()));
    MMO::CharacterSaveData saved;
    saved.characterId = persistence.AllocateCharacterId();
    saved.accountId = 17;
    saved.name = "Ranger";
    saved.achievementState.completedIds.insert(1);
    saved.achievementState.stats["kills_total"] = 7;
    ASSERT_TRUE(persistence.SaveCharacterSync(saved));
    MMO::CharacterSaveData loaded;
    ASSERT_TRUE(persistence.LoadCharacter(saved.characterId, loaded));
    persistence.Shutdown();

    MMO::MMOAchievementSystem system;
    MMO::AchievementDef first;
    first.id = 1;
    first.reward.title = "Scout";
    first.reward.points = 15;
    first.criteria.push_back({"First kill", "kills_total", 1});
    system.RegisterAchievement(first);
    auto next = first;
    next.id = 2;
    next.criteria.front().requiredCount = 8;
    system.RegisterAchievement(next);
    auto& state = loaded.achievementState;
    state.earnedTitles.push_back("Obsolete");
    state.activeTitle = "Obsolete";
    system.SyncPlayerState(state);
    system.SyncPlayerState(state);
    EXPECT_EQ(state.progress.size(), size_t{2});
    EXPECT_EQ(state.totalPoints, 15);
    EXPECT_EQ(state.activeTitle, std::string("Scout"));
    EXPECT_EQ(state.earnedTitles.size(), size_t{1});
    EXPECT_FALSE(system.EvaluateAchievementProgress(state, first));
    EXPECT_FALSE(system.EvaluateAchievementProgress(state, next));
    ++state.stats["kills_total"];
    EXPECT_TRUE(system.EvaluateAchievementProgress(state, next));
    state.completedIds.insert(next.id);
    system.SyncPlayerState(state);
    EXPECT_EQ(state.totalPoints, 30);
    EXPECT_EQ(state.earnedTitles.size(), size_t{1});
}

TEST(Wave3GamesEditor_ProgressTracksRegressingAndRemovedStats)
{
    MMO::AchievementDef goal;
    goal.id = 55;
    goal.criteria = {{"Hunt", "kills", 3}, {"Explore", "areas", 2}};
    MMO::AchievementState state;
    state.stats = {{"kills", 3}, {"areas", 1}};
    EXPECT_FALSE(MMO::MMOAchievementSystem::EvaluateAchievementProgress(state, goal));
    state.stats.erase("kills");
    state.stats["areas"] = 2;
    EXPECT_FALSE(MMO::MMOAchievementSystem::EvaluateAchievementProgress(state, goal));
    ASSERT_EQ(state.progress.size(), size_t{1});
    ASSERT_EQ(state.progress.front().criteriaProgress.size(), size_t{2});
    EXPECT_EQ(state.progress.front().criteriaProgress.front().current, 0);
    EXPECT_FALSE(state.progress.front().criteriaProgress.front().completed);
}

TEST(Wave3GamesEditor_PurgeRemovesLockedAndDormantGroupMembers)
{
    auto& manager = SparkEditor::SelectionManager::GetInstance();
    manager.Initialize();
    manager.SelectMultiple({22, 33, 44});
    manager.SaveSelectionGroup("old");
    manager.SelectMultiple({11, 22});
    manager.SaveSelectionGroup("new");
    manager.LockEntity(22);
    manager.LockEntity(33);
    manager.PurgeEntity(33);
    manager.PurgeEntity(22);
    manager.PurgeEntity(22);
    EXPECT_FALSE(manager.IsLocked(22));
    EXPECT_FALSE(manager.IsLocked(33));
    EXPECT_EQ(manager.GetSelectionCount(), size_t{1});
    EXPECT_TRUE(manager.GetSelection() == std::vector<SparkEditor::EntityId>{11});
    manager.RestoreSelectionGroup("old");
    EXPECT_TRUE(manager.GetSelection() == std::vector<SparkEditor::EntityId>{44});
    manager.RestoreSelectionGroup("new");
    EXPECT_TRUE(manager.GetSelection() == std::vector<SparkEditor::EntityId>{11});
    manager.Shutdown();
}

TEST(Wave3GamesEditor_RemoveWidgetPrunesDeepBranchOnly)
{
    SparkEditor::UIDesignerSystem designer;
    using Type = SparkEditor::DesignerWidgetType;
    const auto screen = designer.CreateScreen("Game", "HUD");
    const auto parent = designer.AddWidget(screen, Type::Panel, "Parent");
    const auto child = designer.AddWidget(screen, Type::Panel, "Child", parent);
    const auto sibling = designer.AddWidget(screen, Type::Button, "Keep");
    const auto grandchild = designer.AddWidget(screen, Type::Panel, "Nested", child);
    designer.AddWidget(screen, Type::Button, "Action", grandchild);
    designer.AddWidget(screen, Type::Button, "Second branch", parent);
    ASSERT_TRUE(designer.RemoveWidget(screen, parent));
    EXPECT_FALSE(designer.RemoveWidget(screen, grandchild));
    const auto* remaining = designer.GetScreen(screen);
    ASSERT_TRUE(remaining != nullptr);
    ASSERT_EQ(remaining->widgets.size(), size_t{2});
    EXPECT_EQ(remaining->widgets.back().widgetId, sibling);
}

TEST(Wave3GamesEditor_RejectsOversizedNumericFieldsWithoutMutation)
{
    int number = 12;
    float scale = 1.5f;
    const std::string huge(40, '9');
    EXPECT_FALSE(SparkEditor::ParseAssetNumber(huge, number));
    EXPECT_FALSE(SparkEditor::ParseAssetNumber(huge, scale));
    EXPECT_EQ(number, 12);
    EXPECT_EQ(scale, 1.5f);
}

#ifndef _WIN32
TEST(Wave3GamesEditor_DetachedLaunchFailsOnMissingWorkingDirectory)
{
    Wave3File missing(".missing");
    SparkLauncher::LaunchRequest request;
    request.executable = "/bin/true";
    request.workingDirectory = missing.path;
    EXPECT_FALSE(SparkLauncher::LaunchDetached(request).has_value());
}
#endif

#ifdef SPARK_TEST_HAS_IMGUI
TEST(Wave3GamesEditor_HudUsesLiveThemeWithoutOverwritingFactionIdentity)
{
    using namespace Spark::Ui::Sdk;
    using namespace Terrafront;
    SparkUiRuntimeBlock theme;
    theme.size = sizeof(theme);
    SparkTest::ModuleImGuiTestFrame frame;
    const auto faction = TFUi::FactionCol(FactionId::MRA);
    EXPECT_NE(faction, TFUi::FactionCol(FactionId::AUC));
    EXPECT_NE(faction, TFUi::FactionCol(FactionId::HLX));
    EXPECT_EQ(TFUi::Ink(UiRole::Warning), kFallbackWarning);
    auto& warning = theme.colors[static_cast<size_t>(UiRole::Warning)];
    warning = kFallbackSuccess;
    ImGui::GetIO().UserData = &theme;
    EXPECT_EQ(TFUi::Ink(UiRole::Warning), kFallbackSuccess);
    warning = kFallbackError;
    EXPECT_EQ(TFUi::Ink(UiRole::Warning), kFallbackError);
    const auto faded = TFUi::FadedInk(UiRole::Warning, 0.5f);
    EXPECT_EQ(faded & ~IM_COL32_A_MASK, kFallbackError & ~IM_COL32_A_MASK);
    EXPECT_EQ((faded & IM_COL32_A_MASK) >> IM_COL32_A_SHIFT, 128u);
    EXPECT_EQ(TFUi::FactionCol(FactionId::MRA), faction);
    ImGui::GetIO().UserData = nullptr;
}

TEST(Wave3GamesEditor_GhostRejectsUnsafeTrackBeforeReplayLookup)
{
    Racing::RacingEngineSystems systems;
    for (const auto& track :
         {std::string("../../../"), std::string("a\\..\\race"), std::string("a\0b", 3), std::string(65, 'a')})
        EXPECT_TRUE(systems.ToggleGhost(track).starts_with("Invalid track name"));
    EXPECT_FALSE(systems.ToggleGhost("Arena_01-A").starts_with("Invalid track name"));
}

TEST(Wave3GamesEditor_OilDampingMatchesAt30And144Hz)
{
    const auto velocity = [](int fps)
    {
        float speed = 80.0f;
        for (int frame = 0; frame < fps; ++frame)
            speed *= Racing::ComputeOilSlickVelocityScale(1.0f / fps);
        return speed;
    };
    EXPECT_NEAR(velocity(30), velocity(144), 0.0001f);
    EXPECT_NEAR(velocity(144), 80.0f * std::pow(0.96f, 60.0f), 0.0001f);
}

TEST(Wave3GamesEditor_CrusherRejectsInvalidSpeedsAndKeepsUpdatingOthers)
{
    Platformer::PlatformerHazardSystem hazards;
    ASSERT_TRUE(hazards.Initialize(nullptr));
    Platformer::HazardInstance crusher{};
    crusher.type = Platformer::HazardType::Crusher;
    crusher.originY = crusher.posY = 15.0f;
    crusher.crusherEndY = 3.0f;
    crusher.crusherPauseTime = 0.0f;
    std::vector<uint32_t> invalid;
    for (const float speed :
         {0.0f, -1.0f, std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity()})
    {
        crusher.crusherSpeed = speed;
        invalid.push_back(hazards.AddHazard(crusher));
    }
    crusher.crusherSpeed = 4.0f;
    const auto valid = hazards.AddHazard(crusher);
    hazards.Update(0.5f);
    size_t found = 0;
    bool moved = false;
    for (const auto& hazard : hazards.GetHazards())
    {
        if (std::find(invalid.begin(), invalid.end(), hazard.id) != invalid.end())
        {
            ++found;
            EXPECT_TRUE(std::isfinite(hazard.posY));
            EXPECT_EQ(hazard.posY, 15.0f);
        }
        if (hazard.id == valid)
            moved = hazard.posY < 15.0f;
    }
    EXPECT_EQ(found, invalid.size());
    EXPECT_TRUE(moved);
    hazards.Shutdown();
}

TEST(Wave3GamesEditor_DestroyedBarracksRefundsQueuedSupplyWithoutProducing)
{
    constexpr auto faction = RTS::RTSFaction::Human;
    RTS::RTSResourceSystem economy;
    RTS::RTSUnitSystem units;
    RTS::RTSBuildingSystem buildings;
    ASSERT_TRUE(economy.Initialize(nullptr));
    economy.InitializePlayer(faction);
    economy.AddResources(faction, 2000, 1000);
    ASSERT_TRUE(units.Initialize(nullptr));
    ASSERT_TRUE(buildings.Initialize(nullptr, &units, &economy));
    const auto id = buildings.PlaceBuilding(RTS::RTSBuildingType::Barracks, faction, 0, 0);
    buildings.Update(60.0f);
    const auto* pool = economy.GetPlayerResources(faction);
    ASSERT_TRUE(pool != nullptr);
    const auto free = pool->FreeSupply();
    ASSERT_TRUE(buildings.StartProduction(id, RTS::RTSUnitType::Marine));
    ASSERT_TRUE(buildings.StartProduction(id, RTS::RTSUnitType::Marine));
    EXPECT_TRUE(pool->FreeSupply() < free);
    buildings.ApplyDamage(id, 100000.0f);
    buildings.Update(120.0f);
    EXPECT_EQ(units.GetUnitCount(), size_t{0});
    EXPECT_EQ(pool->FreeSupply(), free);
    EXPECT_TRUE(buildings.GetBuilding(id) == nullptr);
    buildings.Shutdown();
    units.Shutdown();
    economy.Shutdown();
}

TEST(Wave3GamesEditor_GuildDepositsSaturateAndWithdrawExactly)
{
    MMO::MMOGuildSystem guilds;
    const auto id = guilds.CreateGuild("Harbor", "HBR", 1, "Founder");
    ASSERT_TRUE(guilds.DepositCurrency(id, MaxInt));
    ASSERT_TRUE(guilds.DepositCurrency(id, MaxInt));
    EXPECT_FALSE(guilds.DepositCurrency(id, MinInt));
    ASSERT_TRUE(guilds.GetGuild(id) != nullptr);
    EXPECT_EQ(guilds.GetGuild(id)->bankCurrency, MaxInt);
    EXPECT_TRUE(guilds.WithdrawCurrency(id, 1, MaxInt));
    EXPECT_EQ(guilds.GetGuild(id)->bankCurrency, 0);
}

TEST(Wave3GamesEditor_GuildRetainsNewest200OnAppendAndRestore)
{
    MMO::MMOGuildSystem guilds;
    const auto id = guilds.CreateGuild("Harbor", "HBR", 1, "Founder");
    for (unsigned i = 0; i < 105; ++i)
    {
        ASSERT_TRUE(guilds.InviteMember(id, 1, 2, "Guest" + std::to_string(i)));
        ASSERT_TRUE(guilds.LeaveGuild(id, 2));
    }
    auto data = guilds.CaptureGuilds();
    ASSERT_EQ(data.size(), size_t{1});
    ASSERT_EQ(data.front().log.size(), size_t{200});
    EXPECT_EQ(data.front().log.front(), std::string("Guest5 joined"));
    data.front().log.insert(data.front().log.begin(), 20, "expired");
    ASSERT_TRUE(guilds.RestoreGuilds(std::move(data), id + 1, nullptr));
    const auto* restored = guilds.GetGuild(id);
    ASSERT_TRUE(restored != nullptr);
    ASSERT_EQ(restored->log.size(), size_t{200});
    EXPECT_EQ(restored->log.back(), std::string("Guest104 left"));
}

TEST(Wave3GamesEditor_InventorySaturatesCountWithoutLosingStacks)
{
    MMO::MMOInventorySystem inventory;
    MMO::ItemDef token;
    token.id = 100;
    token.weight = 0;
    token.maxStackSize = MaxInt;
    inventory.RegisterItem(token);
    MMO::InventoryData bag;
    EXPECT_EQ(inventory.AddItem(bag, token.id, MaxInt), MaxInt);
    EXPECT_EQ(inventory.AddItem(bag, token.id, 7), 7);
    EXPECT_EQ(inventory.CountItem(bag, token.id), MaxInt);
    EXPECT_EQ(inventory.RemoveItem(bag, token.id, MaxInt), MaxInt);
    EXPECT_EQ(inventory.CountItem(bag, token.id), 7);
    token.maxStackSize = 0;
    inventory.RegisterItem(token);
    EXPECT_EQ(inventory.AddItem(bag, token.id, MaxInt), 0);
}

#ifdef ENABLE_NETWORKING
TEST(Wave3GamesEditor_ChatRejectsControlsAndBidiButPreservesUtf8)
{
    using Chat = MMO::MMOChatSystem;
    const auto accepts = [](const std::string& name, const std::string& text)
    { return Chat::DecodeWirePayload(Chat::EncodeWirePayload(MMO::ChatChannel::Global, name, text)).has_value(); };
    EXPECT_TRUE(accepts("Renée", "旅人\tこんにちは"));
    for (const auto* control : {"\x01", "\xc2\x85", "\xe2\x80\xae", "\xe2\x81\xa7", "\xd8\x9c", "\xc0\x80"})
    {
        EXPECT_FALSE(accepts("Player", control));
        EXPECT_FALSE(accepts(control, "Hello"));
    }
}
#endif

TEST(Wave3GamesEditor_SplatmapOutOfBoundsCannotAliasOtherTexels)
{
    SparkEditor::TerrainData terrain;
    terrain.splatmapResolution = 3;
    terrain.splatmaps.assign(36, 42);
    const auto before = terrain.splatmaps;
    for (const int x : {-1, 3, MinInt, MaxInt})
    {
        terrain.SetSplatmapWeight(x, 1, 2, 99);
        EXPECT_EQ(terrain.GetSplatmapWeight(x, 1, 2), 0);
    }
    terrain.SetSplatmapWeight(1, 1, -1, 99);
    terrain.SetSplatmapWeight(1, 1, 4, 99);
    terrain.SetSplatmapWeight(0, 3, 0, 99);
    EXPECT_TRUE(terrain.splatmaps == before);
    terrain.SetSplatmapWeight(2, 2, 3, 99);
    EXPECT_EQ(terrain.splatmaps.back(), 99);
}

TEST(Wave3GamesEditor_FailedImageLoadsPreserveExistingHeights)
{
    SparkEditor::TerrainHeightmap map;
    map.width = map.height = 2;
    map.heights = {1, 2, 3, 4};
    const auto before = map.heights;
    Wave3File image(".raw");
    std::ofstream(image.path, std::ios::binary).close();
    EXPECT_FALSE(map.LoadFromImage(image.path.string()));
    EXPECT_TRUE(map.heights == before);
    std::ofstream(image.path, std::ios::binary).put('x');
    EXPECT_FALSE(map.LoadFromImage(image.path.string()));
    EXPECT_TRUE(map.heights == before);
}

TEST(Wave3GamesEditor_AssetDatabaseRoundTripsMultilineErrorsAndRejectsInvalidEnums)
{
    Wave3File source(".db");
    Wave3File exported(".db");
    const std::string message = "First error\r\nEND_ASSET\nSecond error\\path\tfile";
    const auto seed = [&](const std::string& type, const std::string& status)
    {
        std::ofstream file(source.path);
        file << "SPARK_ASSET_DATABASE\nVERSION 2\nASSET_COUNT 1\nBEGIN_ASSET\nSOURCE mesh.obj\nTYPE " << type
             << "\nSTATUS " << status << "\nERROR " << SparkEditor::EscapeAssetDatabaseString(message)
             << "\nEND_ASSET\n";
        file.close();
        return file.good();
    };
    SparkEditor::AdvancedAssetPipeline pipeline;
    ASSERT_TRUE(seed("0", "0"));
    ASSERT_TRUE(pipeline.ImportAssetDatabase(source.path.string()));
    ASSERT_TRUE(pipeline.ExportAssetDatabase(exported.path.string()));
    SparkEditor::AdvancedAssetPipeline reloaded;
    ASSERT_TRUE(reloaded.ImportAssetDatabase(exported.path.string()));
    for (const auto& bad : {std::string("-1"), std::string("999999"), std::string(40, '9')})
    {
        ASSERT_TRUE(seed(bad, "0"));
        EXPECT_FALSE(reloaded.ImportAssetDatabase(source.path.string()));
        ASSERT_TRUE(seed("0", bad));
        EXPECT_FALSE(reloaded.ImportAssetDatabase(source.path.string()));
        const auto* metadata = reloaded.GetAssetMetadata("mesh.obj");
        ASSERT_TRUE(metadata != nullptr);
        EXPECT_EQ(metadata->errorMessage, message);
    }
}

TEST(Wave3GamesEditor_LapSummaryUsesRecordedFinalLapAndResets)
{
    Racing::RacingHUDSystem hud;
    Racing::HUDData data;
    data.currentLap = data.totalLaps = 3;
    data.bestLapTime = 42.25f;
    data.lastLapTime = 43.0f;
    hud.SetHUDData(data);
    EXPECT_TRUE(hud.GetHUDData().LapSummary().contains("Split +0.750 s"));
    hud.SetHUDData({});
    EXPECT_FALSE(hud.GetHUDData().LapSummary().contains("Split"));
}

TEST(Wave3GamesEditor_SurvivalTicksRetainRemainderAcrossFrameRates)
{
    OpenWorld::OWPlayerSystem slow;
    OpenWorld::OWPlayerSystem fast;
    ASSERT_TRUE(slow.Initialize(nullptr));
    ASSERT_TRUE(fast.Initialize(nullptr));
    slow.Update(std::numeric_limits<float>::quiet_NaN());
    for (int i = 0; i < 75; ++i)
        slow.Update(1.0f / 30.0f);
    for (int i = 0; i < 360; ++i)
        fast.Update(1.0f / 144.0f);
    EXPECT_NEAR(slow.CaptureSaveState().survivalTickTimer, 0.5f, 1e-5f);
    EXPECT_NEAR(fast.CaptureSaveState().survivalTickTimer, 0.5f, 1e-5f);
    EXPECT_EQ(slow.GetSurvivalState().thirst, fast.GetSurvivalState().thirst);
    slow.Update(0.5f);
    EXPECT_NEAR(slow.GetSurvivalState().hunger, 98.5f, 1e-5f);
    slow.Shutdown();
    fast.Shutdown();
}

TEST(Wave3GamesEditor_OpenWorldSupplyAdviceReflectsRestoredState)
{
    OpenWorld::OWPlayerSystem player;
    ASSERT_TRUE(player.Initialize(nullptr));
    auto save = player.CaptureSaveState();
    save.survival.thirst = 10;
    ASSERT_TRUE(player.RestoreSaveState(save));
    EXPECT_TRUE(player.GetStatusString().contains("Find water"));
    player.Drink(50);
    EXPECT_TRUE(player.GetStatusString().contains("Supplies: Stable"));
    player.Shutdown();
}

TEST(Wave3GamesEditor_LevelPickupsIncludeKeysAndStars)
{
    Platformer::LevelCollectionStats stats;
    stats.totalKeys = 2;
    stats.totalStars = 3;
    stats.collectedKeys = 1;
    stats.collectedStars = 1;
    EXPECT_EQ(stats.Remaining(), 3);
    stats.collectedKeys = 2;
    stats.collectedStars = 3;
    EXPECT_EQ(stats.Remaining(), 0);
}

TEST(Wave3GamesEditor_ARPGBossHasOneTargetAndRestartResetsGoal)
{
    ARPG::ARPGHeroSystem heroes;
    ARPG::ARPGCombatSystem combat;
    ARPG::ARPGLootSystem loot;
    ARPG::ARPGDungeonSystem dungeon;
    ARPG::ARPGSkillSystem skills;
    ARPG::ARPGMonsterSystem monsters;
    heroes.Initialize(nullptr);
    combat.Initialize(nullptr);
    loot.Initialize(nullptr);
    dungeon.Initialize(nullptr);
    skills.Initialize(nullptr, &heroes);
    monsters.Initialize(nullptr);
    ARPG::ARPGDemoEncounter encounter;
    ASSERT_TRUE(encounter.Initialize(&heroes, &combat, &loot, &dungeon, &skills, &monsters));
    EXPECT_EQ(encounter.GetFloorGoal(), ARPG::ARPGDemoEncounter::KillsPerFloor);
    for (int frame = 0; frame < 5000 && dungeon.GetCurrentFloorNumber() < ARPG::ARPGDemoEncounter::RunGoalFloor;
         ++frame)
    {
        ASSERT_TRUE(encounter.UsePrimarySkill() || encounter.BasicAttack());
        skills.Update(0.25f);
        encounter.Update();
    }
    EXPECT_EQ(encounter.GetFloorGoal(), 1u);
    EXPECT_TRUE(encounter.GetStatusString().contains("(0/1)"));
    encounter.Restart();
    EXPECT_TRUE(encounter.GetStatusString().contains("(0/3)"));
    encounter.Shutdown();
    monsters.Shutdown();
    skills.Shutdown();
    dungeon.Shutdown();
    loot.Shutdown();
    combat.Shutdown();
    heroes.Shutdown();
}

TEST(Wave3GamesEditor_RPGObjectiveUsesLiveQuestProgress)
{
    auto& quests = Spark::Gameplay::QuestSystem::GetInstance();
    quests.Initialize();
    Spark::Gameplay::QuestDefinition quest;
    quest.questId = 1;
    quest.name = "Scout";
    quest.objectives.push_back({"Reach the forest", Spark::Gameplay::QuestObjective::Type::Reach, 2, 1, 0});
    quests.RegisterQuest(quest);
    RPG::RPGCharacterSystem characters;
    RPG::RPGCombatSystem combat;
    RPG::RPGInventorySystem inventory;
    RPG::RPGNPCSystem npcs;
    RPG::RPGWorldSetup world;
    characters.Initialize(nullptr);
    combat.Initialize(nullptr);
    inventory.Initialize(nullptr);
    npcs.Initialize(nullptr);
    world.Initialize(nullptr);
    RPG::RPGDemoSession session;
    EXPECT_TRUE(session.Initialize(&characters, &combat, &inventory, &npcs, &world));
    EXPECT_TRUE(session.GetStatusString().contains("Objective: Scout - Reach the forest (0/1)"));
    session.Travel(2);
    EXPECT_FALSE(session.GetObjectiveSummary().contains("(0/1)"));
    session.Shutdown();
    world.Shutdown();
    npcs.Shutdown();
    inventory.Shutdown();
    combat.Shutdown();
    characters.Shutdown();
    quests.Shutdown();
}
#endif
