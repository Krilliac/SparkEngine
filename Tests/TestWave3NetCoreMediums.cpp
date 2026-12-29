// Production regressions for Wave 3A. Only the dedicated server's transport is substituted.
#include "TestFramework.h"

#include "Core/AssetValidator.h"
#include "Core/EngineConsoleCommands.h"
#include "Engine/Networking/ConnectionScope.h"
#include "Engine/Networking/ConnectionScopeFilter.h"
#include "Engine/Networking/GatewayWireProtocol.h"
#include "Engine/Networking/PacketValidator.h"
#ifdef ENABLE_NETWORKING
#include "Engine/Networking/AreaServer.h"
#include "Engine/Networking/DedicatedServer.h"
#include "Engine/Networking/INetworkRuntime.h"
#include "Engine/Networking/LagCompensation.h"
#include "Engine/Networking/NetworkEncryption.h"
#include "Engine/Networking/WorldServer.h"
#endif
#include "Engine/OnlineServices/OnlineServices.h"
#include "Engine/Coroutine/CoroutineScheduler.h"
#include "Engine/AI/AISystem.h"
#include "Engine/AI/ParallelPerception.h"
#include "Engine/ECS/Systems/Systems2D.h"
#include "Engine/Animation/RagdollSystem.h"
#include "Audio/MusicManager.h"
#include "Utils/ConsoleVariable.h"
#include "Utils/SparkConsole.h"
#include "Utils/TelemetrySpoolInternal.h"
#include "Utils/ScopeGuard.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <thread>
#ifdef _WIN32
#include <aclapi.h>
#else
#include <sys/stat.h>
#endif

namespace
{
    using namespace Spark::Net;
    constexpr float badTime = std::numeric_limits<float>::quiet_NaN();

    NetworkMessage Finish(std::string_view name)
    {
        NetworkMessage msg;
        msg.type = MessageType::ClientFinished;
        msg.payload = {static_cast<uint8_t>(name.size()), 0};
        msg.payload.insert(msg.payload.end(), name.begin(), name.end());
        return msg;
    }

    TEST(Wave3NetCore_ClientFinishedRequiresSingleLineUtf8)
    {
        PacketValidator validator;
        for (const char* name : {"a\nb", "a\rb", "a\tb", "a\x1b[31m", "a\x7f", "a\x9b", "a\xc2\x85"})
        {
            const auto result = validator.ValidatePacket(Finish(name), true, true);
            EXPECT_FALSE(result.valid);
            EXPECT_TRUE(result.violation == PacketViolation::BadString);
        }
        EXPECT_TRUE(validator.ValidatePacket(Finish("A\xe6\x98\x9f"), true, true).valid);
        EXPECT_TRUE(validator.ValidatePacket(Finish(""), true, true).valid);
        auto truncated = Finish("name");
        truncated.payload.pop_back();
        EXPECT_FALSE(validator.ValidatePacket(truncated, true, true).valid);
        EXPECT_EQ(validator.GetStatistics().rejectedBadString, 8u);
    }

    TEST(Wave3NetCore_PacketCountersAndLimitsUnderConcurrentUpdates)
    {
        PacketValidator validator;
        const auto msg = Finish("Player");
        auto worker = [&]
        {
            for (int i = 0; i < 500; ++i)
                (void)validator.ValidatePacket(msg, true, true);
        };
        {
            std::thread first(worker), second(worker);
            for (int i = 0; i < 100; ++i)
            {
                validator.SetMaxPayloadSize(i % 2 ? 4 : 128);
                validator.ResetStatistics();
                (void)validator.GetStatusString();
            }
            first.join();
            second.join();
        }
        validator.SetMaxPayloadSize(4);
        validator.ResetStatistics();
        {
            std::thread first(worker), second(worker);
            first.join();
            second.join();
        }
        const auto snapshot = validator.GetStatistics();
        validator.ResetStatistics();
        EXPECT_EQ(snapshot.totalValidated, 1000u);
        EXPECT_EQ(snapshot.totalRejected, 1000u);
        EXPECT_EQ(snapshot.rejectedTooLarge, 1000u);
        EXPECT_EQ(validator.GetStatistics().totalValidated, 0u);
    }

    TEST(Wave3NetCore_SpatialAndFilterScopesCoexist)
    {
        ConnectionScope filter;
        filter.radius = 5;
        SpatialConnectionScope spatial;
        spatial.SetScopeRadius(filter.radius);
        spatial.AddClient(3);
        spatial.SetClientViewpoint(3, 0, 0, 0);
        spatial.AddEntity(11, 3, 4, 0);
        spatial.AddEntity(12, 6, 0, 0);
        const auto initial = spatial.EvaluateScope(3);
        ASSERT_EQ(initial.entered.size(), 1u);
        EXPECT_EQ(initial.entered.front(), 11u);
        spatial.UpdateEntityPosition(11, 6, 0, 0);
        EXPECT_EQ(spatial.EvaluateScope(3).exited.size(), 1u);
        EXPECT_FALSE(spatial.IsInScope(3, 11));
    }

    TEST(Wave3NetCore_GatewayWireContract)
    {
        EXPECT_EQ(NETWORK_PACKET_MAGIC, 0x5350524Bu);
        EXPECT_TRUE((NETWORK_PACKET_MAGIC_BYTES == std::array<uint8_t, 4>{0x4b, 0x52, 0x50, 0x53}));
        EXPECT_EQ(NETWORK_WIRE_HEADER_SIZE, 23u);
        EXPECT_EQ(NETWORK_MAX_WIRE_HEADER_SIZE, 27u);
        EXPECT_EQ(NETWORK_FRAME_HANDSHAKE, 1u);
        EXPECT_EQ(NETWORK_FRAME_SEALED, 2u);
        EXPECT_EQ(MAX_NETWORK_MESSAGE_PAYLOAD_SIZE + NETWORK_FRAME_OVERHEAD + NETWORK_MAX_WIRE_HEADER_SIZE, 65507u);
        EXPECT_FALSE(IsNetworkPayloadSizeValid(MAX_NETWORK_MESSAGE_PAYLOAD_SIZE + 1));
    }

#ifdef ENABLE_NETWORKING
    class TickTransport final : public INetworkRuntime
    {
      public:
        bool Initialize() override { return true; }
        bool StartServer(uint16_t, int, const NetworkEndpointPolicy&, bool) override { return true; }
        void StopServer() override {}
        void Shutdown() override {}
        void Update(float) override {}
        void SendToClient(ClientID, const NetworkMessage&) override {}
        void SendToAll(const NetworkMessage&) override {}
        void SendToAllExcept(ClientID, const NetworkMessage&) override {}
        void RegisterHandler(MessageType, MessageHandler) override {}
        void ClearHandlers() override {}
        std::unordered_map<ClientID, ClientInfo> GetClients() const override { return {}; }
        NetworkStats GetStats() const override { return {}; }
        void KickClient(ClientID, const std::string&) override {}
    };

    TEST(Wave3NetCore_ServersRejectNonFiniteAndSubHertzRates)
    {
        for (float rate : {0.0f, -1.0f, 0.5f, badTime, std::numeric_limits<float>::infinity()})
        {
            AreaServer area;
            WorldServer world;
            TickTransport transport;
            DedicatedServer dedicated(transport);
            AreaServerConfig a;
            WorldServerConfig w;
            ServerConfig d;
            a.tickRate = w.tickRate = d.tickRate = rate;
            d.enableLogging = false;
            d.enableLanBroadcast = false;
            EXPECT_FALSE(area.Start(a));
            EXPECT_FALSE(world.Start(w));
            EXPECT_FALSE(dedicated.Start(d));
            EXPECT_FALSE(area.IsRunning() || world.IsRunning() || dedicated.IsRunning());
        }
    }

    TEST(Wave3NetCore_AreaRefreshesOnlyAdmittedClientActivity)
    {
        AreaServer area;
        NetworkMessage msg;
        msg.type = MessageType::Heartbeat;
        msg.senderID = 7;
        EXPECT_FALSE(area.ReceiveClientMessage(msg));
        area.AddClient(7);
        for (auto type : {MessageType::Heartbeat, MessageType::GameStateSync})
        {
            msg.type = type;
            const auto before = std::chrono::steady_clock::now();
            EXPECT_TRUE(area.ReceiveClientMessage(msg));
            const auto heartbeat = area.GetLastHeartbeatTime(7);
            ASSERT_TRUE(heartbeat.has_value());
            EXPECT_TRUE(*heartbeat >= before);
        }
        area.RemoveClient(7);
        EXPECT_FALSE(area.ReceiveClientMessage(msg));
    }

    TEST(Wave3NetCore_AreaQueueBoundedAndDeliveredOnce)
    {
        AreaServer area;
        NetworkMessage msg;
        msg.type = MessageType::GameStateSync;
        for (size_t i = 0; i < AreaServer::kMaxCrossAreaQueue + 5; ++i)
            area.SendCrossAreaMessage(8, msg);
        size_t count = 0;
        area.SetCrossAreaSender(
            [&](AreaID target, const NetworkMessage& sent)
            {
                if (target == 8 && sent.type == msg.type)
                    ++count;
                if (count == 1)
                    area.SendCrossAreaMessage(9, msg);
            });
        area.Tick(0.01f);
        EXPECT_EQ(count, 4096u);
        const auto pending = area.DrainCrossAreaMessages();
        ASSERT_EQ(pending.size(), 1u);
        EXPECT_EQ(pending.front().first, 9u);
        EXPECT_TRUE(area.DrainCrossAreaMessages().empty());
    }

    TEST(Wave3NetCore_WorldBroadcastIsNotAnInboundRequest)
    {
        WorldServer world;
        const auto source = world.RegisterAreaServer({});
        const auto target = world.RegisterAreaServer({});
        ASSERT_TRUE(world.HandlePlayerConnectToArea(42, "player", {}, source));
        ASSERT_TRUE(world.SetAreaOnline(target, false));
        EXPECT_FALSE(world.TransferPlayer(42, target));
        EXPECT_FALSE(world.TransferPlayer(42, INVALID_AREA));
        const auto session = world.GetPlayerSessionSnapshot(42);
        ASSERT_TRUE(session.has_value());
        EXPECT_FALSE(session->isTransferring);
        NetworkMessage msg;
        msg.type = MessageType::Disconnect;
        msg.senderID = 42;
        world.BroadcastToAllPlayers(msg);
        msg.type = MessageType::GameStateSync;
        world.BroadcastToAllAreas(msg);
        world.Tick(0.01f);
        EXPECT_EQ(world.GetTotalPlayerCount(), 1u);
        const auto batch = world.DrainOutboundBroadcasts();
        ASSERT_EQ(batch.size(), 2u);
        EXPECT_EQ(batch[0].targetClient, 42u);
        EXPECT_EQ(batch[0].targetArea, source);
        EXPECT_TRUE(batch[0].message.type == MessageType::Disconnect);
        EXPECT_TRUE(batch[1].message.type == MessageType::GameStateSync);
        EXPECT_EQ(batch[1].targetClient, INVALID_CLIENT);
    }

    TEST(Wave3NetCore_DedicatedMeasuresElapsedPeriodBetweenTicks)
    {
        TickTransport transport;
        DedicatedServer server(transport);
        ServerConfig config;
        config.endpointPolicy = NetworkEndpointPolicy::Loopback();
        config.enableLogging = false;
        config.enableLanBroadcast = false;
        config.tickRate = 60;
        ASSERT_TRUE(server.InitializeOnly(config));
        server.Tick(1.0f / 60);
        for (int i = 0; i < 5; ++i)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(16));
            server.Tick(0.001f);
        }
        const auto hz = server.GetStats().currentTickRate;
        EXPECT_GT(hz, 15.0f);
        EXPECT_LT(hz, 85.0f);
        server.Stop();
    }

    TEST(Wave3NetCore_RateLimiterBoundsRotatingAddresses)
    {
        RateLimiter limiter(2, 0);
        for (uint64_t i = 1; i <= 10000; ++i)
            (void)limiter.AllowPacket(i);
        EXPECT_EQ(limiter.GetTrackedClientCount(), 4096u);
        EXPECT_EQ(limiter.GetPacketCount(1), 0u);
        EXPECT_EQ(limiter.GetPacketCount(10000), 1u);
        EXPECT_TRUE(limiter.AllowPacket(10000));
        EXPECT_FALSE(limiter.AllowPacket(10000));
        limiter.ResetClient(10000);
        EXPECT_EQ(limiter.GetTrackedClientCount(), 4095u);
        limiter.Clear();
        EXPECT_EQ(limiter.GetTrackedClientCount(), 0u);
    }

    TEST(Wave3NetCore_RewindInterpolatesClampsAndRejectsNonFiniteData)
    {
        LagCompensation lag;
        lag.Configure(0.25f, 60);
        RewindPose start{7, {0, 0, 0}, 1, 2};
        RewindPose end{7, {8, 0, 0}, 1, 2, {0, 2, 0, 0}};
        lag.RecordSnapshot(1.0, {start});
        lag.RecordSnapshot(1.5, {end});
        lag.RecordSnapshot(badTime, {start});
        lag.RecordSnapshot(1.25, {start});
        RewindPose sample{};
        ASSERT_TRUE(lag.SamplePose(7, 1.375, sample));
        EXPECT_NEAR(sample.pos[0], 6.0f, 0.001f);
        EXPECT_NEAR(sample.orientation[1], 0.92388f, 0.001f);
        EXPECT_NEAR(sample.orientation[3], 0.38268f, 0.001f);
        ASSERT_TRUE(lag.SamplePose(7, -100, sample));
        EXPECT_NEAR(sample.pos[0], 4.0f, 0.001f);
        ASSERT_TRUE(lag.SamplePose(7, 2, sample));
        EXPECT_NEAR(sample.pos[0], 8.0f, 0.001f);
        EXPECT_FALSE(lag.SamplePose(7, badTime, sample));
        lag.Clear();
        start.pos[2] = badTime;
        lag.RecordSnapshot(2.0, {start});
        EXPECT_FALSE(lag.SamplePose(7, 2, sample));
    }
#endif

    TEST(Wave3NetCore_OnlineGuardSurvivesConcurrentDetach)
    {
        auto& manager = Spark::OnlineServices::OnlineServiceManager::GetInstance();
        manager.Initialize();
        auto* retained = manager.GetPlatform();
        ASSERT_TRUE(retained != nullptr);
        std::thread reader(
            [&]
            {
                for (int i = 0; i < 100; ++i)
                {
                    (void)retained->GetPlatformName();
                    (void)retained->FindSessions();
                }
            });
        manager.Shutdown();
        reader.join();
        EXPECT_FALSE(retained->Login("alice", ""));
        EXPECT_TRUE(retained->FindSessions().empty());
        retained->LeaveSession();
        retained->Logout();
        EXPECT_FALSE(retained->IsLoggedIn());
        EXPECT_TRUE(manager.GetPlatform() == nullptr);
    }

    TEST(Wave3NetCore_OnlineDeadlinesRejectExpiredSessionsAndTokens)
    {
        using namespace std::chrono;
        auto& manager = Spark::OnlineServices::OnlineServiceManager::GetInstance();
        manager.Initialize();
        auto done = Spark::MakeScopeExit([&] { manager.Shutdown(); });
        auto* platform = manager.GetPlatform();
        ASSERT_TRUE(platform != nullptr);
        EXPECT_FALSE(manager.LoginUntil("alice", "fixture", system_clock::now() - seconds(1)));
        EXPECT_FALSE(platform->IsLoggedIn());
        EXPECT_TRUE(manager.LoginUntil("alice", "fixture", system_clock::now() + minutes(1)));
        Spark::OnlineServices::SessionInfo session;
        session.expiresAt = system_clock::now() - seconds(1);
        EXPECT_FALSE(platform->CreateSession(session));
        EXPECT_TRUE(platform->FindSessions().empty());
        session.expiresAt = system_clock::now() + minutes(1);
        EXPECT_TRUE(platform->CreateSession(session));
        EXPECT_EQ(platform->FindSessions().size(), 1u);
        const auto expiry = system_clock::now() + milliseconds(100);
        ASSERT_TRUE(manager.LoginUntil("alice", "fixture", expiry));
        std::this_thread::sleep_until(expiry);
        EXPECT_FALSE(platform->IsLoggedIn());
        EXPECT_FALSE(platform->CreateSession(session));
        EXPECT_TRUE(platform->GetCurrentSession().sessionId.empty());
    }

    Spark::GameCoroutine ThrowAfterWait(int& count)
    {
        co_await Spark::WaitForSeconds(badTime);
        ++count;
        throw std::runtime_error("coroutine failure");
    }

    TEST(Wave3NetCore_CoroutineReentrantStopStartAndExceptions)
    {
        auto& scheduler = Spark::CoroutineScheduler::GetInstance();
        scheduler.StopAll();
        auto cleanup = Spark::MakeScopeExit([&] { scheduler.StopAll(); });
        int count = 0;
        scheduler.StartCoroutine("parent")
            .Do(
                [&]
                {
                    scheduler.StopCoroutine("child");
                    scheduler.StopAll();
                    scheduler.StartCoroutine("bad").Do([] { throw std::runtime_error("failure"); });
                    scheduler.StartCoroutine("later").WaitForSeconds(badTime).WaitForSeconds(-1).Do([&] { ++count; });
                    scheduler.Schedule("native", ThrowAfterWait(count));
                    scheduler.Update(0.01f);
                })
            .Do([&] { count += 100; });
        scheduler.StartCoroutine("child").Do([&] { count += 100; });
        scheduler.Update(0.01f);
        EXPECT_EQ(count, 0);
        EXPECT_EQ(scheduler.ActiveCount(), 3u);
        scheduler.Update(0.01f);
        EXPECT_EQ(count, 1);
        scheduler.Update(0.01f);
        EXPECT_EQ(count, 2);
        EXPECT_EQ(scheduler.ActiveCount(), 0u);
    }

    TEST(Wave3NetCore_AIClearInsideActionInvalidatesAgentHandles)
    {
        using namespace Spark::AI;
        World world;
        auto& registry = world.GetRegistry();
        const auto entity = registry.create();
        registry.emplace<Transform>(entity);
        auto& agent = registry.emplace<Spark::AI::AIComponent>(entity);
        AISystem ai;
        int ticks = 0;
        auto tree = std::make_unique<BehaviorTree>("wave3");
        tree->SetRoot(std::make_unique<ActionNode>("clear",
                                                   [&](float, Blackboard& bb)
                                                   {
                                                       ++ticks;
                                                       ai.ClearBehaviors();
                                                       bb.Set("completed", true);
                                                       return NodeStatus::Success;
                                                   }));
        ai.RegisterBehavior("wave3", std::move(tree));
        agent.behaviorTreeName = "wave3";
        ai.Update(world, 0.016f);
        EXPECT_EQ(ticks, 1);
        EXPECT_EQ(ai.GetRegisteredBehaviorCount(), 0u);
        ai.Update(world, 0.016f);
        EXPECT_FALSE(static_cast<bool>(agent.behaviorTreeHandle));
        EXPECT_EQ(ticks, 1);
    }

    TEST(Wave3NetCore_AIReleasesNavQueryWhenAgentIsDestroyed)
    {
        using namespace Spark::AI;
        auto& meshes = NavMeshManager::GetInstance();
        const bool created = !meshes.GetNavMesh("default");
        if (created)
        {
            ASSERT_TRUE(meshes.BuildNavMesh("default", {{0, 0, 0}, {0, 0, 20}, {20, 0, 0}}, {0, 1, 2}, {}));
        }
        auto cleanup = Spark::MakeScopeExit(
            [&]
            {
                if (created)
                    meshes.RemoveNavMesh("default");
            });
        World world;
        auto& registry = world.GetRegistry();
        const auto entity = registry.create();
        registry.emplace<Transform>(entity);
        registry.emplace<Spark::AI::AIComponent>(entity);
        AISystem ai;
        ai.Update(world, 0.016f);
        EXPECT_EQ(ai.GetOwnedNavQueryCount(), 1u);
        registry.destroy(entity);
        ai.Update(world, 0.016f);
        EXPECT_EQ(ai.GetOwnedNavQueryCount(), 0u);
    }

    TEST(Wave3NetCore_PerceptionUsesDegreeYaw)
    {
        using namespace Spark::AI;
        World world;
        auto& registry = world.GetRegistry();
        const auto observer = registry.create();
        registry.emplace<Transform>(observer).rotation = {0, 90, 0};
        auto& perception = registry.emplace<PerceptionComponent>(observer);
        perception.sightFOV = 12;
        perception.sightRange = 20;
        const auto front = registry.create();
        registry.emplace<Transform>(front).position = {10, 0, 0};
        const auto side = registry.create();
        registry.emplace<Transform>(side).position = {0, 0, 10};
        ParallelPerceptionSystem system;
        system.Initialize({-50, -50, -50}, {50, 50, 50});
        system.RebuildSpatialIndex(world);
        system.UpdateAllAgents(world, 1.0f);
        EXPECT_TRUE(perception.GetMemory(static_cast<PerceptionEntityID>(front)) != nullptr);
        EXPECT_TRUE(perception.GetMemory(static_cast<PerceptionEntityID>(side)) == nullptr);
    }

    TEST(Wave3NetCore_CameraFollowBoundaries)
    {
        World world;
        auto& registry = world.GetRegistry();
        const auto target = registry.create();
        registry.emplace<Transform>(target).position = {10, 20, 0};
        const auto camera = registry.create();
        auto& position = registry.emplace<Transform>(camera).position;
        auto& follow = registry.emplace<Camera2D>(camera);
        follow.followTarget = static_cast<uint32_t>(target);
        follow.followSmoothing = 0;
        follow.deadZone = {0, 0};
        Spark::ECS::Camera2DFollowSystem system;
        system.Update(world, 0);
        EXPECT_TRUE(std::isfinite(position.x) && std::isfinite(position.y));
        EXPECT_EQ(position.x, 0.0f);
        follow.followSmoothing = 1;
        system.Update(world, 0.016f);
        EXPECT_EQ(position.x, 0.0f);
        follow.followSmoothing = 0;
        system.Update(world, 0.016f);
        EXPECT_EQ(position.x, 10.0f);
        EXPECT_EQ(position.y, 20.0f);
    }

    TEST(Wave3NetCore_AudioBusRejectsIndirectCycles)
    {
        using namespace Spark::Audio;
        auto& mixer = AudioBusMixer::GetInstance();
        const auto sfx = mixer.GetBusSettings(AudioBus::SFX);
        const auto ambient = mixer.GetBusSettings(AudioBus::Ambient);
        auto restore = Spark::MakeScopeExit(
            [&]
            {
                mixer.SetBusParent(AudioBus::SFX, AudioBus::Master);
                mixer.SetBusSettings(AudioBus::Ambient, ambient);
                mixer.SetBusSettings(AudioBus::SFX, sfx);
            });
        EXPECT_TRUE(mixer.SetBusParent(AudioBus::Ambient, AudioBus::Master));
        EXPECT_TRUE(mixer.SetBusParent(AudioBus::SFX, AudioBus::Ambient));
        EXPECT_FALSE(mixer.SetBusParent(AudioBus::Ambient, AudioBus::SFX));
        EXPECT_TRUE(mixer.GetBusSettings(AudioBus::Ambient).parent == AudioBus::Master);
        EXPECT_TRUE(std::isfinite(mixer.GetEffectiveVolume(AudioBus::SFX)));
        EXPECT_EQ(mixer.GetEffectiveVolume(AudioBus::Count), 0.0f);
    }

    TEST(Wave3NetCore_MusicNotifiesAttachedBackend)
    {
        using namespace Spark::Audio;
        auto& music = MusicManager::GetInstance();
        const auto old = AudioBusMixer::GetInstance().GetBusVolume(AudioBus::Music);
        int plays = 0, stops = 0, pauses = 0, volumes = 0;
        float gain = 0.0f;
        music.Initialize();
        auto cleanup = Spark::MakeScopeExit(
            [&]
            {
                music.SetBackendCallbacks({});
                music.SetBusVolume(AudioBus::Music, old);
                music.UnregisterTrack("wave3");
                music.Shutdown();
            });
        music.SetBackendCallbacks({[&](const MusicTrack& track, float)
                                   {
                                       if (track.name == "wave3")
                                           ++plays;
                                   },
                                   [&](float) { ++stops; }, [&](bool) { ++pauses; },
                                   [&](float volume)
                                   {
                                       ++volumes;
                                       gain = volume;
                                   }});
        music.RegisterTrack({.name = "wave3", .filepath = "wave3.ogg"});
        music.Play("wave3", 0);
        const int before = volumes;
        music.SetBusVolume(AudioBus::Music, 0.4f);
        EXPECT_GT(volumes, before);
        music.Pause();
        music.Resume();
        music.Stop(0);
        EXPECT_EQ(plays, 1);
        EXPECT_EQ(pauses, 2);
        EXPECT_EQ(stops, 1);
        const float configured = gain;
        for (const float elapsed : {0.25f, 1.0f})
        {
            music.Play("wave3", 0);
            music.Stop(1);
            music.Update(elapsed);
            music.Play("wave3", 0);
            music.Update(1);
            EXPECT_NEAR(gain, configured, 0.0001f);
            EXPECT_NEAR(AudioBusMixer::GetInstance().GetBusVolume(AudioBus::Music), 0.4f, 0.0001f);
        }
    }

    TEST(Wave3NetCore_RagdollRequiresBoundPhysicsAndFiniteImpulses)
    {
        using namespace Spark::Animation;
        RagdollSystem system;
        RagdollDefinition def;
        def.AddBone("arm", {.mass = 2.0f});
        system.RegisterDefinition("single", def);
        system.ActivateRagdoll(7, "single", 0);
        EXPECT_FALSE(system.IsRagdollActive(7));
        int calls = 0;
        ASSERT_TRUE(system.BindBonePhysics(7, "arm", Spark::PhysicsHandle(&calls),
                                           [&](auto, const auto&)
                                           {
                                               ++calls;
                                               return true;
                                           }));
        EXPECT_TRUE(system.IsRagdollActive(7));
        system.ApplyImpulse(7, "unknown", {1, 0, 0});
        system.ApplyImpulse(7, "arm", {badTime, 0, 0});
        system.ApplyImpulse(7, "arm", {4, 0, 0});
        EXPECT_EQ(calls, 1);
        DirectX::XMFLOAT3 impulse{}, velocity{};
        ASSERT_TRUE(system.GetBoneMotion(7, "arm", impulse, velocity));
        EXPECT_EQ(impulse.x, 4.0f);
        EXPECT_EQ(velocity.x, 2.0f);
    }

    struct WaveFiles
    {
        std::filesystem::path directory =
            std::filesystem::temp_directory_path() /
            ("spark-wave3-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        WaveFiles()
        {
            if (!std::filesystem::create_directory(directory))
                throw std::runtime_error("test directory creation failed");
        }
        ~WaveFiles()
        {
            std::error_code ignored;
            std::filesystem::remove_all(directory, ignored);
        }
    };

    TEST(Wave3NetCore_SceneValidatorResolvesRelativeReferences)
    {
        WaveFiles files;
        const auto scene = files.directory / "fixture.sparkscene";
        std::ofstream(scene) << R"({"entities":[{"mesh":"missing.obj"}]})";
        Spark::SceneReferenceValidator validator;
        Spark::ValidationReport report;
        validator.ValidateAsset(scene, report);
        ASSERT_FALSE(report.results.empty());
        EXPECT_STR_CONTAINS(report.results.front().message, std::string("missing.obj"));
        std::ofstream(files.directory / "missing.obj") << "v 0 0 0\n";
        Spark::ValidationReport repaired;
        validator.ValidateAsset(scene, repaired);
        EXPECT_TRUE(repaired.results.empty());

        std::ofstream(scene) << "[Scene]\n[Object]\ntype=Mesh\nmodel=missing.obj\nmaterial=absent.mat\n";
        Spark::ValidationReport text;
        validator.ValidateAsset(scene, text);
        ASSERT_EQ(text.results.size(), 1u);
        EXPECT_STR_CONTAINS(text.results.front().message, std::string("absent.mat"));
    }

    TEST(Wave3NetCore_ShaderValidatorChecksSourceAndEntry)
    {
        WaveFiles files;
        const auto shader = files.directory / "fixture_ps.hlsl";
        Spark::ShaderCompilationValidator validator;
        for (const char* text :
             {"   ", "// main() {}", "float4 main() : SV_Target { return 1;", "float4 helper() { return 1; }"})
        {
            std::ofstream(shader) << text;
            Spark::ValidationReport report;
            validator.ValidateAsset(shader, report);
            EXPECT_FALSE(report.results.empty());
        }
        std::ofstream(shader) << "float4 main() : SV_Target { return float4(1,0,0,1); }";
        Spark::ValidationReport valid;
        validator.ValidateAsset(shader, valid);
        EXPECT_TRUE(valid.results.empty());
#ifdef _WIN32
        std::ofstream(shader) << "float4 main() : SV_Target { return missingVariable; }";
        Spark::ValidationReport syntax;
        validator.ValidateAsset(shader, syntax);
        EXPECT_FALSE(syntax.results.empty());
#endif
    }

    TEST(Wave3NetCore_CVarsRejectNonFiniteAndResetOnce)
    {
        Spark::CVar<float> value("wave3.scalar", 0.5f, Spark::CVarFlags::None, "", 0.0f, 1.0f);
        int changes = 0;
        value.OnChange([&](float, float) { ++changes; });
        value.Set(badTime);
        value.Set(std::numeric_limits<float>::infinity());
        EXPECT_EQ(value.Get(), 0.5f);
        value.Set(1.5f);
        EXPECT_EQ(value.Get(), 1.0f);
        value.ResetToDefault();
        value.ResetToDefault();
        EXPECT_EQ(changes, 2);
        Spark::CVar<std::string> text("wave3.string", "a");
        const std::string other(1000, 'b');
        std::thread writer(
            [&]
            {
                for (int i = 0; i < 500; ++i)
                {
                    text.Set(other);
                    text.ResetToDefault();
                }
            });
        bool intact = true;
        for (int i = 0; i < 500; ++i)
        {
            auto copy = text.Get();
            intact &= copy == "a" || copy == other;
        }
        writer.join();
        EXPECT_TRUE(intact);
        EXPECT_EQ(text.Get(), std::string("a"));
    }

    TEST(Wave3NetCore_ConsoleRedactsTyposTabsAndAliases)
    {
        auto& console = Spark::SimpleConsole::GetInstance();
        ASSERT_TRUE(console.Initialize());
        console.ExecuteCommand("rcon_passwrd topsecret");
        console.ExecuteCommand("rcon_password\ttab-value");
        console.ExecuteCommand("alias w3alias rcon_passwrd alias-value");
        const auto history = console.GetCommandHistory();
        ASSERT_TRUE(history.size() >= 3);
        for (size_t i = history.size() - 3; i < history.size(); ++i)
        {
            EXPECT_TRUE(history[i].find("topsecret") == std::string::npos);
            EXPECT_TRUE(history[i].find("tab-value") == std::string::npos);
            EXPECT_TRUE(history[i].find("alias-value") == std::string::npos);
        }
        console.SetAlias("w3alias", "rcon_passwrd embedded-value");
        const auto safe = console.RedactSensitiveArguments("w3alias\tmore-data");
        EXPECT_EQ(safe, std::string("w3alias <arguments-redacted>"));
        console.RemoveAlias("w3alias");
    }

    TEST(Wave3NetCore_MemoryBudgetRejectsNegativeAndOverflow)
    {
        auto& console = Spark::SimpleConsole::GetInstance();
        ASSERT_TRUE(console.Initialize());
        Spark::RegisterEngineConsoleCommands(nullptr, nullptr);
        const auto permission = console.GetCurrentPermissionLevel();
        auto restore = Spark::MakeScopeExit([&] { console.SetCurrentPermissionLevel(permission); });
        console.SetCurrentPermissionLevel(Spark::CommandPermission::Admin);
        console.ExecuteCommand("memory_budget wave3 -1");
        auto log = console.GetLogHistory();
        ASSERT_FALSE(log.empty());
        EXPECT_STR_CONTAINS(log.back().message, std::string("Invalid MB value"));
        console.ExecuteCommand("memory_budget wave3 18446744073709551615");
        log = console.GetLogHistory();
        ASSERT_FALSE(log.empty());
        EXPECT_STR_CONTAINS(log.back().message, std::string("exceeds addressable budget"));
    }

    TEST(Wave3NetCore_TelemetryAtomicReplacementIsOwnerOnly)
    {
        WaveFiles files;
        const auto artifact = files.directory / "events.bin";
        const auto staging = files.directory / "events.tmp";
        using namespace Spark::TelemetryDetail;
        // Start with a pre-existing file with inherited permissions. The new
        // contents and the new owner-only ACL must both survive publication.
        std::ofstream(artifact) << "old";
        const std::vector<uint8_t> payload(kHeaderBytes + 1, 0x42);
        ASSERT_TRUE(WriteOwnedFileAtomically(files.directory, artifact, staging, payload) ==
                    TelemetrySpoolResult::Success);
        EXPECT_FALSE(std::filesystem::exists(staging));
        std::vector<uint8_t> bytes;
        ASSERT_TRUE(ReadOwnedFile(artifact, payload.size(), bytes) == TelemetrySpoolResult::Success);
        EXPECT_TRUE(bytes == payload);
#ifdef _WIN32
        PSID owner = nullptr;
        PACL acl = nullptr;
        PSECURITY_DESCRIPTOR descriptor = nullptr;
        ASSERT_TRUE(GetNamedSecurityInfoW(artifact.c_str(), SE_FILE_OBJECT,
                                          OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION, &owner, nullptr, &acl,
                                          nullptr, &descriptor) == ERROR_SUCCESS);
        auto release = Spark::MakeScopeExit([&] { LocalFree(descriptor); });
        ASSERT_TRUE(owner && acl && acl->AceCount == 1);
        SECURITY_DESCRIPTOR_CONTROL control{};
        DWORD revision = 0;
        ASSERT_TRUE(GetSecurityDescriptorControl(descriptor, &control, &revision) != 0);
        EXPECT_TRUE((control & SE_DACL_PROTECTED) != 0);
        void* entry = nullptr;
        ASSERT_TRUE(GetAce(acl, 0, &entry) != 0);
        auto* ace = static_cast<ACCESS_ALLOWED_ACE*>(entry);
        EXPECT_TRUE(ace->Header.AceType == ACCESS_ALLOWED_ACE_TYPE);
        EXPECT_TRUE(EqualSid(owner, &ace->SidStart) != 0);
#else
        struct stat info
        {
        };
        ASSERT_TRUE(stat(artifact.c_str(), &info) == 0);
        EXPECT_EQ(info.st_mode & 0777, 0600);
#endif
    }
} // namespace
