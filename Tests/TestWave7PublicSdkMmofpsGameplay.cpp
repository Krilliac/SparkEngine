/** @file TestWave7PublicSdkMmofpsGameplay.cpp
 * SDK cutover regression coverage over production translation units linked by Tests/CMakeLists.txt.
 */
#include "TestFramework.h"
#include "Game/TFServerValidation.h"
#include "Game/TFSecondaryMotion.h"
#include "Game/TFLanDiscovery.h"
#include "Game/TFSocialSystem.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <regex>
#include <sstream>

namespace
{
    using namespace Terrafront;
    using DirectX::XMFLOAT3;
    namespace fs = std::filesystem;

    fs::path Wave7Root()
    {
#ifdef SPARK_TEST_SOURCE_DIR
        return fs::path(SPARK_TEST_SOURCE_DIR);
#else
        return fs::path(__FILE__).parent_path().parent_path();
#endif
    }

    std::string Wave7Read(const fs::path& path)
    {
        std::ifstream input(path, std::ios::binary);
        EXPECT_TRUE(input.is_open());
        std::ostringstream text;
        text << input.rdbuf();
        return text.str();
    }

    struct Wave7Player
    {
        PlayerId id;
        explicit Wave7Player(PlayerId value) : id(value) { TFServerValidation::Get().ClearPlayer(id); }
        ~Wave7Player() { TFServerValidation::Get().ClearPlayer(id); }
    };

    XMFLOAT3 Wave7Tip(const TFPendulumChain& chain)
    {
        XMFLOAT3 a{}, b{};
        chain.GetLinkEndpoints(chain.LinkCount() - 1, a, b);
        return b;
    }

    // Authoritative wire specification: Game/TFLanDiscovery.h, TF_LanBeacon
    // (packed 68 bytes, TFLB magic, version 1, host-order nonzero gamePort).
    TF_LanBeacon Wave7Beacon()
    {
        TF_LanBeacon beacon{};
        beacon.magic = kTFLanBeaconMagic;
        beacon.version = kTFLanBeaconVersion;
        beacon.gamePort = 27020;
        std::memcpy(beacon.serverName, "Lan Server", sizeof("Lan Server"));
        return beacon;
    }
} // namespace

TEST(Wave7PublicSdkMmofpsGameplay_FireOriginAcceptsExactDistance)
{
    Wave7Player player(970001);
    const float trusted[3]{10, 20, 30}, claimed[3]{13, 24, 30};
    EXPECT_TRUE(TFServerValidation::Get().CheckFireOrigin(player.id, claimed, trusted, 5));
    EXPECT_EQ(TFServerValidation::Get().ViolationScore(player.id), 0u);
}

TEST(Wave7PublicSdkMmofpsGameplay_FireOriginRejectAccumulatesAndClears)
{
    Wave7Player player(970002);
    const float trusted[3]{1, 1, 1}, claimed[3]{20, 1, 1};
    auto& validation = TFServerValidation::Get();
    EXPECT_FALSE(validation.CheckFireOrigin(player.id, claimed, trusted, 5));
    EXPECT_GT(validation.ViolationScore(player.id), 0u);
    validation.ClearPlayer(player.id);
    EXPECT_EQ(validation.ViolationScore(player.id), 0u);
    EXPECT_FALSE(validation.ShouldKick(player.id));
}

TEST(Wave7PublicSdkMmofpsGameplay_MovementPreservesLegalDisplacement)
{
    Wave7Player player(970003);
    const float previous[3]{10, 20, 30};
    float position[3]{10.01f, 20.1f, 30.01f};
    TFServerValidation::Get().ValidateMovementTick(player.id, previous, position, 5, 1.0f / 60, 1);
    EXPECT_NEAR(position[0], 10.01f, 1e-5f);
    EXPECT_NEAR(position[1], 20.1f, 1e-5f);
    EXPECT_EQ(TFServerValidation::Get().ViolationScore(player.id), 0u);
}

TEST(Wave7PublicSdkMmofpsGameplay_TeleportExemptionConsumedOnce)
{
    Wave7Player player(970004);
    auto& validation = TFServerValidation::Get();
    const float previous[3]{};
    float position[3]{100, 0, 0};
    validation.NoteExemptTeleport(player.id);
    validation.ValidateMovementTick(player.id, previous, position, 5, 0.02f, 1);
    EXPECT_NEAR(position[0], 100, 1e-6f);
    validation.ValidateMovementTick(player.id, previous, position, 5, 0.02f, 2);
    EXPECT_LT(position[0], 1.0f);
    EXPECT_GT(validation.ViolationScore(player.id), 0u);
}

TEST(Wave7PublicSdkMmofpsGameplay_InputBudgetRestoredForRecycledPlayer)
{
    Wave7Player player(970005);
    auto& validation = TFServerValidation::Get();
    // Exercise the documented small burst budget without coupling to its capacity.
    bool rejected = false;
    for (int i = 0; i < 32; ++i)
        rejected = !validation.AllowInput(player.id, 1) || rejected;
    EXPECT_TRUE(rejected);
    validation.ClearPlayer(player.id);
    EXPECT_TRUE(validation.AllowInput(player.id, 1));
    EXPECT_EQ(validation.ViolationScore(player.id), 0u);
}

TEST(Wave7PublicSdkMmofpsGameplay_InputBudgetsArePlayerLocal)
{
    Wave7Player first(970006), second(970007);
    auto& validation = TFServerValidation::Get();
    for (int i = 0; i < 32; ++i)
        validation.AllowInput(first.id, 1);
    EXPECT_FALSE(validation.AllowInput(first.id, 1));
    EXPECT_TRUE(validation.AllowInput(second.id, 1));
    EXPECT_TRUE(validation.AllowInput(first.id, 2));
}

TEST(Wave7PublicSdkMmofpsGameplay_UnconfiguredChainRemainsEmpty)
{
    TFPendulumChain chain;
    chain.Update({1, 2, 3}, 0.02f);
    EXPECT_EQ(chain.LinkCount(), 0);
    EXPECT_FALSE(chain.Ready());
}

TEST(Wave7PublicSdkMmofpsGameplay_ChainNormalizesRestDirection)
{
    TFPendulumParams params;
    params.linkCount = 2;
    params.linkLengthM = 0.25f;
    params.restDir[0] = 3;
    params.restDir[1] = 4;
    TFPendulumChain chain;
    chain.Configure(params);
    chain.Update({1, 2, 3}, 0.02f);
    EXPECT_NEAR(Wave7Tip(chain).x, 1.3f, 1e-5f);
    EXPECT_NEAR(Wave7Tip(chain).y, 2.4f, 1e-5f);
    EXPECT_NEAR(Wave7Tip(chain).z, 3, 1e-5f);
}

TEST(Wave7PublicSdkMmofpsGameplay_ChainReconfigureDiscardsPriorImpulse)
{
    TFPendulumChain chain;
    TFPendulumParams params;
    chain.Configure(params);
    chain.Update({0, 1, 0}, 0.02f);
    chain.AddImpulse({100, 0, 0});
    params.linkCount = 1;
    chain.Configure(params);
    EXPECT_FALSE(chain.Ready());
    chain.Update({0, 1, 0}, 0.02f);
    EXPECT_EQ(chain.LinkCount(), 1);
    EXPECT_NEAR(Wave7Tip(chain).x, 0, 1e-6f);
    EXPECT_NEAR(Wave7Tip(chain).y, 1 - params.linkLengthM, 1e-6f);
}

TEST(Wave7PublicSdkMmofpsGameplay_ChainIgnoresNonfiniteAnchor)
{
    TFPendulumChain chain;
    chain.Configure(TFPendulumParams{});
    chain.Update({0, 1, 0}, 0.02f);
    const auto before = Wave7Tip(chain);
    chain.Update({std::numeric_limits<float>::quiet_NaN(), 0, 0}, 0.02f);
    EXPECT_NEAR(Wave7Tip(chain).x, before.x, 1e-6f);
    EXPECT_NEAR(Wave7Tip(chain).y, before.y, 1e-6f);
    EXPECT_TRUE(chain.Ready());
}

TEST(Wave7PublicSdkMmofpsGameplay_ChainTeleportCancelsSwing)
{
    TFPendulumParams params;
    TFPendulumChain chain;
    chain.Configure(params);
    chain.Update({0, 1, 0}, 0.02f);
    chain.AddImpulse({10, 0, 0});
    chain.Update({100, 10, 0}, 0.02f);
    EXPECT_NEAR(Wave7Tip(chain).x, 100, 1e-5f);
    EXPECT_NEAR(Wave7Tip(chain).y, 10 - params.linkCount * params.linkLengthM, 1e-5f);
}

TEST(Wave7PublicSdkMmofpsGameplay_ChainRegistryDetachReleasesOnlyOwnedHandle)
{
    auto& motion = TFSecondaryMotion::Get();
    const auto first = motion.AttachPendulum(TFPendulumParams{});
    const auto second = motion.AttachPendulum(TFPendulumParams{});
    EXPECT_NE(first, second);
    EXPECT_TRUE(motion.Find(first) != nullptr);
    motion.Detach(first);
    EXPECT_TRUE(motion.Find(first) == nullptr);
    EXPECT_TRUE(motion.Find(second) != nullptr);
    motion.Detach(second);
    motion.Detach(0);
    EXPECT_TRUE(motion.Find(0) == nullptr);
}

TEST(Wave7PublicSdkMmofpsGameplay_BeaconCodecHonorsDeclaredWireLayout)
{
    const auto beacon = Wave7Beacon();
    const auto bytes = std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(&beacon), sizeof(beacon));
    const auto decoded = DecodeLanBeacon(bytes);
    ASSERT_TRUE(decoded.has_value());
    EXPECT_EQ(decoded->gamePort, beacon.gamePort);
    EXPECT_EQ(decoded->magic, kTFLanBeaconMagic);
    EXPECT_FALSE(DecodeLanBeacon(bytes.first(bytes.size() - 1)).has_value());
    EXPECT_FALSE(DecodeLanBeacon({}).has_value());
}

TEST(Wave7PublicSdkMmofpsGameplay_BeaconRefreshRetainsEndpointIdentity)
{
    std::vector<TFLanServerEntry> servers;
    auto beacon = Wave7Beacon();
    ASSERT_TRUE(UpsertLanServer(servers, beacon, "127.0.0.1", 1));
    beacon.playerCount = 3;
    ASSERT_TRUE(UpsertLanServer(servers, beacon, "127.0.0.1", 2));
    ASSERT_EQ(servers.size(), size_t{1});
    EXPECT_EQ(servers.front().players, uint8_t{3});
    EXPECT_NEAR(servers.front().lastSeen, 2, 1e-9);
    EXPECT_TRUE(servers.front().name == "Lan Server");
}

TEST(Wave7PublicSdkMmofpsGameplay_BeaconSamePortDifferentHostsStayDistinct)
{
    std::vector<TFLanServerEntry> servers;
    const auto beacon = Wave7Beacon();
    EXPECT_TRUE(UpsertLanServer(servers, beacon, "127.0.0.1", 1));
    EXPECT_TRUE(UpsertLanServer(servers, beacon, "127.0.0.2", 1));
    EXPECT_EQ(servers.size(), size_t{2});
}

TEST(Wave7PublicSdkMmofpsGameplay_SocialLegacySchemaRemainsAccepted)
{
    // Authoritative N-1 store fixture: Tests/TestTFSocialStore.cpp,
    // Persistence_Migration_SocialLegacyUnversionedUpgrades and OneRecord().
    EXPECT_TRUE(TFSocialSystem::ValidateStoreJsonForTesting(
        R"({"characters":[{"charId":42,"friends":["Alice One"],"blocked":["Bob2"],"recent":[{"name":"Carol 3","lastSeenMs":1700000000000}]}]})"));
}

TEST(Wave7PublicSdkMmofpsGameplay_SocialCurrentSchemaAcceptsEmptyStore)
{
    const std::string text =
        "{\"schemaVersion\":" + std::to_string(TFSocialSystem::kStoreSchemaVersion) + ",\"characters\":[]}";
    std::string detail;
    EXPECT_TRUE(TFSocialSystem::ValidateStoreJsonForTesting(text, &detail));
    EXPECT_TRUE(detail.empty());
}

TEST(Wave7PublicSdkMmofpsGameplay_SocialRejectsKnownCorruptFixtures)
{
    // Existing authoritative invalid-schema fixtures from TestTFSocialStore.cpp.
    EXPECT_FALSE(TFSocialSystem::ValidateStoreJsonForTesting(R"({"characters":[null]})"));
    EXPECT_FALSE(TFSocialSystem::ValidateStoreJsonForTesting(R"({"characters":[],"characters":[]})"));
    EXPECT_FALSE(TFSocialSystem::ValidateStoreJsonForTesting(R"({"characters":[],"unknown":0})"));
    EXPECT_FALSE(TFSocialSystem::ValidateStoreJsonForTesting(""));
}

TEST(Wave7PublicSdkMmofpsGameplay_GameHeadersResolveWithoutPrivateEngineIncludes)
{
    const auto source = Wave7Root() / "GameModules/SparkGameMMOFPS/Source";
    ASSERT_TRUE(fs::is_directory(source / "Game"));
    const std::regex include(R"(^\s*#\s*include\s*[<"]([^>"]+)[>"])");
    const std::regex enginePrefix(R"(^(Audio|Camera|Engine|Graphics|Input|Physics|Utils)/)");
    size_t inspected = 0;
    for (const auto& item : fs::recursive_directory_iterator(source / "Game"))
    {
        const auto extension = item.path().extension();
        if (!item.is_regular_file() || (extension != ".h" && extension != ".hpp" && extension != ".cpp"))
            continue;
        ++inspected;
        std::ifstream input(item.path());
        ASSERT_TRUE(input.is_open());
        for (std::string line; std::getline(input, line);)
        {
            std::smatch match;
            if (!std::regex_search(line, match, include))
                continue;
            std::string header = match[1];
            std::replace(header.begin(), header.end(), '\\', '/');
            EXPECT_FALSE(header.starts_with("SparkEngine/") ||
                         header.find("include/SparkEngine/") != std::string::npos);
            EXPECT_TRUE(header.find("SparkEngine/Source") == std::string::npos);
            EXPECT_TRUE(header.find("ThirdParty") == std::string::npos);
            const bool moduleLocal =
                fs::is_regular_file(source / header) || fs::is_regular_file(item.path().parent_path() / header);
            const bool privateEngineHeader = fs::is_regular_file(Wave7Root() / "SparkEngine/Source" / header);
            EXPECT_FALSE(!moduleLocal && privateEngineHeader);
            EXPECT_FALSE(!moduleLocal && (std::regex_search(header, enginePrefix) || header == "Core/Platform.h"));
        }
    }
    EXPECT_GT(inspected, size_t{0});
}

TEST(Wave7PublicSdkMmofpsGameplay_ModuleCmakeUsesPublicSdkAndPreservesNetworkGuard)
{
    const auto text = Wave7Read(Wave7Root() / "GameModules/SparkGameMMOFPS/CMakeLists.txt");
    EXPECT_STR_CONTAINS(text, "if(DEFINED ENABLE_NETWORKING AND NOT ENABLE_NETWORKING)");
    EXPECT_STR_CONTAINS(text, "SPARK_SKIPPED_GAME_MODULES SparkGameMMOFPS");
    EXPECT_STR_CONTAINS(text, "find_package(SparkEngine CONFIG REQUIRED COMPONENTS GameModules)");
    EXPECT_STR_CONTAINS(text, "SparkSDK/Include");
    EXPECT_STR_CONTAINS(text, "spark_add_game_module(SparkGameMMOFPS");
    EXPECT_STR_CONTAINS(text, "spark_stage_game_module_content(SparkGameMMOFPS DIRECTORIES Shaders Assets)");
    EXPECT_STR_CONTAINS(text, "target_link_libraries(SparkGameMMOFPS PRIVATE ws2_32)");
    EXPECT_STR_CONTAINS(text, "SparkGameMMOFPS INCLUDE_DIRECTORIES");
    EXPECT_STR_CONTAINS(text, "(^|/)(SparkEngine/Source|include/SparkEngine|ThirdParty)(/|$)");
    EXPECT_STR_CONTAINS(text, "add_dependencies(SparkGameMMOFPS SparkRuntimeShaders)");
    EXPECT_STR_CONTAINS(text, "FATAL_ERROR");
    for (const char* coupling : {"spark_sodium", "SparkLibsodium.cmake", "BuildImGui.cmake", "ENGINE_SOURCE_DIR",
                                 "THIRDPARTY_INCLUDE_DIRS", "tinyobjloader", "Jolt", "miniz"})
        EXPECT_TRUE(text.find(coupling) == std::string::npos);
}
