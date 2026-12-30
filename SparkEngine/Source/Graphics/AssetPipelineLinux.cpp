/**
 * @file AssetPipelineLinux.cpp
 * @brief Linux implementation — split from AssetPipeline.cpp
 */
#include "Core/Platform.h"
#ifndef SPARK_PLATFORM_WINDOWS


#include "AssetPipeline.h"
#include "GraphicsEngineRHI.h"
#include "RHI/RHIResources.h"
#include "../Utils/LogMacros.h"
#include "../Utils/Validate.h"
#include <filesystem>
#include <cstring>

// ============================================================================
// ASSET PIPELINE LIFECYCLE (Linux)
// ============================================================================

AssetPipeline::AssetPipeline() : m_device(nullptr), m_context(nullptr)
{
    m_cache = std::make_unique<AssetCache>(512);
    memset(&m_metrics, 0, sizeof(m_metrics));
}

AssetPipeline::~AssetPipeline()
{
    Shutdown();
}

HRESULT AssetPipeline::Initialize(ID3D11Device* device, ID3D11DeviceContext* context)
{
    m_device = device;
    m_context = context;
    m_shouldStop = false;
    memset(&m_metrics, 0, sizeof(m_metrics));

    if (!m_cache)
    {
        m_cache = std::make_unique<AssetCache>(512);
    }

    return S_OK;
}

void AssetPipeline::Shutdown()
{
    // Publish the stop flag under the waiter's mutex: a worker that has already
    // evaluated its wait predicate but not yet blocked would otherwise miss this
    // notification and the join below would hang.
    {
        std::lock_guard<std::mutex> lock(m_queueMutex);
        m_shouldStop = true;
    }
    m_queueCondition.notify_all();

    for (auto& thread : m_loadingThreads)
    {
        if (thread.joinable())
        {
            thread.join();
        }
    }
    m_loadingThreads.clear();

    {
        std::lock_guard<std::mutex> lock(m_assetsMutex);
        for (auto& pair : m_assets)
        {
            if (pair.second)
                pair.second->Unload();
        }
        m_assets.clear();
    }

    if (m_cache)
        m_cache->Clear();

    m_fileTimestamps.clear();
    m_device = nullptr;
    m_context = nullptr;
}

void AssetPipeline::Update(float /*deltaTime*/)
{
    // Process any queued async load requests
    {
        std::lock_guard<std::mutex> lock(m_queueMutex);
        while (!m_loadQueue.empty())
        {
            AssetLoadRequest request = std::move(m_loadQueue.front());
            m_loadQueue.pop();

            auto asset = LoadAsset(request.assetPath, request.expectedType);
            if (asset && request.onLoaded)
            {
                request.onLoaded(asset);
            }
            else if (!asset && request.onError)
            {
                request.onError("Failed to load asset: " + request.assetPath);
            }
        }
    }

    UpdateMetrics();

    if (m_hotReloadingEnabled)
    {
        CheckForChangedAssets();
    }
}

// ============================================================================
// SYNCHRONOUS LOADING (Linux)
// ============================================================================

std::shared_ptr<Asset> AssetPipeline::LoadAsset(const std::string& path, AssetType type)
{
    // Check if already loaded
    {
        std::lock_guard<std::mutex> lock(m_assetsMutex);
        auto it = m_assets.find(path);
        if (it != m_assets.end())
            return it->second;
    }

    // Check cache
    if (m_cache)
    {
        auto cached = m_cache->GetAsset(path);
        if (cached)
        {
            std::lock_guard<std::mutex> lock(m_assetsMutex);
            m_assets[path] = cached;
            return cached;
        }
    }

    if (type == AssetType::Unknown)
    {
        type = DetectAssetType(path);
    }

    std::shared_ptr<Asset> asset;
    switch (type)
    {
    case AssetType::Mesh:
        asset = LoadMesh(path);
        break;
    case AssetType::Texture:
        asset = LoadTexture(path);
        break;
    case AssetType::Audio:
        asset = LoadAudio(path);
        break;
    default:
        break;
    }

    if (asset)
    {
        std::lock_guard<std::mutex> lock(m_assetsMutex);
        m_assets[path] = asset;
        if (m_cache)
            m_cache->AddAsset(asset);
        // Track file timestamp for hot reloading
        m_fileTimestamps[path] = GetFileTimestamp(path);
    }

    return asset;
}

std::shared_ptr<MeshAsset> AssetPipeline::LoadMesh(const std::string& path)
{
    auto mesh = std::make_shared<MeshAsset>(path);
    if (mesh->Load(m_device) != S_OK)
    {
        return nullptr;
    }
    // Linux/macOS render path consumes the RHI buffer handles, not the
    // D3D11 ComPtr members. Populate them here so `BindMesh` / `DrawBoundMesh`
    // (and `GraphicsEngine::ProcessDrawList`) can actually issue draws.
    BuildRHIBuffersForMesh(*mesh);
    return mesh;
}

std::shared_ptr<TextureAsset> AssetPipeline::LoadTexture(const std::string& path)
{
    auto texture = std::make_shared<TextureAsset>(path);
    texture->Load(m_device);
    return texture;
}

std::shared_ptr<AudioAsset> AssetPipeline::LoadAudio(const std::string& path)
{
    auto audio = std::make_shared<AudioAsset>(path);
    audio->Load(m_device);
    return audio;
}

// ============================================================================
// ASYNCHRONOUS LOADING (Linux)
// ============================================================================

void AssetPipeline::LoadAssetAsync(const AssetLoadRequest& request)
{
    if (m_backgroundStreaming && !m_loadingThreads.empty())
    {
        std::lock_guard<std::mutex> lock(m_queueMutex);
        m_loadQueue.push(request);
        m_queueCondition.notify_one();
    }
    else
    {
        // Fall back to synchronous loading
        auto asset = LoadAsset(request.assetPath, request.expectedType);
        if (asset && request.onLoaded)
        {
            request.onLoaded(asset);
        }
        else if (!asset && request.onError)
        {
            request.onError("Failed to load asset: " + request.assetPath);
        }
    }
}

void AssetPipeline::LoadMeshAsync(const std::string& path, std::function<void(std::shared_ptr<MeshAsset>)> callback)
{
    AssetLoadRequest request;
    request.assetPath = path;
    request.expectedType = AssetType::Mesh;
    request.priority = LoadingPriority::Normal;
    request.onLoaded = [callback](std::shared_ptr<void> asset)
    {
        if (callback)
        {
            callback(std::static_pointer_cast<MeshAsset>(asset));
        }
    };
    request.onError = [](const std::string&) {};
    LoadAssetAsync(request);
}

void AssetPipeline::LoadTextureAsync(const std::string& path,
                                     std::function<void(std::shared_ptr<TextureAsset>)> callback)
{
    AssetLoadRequest request;
    request.assetPath = path;
    request.expectedType = AssetType::Texture;
    request.priority = LoadingPriority::Normal;
    request.onLoaded = [callback](std::shared_ptr<void> asset)
    {
        if (callback)
        {
            callback(std::static_pointer_cast<TextureAsset>(asset));
        }
    };
    request.onError = [](const std::string&) {};
    LoadAssetAsync(request);
}

// ============================================================================
// ASSET MANAGEMENT (Linux)
// ============================================================================

void AssetPipeline::UnloadAsset(const std::string& path)
{
    std::lock_guard<std::mutex> lock(m_assetsMutex);
    auto it = m_assets.find(path);
    if (it != m_assets.end())
    {
        if (it->second)
            it->second->Unload();
        m_assets.erase(it);
    }
    if (m_cache)
        m_cache->RemoveAsset(path);
    m_fileTimestamps.erase(path);
}

void AssetPipeline::UnloadAllAssets()
{
    std::lock_guard<std::mutex> lock(m_assetsMutex);
    for (auto& pair : m_assets)
    {
        if (pair.second)
            pair.second->Unload();
    }
    m_assets.clear();
    if (m_cache)
        m_cache->Clear();
    m_fileTimestamps.clear();
}

std::shared_ptr<Asset> AssetPipeline::GetAsset(const std::string& path)
{
    std::lock_guard<std::mutex> lock(m_assetsMutex);
    auto it = m_assets.find(path);
    if (it != m_assets.end())
        return it->second;

    // Try cache as fallback
    if (m_cache)
    {
        auto cached = m_cache->GetAsset(path);
        if (cached)
        {
            m_assets[path] = cached;
            return cached;
        }
    }
    return nullptr;
}

bool AssetPipeline::IsAssetLoaded(const std::string& path) const
{
    std::lock_guard<std::mutex> lock(m_assetsMutex);
    auto it = m_assets.find(path);
    return it != m_assets.end() && it->second && it->second->IsLoaded();
}

// ============================================================================
// CACHE MANAGEMENT (Linux)
// ============================================================================

void AssetPipeline::SetCacheSize(size_t maxMemoryMB)
{
    if (m_cache)
        m_cache->SetMaxMemory(maxMemoryMB);
}

void AssetPipeline::EvictUnusedAssets()
{
    if (m_cache)
        m_cache->EvictLRU();
}

void AssetPipeline::PreloadAssets(const std::vector<std::string>& paths)
{
    for (const auto& path : paths)
    {
        LoadAsset(path);
    }
}

// Streaming-thread control, metrics collection, and the RHI mesh buffer
// upload step live in AssetPipelineLinuxStreaming.cpp.

#endif // !SPARK_PLATFORM_WINDOWS
