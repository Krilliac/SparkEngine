/**
 * @file TestWave7PublicSdkMmo.cpp
 * @brief Wave 7 Shard 2 verification suite for SparkGameMMO pure-SDK v17 migration:
 *   - Pure-SDK CMakeLists.txt and 56-file Source/ boundary (zero SparkEngine/Source or ThirdParty includes)
 *   - MMOPersistenceSystem via Spark::NativeDiagnostics::Db* bridges (cold restart monotonic IDs, S1-HIGH-12
 *     unstorable-name guard before ID allocation, FIFO async drain before sync save/delete, world guild save/load)
 *   - MMOAccountSystem via Spark::NativeDiagnostics::PasswordHash* & SecureRandomHexToken bridges
 *   - MMOCharacterSystem persistence restore & cascade delete
 *   - MMOTradingSystem NativeBranchGuard state enforcement & atomic trade execution
 *   - MMOChatSystem dependency injection via IEngineContext::GetNetwork() & UTF-8 / bidi validation
 *   - MMOWorldSetup zero-entity Initialize(), exact-case scene files, 3D Shardhaven TownSquare showcase hub props,
 *     MMO_MainCamera LH Euler alignment, biome tint transitions, foreign camera preservation, and World replacement
 *   - MMOPlayerSystem NativeInput movement & vitals lifecycle
 *   - MMOEngineSystems public service wiring (IWeatherService, IDialogueService, ISequenceService, EventBus, kit props)
 *   - Wire codecs (MMOChatWire, MMOClientStateCodec, MMOEntityEventCodec), MMOLoginUI client fail-closed guards,
 *     and MMOSessionGate loopback Register -> Login -> CreateCharacter -> EnterWorld -> Move -> Interact flow
 */

#include "TestFramework.h"

#include <Spark/IEngineContext.h>
#include <Spark/NativeDiagnostics.h>
#include <Spark/Version.h>

#include "../GameModules/SparkGameMMO/Source/Account/MMOAccountSystem.h"
#include "../GameModules/SparkGameMMO/Source/Achievement/MMOAchievementSystem.h"
#include "../GameModules/SparkGameMMO/Source/Persistence/MMOCharacterRecord.h"
#include "../GameModules/SparkGameMMO/Source/Persistence/MMOPersistenceSystem.h"
#include "../GameModules/SparkGameMMO/Source/Reputation/MMOReputationSystem.h"
#include "../GameModules/SparkGameMMO/Source/Session/MMOSessionGateProtocol.h"

#ifdef SPARK_TEST_HAS_IMGUI
#include "Engine/Dialogue/DialogueSystem.h"
#include "Engine/ECS/Components.h"
#include "Input/InputManager.h"
#include <Spark/EventBus.h>
#include <Spark/EventSystem.h>
#include <Spark/IDialogueService.h>
#include <Spark/ISequenceService.h>
#include <Spark/IWeatherService.h>
#include <Spark/NativeInput.h>

#include "../GameModules/SparkGameMMO/Source/Character/MMOCharacterSystem.h"
#include "../GameModules/SparkGameMMO/Source/Chat/MMOChatSystem.h"
#include "../GameModules/SparkGameMMO/Source/Core/MMOEngineSystems.h"
#include "../GameModules/SparkGameMMO/Source/Crafting/MMOCraftingSystem.h"
#include "../GameModules/SparkGameMMO/Source/Inventory/MMOInventorySystem.h"
#include "../GameModules/SparkGameMMO/Source/Player/MMOPlayerSystem.h"
#include "../GameModules/SparkGameMMO/Source/Trading/MMOTradingSystem.h"
#include "../GameModules/SparkGameMMO/Source/UI/MMOLoginUI.h"
#include "../GameModules/SparkGameMMO/Source/World/MMOWorldSetup.h"
#endif

#if defined(SPARK_TEST_HAS_IMGUI) && defined(ENABLE_NETWORKING)
#include "Engine/Networking/NetworkManager.h"
#include "Fixtures/SecureTestPeer.h"
#include <Spark/NativeNetwork.h>
#include <Spark/ScopeGuard.h>

#include "../GameModules/SparkGameMMO/Source/Player/MMOEntityEventCodec.h"
#include "../GameModules/SparkGameMMO/Source/Session/MMOSessionGate.h"
#include "../GameModules/SparkGameMMO/Source/World/MMOClientStateCodec.h"
#endif

#ifdef SendMessage
#undef SendMessage
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <limits>
#include <memory>
#include <optional>
#include <regex>
#include <set>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace
{
    namespace fs = std::filesystem;

    fs::path Wave7MmoRepoRoot()
    {
        return fs::path(SPARK_TEST_SOURCE_DIR);
    }

    std::string ReadUtf8TextFile(const fs::path& path)
    {
        std::ifstream in(path, std::ios::binary);
        if (!in.is_open())
        {
            return {};
        }
        std::ostringstream buffer;
        buffer << in.rdbuf();
        return buffer.str();
    }

    struct ScopedWave7MmoTempDir
    {
        fs::path path;

        explicit ScopedWave7MmoTempDir(std::string_view tag)
        {
            static std::atomic<uint32_t> serial{0};
            const auto tick = std::chrono::steady_clock::now().time_since_epoch().count();
            path = fs::temp_directory_path() / ("spark_wave7_mmo_" + std::string(tag) + "_" + std::to_string(tick) +
                                                "_" + std::to_string(++serial));
            std::error_code ec;
            fs::remove_all(path, ec);
            fs::create_directories(path, ec);
        }

        ~ScopedWave7MmoTempDir()
        {
            std::error_code ec;
            fs::remove_all(path, ec);
        }

        ScopedWave7MmoTempDir(const ScopedWave7MmoTempDir&) = delete;
        ScopedWave7MmoTempDir& operator=(const ScopedWave7MmoTempDir&) = delete;
    };

    class Wave7MmoBaseContext : public Spark::IEngineContext
    {
      public:
        GraphicsEngine* GetGraphics() override { return nullptr; }
        const GraphicsEngine* GetGraphics() const override { return nullptr; }
        InputManager* GetInput() override { return input; }
        const InputManager* GetInput() const override { return input; }
        Timer* GetTimer() override { return nullptr; }
        const Timer* GetTimer() const override { return nullptr; }
        Spark::EventBus* GetEventBus() override { return eventBus; }
        const Spark::EventBus* GetEventBus() const override { return eventBus; }
        ::AudioEngine* GetAudio() override { return nullptr; }
        const ::AudioEngine* GetAudio() const override { return nullptr; }
        PhysicsSystem* GetPhysics() override { return nullptr; }
        const PhysicsSystem* GetPhysics() const override { return nullptr; }
        ::World* GetWorld() override { return world; }
        const ::World* GetWorld() const override { return world; }
        Spark::DialogueSystem* GetDialogue() override { return serviceOnlyDialogue ? nullptr : dialogue; }
        const Spark::DialogueSystem* GetDialogue() const override { return serviceOnlyDialogue ? nullptr : dialogue; }
        Spark::IDialogueService* GetDialogueService() override { return dialogueService; }
        Spark::IWeatherService* GetWeatherService() override { return weatherService; }
        Spark::Cinematic::ISequenceService* GetSequenceService() override { return sequenceService; }
        Spark::NetworkManager* GetNetwork() override
        {
            ++networkQueryCount;
            return network;
        }
        const Spark::NetworkManager* GetNetwork() const override
        {
            ++networkQueryCount;
            return network;
        }
        bool IsHeadless() const override { return headless; }
        uint32_t GetEngineVersion() const override { return 0; }
        uint32_t GetSDKVersion() const override { return SPARK_SDK_VERSION; }

        ::World* world = nullptr;
        InputManager* input = nullptr;
        Spark::EventBus* eventBus = nullptr;
        Spark::DialogueSystem* dialogue = nullptr;
        Spark::IDialogueService* dialogueService = nullptr;
        Spark::IWeatherService* weatherService = nullptr;
        Spark::Cinematic::ISequenceService* sequenceService = nullptr;
        Spark::NetworkManager* network = nullptr;
        mutable size_t networkQueryCount = 0;
        bool serviceOnlyDialogue = true;
        bool headless = true;
    };

    bool IsLowerHexString(std::string_view text)
    {
        if (text.empty())
        {
            return false;
        }
        return std::all_of(text.begin(), text.end(),
                           [](unsigned char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
    }

#ifdef SPARK_TEST_MMO_AUTH_VERIFIER
    std::atomic<uint32_t> g_wave7VerifierCalls{0};
    std::atomic<uint64_t> g_wave7MockClock{1700000000ULL};

    bool Wave7CountingPasswordVerifier(std::string_view password, std::string_view encodedHash)
    {
        g_wave7VerifierCalls.fetch_add(1, std::memory_order_relaxed);
        if (encodedHash.find("$5f0c3a9e71d24b86a0e4c7b21d9f3e58$") != std::string_view::npos)
        {
            return false;
        }
        return password == "CorrectHorseBatteryStaple!";
    }

    uint64_t Wave7MockTimestampProvider()
    {
        return g_wave7MockClock.load(std::memory_order_relaxed);
    }
#endif

#ifdef SPARK_TEST_HAS_IMGUI
    bool ExistsWithExactOnDiskCase(const fs::path& root, std::string_view relativePath)
    {
        const fs::path relative{std::string(relativePath)};
        if (relativePath.empty() || relative.is_absolute() || relativePath.find('\\') != std::string_view::npos)
        {
            return false;
        }

        fs::path current = root;
        for (const auto& component : relative)
        {
            const std::string segment = component.string();
            if (segment.empty() || segment == "." || segment == "..")
            {
                return false;
            }
            std::error_code ec;
            bool matched = false;
            for (const auto& entry : fs::directory_iterator(current, ec))
            {
                if (entry.path().filename().string() == segment)
                {
                    matched = true;
                    break;
                }
            }
            if (ec || !matched)
            {
                return false;
            }
            current /= component;
        }

        std::error_code ec;
        return fs::is_regular_file(current, ec) && !ec && fs::file_size(current, ec) > 0 && !ec;
    }

    uint32_t FindEntityIdByName(const ::World& world, std::string_view targetName)
    {
        auto& registry = const_cast<::World&>(world).GetRegistry();
        for (const auto entity : registry.view<NameComponent>())
        {
            const auto* nameComp = world.GetComponent<NameComponent>(entity);
            if (nameComp && nameComp->name == targetName)
            {
                return static_cast<uint32_t>(entity);
            }
        }
        return UINT32_MAX;
    }

    float ComputeLhForwardDotToTarget(const float camPos[3], const float camRotDeg[3], const DirectX::XMFLOAT3& target)
    {
        const float dx = target.x - camPos[0];
        const float dy = target.y - camPos[1];
        const float dz = target.z - camPos[2];
        const float len = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (len <= 1.0e-5f)
        {
            return -1.0f;
        }

        using namespace DirectX;
        const XMMATRIX rot = XMMatrixRotationRollPitchYaw(
            XMConvertToRadians(camRotDeg[0]), XMConvertToRadians(camRotDeg[1]), XMConvertToRadians(camRotDeg[2]));
        const XMVECTOR fwdVec = XMVector3TransformNormal(XMVectorSet(0.0f, 0.0f, 1.0f, 0.0f), rot);
        XMFLOAT3 fwd{};
        XMStoreFloat3(&fwd, fwdVec);
        return fwd.x * (dx / len) + fwd.y * (dy / len) + fwd.z * (dz / len);
    }
#endif

#if defined(SPARK_TEST_HAS_IMGUI) && defined(ENABLE_NETWORKING)
    void AppendLe32(std::vector<uint8_t>& out, uint32_t value)
    {
        out.push_back(static_cast<uint8_t>(value & 0xFFu));
        out.push_back(static_cast<uint8_t>((value >> 8) & 0xFFu));
        out.push_back(static_cast<uint8_t>((value >> 16) & 0xFFu));
        out.push_back(static_cast<uint8_t>((value >> 24) & 0xFFu));
    }

    void AppendLeFloat(std::vector<uint8_t>& out, float value)
    {
        uint32_t bits = 0;
        std::memcpy(&bits, &value, sizeof(uint32_t));
        AppendLe32(out, bits);
    }

    std::vector<uint8_t> BuildClientStateWire(uint32_t networkId, DirectX::XMFLOAT3 pos, DirectX::XMFLOAT3 rot,
                                              DirectX::XMFLOAT3 vel, uint16_t propCount = 0)
    {
        std::vector<uint8_t> bytes;
        bytes.reserve(42);
        AppendLe32(bytes, networkId);
        AppendLeFloat(bytes, pos.x);
        AppendLeFloat(bytes, pos.y);
        AppendLeFloat(bytes, pos.z);
        AppendLeFloat(bytes, rot.x);
        AppendLeFloat(bytes, rot.y);
        AppendLeFloat(bytes, rot.z);
        AppendLeFloat(bytes, vel.x);
        AppendLeFloat(bytes, vel.y);
        AppendLeFloat(bytes, vel.z);
        bytes.push_back(static_cast<uint8_t>(propCount & 0xFFu));
        bytes.push_back(static_cast<uint8_t>((propCount >> 8) & 0xFFu));
        return bytes;
    }

    std::vector<uint8_t> BuildEntitySpawnWire(uint32_t networkId, uint32_t ownerId, std::string_view entityType,
                                              DirectX::XMFLOAT3 pos, DirectX::XMFLOAT3 rot)
    {
        std::vector<uint8_t> bytes;
        AppendLe32(bytes, networkId);
        AppendLe32(bytes, ownerId);
        const uint16_t len16 = static_cast<uint16_t>(entityType.size());
        bytes.push_back(static_cast<uint8_t>(len16 & 0xFFu));
        bytes.push_back(static_cast<uint8_t>((len16 >> 8) & 0xFFu));
        bytes.insert(bytes.end(), entityType.begin(), entityType.end());
        AppendLeFloat(bytes, pos.x);
        AppendLeFloat(bytes, pos.y);
        AppendLeFloat(bytes, pos.z);
        AppendLeFloat(bytes, rot.x);
        AppendLeFloat(bytes, rot.y);
        AppendLeFloat(bytes, rot.z);
        return bytes;
    }

    struct Wave7LoopbackGatePeer
    {
        SparkTestFixtures::SecureRawClient raw;
        uint32_t sequence = 1;
        uint32_t requestId = 0;
        std::vector<MMO::SessionGateWire::Packet> replies;
        std::vector<MMO::SessionGateWire::Packet> states;

        bool SendPacket(Spark::Net::NetworkManager& server, MMO::SessionGateWire::Packet packet)
        {
            packet.requestId = ++requestId;
            const std::vector<uint8_t> payload = MMO::SessionGateWire::Encode(packet);
            if (payload.empty())
            {
                return false;
            }
            return raw.SendSealed(SparkTestFixtures::BuildWire(MMO::MMOSessionGate::RequestType, payload,
                                                               Spark::Net::ChannelType::Reliable, sequence++, raw.Id()),
                                  server.GetBoundPort());
        }

        std::optional<MMO::SessionGateWire::Packet> PollReply(uint32_t wantedId)
        {
            while (auto datagram = raw.Socket().Receive())
            {
                const auto msg = raw.Open(*datagram);
                MMO::SessionGateWire::Packet decoded{};
                if (!msg || msg->type != MMO::MMOSessionGate::ReplyType ||
                    !MMO::SessionGateWire::Decode(msg->payload, decoded) || !decoded.response)
                {
                    continue;
                }
                if (decoded.operation == MMO::SessionGateWire::Operation::State)
                {
                    states.push_back(decoded);
                }
                else
                {
                    replies.push_back(decoded);
                }
            }
            for (const auto& reply : replies)
            {
                if (reply.requestId == wantedId)
                {
                    return reply;
                }
            }
            return std::nullopt;
        }
    };

    std::optional<MMO::SessionGateWire::Packet> AwaitGateReply(
        Spark::Net::NetworkManager& server, MMO::MMOSessionGate& gate, Wave7LoopbackGatePeer& peer,
        std::initializer_list<Wave7LoopbackGatePeer*> observers = {})
    {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(15000);
        const uint32_t expectedId = peer.requestId;
        while (std::chrono::steady_clock::now() < deadline)
        {
            Spark::Net::NativeNetwork::InstanceUpdate(server, 0.016f);
            gate.Update(0.02f);
            for (auto* obs : observers)
            {
                (void)obs->PollReply(0);
            }
            if (const auto reply = peer.PollReply(expectedId))
            {
                return reply;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return std::nullopt;
    }
#endif
} // namespace

// =============================================================================
// 1. Pure-SDK CMake & 56-File Source Boundary + CharacterRecord Codec
// =============================================================================

TEST(Wave7PublicSdkMmo_PureSdkSourceAndCmakeBoundaryHasZeroPrivateIncludes)
{
    const uint32_t sdkVersion = SPARK_SDK_VERSION;
    EXPECT_EQ(sdkVersion, 17u);

    const fs::path repoRoot = Wave7MmoRepoRoot();
    const fs::path mmoDir = repoRoot / "GameModules" / "SparkGameMMO";
    const fs::path cmakePath = mmoDir / "CMakeLists.txt";
    const fs::path sourceDir = mmoDir / "Source";

    const std::string cmakeText = ReadUtf8TextFile(cmakePath);
    ASSERT_FALSE(cmakeText.empty());
    EXPECT_NE(cmakeText.find("spark_add_game_module(SparkGameMMO"), std::string::npos);
    EXPECT_NE(cmakeText.find("find_package(SparkEngine CONFIG REQUIRED COMPONENTS GameModules)"), std::string::npos);
    EXPECT_NE(cmakeText.find("(SparkEngine/Source|include/SparkEngine|ThirdParty)"), std::string::npos);
    EXPECT_EQ(cmakeText.find("SparkEngineLib"), std::string::npos);
    EXPECT_EQ(cmakeText.find("ENGINE_SOURCE_DIR"), std::string::npos);

    const std::regex includePattern(R"(^\s*#\s*include\s*([<"])([^>"]+)[>"])");
    static constexpr std::array<std::string_view, 8> kForbiddenIncludePrefixes = {
        "Engine/", "Graphics/", "Input/", "Physics/", "Audio/", "Utils/", "ThirdParty/", "../SparkEngine/"};

    size_t sourceFileCount = 0;
    size_t privateIncludeViolations = 0;
    size_t forbiddenTokenViolations = 0;

    for (const auto& entry : fs::recursive_directory_iterator(sourceDir))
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
        ++sourceFileCount;

        const std::string content = ReadUtf8TextFile(entry.path());
        ASSERT_FALSE(content.empty());
        if (content.find("SPARK_LOG_") != std::string::npos || content.find("SimpleConsole") != std::string::npos)
        {
            ++forbiddenTokenViolations;
        }

        std::istringstream stream(content);
        std::string line;
        while (std::getline(stream, line))
        {
            std::smatch match;
            if (!std::regex_search(line, match, includePattern))
            {
                continue;
            }
            const std::string inc = match[2].str();
            for (const std::string_view prefix : kForbiddenIncludePrefixes)
            {
                if (inc.starts_with(prefix))
                {
                    ++privateIncludeViolations;
                }
            }
            if (inc.starts_with("Core/"))
            {
                const bool isModuleCoreHeader =
                    fs::exists(sourceDir / inc) && !fs::exists(repoRoot / "SparkEngine" / "Source" / inc);
                if (!isModuleCoreHeader)
                {
                    ++privateIncludeViolations;
                }
            }
        }
    }

    // MMOWorldSetup includes both world-art headers in the public SDK build.
    EXPECT_TRUE(fs::is_regular_file(sourceDir / "World" / "MMOLandmarks.h"));
    EXPECT_TRUE(fs::is_regular_file(sourceDir / "World" / "Shardhaven.h"));
    EXPECT_EQ(sourceFileCount, static_cast<size_t>(56));
    EXPECT_EQ(privateIncludeViolations, static_cast<size_t>(0));
    EXPECT_EQ(forbiddenTokenViolations, static_cast<size_t>(0));

    // Exercise MMO::EncodeCharacterRecord / DecodeCharacterRecord (<Spark/StringUtils.h> migration).
    MMO::CharacterRecordFields fields{};
    fields.name = "AetheriaHero";
    fields.accountId = 42;
    fields.level = 18;
    fields.xp = 9450;
    fields.areaId = 3;
    fields.posX = -12.5f;
    fields.posY = 2.25f;
    fields.posZ = 48.75f;
    fields.rotY = 135.0f;
    fields.health = 240.0f;
    fields.maxHealth = 260.0f;
    fields.mana = 95.0f;
    fields.maxMana = 120.0f;
    fields.playTime = 14.5f;
    fields.currency = 777;

    const std::optional<std::string> encoded = MMO::EncodeCharacterRecord(fields);
    ASSERT_TRUE(encoded.has_value());

    MMO::CharacterRecordFields decoded{};
    ASSERT_TRUE(MMO::DecodeCharacterRecord(*encoded, decoded));
    EXPECT_EQ(decoded.name, std::string("AetheriaHero"));
    EXPECT_EQ(decoded.accountId, 42u);
    EXPECT_EQ(decoded.level, 18);
    EXPECT_EQ(decoded.xp, 9450);
    EXPECT_EQ(decoded.areaId, 3u);
    EXPECT_NEAR(decoded.posX, -12.5f, 1.0e-4f);
    EXPECT_NEAR(decoded.health, 240.0f, 1.0e-4f);
    EXPECT_EQ(decoded.currency, 777);
}

// =============================================================================
// 2-5. MMOPersistenceSystem via Spark::NativeDiagnostics::Db* Bridges
// =============================================================================

TEST(Wave7PublicSdkMmo_PersistenceColdRestartMonotonicCharacterIdAndFullRoundTrip)
{
    ScopedWave7MmoTempDir tempDir("persistence_roundtrip");
    const std::string dbPath = (tempDir.path / "mmo_store.db").string();
    Wave7MmoBaseContext ctx;

    uint32_t allocatedFirst = 0;
    uint32_t createdSecond = 0;
    {
        MMO::MMOPersistenceSystem store;
        ASSERT_TRUE(store.Initialize(&ctx, dbPath));
        EXPECT_TRUE(store.IsInitialized());

        allocatedFirst = store.AllocateCharacterId();
        EXPECT_EQ(allocatedFirst, 1u);

        createdSecond = store.CreateCharacter("LyraDawn", 101);
        EXPECT_EQ(createdSecond, 2u);

        MMO::CharacterSaveData full{};
        full.characterId = createdSecond;
        full.accountId = 101;
        full.name = "LyraDawn";
        full.level = 12;
        full.xp = 3400;
        full.areaId = 2;
        full.posX = 512.25f;
        full.posY = 3.5f;
        full.posZ = -44.0f;
        full.rotY = 90.0f;
        full.health = 180.0f;
        full.maxHealth = 200.0f;
        full.mana = 80.0f;
        full.maxMana = 100.0f;
        full.playTime = 6.25f;
        full.inventory.currency = 4321;
        full.inventory.slots.resize(4);
        full.inventory.slots[0] = MMO::ItemStack{10, 3};
        full.inventory.slots[1] = MMO::ItemStack{0, 0}; // Empty slot gap preserved across save/load
        full.inventory.slots[3] = MMO::ItemStack{25, 1};

        MMO::FactionStanding standing{};
        standing.factionId = 7;
        standing.reputation = 4500;
        standing.tier = MMO::FactionStanding::GetTierForValue(4500);
        full.reputationState.standings[7] = standing;

        full.achievementState.completedIds.insert(501);
        full.achievementState.stats["kills_total"] = 37;

        MMO::CraftingSkill alchemy{};
        alchemy.discipline = MMO::CraftingDiscipline::Alchemy;
        alchemy.level = 14;
        alchemy.currentXP = 85;
        full.craftingState.skills[static_cast<int>(MMO::CraftingDiscipline::Alchemy)] = alchemy;
        full.craftingState.knownRecipes = {1001, 1004};

        MMO::LootLockout lockout{};
        lockout.dungeonDefId = 3;
        lockout.difficulty = MMO::DungeonDifficulty::Heroic;
        lockout.defeatedBossIds = {11, 12};
        lockout.remaining = 3600.0f;
        full.dungeonState.lockouts.push_back(lockout);

        ASSERT_TRUE(store.SaveCharacterSync(full));
        store.Shutdown();
    }

    {
        MMO::MMOPersistenceSystem restarted;
        ASSERT_TRUE(restarted.Initialize(&ctx, dbPath));

        // Durable ID counter never reissues IDs 1 or 2 after restart.
        const uint32_t allocatedAfterRestart = restarted.AllocateCharacterId();
        EXPECT_EQ(allocatedAfterRestart, 3u);

        const auto ownedBy101 = restarted.ListCharacters(101);
        ASSERT_EQ(ownedBy101.size(), static_cast<size_t>(1));
        EXPECT_EQ(ownedBy101[0].first, createdSecond);
        EXPECT_EQ(ownedBy101[0].second, std::string("LyraDawn"));
        EXPECT_TRUE(restarted.ListCharacters(999).empty());

        MMO::CharacterSaveData loaded{};
        ASSERT_TRUE(restarted.LoadCharacter(createdSecond, loaded));
        EXPECT_EQ(loaded.accountId, 101u);
        EXPECT_EQ(loaded.name, std::string("LyraDawn"));
        EXPECT_EQ(loaded.level, 12);
        EXPECT_EQ(loaded.xp, 3400);
        EXPECT_EQ(loaded.areaId, 2u);
        EXPECT_NEAR(loaded.posX, 512.25f, 1.0e-4f);
        EXPECT_NEAR(loaded.posZ, -44.0f, 1.0e-4f);
        EXPECT_EQ(loaded.inventory.currency, 4321);
        ASSERT_TRUE(loaded.inventory.slots.size() >= static_cast<size_t>(4));
        EXPECT_EQ(loaded.inventory.slots[0].itemDefId, 10u);
        EXPECT_EQ(loaded.inventory.slots[0].count, 3);
        EXPECT_TRUE(loaded.inventory.slots[1].IsEmpty());
        EXPECT_EQ(loaded.inventory.slots[3].itemDefId, 25u);
        EXPECT_EQ(loaded.reputationState.GetRep(7), 4500);
        EXPECT_TRUE(loaded.achievementState.completedIds.contains(501));
        EXPECT_EQ(loaded.achievementState.stats["kills_total"], 37);
        ASSERT_TRUE(loaded.craftingState.skills.contains(static_cast<int>(MMO::CraftingDiscipline::Alchemy)));
        EXPECT_EQ(loaded.craftingState.skills[static_cast<int>(MMO::CraftingDiscipline::Alchemy)].level, 14);
        EXPECT_EQ(loaded.craftingState.knownRecipes.size(), static_cast<size_t>(2));
        ASSERT_EQ(loaded.dungeonState.lockouts.size(), static_cast<size_t>(1));
        EXPECT_EQ(loaded.dungeonState.lockouts[0].dungeonDefId, 3u);
        EXPECT_EQ(static_cast<int>(loaded.dungeonState.lockouts[0].difficulty),
                  static_cast<int>(MMO::DungeonDifficulty::Heroic));
        EXPECT_NEAR(loaded.dungeonState.lockouts[0].remaining, 3600.0f, 1.0e-2f);

        restarted.Shutdown();
    }
}

TEST(Wave7PublicSdkMmo_PersistenceRejectsUnstorableNamesBeforeAdvancingIdCounter)
{
    ScopedWave7MmoTempDir tempDir("persistence_s1_high_12");
    const std::string dbPath = (tempDir.path / "mmo_names.db").string();
    Wave7MmoBaseContext ctx;

    MMO::MMOPersistenceSystem store;
    ASSERT_TRUE(store.Initialize(&ctx, dbPath));

    // S1-HIGH-12: invalid accountId, empty, pipe, single/double quotes, and control chars fail BEFORE allocating an ID.
    EXPECT_EQ(store.CreateCharacter("", 77), 0u);
    EXPECT_EQ(store.CreateCharacter("ValidName", 0), 0u);
    EXPECT_EQ(store.CreateCharacter("Pipe|Inject", 77), 0u);
    EXPECT_EQ(store.CreateCharacter("'LeadingQuote", 77), 0u);
    EXPECT_EQ(store.CreateCharacter("TrailingQuote'", 77), 0u);
    EXPECT_EQ(store.CreateCharacter("Double''Quote", 77), 0u);
    EXPECT_EQ(store.CreateCharacter(std::string("Line\nBreak"), 77), 0u);

    const uint32_t firstValidId = store.CreateCharacter("CleanHero", 77);
    EXPECT_EQ(firstValidId, 1u);
    EXPECT_EQ(store.CreateCharacter("O'Brien", 77), 2u);

    store.Shutdown();
}

TEST(Wave7PublicSdkMmo_PersistenceAsyncSaveBurstDrainsBeforeSyncSaveAndDelete)
{
    ScopedWave7MmoTempDir tempDir("persistence_fifo_drain");
    const std::string dbPath = (tempDir.path / "mmo_async.db").string();
    Wave7MmoBaseContext ctx;

    MMO::MMOPersistenceSystem store;
    ASSERT_TRUE(store.Initialize(&ctx, dbPath));

    const uint32_t charId = store.CreateCharacter("AsyncKnight", 303);
    ASSERT_EQ(charId, 1u);

    // Queue multiple async saves with records that the final sync save removes.
    for (int step = 1; step <= 4; ++step)
    {
        MMO::CharacterSaveData draft{};
        draft.characterId = charId;
        draft.accountId = 303;
        draft.name = "AsyncKnight";
        draft.level = step;
        draft.inventory.currency = step * 100;
        draft.inventory.slots = {MMO::ItemStack{static_cast<uint32_t>(step), step}};
        draft.reputationState.standings[1] =
            MMO::FactionStanding{1, step * 250, MMO::FactionStanding::GetTierForValue(step * 250)};
        draft.reputationState.standings[2] = MMO::FactionStanding{2, 900, MMO::FactionStanding::GetTierForValue(900)};
        draft.achievementState.completedIds = {10, 20};
        draft.achievementState.stats["draft_only_stat"] = step;
        draft.craftingState.knownRecipes = {701, 702};
        store.SaveCharacterAsync(draft);
    }

    // Immediate SaveCharacterSync must drain queued async transactions first so older drafts never overwrite finalData.
    MMO::CharacterSaveData finalData{};
    finalData.characterId = charId;
    finalData.accountId = 303;
    finalData.name = "AsyncKnight";
    finalData.level = 25;
    finalData.inventory.currency = 9999;
    finalData.inventory.slots = {MMO::ItemStack{88, 5}};
    finalData.reputationState.standings[1] =
        MMO::FactionStanding{1, 12000, MMO::FactionStanding::GetTierForValue(12000)};
    finalData.achievementState.completedIds = {10};
    finalData.achievementState.stats["final_stat"] = 42;
    finalData.craftingState.knownRecipes = {701};

    ASSERT_TRUE(store.SaveCharacterSync(finalData));
    EXPECT_EQ(store.GetPendingWrites(), 0);

    MMO::CharacterSaveData verified{};
    ASSERT_TRUE(store.LoadCharacter(charId, verified));
    EXPECT_EQ(verified.level, 25);
    EXPECT_EQ(verified.inventory.currency, 9999);
    EXPECT_EQ(verified.reputationState.GetRep(1), 12000);
    EXPECT_FALSE(verified.reputationState.standings.contains(2));
    EXPECT_TRUE(verified.achievementState.completedIds.contains(10));
    EXPECT_FALSE(verified.achievementState.completedIds.contains(20));
    EXPECT_FALSE(verified.achievementState.stats.contains("draft_only_stat"));
    EXPECT_EQ(verified.achievementState.stats["final_stat"], 42);
    ASSERT_EQ(verified.craftingState.knownRecipes.size(), static_cast<size_t>(1));
    EXPECT_EQ(verified.craftingState.knownRecipes[0], 701u);

    // Queue another async save, then immediately DeleteCharacter: FIFO drain guarantees deletion wins cleanly.
    store.SaveCharacterAsync(finalData);
    ASSERT_TRUE(store.DeleteCharacter(charId));

    MMO::CharacterSaveData afterDelete{};
    EXPECT_FALSE(store.LoadCharacter(charId, afterDelete));
    EXPECT_TRUE(store.ListCharacters(303).empty());
    store.Shutdown();
}

TEST(Wave7PublicSdkMmo_PersistenceWorldGuildRoundTripAndDisbandCleanup)
{
    ScopedWave7MmoTempDir tempDir("persistence_guilds");
    const std::string dbPath = (tempDir.path / "mmo_world.db").string();
    Wave7MmoBaseContext ctx;

    {
        MMO::MMOPersistenceSystem store;
        ASSERT_TRUE(store.Initialize(&ctx, dbPath));

        MMO::Guild vanguard{};
        vanguard.id = 1;
        vanguard.name = "Aetheria Vanguard";
        vanguard.tag = "AV|1";
        vanguard.motd = "Rally at 20:00 | 100% loot split!";
        vanguard.leaderId = 11;
        vanguard.bankCurrency = 12500;
        vanguard.maxMembers = 40;
        vanguard.members.push_back(MMO::GuildMember{11, "Commander", MMO::GuildRank::Leader, 20, false, 0.0f, ""});
        vanguard.members.push_back(MMO::GuildMember{12, "Scout", MMO::GuildRank::Member, 15, false, 0.0f, ""});

        MMO::Guild artisans{};
        artisans.id = 2;
        artisans.name = "Ironforge Artisans";
        artisans.tag = "IA%2";
        artisans.motd = "50% discount on potions";
        artisans.leaderId = 21;
        artisans.bankCurrency = 3400;
        artisans.maxMembers = 25;
        artisans.members.push_back(MMO::GuildMember{21, "MasterSmith", MMO::GuildRank::Leader, 18, false, 0.0f, ""});

        MMO::WorldSaveData worldOne{};
        worldOne.guilds = {vanguard, artisans};
        worldOne.nextGuildId = 3;
        store.SaveWorldAsync(worldOne);

        // Remove member 12 and disband guild 2 in a synchronous world save.
        vanguard.members.pop_back();
        vanguard.bankCurrency = 15000;
        MMO::WorldSaveData worldTwo{};
        worldTwo.guilds = {vanguard};
        worldTwo.nextGuildId = 4;
        ASSERT_TRUE(store.SaveWorldSync(worldTwo));
        store.Shutdown();
    }

    {
        MMO::MMOPersistenceSystem reopened;
        ASSERT_TRUE(reopened.Initialize(&ctx, dbPath));

        MMO::WorldSaveData loaded{};
        ASSERT_TRUE(reopened.LoadWorld(loaded));
        EXPECT_EQ(loaded.nextGuildId, 4u);
        ASSERT_EQ(loaded.guilds.size(), static_cast<size_t>(1));
        EXPECT_EQ(loaded.guilds[0].id, 1u);
        EXPECT_EQ(loaded.guilds[0].tag, std::string("AV|1"));
        EXPECT_EQ(loaded.guilds[0].motd, std::string("Rally at 20:00 | 100% loot split!"));
        EXPECT_EQ(loaded.guilds[0].bankCurrency, 15000);
        ASSERT_EQ(loaded.guilds[0].members.size(), static_cast<size_t>(1));
        EXPECT_EQ(loaded.guilds[0].members[0].playerId, 11u);

        MMO::MMOGuildSystem guildSys;
        ASSERT_TRUE(guildSys.Initialize(&ctx));
        std::string restoreError;
        EXPECT_TRUE(guildSys.RestoreGuilds(loaded.guilds, loaded.nextGuildId, &restoreError));
        EXPECT_TRUE(restoreError.empty());
        EXPECT_EQ(guildSys.GetGuildCount(), static_cast<size_t>(1));
        EXPECT_EQ(guildSys.GetNextGuildId(), 4u);
        guildSys.Shutdown();
        reopened.Shutdown();
    }
}

// =============================================================================
// 6-7. MMOAccountSystem via Spark::NativeDiagnostics Crypto & CSPRNG Bridges
// =============================================================================

TEST(Wave7PublicSdkMmo_AccountPbkdf2HashingCsprngSessionTokensAndPasswordChange)
{
    Wave7MmoBaseContext ctx;
    MMO::MMOAccountSystem accounts;
    ASSERT_TRUE(accounts.Initialize(&ctx));

    EXPECT_FALSE(accounts.Register("ab", "ValidPassword123!").success);
    EXPECT_FALSE(accounts.Register("valid_user", "short").success);

    const MMO::AuthResult reg = accounts.Register("shard_ranger", "Winter Fortress 2026!", "ranger@example.com");
    ASSERT_TRUE(reg.success);
    EXPECT_EQ(reg.accountId, 1u);
    EXPECT_FALSE(accounts.Register("shard_ranger", "AnotherPassword123!").success);

    const auto stored = accounts.GetAccount(reg.accountId);
    ASSERT_TRUE(stored.has_value());
    EXPECT_TRUE(stored->passwordHash.starts_with("pbkdf2-sha256$"));
    EXPECT_EQ(stored->passwordHash.find("Winter Fortress 2026!"), std::string::npos);
    EXPECT_TRUE(Spark::NativeDiagnostics::PasswordHashVerify("Winter Fortress 2026!", stored->passwordHash));
    EXPECT_FALSE(Spark::NativeDiagnostics::PasswordHashVerify("WrongPassword123!", stored->passwordHash));

    const MMO::AuthResult loginOne = accounts.Login("shard_ranger", "Winter Fortress 2026!");
    ASSERT_TRUE(loginOne.success);
    EXPECT_EQ(loginOne.sessionToken.size(), static_cast<size_t>(32));
    EXPECT_TRUE(IsLowerHexString(loginOne.sessionToken));
    EXPECT_TRUE(accounts.ValidateSession(loginOne.sessionToken));

    // Re-login issues a distinct 128-bit CSPRNG hex token and invalidates the prior session.
    const MMO::AuthResult loginTwo = accounts.Login("shard_ranger", "Winter Fortress 2026!");
    ASSERT_TRUE(loginTwo.success);
    EXPECT_EQ(loginTwo.sessionToken.size(), static_cast<size_t>(32));
    EXPECT_TRUE(IsLowerHexString(loginTwo.sessionToken));
    EXPECT_NE(loginOne.sessionToken, loginTwo.sessionToken);
    EXPECT_FALSE(accounts.ValidateSession(loginOne.sessionToken));
    EXPECT_TRUE(accounts.ValidateSession(loginTwo.sessionToken));

    // ChangePassword rotates the PBKDF2 hash and rejects the old credential.
    EXPECT_FALSE(accounts.ChangePassword(reg.accountId, "WrongOldPass!", "UpdatedBastion2026!"));
    ASSERT_TRUE(accounts.ChangePassword(reg.accountId, "Winter Fortress 2026!", "UpdatedBastion2026!"));
    accounts.Logout(loginTwo.sessionToken);
    EXPECT_FALSE(accounts.ValidateSession(loginTwo.sessionToken));

    EXPECT_FALSE(accounts.Login("shard_ranger", "Winter Fortress 2026!").success);
    const MMO::AuthResult loginThree = accounts.Login("shard_ranger", "UpdatedBastion2026!");
    ASSERT_TRUE(loginThree.success);
    EXPECT_TRUE(accounts.IsLoggedIn(reg.accountId));

    accounts.Shutdown();
}

#ifdef SPARK_TEST_MMO_AUTH_VERIFIER
TEST(Wave7PublicSdkMmo_AccountUnknownUserEqualWorkAndBruteForceLockout)
{
    Wave7MmoBaseContext ctx;
    MMO::MMOAccountSystem accounts;
    ASSERT_TRUE(accounts.Initialize(&ctx));

    g_wave7VerifierCalls.store(0, std::memory_order_relaxed);
    g_wave7MockClock.store(1700000000ULL, std::memory_order_relaxed);
    accounts.SetPasswordVerifier(&Wave7CountingPasswordVerifier);
    accounts.SetTimestampProvider(&Wave7MockTimestampProvider);

    const MMO::AuthResult reg = accounts.Register("paladin_one", "CorrectHorseBatteryStaple!");
    ASSERT_TRUE(reg.success);

    // Unknown username still runs exactly one verifier pass against the dummy hash (equal work).
    const MMO::AuthResult unknownAttempt = accounts.Login("nonexistent_user", "CorrectHorseBatteryStaple!");
    EXPECT_FALSE(unknownAttempt.success);
    EXPECT_EQ(g_wave7VerifierCalls.load(std::memory_order_relaxed), 1u);

    // Five consecutive failures trigger AccountStatus::Locked for 900 seconds.
    for (int attempt = 0; attempt < 5; ++attempt)
    {
        const MMO::AuthResult bad = accounts.Login("paladin_one", "WrongCredential999!");
        EXPECT_FALSE(bad.success);
    }
    EXPECT_EQ(g_wave7VerifierCalls.load(std::memory_order_relaxed), 6u);

    const auto lockedAcct = accounts.GetAccount(reg.accountId);
    ASSERT_TRUE(lockedAcct.has_value());
    EXPECT_EQ(static_cast<int>(lockedAcct->status), static_cast<int>(MMO::AccountStatus::Locked));

    // Even the right password is rejected while locked (and still performs one equal-work verification).
    EXPECT_FALSE(accounts.Login("paladin_one", "CorrectHorseBatteryStaple!").success);
    EXPECT_EQ(g_wave7VerifierCalls.load(std::memory_order_relaxed), 7u);

    // Advancing past the 900-second lockout window restores login access.
    g_wave7MockClock.fetch_add(901ULL, std::memory_order_relaxed);
    const MMO::AuthResult unlocked = accounts.Login("paladin_one", "CorrectHorseBatteryStaple!");
    EXPECT_TRUE(unlocked.success);
    EXPECT_EQ(g_wave7VerifierCalls.load(std::memory_order_relaxed), 8u);

    accounts.Shutdown();
}
#endif

#ifdef SPARK_TEST_HAS_IMGUI

// =============================================================================
// 8-10. Character Persistence Restore, Trading BranchGuard & Chat DI
// =============================================================================

TEST(Wave7PublicSdkMmo_CharacterPersistenceOwnershipRestoreAndCascadeDelete)
{
    ScopedWave7MmoTempDir tempDir("character_restore");
    const std::string dbPath = (tempDir.path / "mmo_chars.db").string();
    Wave7MmoBaseContext ctx;

    uint32_t heroId = 0;
    {
        MMO::MMOPersistenceSystem store;
        ASSERT_TRUE(store.Initialize(&ctx, dbPath));

        MMO::MMOCharacterSystem chars;
        ASSERT_TRUE(chars.Initialize(&ctx));
        chars.SetPersistence(&store);

        MMO::CharacterCreateRequest req{};
        req.name = "ThaneIron";
        req.race = MMO::RaceId::Dwarf;
        req.classId = MMO::ClassId::Warrior;
        const MMO::CharacterCreateResult created = chars.CreateCharacter(501, req);
        ASSERT_TRUE(created.success);
        heroId = created.characterId;
        EXPECT_EQ(heroId, 1u);
        EXPECT_TRUE(chars.OwnsCharacter(501, heroId));
        EXPECT_FALSE(chars.OwnsCharacter(502, heroId));

        chars.Shutdown();
        store.Shutdown();
    }

    {
        MMO::MMOPersistenceSystem reopenedStore;
        ASSERT_TRUE(reopenedStore.Initialize(&ctx, dbPath));

        MMO::MMOCharacterSystem restoredChars;
        ASSERT_TRUE(restoredChars.Initialize(&ctx));
        restoredChars.SetPersistence(&reopenedStore);

        EXPECT_EQ(restoredChars.GetTotalCharacters(), static_cast<size_t>(1));
        EXPECT_TRUE(restoredChars.OwnsCharacter(501, heroId));
        EXPECT_FALSE(restoredChars.IsNameAvailable("thaneiron"));

        // Non-owner cannot delete; owner cascade-deletes both memory and SQLite records.
        EXPECT_FALSE(restoredChars.DeleteCharacter(999, heroId));
        ASSERT_TRUE(restoredChars.DeleteCharacter(501, heroId));
        EXPECT_FALSE(restoredChars.OwnsCharacter(501, heroId));

        MMO::CharacterSaveData deletedRow{};
        EXPECT_FALSE(reopenedStore.LoadCharacter(heroId, deletedRow));

        restoredChars.Shutdown();
        reopenedStore.Shutdown();
    }
}

TEST(Wave7PublicSdkMmo_TradingBranchGuardEnforcesLockedStateAndAtomicExchange)
{
    Wave7MmoBaseContext ctx;
    MMO::MMOInventorySystem invSys;
    MMO::MMOTradingSystem trading;
    ASSERT_TRUE(invSys.Initialize(&ctx));
    ASSERT_TRUE(trading.Initialize(&ctx));

    MMO::ItemDef sword{};
    sword.id = 9001;
    sword.name = "Runed Longsword";
    sword.category = MMO::ItemCategory::Weapon;
    sword.rarity = MMO::ItemRarity::Rare;
    sword.maxStackSize = 1;
    sword.weight = 4.0f;
    invSys.RegisterItem(sword);

    MMO::ItemDef elixir{};
    elixir.id = 9002;
    elixir.name = "Sunfire Elixir";
    elixir.category = MMO::ItemCategory::Consumable;
    elixir.rarity = MMO::ItemRarity::Uncommon;
    elixir.maxStackSize = 10;
    elixir.weight = 0.5f;
    invSys.RegisterItem(elixir);

    MMO::InventoryData aliceInv{};
    aliceInv.currency = 200;
    ASSERT_EQ(invSys.AddItem(aliceInv, 9001, 1), 1);

    MMO::InventoryData bobInv{};
    bobInv.currency = 500;
    ASSERT_EQ(invSys.AddItem(bobInv, 9002, 3), 3);

    const uint32_t tradeId = trading.ProposeTrade(1, 2);
    ASSERT_NE(tradeId, 0u);

    // NativeBranchGuard ("mmo_trade_state_validation") rejects execution while Proposed.
    EXPECT_FALSE(trading.ExecuteTrade(tradeId, aliceInv, bobInv, invSys));

    ASSERT_TRUE(trading.AcceptTrade(tradeId, 2));
    ASSERT_TRUE(trading.AddTradeItem(tradeId, 1, 9001, 1));
    ASSERT_TRUE(trading.AddTradeItem(tradeId, 2, 9002, 2));
    ASSERT_TRUE(trading.SetTradeCurrency(tradeId, 2, 150));

    // Confirming only one side leaves trade Open; ExecuteTrade must still reject.
    ASSERT_TRUE(trading.ConfirmTrade(tradeId, 1));
    EXPECT_FALSE(trading.ExecuteTrade(tradeId, aliceInv, bobInv, invSys));

    // Both sides confirmed -> TradeState::Locked -> atomic exchange succeeds once and prevents replay.
    ASSERT_TRUE(trading.ConfirmTrade(tradeId, 2));
    ASSERT_TRUE(trading.ExecuteTrade(tradeId, aliceInv, bobInv, invSys));
    EXPECT_FALSE(trading.ExecuteTrade(tradeId, aliceInv, bobInv, invSys));

    EXPECT_EQ(invSys.CountItem(aliceInv, 9001), 0);
    EXPECT_EQ(invSys.CountItem(aliceInv, 9002), 2);
    EXPECT_EQ(aliceInv.currency, 350);
    EXPECT_EQ(invSys.CountItem(bobInv, 9001), 1);
    EXPECT_EQ(invSys.CountItem(bobInv, 9002), 1);
    EXPECT_EQ(bobInv.currency, 350);

    trading.Shutdown();
    invSys.Shutdown();
}

TEST(Wave7PublicSdkMmo_ChatDependencyInjectionUsesContextNetworkAndValidatesUtf8)
{
    Wave7MmoBaseContext ctx;
    MMO::MMOChatSystem chat;
    ASSERT_TRUE(chat.Initialize(&ctx));
    const size_t initQueries = ctx.networkQueryCount;
    EXPECT_GE(initQueries, static_cast<size_t>(1));

    const size_t baselineHistory = chat.GetHistory().size();
    chat.SendMessage(MMO::ChatChannel::Global, "Greetings from Valdris — café & runes!");
    EXPECT_GT(ctx.networkQueryCount, initQueries);
    ASSERT_EQ(chat.GetHistory().size(), baselineHistory + 1);
    EXPECT_EQ(chat.GetHistory().back().text, std::string("Greetings from Valdris — café & runes!"));

    // Empty, control characters, and Unicode bidi-override spoofing (U+202E: E2 80 AE) must be rejected.
    chat.SendMessage(MMO::ChatChannel::Area, "");
    chat.SendMessage(MMO::ChatChannel::Area, std::string("Spoof\nNewline"));
    chat.SendMessage(MMO::ChatChannel::Area, std::string("Bidi\xE2\x80\xAESpoof"));
    EXPECT_EQ(chat.GetHistory().size(), baselineHistory + 1);

    EXPECT_TRUE(MMO::MMOChatSystem::IsNetworkRoutableChannel(MMO::ChatChannel::Area));
    EXPECT_TRUE(MMO::MMOChatSystem::IsNetworkRoutableChannel(MMO::ChatChannel::Global));
    EXPECT_FALSE(MMO::MMOChatSystem::IsNetworkRoutableChannel(MMO::ChatChannel::Party));
    EXPECT_FALSE(MMO::MMOChatSystem::IsNetworkRoutableChannel(MMO::ChatChannel::Whisper));

    chat.Shutdown();
    EXPECT_GT(ctx.networkQueryCount, initQueries + 1);
}

// =============================================================================
// 11-13. MMOWorldSetup 3D Shardhaven TownSquare Hub via NativeDiagnostics::World*
// =============================================================================

TEST(Wave7PublicSdkMmo_WorldSetupInitializeCreatesZeroEntitiesAndDefinesExactCaseScenes)
{
    ::World ecsWorld;
    Wave7MmoBaseContext ctx;
    ctx.world = &ecsWorld;
    ctx.headless = false;

    MMO::MMOWorldSetup setup;
    ASSERT_TRUE(setup.Initialize(&ctx));
    EXPECT_EQ(setup.GetAreaCount(), static_cast<size_t>(4));
    EXPECT_FALSE(setup.HasShowcaseHub());
    EXPECT_EQ(ecsWorld.GetEntityCount(), static_cast<size_t>(0));

    const fs::path repoRoot = Wave7MmoRepoRoot();
    for (const auto& area : setup.GetAreas())
    {
        EXPECT_FALSE(area.sceneFile.empty());
        EXPECT_TRUE(ExistsWithExactOnDiskCase(repoRoot, area.sceneFile));
    }

    // Headless SyncShowcaseHub is a strict no-op (zero entities spawned).
    ctx.headless = true;
    setup.SyncShowcaseHub(1, false);
    EXPECT_FALSE(setup.HasShowcaseHub());
    EXPECT_EQ(ecsWorld.GetEntityCount(), static_cast<size_t>(0));

    setup.Shutdown();
}

TEST(Wave7PublicSdkMmo_WorldSetupShowcaseHubStagesPropsCameraAndBiomeTints)
{
    ::World ecsWorld;
    Wave7MmoBaseContext ctx;
    ctx.world = &ecsWorld;
    ctx.headless = false;

    MMO::MMOWorldSetup setup;
    ASSERT_TRUE(setup.Initialize(&ctx));
    setup.SyncShowcaseHub(1, false);

    EXPECT_TRUE(setup.HasShowcaseHub());
    EXPECT_GT(setup.GetShowcaseEntityCount(), static_cast<size_t>(30));
    EXPECT_EQ(ecsWorld.GetEntityCount(), setup.GetShowcaseEntityCount());

    const uint32_t camEntity = setup.GetShowcaseCameraEntity();
    ASSERT_NE(camEntity, UINT32_MAX);
    EXPECT_TRUE(Spark::NativeDiagnostics::WorldHasCamera(ecsWorld, camEntity));

    float camPos[3]{};
    float camRot[3]{};
    float camScale[3]{};
    ASSERT_TRUE(Spark::NativeDiagnostics::WorldGetTransform(ecsWorld, camEntity, camPos, camRot, camScale));
    EXPECT_GT(ComputeLhForwardDotToTarget(camPos, camRot, DirectX::XMFLOAT3{0.0f, 2.5f, 4.0f}), 0.99f);

    const fs::path repoRoot = Wave7MmoRepoRoot();
    static constexpr std::array<std::string_view, 5> kRequiredLandmarks = {"MMO_CourtyardMeadow", "MMO_TownSquarePlaza",
                                                                           "MMO_CentralFountain", "MMO_GrandGuildHall",
                                                                           "MMO_Hero_LocalChampion"};

    for (const std::string_view landmark : kRequiredLandmarks)
    {
        const uint32_t entityId = FindEntityIdByName(ecsWorld, landmark);
        ASSERT_NE(entityId, UINT32_MAX);
        std::string meshPath;
        std::string matPath;
        float tint[4]{};
        float emissive = 0.0f;
        bool visible = false;
        bool castShadows = false;
        ASSERT_TRUE(Spark::NativeDiagnostics::WorldGetMeshProperties(ecsWorld, entityId, meshPath, matPath, tint,
                                                                     emissive, visible, castShadows));
        EXPECT_TRUE(visible);
        EXPECT_TRUE(ExistsWithExactOnDiskCase(repoRoot, meshPath));
    }

    // Biome transition to ShadowCrypt (area 3) updates meadow & plaza tints in-place without leaking entities.
    const uint32_t meadowId = FindEntityIdByName(ecsWorld, "MMO_CourtyardMeadow");
    const uint32_t plazaId = FindEntityIdByName(ecsWorld, "MMO_TownSquarePlaza");
    ASSERT_NE(meadowId, UINT32_MAX);
    ASSERT_NE(plazaId, UINT32_MAX);

    const size_t stableEntityCount = ecsWorld.GetEntityCount();
    setup.SyncShowcaseHub(3, true, 6.0f, 1.0f, -5.0f, true);
    EXPECT_EQ(ecsWorld.GetEntityCount(), stableEntityCount);

    std::string meshPath;
    std::string matPath;
    float meadowTint[4]{};
    float plazaTint[4]{};
    float emissive = 0.0f;
    bool visible = false;
    bool castShadows = false;
    ASSERT_TRUE(Spark::NativeDiagnostics::WorldGetMeshProperties(ecsWorld, meadowId, meshPath, matPath, meadowTint,
                                                                 emissive, visible, castShadows));
    ASSERT_TRUE(Spark::NativeDiagnostics::WorldGetMeshProperties(ecsWorld, plazaId, meshPath, matPath, plazaTint,
                                                                 emissive, visible, castShadows));
    EXPECT_NEAR(meadowTint[0], 0.18f, 1.0e-4f);
    EXPECT_NEAR(plazaTint[2], 0.35f, 1.0e-4f);

    setup.Shutdown();
    EXPECT_EQ(ecsWorld.GetEntityCount(), static_cast<size_t>(0));
}

TEST(Wave7PublicSdkMmo_WorldSetupShowcaseClearAndWorldReplacementLeaveZeroOrphans)
{
    // 1. Foreign primary camera suppresses MMO_MainCamera creation and survives ClearShowcaseHub / Shutdown.
    {
        ::World hostWorld;
        const float hostCamPos[3]{-8.0f, 15.0f, -12.0f};
        const float hostCamRot[3]{10.0f, -20.0f, 0.0f};
        const uint32_t hostCam = Spark::NativeDiagnostics::WorldCreateCameraEntity(
            hostWorld, "HostPrimaryCamera", hostCamPos, hostCamRot, 70.0f, 0.1f, 1000.0f, true);
        const uint32_t hostProp = Spark::NativeDiagnostics::WorldCreateEntity(hostWorld, "HostForeignProp");

        Wave7MmoBaseContext ctx;
        ctx.world = &hostWorld;
        ctx.headless = false;

        MMO::MMOWorldSetup setup;
        ASSERT_TRUE(setup.Initialize(&ctx));
        setup.SyncShowcaseHub(1, false);
        EXPECT_TRUE(setup.HasShowcaseHub());
        EXPECT_EQ(setup.GetShowcaseCameraEntity(), UINT32_MAX);
        EXPECT_GT(hostWorld.GetEntityCount(), static_cast<size_t>(30));

        setup.ClearShowcaseHub();
        EXPECT_FALSE(setup.HasShowcaseHub());
        EXPECT_EQ(hostWorld.GetEntityCount(), static_cast<size_t>(2));
        EXPECT_TRUE(Spark::NativeDiagnostics::WorldIsEntityValid(hostWorld, hostCam));
        EXPECT_TRUE(Spark::NativeDiagnostics::WorldIsEntityValid(hostWorld, hostProp));

        setup.Shutdown();
        EXPECT_EQ(hostWorld.GetEntityCount(), static_cast<size_t>(2));
    }

    // 2. Destroying the owning World before SyncShowcaseHub on a replacement World uses NativeWorldLifetimeToken safely.
    {
        auto transientWorld = std::make_unique<::World>();
        ::World replacementWorld;
        const uint32_t sentinel = Spark::NativeDiagnostics::WorldCreateEntity(replacementWorld, "ReplacementSentinel");

        Wave7MmoBaseContext ctx;
        ctx.world = transientWorld.get();
        ctx.headless = false;

        MMO::MMOWorldSetup setup;
        ASSERT_TRUE(setup.Initialize(&ctx));
        setup.SyncShowcaseHub(1, false);
        ASSERT_TRUE(setup.HasShowcaseHub());

        ctx.world = &replacementWorld;
        transientWorld.reset(); // Triggers OwnerLifetimeProbe destruction -> *m_showcaseWorldAlive = false

        setup.SyncShowcaseHub(2, true, 4.0f, 1.0f, 3.0f, true);
        EXPECT_TRUE(setup.HasShowcaseHub());
        EXPECT_EQ(replacementWorld.GetEntityCount(), setup.GetShowcaseEntityCount() + static_cast<size_t>(1));
        EXPECT_TRUE(Spark::NativeDiagnostics::WorldIsEntityValid(replacementWorld, sentinel));

        setup.Shutdown();
        EXPECT_EQ(replacementWorld.GetEntityCount(), static_cast<size_t>(1));
        EXPECT_TRUE(Spark::NativeDiagnostics::WorldIsEntityValid(replacementWorld, sentinel));
    }
}

// =============================================================================
// 14-15. MMOPlayerSystem NativeInput & MMOEngineSystems Public SDK Services
// =============================================================================

TEST(Wave7PublicSdkMmo_PlayerSystemNativeInputMovementAndVitalsLifecycle)
{
    InputManager inputMgr;
    Wave7MmoBaseContext ctx;
    ctx.input = &inputMgr;
    ctx.headless = false;

    MMO::MMOPlayerSystem players;
    ASSERT_TRUE(players.Initialize(&ctx));
    ASSERT_NE(players.GetLocalPlayer(), nullptr);
    EXPECT_EQ(players.GetPlayerCount(), static_cast<size_t>(1));

    const Spark::NativeInput nativeInput(inputMgr);
    nativeInput.SetKeyHeld('W', true);
    nativeInput.SetKeyHeld('D', true);
    nativeInput.SetKeyHeld(0x10, true); // Shift sprint
    inputMgr.Update();

    players.Update(0.1f);

    nativeInput.SetKeyHeld('W', false);
    nativeInput.SetKeyHeld('D', false);
    nativeInput.SetKeyHeld(0x10, false);
    inputMgr.Update();

    const MMO::MMOPlayer* moved = players.GetLocalPlayer();
    ASSERT_NE(moved, nullptr);
    // Diagonal normalized (1/sqrt(2)) * WALK_SPEED (6.0) * SPRINT_MULTIPLIER (1.75) * 0.1s ~= 0.74246 m per axis.
    EXPECT_NEAR(moved->posX, 0.74246f, 1.0e-3f);
    EXPECT_NEAR(moved->posZ, 0.74246f, 1.0e-3f);

    ASSERT_TRUE(players.ConfigureLocalPlayer("ValdrisScout", 10, 250.0f, 1, 5.0f, 1.0f, -3.0f));
    EXPECT_TRUE(players.DamageLocalPlayer(100.0f));
    EXPECT_NEAR(players.GetLocalPlayer()->health, 150.0f, 1.0e-4f);
    EXPECT_TRUE(players.HealLocalPlayer(40.0f));
    EXPECT_NEAR(players.GetLocalPlayer()->health, 190.0f, 1.0e-4f);

    // Defeat + respawn restores full health and teleports to target area.
    uint32_t observedOldArea = 0;
    uint32_t observedNewArea = 0;
    players.SetAreaTransitionCallback(
        [&](uint32_t oldArea, uint32_t newArea)
        {
            observedOldArea = oldArea;
            observedNewArea = newArea;
        });

    EXPECT_TRUE(players.DamageLocalPlayer(500.0f));
    EXPECT_NEAR(players.GetLocalPlayer()->health, 0.0f, 1.0e-4f);
    EXPECT_FALSE(players.HealLocalPlayer(25.0f));
    EXPECT_TRUE(players.RespawnLocalPlayer(2, 550.0f, 1.0f, 0.0f));
    EXPECT_NEAR(players.GetLocalPlayer()->health, 250.0f, 1.0e-4f);
    EXPECT_EQ(observedOldArea, 1u);
    EXPECT_EQ(observedNewArea, 2u);

    players.Shutdown();
}

TEST(Wave7PublicSdkMmo_EngineSystemsPublicServicesWeatherDialogueSequenceAndEvents)
{
    struct RecordingWeather final : Spark::IWeatherService
    {
        int calls = 0;
        Spark::WeatherPreset lastPreset = Spark::WeatherPreset::Storm;
        float lastIntensity = -1.0f;

        bool SetWeather(Spark::WeatherPreset preset, float intensity, float) override
        {
            ++calls;
            lastPreset = preset;
            lastIntensity = intensity;
            return true;
        }
    } weather;

    struct RecordingSequences final : Spark::Cinematic::ISequenceService
    {
        std::vector<Spark::Cinematic::SequenceDefinition> registered;

        bool PlaySequence(const std::string&) override { return false; }
        void StopSequence(const std::string&) override {}
        void StopAll() override {}
        std::string Console_ListSequences() const override { return {}; }
        std::string Console_GetSequenceInfo(const std::string&) const override { return {}; }
        bool RegisterSequence(const Spark::Cinematic::SequenceDefinition& definition) override
        {
            registered.push_back(definition);
            return true;
        }
        bool SeekSequence(const std::string&, float) override { return false; }
    } sequences;

    ::World ecsWorld;
    Spark::DialogueSystem dialogue;
    Spark::EventBus bus;

    Wave7MmoBaseContext ctx;
    ctx.world = &ecsWorld;
    ctx.dialogue = &dialogue;
    ctx.dialogueService = &dialogue;
    ctx.serviceOnlyDialogue = true; // Force GetDialogue() == nullptr so ResolveDialogueService uses IDialogueService!
    ctx.weatherService = &weather;
    ctx.sequenceService = &sequences;
    ctx.eventBus = &bus;
    ctx.headless = false;

    ASSERT_EQ(ctx.GetDialogue(), nullptr);

    uint32_t lootKiller = 0;
    uint32_t lootVictim = 0;
    auto lootSub = bus.Subscribe<MMO::LootDistributedEvent>(
        [&](const MMO::LootDistributedEvent& evt)
        {
            lootKiller = evt.looterId;
            lootVictim = evt.sourceEntityId;
        });

    MMO::MMOEngineSystems systems;
    ASSERT_TRUE(systems.Initialize(&ctx));

    EXPECT_EQ(weather.calls, 1);
    EXPECT_EQ(static_cast<int>(weather.lastPreset), static_cast<int>(Spark::WeatherPreset::Clear));
    EXPECT_NEAR(weather.lastIntensity, 1.0f, 1.0e-4f);

    ASSERT_EQ(sequences.registered.size(), static_cast<size_t>(2));
    EXPECT_EQ(sequences.registered[0].name, std::string("mmo_first_login"));
    EXPECT_EQ(sequences.registered[1].name, std::string("mmo_world_boss_spawn"));

    EXPECT_TRUE(dialogue.StartConversation("mmo_quest_giver"));
    dialogue.EndConversation();
    EXPECT_TRUE(dialogue.StartConversation("mmo_flight_master"));
    dialogue.EndConversation();

    // 3 Blender-authored TownSquare kit props are placed on Initialize and destroyed on Shutdown.
    EXPECT_EQ(ecsWorld.GetEntityCount(), static_cast<size_t>(3));
    EXPECT_NE(FindEntityIdByName(ecsWorld, "TownSquare_QuestBoard"), UINT32_MAX);
    EXPECT_NE(FindEntityIdByName(ecsWorld, "TownSquare_VendorStall"), UINT32_MAX);
    EXPECT_NE(FindEntityIdByName(ecsWorld, "TownSquare_ShadowCryptPortal"), UINT32_MAX);

    bus.Publish(Spark::EntityKilledEvent{777u, 42u, "RunedLongsword"});
    EXPECT_EQ(lootKiller, 42u);
    EXPECT_EQ(lootVictim, 777u);

    bus.Publish(Spark::WeatherChangedEvent{0, 1, 0.65f});
    EXPECT_NE(systems.GetWeatherStatus().find("0.65"), std::string::npos);

    systems.Shutdown();
    EXPECT_EQ(ecsWorld.GetEntityCount(), static_cast<size_t>(0));

    // After Shutdown(), RAII event handles are unsubscribed.
    lootKiller = 0;
    bus.Publish(Spark::EntityKilledEvent{888u, 99u, "AfterShutdown"});
    EXPECT_EQ(lootKiller, 0u);
}

#endif // SPARK_TEST_HAS_IMGUI

#if defined(SPARK_TEST_HAS_IMGUI) && defined(ENABLE_NETWORKING)

// =============================================================================
// 16-18. Pure-SDK Wire Codecs, MMOLoginUI Client Fail-Closed & MMOSessionGate
// =============================================================================

TEST(Wave7PublicSdkMmo_WireCodecsChatClientStateAndEntityEventsRoundTripAndRejectInvalid)
{
    // 1. MMOChatWire little-endian NetBuffer-compatible codec & server sender re-attribution.
    const std::vector<uint8_t> spoofAttempt =
        MMO::MMOChatSystem::EncodeWirePayload(MMO::ChatChannel::Global, "System", "Server reboot in 1m!");
    const auto decodedChat = MMO::MMOChatSystem::DecodeWirePayload(spoofAttempt);
    ASSERT_TRUE(decodedChat.has_value());
    EXPECT_EQ(static_cast<int>(decodedChat->channel), static_cast<int>(MMO::ChatChannel::Global));
    EXPECT_EQ(decodedChat->senderName, std::string("System"));

    const auto relayed = MMO::MMOChatSystem::BuildServerRelayPayload(spoofAttempt, "Spoofer#Admin", 19u);
    ASSERT_TRUE(relayed.has_value());
    const auto relayedDecoded = MMO::MMOChatSystem::DecodeWirePayload(*relayed);
    ASSERT_TRUE(relayedDecoded.has_value());
    EXPECT_EQ(relayedDecoded->senderName, std::string("SpooferAdmin#19"));
    EXPECT_EQ(relayedDecoded->text, std::string("Server reboot in 1m!"));

    const std::vector<uint8_t> whisperWire =
        MMO::MMOChatSystem::EncodeWirePayload(MMO::ChatChannel::Whisper, "Alice", "Secret");
    EXPECT_FALSE(MMO::MMOChatSystem::BuildServerRelayPayload(whisperWire, "Alice", 5u).has_value());

    // 2. MMOClientStateCodec 42-byte little-endian decoder and plausibility bounds.
    const std::vector<uint8_t> validState =
        BuildClientStateWire(12u, {120.5f, 1.0f, -85.25f}, {0.0f, 180.0f, 0.0f}, {4.0f, 0.0f, -3.0f}, 0);
    ASSERT_EQ(validState.size(), MMO::kClientStateRequestSize);
    const auto decodedState = MMO::DecodeClientStateRequest(validState);
    ASSERT_TRUE(decodedState.has_value());
    EXPECT_NEAR(decodedState->position.x, 120.5f, 1.0e-4f);
    EXPECT_NEAR(decodedState->rotation.y, 180.0f, 1.0e-4f);
    EXPECT_NEAR(decodedState->velocity.z, -3.0f, 1.0e-4f);

    EXPECT_FALSE(MMO::DecodeClientStateRequest(
                     BuildClientStateWire(12u, {120.5f, 1.0f, -85.25f}, {0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f}, 1))
                     .has_value());
    EXPECT_FALSE(MMO::DecodeClientStateRequest(
                     BuildClientStateWire(12u, {0.0f, 0.0f, 0.0f}, {0.0f, 400.0f, 0.0f}, {0.0f, 0.0f, 0.0f}, 0))
                     .has_value());
    EXPECT_FALSE(MMO::DecodeClientStateRequest(
                     BuildClientStateWire(12u, {0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f}, {90.0f, 0.0f, 60.0f}, 0))
                     .has_value());
    EXPECT_FALSE(
        MMO::DecodeClientStateRequest(BuildClientStateWire(12u, {std::numeric_limits<float>::quiet_NaN(), 0.0f, 0.0f},
                                                           {0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f}, 0))
            .has_value());
    std::vector<uint8_t> trailingState = validState;
    trailingState.push_back(0x00);
    EXPECT_FALSE(MMO::DecodeClientStateRequest(trailingState).has_value());

    // 3. MMOEntityEventCodec EntitySpawn & EntityDestroy little-endian decoders.
    const std::vector<uint8_t> spawnBytes =
        BuildEntitySpawnWire(77u, 9u, "MMOPlayer", {14.0f, 1.0f, -22.0f}, {0.0f, 45.0f, 0.0f});
    const auto spawnEvt = MMO::DecodeEntitySpawn(spawnBytes);
    ASSERT_TRUE(spawnEvt.has_value());
    EXPECT_EQ(spawnEvt->networkId, 77u);
    EXPECT_EQ(spawnEvt->clientId, 9u);
    EXPECT_EQ(spawnEvt->entityType, std::string("MMOPlayer"));
    EXPECT_NEAR(spawnEvt->position.x, 14.0f, 1.0e-4f);
    EXPECT_NEAR(spawnEvt->position.z, -22.0f, 1.0e-4f);

    EXPECT_FALSE(MMO::DecodeEntitySpawn(std::span<const uint8_t>(spawnBytes.data(), 10)).has_value());

    std::vector<uint8_t> destroyBytes;
    AppendLe32(destroyBytes, 77u);
    const auto destroyedId = MMO::DecodeEntityDestroy(destroyBytes);
    ASSERT_TRUE(destroyedId.has_value());
    EXPECT_EQ(*destroyedId, 77u);
    EXPECT_FALSE(MMO::DecodeEntityDestroy(std::span<const uint8_t>(destroyBytes.data(), 3)).has_value());
}

TEST(Wave7PublicSdkMmo_LoginUiStandaloneFlowAndClientRoleFailClosedGuards)
{
    Wave7MmoBaseContext ctx;
    MMO::MMOAccountSystem accounts;
    MMO::MMOCharacterSystem chars;
    MMO::MMOLoginUI loginUi;

    ASSERT_TRUE(accounts.Initialize(&ctx));
    ASSERT_TRUE(chars.Initialize(&ctx));
    ASSERT_TRUE(loginUi.Initialize(&ctx, &accounts, &chars));

    uint32_t enteredAccount = 0;
    uint32_t enteredChar = 0;
    loginUi.SetEnterWorldCallback(
        [&](uint32_t accountId, uint32_t characterId)
        {
            enteredAccount = accountId;
            enteredChar = characterId;
        });

    // Standalone flow: Register -> Login -> CreateCharacter -> EnterWorld -> Update(2.1f) -> InGame.
    ASSERT_TRUE(loginUi.SubmitRegister("ui_champion", "StrongBastionPass99!", "ui@example.com").success);
    const MMO::AuthResult loginRes = loginUi.SubmitLogin("ui_champion", "StrongBastionPass99!");
    ASSERT_TRUE(loginRes.success);
    EXPECT_EQ(static_cast<int>(loginUi.GetState()), static_cast<int>(MMO::LoginUIState::CharacterSelect));

    MMO::CharacterCreateRequest createReq{};
    createReq.name = "AegisBlade";
    createReq.race = MMO::RaceId::Human;
    createReq.classId = MMO::ClassId::Warrior;
    const MMO::CharacterCreateResult createRes = loginUi.SubmitCreateCharacter(createReq);
    ASSERT_TRUE(createRes.success);
    EXPECT_EQ(loginUi.GetVisibleCharacters().size(), static_cast<size_t>(1));

    ASSERT_TRUE(loginUi.SubmitEnterWorld(createRes.characterId, "AegisBlade"));
    EXPECT_EQ(enteredAccount, loginRes.accountId);
    EXPECT_EQ(enteredChar, createRes.characterId);
    EXPECT_EQ(static_cast<int>(loginUi.GetState()), static_cast<int>(MMO::LoginUIState::EnteringWorld));

    loginUi.Update(2.1f);
    EXPECT_EQ(static_cast<int>(loginUi.GetState()), static_cast<int>(MMO::LoginUIState::InGame));

    // Client-role fail-closed: unbound remote gate must refuse auth & character deletion without touching local stores.
    auto& network = Spark::Net::NetworkManager::GetInstance();
    Spark::Net::NativeNetwork::InstanceShutdown(network);
    auto netCleanup = Spark::MakeScopeExit([&] { Spark::Net::NativeNetwork::InstanceShutdown(network); });

    SparkTestFixtures::SecureRawServer dummyServer;
    ASSERT_TRUE(dummyServer.Socket().IsReady());
    ASSERT_TRUE(Spark::Net::NativeNetwork::InstanceInitialize(network));
    ASSERT_TRUE(Spark::Net::NativeNetwork::InstanceConnect(network, "127.0.0.1", dummyServer.Port(), "UiClientPeer"));
    EXPECT_EQ(static_cast<int>(Spark::Net::NativeNetwork::InstanceGetRole(network)),
              static_cast<int>(Spark::Net::NativeNetworkRole::Client));

    loginUi.ReturnToLogin();
    loginUi.BindClientAuth(&network, static_cast<MMO::MMOSessionGate*>(nullptr));
    EXPECT_FALSE(loginUi.SubmitLogin("ui_champion", "StrongBastionPass99!").success);
    EXPECT_FALSE(loginUi.SubmitRegister("second_user", "StrongBastionPass99!").success);
    EXPECT_FALSE(loginUi.SubmitDeleteCharacter(createRes.characterId));

    // Local character & account stores remain completely intact.
    EXPECT_EQ(accounts.GetAccountCount(), static_cast<size_t>(1));
    EXPECT_TRUE(chars.OwnsCharacter(loginRes.accountId, createRes.characterId));

    loginUi.Shutdown();
    chars.Shutdown();
    accounts.Shutdown();
}

TEST(Wave7PublicSdkMmo_SessionGateLoopbackRegisterLoginCreateEnterMoveAndInteract)
{
    auto& network = Spark::Net::NetworkManager::GetInstance();
    Spark::Net::NativeNetwork::InstanceShutdown(network);

    Wave7MmoBaseContext ctx;
    ctx.network = &network;
    ctx.headless = true;

    MMO::MMOAccountSystem accounts;
    MMO::MMOCharacterSystem chars;
    MMO::MMOPlayerSystem players;
    MMO::MMOSessionGate gate;

    auto cleanup = Spark::MakeScopeExit(
        [&]
        {
            gate.Shutdown();
            players.Shutdown();
            chars.Shutdown();
            accounts.Shutdown();
            Spark::Net::NativeNetwork::InstanceShutdown(network);
        });

    ASSERT_TRUE(network.Initialize());
    ASSERT_TRUE(network.StartServer(0, 8, Spark::Net::NetworkEndpointPolicy::Loopback()));
    EXPECT_EQ(static_cast<int>(Spark::Net::NativeNetwork::InstanceGetRole(network)),
              static_cast<int>(Spark::Net::NativeNetworkRole::Server));

    ASSERT_TRUE(accounts.Initialize(&ctx));
    ASSERT_TRUE(chars.Initialize(&ctx));
    ASSERT_TRUE(players.Initialize(&ctx));
    ASSERT_TRUE(gate.Initialize(network, accounts, chars, players));

    Wave7LoopbackGatePeer alice;
    Wave7LoopbackGatePeer bob;
    ASSERT_TRUE(alice.raw.Connect(network, "GateAlice"));
    ASSERT_TRUE(bob.raw.Connect(network, "GateBob"));

    // Unauthenticated EnterWorld must be rejected with Status::Unauthenticated.
    MMO::SessionGateWire::Packet unauthEnter{};
    unauthEnter.operation = MMO::SessionGateWire::Operation::EnterWorld;
    unauthEnter.characterId = 1;
    ASSERT_TRUE(alice.SendPacket(network, unauthEnter));
    const auto unauthReply = AwaitGateReply(network, gate, alice);
    ASSERT_TRUE(unauthReply.has_value());
    EXPECT_EQ(static_cast<int>(unauthReply->status), static_cast<int>(MMO::SessionGateWire::Status::Unauthenticated));

    // Register both peers in parallel.
    auto makeAuthPacket = [](MMO::SessionGateWire::Operation op, std::string_view user, std::string_view pass)
    {
        MMO::SessionGateWire::Packet pkt{};
        pkt.operation = op;
        std::memcpy(pkt.username.data(), user.data(), (std::min)(user.size(), pkt.username.size() - 1));
        std::memcpy(pkt.password.data(), pass.data(), (std::min)(pass.size(), pkt.password.size() - 1));
        return pkt;
    };

    ASSERT_TRUE(alice.SendPacket(
        network, makeAuthPacket(MMO::SessionGateWire::Operation::Register, "gate_alice", "GateSecretPass1!")));
    ASSERT_TRUE(bob.SendPacket(
        network, makeAuthPacket(MMO::SessionGateWire::Operation::Register, "gate_bob", "GateSecretPass2!")));

    const auto aliceReg = AwaitGateReply(network, gate, alice, {&bob});
    const auto bobReg = AwaitGateReply(network, gate, bob, {&alice});
    ASSERT_TRUE(aliceReg.has_value());
    ASSERT_TRUE(bobReg.has_value());
    EXPECT_EQ(static_cast<int>(aliceReg->status), static_cast<int>(MMO::SessionGateWire::Status::Ok));
    EXPECT_EQ(static_cast<int>(bobReg->status), static_cast<int>(MMO::SessionGateWire::Status::Ok));

    // Advance server-time budget past AuthAdmissionBudget::PeerCooldown (1.0s; Update clamps step to 0.1s).
    for (int tick = 0; tick < 12; ++tick)
    {
        Spark::Net::NativeNetwork::InstanceUpdate(network, 0.016f);
        gate.Update(0.1f);
    }

    ASSERT_TRUE(alice.SendPacket(
        network, makeAuthPacket(MMO::SessionGateWire::Operation::Login, "gate_alice", "GateSecretPass1!")));
    ASSERT_TRUE(bob.SendPacket(network,
                               makeAuthPacket(MMO::SessionGateWire::Operation::Login, "gate_bob", "GateSecretPass2!")));

    const auto aliceLogin = AwaitGateReply(network, gate, alice, {&bob});
    const auto bobLogin = AwaitGateReply(network, gate, bob, {&alice});
    ASSERT_TRUE(aliceLogin.has_value());
    ASSERT_TRUE(bobLogin.has_value());
    EXPECT_EQ(static_cast<int>(aliceLogin->status), static_cast<int>(MMO::SessionGateWire::Status::Ok));
    EXPECT_EQ(static_cast<int>(bobLogin->status), static_cast<int>(MMO::SessionGateWire::Status::Ok));

    // Create Human characters so both spawn in TownSquare (area 1) within the 3m interaction radius.
    auto makeCreateChar = [](std::string_view charName, MMO::ClassId cls)
    {
        MMO::SessionGateWire::Packet pkt{};
        pkt.operation = MMO::SessionGateWire::Operation::CreateCharacter;
        std::memcpy(pkt.name.data(), charName.data(), (std::min)(charName.size(), pkt.name.size() - 1));
        pkt.race = static_cast<uint8_t>(MMO::RaceId::Human);
        pkt.classId = static_cast<uint8_t>(cls);
        return pkt;
    };

    ASSERT_TRUE(alice.SendPacket(network, makeCreateChar("AliceVanguard", MMO::ClassId::Warrior)));
    ASSERT_TRUE(bob.SendPacket(network, makeCreateChar("BobArcanist", MMO::ClassId::Mage)));

    const auto aliceChar = AwaitGateReply(network, gate, alice, {&bob});
    const auto bobChar = AwaitGateReply(network, gate, bob, {&alice});
    ASSERT_TRUE(aliceChar.has_value());
    ASSERT_TRUE(bobChar.has_value());
    ASSERT_EQ(static_cast<int>(aliceChar->status), static_cast<int>(MMO::SessionGateWire::Status::Ok));
    ASSERT_EQ(static_cast<int>(bobChar->status), static_cast<int>(MMO::SessionGateWire::Status::Ok));
    EXPECT_NE(aliceChar->characterId, 0u);
    EXPECT_NE(bobChar->characterId, 0u);

    // Cross-account ownership check: Alice cannot EnterWorld as Bob's character (Status::NotOwner).
    MMO::SessionGateWire::Packet hijackAttempt{};
    hijackAttempt.operation = MMO::SessionGateWire::Operation::EnterWorld;
    hijackAttempt.characterId = bobChar->characterId;
    ASSERT_TRUE(alice.SendPacket(network, hijackAttempt));
    const auto hijackReply = AwaitGateReply(network, gate, alice, {&bob});
    ASSERT_TRUE(hijackReply.has_value());
    EXPECT_EQ(static_cast<int>(hijackReply->status), static_cast<int>(MMO::SessionGateWire::Status::NotOwner));

    // EnterWorld with each peer's own character.
    MMO::SessionGateWire::Packet aliceEnter{};
    aliceEnter.operation = MMO::SessionGateWire::Operation::EnterWorld;
    aliceEnter.characterId = aliceChar->characterId;
    ASSERT_TRUE(alice.SendPacket(network, aliceEnter));
    const auto aliceEnterReply = AwaitGateReply(network, gate, alice, {&bob});
    ASSERT_TRUE(aliceEnterReply.has_value());
    ASSERT_EQ(static_cast<int>(aliceEnterReply->status), static_cast<int>(MMO::SessionGateWire::Status::Ok));

    MMO::SessionGateWire::Packet bobEnter{};
    bobEnter.operation = MMO::SessionGateWire::Operation::EnterWorld;
    bobEnter.characterId = bobChar->characterId;
    ASSERT_TRUE(bob.SendPacket(network, bobEnter));
    const auto bobEnterReply = AwaitGateReply(network, gate, bob, {&alice});
    ASSERT_TRUE(bobEnterReply.has_value());
    ASSERT_EQ(static_cast<int>(bobEnterReply->status), static_cast<int>(MMO::SessionGateWire::Status::Ok));
    EXPECT_EQ(players.GetPlayerCount(), static_cast<size_t>(2));

    // Replenish moveCredit after EnterWorld (EnterWorld resets moveCredit to 0.0f).
    gate.Update(0.05f);

    MMO::SessionGateWire::Packet aliceMove{};
    aliceMove.operation = MMO::SessionGateWire::Operation::Move;
    aliceMove.characterId = aliceChar->characterId;
    aliceMove.x = 1.0f;
    aliceMove.z = 0.0f;
    ASSERT_TRUE(alice.SendPacket(network, aliceMove));
    const auto moveReply = AwaitGateReply(network, gate, alice, {&bob});
    ASSERT_TRUE(moveReply.has_value());
    EXPECT_EQ(static_cast<int>(moveReply->status), static_cast<int>(MMO::SessionGateWire::Status::Ok));

    const MMO::MMOPlayer* serverAlice = players.GetPlayer(alice.raw.Id());
    ASSERT_NE(serverAlice, nullptr);
    EXPECT_GT(serverAlice->posX, 0.05f);

    // Interact with nearby Bob (0.1m apart <= 3.0m limit).
    MMO::SessionGateWire::Packet interactPkt{};
    interactPkt.operation = MMO::SessionGateWire::Operation::Interact;
    interactPkt.characterId = aliceChar->characterId;
    interactPkt.targetId = bobChar->characterId;
    ASSERT_TRUE(alice.SendPacket(network, interactPkt));
    const auto interactReply = AwaitGateReply(network, gate, alice, {&bob});
    ASSERT_TRUE(interactReply.has_value());
    EXPECT_EQ(static_cast<int>(interactReply->status), static_cast<int>(MMO::SessionGateWire::Status::Ok));
    EXPECT_EQ(serverAlice->interactionCount, 1u);
    EXPECT_EQ(serverAlice->lastInteractionTarget, bobChar->characterId);
}

TEST(Wave7PublicSdkMmo_SessionGateDropsClientSpoofedReplyPacketsBeforeInbox)
{
    auto& network = Spark::Net::NetworkManager::GetInstance();
    Spark::Net::NativeNetwork::InstanceShutdown(network);

    Wave7MmoBaseContext ctx;
    ctx.network = &network;
    ctx.headless = true;

    MMO::MMOAccountSystem accounts;
    MMO::MMOCharacterSystem chars;
    MMO::MMOPlayerSystem players;
    MMO::MMOSessionGate gate;

    auto cleanup = Spark::MakeScopeExit(
        [&]
        {
            gate.Shutdown();
            players.Shutdown();
            chars.Shutdown();
            accounts.Shutdown();
            Spark::Net::NativeNetwork::InstanceShutdown(network);
        });

    ASSERT_TRUE(network.Initialize());
    ASSERT_TRUE(network.StartServer(0, 8, Spark::Net::NetworkEndpointPolicy::Loopback()));
    ASSERT_TRUE(accounts.Initialize(&ctx));
    ASSERT_TRUE(chars.Initialize(&ctx));
    ASSERT_TRUE(players.Initialize(&ctx));
    ASSERT_TRUE(gate.Initialize(network, accounts, chars, players));

    Wave7LoopbackGatePeer peer;
    ASSERT_TRUE(peer.raw.Connect(network, "SpoofProbePeer"));

    MMO::SessionGateWire::Packet spoofReply{};
    spoofReply.response = true;
    spoofReply.operation = MMO::SessionGateWire::Operation::Login;
    spoofReply.status = MMO::SessionGateWire::Status::Ok;
    const std::vector<uint8_t> spoofPayload = MMO::SessionGateWire::Encode(spoofReply);
    ASSERT_FALSE(spoofPayload.empty());

    // Send 200 client-spoofed ReplyType packets (> 128-slot MMOSessionGate inbox capacity) before draining gate.Update.
    for (uint32_t i = 0; i < 200; ++i)
    {
        ASSERT_TRUE(peer.raw.SendSealed(SparkTestFixtures::BuildWire(MMO::MMOSessionGate::ReplyType, spoofPayload,
                                                                     Spark::Net::ChannelType::Reliable, peer.sequence++,
                                                                     peer.raw.Id()),
                                        network.GetBoundPort()));
    }

    MMO::SessionGateWire::Packet regPkt{};
    regPkt.operation = MMO::SessionGateWire::Operation::Register;
    constexpr std::string_view kUser = "schema_guard_user";
    constexpr std::string_view kPass = "SchemaGuardPass1!";
    std::memcpy(regPkt.username.data(), kUser.data(), kUser.size());
    std::memcpy(regPkt.password.data(), kPass.data(), kPass.size());
    ASSERT_TRUE(peer.SendPacket(network, regPkt));

    // Pump transport before gate.Update() so any packets accepted by PacketValidator hit m_inbox in one burst.
    for (int pump = 0; pump < 8; ++pump)
    {
        Spark::Net::NativeNetwork::InstanceUpdate(network, 0.005f);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }

    const auto regReply = AwaitGateReply(network, gate, peer);
    ASSERT_TRUE(regReply.has_value());
    EXPECT_EQ(static_cast<int>(regReply->status), static_cast<int>(MMO::SessionGateWire::Status::Ok));
}

#endif // defined(SPARK_TEST_HAS_IMGUI) && defined(ENABLE_NETWORKING)
