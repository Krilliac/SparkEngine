/**
 * @file TestWave7Sdk17HostBridges.cpp
 * @brief Exercise the public v17 calls against the host and real ECS storage.
 */
#include "TestFramework.h"
#include "Audio/AudioEngine.h"
#include "Engine/ECS/Components.h"
#include "Utils/SparkConsole.h"
#include "Input/InputManager.h"
#include "Physics/PhysicsSystem.h"
#include <Spark/NativeInput.h>
#include <Spark/NativePhysics.h>
#include "PackageSmoke/FPSProgression/module_logging_context.h"
#include <Spark/AreaHandoffParticipant.h>
#include <Spark/ContainerUtils.h>
#include <Spark/GatewayAuthenticator.h>
#include <Spark/InterpolationBuffer.h>
#include <Spark/JsonUtils.h>
#include <Spark/LagCompensation.h>
#include <Spark/NativeDiagnostics.h>
#include <Spark/NativeGraphics.h>
#include <Spark/NativeNetwork.h>
#include <Spark/NetworkWireLimits.h>
#include <Spark/ScopeGuard.h>
#include <Spark/SecureMemory.h>
#include <Spark/StringUtils.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <limits>
#include <thread>
#ifdef _WIN32
#include <objbase.h>
#endif

namespace
{
    using Host = Spark::NativeDiagnostics;
    using NetHost = Spark::Net::NativeNetwork;

    const uint8_t* Bytes(const char* s)
    {
        return reinterpret_cast<const uint8_t*>(s);
    }

    template <std::size_t N> std::string Hex(const std::array<uint8_t, N>& bytes)
    {
        constexpr char digits[] = "0123456789abcdef";
        std::string result;
        for (auto b : bytes)
        {
            result += digits[b >> 4];
            result += digits[b & 15];
        }
        return result;
    }

    std::string CountInvocation(const std::vector<std::string>& args, void* data)
    {
        ++*static_cast<int*>(data);
        return std::to_string(args.size());
    }
} // namespace

TEST(Wave7Sdk17_SHA256EmptyAndABC)
{
    std::array<uint8_t, 32> digest{};
    ASSERT_TRUE(Host::CryptoSha256(nullptr, 0, digest.data()));
    EXPECT_EQ(Hex(digest), "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    ASSERT_TRUE(Host::CryptoSha256(Bytes("abc"), 3, digest.data()));
    EXPECT_EQ(Hex(digest), "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
}

TEST(Wave7Sdk17_HmacRFC4231)
{
    std::array<uint8_t, 32> digest{};
    std::array<uint8_t, 20> key{};
    key.fill(0x0b);
    ASSERT_TRUE(Host::CryptoHmacSha256(key.data(), key.size(), Bytes("Hi There"), 8, digest.data()));
    EXPECT_EQ(Hex(digest), "b0344c61d8db38535ca8afceaf0bf12b881dc200c9833da726e9376c2e32cff7");
    ASSERT_TRUE(Host::CryptoHmacSha256(Bytes("Jefe"), 4, Bytes("what do ya want for nothing?"), 28, digest.data()));
    EXPECT_EQ(Hex(digest), "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843");
}

TEST(Wave7Sdk17_Pbkdf2PartialSecondBlock)
{
    std::array<uint8_t, 47> key{};
    ASSERT_TRUE(Host::CryptoPbkdf2HmacSha256(Bytes("password"), 8, Bytes("salt"), 4, 2, key.data(), key.size()));
    EXPECT_EQ(Hex(key), "ae4d0c95af6b46d32d0adff928f06dd02a303f8ef3c251dfd6e2d85a95474c43"
                        "830651afcb5c862f0b249bd031f7a6");
}

TEST(Wave7Sdk17_CryptoRejectsInvalidBuffersAndLengths)
{
    std::array<uint8_t, 32> digest{};
    EXPECT_FALSE(Host::CryptoSha256(nullptr, 1, digest.data()));
    EXPECT_FALSE(Host::CryptoSha256(Bytes("a"), 1, nullptr));
    EXPECT_FALSE(Host::CryptoHmacSha256(nullptr, 1, nullptr, 0, digest.data()));
    EXPECT_FALSE(Host::CryptoHmacSha256(nullptr, 0, nullptr, 1, digest.data()));
    EXPECT_FALSE(Host::CryptoHmacSha256(nullptr, 0, nullptr, 0, nullptr));
    EXPECT_FALSE(Host::CryptoPbkdf2HmacSha256(nullptr, 0, nullptr, 0, 0, digest.data(), 32));
    EXPECT_FALSE(Host::CryptoPbkdf2HmacSha256(nullptr, 0, nullptr, 0, 1, digest.data(), 0));
    EXPECT_FALSE(Host::CryptoPbkdf2HmacSha256(nullptr, 0, nullptr, 0, 1, nullptr, 32));
    EXPECT_FALSE(Host::CryptoPbkdf2HmacSha256(nullptr, 1, nullptr, 0, 1, digest.data(), 32));
    EXPECT_FALSE(Host::CryptoPbkdf2HmacSha256(nullptr, 0, nullptr, 1, 1, digest.data(), 32));
    EXPECT_TRUE(std::ranges::all_of(digest, [](auto b) { return b == 0; }));
}

TEST(Wave7Sdk17_SecureRandomAndClear)
{
    std::vector<uint8_t> bytes(32);
    Host::SecureRandomFill(bytes.data(), bytes.size());
    EXPECT_TRUE(std::ranges::any_of(bytes, [](auto b) { return b != 0; }));
    Spark::SecureClear(bytes);
    EXPECT_TRUE(bytes.empty());
    auto token = Host::SecureRandomHexToken(16);
    EXPECT_EQ(token.size(), 32u);
    EXPECT_EQ(token.find_first_not_of("0123456789abcdef"), std::string::npos);
    Spark::SecureClear(token);
    EXPECT_TRUE(token.empty());
}

TEST(Wave7Sdk17_PasswordVerifyUsesEncodedParameters)
{
    const auto encoded = Host::PasswordHashCreate("sdk17-test-input");
    ASSERT_FALSE(encoded.empty());
    EXPECT_TRUE(Host::PasswordHashVerify("sdk17-test-input", encoded));
    EXPECT_FALSE(Host::PasswordHashVerify("different", encoded));
    EXPECT_FALSE(Host::PasswordHashVerify("sdk17-test-input", "malformed"));
}

TEST(Wave7Sdk17_CommandReplacementSurvivesOutgoingUnload)
{
    auto& console = Spark::SimpleConsole::GetInstance();
    const bool running = console.IsInitialized();
    ASSERT_TRUE(running || console.Initialize());
    int oldCalls = 0, newCalls = 0;
    constexpr auto name = "sdk17_reload_count";
    const auto cleanup = Spark::MakeScopeExit(
        [&]
        {
            Host::ConsoleUnregisterCommand(nullptr, name, &newCalls);
            Host::ConsoleUnregisterCommand(nullptr, name, &oldCalls);
            if (!running)
                console.Shutdown();
        });
    Host::ConsoleRegisterCommand(nullptr, name, CountInvocation, &oldCalls, "", "Game", "", false, &oldCalls);
    ASSERT_TRUE(Host::ConsoleHasCommand(nullptr, name));
    Host::ConsoleRegisterCommand(nullptr, name, CountInvocation, &newCalls, "", "Game", "", false, &newCalls);
    Host::ConsoleUnregisterCommand(nullptr, name, &oldCalls);
    Host::ConsoleUnregisterCommand(nullptr, name);
    ASSERT_TRUE(console.ExecuteCommand(name));
    EXPECT_EQ(oldCalls, 0);
    EXPECT_EQ(newCalls, 1);
    Host::ConsoleUnregisterCommand(nullptr, name, &newCalls);
    EXPECT_FALSE(Host::ConsoleHasCommand(nullptr, name));
}

TEST(Wave7Sdk17_SensitiveCommandRedactsArguments)
{
    auto& console = Spark::SimpleConsole::GetInstance();
    const bool running = console.IsInitialized();
    ASSERT_TRUE(running || console.Initialize());
    int calls = 0;
    const auto cleanup = Spark::MakeScopeExit(
        [&]
        {
            Host::ConsoleUnregisterCommand(nullptr, "sdk17_sensitive", &calls);
            if (!running)
                console.Shutdown();
        });
    Host::ConsoleRegisterCommand(nullptr, "sdk17_sensitive", CountInvocation, &calls, "", "Game", "", true, &calls);
    ASSERT_TRUE(Host::ConsoleHasCommand(nullptr, "sdk17_sensitive"));
    EXPECT_EQ(console.RedactSensitiveArguments("sdk17_sensitive example"), "sdk17_sensitive <arguments-redacted>");
}

TEST(Wave7Sdk17_InjectedConsoleRefusalAndLogRouting)
{
    ProbeContext context(nullptr);
    int calls = 0;
    Host::ConsoleRegisterCommand(&context, "sdk17_refused", CountInvocation, &calls, "", "Game", "", true, &calls);
    EXPECT_FALSE(Host::ConsoleHasCommand(&context, "sdk17_refused"));
    Host::ConsoleLogInfo(&context, "info");
    Host::ConsoleLogWarning(&context, "warning");
    Host::ConsoleLogError(&context, "error");
    EXPECT_EQ(context.ConsolePrintCount(), 3u);
}

TEST(Wave7Sdk17_LifetimeTokenWaitsForLastProbe)
{
    World world;
    auto alive = std::make_shared<bool>(true);
    auto token = Host::WorldCreateLifetimeToken(alive);
    const auto a = Host::WorldCreateEntity(world, "a");
    const auto b = Host::WorldCreateEntity(world, "b");
    Host::WorldAttachOwnerProbe(world, a, 91, token);
    Host::WorldAttachOwnerProbe(world, b, 91, token);
    token.reset();
    EXPECT_TRUE(*alive);
    EXPECT_FALSE(Host::WorldDestroyOwnedByNonce(world, a, 92));
    EXPECT_TRUE(Host::WorldIsOwnedByNonce(world, a, 91));
    EXPECT_TRUE(Host::WorldDestroyOwnedByNonce(world, a, 91));
    EXPECT_FALSE(Host::WorldDestroyOwnedByNonce(world, a, 91));
    EXPECT_TRUE(*alive);
    Host::WorldDestroyEntity(world, b);
    EXPECT_FALSE(*alive);
}

TEST(Wave7Sdk17_WorldTeardownAndOwnershipReplacement)
{
    auto first = std::make_shared<bool>(true);
    auto second = std::make_shared<bool>(true);
    {
        World world;
        auto entity = Host::WorldCreateEntity(world, "owned");
        Host::WorldAttachOwnerProbe(world, entity, 1, Host::WorldCreateLifetimeToken(first));
        Host::WorldAttachOwnerProbe(world, entity, 2, Host::WorldCreateLifetimeToken(second));
        EXPECT_FALSE(*first);
        EXPECT_TRUE(*second);
        EXPECT_FALSE(Host::WorldDestroyOwnedByNonce(world, entity, 1));
    }
    EXPECT_FALSE(*second);
}

TEST(Wave7Sdk17_ForeignCameraExcludesOnlyMatchingMain)
{
    World world;
    const auto main = Host::WorldCreateCameraEntity(world, "main", nullptr, nullptr, 65, 0.1f, 200, true);
    ASSERT_TRUE(Host::WorldHasTransform(world, main));
    ASSERT_TRUE(Host::WorldHasCamera(world, main));
    EXPECT_TRUE(Host::WorldHasForeignMainCamera(world, 0));
    Host::WorldAttachOwnerProbe(world, main, 8, {});
    Host::WorldCreateCameraEntity(world, "aux", nullptr, nullptr, 40, 0.2f, 100, false);
    EXPECT_FALSE(Host::WorldHasForeignMainCamera(world, 8));
    EXPECT_TRUE(Host::WorldHasForeignMainCamera(world, 9));
    Host::WorldCreateCameraEntity(world, "other", nullptr, nullptr, 50, 0.1f, 100, true);
    EXPECT_TRUE(Host::WorldHasForeignMainCamera(world, 8));
}

TEST(Wave7Sdk17_PodAlignedZeroedAndAddressStable)
{
    World world;
    auto id = Host::WorldCreateEntity(world, "pod");
    auto* bytes = static_cast<uint8_t*>(Host::WorldEnsureCustomPodPtr(world, id, "first", 64));
    ASSERT_TRUE(bytes != nullptr);
    EXPECT_EQ(reinterpret_cast<std::uintptr_t>(bytes) % alignof(std::max_align_t), 0u);
    EXPECT_TRUE(std::all_of(bytes, bytes + 64, [](auto value) { return value == 0; }));
    bytes[63] = 77;
    for (int i = 0; i < 300; ++i)
        Host::WorldEnsureCustomComponent<int>(world, id, std::to_string(i), i);
    EXPECT_TRUE(Host::WorldTryGetCustomPodConstPtr(world, id, "first", 64) == bytes);
    EXPECT_EQ(bytes[63], 77);
}

TEST(Wave7Sdk17_PodSizeMismatchPreservesExistingValue)
{
    World world;
    auto id = Host::WorldCreateEntity(world, "pod");
    auto& value = Host::WorldEnsureCustomComponent<uint32_t>(world, id, "TF::TFSeatComp", 17);
    EXPECT_FALSE(Host::WorldHasCustomComponent<uint64_t>(world, id, "TF::TFSeatComp"));
    EXPECT_TRUE(Host::WorldEnsureCustomPodPtr(world, id, "TF::TFSeatComp", 8) == nullptr);
    EXPECT_THROW(Host::WorldEnsureCustomComponent<uint64_t>(world, id, "TF::TFSeatComp"), std::invalid_argument);
    EXPECT_EQ(Host::WorldEnsureCustomComponent<uint32_t>(world, id, "TF::TFSeatComp", 33), 17u);
    EXPECT_TRUE(&value == Host::WorldTryGetCustomComponent<uint32_t>(std::as_const(world), id, "TF::TFSeatComp"));
}

TEST(Wave7Sdk17_PodRemovalAndStaleEntity)
{
    World world;
    auto id = Host::WorldCreateEntity(world, "pod");
    Host::WorldEnsureCustomComponent<int>(world, id, "one", 3);
    Host::WorldEnsureCustomComponent<int>(world, id, "two", 7);
    Host::WorldRemoveCustomPod(world, id, "one");
    EXPECT_FALSE(Host::WorldHasCustomComponent<int>(world, id, "one"));
    EXPECT_EQ(*Host::WorldTryGetCustomComponent<int>(world, id, "two"), 7);
    Host::WorldDestroyEntity(world, id);
    auto next = Host::WorldCreateEntity(world, "new");
    EXPECT_FALSE(Host::WorldHasCustomComponent<int>(world, next, "two"));
    EXPECT_TRUE(Host::WorldEnsureCustomPodPtr(world, id, "two", 4) == nullptr);
    EXPECT_TRUE(Host::WorldEnsureCustomPodPtr(world, next, "two", 0) == nullptr);
}

TEST(Wave7Sdk17_MeshPropertiesAndRemoval)
{
    World world;
    const auto id = Host::WorldCreateEntity(world, "prop");
    constexpr float tint[] = {0.2f, 0.4f, 0.6f, 0.8f};
    Host::WorldSetMeshProperties(world, id, "m.obj", "m.json", tint, 1, true, false);
    ASSERT_TRUE(Host::WorldHasMesh(world, id));
    EXPECT_TRUE(Host::WorldGetMeshEntities(world) == std::vector<uint32_t>{id});
    Host::WorldSetMeshVisible(world, id, false);
    Host::WorldSetMeshEmissive(world, id, 3);
    std::string path, material;
    float actual[4]{}, emissive = 0;
    bool visible = true, shadow = true;
    ASSERT_TRUE(Host::WorldGetMeshProperties(world, id, path, material, actual, emissive, visible, shadow));
    EXPECT_EQ(path, "m.obj");
    EXPECT_EQ(material, "m.json");
    EXPECT_TRUE(std::ranges::equal(actual, tint));
    EXPECT_EQ(emissive, 3.0f);
    EXPECT_FALSE(visible);
    EXPECT_FALSE(shadow);
    Host::WorldRemoveMesh(world, id);
    Host::WorldSetMeshVisible(world, id, true);
    EXPECT_FALSE(Host::WorldHasMesh(world, id));
}

TEST(Wave7Sdk17_HierarchyMatrixAndCycleRejection)
{
    World world;
    auto parent = Host::WorldCreateEntity(world, "parent");
    auto child = Host::WorldCreateEntity(world, "child");
    float matrix[16]{};
    EXPECT_FALSE(Host::WorldGetWorldMatrix(world, child, matrix));
    constexpr float a[] = {4, 2, 1}, b[] = {1, 3, 7};
    Host::WorldSetTransform(world, parent, a, nullptr, nullptr);
    Host::WorldSetTransform(world, child, b, nullptr, nullptr);
    Host::WorldSetParent(world, child, parent);
    Host::WorldSetParent(world, parent, child);
    ASSERT_TRUE(Host::WorldGetWorldMatrix(world, child, matrix));
    EXPECT_EQ(matrix[12], 5.0f);
    EXPECT_EQ(matrix[13], 5.0f);
    EXPECT_EQ(matrix[14], 8.0f);
    EXPECT_EQ(matrix[15], 1.0f);
}

TEST(Wave7Sdk17_ActiveDefaultsAndDestruction)
{
    World world;
    auto id = Host::WorldCreateEntity(world, "pawn");
    EXPECT_TRUE(Host::WorldIsActive(world, id));
    Host::WorldSetActive(world, id, false);
    EXPECT_FALSE(Host::WorldIsActive(world, id));
    Host::WorldSetActive(world, id, true);
    EXPECT_TRUE(Host::WorldIsActive(world, id));
    Host::WorldDestroyEntity(world, id);
    EXPECT_FALSE(Host::WorldIsActive(world, id));
}

TEST(Wave7Sdk17_HealthAndNetworkIdentityIntersection)
{
    World world;
    const auto first = Host::WorldCreateEntity(world, "one");
    const auto second = Host::WorldCreateEntity(world, "two");
    Host::WorldSetHealth(world, first, 50, 100);
    Host::WorldSetHealth(world, second, 70, 100);
    Host::WorldSetNetworkIdentity(world, second, 42, 13, true, false, true);
    EXPECT_EQ(Host::WorldGetHealthEntities(world).size(), 2u);
    EXPECT_TRUE(Host::WorldGetReplicatedHealthEntities(world) == std::vector<uint32_t>{second});
    uint32_t id = 0, owner = 0;
    bool local = false;
    EXPECT_FALSE(Host::WorldGetNetworkIdentity(world, first, id, owner, local));
    ASSERT_TRUE(Host::WorldGetNetworkIdentity(world, second, id, owner, local));
    EXPECT_EQ(id, 42u);
    EXPECT_EQ(owner, 13u);
    EXPECT_TRUE(local);
}

TEST(Wave7Sdk17_OriginThresholdAndOffsets)
{
    World world;
    auto* origin = Host::WorldOriginCreate();
    const auto cleanup = Spark::MakeScopeExit([&] { Host::WorldOriginDestroy(origin); });
    const float nearPos[] = {3, 4, 0}, farPos[] = {15, 0, 0};
    Host::WorldOriginSetThreshold(origin, 10);
    EXPECT_FALSE(Host::WorldOriginUpdate(origin, world, nearPos));
    EXPECT_EQ(Host::WorldOriginGetStats(origin).currentDistanceFromOrigin, 5.0f);
    Host::WorldOriginSetEnabled(origin, false);
    EXPECT_FALSE(Host::WorldOriginUpdate(origin, world, farPos));
    Host::WorldOriginSetEnabled(origin, true);
    EXPECT_TRUE(Host::WorldOriginUpdate(origin, world, farPos));
    const auto stats = Host::WorldOriginGetStats(origin);
    EXPECT_EQ(stats.totalRebases, 1u);
    EXPECT_EQ(stats.accumulatedOffset[0], 15.0f);
    EXPECT_EQ(stats.maxDistanceObserved, 15.0f);
    EXPECT_EQ(stats.rebasingThreshold, 10.0f);
}

TEST(Wave7Sdk17_NoContextSunAndAudioDefaults)
{
    float hour = 0, intensity = 0, dir[3]{}, color[3]{};
    Host::TimeOfDayGetSunState(nullptr, hour, dir, color, intensity);
    EXPECT_EQ(hour, 12.0f);
    EXPECT_EQ(dir[1], 1.0f);
    EXPECT_EQ(color[2], 1.0f);
    EXPECT_EQ(intensity, 1.0f);
    EXPECT_TRUE(Host::AudioPlaySound(nullptr, "test") == nullptr);
    EXPECT_TRUE(Host::AudioPlaySound3D(nullptr, "test", dir) == nullptr);
    EXPECT_FALSE(Host::AudioHasSound(nullptr, "test"));
    EXPECT_FALSE(Host::AudioIsSourcePlayingForSound(nullptr, nullptr, "test"));
}

TEST(Wave7Sdk17_ConfinedAssetResolutionClearsFailedOutputs)
{
    const auto root = std::filesystem::temp_directory_path().generic_u8string();
    const std::string path(reinterpret_cast<const char*>(root.data()), root.size());
    std::string native, asset;
    ASSERT_TRUE(Host::ResolveConfinedProjectAssetPath(path, "Assets/hero.obj", native, asset));
    EXPECT_FALSE(native.empty());
    EXPECT_EQ(asset, "Assets/hero.obj");
    EXPECT_FALSE(Host::ResolveConfinedProjectAssetPath(path, "Assets/../escape.obj", native, asset));
    EXPECT_TRUE(native.empty());
    EXPECT_TRUE(asset.empty());
}

TEST(Wave7Sdk17_DatabaseTransactionsAndCallbackPump)
{
    const auto path = std::filesystem::temp_directory_path() / ("sdk17-" + Host::SecureRandomHexToken(12) + ".kv");
    auto* db = Host::DbCreate();
    const auto cleanup = Spark::MakeScopeExit(
        [&]
        {
            Host::DbDestroy(db);
            std::error_code ec;
            std::filesystem::remove(path, ec);
            auto lock = path;
            lock += ".lock";
            std::filesystem::remove(lock, ec);
        });
    Host::DbPrepareStatement(db, 1, "SET hero.name ?0");
    Host::DbPrepareStatement(db, 2, "GET hero.name");
    ASSERT_TRUE(Host::DbOpen(db, path.string(), 1));
    Spark::NativeDbTransaction tx;
    tx.Append(1, {std::string("Ada")});
    ASSERT_TRUE(Host::DbSyncTransaction(db, tx));
    const auto result = Host::DbSyncQuery(db, 2);
    ASSERT_TRUE(result.success && result.HasRows());
    EXPECT_EQ(result.rows[0].GetString(0), "Ada");
    auto callback = [](const Spark::NativeDbQueryResult& r, void* data)
    { *static_cast<Spark::NativeDbQueryResult*>(data) = r; };
    Spark::NativeDbQueryResult write, read;
    Host::DbAsyncTransaction(db, tx, callback, &write);
    Host::DbAsyncQuery(db, 2, {}, callback, &read);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while ((!read.success || !write.success) && std::chrono::steady_clock::now() < deadline)
    {
        Host::DbProcessCallbacks(db);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    EXPECT_TRUE(write.success);
    ASSERT_TRUE(read.HasRows());
    EXPECT_EQ(read.rows[0].GetString(0), "Ada");
    Host::DbClose(db);
    EXPECT_EQ(Host::DbGetPendingWrites(db), 0);
}

TEST(Wave7Sdk17_DatabaseInvalidHandleSignalsFailure)
{
    EXPECT_FALSE(Host::DbOpen(nullptr, "data", 1));
    EXPECT_FALSE(Host::DbSyncQuery(nullptr, 1).success);
    EXPECT_FALSE(Host::DbSyncTransaction(nullptr, {}));
    int failures = 0;
    auto callback = [](const Spark::NativeDbQueryResult& result, void* data)
    {
        if (!result.success && !result.errorMessage.empty())
            ++*static_cast<int*>(data);
    };
    Host::DbAsyncQuery(nullptr, 1, {}, callback, &failures);
    Host::DbAsyncTransaction(nullptr, {}, callback, &failures);
    EXPECT_EQ(failures, 2);
}

TEST(Wave7Sdk17_JsonStrictLimitsAndRoundTrip)
{
    Spark::Json::Value doc;
    Spark::Json::JsonLimits limits;
    limits.maxBytes = 5;
    std::string error;
    EXPECT_FALSE(Spark::Json::ParseBounded("[1,2,3]", limits, &doc, &error));
    EXPECT_FALSE(error.empty());
    ASSERT_TRUE(Spark::Json::ParseStrict(R"({"name":"orb","n":12})", &doc));
    auto copy = Spark::Json::Parse(Spark::Json::StringifyPretty(doc));
    EXPECT_EQ(copy["name"].AsString(), "orb");
    EXPECT_EQ(copy["n"].AsInt(), 12);
    EXPECT_FALSE(Spark::Json::ParseStrict("[1] trailing", &doc));
}

TEST(Wave7Sdk17_UtilityParsingAndLookup)
{
    const std::unordered_map<std::string, int> table{{"key", 4}};
    EXPECT_EQ(Spark::ContainerUtils::MapFindOr(table, "key", 9), 4);
    EXPECT_EQ(Spark::ContainerUtils::MapFindOr(table, "other", 9), 9);
    EXPECT_EQ(Spark::StringUtils::Trim(" text  "), "text");
    EXPECT_FALSE(Spark::StringUtils::ParseFloatingExact<float>("8.0x").has_value());
    EXPECT_EQ(Spark::StringUtils::ParseFloatingExact<float>("8.0").value(), 8.0f);
}

TEST(Wave7Sdk17_InterpolationClampsAndClears)
{
    Spark::Net::InterpolationBuffer<float> samples;
    samples.AddSample(4, 1);
    samples.AddSample(8, 3);
    EXPECT_EQ(samples.Evaluate(2), 6.0f);
    EXPECT_EQ(samples.Evaluate(4), 8.0f);
    samples.Clear();
    EXPECT_FALSE(samples.HasSamples());
}

TEST(Wave7Sdk17_EndpointAndPayloadLimits)
{
    using namespace Spark::Net;
    const auto policy = ResolveNetworkEndpointPolicy("loopback");
    EXPECT_TRUE(policy.IsValid());
    EXPECT_TRUE(policy.AllowsPeerAddress(0x7f000001u));
    EXPECT_FALSE(policy.AllowsPeerAddress(0xc0a80101u));
    EXPECT_TRUE(IsNetworkPayloadSizeValid(MAX_NETWORK_MESSAGE_PAYLOAD_SIZE));
    EXPECT_FALSE(IsNetworkPayloadSizeValid(MAX_NETWORK_MESSAGE_PAYLOAD_SIZE + 1));
}

TEST(Wave7Sdk17_ReplicatedEntityPatchAndRemoval)
{
    auto& net = NetHost::GlobalManager();
    const auto id = NetHost::InstanceRegisterReplicatedEntity(net, 7, "sdk17", {1, 2, 3});
    const auto cleanup = Spark::MakeScopeExit([&] { NetHost::InstanceUnregisterReplicatedEntity(net, id); });
    const XMFLOAT3 velocity{3, 4, 5};
    const uint32_t area = 12;
    NetHost::InstanceUpdateReplicatedEntity(net, id, nullptr, nullptr, &velocity, &area);
    auto entries = NetHost::InstanceGetReplicatedEntities(net);
    const auto findId = [&](const auto& e) { return e.networkID == id; };
    const auto found = std::ranges::find_if(entries, findId);
    ASSERT_TRUE(found != entries.end());
    EXPECT_EQ(found->ownerID, 7u);
    EXPECT_EQ(found->areaId, area);
    EXPECT_EQ(found->position.y, 2.0f);
    EXPECT_EQ(found->velocity.z, 5.0f);
    NetHost::InstanceUnregisterReplicatedEntity(net, id);
    EXPECT_TRUE(std::ranges::none_of(NetHost::InstanceGetReplicatedEntities(net), findId));
}

TEST(Wave7Sdk17_ServerNullHandleDefaults)
{
    EXPECT_FALSE(NetHost::WorldServerStart(nullptr, {}));
    EXPECT_FALSE(NetHost::AreaServerStart(nullptr, {}));
    EXPECT_FALSE(NetHost::WorldServerIsRunning(nullptr));
    EXPECT_FALSE(NetHost::AreaServerIsRunning(nullptr));
    EXPECT_EQ(NetHost::WorldServerGetTotalPlayerCount(nullptr), 0u);
    EXPECT_EQ(NetHost::WorldServerRegisterAreaServer(nullptr, {}), Spark::Net::INVALID_AREA);
    EXPECT_FALSE(NetHost::WorldServerTransferPlayer(nullptr, 1, 2));
}

TEST(Wave7Sdk17_SamplePoseInterpolatesAndClears)
{
    Spark::Net::LagCompensation lag;
    lag.RecordSnapshot(1.0, {{7, {0, 0, 0}, 0.5f, 2.0f}});
    lag.RecordSnapshot(1.1, {{7, {2, 0, 0}, 0.5f, 2.0f}});
    Spark::Net::RewindPose pose{};
    ASSERT_TRUE(lag.SamplePose(7, 1.05, pose));
    EXPECT_NEAR(pose.pos[0], 1.0f, 0.001f);
    lag.Clear();
    EXPECT_FALSE(lag.SamplePose(7, 1.05, pose));
}

TEST(Wave7Sdk17_FailedReloadRestoresCommandOwner)
{
    auto& console = Spark::SimpleConsole::GetInstance();
    const bool running = console.IsInitialized();
    ASSERT_TRUE(running || console.Initialize());
    const auto cleanup = Spark::MakeScopeExit(
        [&]
        {
            console.UnregisterCommandsByOwner("sdk17-staged");
            console.UnregisterCommandsByOwner("sdk17-outgoing");
            if (!running)
                console.Shutdown();
        });
    for (bool automatic : {false, true})
    {
        int original = 0, staged = 0;
        const auto* name = automatic ? "sdk17_restore_sweep" : "sdk17_restore_explicit";
        {
            Spark::SimpleConsole::ScopedRegistrationOwner scope(console, "sdk17-outgoing");
            Host::ConsoleRegisterCommand(nullptr, name, CountInvocation, &original, "", "Game", "", false, &original);
        }
        {
            Spark::SimpleConsole::ScopedRegistrationOwner scope(console, "sdk17-staged");
            Host::ConsoleRegisterCommand(nullptr, name, CountInvocation, &staged, "", "Game", "", false, &staged);
            EXPECT_EQ(console.GetCommandOwner(name), "sdk17-staged");
            if (!automatic)
                Host::ConsoleUnregisterCommand(nullptr, name, &staged);
        }
        if (automatic)
            console.UnregisterCommandsByOwner("sdk17-staged");
        EXPECT_EQ(console.GetCommandOwner(name), "sdk17-outgoing");
        ASSERT_TRUE(console.ExecuteCommand(name));
        EXPECT_EQ(original, 1);
        EXPECT_EQ(staged, 0);
        Spark::SimpleConsole::ScopedRegistrationOwner scope(console, "sdk17-outgoing");
        Host::ConsoleUnregisterCommand(nullptr, name, &original);
        EXPECT_FALSE(Host::ConsoleHasCommand(nullptr, name));
    }
}

TEST(Wave7Sdk17_DbCallbackMayDestroyHandle)
{
    auto* db = Host::DbCreate();
    const auto cleanup = Spark::MakeScopeExit([&] { Host::DbDestroy(db); });
    auto destroy = [](const Spark::NativeDbQueryResult&, void* data)
    {
        auto& handle = *static_cast<Spark::NativeAsyncDatabase**>(data);
        Host::DbDestroy(std::exchange(handle, nullptr));
    };
    // Closed-pool failures become ready immediately but still dispatch on the pump.
    Host::DbAsyncQuery(db, 1, {}, destroy, &db);
    int callsAfterDestruction = 0;
    Host::DbAsyncTransaction(
        db, {}, [](const Spark::NativeDbQueryResult&, void* data) { ++*static_cast<int*>(data); },
        &callsAfterDestruction);
    EXPECT_TRUE(db != nullptr);
    Host::DbProcessCallbacks(db);
    EXPECT_TRUE(db == nullptr);
    EXPECT_EQ(callsAfterDestruction, 0);
}

TEST(Wave7Sdk17_MouseEdgesReadLatchedFrame)
{
    InputManager input;
    const Spark::NativeInput native(input);
    input.Update();
    input.HandleMessage(WM_RBUTTONDOWN, 0, 0);
    input.Update();
    ASSERT_TRUE(native.WasMouseButtonPressed(1));
    EXPECT_FALSE(native.WasMouseButtonReleased(1));
    input.Update();
    EXPECT_FALSE(native.WasMouseButtonPressed(1));
    input.HandleMessage(WM_RBUTTONUP, 0, 0);
    input.Update();
    EXPECT_TRUE(native.WasMouseButtonReleased(1));
    EXPECT_FALSE(native.IsMouseButtonDown(1));
}

TEST(Wave7Sdk17_PhysicsWithoutBackendClearsResults)
{
    PhysicsSystem physics;
    const Spark::NativePhysics native(physics);
    const XMFLOAT3 origin{0, 0, 0}, axis{1, 0, 0};
    std::vector<PhysicsBody*> hits{nullptr};
    EXPECT_FALSE(native.SphereOverlapFiltered(origin, 1, Spark::NativeCollisionLayers::All, hits));
    EXPECT_TRUE(hits.empty());
    EXPECT_FALSE(native.RaycastFiltered(origin, axis, 5, Spark::NativeCollisionLayers::All).hasHit);
    EXPECT_FALSE(native.CapsuleCastFiltered(0.5f, 2, origin, axis, Spark::NativeCollisionLayers::All).hasHit);
    EXPECT_FALSE(native.CreateDynamicBoxBody("test", 1, 1, origin, origin, {1, 1, 1}, 0.5f, 0, 0, 0));
}

TEST(Wave7Sdk17_GraphicsCacheLifetime)
{
    auto* first = Spark::NativeGraphics::CreateWorldMeshCache();
    auto* second = Spark::NativeGraphics::CreateWorldMeshCache();
    EXPECT_TRUE(first && second && first != second);
    Spark::NativeGraphics::DestroyWorldMeshCache(first);
    Spark::NativeGraphics::DestroyWorldMeshCache(second);
    Spark::NativeGraphics::DestroyWorldMeshCache(nullptr);
}

TEST(Wave7Sdk17_JsonLargeMagnitudesAndNonFiniteEmitValidJson)
{
    const Spark::Json::Value big(1.0e30);
    const Spark::Json::Value negBig(-1.0e30);
    Spark::Json::Value parsed;
    ASSERT_TRUE(Spark::Json::ParseStrict(Spark::Json::Stringify(big), &parsed));
    EXPECT_TRUE(std::abs(parsed.AsNumber() - 1.0e30) < 1.0e16);
    ASSERT_TRUE(Spark::Json::ParseStrict(Spark::Json::StringifyPretty(negBig), &parsed));
    EXPECT_TRUE(std::abs(parsed.AsNumber() + 1.0e30) < 1.0e16);

    const Spark::Json::Value nanVal(std::numeric_limits<double>::quiet_NaN());
    const Spark::Json::Value infVal(std::numeric_limits<double>::infinity());
    const Spark::Json::Value negInfVal(-std::numeric_limits<double>::infinity());
    EXPECT_EQ(Spark::Json::Stringify(nanVal), "null");
    EXPECT_EQ(Spark::Json::Stringify(infVal), "null");
    EXPECT_EQ(Spark::Json::Stringify(negInfVal), "null");
    EXPECT_EQ(Spark::Json::StringifyPretty(nanVal), "null");
    EXPECT_EQ(Spark::Json::StringifyPretty(infVal), "null");
    EXPECT_EQ(Spark::Json::StringifyPretty(negInfVal), "null");
}

TEST(Wave7Sdk17_DbDrainCompletesCallbacklessWritesAndCloseClearsPending)
{
    const auto path =
        std::filesystem::temp_directory_path() / ("sdk17-drain-" + Host::SecureRandomHexToken(12) + ".kv");
    auto* db = Host::DbCreate();
    const auto cleanup = Spark::MakeScopeExit(
        [&]
        {
            Host::DbDestroy(db);
            std::error_code ec;
            std::filesystem::remove(path, ec);
            auto lock = path;
            lock += ".lock";
            std::filesystem::remove(lock, ec);
        });
    Host::DbPrepareStatement(db, 1, "SET drain.counter ?0");
    Host::DbPrepareStatement(db, 2, "GET drain.counter");
    ASSERT_TRUE(Host::DbOpen(db, path.string(), 1));

    for (int i = 1; i <= 8; ++i)
    {
        Spark::NativeDbTransaction tx;
        tx.Append(1, {std::to_string(i)});
        Host::DbAsyncTransaction(db, tx, nullptr, nullptr);
    }
    Host::DbDrain(db);
    EXPECT_EQ(Host::DbGetPendingWrites(db), 0);
    const auto queried = Host::DbSyncQuery(db, 2);
    ASSERT_TRUE(queried.success && queried.HasRows());
    EXPECT_EQ(queried.rows[0].GetString(0), "8");

    int postCloseCallbacks = 0;
    Host::DbClose(db);
    Host::DbAsyncQuery(
        db, 2, {}, [](const Spark::NativeDbQueryResult&, void* data) { ++*static_cast<int*>(data); },
        &postCloseCallbacks);
    Host::DbClose(db);
    Host::DbProcessCallbacks(db);
    EXPECT_EQ(postCloseCallbacks, 0);
}

TEST(Wave7Sdk17_AudioBorrowedHandleSurvivesShutdownAndSlotStealWithoutVolumeSquaring)
{
#ifdef _WIN32
    const HRESULT comHr = ::CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const auto comCleanup = Spark::MakeScopeExit(
        [comHr]
        {
            if (comHr == S_OK || comHr == S_FALSE)
            {
                ::CoUninitialize();
            }
        });
#endif
    ::AudioEngine audio;
    if (FAILED(audio.Initialize(1)))
    {
        SKIP_TEST("No audio device available for XAudio2");
    }
    const auto cleanup = Spark::MakeScopeExit([&] { audio.Shutdown(); });

    (void)audio.Console_PlayTestSound("test_beep", false);
    audio.StopAllSounds();
    ASSERT_TRUE(Host::AudioHasSound(&audio, "test_beep"));

    audio.SetMasterVolume(0.5f);
    audio.SetSFXVolume(0.8f);
    void* firstHandle = Host::AudioPlaySound(&audio, "test_beep", 0.5f, 1.0f, true);
    ASSERT_TRUE(firstHandle != nullptr);
    EXPECT_TRUE(Host::AudioIsSourcePlayingForSound(&audio, firstHandle, "test_beep", true));

    Host::AudioSetSourceVolume(&audio, firstHandle, 0.25f);
    EXPECT_TRUE(Host::AudioIsSourcePlayingForSound(&audio, firstHandle, "test_beep", true));

    // Reuse the single pool slot with the same sound: firstHandle's generation must expire cleanly.
    audio.StopAllSounds();
    void* secondHandle = Host::AudioPlaySound(&audio, "test_beep", 0.7f, 1.0f, true);
    ASSERT_TRUE(secondHandle != nullptr);
    EXPECT_FALSE(Host::AudioIsSourcePlayingForSound(&audio, firstHandle, "test_beep", true));
    Host::AudioStopSound(&audio, firstHandle);
    EXPECT_TRUE(Host::AudioIsSourcePlayingForSound(&audio, secondHandle, "test_beep", true));

    // Shutdown frees m_audioSources; stale handles must fail closed without dereferencing freed memory.
    audio.Shutdown();
    EXPECT_FALSE(Host::AudioIsSourcePlayingForSound(&audio, secondHandle, "test_beep", true));
    Host::AudioSetSourceVolume(&audio, secondHandle, 0.4f);
    Host::AudioStopSound(&audio, secondHandle);
}
