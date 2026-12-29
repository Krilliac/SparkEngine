// Standalone production-source regressions for the Wave 2 physics/utility shard.
// test-registration: ignore (the integration owner registers this file in Tests/CMakeLists.txt).
#include "TestFramework.h"
#include "Utils/SparkConsole.h"
#include "Utils/ConsoleVariable.h"
#include "Utils/LockFreeRingAllocator.h"
#include "Utils/WorkSema.h"
#include "Utils/JobSystem.h"
#include "Utils/EntityEventBus.h"
#include "Utils/RingBuffer.h"
#include "Utils/ObjectPool.h"
#include <Spark/EventBus.h>
#include "Physics/PhysicsSystem.h"
#include "Physics/ClothSimulation.h"
#include "Physics/SoftBodyPhysics.h"
#include "Input/InputManager.h"
#include "Audio/AudioEngine.h"

#include <atomic>
#include <future>
#include <limits>
#include <memory>
#include <thread>

#ifdef SPARK_TEST_HAS_PHYSICS
#include <Jolt/Jolt.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/Collision/Shape/Shape.h>
#endif

namespace
{
    struct Wave2Event
    {
        int value = 0;
    };
} // namespace

TEST(Wave2PhysUtils_PlayerCannotWriteDefaultCVar)
{
    auto& console = Spark::SimpleConsole::GetInstance();
    console.Initialize();
    Spark::CVar<int> value("wave2.protected", 3);
    console.SetCurrentPermissionLevel(Spark::CommandPermission::Player);
    EXPECT_FALSE(console.ExecuteCommand("wave2.protected 8"));
    EXPECT_EQ(value.Get(), 3);
    console.SetCurrentPermissionLevel(Spark::CommandPermission::Developer);
}

TEST(Wave2PhysUtils_PlayerWritableCVar)
{
    auto& console = Spark::SimpleConsole::GetInstance();
    console.Initialize();
    Spark::CVar<int> value("wave2.public", 3, Spark::CVarFlags::PlayerWritable);
    console.SetCurrentPermissionLevel(Spark::CommandPermission::Player);
    EXPECT_TRUE(console.ExecuteCommand("wave2.public 8"));
    EXPECT_EQ(value.Get(), 8);
    console.SetCurrentPermissionLevel(Spark::CommandPermission::Developer);
}

TEST(Wave2PhysUtils_SensitiveCommandRequiresAdmin)
{
    auto& console = Spark::SimpleConsole::GetInstance();
    console.Initialize();
    int calls = 0;
    console.RegisterSensitiveCommand("wave2.secret",
                                     [&](const auto&)
                                     {
                                         ++calls;
                                         return std::string{};
                                     });
    console.SetCurrentPermissionLevel(Spark::CommandPermission::Player);
    EXPECT_FALSE(console.ExecuteCommand("wave2.secret hidden"));
    EXPECT_EQ(calls, 0);
    console.SetCurrentPermissionLevel(Spark::CommandPermission::Developer);
    console.UnregisterCommand("wave2.secret");
}

TEST(Wave2PhysUtils_UnknownSecretRedacted)
{
    auto& console = Spark::SimpleConsole::GetInstance();
    console.Initialize();
    EXPECT_TRUE(console.RedactSensitiveArguments("missing --token=hidden").find("hidden") == std::string::npos);
    EXPECT_TRUE(console.RedactSensitiveArguments("password=hidden").find("hidden") == std::string::npos);
    EXPECT_FALSE(console.ExecuteCommand("password=hidden"));
    const auto logs = console.GetLogHistory();
    ASSERT_FALSE(logs.empty());
    EXPECT_TRUE(logs.back().message.find("hidden") == std::string::npos);
}

TEST(Wave2PhysUtils_CVarRejectsNonFinite)
{
    Spark::CVar<float> value("wave2.finite", 1.0f, Spark::CVarFlags::None, "", 0.0f, 2.0f);
    EXPECT_FALSE(value.SetFromString("nan"));
    value.Set(std::numeric_limits<float>::infinity());
    EXPECT_EQ(value.Get(), 1.0f);
}

TEST(Wave2PhysUtils_CVarStringConcurrentReadWrite)
{
    Spark::CVar<std::string> value("wave2.string", "initial");
    std::thread writer(
        [&]
        {
            for (int i = 0; i < 2000; ++i)
                value.Set(std::string(128, static_cast<char>('a' + i % 26)));
        });
    for (int i = 0; i < 2000; ++i)
        EXPECT_FALSE(value.Get().empty());
    writer.join();
}

TEST(Wave2PhysUtils_CVarResetNotifies)
{
    Spark::CVar<int> value("wave2.reset", 1);
    int notifications = 0;
    value.OnChange(
        [&](int oldValue, int newValue)
        {
            if (oldValue == 2 && newValue == 1)
                ++notifications;
        });
    value.Set(2);
    value.ResetToDefault();
    EXPECT_EQ(notifications, 1);
}

TEST(Wave2PhysUtils_RingAllocatorRejectsZero)
{
    Spark::LockFreeRingAllocator<64> ring;
    EXPECT_TRUE(ring.Allocate(0) == nullptr);
    ring.Free();
    EXPECT_TRUE(ring.IsEmpty());
}

TEST(Wave2PhysUtils_RingAllocatorWrapMarker)
{
    Spark::LockFreeRingAllocator<64> ring;
    ASSERT_TRUE(ring.Allocate(24) != nullptr);
    ASSERT_TRUE(ring.Allocate(8) != nullptr);
    ring.Free();
    ASSERT_TRUE(ring.Allocate(16) != nullptr);
    ring.Free();
    ring.Free();
    EXPECT_TRUE(ring.IsEmpty());
    EXPECT_EQ(ring.GetMetrics().totalFrees, 3u);
}

TEST(Wave2PhysUtils_WorkSemaMultiConsumer)
{
    Spark::WorkSema sema(0, 0);
    std::atomic<int> consumed{0};
    std::thread first(
        [&]
        {
            sema.Wait();
            ++consumed;
        });
    std::thread second(
        [&]
        {
            sema.Wait();
            ++consumed;
        });
    std::thread third(
        [&]
        {
            while (!sema.TryAcquire())
                std::this_thread::yield();
            ++consumed;
        });
    sema.Post(3);
    first.join();
    second.join();
    third.join();
    EXPECT_EQ(consumed.load(), 3);
    EXPECT_EQ(sema.GetCount(), 0);
    EXPECT_FALSE(sema.TryAcquire());
}

TEST(Wave2PhysUtils_EventBusClearDuringPublish)
{
    Spark::EventBus bus;
    int calls = 0;
    auto handle = bus.Subscribe<Wave2Event>(
        [&](const Wave2Event&)
        {
            ++calls;
            bus.ClearAll();
        });
    bus.Publish(Wave2Event{1});
    EXPECT_EQ(calls, 1);
    EXPECT_EQ(bus.SubscriberCount<Wave2Event>(), 0u);
}

TEST(Wave2PhysUtils_EntityBusClearAndHandleLifetime)
{
    Spark::EntitySubscriptionHandle handle;
    {
        auto bus = std::make_unique<Spark::EntityEventBus>();
        handle = bus->Subscribe<Wave2Event>(42, [&](const Wave2Event&) { bus->ClearAll(); });
        bus->Publish(42, Wave2Event{1});
    }
    EXPECT_FALSE(handle.IsActive());
    handle.Unsubscribe();
}

TEST(Wave2PhysUtils_JobSystemNestedOneWorker)
{
    auto& jobs = Spark::JobSystem::Get();
    const bool wasInitialized = jobs.IsInitialized();
    const uint32_t originalWorkers = jobs.GetWorkerCount();
    jobs.Shutdown();
    jobs.Initialize(1);
    std::atomic<int> calls{0};
    jobs.ParallelFor(0, 2, [&](int) { jobs.ParallelFor(0, 3, [&](int) { ++calls; }); });
    EXPECT_EQ(calls.load(), 6);
    jobs.Shutdown();
    jobs.Initialize(1);
    EXPECT_EQ(jobs.GetWorkerCount(), 1u);
    jobs.Shutdown();
    if (wasInitialized)
        jobs.Initialize(originalWorkers);
}

TEST(Wave2PhysUtils_RingBufferEmptyAndZeroCapacity)
{
    Spark::RingBuffer<int, 4> fixed;
    EXPECT_THROW(fixed.Back(), std::out_of_range);
    Spark::DynamicRingBuffer<int> dynamic(0);
    EXPECT_EQ(dynamic.Capacity(), 1u);
    dynamic.Push(7);
    EXPECT_EQ(dynamic.Back(), 7);
}

TEST(Wave2PhysUtils_ObjectPoolRejectsDuplicateRelease)
{
    Spark::ObjectPool<int, true> pool(1);
    int* item = pool.Acquire();
    ASSERT_TRUE(item != nullptr);
    pool.Release(item);
    pool.Release(item);
    EXPECT_EQ(pool.GetFreeCount(), 1u);
}

TEST(Wave2PhysUtils_ClothRejectsOversize)
{
    Spark::Physics::ClothSimulation cloth;
    Spark::Physics::ClothDescriptor desc;
    desc.width = 2049;
    desc.height = 2048;
    EXPECT_EQ(cloth.CreateCloth(desc), 0u);
}

TEST(Wave2PhysUtils_AudioCallbackCanReadSettings)
{
    AudioEngine audio;
    int calls = 0;
    audio.Console_RegisterStateCallback(
        [&]
        {
            (void)audio.Console_GetSettings();
            ++calls;
        });
    audio.Console_Set3DAudio(false);
    EXPECT_EQ(calls, 1);
}

TEST(Wave2PhysUtils_InputCallbackCanReadSettings)
{
    InputManager input;
    int calls = 0;
    input.Console_RegisterStateCallback(
        [&]
        {
            (void)input.Console_GetSettings();
            ++calls;
        });
    input.Console_SetMouseAcceleration(true);
    EXPECT_EQ(calls, 1);
}

#ifdef SPARK_TEST_HAS_PHYSICS
TEST(Wave2PhysUtils_MultiplePhysicsWorldsShareFactory)
{
    PhysicsSystem first;
    PhysicsSystem second;
    ASSERT_TRUE(SUCCEEDED(first.Initialize()));
    ASSERT_TRUE(SUCCEEDED(second.Initialize()));
    first.Shutdown();
    PhysicsBodyDesc desc;
    desc.name = "wave2.second-world";
    EXPECT_TRUE(second.CreateBody(desc) != nullptr);
    second.Shutdown();
}

TEST(Wave2PhysUtils_ReentrantTriggerBodyRemoval)
{
    PhysicsSystem physics;
    ASSERT_TRUE(SUCCEEDED(physics.Initialize()));
    PhysicsBodyDesc sensor;
    sensor.type = PhysicsBodyType::Static;
    sensor.mass = 0.0f;
    sensor.isTrigger = true;
    sensor.shape.dimensions = {6.0f, 6.0f, 6.0f};
    auto trigger = physics.CreateBody(sensor);
    ASSERT_TRUE(trigger != nullptr);
    PhysicsBodyDesc visitorDesc;
    visitorDesc.gravityFactor = 0.0f;
    auto visitor = physics.CreateBody(visitorDesc);
    ASSERT_TRUE(visitor != nullptr);
    int enters = 0;
    physics.SetTriggerCallback(
        [&](PhysicsBody*, PhysicsBody*, bool entered)
        {
            if (entered)
            {
                ++enters;
                physics.RemoveBody(visitor);
            }
        });
    physics.StepFixed(2);
    physics.StepFixed(2);
    EXPECT_EQ(enters, 1);
    physics.Shutdown();
}

TEST(Wave2PhysUtils_ScaledShapeAndShortHeightfield)
{
    PhysicsSystem physics;
    ASSERT_TRUE(SUCCEEDED(physics.Initialize()));
    PhysicsBodyDesc scaled;
    scaled.shape.type = CollisionShapeType::Scaled;
    scaled.shape.scale = {0.0f, 0.0f, 0.0f};
    EXPECT_TRUE(physics.CreateBody(scaled) != nullptr);
    PhysicsBodyDesc shortField;
    shortField.type = PhysicsBodyType::Static;
    shortField.mass = 0.0f;
    shortField.shape.type = CollisionShapeType::Heightfield;
    shortField.shape.heightfieldSamples = 4;
    shortField.shape.heightfieldData = {0.0f};
    auto fallback = physics.CreateBody(shortField);
    ASSERT_TRUE(fallback != nullptr);
    JPH::BodyLockRead lock(physics.GetJoltSystem()->GetBodyLockInterface(), JPH::BodyID(fallback->GetJoltBodyID()));
    ASSERT_TRUE(lock.Succeeded());
    EXPECT_TRUE(lock.GetBody().GetShape()->GetSubType() != JPH::EShapeSubType::HeightField);
    lock.ReleaseLock();
    physics.Shutdown();
}

TEST(Wave2PhysUtils_SoftBodyRejectsInvalidTriangle)
{
    PhysicsSystem physics;
    ASSERT_TRUE(SUCCEEDED(physics.Initialize()));
    SoftBodyDesc desc;
    desc.vertices.resize(3);
    desc.triangles = {0, 1, 9};
    auto soft = physics.CreateSoftBody(desc);
    ASSERT_TRUE(soft != nullptr);
    EXPECT_EQ(soft->GetJoltBodyID(), 0xFFFFFFFFu);
    soft.reset();
    physics.Shutdown();
}
#endif
