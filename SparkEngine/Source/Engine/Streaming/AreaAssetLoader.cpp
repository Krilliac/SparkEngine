/**
 * @file AreaAssetLoader.cpp
 * @brief Bridges area streaming with async I/O via DirectStorageLoader
 */

#include "AreaAssetLoader.h"
#include "../../Utils/LogMacros.h"
#include "../Modding/VirtualFileSystem.h"

#include <format>
#include <string>
#include <utility>
#include <vector>

namespace Spark::Streaming
{

    // ========================================================================
    // Lifecycle
    // ========================================================================

    void AreaAssetLoader::Initialize()
    {
        if (m_initialized)
        {
            return;
        }

        m_aliveToken = std::make_shared<bool>(true);
        // SetManifest is valid before I/O starts. Shutdown clears these declarations
        // even when initialization never ran. Only requests belong to this token.
        m_loadStates.clear();
        m_initialized = true;

        SPARK_LOG_INFO(Spark::LogCategory::Scene, "AreaAssetLoader initialized");
    }

    void AreaAssetLoader::Shutdown()
    {
        if (m_aliveToken)
        {
            *m_aliveToken = false;
        }

        if (!m_initialized && m_loadStates.empty())
        {
            m_manifests.clear();
            return;
        }

        // Cancel in-flight loads and release all retained CPU buffers
        auto& loader = DirectStorageLoader::GetInstance();
        for (auto& [areaId, state] : m_loadStates)
        {
            for (const auto& handle : state.handles)
            {
                loader.Retire(handle);
            }
        }

        m_loadStates.clear();
        m_manifests.clear();
        m_initialized = false;

        SPARK_LOG_INFO(Spark::LogCategory::Scene, "AreaAssetLoader shutdown");
    }

    void AreaAssetLoader::Update()
    {
        if (!m_initialized)
        {
            return;
        }

        // Poll DirectStorageLoader for completed requests
        DirectStorageLoader::GetInstance().ProcessCompletions();

        // Snapshot loading area IDs first: onComplete callbacks may call BeginAreaUnload()
        // or BeginAreaLoad(), mutating m_loadStates during iteration.
        std::vector<AreaID> loadingAreas;
        loadingAreas.reserve(m_loadStates.size());
        for (const auto& [areaId, state] : m_loadStates)
        {
            if (state.loading)
            {
                loadingAreas.push_back(areaId);
            }
        }

        for (AreaID areaId : loadingAreas)
        {
            CheckAreaCompletion(areaId);
        }
    }

    // ========================================================================
    // Manifest Management
    // ========================================================================

    void AreaAssetLoader::SetManifest(AreaID areaId, SceneManifest manifest)
    {
        m_manifests[areaId] = std::move(manifest);
    }

    void AreaAssetLoader::RemoveManifest(AreaID areaId)
    {
        BeginAreaUnload(areaId, {});
        m_manifests.erase(areaId);
    }

    bool AreaAssetLoader::HasManifest(AreaID areaId) const
    {
        return m_manifests.contains(areaId);
    }

    const SceneManifest* AreaAssetLoader::GetManifest(AreaID areaId) const
    {
        const auto it = m_manifests.find(areaId);
        return it == m_manifests.end() ? nullptr : &it->second;
    }

    // ========================================================================
    // Loading Operations
    // ========================================================================

    void AreaAssetLoader::BeginAreaLoad(AreaID areaId, AreaLoadCompleteCallback onComplete)
    {
        if (!m_initialized)
        {
            return;
        }

        // Retire the previous generation even if the new manifest has no assets.
        BeginAreaUnload(areaId, {});
        auto manifestIt = m_manifests.find(areaId);

        // No manifest or empty manifest — complete immediately
        if (manifestIt == m_manifests.end() || manifestIt->second.TotalAssetCount() == 0)
        {
            SPARK_LOG_DEBUG(Spark::LogCategory::Scene, "AreaAssetLoader: area %u has no assets, completing immediately",
                            areaId);
            if (onComplete)
            {
                onComplete(areaId);
            }
            return;
        }

        const auto& manifest = manifestIt->second;
        const auto allPaths = manifest.AllPaths();

        // Containment is decided here, at the point of consumption, not in the
        // manifest parser: SetManifest accepts any caller-built SceneManifest
        // (SeamlessAreaManager builds them in code, and a mod-supplied .sparkscene
        // reaches us through the parser), and every path below is handed to
        // DirectStorageLoader verbatim. Filtering here is the one gate all
        // provenances pass through.
        std::vector<std::string> safePaths;
        safePaths.reserve(allPaths.size());
        for (const auto& path : allPaths)
        {
            if (!IsVirtualPathSafe(path))
            {
                SPARK_LOG_WARN(Spark::LogCategory::Scene,
                               "AreaAssetLoader: area %u dropped out-of-root asset path '%s'", areaId, path.c_str());
                continue;
            }
            safePaths.push_back(path);
        }

        // Every declared path was rejected — there is nothing to stream, and the
        // caller must still be told the area is done rather than waiting forever
        // on a completion count that can never be reached.
        if (safePaths.empty())
        {
            SPARK_LOG_WARN(Spark::LogCategory::Scene,
                           "AreaAssetLoader: area %u has no loadable assets after path validation", areaId);
            if (onComplete)
            {
                onComplete(areaId);
            }
            return;
        }

        if (!m_aliveToken || !*m_aliveToken)
        {
            m_aliveToken = std::make_shared<bool>(true);
        }
        const std::shared_ptr<bool> alive = m_aliveToken;
        const uint64_t loadGeneration = ++m_nextLoadGeneration;

        AreaLoadState state;
        state.manifest = manifest;
        state.totalAssets = static_cast<uint32_t>(safePaths.size());
        state.completedAssets = 0;
        state.failedAssets = 0;
        state.generation = loadGeneration;
        state.onComplete = std::move(onComplete);
        state.loading = true;

        auto& loader = DirectStorageLoader::GetInstance();

        // Submit a load request for each validated asset
        for (const auto& path : safePaths)
        {
            LoadRequest req;
            req.filePath = path;
            req.destination = LoadDestination::CPUMemory;
            req.priority = LoadPriority::Normal;

            // Guard callback against loader destruction/shutdown and stale generations.
            req.callback = [this, alive, areaId, loadGeneration](LoadRequestHandle /*handle*/, LoadStatus status)
            {
                if (!alive || !*alive)
                {
                    return;
                }

                auto it = m_loadStates.find(areaId);
                if (it == m_loadStates.end() || it->second.generation != loadGeneration)
                {
                    return;
                }

                if (status == LoadStatus::Completed)
                {
                    it->second.completedAssets++;
                }
                else
                {
                    it->second.failedAssets++;
                }
            };

            auto handle = loader.Submit(req);
            state.handles.push_back(handle);
        }

        m_loadStates[areaId] = std::move(state);

        // Flush all submitted requests to start I/O
        loader.Flush();

        SPARK_LOG_INFO(Spark::LogCategory::Scene, "AreaAssetLoader: began loading area %u (%u assets)", areaId,
                       static_cast<uint32_t>(safePaths.size()));
    }

    void AreaAssetLoader::BeginAreaUnload(AreaID areaId, AreaLoadCompleteCallback onComplete)
    {
        auto it = m_loadStates.find(areaId);
        if (it != m_loadStates.end())
        {
            auto& loader = DirectStorageLoader::GetInstance();

            // Cancel pending loads and release completed data
            for (const auto& handle : it->second.handles)
            {
                loader.Retire(handle);
            }

            m_loadStates.erase(it);
            SPARK_LOG_INFO(Spark::LogCategory::Scene, "AreaAssetLoader: unloaded area %u", areaId);
        }

        // Unload is synchronous — callback fires immediately
        if (onComplete)
        {
            onComplete(areaId);
        }
    }

    // ========================================================================
    // Queries
    // ========================================================================

    bool AreaAssetLoader::IsAreaLoadComplete(AreaID areaId) const
    {
        auto it = m_loadStates.find(areaId);
        if (it == m_loadStates.end())
        {
            return false;
        }

        const auto& state = it->second;
        return !state.loading || (state.completedAssets + state.failedAssets >= state.totalAssets);
    }

    size_t AreaAssetLoader::GetLoadedAssetCount(AreaID areaId) const
    {
        auto it = m_loadStates.find(areaId);
        if (it == m_loadStates.end())
        {
            return 0;
        }
        return it->second.completedAssets;
    }

    size_t AreaAssetLoader::GetFailedAssetCount(AreaID areaId) const
    {
        auto it = m_loadStates.find(areaId);
        if (it == m_loadStates.end())
        {
            return 0;
        }
        return it->second.failedAssets;
    }

    bool AreaAssetLoader::DidAreaLoadFail(AreaID areaId) const
    {
        auto it = m_loadStates.find(areaId);
        if (it == m_loadStates.end())
        {
            return false;
        }
        const auto& state = it->second;
        return state.totalAssets > 0 && state.completedAssets == 0 && state.failedAssets >= state.totalAssets;
    }

    float AreaAssetLoader::GetAreaLoadProgress(AreaID areaId) const
    {
        auto it = m_loadStates.find(areaId);
        if (it == m_loadStates.end())
        {
            return 0.0f;
        }

        const auto& state = it->second;
        if (state.totalAssets == 0)
        {
            return 1.0f;
        }

        return static_cast<float>(state.completedAssets + state.failedAssets) / static_cast<float>(state.totalAssets);
    }

    std::string AreaAssetLoader::Console_GetStatus() const
    {
        std::string result = "AreaAssetLoader:\n";
        result += std::format("  Manifests registered: {}\n", m_manifests.size());
        result += std::format("  Areas with load state: {}\n", m_loadStates.size());

        for (const auto& [areaId, state] : m_loadStates)
        {
            result += std::format("  [{}] {}/{} assets ({}loading)\n", areaId, state.completedAssets, state.totalAssets,
                                  state.loading ? "" : "not ");
        }

        return result;
    }

    // ========================================================================
    // Internal
    // ========================================================================

    void AreaAssetLoader::CheckAreaCompletion(AreaID areaId)
    {
        auto it = m_loadStates.find(areaId);
        if (it == m_loadStates.end() || !it->second.loading)
        {
            return;
        }

        auto& state = it->second;
        uint32_t finished = state.completedAssets + state.failedAssets;

        if (finished >= state.totalAssets)
        {
            state.loading = false;

            if (state.failedAssets > 0)
            {
                SPARK_LOG_WARN(Spark::LogCategory::Scene, "AreaAssetLoader: area %u loaded with %u/%u failures", areaId,
                               state.failedAssets, state.totalAssets);
            }
            else
            {
                SPARK_LOG_INFO(Spark::LogCategory::Scene, "AreaAssetLoader: area %u fully loaded (%u assets)", areaId,
                               state.totalAssets);
            }

            auto callback = std::move(state.onComplete);
            state.onComplete = nullptr;
            if (callback)
            {
                callback(areaId);
            }
        }
    }

} // namespace Spark::Streaming
