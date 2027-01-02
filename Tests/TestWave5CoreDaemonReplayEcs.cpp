/**
 * @file TestWave5CoreDaemonReplayEcs.cpp
 * @brief Wave 5 regressions for core lifetimes, loading, geometry and daemon recovery.
 */
#include "TestFramework.h"
#include "Core/Platform.h"
#include "Audio/AudioEngine.h"
#include "Audio/MusicManager.h"
#include "Engine/ECS/Systems/ECSystems.h"
#include "Engine/LevelDesign/CSGSystem.h"
#include "Engine/Loading/LoadingScreen.h"
#include "Engine/Replay/ReplaySystem.h"
#include "Physics/PhysicsBody.h"
#include "Physics/PhysicsSystem.h"
#include "Utils/Serializer.h"

#include <algorithm>
#include <array>
#include <barrier>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#ifdef _WIN32
#include "OrchestrationService.h"
#include <windows.h>
#include <cwchar>
#endif

namespace Spark::Core::Lifecycle
{
    // Use the production lifecycle adapter without starting the entire game or opening an audio device.
    Spark::Audio::MusicManager::BackendCallbacks MakeMusicBackend(AudioEngine& audio);
} // namespace Spark::Core::Lifecycle

namespace
{
    template <typename T>
    concept CanBinaryWrite = requires(Spark::BinaryWriter& w, const T& v) { w.Write(v); };

    template <typename T>
    concept CanBinaryRead = requires(Spark::BinaryReader& r) { r.Read<T>(); };

    struct NonScalarAggregate
    {
        uint32_t a = 1;
        uint16_t b = 2;
    };
} // namespace

TEST(Wave5Core_ReplayEmptyHasNoSnapshot)
{
    static_assert(CanBinaryWrite<uint32_t> && CanBinaryRead<uint32_t>);
    static_assert(!CanBinaryWrite<NonScalarAggregate> && !CanBinaryRead<NonScalarAggregate>);

    AudioEngine offlineAudio;
    auto musicCallbacks = Spark::Core::Lifecycle::MakeMusicBackend(offlineAudio);
    Spark::Audio::MusicTrack invalidUtf8Track{};
    invalidUtf8Track.name = "bad_utf8";
    invalidUtf8Track.filepath = "\xFF\xFE\xC0\xAF.ogg";
    musicCallbacks.play(invalidUtf8Track, 0.0f);

    Spark::ReplaySystem replay;
    EXPECT_TRUE(replay.GetCurrentFrame() == nullptr);
    replay.StartRecording();
    EXPECT_TRUE(replay.GetCurrentFrame() == nullptr);
}

TEST(Wave5Core_ReplaySnapshotSurvivesGrowthAndRestart)
{
    Spark::ReplaySystem replay;
    replay.StartRecording();
    Spark::ReplayEntityState actor;
    actor.entityId = 42;
    replay.RecordFrame({actor}, 0.0f);
    const auto* snapshot = replay.GetCurrentFrame();
    ASSERT_TRUE(snapshot != nullptr);
    for (int index = 1; index <= 4096; ++index)
    {
        replay.RecordFrame({}, static_cast<float>(index));
    }
    EXPECT_EQ(replay.GetFrameCount(), 4097u);
    replay.StartRecording();
    replay.RecordFrame({}, 17.0f);
    EXPECT_EQ(snapshot->timestamp, 0.0f);
    ASSERT_EQ(snapshot->entities.size(), 1u);
    EXPECT_EQ(snapshot->entities.front().entityId, 42u);
    EXPECT_EQ(replay.GetCurrentFrame()->timestamp, 17.0f);
}

TEST(Wave5Core_ReplayThreadSnapshotsSurviveConcurrentReplacement)
{
    Spark::ReplaySystem replay;
    std::barrier rendezvous(2);
    bool intact = true;
    constexpr uint32_t rounds = 64;
    std::thread reader(
        [&]()
        {
            for (uint32_t i = 0; i < rounds; ++i)
            {
                rendezvous.arrive_and_wait();
                const auto* snapshot = replay.GetCurrentFrame();
                rendezvous.arrive_and_wait();
                rendezvous.arrive_and_wait();
                intact = intact && snapshot && snapshot->entities.size() == 1 &&
                         snapshot->entities.front().entityId == i && snapshot->timestamp == static_cast<float>(i);
            }
        });
    try
    {
        for (uint32_t i = 0; i < rounds; ++i)
        {
            Spark::ReplayEntityState actor;
            actor.entityId = i;
            replay.StartRecording();
            replay.RecordFrame({actor}, static_cast<float>(i));
            rendezvous.arrive_and_wait();
            rendezvous.arrive_and_wait();
            replay.StartRecording();
            replay.RecordFrame({}, 1000.0f);
            (void)replay.GetCurrentFrame();
            rendezvous.arrive_and_wait();
        }
    }
    catch (...)
    {
        // If recording throws, let the reader finish its remaining phases before unwinding.
        rendezvous.arrive_and_drop();
        reader.join();
        throw;
    }
    reader.join();
    EXPECT_TRUE(intact);
}

namespace
{
    EntityID AddAutoBody(World& world, PhysicsSystem& physics)
    {
        const auto entity = world.CreateEntity();
        world.AddComponent<Transform>(entity);
        world.AddComponent<RigidBodyComponent>(entity);
        Spark::ECS::PhysicsUpdateSystem sync{Spark::NonNull<PhysicsSystem*>(&physics)};
        sync.SyncBeforeStep(world);
        // A second sync must not duplicate ownership or the on_destroy subscription.
        sync.SyncBeforeStep(world);
        return entity;
    }
} // namespace

TEST(Wave5Core_DestroyEntityRemovesBodyAfterUpdateSystemDies)
{
    PhysicsSystem physics;
    ASSERT_TRUE(SUCCEEDED(physics.Initialize()));
    World world;
    const auto entity = AddAutoBody(world, physics);
    ASSERT_EQ(physics.GetBodies().size(), 1u);
    const auto retained = physics.GetBodies().front();
    world.DestroyEntity(entity);
    EXPECT_TRUE(physics.GetBodies().empty());
    EXPECT_TRUE(retained->GetOwningSystem() == nullptr);
}

TEST(Wave5Core_RemoveRigidBodyReleasesOnlyItsOwnBody)
{
    PhysicsSystem physics;
    ASSERT_TRUE(SUCCEEDED(physics.Initialize()));
    World world;
    const auto first = AddAutoBody(world, physics);
    const auto second = AddAutoBody(world, physics);
    ASSERT_EQ(physics.GetBodies().size(), 2u);
    world.RemoveComponent<RigidBodyComponent>(first);
    EXPECT_TRUE(world.GetRegistry().valid(first));
    ASSERT_EQ(physics.GetBodies().size(), 1u);
    EXPECT_TRUE(physics.GetBodies().front().get() ==
                world.GetComponent<RigidBodyComponent>(second)->physicsBodyHandle.As<PhysicsBody>());
    world.RemoveComponent<RigidBodyComponent>(second);
    EXPECT_TRUE(physics.GetBodies().empty());
}

TEST(Wave5Core_PhysicsShutdownBeforeWorldDetachesRetainedWrapper)
{
    World world;
    auto physics = std::make_unique<PhysicsSystem>();
    ASSERT_TRUE(SUCCEEDED(physics->Initialize()));
    const auto retainedEntity = AddAutoBody(world, *physics);
    const auto expiredEntity = AddAutoBody(world, *physics);
    ASSERT_EQ(physics->GetBodies().size(), 2u);
    const auto retained = physics->GetBodies().front();
    physics->Shutdown();
    physics.reset();
    EXPECT_TRUE(retained->GetOwningSystem() == nullptr);
    world.DestroyEntity(retainedEntity);
    world.RemoveComponent<RigidBodyComponent>(expiredEntity);
    EXPECT_FALSE(world.HasComponent<RigidBodyComponent>(expiredEntity));
}

TEST(Wave5Core_WorldTeardownReleasesAutoCreatedBodies)
{
    PhysicsSystem physics;
    ASSERT_TRUE(SUCCEEDED(physics.Initialize()));
    {
        World world;
        AddAutoBody(world, physics);
        ASSERT_EQ(physics.GetBodies().size(), 1u);
    }
    EXPECT_TRUE(physics.GetBodies().empty());
}

TEST(Wave5Core_ResetHandleReplacesBodyWithoutLeakingPreviousOne)
{
    PhysicsSystem physics;
    ASSERT_TRUE(SUCCEEDED(physics.Initialize()));
    World world;
    const auto entity = AddAutoBody(world, physics);
    ASSERT_EQ(physics.GetBodies().size(), 1u);
    const auto oldBody = physics.GetBodies().front();
    world.GetComponent<RigidBodyComponent>(entity)->physicsBodyHandle = nullptr;
    Spark::ECS::PhysicsUpdateSystem sync{Spark::NonNull<PhysicsSystem*>(&physics)};
    sync.SyncBeforeStep(world);
    ASSERT_EQ(physics.GetBodies().size(), 1u);
    EXPECT_TRUE(oldBody->GetOwningSystem() == nullptr);
    EXPECT_TRUE(physics.GetBodies().front() != oldBody);
    world.DestroyEntity(entity);
    EXPECT_TRUE(physics.GetBodies().empty());
}

TEST(Wave5Core_DestroyDoesNotRemoveBorrowedBody)
{
    PhysicsSystem physics;
    ASSERT_TRUE(SUCCEEDED(physics.Initialize()));
    World world;
    auto body = physics.CreateBody(PhysicsBodyDesc{});
    ASSERT_TRUE(body != nullptr);
    const auto entity = world.CreateEntity();
    world.AddComponent<Transform>(entity);
    world.AddComponent<RigidBodyComponent>(entity).physicsBodyHandle = Spark::PhysicsHandle(body.get());
    Spark::ECS::PhysicsUpdateSystem sync{Spark::NonNull<PhysicsSystem*>(&physics)};
    sync.SyncBeforeStep(world);
    world.DestroyEntity(entity);
    EXPECT_EQ(physics.GetBodies().size(), 1u);
    EXPECT_TRUE(body->GetOwningSystem() == &physics);
}

namespace
{
    using namespace Spark::LevelDesign;

    struct BrushSession
    {
        CSGSystem& csg = CSGSystem::GetInstance();
        BrushSession() { csg.Initialize(); }
        ~BrushSession() { csg.Shutdown(); }
    };

    void CheckFaces(const CSGSolid* solid, size_t expected)
    {
        ASSERT_TRUE(solid != nullptr);
        ASSERT_EQ(solid->faces.size(), expected);
        for (const auto& face : solid->faces)
        {
            EXPECT_TRUE(face.vertices.size() >= 3);
            for (const auto& vertex : face.vertices)
            {
                const auto& p = vertex.position;
                EXPECT_TRUE(std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z));
            }
        }
    }

    constexpr float kNan = std::numeric_limits<float>::quiet_NaN();
    constexpr float kInfinity = std::numeric_limits<float>::infinity();
} // namespace

TEST(Wave5Core_CylinderZeroSegmentsHasThreeSidesAndCaps)
{
    BrushSession session;
    auto& csg = session.csg;
    csg.SetCylinderSegments(0);
    CheckFaces(csg.GetBrush(csg.CreateBrush(BrushShape::Cylinder, {1, 2, 0})), 5);
}

TEST(Wave5Core_SphereZeroRingsAndSegmentsHasFiniteFaces)
{
    BrushSession session;
    auto& csg = session.csg;
    csg.SetSphereTessellation(0, 0);
    CheckFaces(csg.GetBrush(csg.CreateBrush(BrushShape::Sphere, {2, 0, 0})), 6);
}

TEST(Wave5Core_InvalidPrimitiveDimensionsReturnEmptySolids)
{
    BrushSession session;
    auto& csg = session.csg;
    for (float invalid : {0.0f, -1.0f, kNan, kInfinity})
    {
        CheckFaces(csg.GetBrush(csg.CreateBrush(BrushShape::Cylinder, {invalid, 1, 0})), 0);
        CheckFaces(csg.GetBrush(csg.CreateBrush(BrushShape::Cylinder, {1, invalid, 0})), 0);
        CheckFaces(csg.GetBrush(csg.CreateBrush(BrushShape::Sphere, {invalid, 0, 0})), 0);
    }
}

TEST(Wave5Core_ByteSwapScalarsAndEnums)
{
    enum class Code : uint16_t
    {
        Forward = 0x1234,
        Reverse = 0x3412
    };
    EXPECT_EQ(Spark::Detail::ByteSwap(uint32_t{0x12345678}), 0x78563412u);
    EXPECT_TRUE(Spark::Detail::ByteSwap(Code::Forward) == Code::Reverse);
    EXPECT_EQ(Spark::Detail::ByteSwap(uint8_t{37}), 37u);
}

TEST(Wave5Core_ByteSwapPreservesFieldOrderAndByteArrays)
{
    struct Fields
    {
        uint16_t first;
        uint16_t second;
    };
    const auto result = Spark::Detail::ByteSwap(Fields{0x1234, 0x5678});
    EXPECT_EQ(result.first, 0x1234);
    EXPECT_EQ(result.second, 0x5678);
    constexpr std::array<uint8_t, 4> bytes{1, 3, 5, 7};
    EXPECT_TRUE(Spark::Detail::ByteSwap(bytes) == bytes);
}

TEST(Wave5Core_LoadingCompletionWaitsForDisplayFrames)
{
    Spark::LoadingScreen screen;
    screen.SetMinimumDisplayTime(1.0f);
    screen.BeginLoading("fast");
    screen.AddTask("load", 1.0f,
                   [&]()
                   {
                       screen.AdvanceDisplayTime(0.25f);
                       EXPECT_FALSE(screen.IsReadyToDismiss());
                       return true;
                   });
    screen.Execute();
    EXPECT_TRUE(screen.GetState() == Spark::LoadingState::Completed);
    EXPECT_FALSE(screen.IsReadyToDismiss());
    screen.AdvanceDisplayTime(0.75f);
    EXPECT_TRUE(screen.IsReadyToDismiss());
    screen.BeginLoading("next");
    EXPECT_EQ(screen.GetElapsedDisplayTime(), 0.0f);
    EXPECT_FALSE(screen.IsReadyToDismiss());
}

TEST(Wave5Core_LoadingIgnoresInvalidDeltasAndClampsMinimum)
{
    Spark::LoadingScreen screen;
    screen.BeginLoading("invalid");
    for (float delta : {0.0f, -1.0f, kNan, kInfinity})
    {
        screen.AdvanceDisplayTime(delta);
    }
    EXPECT_EQ(screen.GetElapsedDisplayTime(), 0.0f);
    screen.SetMinimumDisplayTime(-2.0f);
    EXPECT_EQ(screen.GetMinimumDisplayTime(), 0.0f);
    EXPECT_FALSE(screen.IsReadyToDismiss());
    screen.AddTask("load", 1.0f, []() { return true; });
    screen.Execute();
    EXPECT_TRUE(screen.IsReadyToDismiss());
}

TEST(Wave5Core_CancelAndFailureCanDismissImmediately)
{
    Spark::LoadingScreen screen;
    screen.SetMinimumDisplayTime(60.0f);
    screen.BeginLoading("cancel");
    screen.Cancel();
    EXPECT_TRUE(screen.IsReadyToDismiss());
    screen.BeginLoading("failure");
    screen.AddTask("fail", 1.0f, []() { return false; });
    screen.Execute();
    EXPECT_TRUE(screen.GetState() == Spark::LoadingState::Failed);
    EXPECT_TRUE(screen.IsReadyToDismiss());
}

TEST(Wave5Core_MusicVolumeReachesEngineUntilDetached)
{
    using namespace Spark::Audio;
    AudioEngine audio;
    auto& music = MusicManager::GetInstance();
    auto& mixer = AudioBusMixer::GetInstance();
    const auto oldMaster = mixer.GetBusSettings(AudioBus::Master);
    const auto oldMusic = mixer.GetBusSettings(AudioBus::Music);
    mixer.SetBusSettings(AudioBus::Master, {0.5f, false, AudioBus::Master});
    mixer.SetBusSettings(AudioBus::Music, {1.0f, false, AudioBus::Master});
    music.Initialize();
    music.SetBackendCallbacks(Spark::Core::Lifecycle::MakeMusicBackend(audio));
    music.SetBusVolume(AudioBus::Music, 0.25f);
    EXPECT_NEAR(audio.GetMusicVolume(), 0.125f, 0.0001f);
    const float boundVolume = audio.GetMusicVolume();
    music.SetBackendCallbacks({});
    music.SetBusVolume(AudioBus::Music, 0.8f);
    EXPECT_EQ(audio.GetMusicVolume(), boundVolume);
    mixer.SetBusSettings(AudioBus::Music, oldMusic);
    mixer.SetBusSettings(AudioBus::Master, oldMaster);
    music.Shutdown();
}

TEST(Wave5Core_HeadlessMusicPlaybackIsSafe)
{
    using namespace Spark::Audio;
    AudioEngine audio;
    EXPECT_FALSE(audio.IsAvailable());
    auto& music = MusicManager::GetInstance();
    music.Initialize();
    auto backend = Spark::Core::Lifecycle::MakeMusicBackend(audio);
    EXPECT_TRUE(backend.play && backend.stop && backend.pause && backend.volume);
    music.SetBackendCallbacks(std::move(backend));
    MusicTrack track;
    track.name = "wave5-missing";
    track.filepath = "missing/wave5.wav";
    music.RegisterTrack(track);
    music.Play(track.name, 0.0f);
    music.Pause();
    music.Resume();
    music.Stop(0.0f);
    EXPECT_FALSE(music.IsPlaying());
    EXPECT_EQ(audio.GetActiveSourceCount(), 0u);
    music.SetBackendCallbacks({});
    music.Shutdown();
}

#ifdef _WIN32
namespace
{
    struct JournalProbe
    {
        PROCESS_INFORMATION child{};
        std::filesystem::path directory;

        ~JournalProbe()
        {
            if (child.hProcess)
            {
                if (::WaitForSingleObject(child.hProcess, 0) == WAIT_TIMEOUT)
                {
                    ::TerminateProcess(child.hProcess, 1);
                    ::WaitForSingleObject(child.hProcess, 5000);
                }
                ::CloseHandle(child.hThread);
                ::CloseHandle(child.hProcess);
            }
            if (!directory.empty())
            {
                std::error_code error;
                std::filesystem::remove(directory / "state.wal", error);
                std::filesystem::remove(directory / "state", error);
                std::filesystem::remove(directory, error);
            }
        }
    };
} // namespace

TEST(Wave5Core_DaemonJournalAdoptsDurableChild)
{
    using namespace Spark::Daemon;
    // The suspended child runs only this test, after journal adoption. Query the immediate job,
    // since graceful service destruction explicitly stops children independently of close policy.
    if (::GetEnvironmentVariableW(L"SPARK_WAVE5_JOB_PROBE", nullptr, 0) != 0)
    {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        ASSERT_TRUE(
            ::QueryInformationJobObject(nullptr, JobObjectExtendedLimitInformation, &limits, sizeof(limits), nullptr));
        EXPECT_EQ(limits.BasicLimitInformation.LimitFlags & JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE, 0u);
        return;
    }

    std::wstring executable(32768, L'\0');
    const DWORD length = ::GetModuleFileNameW(nullptr, executable.data(), static_cast<DWORD>(executable.size()));
    ASSERT_TRUE(length > 0 && length < executable.size());
    executable.resize(length);
    const std::filesystem::path image(executable);
    std::wstring command = L"\"" + executable + L"\" --quiet";
    // Keep dependency search paths intact without changing the parent runner's filters.
    std::vector<std::wstring> variables{L"SPARK_TEST_EXPECT_COUNT=1",
                                        L"SPARK_TEST_NAME_PREFIX=Wave5Core_DaemonJournalAdoptsDurableChild",
                                        L"SPARK_WAVE5_JOB_PROBE=1"};
    auto* block = ::GetEnvironmentStringsW();
    ASSERT_TRUE(block != nullptr);
    for (auto* entry = block; *entry; entry += std::wcslen(entry) + 1)
    {
        if (_wcsnicmp(entry, L"SPARK_TEST_", 11) != 0)
        {
            variables.emplace_back(entry);
        }
    }
    ::FreeEnvironmentStringsW(block);
    std::sort(variables.begin(), variables.end(),
              [](const auto& a, const auto& b) { return _wcsicmp(a.c_str(), b.c_str()) < 0; });
    std::wstring environment;
    for (const auto& variable : variables)
    {
        environment.append(variable).push_back(L'\0');
    }

    JournalProbe probe;
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    ASSERT_TRUE(::CreateProcessW(executable.c_str(), command.data(), nullptr, nullptr, FALSE,
                                 CREATE_UNICODE_ENVIRONMENT | CREATE_NEW_PROCESS_GROUP | CREATE_SUSPENDED,
                                 environment.data(), nullptr, &startup, &probe.child));
    FILETIME created{}, exited{}, kernel{}, user{};
    ASSERT_TRUE(::GetProcessTimes(probe.child.hProcess, &created, &exited, &kernel, &user));
    const auto root =
        std::filesystem::temp_directory_path() / ("wave5-journal-" + std::to_string(probe.child.dwProcessId));
    ASSERT_TRUE(std::filesystem::create_directory(root));
    probe.directory = root;

    OrchestrationConfig config;
    config.killOnDaemonExit = false;
    config.allowedExecutableRoots = {image.parent_path()};
    config.journalPath = root / "state";
    config.maximumGracefulStopMilliseconds = 500;
    OrchestrationJournalState state;
    auto& record = state.processes.emplace_back();
    record.definition.id = "wave5";
    record.definition.gracefulStopMilliseconds = 250;
    const auto utf8 = image.u8string();
    record.definition.executable.assign(utf8.begin(), utf8.end());
    record.status.id = record.definition.id;
    record.status.state = SupervisedProcessState::Running;
    record.status.processId = probe.child.dwProcessId;
    record.status.processStartToken = (static_cast<uint64_t>(created.dwHighDateTime) << 32) | created.dwLowDateTime;
    // A failed adoption must not launch an unfiltered replacement test runner.
    record.desiredRunning = false;
    ASSERT_TRUE(WriteOrchestrationJournal(config.journalPath, state));

    OrchestrationService service(config);
    const auto recovered = service.Snapshot();
    ASSERT_EQ(recovered.size(), 1u);
    ASSERT_EQ(recovered.front().processId, record.status.processId);
    ASSERT_TRUE(recovered.front().state == SupervisedProcessState::Running);
    ASSERT_EQ(::ResumeThread(probe.child.hThread), 1u);
    ASSERT_EQ(::WaitForSingleObject(probe.child.hProcess, 30000), WAIT_OBJECT_0);
    DWORD result = 1;
    ASSERT_TRUE(::GetExitCodeProcess(probe.child.hProcess, &result));
    EXPECT_EQ(result, 0u);
}
#endif
