/**
 * @file TestCodexServicesUpgrades.cpp
 * @brief Focused service boundary regressions for the isolated codex-services worktree.
 */

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#endif

#include "TestFramework.h"

#include "../SparkDaemon/src/BoundedWireCodec.h"
#include "../SparkDaemon/src/CollaborationProtocol.h"
#include "../SparkDaemon/src/OrchestrationProtocol.h"
#include "../SparkDaemon/src/ServiceValidation.h"
#include "../SparkAutomation/src/AutomationValidation.h"
#include "../SparkCrashReporter/src/CrashReporterValidation.h"
#include "AssetService.h"
#include "ControlService.h"
#include "DaemonServer.h"
#include "ShaderService.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

TEST(CodexServices_WireRejectsTruncationAndImpossibleCounts)
{
    Spark::Daemon::Wire::Writer writer;
    Spark::Daemon::Wire::WriteVersion(writer);
    EXPECT_TRUE(writer.WriteString("asset", 16));
    std::vector<uint8_t> bytes = writer.Take();
    Spark::Daemon::Wire::Reader complete(bytes);
    EXPECT_TRUE(Spark::Daemon::Wire::ReadVersion(complete));
    std::string decoded;
    EXPECT_TRUE(complete.ReadString(decoded, 16));
    EXPECT_EQ(decoded, std::string("asset"));
    EXPECT_TRUE(complete.Finished());
    EXPECT_FALSE(complete.CanHold(1, 1));
    EXPECT_FALSE(complete.CanHold(1, 0));

    bytes.pop_back();
    Spark::Daemon::Wire::Reader truncated(bytes);
    EXPECT_TRUE(Spark::Daemon::Wire::ReadVersion(truncated));
    EXPECT_FALSE(truncated.ReadString(decoded, 16));
}

TEST(CodexServices_CollaborationRejectsTrailingPayload)
{
    std::vector<uint8_t> encoded;
    EXPECT_TRUE(Spark::Daemon::EncodeBoolean(true, encoded));
    encoded.push_back(0);
    bool value = false;
    EXPECT_FALSE(Spark::Daemon::DecodeBoolean(encoded, value));
    EXPECT_FALSE(value);
}

TEST(CodexServices_OrchestrationRejectsCountWithoutRecords)
{
    Spark::Daemon::Wire::Writer writer;
    Spark::Daemon::Wire::WriteVersion(writer);
    writer.Write<uint32_t>(128);
    std::vector<Spark::Daemon::ProcessStatus> statuses;
    EXPECT_FALSE(Spark::Daemon::DecodeProcessStatuses(writer.Take(), statuses, 128));
    EXPECT_TRUE(statuses.empty());
}

TEST(CodexServices_AutomationRejectsMalformedNumbersAndEscapingScreenshots)
{
    uint32_t count = 7;
    EXPECT_FALSE(Spark::Automation::ParseInteger("-1", count, false));
    EXPECT_FALSE(Spark::Automation::ParseInteger("4294967296", count, false));
    EXPECT_FALSE(Spark::Automation::ParseInteger("12tail", count, false));
    EXPECT_EQ(count, uint32_t{7});
    EXPECT_TRUE(Spark::Automation::ParseInteger("12", count, false));
    EXPECT_EQ(count, uint32_t{12});
    const std::filesystem::path root = std::filesystem::current_path() / "automation-output";
    EXPECT_TRUE(Spark::Automation::IsConfinedScreenshot(root, root / "frame.png"));
    EXPECT_FALSE(Spark::Automation::IsConfinedScreenshot(root, root / ".." / "other.png"));

    const std::string utf8Sample = "prefix-\xE2\x9C\x93-ok";
    EXPECT_EQ(Spark::Automation::DiagnosticTailUtf8(utf8Sample, 5), std::string("-ok"));
    const std::string xmlEscaped = Spark::Automation::EscapeReportText(std::string("a\x1b[31m'b\"\xff", 10), true);
    EXPECT_TRUE(xmlEscaped.find('\x1b') == std::string::npos);
    EXPECT_TRUE(xmlEscaped.find("&apos;") != std::string::npos);
    const std::string jsonEscaped = Spark::Automation::EscapeReportText(std::string("x\xffy", 3), false);
    EXPECT_EQ(jsonEscaped, std::string("x\\ufffdy"));
}

TEST(CodexServices_DaemonRejectsOverflowAndControlBearingAssetKeys)
{
    uint64_t bytes = 17;
    EXPECT_FALSE(Spark::Daemon::ParseScaledUnsigned("-1", 1024, bytes));
    EXPECT_FALSE(Spark::Daemon::ParseScaledUnsigned("18446744073709551615", 1024, bytes));
    EXPECT_EQ(bytes, uint64_t{17});
    EXPECT_TRUE(Spark::Daemon::ParseScaledUnsigned("16", 1024, bytes));
    EXPECT_EQ(bytes, uint64_t{16384});
    EXPECT_TRUE(Spark::Daemon::IsValidAssetKey("Textures/brick.png"));
    EXPECT_FALSE(Spark::Daemon::IsValidAssetKey(""));
    EXPECT_FALSE(Spark::Daemon::IsValidAssetKey(std::string_view("bad\0key", 7)));
}

TEST(CodexServices_CrashArtifactNamesAndDiagnosticTextAreSanitized)
{
    EXPECT_TRUE(SparkCrashReporter::IsSafeArtifactLeaf("frame.png"));
    EXPECT_FALSE(SparkCrashReporter::IsSafeArtifactLeaf(".."));
    EXPECT_FALSE(SparkCrashReporter::IsSafeArtifactLeaf("frame.png:stream"));
    EXPECT_FALSE(SparkCrashReporter::IsSafeArtifactLeaf("CON.log"));
    EXPECT_FALSE(SparkCrashReporter::IsSafeArtifactLeaf("folder\\frame.png"));
    const std::string redacted = SparkCrashReporter::RedactDiagnosticText(
        "phase=ready\nAuthorization: Bearer abc\nhttps://user:pass@example.test/path?q=secret\nordinary note");
    EXPECT_TRUE(redacted.find("Bearer abc") == std::string::npos);
    EXPECT_TRUE(redacted.find("user:pass") == std::string::npos);
    EXPECT_TRUE(redacted.find("ordinary note") != std::string::npos);
}

TEST(CodexServices_DaemonServicesRejectMalformedRequests)
{
    Spark::Daemon::DaemonServer server;
    std::atomic<bool> stop{false};
    Spark::Daemon::ControlService control(stop);
    const auto malformedPing = control.HandleMessage(static_cast<uint16_t>(Spark::Daemon::ControlMessage::PingRequest),
                                                     std::vector<uint8_t>{1});
    ASSERT_TRUE(malformedPing.has_value());
    EXPECT_EQ(malformedPing->messageType, static_cast<uint16_t>(Spark::Daemon::ControlMessage::ErrorResponse));
    EXPECT_FALSE(stop.load());

    Spark::Daemon::AssetService assets;
    const auto badAsset = assets.HandleMessage(static_cast<uint16_t>(Spark::Daemon::AssetMessage::PutAssetRequest),
                                               std::vector<uint8_t>{1});
    ASSERT_TRUE(badAsset.has_value());
    EXPECT_EQ(badAsset->messageType, static_cast<uint16_t>(Spark::Daemon::ControlMessage::ErrorResponse));

    Spark::Daemon::ShaderService shaders;
    const auto badShader = shaders.HandleMessage(
        static_cast<uint16_t>(Spark::Daemon::ShaderMessage::PutCacheEntryRequest), std::vector<uint8_t>{1});
    ASSERT_TRUE(badShader.has_value());
    EXPECT_EQ(badShader->messageType, static_cast<uint16_t>(Spark::Daemon::ControlMessage::ErrorResponse));
    EXPECT_EQ(server.SnapshotStats().registeredIds.size(), size_t{0});
}

#ifdef SPARK_TEST_HAS_NETWORKING
#include "../SparkGateway/src/GatewayAreaControl.h"
#include "../SparkGateway/src/GatewayAreaControlState.h"
#include "../SparkGateway/src/GatewayCoordinator.h"
#include "../SparkGateway/src/GatewaySecurity.h"
#include "../SparkGateway/src/ServiceJson.h"
#include "../SparkServer/src/ServerApplication.h"
#include "../SparkServer/src/ServerHealth.h"

TEST(CodexServices_ServerRejectsInvalidPortAndEscapesBuildIdentity)
{
    const std::array<std::string_view, 2> invalidPort = {"--port", "65536"};
    EXPECT_FALSE(Spark::Server::ParseServerOptions(invalidPort).options.has_value());
    Spark::Server::ServerHealth health;
    health.build = {"v\"\n", "hash\\test", "dirty\rstate"};
    const std::string json = Spark::Server::FormatHealthJson(health);
    EXPECT_TRUE(json.find("v\\\"\\n") != std::string::npos);
    EXPECT_TRUE(json.find("hash\\\\test") != std::string::npos);
    EXPECT_TRUE(json.find("dirty\\rstate") != std::string::npos);
    const std::string invalidVersion(1, static_cast<char>(0xff));
    health.build.version = invalidVersion;
    EXPECT_TRUE(Spark::Server::FormatHealthJson(health).find("\\u00ff") != std::string::npos);
    const std::string malformedUtf8("\xff\xc0\xaf", 3);
    EXPECT_EQ(Spark::Services::EscapeJson(malformedUtf8), std::string("\\u00ff\\u00c0\\u00af"));
    const std::string validUtf8("\xc3\xa9", 2);
    EXPECT_EQ(Spark::Services::EscapeJson(validUtf8), validUtf8);
}

TEST(CodexServices_GatewayRejectsExtremeTimestampsAndMalformedFence)
{
    EXPECT_FALSE(
        Spark::Gateway::IsGatewayTimestampFresh(std::numeric_limits<int64_t>::max(), 1000, std::chrono::seconds(60)));
    EXPECT_FALSE(
        Spark::Gateway::IsGatewayTimestampFresh(std::numeric_limits<int64_t>::min(), 1000, std::chrono::seconds(60)));
    EXPECT_TRUE(Spark::Gateway::IsGatewayTimestampFresh(1001, 1000, std::chrono::milliseconds(1)));
    Spark::Gateway::KeyFileAuthenticator auth(std::vector<uint8_t>(32, 0x41));
    Spark::Gateway::AdmissionRequest request;
    request.clientId = 7;
    request.sessionId = "session";
    request.playerName = "Player";
    request.credential = auth.CreateCredential(request, std::numeric_limits<int64_t>::max(), 1);
    EXPECT_FALSE(auth.Authenticate(request).accepted);
    request.credential = auth.CreateCredential(request, std::numeric_limits<int64_t>::min(), 2);
    EXPECT_FALSE(auth.Authenticate(request).accepted);

    Spark::Gateway::AreaControlSessions sessions;
    sessions.emplace("kept",
                     Spark::Gateway::AreaControlSessionFence{1, Spark::Gateway::AreaControlPhase::Prepare, 1, 2});
    EXPECT_FALSE(Spark::Gateway::ParseAreaControlState("v2\n\"session\" 1 2 0 2\n", sessions));
    EXPECT_EQ(sessions.size(), size_t{1});
    EXPECT_EQ(Spark::Gateway::AreaControlAuditReasonName(Spark::Gateway::AreaControlAuditReason::Accepted),
              std::string_view("accepted"));
}

TEST(CodexServices_AreaFenceAllowsReturnAfterUnseenHandoff)
{
    // A observed A->B at epoch 1. It was uninvolved in B->C at epoch 2;
    // a valid C->A Prepare at epoch 3 must not depend on seeing epoch 2.
    const Spark::Gateway::AreaControlSessionFence atAreaA{1, Spark::Gateway::AreaControlPhase::Acknowledge, 1, 2};
    EXPECT_TRUE(Spark::Gateway::CanBeginAreaControlEpoch(atAreaA, 3, Spark::Gateway::AreaControlPhase::Prepare));
    EXPECT_FALSE(Spark::Gateway::CanBeginAreaControlEpoch(atAreaA, 1, Spark::Gateway::AreaControlPhase::Prepare));
    EXPECT_FALSE(Spark::Gateway::CanBeginAreaControlEpoch(atAreaA, 0, Spark::Gateway::AreaControlPhase::Prepare));
    EXPECT_FALSE(Spark::Gateway::CanBeginAreaControlEpoch(atAreaA, 3, Spark::Gateway::AreaControlPhase::Commit));
    auto unresolved = atAreaA;
    unresolved.phase = Spark::Gateway::AreaControlPhase::Transfer;
    EXPECT_FALSE(Spark::Gateway::CanBeginAreaControlEpoch(unresolved, 3, Spark::Gateway::AreaControlPhase::Prepare));
}

TEST(CodexServices_CoordinatorRejectsUnknownSession)
{
    class DenyingAuthenticator final : public Spark::Gateway::IGatewayAuthenticator
    {
      public:
        Spark::Gateway::AuthenticationResult Authenticate(const Spark::Gateway::AdmissionRequest&) override
        {
            return {false, {}, "denied"};
        }
        bool IsReady() const override { return true; }
    } auth;
    class UnavailableControl final : public Spark::Gateway::IAreaControlPlane
    {
      public:
        bool IsReady() const override { return false; }
        Spark::Gateway::HandoffOperationResult Prepare(const Spark::Gateway::HandoffCommand&) override
        {
            return Spark::Gateway::HandoffOperationResult::Unavailable;
        }
        Spark::Gateway::HandoffOperationResult Transfer(const Spark::Gateway::HandoffCommand&) override
        {
            return Spark::Gateway::HandoffOperationResult::Unavailable;
        }
        Spark::Gateway::HandoffOperationResult Commit(const Spark::Gateway::HandoffCommand&) override
        {
            return Spark::Gateway::HandoffOperationResult::Unavailable;
        }
        Spark::Gateway::HandoffOperationResult Acknowledge(const Spark::Gateway::HandoffCommand&) override
        {
            return Spark::Gateway::HandoffOperationResult::Unavailable;
        }
        Spark::Gateway::HandoffOperationResult Abort(const Spark::Gateway::HandoffCommand&) override
        {
            return Spark::Gateway::HandoffOperationResult::Unavailable;
        }
    } control;
    Spark::Net::WorldServer world;
    Spark::Gateway::GatewayCoordinator coordinator(world, auth, control);
    EXPECT_FALSE(coordinator.BeginHandoff("missing", 1).has_value());
    EXPECT_TRUE(coordinator.AdvanceHandoff("missing", 1) == Spark::Gateway::AdvanceResult::InvalidSession);
}

TEST(CodexServices_AreaControlEvictsOldestResolvedSessionAtCapacity)
{
    Spark::Gateway::AreaControlSessions sessions;
    sessions.emplace("inflight",
                     Spark::Gateway::AreaControlSessionFence{1, Spark::Gateway::AreaControlPhase::Commit, 1, 2});
    sessions.emplace("resolved-new",
                     Spark::Gateway::AreaControlSessionFence{5, Spark::Gateway::AreaControlPhase::Acknowledge, 1, 2});
    sessions.emplace("resolved-old",
                     Spark::Gateway::AreaControlSessionFence{2, Spark::Gateway::AreaControlPhase::Abort, 1, 2});

    const auto first = Spark::Gateway::EvictOldestResolvedAreaControlSession(sessions);
    ASSERT_TRUE(first.has_value());
    EXPECT_EQ(first->first, std::string("resolved-old"));
    EXPECT_TRUE(sessions.contains("inflight"));
    EXPECT_TRUE(sessions.contains("resolved-new"));

    const auto second = Spark::Gateway::EvictOldestResolvedAreaControlSession(sessions);
    ASSERT_TRUE(second.has_value());
    EXPECT_EQ(second->first, std::string("resolved-new"));
    EXPECT_FALSE(Spark::Gateway::EvictOldestResolvedAreaControlSession(sessions).has_value());
    EXPECT_EQ(sessions.size(), size_t{1});
}
#endif
