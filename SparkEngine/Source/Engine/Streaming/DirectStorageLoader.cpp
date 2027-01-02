/**
 * @file DirectStorageLoader.cpp
 * @brief GPU-direct asset loading via DirectStorage (Windows 11+)
 * @author Spark Engine Team
 * @date 2026
 */

#include "DirectStorageLoader.h"
#include "../../Utils/FileUtils.h"
#include "../../Utils/LogMacros.h"
#include "../../Utils/ScopeGuard.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <new>
#include <thread>
#include <utility>

#ifdef SPARK_PLATFORM_WINDOWS
#include <windows.h>
#endif

namespace Spark::Streaming
{

    DirectStorageLoader::~DirectStorageLoader()
    {
        Shutdown(); // also stops and joins the I/O worker pool
    }

    bool DirectStorageLoader::Initialize(void* graphicsDevice)
    {
        std::lock_guard lock(m_mutex);
        if (m_initialized)
        {
            return true;
        }

        // Probe for DirectStorage runtime (dstorage.dll) on Windows.
        // When the DLL is present (Windows 11+ with DirectStorage SDK installed),
        // the hardware path could be activated via DStorageGetFactory().
        // For now we detect availability and report it, but always use the
        // async I/O fallback since full queue integration requires a D3D12 device.
        m_stats.usingDirectStorage = false;
        m_stats.usingGPUDecompression = false;

#ifdef SPARK_PLATFORM_WINDOWS
        HMODULE dstorageModule = LoadLibraryExW(L"dstorage.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (dstorageModule != nullptr)
        {
            // DirectStorage runtime is present in System32, but no IDStorageQueue
            // hardware pipeline is wired yet; keep usingDirectStorage = false until
            // a real hardware queue is created.
            FreeLibrary(dstorageModule);
        }
        static_cast<void>(graphicsDevice);
#else
        // DirectStorage is Windows-only; Linux/macOS use async I/O fallback.
        static_cast<void>(graphicsDevice);
#endif

        m_initialized = true;
        SPARK_LOG_INFO(Spark::LogCategory::Scene, "DirectStorageLoader initialized (hardware=%s, GPU decompression=%s)",
                       m_stats.usingDirectStorage ? "yes" : "no", m_stats.usingGPUDecompression ? "yes" : "no");
        return true;
    }

    void DirectStorageLoader::Shutdown()
    {
        // Stop and join workers before clearing containers: workers lock m_mutex to
        // publish bandwidth stats, and Flush() may have started workers even without Initialize().
        StopIoWorkers();

        std::lock_guard lock(m_mutex);
        if (m_initialized)
        {
            SPARK_LOG_INFO(Spark::LogCategory::Scene,
                           "DirectStorageLoader shutting down (%zu active, %llu total bytes)", m_activeRequests.size(),
                           static_cast<unsigned long long>(m_stats.totalBytesLoaded));
            m_initialized = false;
        }
        m_activeRequests.clear();
        m_pendingQueue.clear();
        m_completedRequests.clear();
        for (const auto& [id, request] : m_callbackRequests)
        {
            request->cancelled.store(true, std::memory_order_release);
        }
        m_callbackRequests.clear();
        m_stats.pendingRequests = 0;
    }

    LoadRequestHandle DirectStorageLoader::Submit(const LoadRequest& request)
    {
        std::lock_guard lock(m_mutex);

        auto internal = std::make_shared<InternalRequest>();
        internal->request = request;
        uint64_t newId = m_nextHandleId++;
        if (m_nextHandleId == 0)
        {
            m_nextHandleId = 1;
        }
        internal->handle = {newId};
        internal->status.store(LoadStatus::Pending, std::memory_order_relaxed);

        m_pendingQueue.push_back(internal);
        m_stats.totalRequests++;
        m_stats.pendingRequests++;

        SPARK_LOG_DEBUG(Spark::LogCategory::Scene, "Submitted load request #%llu: %s (offset=%llu, size=%llu)",
                        static_cast<unsigned long long>(internal->handle.id), request.filePath.c_str(),
                        static_cast<unsigned long long>(request.fileOffset),
                        static_cast<unsigned long long>(request.loadSize));

        return internal->handle;
    }

    void DirectStorageLoader::Flush()
    {
        std::lock_guard lock(m_mutex);

        while (!m_pendingQueue.empty())
        {
            auto req = std::move(m_pendingQueue.front());
            m_pendingQueue.pop_front();
            if (req->cancelled.load(std::memory_order_acquire))
            {
                continue;
            }
            req->status.store(LoadStatus::InProgress, std::memory_order_release);
            m_activeRequests.push_back(req);

            // DirectStorage path would submit to IDStorageQueue here.
            // Fallback: hand the request to the bounded I/O worker pool.
            FallbackAsyncLoad(req);
        }
    }

    void DirectStorageLoader::ProcessCompletions()
    {
        struct ReadyCallback
        {
            LoadCompletionCallback callback;
            LoadRequestHandle handle;
            LoadStatus status = LoadStatus::Failed;
            std::shared_ptr<InternalRequest> request;
        };
        std::vector<ReadyCallback> callbacksToInvoke{};
        // A callback may throw, retire a different request or recursively poll completions.
        // Drop only this batch's tracking entries, including on exceptional exit.
        auto cleanup = Spark::MakeScopeExit(
            [this, &callbacksToInvoke]()
            {
                if (!callbacksToInvoke.empty())
                {
                    std::lock_guard lock(m_mutex);
                    for (const auto& ready : callbacksToInvoke)
                    {
                        m_callbackRequests.erase(ready.handle.id);
                    }
                }
            });

        {
            std::lock_guard lock(m_mutex);

            for (auto it = m_activeRequests.begin(); it != m_activeRequests.end();)
            {
                auto& req = *it;
                LoadStatus completionStatus = req->status.load(std::memory_order_acquire);
                if (completionStatus == LoadStatus::Completed || completionStatus == LoadStatus::Failed)
                {
                    if (m_stats.pendingRequests > 0)
                    {
                        m_stats.pendingRequests--;
                    }

                    const bool wasCancelled = req->cancelled.load(std::memory_order_acquire);
                    if (wasCancelled)
                    {
                        completionStatus = LoadStatus::Failed;
                        req->status.store(completionStatus, std::memory_order_release);
                        req->cpuData.clear();
                    }
                    if (completionStatus == LoadStatus::Failed)
                    {
                        m_stats.failedRequests++;
                    }

                    LoadCompletionCallback cb = std::move(req->request.callback);
                    req->request.callback = nullptr;

                    if (completionStatus == LoadStatus::Completed &&
                        req->request.destination == LoadDestination::CPUMemory)
                    {
                        m_completedRequests[req->handle.id] = req;
                    }

                    if (cb && !wasCancelled)
                    {
                        callbacksToInvoke.push_back({std::move(cb), req->handle, completionStatus, req});
                        m_callbackRequests[req->handle.id] = req;
                    }
                    it = m_activeRequests.erase(it);
                }
                else
                {
                    ++it;
                }
            }
        }

        // Invoke user callbacks outside m_mutex so callbacks may safely call
        // GetLoadedData(), ReleaseLoadedData(), Submit(), or Cancel().
        for (auto& ready : callbacksToInvoke)
        {
            if (!ready.request->cancelled.load(std::memory_order_acquire))
            {
                ready.callback(ready.handle, ready.status);
            }
        }
    }

    bool DirectStorageLoader::Cancel(LoadRequestHandle handle)
    {
        if (!handle.IsValid())
        {
            return false;
        }

        std::lock_guard lock(m_mutex);

        for (auto it = m_pendingQueue.begin(); it != m_pendingQueue.end(); ++it)
        {
            if ((*it)->handle.id == handle.id)
            {
                (*it)->cancelled.store(true, std::memory_order_release);
                (*it)->status.store(LoadStatus::Failed, std::memory_order_release);
                if (m_stats.pendingRequests > 0)
                {
                    m_stats.pendingRequests--;
                }
                m_stats.failedRequests++;
                m_pendingQueue.erase(it);
                return true;
            }
        }

        for (auto& req : m_activeRequests)
        {
            if (req->handle.id == handle.id)
            {
                const LoadStatus status = req->status.load(std::memory_order_acquire);
                if (status == LoadStatus::Pending)
                {
                    req->cancelled.store(true, std::memory_order_release);
                    req->status.store(LoadStatus::Failed, std::memory_order_release);
                    return true;
                }
                if (status == LoadStatus::InProgress)
                {
                    req->cancelled.store(true, std::memory_order_release);
                    return true;
                }
                return false;
            }
        }

        return false;
    }

    void DirectStorageLoader::Retire(LoadRequestHandle handle)
    {
        if (!handle.IsValid())
        {
            return;
        }

        std::lock_guard lock(m_mutex);
        const auto retire = [this, handle](auto& requests)
        {
            for (auto it = requests.begin(); it != requests.end(); ++it)
            {
                if ((*it)->handle.id == handle.id)
                {
                    (*it)->cancelled.store(true, std::memory_order_release);
                    (*it)->request.callback = nullptr;
                    requests.erase(it);
                    if (m_stats.pendingRequests > 0)
                    {
                        --m_stats.pendingRequests;
                    }
                    return;
                }
            }
        };
        retire(m_pendingQueue);
        retire(m_activeRequests);
        m_completedRequests.erase(handle.id);
        if (auto it = m_callbackRequests.find(handle.id); it != m_callbackRequests.end())
        {
            it->second->cancelled.store(true, std::memory_order_release);
            m_callbackRequests.erase(it);
        }

        // Match Flush's lock order. Never touch cpuData while a worker may write it.
        std::lock_guard threadLock(m_threadsMutex);
        std::erase_if(m_ioQueue, [handle](const auto& request) { return request->handle.id == handle.id; });
    }

    LoadStatus DirectStorageLoader::GetStatus(LoadRequestHandle handle) const
    {
        if (!handle.IsValid())
        {
            return LoadStatus::Failed;
        }

        std::lock_guard lock(m_mutex);

        for (const auto& req : m_pendingQueue)
        {
            if (req->handle.id == handle.id)
            {
                return req->status.load(std::memory_order_acquire);
            }
        }

        for (const auto& req : m_activeRequests)
        {
            if (req->handle.id == handle.id)
            {
                if (req->cancelled.load(std::memory_order_acquire))
                {
                    return LoadStatus::Failed;
                }
                return req->status.load(std::memory_order_acquire);
            }
        }

        if (m_completedRequests.contains(handle.id))
        {
            return LoadStatus::Completed;
        }

        return LoadStatus::Failed;
    }

    const void* DirectStorageLoader::GetLoadedData(LoadRequestHandle handle, uint64_t* outSize) const
    {
        std::lock_guard lock(m_mutex);

        auto completedIt = m_completedRequests.find(handle.id);
        if (completedIt != m_completedRequests.end())
        {
            if (outSize)
            {
                *outSize = completedIt->second->cpuData.size();
            }
            return completedIt->second->cpuData.data();
        }

        for (const auto& req : m_activeRequests)
        {
            if (req->handle.id == handle.id && !req->cancelled.load(std::memory_order_acquire) &&
                req->status.load(std::memory_order_acquire) == LoadStatus::Completed)
            {
                if (outSize)
                {
                    *outSize = req->cpuData.size();
                }
                return req->cpuData.data();
            }
        }
        if (outSize)
        {
            *outSize = 0;
        }
        return nullptr;
    }

    void DirectStorageLoader::ReleaseLoadedData(LoadRequestHandle handle)
    {
        std::lock_guard lock(m_mutex);

        auto completedIt = m_completedRequests.find(handle.id);
        if (completedIt != m_completedRequests.end())
        {
            completedIt->second->cpuData.clear();
            completedIt->second->cpuData.shrink_to_fit();
            m_completedRequests.erase(completedIt);
            return;
        }

        for (auto it = m_activeRequests.begin(); it != m_activeRequests.end(); ++it)
        {
            if ((*it)->handle.id == handle.id)
            {
                if ((*it)->status.load(std::memory_order_acquire) == LoadStatus::InProgress)
                {
                    return;
                }
                (*it)->cpuData.clear();
                (*it)->cpuData.shrink_to_fit();
                return;
            }
        }
    }

    void DirectStorageLoader::FallbackAsyncLoad(std::shared_ptr<InternalRequest> req)
    {
        // A fixed pool bounds the thread count no matter how many requests one Flush
        // carries, and the same workers serve every later area load. The previous
        // thread-per-request design kept each finished, unjoined thread (its handle and
        // stack reservation) until process exit, so every area transition leaked N threads.
        std::lock_guard threadLock(m_threadsMutex);
        if (m_stopIoWorkers)
        {
            // The pool is being torn down; fail the request instead of queueing it for a
            // worker that is about to exit.
            req->status.store(LoadStatus::Failed, std::memory_order_release);
            return;
        }
        m_ioQueue.push_back(std::move(req));
        const size_t hardwareThreads = std::max<size_t>(1, std::thread::hardware_concurrency());
        const size_t workerCap = std::min(kMaxIoWorkers, hardwareThreads);
        if (m_ioWorkers.size() < workerCap && m_ioWorkers.size() < m_ioQueue.size())
        {
            m_ioWorkers.emplace_back([this]() { IoWorkerLoop(); });
        }
        m_ioCv.notify_one();
    }

    void DirectStorageLoader::IoWorkerLoop()
    {
        for (;;)
        {
            std::shared_ptr<InternalRequest> req;
            {
                std::unique_lock threadLock(m_threadsMutex);
                m_ioCv.wait(threadLock, [this]() { return m_stopIoWorkers || !m_ioQueue.empty(); });
                if (m_stopIoWorkers)
                {
                    return;
                }
                req = std::move(m_ioQueue.front());
                m_ioQueue.pop_front();
            }

            if (req->cancelled.load())
            {
                req->status.store(LoadStatus::Failed, std::memory_order_release);
                continue;
            }
            ExecuteLoad(*req);
        }
    }

    void DirectStorageLoader::StopIoWorkers()
    {
        std::vector<std::thread> workers;
        {
            std::lock_guard threadLock(m_threadsMutex);
            m_stopIoWorkers = true;
            // Requests still queued were dropped from m_activeRequests by Shutdown (or the
            // loader is being destroyed); nobody polls them, so they are simply released.
            m_ioQueue.clear();
            workers.swap(m_ioWorkers);
        }
        m_ioCv.notify_all();
        for (auto& worker : workers)
        {
            if (worker.joinable())
            {
                worker.join();
            }
        }
        std::lock_guard threadLock(m_threadsMutex);
        m_stopIoWorkers = false; // a later Initialize/Flush may start a fresh pool
    }

    size_t DirectStorageLoader::GetIoWorkerCount() const
    {
        std::lock_guard threadLock(m_threadsMutex);
        return m_ioWorkers.size();
    }

    void DirectStorageLoader::ExecuteLoad(InternalRequest& req)
    {
        auto startTime = std::chrono::high_resolution_clock::now();

        if (req.request.destination != LoadDestination::CPUMemory)
        {
            SPARK_LOG_WARN(
                Spark::LogCategory::Scene,
                "DirectStorageLoader: GPU destination %u unsupported without hardware DirectStorage queue ('%s')",
                static_cast<unsigned>(req.request.destination), req.request.filePath.c_str());
            req.status.store(LoadStatus::Failed, std::memory_order_release);
            return;
        }

        if (req.request.filePath.empty())
        {
            req.status.store(LoadStatus::Failed, std::memory_order_release);
            return;
        }

        const std::filesystem::path fsPath = Spark::FileUtils::PathFromUtf8(req.request.filePath);
        std::ifstream file(fsPath, std::ios::binary | std::ios::ate);
        if (!file.is_open())
        {
            // A missing asset is an *expected* failure mode for an
            // async streaming loader — callers (e.g. AreaAssetLoader)
            // aggregate the per-area success/failure counts and log a
            // single WARN. Logging an ERROR here with a stack trace
            // spams the console whenever a manifest lists optional or
            // not-yet-shipped files (see OpenWorld showcase).
            SPARK_LOG_DEBUG(Spark::LogCategory::Scene, "Failed to open file for async load: %s",
                            req.request.filePath.c_str());
            req.status.store(LoadStatus::Failed, std::memory_order_release);
            return;
        }

        const std::streamsize rawSize = file.tellg();
        if (rawSize < 0)
        {
            SPARK_LOG_DEBUG(Spark::LogCategory::Scene, "tellg() failed for async load: %s",
                            req.request.filePath.c_str());
            req.status.store(LoadStatus::Failed, std::memory_order_release);
            return;
        }
        uint64_t fileSize = static_cast<uint64_t>(rawSize);
        uint64_t readOffset = req.request.fileOffset;
        uint64_t readSize = req.request.loadSize;

        // Validate offset is within file bounds
        if (readOffset >= fileSize)
        {
            SPARK_LOG_WARN(Spark::LogCategory::Scene, "DirectStorageLoader: offset %llu past end of '%s' (size=%llu)",
                           static_cast<unsigned long long>(readOffset), req.request.filePath.c_str(),
                           static_cast<unsigned long long>(fileSize));
            req.status.store(LoadStatus::Failed, std::memory_order_release);
            return;
        }

        if (readSize == 0)
        {
            readSize = fileSize - readOffset;
        }

        // Check for arithmetic overflow before bounds check
        if (readSize > fileSize || readOffset > fileSize - readSize)
        {
            SPARK_LOG_WARN(Spark::LogCategory::Scene,
                           "DirectStorageLoader: read range out of bounds for '%s' "
                           "(offset=%llu, size=%llu, fileSize=%llu)",
                           req.request.filePath.c_str(), static_cast<unsigned long long>(readOffset),
                           static_cast<unsigned long long>(readSize), static_cast<unsigned long long>(fileSize));
            req.status.store(LoadStatus::Failed, std::memory_order_release);
            return;
        }

        constexpr uint64_t kMaxReadBytes = 512ull * 1024ull * 1024ull; // 512 MiB per-request safety cap
        if (readSize > kMaxReadBytes)
        {
            SPARK_LOG_WARN(Spark::LogCategory::Scene,
                           "DirectStorageLoader: read size %llu exceeds 512 MiB cap for '%s'",
                           static_cast<unsigned long long>(readSize), req.request.filePath.c_str());
            req.status.store(LoadStatus::Failed, std::memory_order_release);
            return;
        }

        file.seekg(static_cast<std::streamoff>(readOffset));
        if (file.fail())
        {
            SPARK_LOG_WARN(Spark::LogCategory::Scene, "DirectStorageLoader: seekg(%llu) failed on '%s'",
                           static_cast<unsigned long long>(readOffset), req.request.filePath.c_str());
            req.status.store(LoadStatus::Failed, std::memory_order_release);
            return;
        }

        try
        {
            req.cpuData.resize(static_cast<size_t>(readSize));
        }
        catch (const std::bad_alloc&)
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Scene,
                            "DirectStorageLoader: out of memory allocating %llu bytes for '%s'",
                            static_cast<unsigned long long>(readSize), req.request.filePath.c_str());
            req.status.store(LoadStatus::Failed, std::memory_order_release);
            return;
        }

        file.read(reinterpret_cast<char*>(req.cpuData.data()), static_cast<std::streamsize>(readSize));
        const std::streamsize bytesRead = file.gcount();

        if (file.bad() || bytesRead < 0 || static_cast<uint64_t>(bytesRead) != readSize)
        {
            SPARK_LOG_WARN(Spark::LogCategory::Scene,
                           "DirectStorageLoader: short read or I/O error on '%s' (got=%lld, expected=%llu)",
                           req.request.filePath.c_str(), static_cast<long long>(bytesRead),
                           static_cast<unsigned long long>(readSize));
            req.cpuData.clear();
            req.status.store(LoadStatus::Failed, std::memory_order_release);
            return;
        }

        auto endTime = std::chrono::high_resolution_clock::now();
        float durationMs = std::chrono::duration<float, std::milli>(endTime - startTime).count();

        {
            std::lock_guard lock(m_mutex);
            m_stats.totalBytesLoaded += readSize;
            if (durationMs > 0.0f)
            {
                float mbps = (static_cast<float>(readSize) / (1024.0f * 1024.0f)) / (durationMs / 1000.0f);
                // Exponential moving average
                m_stats.averageBandwidthMBps = m_stats.averageBandwidthMBps * 0.9f + mbps * 0.1f;
            }
        }

        req.status.store(LoadStatus::Completed, std::memory_order_release);
    }

    std::string DirectStorageLoader::Console_GetStatus() const
    {
        std::lock_guard lock(m_mutex);

        return std::format("DirectStorageLoader Status:\n"
                           "  Initialized: {}\n"
                           "  Hardware DirectStorage: {}\n"
                           "  GPU Decompression: {}\n"
                           "  Total requests: {}\n"
                           "  Pending: {}\n"
                           "  Failed: {}\n"
                           "  Bytes loaded: {:.1f} MB\n"
                           "  Avg bandwidth: {:.1f} MB/s",
                           m_initialized, m_stats.usingDirectStorage, m_stats.usingGPUDecompression,
                           m_stats.totalRequests, m_stats.pendingRequests, m_stats.failedRequests,
                           static_cast<float>(m_stats.totalBytesLoaded) / (1024.0f * 1024.0f),
                           m_stats.averageBandwidthMBps);
    }

} // namespace Spark::Streaming
