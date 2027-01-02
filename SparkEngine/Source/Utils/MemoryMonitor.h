/**
 * @file MemoryMonitor.h
 * @brief Proactive runtime memory health monitoring and anomaly detection
 * @author Spark Engine Team
 * @date 2026
 *
 * Watches memory trends in real-time by reading from MemoryDebugger and flags
 * anomalies (sustained growth, allocation spikes, budget overruns, low stack)
 * before they cause crashes or degraded performance.
 *
 * This is a debug-only complement to MemoryDebugger (which tracks individual
 * allocations) and Profiler (which tracks per-category counters). MemoryMonitor
 * adds trend analysis, budget enforcement, and proactive anomaly detection.
 *
 * Features:
 * - Heap growth rate tracking with configurable leak-rate threshold
 * - Per-category memory budget enforcement with warning/error thresholds
 * - Single-frame allocation spike detection
 * - Allocation fragmentation trend estimation
 * - Stack depth monitoring (platform-specific)
 * - Double-free event monitoring (reads from MemoryDebugger)
 * - On-demand memory snapshots with diff comparison
 * - Ring buffer of recent anomaly events with descriptions
 * - DebugOverlay integration (health status HUD line)
 * - Console commands for manual inspection
 *
 * @note Debug-only — no overhead in Release builds. Depends on MemoryDebugger
 *       being enabled to provide meaningful data.
 *
 * @see MemoryDebugger.h, Profiler.h, DebugOverlay.h
 */

#pragma once

#include "../Core/Platform.h"
#include <array>
#include <chrono>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace Spark
{

    /**
     * @brief Types of memory anomalies the monitor can detect
     */
    enum class MemoryAnomalyType
    {
        LeakSuspected,     ///< Sustained heap growth above threshold
        BudgetWarning,     ///< Category approaching memory budget (>= warning %)
        BudgetExceeded,    ///< Category exceeded memory budget
        AllocationSpike,   ///< Large allocation burst in a single frame
        FragmentationHigh, ///< Rising allocation count with stable total bytes
        StackLow,          ///< Remaining stack space below threshold
        DoubleFree         ///< New double-free events detected this frame
    };

    /**
     * @brief A single detected memory anomaly event
     */
    struct MemoryAnomaly
    {
        MemoryAnomalyType type = MemoryAnomalyType::LeakSuspected;
        std::string description;
        std::chrono::steady_clock::time_point timestamp;
        size_t relevantBytes = 0;
        std::string category; ///< Empty for global anomalies
    };

    /**
     * @brief Point-in-time snapshot of memory state for comparison
     */
    struct MemorySnapshot
    {
        std::chrono::steady_clock::time_point timestamp;
        size_t totalBytes = 0;
        size_t peakBytes = 0;
        size_t activeAllocations = 0;
        uint64_t totalAllocationCount = 0;
        uint64_t doubleFreeCount = 0;

        struct CategoryEntry
        {
            std::string name;
            size_t currentBytes = 0;
            size_t peakBytes = 0;
            uint64_t totalAllocations = 0;
        };
        std::vector<CategoryEntry> categories;
    };

    /**
     * @brief Overall health status of the memory subsystem
     */
    enum class MemoryHealthStatus
    {
        Healthy, ///< No anomalies detected
        Warning, ///< Non-critical anomalies (budget warnings, mild growth)
        Critical ///< Critical anomalies (budget exceeded, suspected leak, low stack)
    };

    /**
     * @brief Proactive memory health monitor — reads from MemoryDebugger
     *        and flags anomalies before they cause problems.
     *
     * Debug-only singleton. In Release builds, Update() is a no-op.
     */
    class MemoryMonitor
    {
      public:
        static constexpr int ANOMALY_RING_SIZE = 64;
        static constexpr int GROWTH_SAMPLE_COUNT = 10;                ///< Samples for growth rate averaging
        static constexpr float DEFAULT_CHECK_INTERVAL = 1.0f;         ///< Seconds between full checks
        static constexpr float DEFAULT_BUDGET_WARNING_PERCENT = 0.8f; ///< Default budget warning fraction
        static constexpr size_t MIN_BYTE_THRESHOLD = 1024;            ///< Minimum positive byte threshold floor
        static constexpr size_t MIN_STACK_WARNING_BYTES = 4096;       ///< Minimum positive stack warning floor

        static MemoryMonitor& GetInstance()
        {
            static MemoryMonitor instance;
            return instance;
        }

        // ====================================================================
        // Lifecycle
        // ====================================================================

        void Initialize();
        void Update(float dt);
        void Shutdown();
        void Reset();

        void SetEnabled(bool enabled) { m_enabled = enabled; }
        bool IsEnabled() const { return m_enabled; }
        bool IsInitialized() const { return m_initialized; }

        // ====================================================================
        // Threshold configuration
        // ====================================================================

        /** @brief Set sustained growth rate that triggers a leak warning (bytes/sec, clamped >= MIN_BYTE_THRESHOLD) */
        void SetLeakRateThreshold(size_t bytesPerSecond);
        size_t GetLeakRateThreshold() const { return m_leakRateThreshold; }

        /** @brief Set single-frame allocation burst threshold (bytes, clamped >= MIN_BYTE_THRESHOLD) */
        void SetSpikeThreshold(size_t bytesPerFrame);
        size_t GetSpikeThreshold() const { return m_spikeThreshold; }

        /** @brief Set budget warning percentage (clamped to [0.01, 1.0]; non-finite resets to default 0.8) */
        void SetBudgetWarningPercent(float percent);
        float GetBudgetWarningPercent() const { return m_budgetWarningPercent; }

        /** @brief Set minimum remaining stack bytes before warning (clamped >= MIN_STACK_WARNING_BYTES) */
        void SetStackWarningBytes(size_t remaining);
        size_t GetStackWarningBytes() const { return m_stackWarningBytes; }

        /** @brief Set interval between full health checks (seconds, clamped to [0.001, 3600]; non-finite -> default) */
        void SetCheckInterval(float seconds);
        float GetCheckInterval() const { return m_checkInterval; }

        // ====================================================================
        // Budget management & direct delta tracking
        // ====================================================================

        /** @brief Sanitize a floating-point byte budget (NaN/Inf/<=0 -> 0 = no budget) */
        [[nodiscard]] static size_t SanitizeBudgetBytes(double budgetBytes) noexcept;

        /** @brief Set a memory budget for a specific category (0 = no budget) */
        void SetCategoryBudget(const std::string& category, size_t budgetBytes);

        /** @brief Set a memory budget from a floating-point configuration value (NaN/Inf/<=0 -> 0) */
        void SetCategoryBudgetFromFloat(const std::string& category, double budgetBytes);

        /** @brief Set a global memory budget (0 = no budget) */
        void SetGlobalBudget(size_t budgetBytes);

        /** @brief Set a global memory budget from a floating-point configuration value (NaN/Inf/<=0 -> 0) */
        void SetGlobalBudgetFromFloat(double budgetBytes);

        /** @brief Get configured global memory budget (0 = no budget) */
        size_t GetGlobalBudget() const;

        /** @brief Get all configured budgets */
        std::unordered_map<std::string, size_t> GetCategoryBudgets() const;

        /** @brief Record a direct byte allocation delta (overflow-safe) */
        void RecordAllocation(size_t bytes, const std::string& category = "General");

        /** @brief Record a direct byte deallocation delta (underflow-protected when untracked/pre-init frees arrive) */
        void RecordDeallocation(size_t bytes, const std::string& category = "General");

        /** @brief Count of deallocation deltas that exceeded tracked bytes and were safely saturated at zero */
        size_t GetUntrackedFreeCount() const;

        /** @brief Peak total tracked bytes observed during the current session */
        size_t GetSessionPeakBytes() const;

        // ====================================================================
        // Snapshots
        // ====================================================================

        /** @brief Capture current memory state as a snapshot */
        MemorySnapshot TakeSnapshot() const;

        /** @brief Compare two snapshots and return a human-readable diff */
        static std::string CompareSnapshots(const MemorySnapshot& before, const MemorySnapshot& after);

        // ====================================================================
        // Query
        // ====================================================================

        /** @brief Get a formatted status report string */
        std::string GetStatusReport() const;

        /** @brief Get recent anomaly events (most recent first) */
        std::vector<MemoryAnomaly> GetRecentAnomalies() const;

        /** @brief Quick health check */
        MemoryHealthStatus GetHealthStatus() const { return m_healthStatus; }

        /** @brief Check if the monitor considers memory healthy */
        bool IsHealthy() const { return m_healthStatus == MemoryHealthStatus::Healthy; }

        // ====================================================================
        // Pressure response callbacks
        // ====================================================================

        /** @brief Callback invoked when memory health transitions to Critical or Warning */
        using PressureCallback = std::function<void(MemoryHealthStatus)>;

        /** @brief Register a named callback invoked when memory pressure is detected */
        void RegisterPressureCallback(const std::string& name, PressureCallback callback);

        /** @brief Unregister a previously registered pressure callback */
        void UnregisterPressureCallback(const std::string& name);

      private:
        MemoryMonitor() = default;
        MemoryMonitor(const MemoryMonitor&) = delete;
        MemoryMonitor& operator=(const MemoryMonitor&) = delete;

        // Internal check routines (called from Update at intervals)
        void RunHealthChecks();
        void CheckGrowthRate();
        MemoryHealthStatus CheckCategoryBudgets();
        void CheckAllocationSpike();
        void CheckFragmentation();
        void CheckStackDepth();
        void CheckDoubleFrees();
        void UpdateOverlay();

        size_t ComputeEffectiveCurrentBytesLocked() const;
        size_t RefreshSessionPeakBytes();

        void RecordAnomaly(MemoryAnomalyType type, const std::string& description, size_t bytes = 0,
                           const std::string& category = "");

        void InvokePressureCallbacks(MemoryHealthStatus status);

        /** @brief Platform-specific: get remaining stack bytes, or 0 if unavailable */
        static size_t GetRemainingStackBytes();

        // State
        bool m_enabled = false;
        bool m_initialized = false;
        MemoryHealthStatus m_healthStatus = MemoryHealthStatus::Healthy;

        // Timing
        float m_timeSinceLastCheck = 0.0f;
        float m_checkInterval = DEFAULT_CHECK_INTERVAL;

        // Thresholds
        size_t m_leakRateThreshold = size_t{1} * 1024 * 1024; // 1 MB/s
        size_t m_spikeThreshold = size_t{10} * 1024 * 1024;   // 10 MB/frame
        float m_budgetWarningPercent = 0.80f;                 // 80%
        size_t m_stackWarningBytes = size_t{64} * 1024;       // 64 KB
        size_t m_globalBudget = 0;                            // 0 = no limit

        // Growth rate tracking (ring buffer of samples)
        struct GrowthSample
        {
            size_t bytes = 0;
            std::chrono::steady_clock::time_point time;
        };
        std::array<GrowthSample, GROWTH_SAMPLE_COUNT> m_growthSamples{};
        int m_growthSampleIndex = 0;
        int m_growthSampleCount = 0;

        // Spike detection (per-frame delta)
        size_t m_lastFrameBytes = 0;
        uint64_t m_lastFrameAllocCount = 0;

        // Fragmentation tracking
        size_t m_lastFragAllocCount = 0;
        size_t m_lastFragTotalBytes = 0;

        // Double-free tracking
        uint64_t m_lastDoubleFreeCount = 0;
        uint64_t m_totalDoubleFreeAnomalies = 0;
        static constexpr uint64_t MAX_DOUBLE_FREE_LOG_COUNT = 3; ///< Suppress anomaly logs after this many

        // Budgets & direct delta tracking
        mutable std::mutex m_mutex;
        std::unordered_map<std::string, size_t> m_categoryBudgets;
        MemoryHealthStatus m_lastGlobalBudgetState = MemoryHealthStatus::Healthy;
        std::unordered_map<std::string, MemoryHealthStatus> m_lastCategoryBudgetStates;

        struct ManualCategoryCounter
        {
            size_t currentBytes = 0;
            size_t peakBytes = 0;
            uint64_t totalAllocations = 0;
        };
        size_t m_manualCurrentBytes = 0;
        size_t m_manualPeakBytes = 0;
        size_t m_manualActiveAllocations = 0;
        uint64_t m_manualTotalAllocations = 0;
        size_t m_untrackedFreeCount = 0;
        size_t m_sessionPeakBytes = 0;
        std::unordered_map<std::string, ManualCategoryCounter> m_manualCategories;

        // Anomaly ring buffer
        std::array<MemoryAnomaly, ANOMALY_RING_SIZE> m_anomalies{};
        int m_anomalyWriteIndex = 0;
        int m_anomalyCount = 0;

        // Saved snapshot for comparison
        MemorySnapshot m_lastSnapshot;

        // Pressure response callbacks
        std::unordered_map<std::string, PressureCallback> m_pressureCallbacks;
        MemoryHealthStatus m_previousHealthStatus = MemoryHealthStatus::Healthy;
        std::chrono::steady_clock::time_point m_lastPressureCallbackTime{};
        MemoryHealthStatus m_lastPressureCallbackSeverity = MemoryHealthStatus::Healthy;
        bool m_hasInvokedPressureCallback = false;
        static constexpr float PRESSURE_CALLBACK_COOLDOWN = 10.0f; ///< Min seconds between callback invocations
    };

} // namespace Spark
