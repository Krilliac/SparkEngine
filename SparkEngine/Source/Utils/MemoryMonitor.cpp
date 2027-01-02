/**
 * @file MemoryMonitor.cpp
 * @brief Proactive runtime memory health monitoring implementation
 *
 * Reads from MemoryDebugger each frame (at configurable intervals) to detect
 * anomalies: sustained heap growth, budget overruns, allocation spikes,
 * fragmentation trends, low stack, and double-frees. Reports anomalies
 * through Logger and DebugOverlay.
 */

#include "MemoryMonitor.h"
#include "DebugOverlay.h"
#include "LogMacros.h"
#include "MemoryDebugger.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <sstream>

// Platform-specific stack depth detection
#if defined(__linux__)
#include <pthread.h>
#elif defined(_WIN32)
// Windows stack query via TEB — not available in cross-compile, guarded below
#endif

namespace Spark
{

    namespace
    {
        constexpr float kMinCheckIntervalSec = 0.001f;
        constexpr float kMaxCheckIntervalSec = 3600.0f;
        constexpr float kMinWarningPercent = 0.01f;
        constexpr float kMaxWarningPercent = 1.0f;
        constexpr size_t kDefaultLeakRateThreshold = size_t{1} * 1024 * 1024;
        constexpr size_t kDefaultSpikeThreshold = size_t{10} * 1024 * 1024;
        constexpr size_t kDefaultStackWarningBytes = size_t{64} * 1024;

        MemoryHealthStatus MaxHealthSeverity(MemoryHealthStatus a, MemoryHealthStatus b) noexcept
        {
            return (static_cast<int>(a) >= static_cast<int>(b)) ? a : b;
        }
    } // namespace

    // ========================================================================
    // Lifecycle
    // ========================================================================

    void MemoryMonitor::Reset()
    {
        auto& debugger = MemoryDebugger::GetInstance();
        const size_t currentDebuggerBytes = debugger.GetCurrentBytes();

        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_categoryBudgets.clear();
            m_globalBudget = 0;
            m_lastGlobalBudgetState = MemoryHealthStatus::Healthy;
            m_lastCategoryBudgetStates.clear();
            m_manualCurrentBytes = 0;
            m_manualPeakBytes = 0;
            m_manualActiveAllocations = 0;
            m_manualTotalAllocations = 0;
            m_untrackedFreeCount = 0;
            m_manualCategories.clear();
            m_sessionPeakBytes = currentDebuggerBytes;
        }

        m_timeSinceLastCheck = 0.0f;
        m_checkInterval = DEFAULT_CHECK_INTERVAL;
        m_leakRateThreshold = kDefaultLeakRateThreshold;
        m_spikeThreshold = kDefaultSpikeThreshold;
        m_budgetWarningPercent = DEFAULT_BUDGET_WARNING_PERCENT;
        m_stackWarningBytes = kDefaultStackWarningBytes;

        m_healthStatus = MemoryHealthStatus::Healthy;
        m_previousHealthStatus = MemoryHealthStatus::Healthy;
        m_lastPressureCallbackTime = {};
        m_lastPressureCallbackSeverity = MemoryHealthStatus::Healthy;
        m_hasInvokedPressureCallback = false;

        m_anomalies = {};
        m_anomalyWriteIndex = 0;
        m_anomalyCount = 0;
        m_growthSamples = {};
        m_growthSampleIndex = 0;
        m_growthSampleCount = 0;

        m_lastFrameBytes = currentDebuggerBytes;
        m_lastFrameAllocCount = debugger.GetTotalAllocationCount();
        m_lastDoubleFreeCount = debugger.GetDoubleFreeCount();
        m_totalDoubleFreeAnomalies = 0;
        m_lastFragAllocCount = debugger.GetActiveAllocationCount();
        m_lastFragTotalBytes = currentDebuggerBytes;
    }

    void MemoryMonitor::Initialize()
    {
        Reset();

#ifndef NDEBUG
        m_enabled = true;
#else
        m_enabled = MemoryDebugger::GetInstance().IsEnabled();
#endif

        m_initialized = true;

        // Take initial snapshot for comparisons
        m_lastSnapshot = TakeSnapshot();

        SPARK_LOG_INFO(Spark::LogCategory::Core, "MemoryMonitor initialized (check interval: %.1fs)", m_checkInterval);
    }

    void MemoryMonitor::Update(float dt)
    {
        if (!m_enabled || !m_initialized)
        {
            return;
        }

        const float safeDt = (std::isfinite(dt) && dt > 0.0f) ? dt : 0.0f;
        if (!std::isfinite(m_timeSinceLastCheck) || m_timeSinceLastCheck < 0.0f)
        {
            m_timeSinceLastCheck = 0.0f;
        }

        // Quick per-frame checks (allocation spikes, double-frees)
        CheckAllocationSpike();
        CheckDoubleFrees();

        // Interval-based deeper checks
        const float effectiveInterval = (std::isfinite(m_checkInterval) && m_checkInterval >= kMinCheckIntervalSec)
                                            ? m_checkInterval
                                            : DEFAULT_CHECK_INTERVAL;
        m_timeSinceLastCheck += safeDt;
        if (m_timeSinceLastCheck >= effectiveInterval)
        {
            m_timeSinceLastCheck = 0.0f;
            RunHealthChecks();
        }

        UpdateOverlay();
    }

    void MemoryMonitor::Shutdown()
    {
        if (!m_initialized)
        {
            m_enabled = false;
            return;
        }

        // Log final anomaly summary
        if (m_anomalyCount > 0)
        {
            SPARK_LOG_WARN(Spark::LogCategory::Core,
                           "MemoryMonitor shutting down — %d anomalies detected during session", m_anomalyCount);
        }
        else
        {
            SPARK_LOG_INFO(Spark::LogCategory::Core, "MemoryMonitor shutting down — no anomalies detected");
        }

        DebugOverlay::GetInstance().RemoveCustomLine("MemHealth");
        m_initialized = false;
        m_enabled = false;
        m_hasInvokedPressureCallback = false;
        m_lastPressureCallbackTime = {};
        m_lastPressureCallbackSeverity = MemoryHealthStatus::Healthy;
    }

    // ========================================================================
    // Threshold & delta tracking helpers
    // ========================================================================

    void MemoryMonitor::SetLeakRateThreshold(size_t bytesPerSecond)
    {
        m_leakRateThreshold = std::max<size_t>(bytesPerSecond, MIN_BYTE_THRESHOLD);
    }

    void MemoryMonitor::SetSpikeThreshold(size_t bytesPerFrame)
    {
        m_spikeThreshold = std::max<size_t>(bytesPerFrame, MIN_BYTE_THRESHOLD);
    }

    void MemoryMonitor::SetBudgetWarningPercent(float percent)
    {
        if (!std::isfinite(percent))
        {
            m_budgetWarningPercent = DEFAULT_BUDGET_WARNING_PERCENT;
            return;
        }
        m_budgetWarningPercent = std::clamp(percent, kMinWarningPercent, kMaxWarningPercent);
    }

    void MemoryMonitor::SetStackWarningBytes(size_t remaining)
    {
        m_stackWarningBytes = std::max<size_t>(remaining, MIN_STACK_WARNING_BYTES);
    }

    void MemoryMonitor::SetCheckInterval(float seconds)
    {
        if (!std::isfinite(seconds))
        {
            m_checkInterval = DEFAULT_CHECK_INTERVAL;
            return;
        }
        m_checkInterval = std::clamp(seconds, kMinCheckIntervalSec, kMaxCheckIntervalSec);
    }

    size_t MemoryMonitor::SanitizeBudgetBytes(double budgetBytes) noexcept
    {
        if (!std::isfinite(budgetBytes) || budgetBytes <= 0.0)
        {
            return 0;
        }
        constexpr size_t kMaxSafeBudget = std::numeric_limits<size_t>::max() / 2;
        if (budgetBytes >= static_cast<double>(kMaxSafeBudget))
        {
            return kMaxSafeBudget;
        }
        return static_cast<size_t>(budgetBytes);
    }

    size_t MemoryMonitor::ComputeEffectiveCurrentBytesLocked() const
    {
        const size_t debuggerBytes = MemoryDebugger::GetInstance().GetCurrentBytes();
        if (m_manualCurrentBytes > std::numeric_limits<size_t>::max() - debuggerBytes)
        {
            return std::numeric_limits<size_t>::max();
        }
        return debuggerBytes + m_manualCurrentBytes;
    }

    size_t MemoryMonitor::RefreshSessionPeakBytes()
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        const size_t current = ComputeEffectiveCurrentBytesLocked();
        m_sessionPeakBytes = std::max(m_sessionPeakBytes, current);
        return current;
    }

    void MemoryMonitor::RecordAllocation(size_t bytes, const std::string& category)
    {
        if (bytes == 0)
        {
            return;
        }
        const std::string effectiveCategory = category.empty() ? std::string("General") : category;
        std::lock_guard<std::mutex> lock(m_mutex);
        if (bytes > std::numeric_limits<size_t>::max() - m_manualCurrentBytes)
        {
            m_manualCurrentBytes = std::numeric_limits<size_t>::max();
        }
        else
        {
            m_manualCurrentBytes += bytes;
        }
        m_manualPeakBytes = std::max(m_manualPeakBytes, m_manualCurrentBytes);
        ++m_manualActiveAllocations;
        ++m_manualTotalAllocations;

        auto& cat = m_manualCategories[effectiveCategory];
        if (bytes > std::numeric_limits<size_t>::max() - cat.currentBytes)
        {
            cat.currentBytes = std::numeric_limits<size_t>::max();
        }
        else
        {
            cat.currentBytes += bytes;
        }
        cat.peakBytes = std::max(cat.peakBytes, cat.currentBytes);
        ++cat.totalAllocations;

        const size_t effectiveTotal = ComputeEffectiveCurrentBytesLocked();
        m_sessionPeakBytes = std::max(m_sessionPeakBytes, effectiveTotal);
    }

    void MemoryMonitor::RecordDeallocation(size_t bytes, const std::string& category)
    {
        if (bytes == 0)
        {
            return;
        }
        const std::string effectiveCategory = category.empty() ? std::string("General") : category;
        std::lock_guard<std::mutex> lock(m_mutex);

        bool underflowed = false;
        size_t attributableBytes = 0;
        const auto catIt = m_manualCategories.find(effectiveCategory);
        if (catIt == m_manualCategories.end())
        {
            underflowed = true;
        }
        else if (bytes > catIt->second.currentBytes)
        {
            attributableBytes = catIt->second.currentBytes;
            catIt->second.currentBytes = 0;
            underflowed = true;
        }
        else
        {
            attributableBytes = bytes;
            catIt->second.currentBytes -= bytes;
            if (m_manualActiveAllocations > 0)
            {
                --m_manualActiveAllocations;
            }
            else
            {
                underflowed = true;
            }
        }

        if (attributableBytes > 0)
        {
            if (attributableBytes > m_manualCurrentBytes)
            {
                m_manualCurrentBytes = 0;
                underflowed = true;
            }
            else
            {
                m_manualCurrentBytes -= attributableBytes;
            }
            if (underflowed && m_manualActiveAllocations > 0)
            {
                --m_manualActiveAllocations;
            }
        }

        if (underflowed)
        {
            ++m_untrackedFreeCount;
        }
    }

    size_t MemoryMonitor::GetUntrackedFreeCount() const
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_untrackedFreeCount;
    }

    size_t MemoryMonitor::GetSessionPeakBytes() const
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        return std::max(m_sessionPeakBytes, ComputeEffectiveCurrentBytesLocked());
    }

    // ========================================================================
    // Health checks (called at intervals)
    // ========================================================================

    void MemoryMonitor::RunHealthChecks()
    {
        CheckGrowthRate();
        const MemoryHealthStatus budgetHealth = CheckCategoryBudgets();
        CheckFragmentation();
        CheckStackDepth();

        // Combine live budget health with recent transient event anomalies.
        // BudgetWarning/BudgetExceeded reflect live usage against current budgets so
        // freeing memory or clearing a budget drops health back down immediately
        // instead of staying latched at Critical for 30 seconds.
        const auto now = std::chrono::steady_clock::now();
        MemoryHealthStatus computedHealth = budgetHealth;

        const auto recentAnomalies = GetRecentAnomalies();
        for (const auto& anomaly : recentAnomalies)
        {
            if (now < anomaly.timestamp)
            {
                continue;
            }
            const auto age = std::chrono::duration_cast<std::chrono::seconds>(now - anomaly.timestamp).count();
            if (age > 30)
            {
                continue;
            }

            switch (anomaly.type)
            {
            case MemoryAnomalyType::LeakSuspected:
            case MemoryAnomalyType::StackLow:
            case MemoryAnomalyType::DoubleFree:
                computedHealth = MaxHealthSeverity(computedHealth, MemoryHealthStatus::Critical);
                break;
            case MemoryAnomalyType::AllocationSpike:
            case MemoryAnomalyType::FragmentationHigh:
                computedHealth = MaxHealthSeverity(computedHealth, MemoryHealthStatus::Warning);
                break;
            case MemoryAnomalyType::BudgetWarning:
            case MemoryAnomalyType::BudgetExceeded:
                break;
            }
        }

        const MemoryHealthStatus previousStatus = m_healthStatus;
        m_previousHealthStatus = previousStatus;
        m_healthStatus = computedHealth;

        // Fire pressure callbacks on upward transitions into Warning or Critical
        if (m_healthStatus != MemoryHealthStatus::Healthy &&
            static_cast<int>(m_healthStatus) > static_cast<int>(previousStatus))
        {
            InvokePressureCallbacks(m_healthStatus);
        }
    }

    void MemoryMonitor::RegisterPressureCallback(const std::string& name, PressureCallback callback)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_pressureCallbacks[name] = std::move(callback);
    }

    void MemoryMonitor::UnregisterPressureCallback(const std::string& name)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_pressureCallbacks.erase(name);
    }

    void MemoryMonitor::InvokePressureCallbacks(MemoryHealthStatus status)
    {
        const auto now = std::chrono::steady_clock::now();
        const bool isSeverityEscalation = !m_hasInvokedPressureCallback ||
                                          static_cast<int>(status) > static_cast<int>(m_lastPressureCallbackSeverity);
        if (!isSeverityEscalation && now > m_lastPressureCallbackTime)
        {
            const float elapsed =
                std::chrono::duration_cast<std::chrono::duration<float>>(now - m_lastPressureCallbackTime).count();
            if (std::isfinite(elapsed) && elapsed < PRESSURE_CALLBACK_COOLDOWN)
            {
                return;
            }
        }
        m_lastPressureCallbackTime = now;
        m_lastPressureCallbackSeverity = status;
        m_hasInvokedPressureCallback = true;

        // Copy callbacks under lock, invoke outside lock to avoid deadlocks
        std::vector<std::pair<std::string, PressureCallback>> callbacksCopy;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            callbacksCopy.reserve(m_pressureCallbacks.size());
            for (const auto& [name, cb] : m_pressureCallbacks)
                callbacksCopy.emplace_back(name, cb);
        }

        SPARK_LOG_WARN(Spark::LogCategory::Core, "[MemoryMonitor] Invoking %zu pressure callbacks (status: %s)",
                       callbacksCopy.size(), status == MemoryHealthStatus::Critical ? "CRITICAL" : "WARNING");

        for (const auto& [name, cb] : callbacksCopy)
        {
            try
            {
                cb(status);
                SPARK_LOG_INFO(Spark::LogCategory::Core, "[MemoryMonitor] Pressure callback '%s' completed",
                               name.c_str());
            }
            catch (const std::exception& ex)
            {
                SPARK_LOG_ERROR(Spark::LogCategory::Core, "[MemoryMonitor] Pressure callback '%s' threw: %s",
                                name.c_str(), ex.what());
            }
        }
    }

    void MemoryMonitor::CheckGrowthRate()
    {
        auto& debugger = MemoryDebugger::GetInstance();
        size_t currentBytes = 0;
        bool hasTrackingSource = debugger.IsEnabled();
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            currentBytes = ComputeEffectiveCurrentBytesLocked();
            m_sessionPeakBytes = std::max(m_sessionPeakBytes, currentBytes);
            hasTrackingSource = hasTrackingSource || m_manualTotalAllocations > 0 || m_manualCurrentBytes > 0;
        }
        if (!hasTrackingSource)
        {
            return;
        }

        // Record current sample
        GrowthSample sample;
        sample.bytes = currentBytes;
        sample.time = std::chrono::steady_clock::now();
        m_growthSamples[m_growthSampleIndex] = sample;
        m_growthSampleIndex = (m_growthSampleIndex + 1) % GROWTH_SAMPLE_COUNT;
        if (m_growthSampleCount < GROWTH_SAMPLE_COUNT)
        {
            m_growthSampleCount++;
        }

        // Need at least 3 samples to compute a meaningful rate
        if (m_growthSampleCount < 3)
        {
            return;
        }

        // Compare oldest available sample to newest
        const int oldestIndex = (m_growthSampleIndex - m_growthSampleCount + GROWTH_SAMPLE_COUNT) % GROWTH_SAMPLE_COUNT;
        const int newestIndex = (m_growthSampleIndex - 1 + GROWTH_SAMPLE_COUNT) % GROWTH_SAMPLE_COUNT;
        const auto& oldest = m_growthSamples[oldestIndex];
        const auto& newest = m_growthSamples[newestIndex];

        if (newest.time <= oldest.time)
        {
            return;
        }
        const double elapsed = std::chrono::duration<double>(newest.time - oldest.time).count();
        if (!std::isfinite(elapsed) || elapsed < 1.0)
        {
            return; // Too short to measure
        }

        // Only flag if memory is growing (not shrinking)
        if (newest.bytes <= oldest.bytes)
        {
            return;
        }

        const double growthRate = static_cast<double>(newest.bytes - oldest.bytes) / elapsed;
        if (std::isfinite(growthRate) && growthRate > static_cast<double>(m_leakRateThreshold))
        {
            const double growthMBPerSec = growthRate / (1024.0 * 1024.0);
            char desc[256];
            snprintf(desc, sizeof(desc), "Sustained heap growth: %.2f MB/s over %.1fs (threshold: %zu KB/s)",
                     growthMBPerSec, elapsed, m_leakRateThreshold / 1024);
            RecordAnomaly(MemoryAnomalyType::LeakSuspected, desc, static_cast<size_t>(growthRate));
        }
    }

    MemoryHealthStatus MemoryMonitor::CheckCategoryBudgets()
    {
        auto& debugger = MemoryDebugger::GetInstance();
        const auto debuggerCategories = debugger.GetCategoryStats();

        struct PendingBudgetAnomaly
        {
            MemoryAnomalyType type;
            std::string description;
            size_t bytes;
            std::string category;
        };
        std::vector<PendingBudgetAnomaly> pendingAnomalies;
        MemoryHealthStatus worstStatus = MemoryHealthStatus::Healthy;

        {
            std::lock_guard<std::mutex> lock(m_mutex);
            const size_t totalBytes = ComputeEffectiveCurrentBytesLocked();
            m_sessionPeakBytes = std::max(m_sessionPeakBytes, totalBytes);

            const bool hasTrackingSource =
                debugger.IsEnabled() || m_manualTotalAllocations > 0 || m_manualCurrentBytes > 0;
            if (!hasTrackingSource || (m_categoryBudgets.empty() && m_globalBudget == 0))
            {
                m_lastGlobalBudgetState = MemoryHealthStatus::Healthy;
                m_lastCategoryBudgetStates.clear();
                return MemoryHealthStatus::Healthy;
            }

            const double warningRatio =
                (std::isfinite(m_budgetWarningPercent) && m_budgetWarningPercent >= kMinWarningPercent &&
                 m_budgetWarningPercent <= kMaxWarningPercent)
                    ? static_cast<double>(m_budgetWarningPercent)
                    : static_cast<double>(DEFAULT_BUDGET_WARNING_PERCENT);

            // Global budget check
            if (m_globalBudget > 0)
            {
                const double usage = static_cast<double>(totalBytes) / static_cast<double>(m_globalBudget);
                MemoryHealthStatus globalState = MemoryHealthStatus::Healthy;
                if (totalBytes > m_globalBudget)
                {
                    globalState = MemoryHealthStatus::Critical;
                    if (m_lastGlobalBudgetState != MemoryHealthStatus::Critical)
                    {
                        char desc[256];
                        snprintf(desc, sizeof(desc), "Global memory budget exceeded: %zu KB / %zu KB (%.0f%%)",
                                 totalBytes / 1024, m_globalBudget / 1024, usage * 100.0);
                        pendingAnomalies.push_back({MemoryAnomalyType::BudgetExceeded, desc, totalBytes, {}});
                    }
                }
                else if (usage >= warningRatio)
                {
                    globalState = MemoryHealthStatus::Warning;
                    if (m_lastGlobalBudgetState == MemoryHealthStatus::Healthy)
                    {
                        char desc[256];
                        snprintf(desc, sizeof(desc), "Global memory approaching budget: %zu KB / %zu KB (%.0f%%)",
                                 totalBytes / 1024, m_globalBudget / 1024, usage * 100.0);
                        pendingAnomalies.push_back({MemoryAnomalyType::BudgetWarning, desc, totalBytes, {}});
                    }
                }
                m_lastGlobalBudgetState = globalState;
                worstStatus = MaxHealthSeverity(worstStatus, globalState);
            }
            else
            {
                m_lastGlobalBudgetState = MemoryHealthStatus::Healthy;
            }

            // Combine debugger and manual per-category bytes
            std::unordered_map<std::string, size_t> combinedCategoryBytes;
            for (const auto& cat : debuggerCategories)
            {
                combinedCategoryBytes[cat.name] = cat.currentBytes;
            }
            for (const auto& [name, manualCat] : m_manualCategories)
            {
                size_t& dst = combinedCategoryBytes[name];
                if (manualCat.currentBytes > std::numeric_limits<size_t>::max() - dst)
                {
                    dst = std::numeric_limits<size_t>::max();
                }
                else
                {
                    dst += manualCat.currentBytes;
                }
            }

            for (const auto& [categoryName, budget] : m_categoryBudgets)
            {
                if (budget == 0)
                {
                    m_lastCategoryBudgetStates.erase(categoryName);
                    continue;
                }

                const auto bytesIt = combinedCategoryBytes.find(categoryName);
                const size_t currentBytes = (bytesIt != combinedCategoryBytes.end()) ? bytesIt->second : 0;
                const double usage = static_cast<double>(currentBytes) / static_cast<double>(budget);
                const MemoryHealthStatus prevCatState = m_lastCategoryBudgetStates.contains(categoryName)
                                                            ? m_lastCategoryBudgetStates[categoryName]
                                                            : MemoryHealthStatus::Healthy;
                MemoryHealthStatus catState = MemoryHealthStatus::Healthy;

                if (currentBytes > budget)
                {
                    catState = MemoryHealthStatus::Critical;
                    if (prevCatState != MemoryHealthStatus::Critical)
                    {
                        char desc[256];
                        snprintf(desc, sizeof(desc), "%s budget exceeded: %zu KB / %zu KB (%.0f%%)",
                                 categoryName.c_str(), currentBytes / 1024, budget / 1024, usage * 100.0);
                        pendingAnomalies.push_back(
                            {MemoryAnomalyType::BudgetExceeded, desc, currentBytes, categoryName});
                    }
                }
                else if (usage >= warningRatio)
                {
                    catState = MemoryHealthStatus::Warning;
                    if (prevCatState == MemoryHealthStatus::Healthy)
                    {
                        char desc[256];
                        snprintf(desc, sizeof(desc), "%s approaching budget: %zu KB / %zu KB (%.0f%%)",
                                 categoryName.c_str(), currentBytes / 1024, budget / 1024, usage * 100.0);
                        pendingAnomalies.push_back(
                            {MemoryAnomalyType::BudgetWarning, desc, currentBytes, categoryName});
                    }
                }

                m_lastCategoryBudgetStates[categoryName] = catState;
                worstStatus = MaxHealthSeverity(worstStatus, catState);
            }
        }

        for (const auto& pending : pendingAnomalies)
        {
            RecordAnomaly(pending.type, pending.description, pending.bytes, pending.category);
        }
        return worstStatus;
    }

    void MemoryMonitor::CheckAllocationSpike()
    {
        auto& debugger = MemoryDebugger::GetInstance();
        size_t currentBytes = 0;
        uint64_t currentTotalAllocs = 0;
        bool hasTrackingSource = debugger.IsEnabled();
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            currentBytes = ComputeEffectiveCurrentBytesLocked();
            m_sessionPeakBytes = std::max(m_sessionPeakBytes, currentBytes);
            currentTotalAllocs = debugger.GetTotalAllocationCount() + m_manualTotalAllocations;
            hasTrackingSource = hasTrackingSource || m_manualTotalAllocations > 0 || m_manualCurrentBytes > 0;
        }
        if (!hasTrackingSource)
        {
            return;
        }

        // Guard against MemoryDebugger::Reset() dropping counters below our saved baseline.
        if (currentTotalAllocs < m_lastFrameAllocCount)
        {
            m_lastFrameBytes = 0;
            m_growthSampleIndex = 0;
            m_growthSampleCount = 0;
            m_lastFragAllocCount = 0;
            m_lastFragTotalBytes = 0;
        }

        // Only flag positive spikes (sudden growth); shrinking frames never underflow.
        if (currentBytes > m_lastFrameBytes)
        {
            const size_t delta = currentBytes - m_lastFrameBytes;
            if (delta > m_spikeThreshold)
            {
                char desc[256];
                snprintf(desc, sizeof(desc), "Allocation spike: +%zu KB in one frame (threshold: %zu KB)", delta / 1024,
                         m_spikeThreshold / 1024);
                RecordAnomaly(MemoryAnomalyType::AllocationSpike, desc, delta);
            }
        }

        m_lastFrameBytes = currentBytes;
        m_lastFrameAllocCount = currentTotalAllocs;
    }

    void MemoryMonitor::CheckFragmentation()
    {
        auto& debugger = MemoryDebugger::GetInstance();
        if (!debugger.IsEnabled())
            return;

        size_t currentAllocCount = debugger.GetActiveAllocationCount();
        size_t currentTotalBytes = debugger.GetCurrentBytes();

        // Fragmentation signal: allocation count rising while total bytes stable
        // (many small allocations replacing fewer large ones)
        if (m_lastFragTotalBytes > 0 && currentTotalBytes > 0)
        {
            // Only check if total bytes hasn't grown much (within 10%)
            double bytesRatio = static_cast<double>(currentTotalBytes) / static_cast<double>(m_lastFragTotalBytes);
            if (bytesRatio >= 0.9 && bytesRatio <= 1.1 && m_lastFragAllocCount > 0)
            {
                double allocRatio = static_cast<double>(currentAllocCount) / static_cast<double>(m_lastFragAllocCount);
                // Allocation count grew by >50% while bytes stayed stable
                if (allocRatio > 1.5 && currentAllocCount > 100)
                {
                    char desc[256];
                    snprintf(desc, sizeof(desc),
                             "Fragmentation trend: alloc count %zu -> %zu (+%.0f%%) "
                             "while bytes stable at ~%zu KB",
                             m_lastFragAllocCount, currentAllocCount, (allocRatio - 1.0) * 100.0,
                             currentTotalBytes / 1024);
                    RecordAnomaly(MemoryAnomalyType::FragmentationHigh, desc, currentTotalBytes);
                }
            }
        }

        m_lastFragAllocCount = currentAllocCount;
        m_lastFragTotalBytes = currentTotalBytes;
    }

    void MemoryMonitor::CheckStackDepth()
    {
        size_t remaining = GetRemainingStackBytes();
        if (remaining == 0)
            return; // Platform doesn't support this check

        if (remaining < m_stackWarningBytes)
        {
            char desc[256];
            snprintf(desc, sizeof(desc), "Low stack space: %zu KB remaining (threshold: %zu KB)", remaining / 1024,
                     m_stackWarningBytes / 1024);
            RecordAnomaly(MemoryAnomalyType::StackLow, desc, remaining);
        }
    }

    void MemoryMonitor::CheckDoubleFrees()
    {
        auto& debugger = MemoryDebugger::GetInstance();
        if (!debugger.IsEnabled())
        {
            return;
        }

        const uint64_t current = debugger.GetDoubleFreeCount();
        if (current < m_lastDoubleFreeCount)
        {
            m_lastDoubleFreeCount = 0;
        }
        if (current > m_lastDoubleFreeCount)
        {
            const uint64_t newCount = current - m_lastDoubleFreeCount;
            m_totalDoubleFreeAnomalies += newCount;

            // Rate-limit anomaly recording to avoid log spam from repeated double-frees.
            // Log the first few individually, then batch subsequent detections.
            if (m_totalDoubleFreeAnomalies <= MAX_DOUBLE_FREE_LOG_COUNT)
            {
                char desc[256];
                snprintf(desc, sizeof(desc), "Double-free detected: %llu new event(s) (total: %llu)",
                         static_cast<unsigned long long>(newCount), static_cast<unsigned long long>(current));
                RecordAnomaly(MemoryAnomalyType::DoubleFree, desc);
            }
            else if (m_totalDoubleFreeAnomalies == MAX_DOUBLE_FREE_LOG_COUNT + newCount)
            {
                // Log one final summary message when we first exceed the threshold
                char desc[256];
                snprintf(desc, sizeof(desc),
                         "Double-free log suppressed after %llu events (total: %llu). "
                         "Check MemoryDebugger for full count.",
                         static_cast<unsigned long long>(m_totalDoubleFreeAnomalies),
                         static_cast<unsigned long long>(current));
                RecordAnomaly(MemoryAnomalyType::DoubleFree, desc);
            }
            // else: silently count — anomaly ring buffer and debugger still track the full count
        }
        m_lastDoubleFreeCount = current;
    }

    // ========================================================================
    // Overlay integration
    // ========================================================================

    void MemoryMonitor::UpdateOverlay()
    {
        auto& overlay = DebugOverlay::GetInstance();
        if (!overlay.IsEnabled())
            return;

        const MemorySnapshot snap = TakeSnapshot();
        size_t currentMB = snap.totalBytes / (1024 * 1024);
        size_t peakMB = snap.peakBytes / (1024 * 1024);

        char status[128] = {};
        DirectX::XMFLOAT4 color;

        switch (m_healthStatus)
        {
        case MemoryHealthStatus::Healthy:
            snprintf(status, sizeof(status), "OK | %zu MB (peak %zu MB)", currentMB, peakMB);
            color = {0.0f, 1.0f, 0.0f, 1.0f}; // Green
            break;
        case MemoryHealthStatus::Warning:
            snprintf(status, sizeof(status), "WARN | %zu MB (peak %zu MB) | %d anomalies", currentMB, peakMB,
                     m_anomalyCount);
            color = {1.0f, 1.0f, 0.0f, 1.0f}; // Yellow
            break;
        case MemoryHealthStatus::Critical:
            snprintf(status, sizeof(status), "CRIT | %zu MB (peak %zu MB) | %d anomalies", currentMB, peakMB,
                     m_anomalyCount);
            color = {1.0f, 0.0f, 0.0f, 1.0f}; // Red
            break;
        }

        overlay.AddCustomLine("MemHealth", status, color);
    }

    // ========================================================================
    // Anomaly recording
    // ========================================================================

    void MemoryMonitor::RecordAnomaly(MemoryAnomalyType type, const std::string& description, size_t bytes,
                                      const std::string& category)
    {
        MemoryAnomaly anomaly;
        anomaly.type = type;
        anomaly.description = description;
        anomaly.timestamp = std::chrono::steady_clock::now();
        anomaly.relevantBytes = bytes;
        anomaly.category = category;

        m_anomalies[m_anomalyWriteIndex] = anomaly;
        m_anomalyWriteIndex = (m_anomalyWriteIndex + 1) % ANOMALY_RING_SIZE;
        if (m_anomalyCount < ANOMALY_RING_SIZE)
            m_anomalyCount++;

        // Log based on severity
        bool isCritical = (type == MemoryAnomalyType::BudgetExceeded || type == MemoryAnomalyType::LeakSuspected ||
                           type == MemoryAnomalyType::StackLow || type == MemoryAnomalyType::DoubleFree);

        if (isCritical)
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Core, "[MemoryMonitor] %s", description.c_str());
        }
        else
        {
            SPARK_LOG_WARN(Spark::LogCategory::Core, "[MemoryMonitor] %s", description.c_str());
        }
    }

    // ========================================================================
    // Budget management
    // ========================================================================

    void MemoryMonitor::SetCategoryBudget(const std::string& category, size_t budgetBytes)
    {
        if (category.empty())
        {
            return;
        }
        std::lock_guard<std::mutex> lock(m_mutex);
        if (budgetBytes == 0)
        {
            m_categoryBudgets.erase(category);
            m_lastCategoryBudgetStates.erase(category);
        }
        else
        {
            m_categoryBudgets[category] = budgetBytes;
        }
    }

    void MemoryMonitor::SetCategoryBudgetFromFloat(const std::string& category, double budgetBytes)
    {
        SetCategoryBudget(category, SanitizeBudgetBytes(budgetBytes));
    }

    void MemoryMonitor::SetGlobalBudget(size_t budgetBytes)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_globalBudget = budgetBytes;
        if (budgetBytes == 0)
        {
            m_lastGlobalBudgetState = MemoryHealthStatus::Healthy;
        }
    }

    void MemoryMonitor::SetGlobalBudgetFromFloat(double budgetBytes)
    {
        SetGlobalBudget(SanitizeBudgetBytes(budgetBytes));
    }

    size_t MemoryMonitor::GetGlobalBudget() const
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_globalBudget;
    }

    std::unordered_map<std::string, size_t> MemoryMonitor::GetCategoryBudgets() const
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_categoryBudgets;
    }

    // ========================================================================
    // Snapshots
    // ========================================================================

    MemorySnapshot MemoryMonitor::TakeSnapshot() const
    {
        auto& debugger = MemoryDebugger::GetInstance();
        const auto debuggerCategories = debugger.GetCategoryStats();

        MemorySnapshot snap;
        snap.timestamp = std::chrono::steady_clock::now();
        snap.doubleFreeCount = debugger.GetDoubleFreeCount();

        const auto saturatingAddSize = [](size_t a, size_t b) noexcept -> size_t
        { return (b > std::numeric_limits<size_t>::max() - a) ? std::numeric_limits<size_t>::max() : (a + b); };
        const auto saturatingAddU64 = [](uint64_t a, uint64_t b) noexcept -> uint64_t
        { return (b > std::numeric_limits<uint64_t>::max() - a) ? std::numeric_limits<uint64_t>::max() : (a + b); };

        std::lock_guard<std::mutex> lock(m_mutex);
        snap.totalBytes = ComputeEffectiveCurrentBytesLocked();
        snap.peakBytes = std::max(m_sessionPeakBytes, snap.totalBytes);
        snap.activeAllocations = saturatingAddSize(debugger.GetActiveAllocationCount(), m_manualActiveAllocations);
        snap.totalAllocationCount = saturatingAddU64(debugger.GetTotalAllocationCount(), m_manualTotalAllocations);

        std::unordered_map<std::string, size_t> indexByName;
        snap.categories.reserve(debuggerCategories.size() + m_manualCategories.size());
        for (const auto& cat : debuggerCategories)
        {
            MemorySnapshot::CategoryEntry entry;
            entry.name = cat.name;
            entry.currentBytes = cat.currentBytes;
            entry.peakBytes = cat.peakBytes;
            entry.totalAllocations = cat.totalAllocations;
            indexByName[entry.name] = snap.categories.size();
            snap.categories.push_back(std::move(entry));
        }
        for (const auto& [name, manualCat] : m_manualCategories)
        {
            const auto it = indexByName.find(name);
            if (it == indexByName.end())
            {
                MemorySnapshot::CategoryEntry entry;
                entry.name = name;
                entry.currentBytes = manualCat.currentBytes;
                entry.peakBytes = manualCat.peakBytes;
                entry.totalAllocations = manualCat.totalAllocations;
                snap.categories.push_back(std::move(entry));
            }
            else
            {
                auto& existing = snap.categories[it->second];
                existing.currentBytes = saturatingAddSize(existing.currentBytes, manualCat.currentBytes);
                existing.peakBytes = std::max({existing.peakBytes, manualCat.peakBytes, existing.currentBytes});
                existing.totalAllocations = saturatingAddU64(existing.totalAllocations, manualCat.totalAllocations);
            }
        }

        return snap;
    }

    std::string MemoryMonitor::CompareSnapshots(const MemorySnapshot& before, const MemorySnapshot& after)
    {
        std::ostringstream ss;
        ss << "=== Memory Snapshot Comparison ===\n";

        const int64_t elapsed =
            (after.timestamp >= before.timestamp)
                ? std::chrono::duration_cast<std::chrono::milliseconds>(after.timestamp - before.timestamp).count()
                : 0;
        ss << "Time elapsed: " << elapsed << " ms\n";

        const auto signedDiff = [](size_t from, size_t to) -> int64_t
        {
            if (to >= from)
            {
                const size_t pos = to - from;
                return (pos > static_cast<size_t>(std::numeric_limits<int64_t>::max()))
                           ? std::numeric_limits<int64_t>::max()
                           : static_cast<int64_t>(pos);
            }
            const size_t neg = from - to;
            return (neg > static_cast<size_t>(std::numeric_limits<int64_t>::max()))
                       ? std::numeric_limits<int64_t>::min()
                       : -static_cast<int64_t>(neg);
        };

        // Total bytes diff
        const int64_t bytesDiff = signedDiff(before.totalBytes, after.totalBytes);
        ss << "Total bytes: " << before.totalBytes / 1024 << " KB -> " << after.totalBytes / 1024 << " KB ("
           << (bytesDiff >= 0 ? "+" : "") << bytesDiff / 1024 << " KB)\n";

        // Allocation count diff
        const int64_t allocDiff = signedDiff(before.activeAllocations, after.activeAllocations);
        ss << "Active allocations: " << before.activeAllocations << " -> " << after.activeAllocations << " ("
           << (allocDiff >= 0 ? "+" : "") << allocDiff << ")\n";

        // Per-category changes (cover both categories present in after AND categories freed to empty)
        ss << "\nPer-category changes:\n";
        std::unordered_map<std::string, size_t> beforeMap;
        for (const auto& cat : before.categories)
        {
            beforeMap[cat.name] = cat.currentBytes;
        }

        std::unordered_map<std::string, size_t> afterMap;
        for (const auto& cat : after.categories)
        {
            afterMap[cat.name] = cat.currentBytes;
            size_t prev = 0;
            const auto it = beforeMap.find(cat.name);
            if (it != beforeMap.end())
            {
                prev = it->second;
            }

            const int64_t diff = signedDiff(prev, cat.currentBytes);
            if (diff != 0)
            {
                ss << "  " << cat.name << ": " << prev / 1024 << " KB -> " << cat.currentBytes / 1024 << " KB ("
                   << (diff >= 0 ? "+" : "") << diff / 1024 << " KB)\n";
            }
        }

        for (const auto& cat : before.categories)
        {
            if (!afterMap.contains(cat.name) && cat.currentBytes != 0)
            {
                const int64_t diff = signedDiff(cat.currentBytes, 0);
                ss << "  " << cat.name << ": " << cat.currentBytes / 1024 << " KB -> 0 KB (" << diff / 1024 << " KB)\n";
            }
        }

        return ss.str();
    }

    // ========================================================================
    // Query
    // ========================================================================

    std::string MemoryMonitor::GetStatusReport() const
    {
        auto& debugger = MemoryDebugger::GetInstance();

        std::ostringstream ss;
        ss << "=== Memory Monitor Status ===\n";

        const char* healthStr = "HEALTHY";
        if (m_healthStatus == MemoryHealthStatus::Warning)
            healthStr = "WARNING";
        else if (m_healthStatus == MemoryHealthStatus::Critical)
            healthStr = "CRITICAL";
        ss << "Health: " << healthStr << "\n";

        const MemorySnapshot snap = TakeSnapshot();
        ss << "Current: " << snap.totalBytes / 1024 << " KB\n";
        ss << "Peak: " << snap.peakBytes / 1024 << " KB\n";
        ss << "Active allocations: " << snap.activeAllocations << "\n";
        ss << "Total allocs: " << snap.totalAllocationCount << "\n";
        ss << "Double-frees: " << snap.doubleFreeCount << "\n";
        ss << "Anomalies recorded: " << m_anomalyCount << "\n";

        // Show budgets
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            if (m_globalBudget > 0)
                ss << "Global budget: " << m_globalBudget / (1024 * 1024) << " MB\n";
            if (!m_categoryBudgets.empty())
            {
                ss << "Category budgets:\n";
                for (const auto& [name, budget] : m_categoryBudgets)
                    ss << "  " << name << ": " << budget / (1024 * 1024) << " MB\n";
            }
        }

        return ss.str();
    }

    std::vector<MemoryAnomaly> MemoryMonitor::GetRecentAnomalies() const
    {
        std::vector<MemoryAnomaly> result;
        result.reserve(m_anomalyCount);

        // Read from ring buffer, most recent first
        for (int i = 0; i < m_anomalyCount; i++)
        {
            int idx = (m_anomalyWriteIndex - 1 - i + ANOMALY_RING_SIZE) % ANOMALY_RING_SIZE;
            result.push_back(m_anomalies[idx]);
        }
        return result;
    }

    // ========================================================================
    // Platform-specific stack depth
    // ========================================================================

    size_t MemoryMonitor::GetRemainingStackBytes()
    {
#if defined(__linux__)
        pthread_attr_t attr;
        if (pthread_getattr_np(pthread_self(), &attr) != 0)
            return 0;

        void* stackAddr = nullptr;
        size_t stackSize = 0;
        if (pthread_attr_getstack(&attr, &stackAddr, &stackSize) != 0)
        {
            pthread_attr_destroy(&attr);
            return 0;
        }
        pthread_attr_destroy(&attr);

        // Stack grows downward: remaining = current SP - stack base
        auto* stackBase = static_cast<char*>(stackAddr);
        char localVar = 0;
        auto* currentSP = &localVar;

        if (currentSP < stackBase || currentSP > stackBase + stackSize)
            return 0; // Sanity check

        size_t remaining = static_cast<size_t>(currentSP - stackBase);
        return remaining;
#elif defined(_WIN32)
        // Windows: use NtCurrentTeb() to get stack limits
        // Not available in cross-compile environments; return 0 as fallback
        return 0;
#else
        return 0;
#endif
    }

} // namespace Spark
