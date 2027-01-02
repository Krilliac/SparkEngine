/**
 * @file TestWave8RuntimeLifecycle.cpp
 * @brief Wave 8 production-source regression coverage for BorrowedAudioHandleRegistry
 *        deterministic shutdown purge and cross-engine burst compaction, ModuleManager
 *        reverse-order startup rollback and re-entrant teardown idempotency, FreezeDetector
 *        configuration sanitization and restart state reset, and MemoryMonitor underflow
 *        protection, budget transitions, and session re-initialization cleanliness.
 *
 * Every test exercises real production headers and implementations with zero mirrored classes.
 */

#include "TestFramework.h"
#include "TestWarnings.h"

#include "Audio/AudioEngine.h"
#include "Core/FaultIsolation.h"
#include "Core/ModuleManager.h"
#include "Utils/FreezeDetector.h"
#include "Utils/MemoryDebugger.h"
#include "Utils/MemoryMonitor.h"
#include "Utils/ScopeGuard.h"
#include <Spark/NativeDiagnostics.h>
#include <Spark/Version.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <new>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace
{
    using Host = Spark::NativeDiagnostics;

    class Wave8NullEngineContext final : public Spark::IEngineContext
    {
      public:
        GraphicsEngine* GetGraphics() override { return nullptr; }
        const GraphicsEngine* GetGraphics() const override { return nullptr; }
        InputManager* GetInput() override { return nullptr; }
        const InputManager* GetInput() const override { return nullptr; }
        Timer* GetTimer() override { return nullptr; }
        const Timer* GetTimer() const override { return nullptr; }
        Spark::EventBus* GetEventBus() override { return nullptr; }
        const Spark::EventBus* GetEventBus() const override { return nullptr; }
        AudioEngine* GetAudio() override { return nullptr; }
        const AudioEngine* GetAudio() const override { return nullptr; }
        PhysicsSystem* GetPhysics() override { return nullptr; }
        const PhysicsSystem* GetPhysics() const override { return nullptr; }
        Spark::SaveSystem* GetSaveSystem() override { return nullptr; }
        const Spark::SaveSystem* GetSaveSystem() const override { return nullptr; }
        uint32_t GetEngineVersion() const override { return SPARK_ENGINE_VERSION_PACKED; }
        uint32_t GetSDKVersion() const override { return SPARK_SDK_VERSION; }
    };

    struct ModuleProbeEvents
    {
        std::vector<std::string> loadOrder;
        std::vector<std::string> unloadOrder;
        std::vector<std::string> destroyOrder;
    };

    class ProbeRuntimeModule final : public Spark::IModule
    {
      public:
        ProbeRuntimeModule(const char* name, int order, Spark::ModuleKind kind, ModuleProbeEvents* events)
            : m_name(name), m_loadOrder(order), m_kind(kind), m_events(events)
        {
        }

        void SetDependencies(std::vector<const char*> deps) { m_dependencies = std::move(deps); }
        void SetFailOnLoad(bool fail) { m_failOnLoad = fail; }
        void SetThrowOnLoad(bool shouldThrow) { m_throwOnLoad = shouldThrow; }
        void SetVetoCanUnload(bool veto) { m_vetoCanUnload = veto; }
        void SetThrowCanUnload(bool shouldThrow) { m_throwCanUnload = shouldThrow; }
        void SetThrowOnUnload(bool shouldThrow) { m_throwOnUnload = shouldThrow; }
        void SetThrowCallbacks(bool shouldThrow) { m_throwCallbacks = shouldThrow; }
        void SetReentrantManager(ModuleManager* manager) { m_reentrantManager = manager; }

        int GetLoadCalls() const { return m_loadCalls; }
        int GetUnloadCalls() const { return m_unloadCalls; }

        static void DestroyProbe(Spark::IModule* raw)
        {
            auto* self = static_cast<ProbeRuntimeModule*>(raw);
            if (!self)
            {
                return;
            }
            if (self->m_events && self->m_name)
            {
                self->m_events->destroyOrder.emplace_back(self->m_name);
            }
            ModuleManager* reentrant = self->m_reentrantManager;
            delete self;
            if (reentrant)
            {
                reentrant->UnloadAll();
            }
        }

        Spark::ModuleInfo GetModuleInfo() const override
        {
            Spark::ModuleInfo info{};
            info.name = m_name;
            info.version = "1.0.0";
            info.sdkVersion = m_sdkVersionOverride != 0 ? m_sdkVersionOverride : SPARK_SDK_VERSION;
            info.loadOrder = m_loadOrder;
            info.kind = m_kind;
            if (!m_dependencies.empty())
            {
                info.dependencies = m_dependencies.data();
                info.dependencyCount = static_cast<int>(m_dependencies.size());
            }
            return info;
        }

        bool OnLoad(Spark::IEngineContext*) override
        {
            ++m_loadCalls;
            if (m_events && m_name)
            {
                m_events->loadOrder.emplace_back(m_name);
            }
            if (m_throwOnLoad)
            {
                throw std::runtime_error("ProbeRuntimeModule OnLoad exception");
            }
            return !m_failOnLoad;
        }

        void OnUnload() override
        {
            ++m_unloadCalls;
            if (m_events && m_name)
            {
                m_events->unloadOrder.emplace_back(m_name);
            }
            if (m_reentrantManager)
            {
                m_reentrantManager->ShutdownAllAfterPreflight();
                m_reentrantManager->RollbackStartup();
            }
            if (m_throwOnUnload)
            {
                throw std::runtime_error("ProbeRuntimeModule OnUnload exception");
            }
        }

        bool CanUnload() override
        {
            if (m_throwCanUnload)
            {
                throw std::runtime_error("ProbeRuntimeModule CanUnload exception");
            }
            return !m_vetoCanUnload;
        }

        void OnUpdate(float) override
        {
            if (m_throwCallbacks)
            {
                throw std::runtime_error("ProbeRuntimeModule OnUpdate fault");
            }
        }

        void OnFixedUpdate(float) override
        {
            if (m_throwCallbacks)
            {
                throw std::runtime_error("ProbeRuntimeModule OnFixedUpdate fault");
            }
        }

        void OnRender() override
        {
            if (m_throwCallbacks)
            {
                throw std::runtime_error("ProbeRuntimeModule OnRender fault");
            }
        }

        void OnImGui() override
        {
            if (m_throwCallbacks)
            {
                throw std::runtime_error("ProbeRuntimeModule OnImGui fault");
            }
        }

        void OnResize(int, int) override
        {
            if (m_throwCallbacks)
            {
                throw std::runtime_error("ProbeRuntimeModule OnResize fault");
            }
        }

      private:
        const char* m_name = nullptr;
        int m_loadOrder = 1000;
        Spark::ModuleKind m_kind = Spark::ModuleKind::Addon;
        uint32_t m_sdkVersionOverride = 0;
        ModuleProbeEvents* m_events = nullptr;
        std::vector<const char*> m_dependencies;
        bool m_failOnLoad = false;
        bool m_throwOnLoad = false;
        bool m_vetoCanUnload = false;
        bool m_throwCanUnload = false;
        bool m_throwOnUnload = false;
        bool m_throwCallbacks = false;
        ModuleManager* m_reentrantManager = nullptr;
        int m_loadCalls = 0;
        int m_unloadCalls = 0;
    };

    Spark::FreezeDetectorConfig MakeFastWatchdogConfig()
    {
        Spark::FreezeDetectorConfig cfg{};
        cfg.warningThresholdSec = 0.008f;
        cfg.recoveryThresholdSec = 0.020f;
        cfg.crashThresholdSec = 10.0f;
        cfg.maxRecoveryAttempts = 3u;
        cfg.pollIntervalMs = 5u;
        cfg.generateDumpOnFreeze = false;
        cfg.terminateOnFreeze = false;
        cfg.enabled = true;
        return cfg;
    }
} // namespace

// ============================================================================
// Deliverable #1: BorrowedAudioHandleRegistry immediate purge & burst compaction
// ============================================================================

TEST(Wave8RuntimeLifecycle_AudioShutdownImmediatelyPurgesSubThresholdHandles)
{
    ::AudioEngine audio;
    Spark::Detail::InitializeHeadlessAudioPoolForTesting(audio, 32, "test_beep");
    const auto cleanup = Spark::MakeScopeExit([&audio]() { audio.Shutdown(); });

    ASSERT_TRUE(Host::AudioHasSound(&audio, "test_beep"));

    std::vector<void*> handles;
    handles.reserve(16);
    for (int i = 0; i < 16; ++i)
    {
        void* handle = Host::AudioPlaySound(&audio, "test_beep", 0.75f, 1.0f, true);
        ASSERT_TRUE(handle != nullptr);
        EXPECT_TRUE(Host::AudioIsSourcePlayingForSound(&audio, handle, "test_beep", true));
        handles.push_back(handle);
    }

    EXPECT_EQ(Spark::Detail::GetBorrowedAudioHandleCountForEngine(&audio), static_cast<std::size_t>(16));
    EXPECT_GE(Spark::Detail::GetRegisteredBorrowedAudioEngineCount(), static_cast<std::size_t>(1));

    // Sub-threshold (< 128) handles must be purged deterministically on Shutdown().
    audio.Shutdown();
    EXPECT_EQ(Spark::Detail::GetBorrowedAudioHandleCountForEngine(&audio), static_cast<std::size_t>(0));

    for (void* stale : handles)
    {
        EXPECT_FALSE(Host::AudioIsSourcePlayingForSound(&audio, stale, "test_beep", true));
        EXPECT_FALSE(Host::AudioIsSourcePlayingForSound(&audio, stale, "test_beep", false));
        Host::AudioSetSourceVolume(&audio, stale, 0.25f);
        Host::AudioSetSourceEffectiveVolume(stale, 0.25f);
        Host::AudioStopSound(&audio, stale);
    }
}

TEST(Wave8RuntimeLifecycle_AudioSameAddressReuseCannotCollideWithPurgedTokens)
{
    alignas(::AudioEngine) std::byte engineStorage[sizeof(::AudioEngine)];
    ::AudioEngine* activeSlot = nullptr;
    const auto slotCleanup = Spark::MakeScopeExit(
        [&activeSlot]()
        {
            if (activeSlot != nullptr)
            {
                activeSlot->~AudioEngine();
                activeSlot = nullptr;
            }
        });

    auto* firstEngine = new (engineStorage)::AudioEngine();
    activeSlot = firstEngine;
    Spark::Detail::InitializeHeadlessAudioPoolForTesting(*firstEngine, 4, "test_beep");

    std::vector<void*> retiredHandles;
    retiredHandles.reserve(4);
    for (int i = 0; i < 4; ++i)
    {
        void* handle = Host::AudioPlaySound(firstEngine, "test_beep", 0.8f, 1.0f, true);
        ASSERT_TRUE(handle != nullptr);
        EXPECT_TRUE(Host::AudioIsSourcePlayingForSound(firstEngine, handle, "test_beep", true));
        retiredHandles.push_back(handle);
    }
    EXPECT_EQ(Spark::Detail::GetBorrowedAudioHandleCountForEngine(firstEngine), static_cast<std::size_t>(4));

    const ::AudioEngine* retiredAddress = firstEngine;
    firstEngine->~AudioEngine();
    activeSlot = nullptr;
    EXPECT_EQ(Spark::Detail::GetBorrowedAudioHandleCountForEngine(retiredAddress), static_cast<std::size_t>(0));

    // Construct a fresh AudioEngine at the exact same address with fresh Generation==1 sources.
    auto* reusedEngine = new (engineStorage)::AudioEngine();
    activeSlot = reusedEngine;
    ASSERT_TRUE(reusedEngine == retiredAddress);
    Spark::Detail::InitializeHeadlessAudioPoolForTesting(*reusedEngine, 4, "test_beep");

    std::vector<void*> liveHandles;
    liveHandles.reserve(4);
    for (int i = 0; i < 4; ++i)
    {
        void* handle = Host::AudioPlaySound(reusedEngine, "test_beep", 0.9f, 1.0f, true);
        ASSERT_TRUE(handle != nullptr);
        liveHandles.push_back(handle);
    }
    EXPECT_EQ(reusedEngine->GetActiveSourceCount(), static_cast<std::size_t>(4));

    // Old tokens from the first lifetime must never match or disturb the reused AudioEngine.
    for (void* stale : retiredHandles)
    {
        EXPECT_FALSE(Host::AudioIsSourcePlayingForSound(reusedEngine, stale, "test_beep", true));
        Host::AudioSetSourceVolume(reusedEngine, stale, 0.0f);
        Host::AudioSetSourceEffectiveVolume(stale, 0.0f);
        Host::AudioStopSound(reusedEngine, stale);
    }

    EXPECT_EQ(reusedEngine->GetActiveSourceCount(), static_cast<std::size_t>(4));
    for (void* fresh : liveHandles)
    {
        EXPECT_TRUE(Host::AudioIsSourcePlayingForSound(reusedEngine, fresh, "test_beep", true));
    }
}

TEST(Wave8RuntimeLifecycle_AudioDeadHandleQueriesImmediatelyEraseStaleTokens)
{
    ::AudioEngine audio;
    Spark::Detail::InitializeHeadlessAudioPoolForTesting(audio, 8, "test_beep");
    const auto cleanup = Spark::MakeScopeExit([&audio]() { audio.Shutdown(); });

    void* hQuery = Host::AudioPlaySound(&audio, "test_beep", 0.8f, 1.0f, false);
    void* hVolume = Host::AudioPlaySound(&audio, "test_beep", 0.8f, 1.0f, false);
    void* hEffective = Host::AudioPlaySound(&audio, "test_beep", 0.8f, 1.0f, false);
    void* hStop = Host::AudioPlaySound(&audio, "test_beep", 0.8f, 1.0f, false);
    ASSERT_TRUE(hQuery != nullptr && hVolume != nullptr && hEffective != nullptr && hStop != nullptr);
    EXPECT_EQ(Spark::Detail::GetBorrowedAudioHandleCountForEngine(&audio), static_cast<std::size_t>(4));

    // All 4 underlying sources stop naturally before any 128-entry compaction sweep.
    audio.StopAllSounds();
    EXPECT_EQ(audio.GetActiveSourceCount(), static_cast<std::size_t>(0));

    EXPECT_FALSE(Host::AudioIsSourcePlayingForSound(&audio, hQuery, "test_beep", false));
    EXPECT_EQ(Spark::Detail::GetBorrowedAudioHandleCountForEngine(&audio), static_cast<std::size_t>(3));

    Host::AudioSetSourceVolume(&audio, hVolume, 0.5f);
    EXPECT_EQ(Spark::Detail::GetBorrowedAudioHandleCountForEngine(&audio), static_cast<std::size_t>(2));

    Host::AudioSetSourceEffectiveVolume(hEffective, 0.5f);
    EXPECT_EQ(Spark::Detail::GetBorrowedAudioHandleCountForEngine(&audio), static_cast<std::size_t>(1));

    Host::AudioStopSound(&audio, hStop);
    EXPECT_EQ(Spark::Detail::GetBorrowedAudioHandleCountForEngine(&audio), static_cast<std::size_t>(0));
}

TEST(Wave8RuntimeLifecycle_AudioTokenWraparoundSkipsZeroAndLiveTokens)
{
    ::AudioEngine audio;
    Spark::Detail::InitializeHeadlessAudioPoolForTesting(audio, 8, "test_beep");
    const auto cleanup = Spark::MakeScopeExit(
        [&audio]()
        {
            audio.Shutdown();
            Spark::Detail::SetNextBorrowedAudioHandleTokenForTesting(4096u);
        });

    Spark::Detail::SetNextBorrowedAudioHandleTokenForTesting(1u);
    void* pinnedAtOne = Host::AudioPlaySound(&audio, "test_beep", 0.7f, 1.0f, true);
    ASSERT_EQ(reinterpret_cast<uintptr_t>(pinnedAtOne), static_cast<uintptr_t>(1u));

    // Force wraparound across UINTPTR_MAX -> 0 -> 1 (already occupied) -> 2.
    Spark::Detail::SetNextBorrowedAudioHandleTokenForTesting(std::numeric_limits<uintptr_t>::max());
    void* atMax = Host::AudioPlaySound(&audio, "test_beep", 0.7f, 1.0f, true);
    void* afterWrap = Host::AudioPlaySound(&audio, "test_beep", 0.7f, 1.0f, true);

    ASSERT_TRUE(atMax != nullptr);
    ASSERT_TRUE(afterWrap != nullptr);
    EXPECT_EQ(reinterpret_cast<uintptr_t>(atMax), std::numeric_limits<uintptr_t>::max());
    EXPECT_NE(reinterpret_cast<uintptr_t>(afterWrap), static_cast<uintptr_t>(0u));
    EXPECT_NE(reinterpret_cast<uintptr_t>(afterWrap), static_cast<uintptr_t>(1u));

    // Both the pre-existing token=1 handle and the wrapped handles remain independently live.
    EXPECT_TRUE(Host::AudioIsSourcePlayingForSound(&audio, pinnedAtOne, "test_beep", true));
    EXPECT_TRUE(Host::AudioIsSourcePlayingForSound(&audio, atMax, "test_beep", true));
    EXPECT_TRUE(Host::AudioIsSourcePlayingForSound(&audio, afterWrap, "test_beep", true));
}

TEST(Wave8RuntimeLifecycle_AudioBurstOneShotCompactionPreservesLiveLoopingHandles)
{
    ::AudioEngine engineA;
    ::AudioEngine engineB;
    Spark::Detail::InitializeHeadlessAudioPoolForTesting(engineA, 16, "test_beep");
    Spark::Detail::InitializeHeadlessAudioPoolForTesting(engineB, 16, "test_beep");
    const auto cleanup = Spark::MakeScopeExit(
        [&engineA, &engineB]()
        {
            engineB.Shutdown();
            engineA.Shutdown();
        });

    std::vector<void*> loopingA;
    std::vector<void*> loopingB;
    for (int i = 0; i < 4; ++i)
    {
        void* handle = Host::AudioPlaySound(&engineA, "test_beep", 0.6f, 1.0f, true);
        ASSERT_TRUE(handle != nullptr);
        loopingA.push_back(handle);
    }
    for (int i = 0; i < 2; ++i)
    {
        const float pos[3] = {1.0f, 2.0f, 3.0f};
        void* handle = Host::AudioPlaySound3D(&engineB, "test_beep", pos, 0.6f, 1.0f, true);
        ASSERT_TRUE(handle != nullptr);
        loopingB.push_back(handle);
    }

    // Fire 260 (> 200) one-shot SFX bursts alternating across both engines without calling
    // AudioStopSound on the borrowed tokens. Each one-shot source finishes naturally via
    // RetireNonLoopingSourcesForTesting while the original 6 looping handles keep playing untouched.
    const std::vector<void*> originalLoopingA = loopingA;
    const std::vector<void*> originalLoopingB = loopingB;
    for (int burst = 0; burst < 260; ++burst)
    {
        ::AudioEngine& target = (burst % 2 == 0) ? engineA : engineB;
        void* oneShot = Host::AudioPlaySound(&target, "test_beep", 0.5f, 1.0f, false);
        ASSERT_TRUE(oneShot != nullptr);
        EXPECT_EQ(Spark::Detail::RetireNonLoopingSourcesForTesting(target), static_cast<std::size_t>(1));
    }

    // Cross-engine compaction must keep registry occupancy bounded well below the 128 sweep ceiling.
    EXPECT_LT(Spark::Detail::GetBorrowedAudioHandleCount(), static_cast<std::size_t>(128));
    EXPECT_EQ(engineA.GetActiveSourceCount(), static_cast<std::size_t>(4));
    EXPECT_EQ(engineB.GetActiveSourceCount(), static_cast<std::size_t>(2));

    for (std::size_t i = 0; i < originalLoopingA.size(); ++i)
    {
        void* handle = originalLoopingA[i];
        EXPECT_TRUE(Host::AudioIsSourcePlayingForSound(&engineA, handle, "test_beep", true));
        Host::AudioSetSourceVolume(&engineA, handle, 0.35f);
        EXPECT_TRUE(Host::AudioIsSourcePlayingForSound(&engineA, handle, "test_beep", true));
    }
    for (std::size_t i = 0; i < originalLoopingB.size(); ++i)
    {
        void* handle = originalLoopingB[i];
        EXPECT_TRUE(Host::AudioIsSourcePlayingForSound(&engineB, handle, "test_beep", true));
        Host::AudioSetSourceVolume(&engineB, handle, 0.45f);
        EXPECT_TRUE(Host::AudioIsSourcePlayingForSound(&engineB, handle, "test_beep", true));
    }
}

// ============================================================================
// Deliverable #2: ModuleManager startup rollback, reverse-order teardown & diagnostics
// ============================================================================

TEST(Wave8RuntimeLifecycle_ModuleManagerPartialInitRollsBackInStrictReverseOrder)
{
    ModuleProbeEvents events;
    Wave8NullEngineContext context;
    ModuleManager manager;

    auto* mod1 = new ProbeRuntimeModule("Wave8Mod1", 100, Spark::ModuleKind::Addon, &events);
    auto* mod2 = new ProbeRuntimeModule("Wave8Mod2", 200, Spark::ModuleKind::Addon, &events);
    auto* mod3 = new ProbeRuntimeModule("Wave8Mod3", 300, Spark::ModuleKind::Addon, &events);
    auto* mod4 = new ProbeRuntimeModule("Wave8Mod4", 400, Spark::ModuleKind::Addon, &events);
    mod3->SetFailOnLoad(true);
    mod4->SetDependencies({"Wave8Mod3"});

    ASSERT_TRUE(manager.RegisterModuleInstance(mod1, &ProbeRuntimeModule::DestroyProbe, "bin/Wave8Mod1.dll"));
    ASSERT_TRUE(manager.RegisterModuleInstance(mod2, &ProbeRuntimeModule::DestroyProbe, "bin/Wave8Mod2.dll"));
    ASSERT_TRUE(manager.RegisterModuleInstance(mod3, &ProbeRuntimeModule::DestroyProbe, "bin/Wave8Mod3.dll"));
    ASSERT_TRUE(manager.RegisterModuleInstance(mod4, &ProbeRuntimeModule::DestroyProbe, "bin/Wave8Mod4.dll"));

    EXPECT_FALSE(manager.InitializeAll(&context));
    EXPECT_EQ(manager.GetInitializedModuleCount(), static_cast<std::size_t>(2));
    ASSERT_EQ(events.loadOrder.size(), static_cast<std::size_t>(3));
    EXPECT_EQ(events.loadOrder[0], std::string("Wave8Mod1"));
    EXPECT_EQ(events.loadOrder[1], std::string("Wave8Mod2"));
    EXPECT_EQ(events.loadOrder[2], std::string("Wave8Mod3"));
    EXPECT_EQ(mod4->GetLoadCalls(), 0);
    EXPECT_EQ(mod3->GetUnloadCalls(), 0);

    // RollbackStartup must shut down ONLY initialized modules (#2 -> #1) in strict reverse order.
    manager.RollbackStartup();
    EXPECT_EQ(manager.GetInitializedModuleCount(), static_cast<std::size_t>(0));
    ASSERT_EQ(events.unloadOrder.size(), static_cast<std::size_t>(2));
    EXPECT_EQ(events.unloadOrder[0], std::string("Wave8Mod2"));
    EXPECT_EQ(events.unloadOrder[1], std::string("Wave8Mod1"));
    EXPECT_EQ(mod3->GetUnloadCalls(), 0);
    EXPECT_EQ(mod4->GetUnloadCalls(), 0);

    const auto evidence = manager.GetLifecycleEvidence();
    EXPECT_EQ(evidence.initialized, static_cast<uint64_t>(2));
    EXPECT_EQ(evidence.unloaded, static_cast<uint64_t>(2));
    EXPECT_EQ(evidence.loadFailures, static_cast<uint64_t>(1));
    EXPECT_EQ(evidence.rolledBack, static_cast<uint64_t>(2));
    EXPECT_EQ(evidence.lastFailureModule, std::string("Wave8Mod3"));
    EXPECT_STR_CONTAINS(evidence.lastRollbackReason, "Wave8Mod3");
    ASSERT_EQ(evidence.failedModules.size(), static_cast<std::size_t>(1));
    EXPECT_EQ(evidence.failedModules[0], std::string("Wave8Mod3"));
    ASSERT_EQ(evidence.teardownOrder.size(), static_cast<std::size_t>(2));
    EXPECT_EQ(evidence.teardownOrder[0], std::string("Wave8Mod2"));
    EXPECT_EQ(evidence.teardownOrder[1], std::string("Wave8Mod1"));

    // Calling RollbackStartup and UnloadAll repeatedly must be 100% idempotent.
    manager.RollbackStartup();
    EXPECT_EQ(events.unloadOrder.size(), static_cast<std::size_t>(2));

    manager.UnloadAll();
    EXPECT_EQ(manager.GetModuleCount(), static_cast<std::size_t>(0));
    EXPECT_EQ(events.destroyOrder.size(), static_cast<std::size_t>(4));

    manager.UnloadAll();
    EXPECT_EQ(manager.GetModuleCount(), static_cast<std::size_t>(0));
    EXPECT_EQ(events.destroyOrder.size(), static_cast<std::size_t>(4));
}

TEST(Wave8RuntimeLifecycle_ModuleManagerRollbackBypassesCanUnloadVetoAndIsolatesThrowingUnload)
{
    ModuleProbeEvents events;
    Wave8NullEngineContext context;
    ModuleManager manager;

    auto* mod1 = new ProbeRuntimeModule("Wave8VetoBase", 100, Spark::ModuleKind::Addon, &events);
    auto* mod2 = new ProbeRuntimeModule("Wave8ThrowingDependent", 200, Spark::ModuleKind::Addon, &events);
    mod1->SetVetoCanUnload(true);
    mod2->SetVetoCanUnload(true);
    mod2->SetThrowOnUnload(true);

    ASSERT_TRUE(manager.RegisterModuleInstance(mod1, &ProbeRuntimeModule::DestroyProbe, "Wave8VetoBase.dll"));
    ASSERT_TRUE(manager.RegisterModuleInstance(mod2, &ProbeRuntimeModule::DestroyProbe, "Wave8ThrowingDependent.dll"));
    ASSERT_TRUE(manager.InitializeAll(&context));

    EXPECT_FALSE(manager.CanShutdownAll());
    EXPECT_EQ(manager.GetInitializedModuleCount(), static_cast<std::size_t>(2));

    // Startup rollback bypasses CanUnload vetoes and continues to mod1 even when mod2::OnUnload throws.
    EXPECT_NO_THROW(manager.RollbackStartup());
    EXPECT_EQ(manager.GetInitializedModuleCount(), static_cast<std::size_t>(0));
    ASSERT_EQ(events.unloadOrder.size(), static_cast<std::size_t>(2));
    EXPECT_EQ(events.unloadOrder[0], std::string("Wave8ThrowingDependent"));
    EXPECT_EQ(events.unloadOrder[1], std::string("Wave8VetoBase"));

    const auto evidence = manager.GetLifecycleEvidence();
    EXPECT_EQ(evidence.rolledBack, static_cast<uint64_t>(2));
    EXPECT_EQ(evidence.unloaded, static_cast<uint64_t>(1));
    EXPECT_GE(evidence.faults, static_cast<uint64_t>(1));
    const auto* mod2Record = evidence.FindModule("Wave8ThrowingDependent");
    ASSERT_TRUE(mod2Record != nullptr);
    EXPECT_EQ(mod2Record->faults, static_cast<uint64_t>(1));
    EXPECT_STR_CONTAINS(mod2Record->lastFaultReason, "OnUnload threw");

    manager.UnloadAll();
    EXPECT_EQ(manager.GetModuleCount(), static_cast<std::size_t>(0));
}

TEST(Wave8RuntimeLifecycle_ModuleManagerReverseOrderHonorsActualInitSequenceAcrossWaves)
{
    ModuleProbeEvents events;
    Wave8NullEngineContext context;
    ModuleManager manager;

    // Initialize high-loadOrder module first, then register & initialize a lower-loadOrder module second.
    // SortModules places Wave8LowSortNum at index 0, so naive rbegin..rend teardown would unload in
    // forward initialization order instead of strict reverse initialization order.
    auto* firstInit = new ProbeRuntimeModule("Wave8HighSortNum", 500, Spark::ModuleKind::Addon, &events);
    ASSERT_TRUE(manager.RegisterModuleInstance(firstInit, &ProbeRuntimeModule::DestroyProbe));
    ASSERT_TRUE(manager.InitializeAll(&context));

    auto* secondInit = new ProbeRuntimeModule("Wave8LowSortNum", 100, Spark::ModuleKind::Addon, &events);
    ASSERT_TRUE(manager.RegisterModuleInstance(secondInit, &ProbeRuntimeModule::DestroyProbe));
    ASSERT_TRUE(manager.InitializeAll(&context));

    ASSERT_EQ(events.loadOrder.size(), static_cast<std::size_t>(2));
    EXPECT_EQ(events.loadOrder[0], std::string("Wave8HighSortNum"));
    EXPECT_EQ(events.loadOrder[1], std::string("Wave8LowSortNum"));

    manager.ShutdownAllAfterPreflight();
    ASSERT_EQ(events.unloadOrder.size(), static_cast<std::size_t>(2));
    EXPECT_EQ(events.unloadOrder[0], std::string("Wave8LowSortNum"));
    EXPECT_EQ(events.unloadOrder[1], std::string("Wave8HighSortNum"));

    manager.UnloadAll();
}

TEST(Wave8RuntimeLifecycle_ModuleManagerRejectsDuplicateNameAndNullContext)
{
    ModuleProbeEvents events;
    ModuleManager manager;

    EXPECT_FALSE(manager.RegisterModuleInstance(nullptr));

    auto* unnamed = new ProbeRuntimeModule("", 100, Spark::ModuleKind::Addon, &events);
    EXPECT_FALSE(manager.RegisterModuleInstance(unnamed, &ProbeRuntimeModule::DestroyProbe));
    EXPECT_STR_CONTAINS(manager.GetLastLoadError(), "ModuleInfo::name");

    auto* primary = new ProbeRuntimeModule("Wave8UniqueAddon", 100, Spark::ModuleKind::Addon, &events);
    ASSERT_TRUE(manager.RegisterModuleInstance(primary, &ProbeRuntimeModule::DestroyProbe));

    auto* duplicate = new ProbeRuntimeModule("Wave8UniqueAddon", 200, Spark::ModuleKind::Addon, &events);
    EXPECT_FALSE(manager.RegisterModuleInstance(duplicate, &ProbeRuntimeModule::DestroyProbe));
    EXPECT_STR_CONTAINS(manager.GetLastLoadError(), "duplicate");
    EXPECT_EQ(manager.GetModuleCount(), static_cast<std::size_t>(1));

    // Null IEngineContext* must fail closed without asserting or dereferencing nullptr.
    EXPECT_FALSE(manager.InitializeAll(nullptr));
    EXPECT_EQ(manager.GetInitializedModuleCount(), static_cast<std::size_t>(0));
    EXPECT_FALSE(manager.ReloadModule("Wave8UniqueAddon", nullptr));
    EXPECT_STR_CONTAINS(manager.GetLastLoadError(), "null engine context");

    manager.UnloadAll();
    EXPECT_EQ(manager.GetModuleCount(), static_cast<std::size_t>(0));
}

TEST(Wave8RuntimeLifecycle_ModuleManagerRepeatedAndReentrantTeardownIsIdempotent)
{
    ModuleProbeEvents events;
    Wave8NullEngineContext context;
    ModuleManager manager;

    auto* reentrant = new ProbeRuntimeModule("Wave8ReentrantMod", 100, Spark::ModuleKind::Addon, &events);
    reentrant->SetReentrantManager(&manager);
    ASSERT_TRUE(manager.RegisterModuleInstance(reentrant, &ProbeRuntimeModule::DestroyProbe));
    ASSERT_TRUE(manager.InitializeAll(&context));

    // Re-entrant ShutdownAllAfterPreflight/RollbackStartup inside OnUnload and re-entrant UnloadAll
    // inside destroyFn must each run once without double-unloading or invalidating iterators.
    manager.ShutdownAllAfterPreflight();
    manager.ShutdownAllAfterPreflight();
    EXPECT_EQ(events.unloadOrder.size(), static_cast<std::size_t>(1));

    manager.UnloadAll();
    manager.UnloadAll();
    EXPECT_EQ(events.destroyOrder.size(), static_cast<std::size_t>(1));
    EXPECT_EQ(manager.GetModuleCount(), static_cast<std::size_t>(0));
}

TEST(Wave8RuntimeLifecycle_ModuleManagerLifecycleRecordAndPublishedDiagnostics)
{
    const auto resetFaults = Spark::MakeScopeExit(
        []()
        {
            auto& isolator = Spark::SubsystemFaultIsolator::GetInstance();
            isolator.ResetSubsystem("Module:Wave8FaultyGame");
            isolator.ResetSubsystem("ModuleFixed:Wave8FaultyGame");
            isolator.ResetSubsystem("ModuleImGui:Wave8FaultyGame");
        });

    ModuleProbeEvents events;
    Wave8NullEngineContext context;
    ModuleManager manager;

    auto* faulty = new ProbeRuntimeModule("Wave8FaultyGame", 100, Spark::ModuleKind::Game, &events);
    faulty->SetThrowCallbacks(true);
    ASSERT_TRUE(
        manager.RegisterModuleInstance(faulty, &ProbeRuntimeModule::DestroyProbe, "pkg/bin/Wave8FaultyGame.dll"));
    ASSERT_TRUE(manager.InitializeAll(&context));

    manager.UpdateAll(0.016f);
    manager.FixedUpdateAll(0.016f);
    manager.RenderAll();
    manager.ImGuiAll();
    manager.ResizeAll(1280, 720);
    // Zero/negative resize dimensions are safely ignored without dispatching or faulting.
    manager.ResizeAll(0, 0);

    manager.ShutdownAllAfterPreflight();
    manager.UnloadAll();
    manager.PublishLifecycleEvidence();

    const auto published = ModuleManager::GetLastTeardownLifecycleEvidence();
    const auto* gameRecord = published.FindGameModule();
    ASSERT_TRUE(gameRecord != nullptr);
    EXPECT_EQ(gameRecord->createModule, static_cast<uint64_t>(1));
    EXPECT_EQ(gameRecord->onLoad, static_cast<uint64_t>(1));
    EXPECT_EQ(gameRecord->onUnload, static_cast<uint64_t>(1));
    EXPECT_EQ(gameRecord->destroyModule, static_cast<uint64_t>(1));
    EXPECT_EQ(gameRecord->faults, static_cast<uint64_t>(5));
    EXPECT_EQ(ModuleManager::FormatLifecycleRecord(*gameRecord),
              std::string("SPARK_MODULE_LIFECYCLE module=Wave8FaultyGame create=1 load=1 update=0 fixed=0 render=0 "
                          "unload=1 destroy=1 faults=5"));

    // Empty libraryPath falls back cleanly to a sanitized non-empty module target token.
    ModuleManager::ModuleLifecycleRecord syntheticRecord{};
    syntheticRecord.module = "In Process Mod";
    syntheticRecord.createModule = 1;
    EXPECT_STR_CONTAINS(ModuleManager::FormatLifecycleRecord(syntheticRecord), "module=In_Process_Mod ");
    EXPECT_STR_CONTAINS(ModuleManager::FormatLifecycleDiagnostics(published), "faults=5");
}

// ============================================================================
// Deliverable #3A: FreezeDetector sanitization, monotonic clock & restart hardening
// ============================================================================

TEST(Wave8RuntimeLifecycle_FreezeDetectorSanitizesNonFiniteZeroAndInvertedConfig)
{
    auto& detector = Spark::FreezeDetector::GetInstance();
    detector.Stop();
    const auto cleanup = Spark::MakeScopeExit(
        [&detector]()
        {
            detector.Stop();
            detector.Configure(Spark::FreezeDetectorConfig{});
        });

    Spark::FreezeDetectorConfig bad{};
    bad.warningThresholdSec = std::numeric_limits<float>::quiet_NaN();
    bad.recoveryThresholdSec = -5.0f;
    bad.crashThresholdSec = 0.0f;
    bad.pollIntervalMs = 0u;
    bad.maxRecoveryAttempts = 0u;
    detector.Configure(bad);

    const auto& sanitizedA = detector.GetConfig();
    EXPECT_TRUE(std::isfinite(sanitizedA.warningThresholdSec));
    EXPECT_TRUE(std::isfinite(sanitizedA.recoveryThresholdSec));
    EXPECT_TRUE(std::isfinite(sanitizedA.crashThresholdSec));
    EXPECT_GT(sanitizedA.warningThresholdSec, 0.0f);
    EXPECT_GE(sanitizedA.recoveryThresholdSec, sanitizedA.warningThresholdSec);
    EXPECT_GE(sanitizedA.crashThresholdSec, sanitizedA.recoveryThresholdSec);
    EXPECT_GE(sanitizedA.pollIntervalMs, 1u);
    EXPECT_GE(sanitizedA.maxRecoveryAttempts, 1u);

    // Also check +Inf and inverted thresholds (warning > recovery > crash).
    Spark::FreezeDetectorConfig inverted{};
    inverted.warningThresholdSec = 2.0f;
    inverted.recoveryThresholdSec = 0.5f;
    inverted.crashThresholdSec = std::numeric_limits<float>::infinity();
    inverted.pollIntervalMs = 5000000u;
    detector.Configure(inverted);

    const auto& sanitizedB = detector.GetConfig();
    EXPECT_NEAR(sanitizedB.warningThresholdSec, 2.0f, 0.0001f);
    EXPECT_GE(sanitizedB.recoveryThresholdSec, sanitizedB.warningThresholdSec);
    EXPECT_TRUE(std::isfinite(sanitizedB.crashThresholdSec));
    EXPECT_GE(sanitizedB.crashThresholdSec, sanitizedB.recoveryThresholdSec);
    EXPECT_LE(sanitizedB.pollIntervalMs, 60000u);
}

TEST(Wave8RuntimeLifecycle_FreezeDetectorPreStartClockAndDoubleStopIdempotency)
{
    auto& detector = Spark::FreezeDetector::GetInstance();
    detector.Stop();
    detector.Stop();
    EXPECT_FALSE(detector.IsRunning());

    const auto epoch = std::chrono::steady_clock::time_point{};
    const auto now = std::chrono::steady_clock::now();
    const auto future = now + std::chrono::seconds(5);

    // Uninitialized epoch and backward/equal timestamps must yield 0 elapsed seconds.
    EXPECT_NEAR(Spark::FreezeDetector::ComputeElapsedSinceHeartbeatSec(epoch, now), 0.0f, 0.0001f);
    EXPECT_NEAR(Spark::FreezeDetector::ComputeElapsedSinceHeartbeatSec(now, now), 0.0f, 0.0001f);
    EXPECT_NEAR(Spark::FreezeDetector::ComputeElapsedSinceHeartbeatSec(future, now), 0.0f, 0.0001f);
    EXPECT_GT(Spark::FreezeDetector::ComputeElapsedSinceHeartbeatSec(now, future), 4.9f);
}

TEST(Wave8RuntimeLifecycle_FreezeDetectorDoubleStartIsIdempotentWithoutThreadClobber)
{
    auto& detector = Spark::FreezeDetector::GetInstance();
    detector.Stop();
    const auto cleanup = Spark::MakeScopeExit(
        [&detector]()
        {
            detector.Stop();
            detector.Configure(Spark::FreezeDetectorConfig{});
        });

    auto cfg = MakeFastWatchdogConfig();
    cfg.warningThresholdSec = 2.0f;
    cfg.recoveryThresholdSec = 4.0f;
    detector.Configure(cfg);

    detector.Start();
    ASSERT_TRUE(detector.IsRunning());
    detector.Heartbeat();
    detector.Heartbeat();
    EXPECT_EQ(detector.GetStatus().totalHeartbeats, static_cast<uint64_t>(2));

    // Second Start() while already running must be a safe idempotent no-op (no std::terminate, no counter wipe).
    EXPECT_NO_THROW(detector.Start());
    EXPECT_TRUE(detector.IsRunning());
    EXPECT_EQ(detector.GetStatus().totalHeartbeats, static_cast<uint64_t>(2));

    detector.Stop();
    EXPECT_FALSE(detector.IsRunning());
    detector.Stop();
    EXPECT_FALSE(detector.IsRunning());
}

TEST(Wave8RuntimeLifecycle_FreezeDetectorRecoveryRequestAcknowledgeAndHeartbeatReset)
{
    auto& detector = Spark::FreezeDetector::GetInstance();
    detector.Stop();
    const auto cleanup = Spark::MakeScopeExit(
        [&detector]()
        {
            detector.Stop();
            detector.Configure(Spark::FreezeDetectorConfig{});
        });

    detector.Configure(MakeFastWatchdogConfig());
    detector.Start();
    ASSERT_TRUE(detector.IsRunning());

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while ((!detector.IsRecoveryRequested() || detector.GetStatus().totalRecoveryAttempts == 0u) &&
           std::chrono::steady_clock::now() < deadline)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }

    EXPECT_TRUE(detector.IsRecoveryRequested());
    EXPECT_EQ(static_cast<int>(detector.GetState()), static_cast<int>(Spark::FreezeState::Frozen));
    EXPECT_GT(detector.GetStatus().totalRecoveryAttempts, 0u);

    // Stop the watchdog so a racing poll cannot re-set recovery between Heartbeat/Ack and check.
    detector.Stop();
    detector.Heartbeat();
    detector.AcknowledgeRecovery();
    EXPECT_FALSE(detector.IsRecoveryRequested());
    EXPECT_EQ(static_cast<int>(detector.GetState()), static_cast<int>(Spark::FreezeState::Normal));
}

TEST(Wave8RuntimeLifecycle_FreezeDetectorRestartResetsStaleFreezeAndCounters)
{
    auto& detector = Spark::FreezeDetector::GetInstance();
    detector.Stop();
    const auto cleanup = Spark::MakeScopeExit(
        [&detector]()
        {
            detector.Stop();
            detector.Configure(Spark::FreezeDetectorConfig{});
        });

    // Session 1: let the detector enter Frozen state without acknowledging recovery.
    detector.Configure(MakeFastWatchdogConfig());
    detector.Start();
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (!detector.IsRecoveryRequested() && std::chrono::steady_clock::now() < deadline)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    ASSERT_TRUE(detector.IsRecoveryRequested());
    detector.Stop();

    // Session 2: reconfigure with generous thresholds and restart without manually calling AcknowledgeRecovery().
    auto calmCfg = MakeFastWatchdogConfig();
    calmCfg.warningThresholdSec = 5.0f;
    calmCfg.recoveryThresholdSec = 8.0f;
    calmCfg.crashThresholdSec = 15.0f;
    detector.Configure(calmCfg);
    detector.Start();

    ASSERT_TRUE(detector.IsRunning());
    EXPECT_FALSE(detector.IsRecoveryRequested());
    EXPECT_EQ(static_cast<int>(detector.GetState()), static_cast<int>(Spark::FreezeState::Normal));

    const auto freshStatus = detector.GetStatus();
    EXPECT_EQ(freshStatus.totalWarnings, 0u);
    EXPECT_EQ(freshStatus.totalRecoveryAttempts, 0u);
    EXPECT_EQ(freshStatus.totalFreezes, 0u);
    EXPECT_EQ(freshStatus.totalHeartbeats, static_cast<uint64_t>(0));

    detector.Stop();
}

// ============================================================================
// Deliverable #3B: MemoryMonitor underflow protection, clamping & budget transitions
// ============================================================================

TEST(Wave8RuntimeLifecycle_MemoryMonitorClampsNonFiniteAndZeroConfiguration)
{
    auto& md = Spark::MemoryDebugger::GetInstance();
    auto& mm = Spark::MemoryMonitor::GetInstance();
    md.Reset();
    md.SetEnabled(true);
    mm.Initialize();
    const auto cleanup = Spark::MakeScopeExit(
        [&mm, &md]()
        {
            mm.Shutdown();
            md.Reset();
        });

    mm.SetBudgetWarningPercent(std::numeric_limits<float>::quiet_NaN());
    EXPECT_NEAR(mm.GetBudgetWarningPercent(), Spark::MemoryMonitor::DEFAULT_BUDGET_WARNING_PERCENT, 0.0001f);
    mm.SetBudgetWarningPercent(-0.5f);
    EXPECT_GE(mm.GetBudgetWarningPercent(), 0.01f);
    mm.SetBudgetWarningPercent(4.0f);
    EXPECT_LE(mm.GetBudgetWarningPercent(), 1.0f);

    mm.SetCheckInterval(std::numeric_limits<float>::infinity());
    EXPECT_NEAR(mm.GetCheckInterval(), Spark::MemoryMonitor::DEFAULT_CHECK_INTERVAL, 0.0001f);
    mm.SetCheckInterval(0.0f);
    EXPECT_GE(mm.GetCheckInterval(), 0.001f);

    mm.SetLeakRateThreshold(0u);
    mm.SetSpikeThreshold(0u);
    mm.SetStackWarningBytes(0u);
    EXPECT_GE(mm.GetLeakRateThreshold(), Spark::MemoryMonitor::MIN_BYTE_THRESHOLD);
    EXPECT_GE(mm.GetSpikeThreshold(), Spark::MemoryMonitor::MIN_BYTE_THRESHOLD);
    EXPECT_GE(mm.GetStackWarningBytes(), Spark::MemoryMonitor::MIN_STACK_WARNING_BYTES);

    EXPECT_EQ(Spark::MemoryMonitor::SanitizeBudgetBytes(std::numeric_limits<double>::quiet_NaN()),
              static_cast<std::size_t>(0));
    EXPECT_EQ(Spark::MemoryMonitor::SanitizeBudgetBytes(std::numeric_limits<double>::infinity()),
              static_cast<std::size_t>(0));
    EXPECT_EQ(Spark::MemoryMonitor::SanitizeBudgetBytes(-1024.0), static_cast<std::size_t>(0));
    mm.SetGlobalBudgetFromFloat(std::numeric_limits<double>::quiet_NaN());
    EXPECT_EQ(mm.GetGlobalBudget(), static_cast<std::size_t>(0));

    // A non-finite or negative Update(dt) must not poison m_timeSinceLastCheck.
    mm.SetGlobalBudget(100 * 1024);
    mm.SetBudgetWarningPercent(0.80f);
    mm.SetCheckInterval(0.01f);
    mm.RecordAllocation(120 * 1024, "General");
    mm.Update(std::numeric_limits<float>::quiet_NaN());
    mm.Update(-5.0f);
    mm.Update(0.02f);
    EXPECT_TRUE(mm.GetHealthStatus() == Spark::MemoryHealthStatus::Critical);
}

TEST(Wave8RuntimeLifecycle_MemoryMonitorPreventsUnsignedUnderflowOnUntrackedFreesAndDebuggerReset)
{
    auto& md = Spark::MemoryDebugger::GetInstance();
    auto& mm = Spark::MemoryMonitor::GetInstance();
    md.Reset();
    md.SetEnabled(true);
    mm.Initialize();
    const auto cleanup = Spark::MakeScopeExit(
        [&mm, &md]()
        {
            mm.Shutdown();
            md.Reset();
        });

    // Pre-init / untracked deallocation before any allocation must saturate at 0 instead of wrapping size_t.
    mm.RecordDeallocation(64 * 1024, "Audio");
    EXPECT_EQ(mm.TakeSnapshot().totalBytes, static_cast<std::size_t>(0));
    EXPECT_EQ(mm.GetUntrackedFreeCount(), static_cast<std::size_t>(1));

    // Partial allocation followed by an oversized free must also saturate cleanly at 0.
    mm.RecordAllocation(16 * 1024, "Audio");
    EXPECT_EQ(mm.TakeSnapshot().totalBytes, static_cast<std::size_t>(16 * 1024));
    mm.RecordDeallocation(128 * 1024, "Audio");
    EXPECT_EQ(mm.TakeSnapshot().totalBytes, static_cast<std::size_t>(0));
    EXPECT_EQ(mm.GetUntrackedFreeCount(), static_cast<std::size_t>(2));

    // Resetting MemoryDebugger mid-session while MemoryMonitor is running must re-baseline without underflow.
    int anchor = 0;
    md.RecordAlloc(&anchor, 32 * 1024, "Physics");
    mm.Update(0.05f);
    md.Reset();
    md.SetEnabled(true);
    mm.Update(0.05f);

    EXPECT_EQ(mm.TakeSnapshot().totalBytes, static_cast<std::size_t>(0));
    EXPECT_TRUE(mm.IsHealthy());
}

TEST(Wave8RuntimeLifecycle_MemoryMonitorGlobalBudgetTransitionsHealthyWarningCriticalAndBack)
{
    auto& md = Spark::MemoryDebugger::GetInstance();
    auto& mm = Spark::MemoryMonitor::GetInstance();
    md.Reset();
    md.SetEnabled(true);
    mm.Initialize();

    std::vector<Spark::MemoryHealthStatus> callbackEvents;
    mm.RegisterPressureCallback("Wave8Probe", [&callbackEvents](Spark::MemoryHealthStatus status)
                                { callbackEvents.push_back(status); });
    const auto cleanup = Spark::MakeScopeExit(
        [&mm, &md]()
        {
            mm.UnregisterPressureCallback("Wave8Probe");
            mm.Shutdown();
            md.Reset();
        });

    mm.SetGlobalBudget(100 * 1024);
    mm.SetBudgetWarningPercent(0.80f);
    mm.SetCheckInterval(0.01f);

    // 50% of budget -> Healthy
    mm.RecordAllocation(50 * 1024, "Scene");
    mm.Update(0.02f);
    EXPECT_TRUE(mm.GetHealthStatus() == Spark::MemoryHealthStatus::Healthy);
    EXPECT_TRUE(callbackEvents.empty());

    // 85% of budget -> Warning
    mm.RecordAllocation(35 * 1024, "Scene");
    mm.Update(0.02f);
    EXPECT_TRUE(mm.GetHealthStatus() == Spark::MemoryHealthStatus::Warning);
    ASSERT_EQ(callbackEvents.size(), static_cast<std::size_t>(1));
    EXPECT_TRUE(callbackEvents[0] == Spark::MemoryHealthStatus::Warning);

    // 110% of budget -> Critical (must immediately escalate callback despite 10s same-severity cooldown)
    mm.RecordAllocation(25 * 1024, "Scene");
    mm.Update(0.02f);
    EXPECT_TRUE(mm.GetHealthStatus() == Spark::MemoryHealthStatus::Critical);
    ASSERT_EQ(callbackEvents.size(), static_cast<std::size_t>(2));
    EXPECT_TRUE(callbackEvents[1] == Spark::MemoryHealthStatus::Critical);

    // Free back down to 85% -> must drop immediately from Critical to Warning (no 30s latch)
    mm.RecordDeallocation(25 * 1024, "Scene");
    mm.Update(0.02f);
    EXPECT_TRUE(mm.GetHealthStatus() == Spark::MemoryHealthStatus::Warning);

    // Free back down to 25% -> must return to Healthy immediately
    mm.RecordDeallocation(60 * 1024, "Scene");
    mm.Update(0.02f);
    EXPECT_TRUE(mm.GetHealthStatus() == Spark::MemoryHealthStatus::Healthy);
}

TEST(Wave8RuntimeLifecycle_MemoryMonitorCategoryBudgetTransitionsAndZeroClearsBudget)
{
    auto& md = Spark::MemoryDebugger::GetInstance();
    auto& mm = Spark::MemoryMonitor::GetInstance();
    md.Reset();
    md.SetEnabled(true);
    mm.Initialize();
    const auto cleanup = Spark::MakeScopeExit(
        [&mm, &md]()
        {
            mm.Shutdown();
            md.Reset();
        });

    mm.SetCategoryBudget("Textures", 100 * 1024);
    mm.SetBudgetWarningPercent(0.80f);
    mm.SetCheckInterval(0.01f);

    // Unbudgeted category can grow freely while Textures is below warning.
    mm.RecordAllocation(500 * 1024, "Audio");
    mm.RecordAllocation(40 * 1024, "Textures");
    mm.Update(0.02f);
    EXPECT_TRUE(mm.GetHealthStatus() == Spark::MemoryHealthStatus::Healthy);

    // Push Textures to 85% -> Warning
    mm.RecordAllocation(45 * 1024, "Textures");
    mm.Update(0.02f);
    EXPECT_TRUE(mm.GetHealthStatus() == Spark::MemoryHealthStatus::Warning);

    // Push Textures to 120% -> Critical
    mm.RecordAllocation(35 * 1024, "Textures");
    mm.Update(0.02f);
    EXPECT_TRUE(mm.GetHealthStatus() == Spark::MemoryHealthStatus::Critical);

    // Removing the Textures budget (0 = no budget) must clear the budget alert immediately.
    mm.SetCategoryBudget("Textures", 0);
    mm.Update(0.02f);
    EXPECT_TRUE(mm.GetHealthStatus() == Spark::MemoryHealthStatus::Healthy);
}

TEST(Wave8RuntimeLifecycle_MemoryMonitorReinitializationClearsStalePeakAnomaliesAndAlertLatch)
{
    auto& md = Spark::MemoryDebugger::GetInstance();
    auto& mm = Spark::MemoryMonitor::GetInstance();
    md.Reset();
    md.SetEnabled(true);
    mm.Initialize();

    int callbackInvocations = 0;
    mm.RegisterPressureCallback("Wave8SessionLatchProbe",
                                [&callbackInvocations](Spark::MemoryHealthStatus) { ++callbackInvocations; });
    const auto cleanup = Spark::MakeScopeExit(
        [&mm, &md]()
        {
            mm.UnregisterPressureCallback("Wave8SessionLatchProbe");
            mm.Shutdown();
            md.Reset();
        });

    // Session 1: create a 512 KB historical peak in MemoryDebugger, trigger Critical budget alert & callback.
    int session1Block = 0;
    md.RecordAlloc(&session1Block, 512 * 1024, "Textures");
    mm.SetGlobalBudget(128 * 1024);
    mm.SetCheckInterval(0.01f);
    mm.Update(0.02f);
    EXPECT_TRUE(mm.GetHealthStatus() == Spark::MemoryHealthStatus::Critical);
    EXPECT_FALSE(mm.GetRecentAnomalies().empty());
    EXPECT_EQ(callbackInvocations, 1);

    // Free the Session 1 allocation, leaving MemoryDebugger::GetPeakBytes() at 512 KB, then re-initialize
    // MemoryMonitor directly for Session 2 WITHOUT resetting MemoryDebugger.
    md.RecordFree(&session1Block);
    ASSERT_EQ(md.GetCurrentBytes(), static_cast<std::size_t>(0));
    ASSERT_TRUE(md.GetPeakBytes() >= static_cast<std::size_t>(512 * 1024));

    mm.Initialize();
    EXPECT_TRUE(mm.IsHealthy());
    EXPECT_TRUE(mm.GetRecentAnomalies().empty());
    EXPECT_EQ(mm.GetGlobalBudget(), static_cast<std::size_t>(0));
    EXPECT_TRUE(mm.GetCategoryBudgets().empty());
    EXPECT_EQ(mm.TakeSnapshot().peakBytes, static_cast<std::size_t>(0));

    // Session 2 Warning pressure callback must fire immediately without Session 1's 10-second cooldown latch.
    mm.SetGlobalBudget(100 * 1024);
    mm.SetBudgetWarningPercent(0.80f);
    mm.SetCheckInterval(0.01f);
    mm.RecordAllocation(85 * 1024, "Session2");
    mm.Update(0.02f);
    EXPECT_TRUE(mm.GetHealthStatus() == Spark::MemoryHealthStatus::Warning);
    EXPECT_EQ(callbackInvocations, 2);
}

TEST(Wave8RuntimeLifecycle_MemoryMonitorCompareSnapshotsHandlesFreedCategoriesAndReverseTimestamps)
{
    Spark::MemorySnapshot before{};
    before.timestamp = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    before.totalBytes = 96 * 1024;
    before.activeAllocations = 3;
    before.categories.push_back({"Mesh", 64 * 1024, 64 * 1024, 2});
    before.categories.push_back({"Audio", 32 * 1024, 32 * 1024, 1});

    Spark::MemorySnapshot after{};
    after.timestamp = before.timestamp - std::chrono::seconds(1);
    after.totalBytes = 16 * 1024;
    after.activeAllocations = 1;
    after.categories.push_back({"Mesh", 16 * 1024, 64 * 1024, 2});

    const std::string diff = Spark::MemoryMonitor::CompareSnapshots(before, after);
    EXPECT_STR_CONTAINS(diff, "Time elapsed: 0 ms");
    EXPECT_STR_CONTAINS(diff, "Total bytes: 96 KB -> 16 KB (-80 KB)");
    EXPECT_STR_CONTAINS(diff, "Active allocations: 3 -> 1 (-2)");
    EXPECT_STR_CONTAINS(diff, "Mesh: 64 KB -> 16 KB (-48 KB)");
    EXPECT_STR_CONTAINS(diff, "Audio: 32 KB -> 0 KB (-32 KB)");
}

namespace
{
    class StackOwnedTeardownProbe final : public Spark::IModule
    {
      public:
        StackOwnedTeardownProbe(const char* name, int order, ModuleProbeEvents* events, bool* destroyedFlag)
            : m_name(name), m_order(order), m_events(events), m_destroyedFlag(destroyedFlag)
        {
        }

        void SetCallUnloadAllInOnUnload(ModuleManager* manager) { m_unloadAllTarget = manager; }
        void SetThrowInOnUnload(bool shouldThrow) { m_throwInOnUnload = shouldThrow; }

        static void MarkDestroyed(Spark::IModule* raw)
        {
            auto* self = static_cast<StackOwnedTeardownProbe*>(raw);
            if (!self)
                return;
            if (self->m_destroyedFlag)
                *self->m_destroyedFlag = true;
            if (self->m_events && self->m_name)
                self->m_events->destroyOrder.emplace_back(self->m_name);
        }

        Spark::ModuleInfo GetModuleInfo() const override
        {
            Spark::ModuleInfo info{};
            info.name = m_name;
            info.version = "1.0.0";
            info.sdkVersion = SPARK_SDK_VERSION;
            info.loadOrder = m_order;
            info.kind = Spark::ModuleKind::Addon;
            return info;
        }

        bool OnLoad(Spark::IEngineContext*) override
        {
            if (m_events && m_name)
                m_events->loadOrder.emplace_back(m_name);
            return true;
        }

        void OnUnload() override
        {
            if (m_events && m_name)
                m_events->unloadOrder.emplace_back(m_name);
            if (m_unloadAllTarget)
            {
                // Must be rejected while m_inTeardown is active so remaining modules stay alive.
                m_unloadAllTarget->UnloadAll();
            }
            if (m_throwInOnUnload)
            {
                throw std::runtime_error("StackOwnedTeardownProbe::OnUnload fault");
            }
        }

        void OnUpdate(float) override {}

      private:
        const char* m_name = nullptr;
        int m_order = 100;
        ModuleProbeEvents* m_events = nullptr;
        bool* m_destroyedFlag = nullptr;
        ModuleManager* m_unloadAllTarget = nullptr;
        bool m_throwInOnUnload = false;
    };
} // namespace

TEST(Wave8RuntimeLifecycle_ModuleManagerBlocksReentrantUnloadAllAndQuarantinesThrowingUnload)
{
    ModuleProbeEvents events;
    Wave8NullEngineContext context;
    bool cleanDestroyed = false;
    bool throwingDestroyed = false;

    StackOwnedTeardownProbe cleanMod("Wave8CleanSurvivor", 100, &events, &cleanDestroyed);
    StackOwnedTeardownProbe throwingMod("Wave8ReentrantThrower", 200, &events, &throwingDestroyed);

    {
        ModuleManager manager;
        throwingMod.SetCallUnloadAllInOnUnload(&manager);
        throwingMod.SetThrowInOnUnload(true);

        ASSERT_TRUE(manager.RegisterModuleInstance(&cleanMod, &StackOwnedTeardownProbe::MarkDestroyed));
        ASSERT_TRUE(manager.RegisterModuleInstance(&throwingMod, &StackOwnedTeardownProbe::MarkDestroyed));
        ASSERT_TRUE(manager.InitializeAll(&context));

        // ShutdownAllAfterPreflight invokes throwingMod::OnUnload first (reverse init order).
        // Inside OnUnload(), re-entrant manager.UnloadAll() MUST be blocked so cleanMod is not
        // prematurely destroyed before its own OnUnload() runs.
        EXPECT_NO_THROW(manager.ShutdownAllAfterPreflight());
        EXPECT_FALSE(cleanDestroyed);
        EXPECT_FALSE(throwingDestroyed);
        ASSERT_EQ(events.unloadOrder.size(), static_cast<std::size_t>(2));
        EXPECT_EQ(events.unloadOrder[0], std::string("Wave8ReentrantThrower"));
        EXPECT_EQ(events.unloadOrder[1], std::string("Wave8CleanSurvivor"));

        // Now UnloadAll() destroys cleanMod normally, while quarantining throwingMod's instance
        // (skipping its destroyFn because OnUnload() faulted and left module teardown incomplete).
        manager.UnloadAll();
        EXPECT_TRUE(cleanDestroyed);
        EXPECT_FALSE(throwingDestroyed);
        EXPECT_EQ(manager.GetModuleCount(), static_cast<std::size_t>(0));
    }
    EXPECT_TRUE(cleanDestroyed);
    EXPECT_FALSE(throwingDestroyed);
}

TEST(Wave8RuntimeLifecycle_AudioCrossEngineCompactionSweepDoesNotTouchForeignSources)
{
    ::AudioEngine engineA;
    ::AudioEngine engineB;
    Spark::Detail::InitializeHeadlessAudioPoolForTesting(engineA, 160, "beep_a");
    Spark::Detail::InitializeHeadlessAudioPoolForTesting(engineB, 32, "beep_b");
    const auto cleanup = Spark::MakeScopeExit(
        [&engineA, &engineB]()
        {
            engineA.Shutdown();
            engineB.Shutdown();
        });

    std::vector<void*> handlesA;
    handlesA.reserve(140);
    for (int i = 0; i < 140; ++i)
    {
        void* h = Host::AudioPlaySound(&engineA, "beep_a", 0.8f, 1.0f, true);
        ASSERT_TRUE(h != nullptr);
        handlesA.push_back(h);
    }

    std::vector<void*> handlesB;
    handlesB.reserve(24);
    for (int i = 0; i < 16; ++i)
    {
        void* h = Host::AudioPlaySound(&engineB, "beep_b", 0.8f, 1.0f, true);
        ASSERT_TRUE(h != nullptr);
        handlesB.push_back(h);
    }

    // Stop 130 voices on engineA without shutting it down, leaving >128 total tokens in the registry.
    for (int i = 0; i < 130; ++i)
    {
        Host::AudioStopSound(&engineA, handlesA[static_cast<std::size_t>(i)]);
    }

    // Allocating new voices on engineB crosses the >128 compaction threshold under engineB's caller context;
    // engineB's sweep must NOT touch engineA's source pool, and engineA's remaining 10 voices stay live.
    for (int i = 0; i < 8; ++i)
    {
        void* h = Host::AudioPlaySound(&engineB, "beep_b", 0.7f, 1.0f, true);
        ASSERT_TRUE(h != nullptr);
        handlesB.push_back(h);
    }
    for (int i = 130; i < 140; ++i)
    {
        EXPECT_TRUE(
            Host::AudioIsSourcePlayingForSound(&engineA, handlesA[static_cast<std::size_t>(i)], "beep_a", true));
    }

    engineA.Shutdown();
    EXPECT_EQ(Spark::Detail::GetBorrowedAudioHandleCountForEngine(&engineA), static_cast<std::size_t>(0));
    for (void* hB : handlesB)
    {
        EXPECT_TRUE(Host::AudioIsSourcePlayingForSound(&engineB, hB, "beep_b", true));
    }
}

TEST(Wave8RuntimeLifecycle_MemoryMonitorCategoryUnderflowPreservesOtherCategoriesAndStatusReport)
{
    auto& md = Spark::MemoryDebugger::GetInstance();
    auto& mm = Spark::MemoryMonitor::GetInstance();
    md.Reset();
    md.SetEnabled(true);
    mm.Initialize();
    const auto cleanup = Spark::MakeScopeExit(
        [&mm, &md]()
        {
            mm.Shutdown();
            md.Reset();
        });

    mm.RecordAllocation(64 * 1024, "Textures");
    // Deallocating an unknown category must subtract 0 from global bytes rather than eating Textures' bytes.
    mm.RecordDeallocation(32 * 1024, "UnregisteredCategory");
    EXPECT_EQ(mm.TakeSnapshot().totalBytes, static_cast<std::size_t>(64 * 1024));

    // Over-deallocating Textures clamps both Textures and global bytes cleanly to 0.
    mm.RecordAllocation(16 * 1024, "Audio");
    mm.RecordDeallocation(256 * 1024, "Textures");
    EXPECT_EQ(mm.TakeSnapshot().totalBytes, static_cast<std::size_t>(16 * 1024));

    // Combined MemoryDebugger + direct MemoryMonitor allocations must both appear in GetStatusReport().
    int trackedBlock = 0;
    md.RecordAlloc(&trackedBlock, 48 * 1024, "Physics");
    const Spark::MemorySnapshot combined = mm.TakeSnapshot();
    EXPECT_EQ(combined.totalBytes, static_cast<std::size_t>(64 * 1024));
    bool sawPhysics = false;
    bool sawAudio = false;
    for (const auto& cat : combined.categories)
    {
        if (cat.name == "Physics" && cat.currentBytes == 48 * 1024)
            sawPhysics = true;
        if (cat.name == "Audio" && cat.currentBytes == 16 * 1024)
            sawAudio = true;
    }
    EXPECT_TRUE(sawPhysics);
    EXPECT_TRUE(sawAudio);
    const std::string statusReport = mm.GetStatusReport();
    EXPECT_STR_CONTAINS(statusReport, "Current: 64 KB");
    EXPECT_STR_CONTAINS(statusReport, "Active allocations: 2");
    md.RecordFree(&trackedBlock);
}
