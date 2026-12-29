/**
 * @file FreezeDetector.cpp
 * @brief Watchdog thread implementation for main-loop freeze detection and recovery
 */

#include "Utils/FreezeDetector.h"
#include "../Core/Platform.h"
#include "Utils/CrashHandler.h"
#include "Utils/DeadlockDetector.h"
#include "Utils/LogMacros.h"
#include "Utils/SparkConsole.h"
#include "Utils/StackTrace.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <format>

namespace Spark
{
    namespace
    {
        constexpr float kMinThresholdSec = 0.001f;
        constexpr float kMaxThresholdSec = 86400.0f;
        constexpr uint32_t kMinPollIntervalMs = 1u;
        constexpr uint32_t kMaxPollIntervalMs = 60000u;
        constexpr uint32_t kMinRecoveryAttempts = 1u;
        constexpr uint32_t kMaxRecoveryAttempts = 1000u;

        float SanitizeThresholdSec(float rawValue, float minFloorSec) noexcept
        {
            if (!std::isfinite(rawValue) || rawValue <= 0.0f)
            {
                return minFloorSec;
            }
            return std::clamp(rawValue, minFloorSec, kMaxThresholdSec);
        }
    } // namespace

    FreezeDetector& FreezeDetector::GetInstance()
    {
        static FreezeDetector instance;
        return instance;
    }

    FreezeDetector::~FreezeDetector()
    {
        Stop();
    }

    FreezeDetectorConfig FreezeDetector::SanitizeConfig(const FreezeDetectorConfig& config) noexcept
    {
        FreezeDetectorConfig sanitized = config;
        sanitized.warningThresholdSec = SanitizeThresholdSec(config.warningThresholdSec, kMinThresholdSec);
        sanitized.recoveryThresholdSec =
            SanitizeThresholdSec(config.recoveryThresholdSec, sanitized.warningThresholdSec);
        sanitized.crashThresholdSec = SanitizeThresholdSec(config.crashThresholdSec, sanitized.recoveryThresholdSec);
        sanitized.pollIntervalMs = std::clamp(config.pollIntervalMs, kMinPollIntervalMs, kMaxPollIntervalMs);
        sanitized.maxRecoveryAttempts =
            std::clamp(config.maxRecoveryAttempts, kMinRecoveryAttempts, kMaxRecoveryAttempts);
        return sanitized;
    }

    float FreezeDetector::ComputeElapsedSinceHeartbeatSec(std::chrono::steady_clock::time_point lastHeartbeat,
                                                          std::chrono::steady_clock::time_point now) noexcept
    {
        if (lastHeartbeat == std::chrono::steady_clock::time_point{} || now <= lastHeartbeat)
        {
            return 0.0f;
        }
        const float elapsed = std::chrono::duration<float>(now - lastHeartbeat).count();
        if (!std::isfinite(elapsed) || elapsed <= 0.0f)
        {
            return 0.0f;
        }
        return std::min(elapsed, kMaxThresholdSec);
    }

    void FreezeDetector::Configure(const FreezeDetectorConfig& config)
    {
        std::lock_guard<std::mutex> lock(m_lifecycleMutex);
        m_config = SanitizeConfig(config);
    }

    void FreezeDetector::Start()
    {
#if defined(SPARK_BUILD_SHIPPING)
        // SPARK_HEARTBEAT() compiles to a no-op in shipping builds, so a running
        // watchdog would observe zero heartbeats and _Exit(1) the game after
        // crashThresholdSec. Refuse here rather than at every call site: the
        // watchdog is only meaningful where the main loop can report liveness.
        SPARK_LOG_INFO(Spark::LogCategory::Core,
                       "FreezeDetector::Start — no-op in shipping builds (heartbeats are compiled out)");
#else
        std::lock_guard<std::mutex> lock(m_lifecycleMutex);
        m_config = SanitizeConfig(m_config);
        if (!m_config.enabled)
        {
            SPARK_LOG_INFO(Spark::LogCategory::Core, "FreezeDetector::Start — disabled by config");
            return;
        }

        if (m_running.load(std::memory_order_acquire))
        {
            SPARK_LOG_WARN(Spark::LogCategory::Core, "FreezeDetector::Start — already running");
            return;
        }

        if (m_watchdogThread.joinable())
        {
            m_stopRequested.store(true, std::memory_order_release);
            {
                std::lock_guard<std::mutex> sleepLock(m_sleepMutex);
            }
            m_wakeCv.notify_all();
            m_watchdogThread.join();
        }

        m_stopRequested.store(false, std::memory_order_release);
        m_lastHeartbeat.store(std::chrono::steady_clock::now(), std::memory_order_release);
        m_state.store(FreezeState::Normal, std::memory_order_release);
        m_recoveryRequested.store(false, std::memory_order_release);
        m_currentRecoveryAttempts.store(0, std::memory_order_relaxed);
        m_totalHeartbeats.store(0, std::memory_order_relaxed);
        m_totalWarnings.store(0, std::memory_order_relaxed);
        m_totalRecoveryAttempts.store(0, std::memory_order_relaxed);
        m_totalFreezes.store(0, std::memory_order_relaxed);

        const FreezeDetectorConfig activeConfig = m_config;
        m_running.store(true, std::memory_order_release);
        try
        {
            m_watchdogThread = std::thread([this, activeConfig] { WatchdogLoop(activeConfig); });
        }
        catch (...)
        {
            m_running.store(false, std::memory_order_release);
            throw;
        }

        SimpleConsole::GetInstance().LogInfo(std::format(
            "FreezeDetector watchdog started (warn={:.1f}s, recover={:.1f}s, crash={:.1f}s)",
            activeConfig.warningThresholdSec, activeConfig.recoveryThresholdSec, activeConfig.crashThresholdSec));
#endif
    }

    void FreezeDetector::Stop()
    {
        std::lock_guard<std::mutex> lock(m_lifecycleMutex);
        if (!m_running.load(std::memory_order_acquire) && !m_watchdogThread.joinable())
        {
            return;
        }

        m_stopRequested.store(true, std::memory_order_release);
        {
            std::lock_guard<std::mutex> sleepLock(m_sleepMutex);
        }
        m_wakeCv.notify_all();
        if (m_watchdogThread.joinable())
        {
            m_watchdogThread.join();
        }

        m_running.store(false, std::memory_order_release);
    }

    void FreezeDetector::Heartbeat()
    {
        m_lastHeartbeat.store(std::chrono::steady_clock::now(), std::memory_order_release);
        m_totalHeartbeats.fetch_add(1, std::memory_order_relaxed);

        // If we were in a warning/frozen state, reset to normal
        auto current = m_state.load(std::memory_order_relaxed);
        if (current != FreezeState::Normal)
        {
            m_state.store(FreezeState::Normal, std::memory_order_release);
            m_currentRecoveryAttempts.store(0, std::memory_order_relaxed);
        }
    }

    bool FreezeDetector::IsRecoveryRequested() const
    {
        return m_recoveryRequested.load(std::memory_order_acquire);
    }

    void FreezeDetector::AcknowledgeRecovery()
    {
        m_recoveryRequested.store(false, std::memory_order_release);
    }

    FreezeState FreezeDetector::GetState() const
    {
        return m_state.load(std::memory_order_acquire);
    }

    FreezeDetectorStatus FreezeDetector::GetStatus() const
    {
        FreezeDetectorStatus status;
        status.state = m_state.load(std::memory_order_acquire);
        status.totalHeartbeats = m_totalHeartbeats.load(std::memory_order_relaxed);
        status.totalWarnings = m_totalWarnings.load(std::memory_order_relaxed);
        status.totalRecoveryAttempts = m_totalRecoveryAttempts.load(std::memory_order_relaxed);
        status.totalFreezes = m_totalFreezes.load(std::memory_order_relaxed);
        status.watchdogRunning = m_running.load(std::memory_order_acquire);

        const auto lastHb = m_lastHeartbeat.load(std::memory_order_acquire);
        const auto now = std::chrono::steady_clock::now();
        status.timeSinceLastHeartbeatSec = ComputeElapsedSinceHeartbeatSec(lastHb, now);

        return status;
    }

    // ========================================================================
    // Watchdog thread
    // ========================================================================

    void FreezeDetector::WatchdogLoop(FreezeDetectorConfig activeConfig)
    {
        activeConfig = SanitizeConfig(activeConfig);
        const auto pollInterval = std::chrono::milliseconds(activeConfig.pollIntervalMs);

        while (!m_stopRequested.load(std::memory_order_acquire))
        {
            {
                std::unique_lock<std::mutex> sleepLock(m_sleepMutex);
                if (m_wakeCv.wait_for(sleepLock, pollInterval,
                                      [this] { return m_stopRequested.load(std::memory_order_acquire); }))
                {
                    break;
                }
            }

            if (m_stopRequested.load(std::memory_order_acquire))
            {
                break;
            }

            const auto lastHb = m_lastHeartbeat.load(std::memory_order_acquire);
            const auto now = std::chrono::steady_clock::now();
            const float elapsedSec = ComputeElapsedSinceHeartbeatSec(lastHb, now);

            const auto currentState = m_state.load(std::memory_order_acquire);

            // Check if we've exhausted recovery attempts and should escalate to critical
            const uint32_t attempts = m_currentRecoveryAttempts.load(std::memory_order_relaxed);
            if (elapsedSec >= activeConfig.crashThresholdSec && currentState != FreezeState::Critical &&
                attempts >= activeConfig.maxRecoveryAttempts)
            {
                OnCriticalFreeze(elapsedSec, activeConfig);
                continue;
            }

            if (elapsedSec >= activeConfig.recoveryThresholdSec && currentState != FreezeState::Critical)
            {
                // Increment recovery attempts each poll cycle while frozen
                if (currentState < FreezeState::Frozen)
                {
                    OnRecoveryAttempt(elapsedSec, activeConfig);
                }
                else if (attempts < activeConfig.maxRecoveryAttempts)
                {
                    OnRecoveryAttempt(elapsedSec, activeConfig);
                }
            }
            else if (elapsedSec >= activeConfig.warningThresholdSec && currentState < FreezeState::Warning)
            {
                OnWarning(elapsedSec);
            }
        }
    }

    void FreezeDetector::OnWarning(float elapsed)
    {
        m_state.store(FreezeState::Warning, std::memory_order_release);
        m_totalWarnings.fetch_add(1, std::memory_order_relaxed);

        std::fprintf(stderr, "[FreezeDetector] WARNING: Main loop unresponsive for %.1f seconds\n", elapsed);

        // Check if the freeze is caused by a deadlock
        auto deadlock = DeadlockDetector::GetInstance().CheckForDeadlock();
        if (deadlock)
        {
            std::fprintf(stderr, "[FreezeDetector] %s", deadlock->description.c_str());
        }
    }

    void FreezeDetector::OnRecoveryAttempt(float elapsed, const FreezeDetectorConfig& activeConfig)
    {
        const uint32_t attempt = m_currentRecoveryAttempts.fetch_add(1, std::memory_order_relaxed) + 1;
        m_totalRecoveryAttempts.fetch_add(1, std::memory_order_relaxed);
        m_state.store(FreezeState::Frozen, std::memory_order_release);
        m_recoveryRequested.store(true, std::memory_order_release);

        std::fprintf(stderr,
                     "[FreezeDetector] FREEZE: Main loop frozen for %.1f seconds — "
                     "recovery attempt %u/%u (signaling main thread to skip frame)\n",
                     elapsed, attempt, activeConfig.maxRecoveryAttempts);
    }

    void FreezeDetector::OnCriticalFreeze(float elapsed, const FreezeDetectorConfig& activeConfig)
    {
        m_state.store(FreezeState::Critical, std::memory_order_release);
        m_totalFreezes.fetch_add(1, std::memory_order_relaxed);

        std::fprintf(stderr,
                     "[FreezeDetector] CRITICAL: Main loop frozen for %.1f seconds — "
                     "all recovery attempts exhausted\n",
                     elapsed);

        // Capture stack trace of the watchdog thread (main thread stack requires
        // platform-specific suspension — the minidump captures all threads)
        auto trace = StackTrace::Capture(2);
        std::fprintf(stderr, "[FreezeDetector] Watchdog stack:\n%s\n", trace.ToString().c_str());

        if (activeConfig.generateDumpOnFreeze)
        {
            std::fprintf(stderr, "[FreezeDetector] Generating crash dump...\n");
            std::string msg = std::format("Freeze detected: main loop unresponsive for {:.1f}s", elapsed);
            // Not TriggerCrashHandler: that path is gated on the assert toggle,
            // which production leaves off, and the _Exit below raises no
            // exception for the unhandled-exception filter to catch. Without an
            // unconditional report this freeze would leave nothing on disk.
            //
            // The unattended variant, because this runs on the watchdog thread
            // with the main loop hung and nobody at the keyboard: the interactive
            // path would block on consent/description dialogs and an upload
            // before the terminate below, so terminateOnFreeze would stop
            // terminating. Artifacts are written here; transport is the crash
            // reporter's job, or the next launch's pending-manifest sweep.
            TriggerCrashReportUnattended(msg.c_str());
        }

        if (activeConfig.terminateOnFreeze)
        {
            std::fprintf(stderr, "[FreezeDetector] Terminating process due to unrecoverable freeze.\n");
            std::fflush(stderr);
            // Use _exit to avoid atexit handlers that might deadlock
            std::_Exit(1);
        }
    }

    // ========================================================================
    // Console commands
    // ========================================================================

    void FreezeDetector::RegisterConsoleCommands()
    {
        auto& console = SimpleConsole::GetInstance();

        console.RegisterCommand(
            "watchdog.status",
            [](const std::vector<std::string>&) -> std::string
            {
                auto status = FreezeDetector::GetInstance().GetStatus();
                const char* stateStr = "Unknown";
                switch (status.state)
                {
                case FreezeState::Normal:
                    stateStr = "Normal";
                    break;
                case FreezeState::Warning:
                    stateStr = "Warning";
                    break;
                case FreezeState::Frozen:
                    stateStr = "Frozen";
                    break;
                case FreezeState::Critical:
                    stateStr = "Critical";
                    break;
                }

                return std::format("Watchdog: {} | State: {} | Last heartbeat: {:.2f}s ago\n"
                                   "Heartbeats: {} | Warnings: {} | Recovery attempts: {} | Freezes: {}",
                                   status.watchdogRunning ? "RUNNING" : "STOPPED", stateStr,
                                   status.timeSinceLastHeartbeatSec, status.totalHeartbeats, status.totalWarnings,
                                   status.totalRecoveryAttempts, status.totalFreezes);
            },
            "Show freeze detector status", "Watchdog");

        console.RegisterCommand(
            "watchdog.config",
            [](const std::vector<std::string>&) -> std::string
            {
                auto& fd = FreezeDetector::GetInstance();
                std::lock_guard<std::mutex> lock(fd.m_lifecycleMutex);
                const auto cfg = SanitizeConfig(fd.m_config);
                return std::format("Enabled: {} | Warning: {:.1f}s | Recovery: {:.1f}s | Crash: {:.1f}s\n"
                                   "Max recovery attempts: {} | Poll interval: {}ms\n"
                                   "Generate dump: {} | Terminate: {}",
                                   cfg.enabled ? "yes" : "no", cfg.warningThresholdSec, cfg.recoveryThresholdSec,
                                   cfg.crashThresholdSec, cfg.maxRecoveryAttempts, cfg.pollIntervalMs,
                                   cfg.generateDumpOnFreeze ? "yes" : "no", cfg.terminateOnFreeze ? "yes" : "no");
            },
            "Show freeze detector configuration", "Watchdog");

        console.RegisterCommand(
            "watchdog.stop",
            [](const std::vector<std::string>&) -> std::string
            {
                FreezeDetector::GetInstance().Stop();
                return "Freeze detector watchdog stopped.";
            },
            "Stop the freeze detector watchdog", "Watchdog");

        console.RegisterCommand(
            "watchdog.start",
            [](const std::vector<std::string>&) -> std::string
            {
                FreezeDetector::GetInstance().Start();
                return "Freeze detector watchdog started.";
            },
            "Start the freeze detector watchdog", "Watchdog");
    }

} // namespace Spark
