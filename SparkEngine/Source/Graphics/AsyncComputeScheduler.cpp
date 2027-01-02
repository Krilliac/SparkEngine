/**
 * @file AsyncComputeScheduler.cpp
 * @brief Implementation of the async compute workload scheduler
 * @author Spark Engine Team
 * @date 2026
 *
 * D3D11 path: dispatches compute shaders synchronously on the immediate
 * context. The API surface is identical to what D3D12/Vulkan backends
 * would use, so call sites remain unchanged when adding real async queues.
 */

#include "AsyncComputeScheduler.h"
#include "Utils/LogMacros.h"

#include <algorithm>
#include <chrono>
#include <queue>
#include <unordered_map>

namespace Spark::Graphics
{

    // ============================================================================
    // Singleton
    // ============================================================================

    AsyncComputeScheduler& AsyncComputeScheduler::GetInstance()
    {
        static AsyncComputeScheduler instance;
        return instance;
    }

    // ============================================================================
    // Lifecycle
    // ============================================================================

    bool AsyncComputeScheduler::Initialize()
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_initialized.load(std::memory_order_acquire))
        {
            return true;
        }

        m_pendingQueue.clear();
        m_completedHandles.clear();
        m_stats = {};

#ifdef SPARK_PLATFORM_WINDOWS
        m_deviceContext = nullptr;
        m_registeredShaders.clear();
#endif

        m_initialized.store(true, std::memory_order_release);
        SPARK_LOG_INFO(Spark::LogCategory::Graphics, "AsyncComputeScheduler initialized");
        return true;
    }

    void AsyncComputeScheduler::Shutdown()
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_initialized.exchange(false, std::memory_order_acq_rel))
        {
            return;
        }
        SPARK_LOG_INFO(Spark::LogCategory::Graphics, "AsyncComputeScheduler shutting down (total dispatches: %u)",
                       m_stats.totalDispatches);

        m_pendingQueue.clear();
        m_completedHandles.clear();
        m_stats = {};

#ifdef SPARK_PLATFORM_WINDOWS
        m_deviceContext = nullptr;
        m_registeredShaders.clear();
#endif
    }

    // ============================================================================
    // Platform-specific setup (D3D11)
    // ============================================================================

#ifdef SPARK_PLATFORM_WINDOWS

    void AsyncComputeScheduler::SetDeviceContext(ID3D11DeviceContext* context)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_deviceContext = context;
    }

    void AsyncComputeScheduler::RegisterComputeShader(const std::string& name, ID3D11ComputeShader* shader)
    {
        std::lock_guard<std::mutex> lock(m_mutex);

        // Replace existing registration if present
        for (auto& [registeredName, registeredShader] : m_registeredShaders)
        {
            if (registeredName == name)
            {
                registeredShader = shader;
                SPARK_LOG_DEBUG(Spark::LogCategory::Graphics, "AsyncCompute: re-registered shader '%s'", name.c_str());
                return;
            }
        }

        m_registeredShaders.emplace_back(name, shader);
        SPARK_LOG_DEBUG(Spark::LogCategory::Graphics, "AsyncCompute: registered shader '%s' (%zu total)", name.c_str(),
                        m_registeredShaders.size());
    }

    ID3D11ComputeShader* AsyncComputeScheduler::FindShader(const std::string& name) const
    {
        for (const auto& [registeredName, shader] : m_registeredShaders)
        {
            if (registeredName == name)
            {
                return shader;
            }
        }
        return nullptr;
    }

#endif // SPARK_PLATFORM_WINDOWS

    bool AsyncComputeScheduler::DispatchWorkItem(const ComputeWorkItem& item)
    {
        // SubmitComputeWork has already validated all three group counts.
        if (item.executeCPU)
        {
            return item.executeCPU();
        }

#ifdef SPARK_PLATFORM_WINDOWS
        if (!m_deviceContext || m_deviceContext->GetType() != D3D11_DEVICE_CONTEXT_IMMEDIATE)
        {
            SPARK_LOG_WARN(Spark::LogCategory::Graphics, "AsyncCompute: dispatch skipped, no immediate context");
            return false;
        }

        ID3D11ComputeShader* shader = FindShader(item.shaderName);
        if (shader == nullptr)
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Graphics, "AsyncCompute: shader '%s' not found for dispatch",
                            item.shaderName.c_str());
            return false;
        }

        Microsoft::WRL::ComPtr<ID3D11Device> device, shaderDevice;
        m_deviceContext->GetDevice(&device);
        shader->GetDevice(&shaderDevice);
        if (!device || device.Get() != shaderDevice.Get() || FAILED(device->GetDeviceRemovedReason()))
        {
            return false;
        }

        // Bind compute shader
        m_deviceContext->CSSetShader(shader, nullptr, 0);

        // Dispatch the compute work
        m_deviceContext->Dispatch(item.threadGroupsX, item.threadGroupsY, item.threadGroupsZ);

        // Unbind compute shader to avoid resource hazards
        m_deviceContext->CSSetShader(nullptr, nullptr, 0);
        return true;
#else
        return false;
#endif
    }

    // ============================================================================
    // Work submission
    // ============================================================================

    ComputeWorkHandle AsyncComputeScheduler::SubmitComputeWork(const ComputeWorkItem& item)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_initialized.load(std::memory_order_acquire) || item.threadGroupsX == 0 || item.threadGroupsY == 0 ||
            item.threadGroupsZ == 0 || item.threadGroupsX > 65535 || item.threadGroupsY > 65535 ||
            item.threadGroupsZ > 65535 || m_pendingQueue.size() >= 65536 || item.dependencies.size() > 65536)
        {
            return {};
        }
        const uint64_t next = m_nextHandleId.load(std::memory_order_relaxed);
        if (next == ComputeWorkHandle::INVALID)
        {
            return {};
        }
        ComputeWorkHandle handle{next};
        m_nextHandleId.store(next + 1, std::memory_order_relaxed);
        m_pendingQueue.push_back(PendingWork{handle, item});
        return handle;
    }

    // ============================================================================
    // Flush — dispatch all pending work
    // ============================================================================

    void AsyncComputeScheduler::Flush()
    {
        // Serialize scheduling and immediate-context use with submission and lifecycle changes.
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_initialized.load(std::memory_order_acquire))
        {
            return;
        }
        const auto flushStart = std::chrono::high_resolution_clock::now();
        std::vector<PendingWork> workToDispatch = std::move(m_pendingQueue);
        m_pendingQueue.clear();
        const size_t count = workToDispatch.size();
        std::unordered_map<uint64_t, size_t> indices;
        std::vector<size_t> indegrees(count, 0);
        std::vector<std::vector<size_t>> successors(count);
        bool valid = true;
        for (size_t i = 0; i < count; ++i)
        {
            if (!workToDispatch[i].handle.IsValid() || !indices.emplace(workToDispatch[i].handle.id, i).second)
            {
                valid = false;
            }
        }
        for (size_t i = 0; i < count && valid; ++i)
        {
            std::unordered_set<uint64_t> seenDependencies;
            for (const auto dependency : workToDispatch[i].item.dependencies)
            {
                if (!dependency.IsValid() || !seenDependencies.insert(dependency.id).second)
                {
                    valid = false;
                    break;
                }
                const auto predecessor = indices.find(dependency.id);
                if (predecessor != indices.end())
                {
                    ++indegrees[i];
                    successors[predecessor->second].push_back(i);
                }
                else if (!m_completedHandles.contains(dependency.id))
                {
                    valid = false;
                    break;
                }
            }
        }
        const auto compare = [&workToDispatch](size_t left, size_t right)
        {
            const auto& a = workToDispatch[left];
            const auto& b = workToDispatch[right];
            return a.item.priority == b.item.priority ? a.handle.id > b.handle.id : a.item.priority < b.item.priority;
        };
        std::priority_queue<size_t, std::vector<size_t>, decltype(compare)> ready(compare);
        for (size_t i = 0; i < count && valid; ++i)
        {
            if (indegrees[i] == 0)
            {
                ready.push(i);
            }
        }
        std::vector<size_t> order;
        order.reserve(count);
        while (!ready.empty())
        {
            const size_t next = ready.top();
            ready.pop();
            order.push_back(next);
            for (const size_t successor : successors[next])
            {
                if (--indegrees[successor] == 0)
                {
                    ready.push(successor);
                }
            }
        }
        // Validate the entire batch before issuing any dispatch.
        if (!valid || order.size() != count)
        {
            ++m_stats.dependencyErrors;
            m_stats.rejectedItems += static_cast<uint32_t>(count);
        }
        else
        {
            for (const size_t index : order)
            {
                const auto& work = workToDispatch[index];
                // Topological order guarantees an attempt, not a successful producer.
                const auto& dependencies = work.item.dependencies;
                if (!std::all_of(dependencies.begin(), dependencies.end(),
                                 [this](ComputeWorkHandle h) { return m_completedHandles.contains(h.id); }) ||
                    !DispatchWorkItem(work.item))
                {
                    ++m_stats.rejectedItems;
                    continue;
                }
                m_completedHandles.insert(work.handle.id);
                ++m_stats.dispatchesThisFrame;
                ++m_stats.totalDispatches;
            }
        }
        const float elapsedMs =
            std::chrono::duration<float, std::milli>(std::chrono::high_resolution_clock::now() - flushStart).count();
        m_stats.lastFlushTimeMs = elapsedMs;
        m_stats.totalFlushTimeMs += elapsedMs;
        ++m_stats.flushCount;
    }

    // ============================================================================
    // Wait — synchronization point
    // ============================================================================

    void AsyncComputeScheduler::WaitForCompletion()
    {
        // D3D11 immediate context dispatch is synchronous, so nothing to wait on.
        // D3D12/Vulkan backends would fence-wait on the async compute queue here.
    }

    // ============================================================================
    // Frame management
    // ============================================================================

    void AsyncComputeScheduler::BeginFrame()
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_pendingQueue.clear();
        m_completedHandles.clear();
        m_stats.dispatchesThisFrame = 0;
        m_stats.rejectedItems = 0;
        m_stats.dependencyErrors = 0;
        m_stats.pendingItems = 0;
    }

    // ============================================================================
    // Statistics and console reporting
    // ============================================================================

    AsyncComputeStats AsyncComputeScheduler::GetStats() const
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        AsyncComputeStats stats = m_stats;
        stats.pendingItems = static_cast<uint32_t>(m_pendingQueue.size());
        return stats;
    }

    std::string AsyncComputeScheduler::Console_GetStatus() const
    {
        auto stats = GetStats();

        std::string status = "Async Compute Scheduler:\n";
        status += "  Initialized:       " + std::string(IsInitialized() ? "yes" : "no") + "\n";
        status += "  Total dispatches:  " + std::to_string(stats.totalDispatches) + "\n";
        status += "  Frame dispatches:  " + std::to_string(stats.dispatchesThisFrame) + "\n";
        status += "  Pending items:     " + std::to_string(stats.pendingItems) + "\n";
        status += "  Dependency errors: " + std::to_string(stats.dependencyErrors) + "\n";
        status += "  Rejected items:    " + std::to_string(stats.rejectedItems) + "\n";
        status += "  Flush count:       " + std::to_string(stats.flushCount) + "\n";

        float avgFlushMs =
            (stats.flushCount > 0) ? (stats.totalFlushTimeMs / static_cast<float>(stats.flushCount)) : 0.0f;
        status += "  Last flush time:   " + std::to_string(stats.lastFlushTimeMs) + " ms\n";
        status += "  Avg flush time:    " + std::to_string(avgFlushMs) + " ms\n";

#ifdef SPARK_PLATFORM_WINDOWS
        std::lock_guard<std::mutex> lock(m_mutex);
        status += "  Backend:           D3D11 (immediate context)\n";
        status += "  Context bound:     " + std::string(m_deviceContext != nullptr ? "yes" : "no") + "\n";
#else
        status += "  Backend:           None (headless)\n";
#endif

        return status;
    }

} // namespace Spark::Graphics
