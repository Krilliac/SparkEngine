/**
 * @file TestWave7EngineHardening.cpp
 * @brief Wave 7 deterministic regression coverage for waiver-cliff governance,
 *        InstabilitySimulator seeded reproducibility and RAII cleanup,
 *        ScopedTimer invariants, and ScopeGuard exit semantics.
 *
 * Every test exercises real production headers with zero mirrored classes and
 * zero fixed-sleep timing assumptions.
 */

#include "TestFramework.h"
#include "TestWarnings.h"

#include "Engine/Networking/ClientPrediction.h"
#include "Engine/Networking/InstabilitySimulator.h"
#include "Utils/JsonUtils.h"
#include "Utils/ScopeGuard.h"
#include "Utils/ScopedTimer.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>
#include <string>
#include <vector>

namespace
{
    std::string ReadWaiversJsonText()
    {
        const std::filesystem::path waiversPath =
            std::filesystem::path(SPARK_TEST_SOURCE_DIR) / "Tests" / "test-warning-waivers.json";
        std::ifstream input(waiversPath, std::ios::binary);
        if (!input.is_open())
            return {};
        return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
    }

    bool IsIsoDate(const std::string& value)
    {
        if (value.size() != 10u)
            return false;
        for (size_t i = 0; i < value.size(); ++i)
        {
            if (i == 4u || i == 7u)
            {
                if (value[i] != '-')
                    return false;
            }
            else if (!std::isdigit(static_cast<unsigned char>(value[i])))
            {
                return false;
            }
        }
        return true;
    }

    Spark::Net::InstabilitySettings MakeSeededJitterSettings(uint64_t seed)
    {
        Spark::Net::InstabilitySettings settings{};
        settings.enabled = true;
        settings.latencyMs = 90.0f;
        settings.jitterMs = 20.0f;
        settings.packetLossPercent = 0.0f;
        settings.reorderPercent = 0.0f;
        settings.duplicatePercent = 0.0f;
        settings.seed = seed;
        return settings;
    }
} // namespace

// ============================================================================
// InstabilitySimulator determinism, clamping, lifecycle, and RAII cleanup
// ============================================================================

TEST(Wave7Hardening_InstabilitySimulatorSeededDelaySequenceIsReproducible)
{
    auto& simulator = Spark::Net::InstabilitySimulator::GetInstance();
    simulator.Shutdown();
    const auto cleanup = Spark::MakeScopeExit(
        [&simulator]()
        {
            simulator.SetSettings(Spark::Net::InstabilitySettings{});
            simulator.Shutdown();
        });

    const auto settings = MakeSeededJitterSettings(0x5EED2027ULL);
    simulator.SetSettings(settings);

    std::vector<float> runA;
    runA.reserve(16);
    for (int i = 0; i < 16; ++i)
        runA.push_back(simulator.GetDelayMs());

    simulator.SetSettings(settings);

    std::vector<float> runB;
    runB.reserve(16);
    for (int i = 0; i < 16; ++i)
        runB.push_back(simulator.GetDelayMs());

    ASSERT_EQ(runA.size(), runB.size());
    float minDelay = 1000.0f;
    float maxDelay = 0.0f;
    for (size_t i = 0; i < runA.size(); ++i)
    {
        EXPECT_NEAR(runA[i], runB[i], 0.0001f);
        EXPECT_GE(runA[i], 70.0f);
        EXPECT_LE(runA[i], 110.0f);
        minDelay = std::min(minDelay, runA[i]);
        maxDelay = std::max(maxDelay, runA[i]);
    }
    EXPECT_GT(maxDelay - minDelay, 1.0f);
}

TEST(Wave7Hardening_InstabilitySimulatorDistinctSeedsProduceDistinctStreams)
{
    auto& simulator = Spark::Net::InstabilitySimulator::GetInstance();
    simulator.Shutdown();
    const auto cleanup = Spark::MakeScopeExit(
        [&simulator]()
        {
            simulator.SetSettings(Spark::Net::InstabilitySettings{});
            simulator.Shutdown();
        });

    simulator.SetSettings(MakeSeededJitterSettings(0x11112222ULL));
    std::vector<float> streamA;
    streamA.reserve(16);
    for (int i = 0; i < 16; ++i)
        streamA.push_back(simulator.GetDelayMs());

    simulator.SetSettings(MakeSeededJitterSettings(0x33334444ULL));
    std::vector<float> streamB;
    streamB.reserve(16);
    for (int i = 0; i < 16; ++i)
        streamB.push_back(simulator.GetDelayMs());

    size_t differences = 0;
    for (size_t i = 0; i < streamA.size(); ++i)
    {
        if (std::abs(streamA[i] - streamB[i]) > 0.001f)
            ++differences;
    }
    EXPECT_GT(differences, static_cast<size_t>(0));
}

TEST(Wave7Hardening_InstabilitySimulatorRaiiRestoreResetsSettingsAndQueue)
{
    auto& simulator = Spark::Net::InstabilitySimulator::GetInstance();
    simulator.Shutdown();

    {
        const auto cleanup = Spark::MakeScopeExit(
            [&simulator]()
            {
                simulator.SetSettings(Spark::Net::InstabilitySettings{});
                simulator.Shutdown();
            });

        simulator.SetSettings(MakeSeededJitterSettings(0xCAFE2027ULL));
        simulator.QueuePacket({0x01, 0x02}, 100.0f);
        simulator.QueuePacket({0x03, 0x04}, 200.0f);
        simulator.QueuePacket({0x05, 0x06}, 300.0f);

        EXPECT_TRUE(simulator.GetSettings().enabled);
        EXPECT_EQ(simulator.GetQueuedPacketCount(), static_cast<size_t>(3));
    }

    const auto restored = simulator.GetSettings();
    EXPECT_FALSE(restored.enabled);
    EXPECT_NEAR(restored.latencyMs, 0.0f, 0.0001f);
    EXPECT_NEAR(restored.jitterMs, 0.0f, 0.0001f);
    EXPECT_EQ(restored.seed, static_cast<uint64_t>(0));
    EXPECT_EQ(simulator.GetQueuedPacketCount(), static_cast<size_t>(0));
    EXPECT_NEAR(simulator.GetDelayMs(), 0.0f, 0.0001f);
}

TEST(Wave7Hardening_InstabilitySimulatorClampsOutOfRangeSettings)
{
    auto& simulator = Spark::Net::InstabilitySimulator::GetInstance();
    simulator.Shutdown();
    const auto cleanup = Spark::MakeScopeExit(
        [&simulator]()
        {
            simulator.SetSettings(Spark::Net::InstabilitySettings{});
            simulator.Shutdown();
        });

    Spark::Net::InstabilitySettings extreme{};
    extreme.enabled = true;
    extreme.latencyMs = -15.0f;
    extreme.jitterMs = -5.0f;
    extreme.packetLossPercent = 150.0f;
    extreme.reorderPercent = -10.0f;
    extreme.duplicatePercent = 250.0f;
    extreme.reorderHoldMs = -2.0f;
    extreme.seed = 77ULL;
    simulator.SetSettings(extreme);

    const auto clamped = simulator.GetSettings();
    EXPECT_NEAR(clamped.latencyMs, 0.0f, 0.0001f);
    EXPECT_NEAR(clamped.jitterMs, 0.0f, 0.0001f);
    EXPECT_NEAR(clamped.packetLossPercent, 100.0f, 0.0001f);
    EXPECT_NEAR(clamped.reorderPercent, 0.0f, 0.0001f);
    EXPECT_NEAR(clamped.duplicatePercent, 100.0f, 0.0001f);
    EXPECT_NEAR(clamped.reorderHoldMs, 0.0f, 0.0001f);
    EXPECT_TRUE(simulator.ShouldDropPacket());
    EXPECT_FALSE(simulator.ShouldReorder());
    EXPECT_TRUE(simulator.ShouldDuplicate());
}

TEST(Wave7Hardening_InstabilitySimulatorDeliveryOrderAndLifecycleDiscard)
{
    auto& simulator = Spark::Net::InstabilitySimulator::GetInstance();
    simulator.Shutdown();
    const auto cleanup = Spark::MakeScopeExit(
        [&simulator]()
        {
            simulator.SetSettings(Spark::Net::InstabilitySettings{});
            simulator.Shutdown();
        });

    simulator.SetSettings(MakeSeededJitterSettings(99ULL));
    simulator.QueuePacket({0xAA}, 300.0f, false, 3, 1, 10);
    simulator.QueuePacket({0xBB}, 100.0f, false, 1, 2, 20);
    simulator.QueuePacket({0xCC}, 200.0f, false, 2, 1, 30);
    EXPECT_EQ(simulator.GetQueuedPacketCount(), static_cast<size_t>(3));

    const size_t discarded = simulator.DiscardPacketsThroughLifecycle(1);
    EXPECT_EQ(discarded, static_cast<size_t>(2));
    EXPECT_EQ(simulator.GetQueuedPacketCount(), static_cast<size_t>(1));

    auto tooEarly = simulator.GetReadyPackets(50.0f);
    EXPECT_EQ(tooEarly.size(), static_cast<size_t>(0));

    auto ready = simulator.GetReadyPackets(100.0f);
    ASSERT_EQ(ready.size(), static_cast<size_t>(1));
    EXPECT_EQ(ready[0].sequence, 1u);
    EXPECT_EQ(ready[0].lifecycleEpoch, static_cast<uint64_t>(2));
    EXPECT_EQ(ready[0].destinationKey, static_cast<uint64_t>(20));
    EXPECT_EQ(simulator.GetQueuedPacketCount(), static_cast<size_t>(0));
}

TEST(Wave7Hardening_ClientPredictionSeededReconciliationIsDeterministic)
{
    auto& simulator = Spark::Net::InstabilitySimulator::GetInstance();
    simulator.Shutdown();
    const auto cleanup = Spark::MakeScopeExit(
        [&simulator]()
        {
            simulator.SetSettings(Spark::Net::InstabilitySettings{});
            simulator.Shutdown();
        });

    simulator.SetSettings(MakeSeededJitterSettings(0x5EED2027ULL));

    Spark::ClientPrediction prediction;
    prediction.SetMaxPendingInputs(64);
    Spark::PredictedState localState;

    float minDelay = 1000.0f;
    float maxDelay = 0.0f;
    for (uint32_t tick = 0; tick < 8; ++tick)
    {
        Spark::PredictedInput input;
        input.moveDirection = {1.0f, 0.0f, 0.0f};
        input.timestamp = static_cast<float>(tick) * (1.0f / 60.0f);
        const uint32_t seq = prediction.RecordInput(input);
        prediction.ApplyPrediction(localState, input, 1.0f / 60.0f);

        const float authoritativeX = localState.position.x - 0.08f;
        std::vector<uint8_t> payload(sizeof(float));
        std::memcpy(payload.data(), &authoritativeX, sizeof(float));

        const float delayMs = simulator.GetDelayMs();
        minDelay = std::min(minDelay, delayMs);
        maxDelay = std::max(maxDelay, delayMs);
        simulator.QueuePacket(std::move(payload), static_cast<float>(tick) * 16.0f + delayMs, false, seq);
    }

    float currentTimeMs = 0.0f;
    int delivered = 0;
    float maxCorrection = 0.0f;
    while (delivered < 8 && currentTimeMs < 700.0f)
    {
        auto ready = simulator.GetReadyPackets(currentTimeMs);
        for (const auto& pkt : ready)
        {
            ASSERT_EQ(pkt.data.size(), sizeof(float));
            float authoritativeX = 0.0f;
            std::memcpy(&authoritativeX, pkt.data.data(), sizeof(float));

            Spark::PredictedState serverState = prediction.GetState();
            serverState.position.x = authoritativeX;
            serverState.lastProcessedInput = pkt.sequence;
            prediction.Reconcile(serverState, 1.0f / 60.0f);
            maxCorrection = std::max(maxCorrection, prediction.GetLastCorrectionMagnitude());
            ++delivered;
        }
        currentTimeMs += 4.0f;
    }

    EXPECT_EQ(delivered, 8);
    EXPECT_GT(maxCorrection, 0.01f);
    EXPECT_GE(minDelay, 69.0f);
    EXPECT_LE(maxDelay, 111.0f);
    EXPECT_GT(maxDelay - minDelay, 0.01f);
}

// ============================================================================
// ScopedTimer & ScopeGuard invariants (deterministic, no wall-clock sleeps)
// ============================================================================

TEST(Wave7Hardening_ScopedTimerReportsNameAndNonNegativeElapsed)
{
    bool callbackCalled = false;
    std::string reportedName;
    float reportedMs = -1.0f;
    float midElapsedMs = -1.0f;

    {
        Spark::ScopedTimer timer("Wave7TimerProbe",
                                 [&](const char* name, float ms)
                                 {
                                     callbackCalled = true;
                                     reportedName = name ? name : "";
                                     reportedMs = ms;
                                 });
        midElapsedMs = timer.ElapsedMs();
    }

    EXPECT_TRUE(callbackCalled);
    EXPECT_EQ(reportedName, std::string("Wave7TimerProbe"));
    EXPECT_GE(midElapsedMs, 0.0f);
    EXPECT_GE(reportedMs, 0.0f);
}

TEST(Wave7Hardening_ScopedTimerNestedOuterDominatesInner)
{
    std::vector<std::string> completionOrder;
    float outerMs = -1.0f;
    float innerMs = -1.0f;

    {
        Spark::ScopedTimer outer("OuterScope",
                                 [&](const char* name, float ms)
                                 {
                                     completionOrder.emplace_back(name);
                                     outerMs = ms;
                                 });
        {
            Spark::ScopedTimer inner("InnerScope",
                                     [&](const char* name, float ms)
                                     {
                                         completionOrder.emplace_back(name);
                                         innerMs = ms;
                                     });
            volatile uint64_t acc = 0;
            for (uint64_t i = 0; i < 4096; ++i)
                acc = acc + i;
        }
    }

    ASSERT_EQ(completionOrder.size(), static_cast<size_t>(2));
    EXPECT_EQ(completionOrder[0], std::string("InnerScope"));
    EXPECT_EQ(completionOrder[1], std::string("OuterScope"));
    EXPECT_GE(innerMs, 0.0f);
    EXPECT_GE(outerMs, innerMs);
}

TEST(Wave7Hardening_ScopeExitGuardRunsOnNormalExitAndRespectsDismiss)
{
    int exitCount = 0;
    int dismissedCount = 0;
    int rearmedCount = 0;
    int successCount = 0;
    int failCount = 0;

    {
        auto onExit = Spark::MakeScopeExit([&]() { ++exitCount; });
        auto dismissed = Spark::MakeScopeExit([&]() { ++dismissedCount; });
        dismissed.Dismiss();
        EXPECT_FALSE(dismissed.IsActive());

        auto rearmed = Spark::MakeScopeExit([&]() { ++rearmedCount; });
        rearmed.Dismiss();
        rearmed.Arm();
        EXPECT_TRUE(rearmed.IsActive());

        auto onSuccess = Spark::MakeScopeSuccess([&]() { ++successCount; });
        auto onFail = Spark::MakeScopeFail([&]() { ++failCount; });
    }

    EXPECT_EQ(exitCount, 1);
    EXPECT_EQ(dismissedCount, 0);
    EXPECT_EQ(rearmedCount, 1);
    EXPECT_EQ(successCount, 1);
    EXPECT_EQ(failCount, 0);
}

// ============================================================================
// Waiver-cliff & TestWarnings.h governance invariants
// ============================================================================

TEST(Wave7Hardening_WaiverJsonParsesStrictlyWithSchemaVersion3)
{
    const std::string raw = ReadWaiversJsonText();
    ASSERT_FALSE(raw.empty());

    Spark::Json::Value root;
    std::string parseError;
    const bool parsed = Spark::Json::ParseStrict(raw, &root, &parseError);
    ASSERT_TRUE(parsed);
    EXPECT_TRUE(parseError.empty());
    ASSERT_TRUE(root.IsObject());

    const auto version = root["schemaVersion"].TryAsInt();
    ASSERT_TRUE(version.has_value());
    EXPECT_EQ(*version, 3);
    EXPECT_TRUE(root["waivers"].IsArray());
    EXPECT_TRUE(root["assertionWaivers"].IsArray());
    EXPECT_TRUE(root["skipReasons"].IsArray());
    EXPECT_TRUE(root["dynamicSkips"].IsArray());
}

TEST(Wave7Hardening_AllWaiverExpiriesMeet20270630Floor)
{
    const std::string raw = ReadWaiversJsonText();
    ASSERT_FALSE(raw.empty());

    Spark::Json::Value root;
    std::string parseError;
    ASSERT_TRUE(Spark::Json::ParseStrict(raw, &root, &parseError));

    const std::string kExpiryFloor = "2027-06-30";
    const char* const kSections[] = {"waivers", "assertionWaivers", "skipReasons", "dynamicSkips"};

    size_t checkedExpiries = 0;
    for (const char* sectionName : kSections)
    {
        const auto& arr = root[sectionName];
        ASSERT_TRUE(arr.IsArray());
        for (size_t i = 0; i < arr.Size(); ++i)
        {
            const auto& entry = arr[i];
            ASSERT_TRUE(entry.IsObject());
            if (entry.HasKey("expires"))
            {
                ASSERT_TRUE(entry["expires"].IsString());
                const std::string& expiry = entry["expires"].AsString();
                EXPECT_TRUE(IsIsoDate(expiry));
                EXPECT_TRUE(expiry >= kExpiryFloor);
                EXPECT_NE(expiry, std::string("2026-12-31"));
                ++checkedExpiries;
            }
        }
    }

    // Prove the loop actually inspected the remaining waivers, assertion waivers,
    // and flaky skip reasons rather than passing vacuously on zero entries.
    EXPECT_GE(checkedExpiries, static_cast<size_t>(9));
}

TEST(Wave7Hardening_EngineContextSkipRetainsExpiringDeadline)
{
    const std::string raw = ReadWaiversJsonText();
    ASSERT_FALSE(raw.empty());

    Spark::Json::Value root;
    std::string parseError;
    ASSERT_TRUE(Spark::Json::ParseStrict(raw, &root, &parseError));

    const auto& skipReasons = root["skipReasons"];
    ASSERT_TRUE(skipReasons.IsArray());

    bool found = false;
    for (size_t i = 0; i < skipReasons.Size(); ++i)
    {
        const auto& entry = skipReasons[i];
        if (entry.IsObject() && entry["prefix"].IsString() &&
            entry["prefix"].AsString() == "an owned EngineContext is installed process-wide")
        {
            found = true;
            EXPECT_EQ(entry["kind"].AsString(), std::string("flaky"));
            EXPECT_EQ(entry["owner"].AsString(), std::string("editor"));
            EXPECT_TRUE(entry.HasKey("expires"));
            EXPECT_TRUE(entry["expires"].AsString() >= std::string("2027-06-30"));
        }
    }

    EXPECT_TRUE(found);
}

TEST(Wave7Hardening_TestWarningsRegistryMatchesWaiverJsonExactly)
{
    static_assert(g_testWarningPatternCount > 0, "TestWarnings.h must retain active timing-bound patterns");

    const std::string raw = ReadWaiversJsonText();
    ASSERT_FALSE(raw.empty());

    Spark::Json::Value root;
    std::string parseError;
    ASSERT_TRUE(Spark::Json::ParseStrict(raw, &root, &parseError));

    const auto& waivers = root["waivers"];
    ASSERT_TRUE(waivers.IsArray());
    EXPECT_EQ(g_testWarningPatternCount, waivers.Size());

    std::set<std::string> jsonPatterns;
    for (size_t i = 0; i < waivers.Size(); ++i)
    {
        const auto& entry = waivers[i];
        ASSERT_TRUE(entry.IsObject());
        const std::string& pattern = entry["pattern"].AsString();
        const std::string& owner = entry["owner"].AsString();
        const std::string& expires = entry["expires"].AsString();
        EXPECT_FALSE(pattern.empty());
        EXPECT_FALSE(owner.empty());
        EXPECT_TRUE(expires >= std::string("2027-06-30"));
        jsonPatterns.insert(pattern);
    }

    for (size_t i = 0; i < g_testWarningPatternCount; ++i)
    {
        const char* pattern = g_testWarningPatterns[i].pattern;
        const char* reason = g_testWarningPatterns[i].reason;
        ASSERT_TRUE(pattern != nullptr);
        ASSERT_TRUE(reason != nullptr);
        EXPECT_TRUE(pattern[0] != '\0');
        EXPECT_TRUE(reason[0] != '\0');
        EXPECT_TRUE(jsonPatterns.contains(pattern));
        EXPECT_TRUE(GetTestWarningReason(pattern) != nullptr);
    }

    EXPECT_TRUE(GetTestWarningReason("Wave7Hardening_UnregisteredTestName") == nullptr);
}

TEST(Wave7Hardening_DeflakedNetworkingIntegrationTestIsNotWaived)
{
    const char* const kDeflakedName = "Integration_NetworkingECS_ReplicationLatencyJitterPredictionReconciliation";
    EXPECT_TRUE(GetTestWarningReason(kDeflakedName) == nullptr);

    const std::string raw = ReadWaiversJsonText();
    ASSERT_FALSE(raw.empty());

    Spark::Json::Value root;
    std::string parseError;
    ASSERT_TRUE(Spark::Json::ParseStrict(raw, &root, &parseError));

    const auto& waivers = root["waivers"];
    ASSERT_TRUE(waivers.IsArray());
    for (size_t i = 0; i < waivers.Size(); ++i)
    {
        EXPECT_NE(waivers[i]["pattern"].AsString(), std::string(kDeflakedName));
    }
}
