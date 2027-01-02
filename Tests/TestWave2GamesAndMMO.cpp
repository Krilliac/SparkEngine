/**
 * @file TestWave2GamesAndMMO.cpp
 * @brief Wave 2 regression tests for SparkGameMMO, SparkGameMMOFPS, SparkGameRacing,
 *        SparkGameRTS, and SparkGamePlatformer security and gameplay fixes.
 */

#include "TestFramework.h"

#include "../GameModules/SparkGameMMO/Source/Account/MMOAccountSystem.h"
#include "../GameModules/SparkGameMMO/Source/Achievement/MMOAchievementSystem.h"
#include "../GameModules/SparkGameMMO/Source/Persistence/MMOCharacterRecord.h"
#include "../GameModules/SparkGameMMO/Source/Persistence/MMOPersistenceSystem.h"
#include "../GameModules/SparkGameMMOFPS/Source/Game/TFMovementModel.h"
#include "../GameModules/SparkGameMMOFPS/Source/Net/TFClientMsgRouting.h"

#ifdef SPARK_TEST_HAS_IMGUI
#include "../GameModules/SparkGameMMO/Source/Character/MMOCharacterSystem.h"
#include "../GameModules/SparkGameMMO/Source/Chat/MMOChatSystem.h"
#include "../GameModules/SparkGameMMO/Source/Inventory/MMOInventorySystem.h"
#include "../GameModules/SparkGameMMO/Source/Trading/MMOTradingSystem.h"
#include "../GameModules/SparkGamePlatformer/Source/Hazard/PlatformerHazardSystem.h"
#include "../GameModules/SparkGameRTS/Source/Building/RTSBuildingSystem.h"
#include "../GameModules/SparkGameRTS/Source/Resource/RTSResourceSystem.h"
#include "../GameModules/SparkGameRTS/Source/Unit/RTSUnitSystem.h"
#include "../GameModules/SparkGameRacing/Source/Core/RacingEngineSystems.h"
#include "../GameModules/SparkGameRacing/Source/Core/RacingRaceFlow.h"
#endif

#ifdef SendMessage
#undef SendMessage
#endif

#include <atomic>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <string>
#include <vector>

namespace
{
    std::atomic<uint64_t> g_wave2MockClockSec{1000000};

    uint64_t Wave2MockClock()
    {
        return g_wave2MockClockSec.load();
    }

    struct ScopedTempFile
    {
        std::filesystem::path path;

        explicit ScopedTempFile(const std::string& stem)
        {
            static std::atomic<uint32_t> counter{0};
            const uint32_t id = ++counter;
            path = std::filesystem::temp_directory_path() / (stem + "_" + std::to_string(id) + ".db");
            std::error_code ec;
            std::filesystem::remove(path, ec);
        }

        ~ScopedTempFile()
        {
            std::error_code ec;
            std::filesystem::remove(path, ec);
        }
    };
} // namespace

// =============================================================================
// S1-HIGH-11: MMOAccountSystem lockout expiry & session idle refresh
// =============================================================================

#ifdef SPARK_TEST_MMO_AUTH_VERIFIER
TEST(Wave2GamesMMO_AccountLockoutExpiresWhenNeverLoggedIn)
{
    g_wave2MockClockSec.store(1000000);

    MMO::MMOAccountSystem accounts;
    ASSERT_TRUE(accounts.Initialize(nullptr));
    accounts.SetTimestampProvider(&Wave2MockClock);

    const auto reg = accounts.Register("NeverLoggedInUser", "SecretPass123!");
    ASSERT_TRUE(reg.success);

    // Account has never logged in (lastLogin == 0). Trigger 5 failed logins to lock it.
    for (int i = 0; i < 5; ++i)
    {
        const auto bad = accounts.Login("NeverLoggedInUser", "WrongPassword!");
        EXPECT_FALSE(bad.success);
    }

    const auto lockedAcct = accounts.GetAccount(reg.accountId);
    ASSERT_TRUE(lockedAcct.has_value());
    EXPECT_EQ(lockedAcct->lastLogin, 0u);
    EXPECT_EQ(static_cast<int>(lockedAcct->status), static_cast<int>(MMO::AccountStatus::Locked));
    EXPECT_EQ(lockedAcct->lockoutExpiry, 1000900u);

    // Still locked 1 second before lockout expiry even after cleanup sweep.
    g_wave2MockClockSec.store(1000899);
    accounts.Update(65.0f);
    const auto stillLocked = accounts.Login("NeverLoggedInUser", "SecretPass123!");
    EXPECT_FALSE(stillLocked.success);

    // Past the 15-minute lockout duration: auto-unlocks even though lastLogin was 0.
    g_wave2MockClockSec.store(1000900);
    accounts.Update(65.0f);
    const auto unlockedAcct = accounts.GetAccount(reg.accountId);
    ASSERT_TRUE(unlockedAcct.has_value());
    EXPECT_EQ(static_cast<int>(unlockedAcct->status), static_cast<int>(MMO::AccountStatus::Active));
    EXPECT_EQ(unlockedAcct->failedLoginAttempts, 0);
    EXPECT_EQ(unlockedAcct->lockoutExpiry, 0u);

    const auto okLogin = accounts.Login("NeverLoggedInUser", "SecretPass123!");
    EXPECT_TRUE(okLogin.success);
    accounts.Shutdown();
}

TEST(Wave2GamesMMO_AccountValidateSessionRefreshesIdleActivity)
{
    g_wave2MockClockSec.store(2000000);

    MMO::MMOAccountSystem accounts;
    ASSERT_TRUE(accounts.Initialize(nullptr));
    accounts.SetTimestampProvider(&Wave2MockClock);

    const auto reg = accounts.Register("ActiveSessionUser", "ValidPass123!");
    ASSERT_TRUE(reg.success);
    const auto login = accounts.Login("ActiveSessionUser", "ValidPass123!");
    ASSERT_TRUE(login.success);
    ASSERT_FALSE(login.sessionToken.empty());

    // Advance 1000s (< 1800s timeout) and validate — must refresh lastActivity.
    g_wave2MockClockSec.store(2001000);
    EXPECT_TRUE(accounts.ValidateSession(login.sessionToken));
    const auto refreshed = accounts.GetSession(login.sessionToken);
    ASSERT_TRUE(refreshed.has_value());
    EXPECT_EQ(refreshed->lastActivity, 2001000u);

    // Advance to 2200s after login (1200s since lastActivity < 1800s): session must stay alive.
    g_wave2MockClockSec.store(2002200);
    accounts.Update(65.0f);
    EXPECT_TRUE(accounts.ValidateSession(login.sessionToken));

    // Now go idle for > 1800s: ValidateSession rejects and cleanup removes it.
    g_wave2MockClockSec.store(2004100);
    EXPECT_FALSE(accounts.ValidateSession(login.sessionToken));
    accounts.Update(65.0f);
    EXPECT_FALSE(accounts.GetSession(login.sessionToken).has_value());
    accounts.Shutdown();
}
#endif

// =============================================================================
// S1-HIGH-12: MMOCharacterRecord validation & single-unquote decoding
// =============================================================================

TEST(Wave2GamesMMO_CharacterRecordRejectsControlCharsAndEdgeQuotes)
{
    MMO::CharacterRecordFields fields;
    fields.accountId = 7;

    // Control characters, pipes, leading/trailing apostrophes, and doubled apostrophes are rejected.
    for (const std::string badName :
         {std::string("Bad|Name"), std::string("Bad\nName"), std::string("Bad\rName"), std::string("\x1b[31mRed"),
          std::string("Del\177Char"), std::string("'Quoted'"), std::string("Lead'"), std::string("Double''Quote")})
    {
        fields.name = badName;
        EXPECT_FALSE(MMO::EncodeCharacterRecord(fields).has_value());
    }

    // Ordinary interior apostrophe round-trips cleanly without double-unquote corruption.
    fields.name = "O'Brien";
    const auto encoded = MMO::EncodeCharacterRecord(fields);
    ASSERT_TRUE(encoded.has_value());
    MMO::CharacterRecordFields decoded;
    ASSERT_TRUE(MMO::DecodeCharacterRecord(*encoded, decoded));
    EXPECT_EQ(decoded.name, std::string("O'Brien"));

    // A whole-row quoted legacy row whose decoded name would be quoted ('Admin') is rejected
    // rather than silently stripped a second time.
    const std::string doubleQuotedPayload = "'''Admin'''|7|1|0|1|0|1|0|0|100|100|50|50|0|0";
    EXPECT_FALSE(MMO::DecodeCharacterRecord(doubleQuotedPayload, decoded));
}

// =============================================================================
// S1-MED-04: Reloaded MMO achievement state can progress & complete new achievements
// =============================================================================

TEST(Wave2GamesMMO_AchievementProgressRehydratesAfterLoad)
{
    ScopedTempFile tempDb("wave2_mmo_ach");
    MMO::MMOPersistenceSystem persistence;
    ASSERT_TRUE(persistence.Initialize(nullptr, tempDb.path.string()));

    MMO::CharacterSaveData save;
    save.characterId = persistence.AllocateCharacterId();
    ASSERT_TRUE(save.characterId > 0u);
    save.accountId = 10;
    save.name = "Achiever";
    save.achievementState.completedIds.insert(1);
    save.achievementState.stats["kills_total"] = 5;
    ASSERT_TRUE(persistence.SaveCharacterSync(save));

    MMO::CharacterSaveData loaded;
    ASSERT_TRUE(persistence.LoadCharacter(save.characterId, loaded));
    EXPECT_TRUE(loaded.achievementState.completedIds.contains(1));
    EXPECT_EQ(loaded.achievementState.stats["kills_total"], 5);
    EXPECT_FALSE(loaded.achievementState.progress.empty());

    // An uncompleted achievement missing from loaded.progress must still evaluate and trigger.
    MMO::AchievementDef def;
    def.id = 2;
    def.name = "Slayer";
    def.criteria.push_back({"Defeat 6 foes", "kills_total", 6});
    def.reward.points = 25;

    EXPECT_FALSE(MMO::MMOAchievementSystem::EvaluateAchievementProgress(loaded.achievementState, def));
    loaded.achievementState.stats["kills_total"] = 6;
    EXPECT_TRUE(MMO::MMOAchievementSystem::EvaluateAchievementProgress(loaded.achievementState, def));

    persistence.Shutdown();
}

// =============================================================================
// S1-MED-02, AU-HIGH-35, S1-MED-01: TERRAFRONT input seq, sprint parity, loopback
// =============================================================================

TEST(Wave2GamesMMO_TFInputSequenceGateRejectsZeroDupAndHandlesWrap)
{
    EXPECT_FALSE(Terrafront::IsNewerInputSequence(0, 0));
    EXPECT_FALSE(Terrafront::IsNewerInputSequence(0, 10));
    EXPECT_TRUE(Terrafront::IsNewerInputSequence(1, 0));
    EXPECT_FALSE(Terrafront::IsNewerInputSequence(1, 1));
    EXPECT_FALSE(Terrafront::IsNewerInputSequence(4, 5));
    EXPECT_TRUE(Terrafront::IsNewerInputSequence(6, 5));

    // UINT32_MAX -> 1 wraparound must be accepted; pre-wrap sequence after wrap must be rejected.
    constexpr uint32_t kMax = (std::numeric_limits<uint32_t>::max)();
    EXPECT_TRUE(Terrafront::IsNewerInputSequence(kMax, kMax - 1));
    EXPECT_FALSE(Terrafront::IsNewerInputSequence(kMax, kMax));
    EXPECT_TRUE(Terrafront::IsNewerInputSequence(1, kMax));
    EXPECT_FALSE(Terrafront::IsNewerInputSequence(kMax, 1));
}

TEST(Wave2GamesMMO_TFSprintParityRequiresForwardInput)
{
    EXPECT_FALSE(Terrafront::TFCanSprint(true, 0.0f));
    EXPECT_FALSE(Terrafront::TFCanSprint(true, -1.0f));
    EXPECT_FALSE(Terrafront::TFCanSprint(false, 1.0f));
    EXPECT_TRUE(Terrafront::TFCanSprint(true, 0.25f));

    // Verify TFMoveStep caps sideways strafing to runSpeed even when Shift is held.
    Terrafront::TFMoveState strafeState{};
    Terrafront::TFMoveInput strafeIn{};
    strafeIn.moveX = 1.0f;
    strafeIn.moveY = 0.0f;
    strafeIn.sprint = Terrafront::TFCanSprint(true, strafeIn.moveY);

    Terrafront::TFMoveState fwdState{};
    Terrafront::TFMoveInput fwdIn{};
    fwdIn.moveX = 0.0f;
    fwdIn.moveY = 1.0f;
    fwdIn.sprint = Terrafront::TFCanSprint(true, fwdIn.moveY);

    constexpr float kRunSpeed = 5.2f;
    constexpr float kSprintSpeed = 7.2f;
    for (int i = 0; i < 30; ++i)
    {
        Terrafront::TFMoveStep(strafeState, strafeIn, kRunSpeed, kSprintSpeed, 1.0f / 60.0f,
                               [](float, float) { return 0.0f; });
        Terrafront::TFMoveStep(fwdState, fwdIn, kRunSpeed, kSprintSpeed, 1.0f / 60.0f,
                               [](float, float) { return 0.0f; });
    }
    const float strafeSpeed = std::hypot(strafeState.vel[0], strafeState.vel[2]);
    const float fwdSpeed = std::hypot(fwdState.vel[0], fwdState.vel[2]);
    EXPECT_NEAR(strafeSpeed, kRunSpeed, 0.05f);
    EXPECT_NEAR(fwdSpeed, kSprintSpeed, 0.05f);
}

TEST(Wave2GamesMMO_TFLoopbackRoutingTableCoversAllGatedMessages)
{
    for (const Terrafront::TFMsg id : Terrafront::kTFEnteredWorldGatedMsgs)
    {
        EXPECT_TRUE(Terrafront::IsServerRoutedClientMsg(id));
    }
    for (const Terrafront::TFMsg id : Terrafront::kTFOnboardingMsgs)
    {
        EXPECT_TRUE(Terrafront::IsServerRoutedClientMsg(id));
    }
    for (const Terrafront::TFMsg id : Terrafront::kTFCredentialMsgs)
    {
        EXPECT_TRUE(Terrafront::IsServerRoutedClientMsg(id));
    }

    // Explicitly pin the 8 gameplay messages previously dropped by RouteLoopback.
    EXPECT_TRUE(Terrafront::IsServerRoutedClientMsg(Terrafront::TFMsg::LoadoutChange));
    EXPECT_TRUE(Terrafront::IsServerRoutedClientMsg(Terrafront::TFMsg::LoadoutExtChange));
    EXPECT_TRUE(Terrafront::IsServerRoutedClientMsg(Terrafront::TFMsg::UnlockRequest));
    EXPECT_TRUE(Terrafront::IsServerRoutedClientMsg(Terrafront::TFMsg::OutfitRequest));
    EXPECT_TRUE(Terrafront::IsServerRoutedClientMsg(Terrafront::TFMsg::AbilityRequest));
    EXPECT_TRUE(Terrafront::IsServerRoutedClientMsg(Terrafront::TFMsg::GrenadeThrow));
    EXPECT_TRUE(Terrafront::IsServerRoutedClientMsg(Terrafront::TFMsg::PingPlace));
    EXPECT_TRUE(Terrafront::IsServerRoutedClientMsg(Terrafront::TFMsg::ContinentHopRequest));

    // Server-to-client replies must never be routed as client requests.
    EXPECT_FALSE(Terrafront::IsServerRoutedClientMsg(Terrafront::TFMsg::WorldWelcome));
    EXPECT_FALSE(Terrafront::IsServerRoutedClientMsg(Terrafront::TFMsg::ContinentIdentity));
    EXPECT_FALSE(Terrafront::IsServerRoutedClientMsg(Terrafront::TFMsg::ContinentHopReply));
    EXPECT_FALSE(Terrafront::IsServerRoutedClientMsg(Terrafront::TFMsg::UnlockReply));
}

#ifdef SPARK_TEST_HAS_IMGUI

// =============================================================================
// S1-HIGH-12: MMOCharacterSystem persists on create & restores on restart
// =============================================================================

TEST(Wave2GamesMMO_CharacterSystemPersistsAndRestoresAcrossRestart)
{
    ScopedTempFile tempDb("wave2_mmo_char_restore");
    uint32_t createdId = 0;

    {
        MMO::MMOPersistenceSystem persistence;
        ASSERT_TRUE(persistence.Initialize(nullptr, tempDb.path.string()));
        MMO::MMOCharacterSystem characters;
        ASSERT_TRUE(characters.Initialize(nullptr));
        characters.SetPersistence(&persistence);

        MMO::CharacterCreateRequest req;
        req.name = "Aldric";
        req.race = MMO::RaceId::Human;
        req.classId = MMO::ClassId::Warrior;
        const auto res = characters.CreateCharacter(77, req);
        ASSERT_TRUE(res.success);
        createdId = res.characterId;

        characters.Shutdown();
        persistence.Shutdown();
    }

    // Reopen persistence and bind a fresh MMOCharacterSystem: Aldric must be restored.
    MMO::MMOPersistenceSystem persistence;
    ASSERT_TRUE(persistence.Initialize(nullptr, tempDb.path.string()));
    MMO::MMOCharacterSystem restored;
    ASSERT_TRUE(restored.Initialize(nullptr));
    restored.SetPersistence(&persistence);

    EXPECT_TRUE(restored.OwnsCharacter(77, createdId));
    EXPECT_FALSE(restored.IsNameAvailable("Aldric"));
    const auto list = restored.GetCharacters(77);
    ASSERT_EQ(list.size(), 1u);
    EXPECT_EQ(list[0].characterId, createdId);
    EXPECT_EQ(list[0].name, std::string("Aldric"));

    restored.Shutdown();
    persistence.Shutdown();
}

// =============================================================================
// S1-HIGH-13: MMOTradingSystem sold-listing eviction & escrow accounting
// =============================================================================

TEST(Wave2GamesMMO_AuctionHousePrunesSoldListingsBeyondCap)
{
    MMO::MMOInventorySystem invSys;
    ASSERT_TRUE(invSys.Initialize(nullptr));
    MMO::MMOTradingSystem trading;
    ASSERT_TRUE(trading.Initialize(nullptr));

    MMO::InventoryData seller;
    seller.maxSlots = 100;
    ASSERT_EQ(invSys.AddItem(seller, 10, 505), 505);

    MMO::InventoryData buyer;
    buyer.maxSlots = 100;
    buyer.currency = 100000;

    // Unbacked legacy CreateListing must refuse Buyout so un-escrowed items can never be minted.
    const uint32_t unbackedId = trading.CreateListing(1, "Seller", 10, 1, 5, 10, MMO::AuctionDuration::Short);
    ASSERT_TRUE(unbackedId > 0u);
    EXPECT_FALSE(trading.Buyout(unbackedId, 2, buyer, invSys));
    EXPECT_TRUE(trading.CancelListing(unbackedId, 1));

    // Complete 505 escrowed listings (> MAX_LISTINGS == 500); sold listings must be pruned instead of wedging.
    for (int i = 0; i < 505; ++i)
    {
        const uint32_t listingId =
            trading.CreateListing(1, "Seller", 10, 1, 5, 10, MMO::AuctionDuration::Short, seller, invSys);
        ASSERT_TRUE(listingId > 0u);
        ASSERT_TRUE(trading.Buyout(listingId, 2, buyer, invSys));
        if ((i % 25) == 0)
        {
            trading.Update(1.0f);
            EXPECT_EQ(trading.GetListingCount(), 0u);
        }
    }
    trading.Update(1.0f);
    EXPECT_EQ(trading.GetListingCount(), 0u);
    EXPECT_EQ(trading.GetPendingCurrency(1), 5050);

    trading.Shutdown();
    invSys.Shutdown();
}

TEST(Wave2GamesMMO_AuctionHouseEscrowCreditsSellerAndRefundsOutbid)
{
    MMO::MMOInventorySystem invSys;
    ASSERT_TRUE(invSys.Initialize(nullptr));
    MMO::MMOTradingSystem trading;
    ASSERT_TRUE(trading.Initialize(nullptr));

    MMO::InventoryData sellerInv;
    sellerInv.currency = 0;
    ASSERT_EQ(invSys.AddItem(sellerInv, 10, 3), 3);

    MMO::InventoryData bidderA;
    bidderA.currency = 100;
    MMO::InventoryData bidderB;
    bidderB.currency = 100;
    MMO::InventoryData buyerC;
    buyerC.currency = 200;

    // Escrow-backed listing removes items from seller inventory immediately.
    const uint32_t listingId =
        trading.CreateListing(1, "Seller", 10, 2, 20, 50, MMO::AuctionDuration::Short, sellerInv, invSys);
    ASSERT_TRUE(listingId > 0u);
    EXPECT_EQ(invSys.CountItem(sellerInv, 10), 1);

    // Bidder A bids 25 (held in escrow).
    ASSERT_TRUE(trading.PlaceBid(listingId, 2, "BidderA", 25, bidderA));
    EXPECT_EQ(bidderA.currency, 75);

    // Bidder B outbids with 35 -> Bidder A is queued for a 25g refund.
    ASSERT_TRUE(trading.PlaceBid(listingId, 3, "BidderB", 35, bidderB));
    EXPECT_EQ(bidderB.currency, 65);
    EXPECT_EQ(trading.GetPendingCurrency(2), 25);

    // Buyer C buys out at 50 -> receives 2 items, Bidder B refunded 35g, Seller credited 50g.
    ASSERT_TRUE(trading.Buyout(listingId, 4, buyerC, invSys));
    EXPECT_EQ(buyerC.currency, 150);
    EXPECT_EQ(invSys.CountItem(buyerC, 10), 2);
    EXPECT_EQ(trading.GetPendingCurrency(3), 35);
    EXPECT_EQ(trading.GetPendingCurrency(1), 50);

    // Claiming pending currency restores conservation of gold.
    EXPECT_EQ(trading.ClaimPendingCurrency(1, sellerInv), 50);
    EXPECT_EQ(trading.ClaimPendingCurrency(2, bidderA), 25);
    EXPECT_EQ(trading.ClaimPendingCurrency(3, bidderB), 35);
    EXPECT_EQ(sellerInv.currency, 50);
    EXPECT_EQ(bidderA.currency, 100);
    EXPECT_EQ(bidderB.currency, 100);
    EXPECT_EQ(buyerC.currency, 150);

    trading.Shutdown();
    invSys.Shutdown();
}

TEST(Wave2GamesMMO_AuctionHouseExpiredListingReturnsItemOrDeliversWinner)
{
    MMO::MMOInventorySystem invSys;
    ASSERT_TRUE(invSys.Initialize(nullptr));
    MMO::MMOTradingSystem trading;
    ASSERT_TRUE(trading.Initialize(nullptr));

    MMO::InventoryData sellerInv;
    ASSERT_EQ(invSys.AddItem(sellerInv, 10, 4), 4);
    MMO::InventoryData bidderInv;
    bidderInv.currency = 100;

    // Listing 1: expires unsold -> returns escrowed items to seller.
    const uint32_t unsoldId =
        trading.CreateListing(1, "Seller", 10, 2, 10, 0, MMO::AuctionDuration::Short, sellerInv, invSys);
    ASSERT_TRUE(unsoldId > 0u);
    // Listing 2: expires with winning bid -> credits seller & queues item for winner.
    const uint32_t wonId =
        trading.CreateListing(1, "Seller", 10, 2, 10, 0, MMO::AuctionDuration::Short, sellerInv, invSys);
    ASSERT_TRUE(wonId > 0u);
    ASSERT_TRUE(trading.PlaceBid(wonId, 2, "Winner", 30, bidderInv));
    EXPECT_EQ(invSys.CountItem(sellerInv, 10), 0);

    // Expire both 12h listings.
    trading.Update(50000.0f);
    EXPECT_EQ(trading.GetListingCount(), 0u);

    EXPECT_EQ(trading.ClaimPendingItems(1, sellerInv, invSys), 1u);
    EXPECT_EQ(invSys.CountItem(sellerInv, 10), 2);
    EXPECT_EQ(trading.ClaimPendingCurrency(1, sellerInv), 30);
    EXPECT_EQ(sellerInv.currency, 30);

    EXPECT_EQ(trading.ClaimPendingItems(2, bidderInv, invSys), 1u);
    EXPECT_EQ(invSys.CountItem(bidderInv, 10), 2);

    trading.Shutdown();
    invSys.Shutdown();
}

#ifdef ENABLE_NETWORKING
// =============================================================================
// S1-MED-03: MMOChatWire rejects ANSI escape sequences and control chars
// =============================================================================

TEST(Wave2GamesMMO_ChatWireRejectsAnsiAndControlChars)
{
    const auto cleanBytes = MMO::MMOChatSystem::EncodeWirePayload(MMO::ChatChannel::Global, "Alice", "Hello\tWorld!");
    const auto clean = MMO::MMOChatSystem::DecodeWirePayload(cleanBytes);
    ASSERT_TRUE(clean.has_value());
    EXPECT_EQ(clean->text, std::string("Hello\tWorld!"));

    // ANSI CSI escape sequence in text must be rejected.
    const auto ansiBytes =
        MMO::MMOChatSystem::EncodeWirePayload(MMO::ChatChannel::Global, "Alice", "\x1b[31mSPOOF\x1b[0m");
    EXPECT_FALSE(MMO::MMOChatSystem::DecodeWirePayload(ansiBytes).has_value());
    EXPECT_FALSE(MMO::MMOChatSystem::BuildServerRelayPayload(ansiBytes, "Alice", 42).has_value());

    // Log/UI injection via CR/LF, BEL, and DEL must be rejected in both text and sender.
    const auto crlfBytes = MMO::MMOChatSystem::EncodeWirePayload(MMO::ChatChannel::Area, "Alice", "hi\r\n[GM]: fake");
    EXPECT_FALSE(MMO::MMOChatSystem::DecodeWirePayload(crlfBytes).has_value());

    const auto delSenderBytes = MMO::MMOChatSystem::EncodeWirePayload(MMO::ChatChannel::Area, "Bad\177Name", "hello");
    EXPECT_FALSE(MMO::MMOChatSystem::DecodeWirePayload(delSenderBytes).has_value());
}
#endif

// =============================================================================
// AU-HIGH-36 & S5-MED-01: Racing oil-slick damping & ToggleGhost traversal guard
// =============================================================================

TEST(Wave2GamesMMO_RacingOilSlickDampingIsFrameRateIndependent)
{
    const float scale60 = Racing::ComputeOilSlickVelocityScale(1.0f / 60.0f);
    const float scale120 = Racing::ComputeOilSlickVelocityScale(1.0f / 120.0f);
    const float scale240 = Racing::ComputeOilSlickVelocityScale(1.0f / 240.0f);

    EXPECT_NEAR(scale60, 0.96f, 1e-5f);
    EXPECT_NEAR(scale120 * scale120, scale60, 1e-5f);
    EXPECT_NEAR(scale240 * scale240 * scale240 * scale240, scale60, 1e-5f);
    EXPECT_NEAR(Racing::ComputeOilSlickVelocityScale(0.0f), 1.0f, 1e-6f);
    EXPECT_NEAR(Racing::ComputeOilSlickVelocityScale(-0.1f), 1.0f, 1e-6f);
    EXPECT_NEAR(Racing::ComputeOilSlickVelocityScale(std::numeric_limits<float>::quiet_NaN()), 1.0f, 1e-6f);
}

TEST(Wave2GamesMMO_RacingToggleGhostRejectsPathTraversal)
{
    Racing::RacingEngineSystems engineSystems;
    for (const std::string badTrack : {std::string("../../etc/passwd"), std::string("../secret"),
                                       std::string("sub/track"), std::string("sub\\track"), std::string("")})
    {
        const std::string reply = engineSystems.ToggleGhost(badTrack);
        EXPECT_TRUE(reply.find("Invalid track name") != std::string::npos);
    }
}

// =============================================================================
// AU-MED-38: RTSBuildingSystem skips dead buildings during production & construction
// =============================================================================

TEST(Wave2GamesMMO_RTSDeadBuildingSkipsProductionAndConstruction)
{
    RTS::RTSResourceSystem resources;
    ASSERT_TRUE(resources.Initialize(nullptr));
    resources.InitializePlayer(RTS::RTSFaction::Human);
    resources.AddResources(RTS::RTSFaction::Human, 1000, 1000);
    resources.AddSupply(RTS::RTSFaction::Human, 20);

    RTS::RTSUnitSystem units;
    ASSERT_TRUE(units.Initialize(nullptr));

    RTS::RTSBuildingSystem buildings;
    ASSERT_TRUE(buildings.Initialize(nullptr, &units, &resources));

    const uint32_t barracksId = buildings.PlaceBuilding(RTS::RTSBuildingType::Barracks, RTS::RTSFaction::Human, 0, 0);
    ASSERT_TRUE(barracksId > 0u);
    buildings.Update(100.0f); // Complete construction
    ASSERT_TRUE(buildings.GetBuilding(barracksId) != nullptr);
    ASSERT_TRUE(buildings.GetBuilding(barracksId)->constructionComplete);

    ASSERT_TRUE(buildings.StartProduction(barracksId, RTS::RTSUnitType::Marine));
    const size_t unitsBefore = units.GetUnitCount();

    // Destroy the barracks before production finishes, then step past build time.
    buildings.ApplyDamage(barracksId, 10000.0f);
    ASSERT_FALSE(buildings.StartProduction(barracksId, RTS::RTSUnitType::Marine));
    buildings.Update(100.0f);

    EXPECT_EQ(units.GetUnitCount(), unitsBefore);
    EXPECT_TRUE(buildings.GetBuilding(barracksId) == nullptr);

    buildings.Shutdown();
    units.Shutdown();
    resources.Shutdown();
}

// =============================================================================
// S5-MED-09: PlatformerHazardSystem zero-speed and NaN-speed crushers stay finite
// =============================================================================

TEST(Wave2GamesMMO_PlatformerCrusherZeroAndNaNSpeedSafe)
{
    Platformer::PlatformerHazardSystem hazards;
    ASSERT_TRUE(hazards.Initialize(nullptr));

    Platformer::HazardInstance zeroCrusher{};
    zeroCrusher.type = Platformer::HazardType::Crusher;
    zeroCrusher.posX = 10.0f;
    zeroCrusher.posY = 12.0f;
    zeroCrusher.originY = 12.0f;
    zeroCrusher.crusherEndY = 4.0f;
    zeroCrusher.crusherSpeed = 0.0f;
    const uint32_t zeroId = hazards.AddHazard(zeroCrusher);

    Platformer::HazardInstance nanCrusher = zeroCrusher;
    nanCrusher.posY = 18.0f;
    nanCrusher.originY = 18.0f;
    nanCrusher.crusherSpeed = std::numeric_limits<float>::quiet_NaN();
    const uint32_t nanId = hazards.AddHazard(nanCrusher);

    hazards.Update(0.5f);
    hazards.Update(0.5f);

    bool foundZero = false;
    bool foundNan = false;
    for (const auto& h : hazards.GetHazards())
    {
        EXPECT_TRUE(std::isfinite(h.posY));
        if (h.id == zeroId)
        {
            foundZero = true;
            EXPECT_NEAR(h.posY, 12.0f, 1e-5f);
        }
        else if (h.id == nanId)
        {
            foundNan = true;
            EXPECT_NEAR(h.posY, 18.0f, 1e-5f);
        }
    }
    EXPECT_TRUE(foundZero);
    EXPECT_TRUE(foundNan);

    hazards.Shutdown();
}

#endif // SPARK_TEST_HAS_IMGUI
