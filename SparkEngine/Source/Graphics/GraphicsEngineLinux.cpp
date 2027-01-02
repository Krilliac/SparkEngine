/**
 * @file GraphicsEngineLinux.cpp
 * @brief Linux RHI-bridge lifecycle (Initialize/Shutdown/Resize) for SparkEngine
 *
 * Routes rendering through the RHI bridge (GraphicsEngineRHI.h).
 * Per-frame path lives in GraphicsEngineLinuxFrame.cpp, accessors in
 * GraphicsEngineLinuxAccessors.cpp, render-target helpers in
 * GraphicsEngineLinuxRenderTargets.cpp. Windows counterpart lives in
 * GraphicsEngineWindows.cpp.
 */
#include "Core/GraphicsPresets.h"
#include "../Core/Platform.h"
#ifndef SPARK_PLATFORM_WINDOWS

// ============================================================================
// Linux implementation — routes rendering through the RHI bridge
// ============================================================================
#include "GraphicsEngine.h"
#include "GraphicsEngineRHI.h"
#include "TextureSystem.h"
#include "MaterialSystem.h"
#include "LightingSystem.h"
#include "AssetPipeline.h"
#include "UpscalingSystem.h"
#include "VRAMBudgetMonitor.h"
#include "LightManager.h"
#include "PostProcessingPipeline.h"
using Spark::Graphics::PostProcessingPipeline;
#ifdef SPARK_HYBRID_RT
#include "HybridRT/HybridRTManager.h"
#endif
#include "RenderTarget.h"
#include "TemporalEffects.h"
#include "ScreenSpaceEffects.h"
#include "ShadowAtlas.h"
#include "TerrainRenderer.h"
#include "Shader.h"
#include "../Physics/PhysicsSystem.h"
#include "RHI/RHI.h"
#include "../Utils/DebugHookManager.h"
#include "../Utils/Validate.h"
#include <sstream>
#include <cmath>

using namespace Spark::Graphics::Detail;

// The platform RT helpers (CreatePlatformRenderTargets /
// ReleasePlatformRenderTargets) are declared in GraphicsEngineRHI.h and
// defined in GraphicsEngineLinuxRenderTargets.cpp.

// ============================================================================
// Construction / Destruction
// ============================================================================

GraphicsEngine::GraphicsEngine()
    : m_currentPipeline(RenderPath::Forward), m_settings(), m_statistics(), m_width(0), m_height(0),
      m_fullscreen(false), m_hwnd(nullptr), m_hdrEnabled(false), m_msaaLevel(MSAALevel::None), m_windowWidth(0),
      m_windowHeight(0), m_frameInProgress(false), m_textureMemoryUsage(0), m_bufferMemoryUsage(0)
{
}

GraphicsEngine::~GraphicsEngine()
{
    Shutdown();
}

// ============================================================================
// Initialization
// ============================================================================

HRESULT GraphicsEngine::Initialize(Spark::NativeWindowHandle hWnd)
{
    m_hwnd = hWnd;
    if (hWnd && !EngineSettings::GetInstance().GetFilePath().empty())
        Spark::GraphicsPresets::SeedStartupResources(EngineSettings::GetInstance(), m_settings);

    m_width = 1280;
    m_height = 720;
    m_windowWidth = m_width;
    m_windowHeight = m_height;

    auto& rhi = GetRHI();

    // Headless mode: when no window is provided, force NullRHI instead of
    // picking up an available GPU backend. Vulkan Lavapipe / OpenGL / etc.
    // can initialize successfully but then hang or misbehave without a
    // surface to present to, so headless tests and tools must stay on
    // NullRHI. For a real window RHIBridge::Initialize still tries every
    // GPU backend, but it now returns false rather than degrading to
    // NullRHI — a windowed session that cannot render must not report
    // success (see RHIBridge::Initialize allowHeadlessFallback).
    Spark::RHI::GraphicsBackend backend =
        (hWnd == nullptr) ? Spark::RHI::GraphicsBackend::None : Spark::RHI::RHIBridge::GetRecommendedBackend();

    bool ok = rhi.bridge.Initialize(static_cast<void*>(hWnd), m_width, m_height, backend,
#ifndef NDEBUG
                                    true
#else
                                    false
#endif
    );

    if (!ok)
    {
        SPARK_LOG_ERROR(Spark::LogCategory::Graphics, "RHI bridge initialization failed");
        return E_FAIL;
    }

    // Vulkan surfaces can constrain the requested size. The bridge has already
    // sized its depth buffer to the actual chain, so match all platform targets.
    if (const auto* chain = rhi.bridge.GetSwapChain())
    {
        m_width = chain->GetWidth();
        m_height = chain->GetHeight();
        m_windowWidth = m_width;
        m_windowHeight = m_height;
    }
    rhi.initialized = true;
    rhi.width = m_width;
    rhi.height = m_height;

    // Create GBuffer + HDR + depth targets through the RHI bridge and register
    // them under the shared slot enum so cross-platform code (HybridRT dispatch,
    // golden-image capture, debug viewers) can pull them by name. Matches the
    // Windows GBuffer layout one-for-one; on NullRHI the device returns valid
    // stub textures and registration is harmless. Failures are tolerated — any
    // slot that doesn't resolve stays nullptr and downstream `IsReady()`
    // guards skip the dispatch cleanly (see HybridRTBindings in
    // GraphicsEngine.h).
    CreatePlatformRenderTargets(m_width, m_height);

    // Retain the white fallback so an empty material can restore slot 0.
    if (FAILED(CreateDefaultTexture()))
        SPARK_LOG_WARN(Spark::LogCategory::Graphics, "GraphicsEngine (Linux): default material texture unavailable");

    // Pipeline, constant buffers and sampler of the forward draw-list pass (ProcessDrawList).
    // Without them the pass rejects its draws instead of recording them unbound.
    if (FAILED(InitializeBasicShaders()))
    {
        SPARK_LOG_WARN(Spark::LogCategory::Graphics,
                       "GraphicsEngine (Linux): basic forward pipeline unavailable; mesh draws will be rejected");
    }

    // Create subsystems
    m_textureSystem = std::make_unique<TextureSystem>();
    m_materialSystem = std::make_unique<MaterialSystem>();
    m_lightingSystem = std::make_unique<LightingSystem>();
    m_assetPipeline = std::make_unique<AssetPipeline>();
    m_upscalingSystem = std::make_unique<UpscalingSystem>();
    m_vramBudgetMonitor = std::make_unique<VRAMBudgetMonitor>();
    m_lightManager = std::make_unique<LightManager>();
    m_renderPipeline = std::make_unique<Spark::Graphics::RenderPipeline>();
    m_renderPipeline->SetGraphicsEngine(this);
    m_postProcessing = std::make_unique<PostProcessingPipeline>();

    // Initialize subsystems in headless mode. All four accept null
    // device/context on Linux; the Linux-specific implementations operate on
    // CPU-side state only and don't touch the D3D11 stubs.
    if (m_textureSystem)
    {
        HRESULT hr = m_textureSystem->Initialize(nullptr, nullptr);
        if (FAILED(hr))
        {
            SPARK_LOG_WARN(Spark::LogCategory::Graphics,
                           "GraphicsEngine (Linux): TextureSystem::Initialize failed (hr=0x%08X)",
                           static_cast<unsigned>(hr));
        }
    }
    if (m_materialSystem)
    {
        HRESULT hr = m_materialSystem->Initialize(nullptr, nullptr);
        if (FAILED(hr))
        {
            SPARK_LOG_WARN(Spark::LogCategory::Graphics,
                           "GraphicsEngine (Linux): MaterialSystem::Initialize failed (hr=0x%08X)",
                           static_cast<unsigned>(hr));
        }
    }
    if (m_lightingSystem)
    {
        HRESULT hr = m_lightingSystem->Initialize(nullptr, nullptr);
        if (FAILED(hr))
        {
            SPARK_LOG_WARN(Spark::LogCategory::Graphics,
                           "GraphicsEngine (Linux): LightingSystem::Initialize failed (hr=0x%08X)",
                           static_cast<unsigned>(hr));
        }
    }
    if (m_assetPipeline)
    {
        HRESULT hr = m_assetPipeline->Initialize(nullptr, nullptr);
        if (FAILED(hr))
        {
            SPARK_LOG_WARN(Spark::LogCategory::Graphics,
                           "GraphicsEngine (Linux): AssetPipeline::Initialize failed (hr=0x%08X)",
                           static_cast<unsigned>(hr));
        }
    }

    // PostProcessingPipeline has no device requirement for its CPU-side
    // state (temporal filter, volume manager, RT handle system). The
    // GPU-backed effects are behind #ifdef SPARK_PLATFORM_WINDOWS guards
    // that check m_device, so a null device is safe in headless mode.
    if (m_postProcessing)
    {
        if (!m_postProcessing->Initialize(m_width, m_height))
        {
            SPARK_LOG_WARN(Spark::LogCategory::Graphics,
                           "GraphicsEngine (Linux): PostProcessingPipeline::Initialize returned false");
        }
    }

    // LightManager has no device dependency — pure CPU tile binning + shadow
    // atlas slot tracking. Safe to initialize in headless mode.
    if (m_lightManager)
    {
        if (!m_lightManager->Initialize(m_width, m_height, 16))
        {
            SPARK_LOG_WARN(Spark::LogCategory::Graphics,
                           "GraphicsEngine (Linux): LightManager::Initialize returned false");
        }
    }

    // UpscalingSystem's Linux CreateGPUResources is a no-op (returns true),
    // so Initialize with null device/context succeeds and the system tracks
    // render/display resolution on the CPU side.
    if (m_upscalingSystem)
    {
        if (!m_upscalingSystem->Initialize(nullptr, nullptr, m_width, m_height))
        {
            SPARK_LOG_WARN(Spark::LogCategory::Graphics,
                           "GraphicsEngine (Linux): UpscalingSystem::Initialize returned false");
        }
    }

    // TemporalEffects tracks CPU-side jitter, history, and motion vectors
    // even without a D3D11 device. Windows only calls SetDevice() to opt in
    // to the GPU path. On Linux we init the CPU state only.
    m_temporalEffects = std::make_unique<TemporalEffects>();
    if (!m_temporalEffects->Initialize(m_width, m_height))
    {
        SPARK_LOG_WARN(Spark::LogCategory::Graphics,
                       "GraphicsEngine (Linux): TemporalEffects::Initialize returned false");
    }

    // ShadowAtlas is pure CPU bookkeeping — allocation tracker + tile LRU.
    m_shadowAtlas = std::make_unique<Spark::Graphics::ShadowAtlas>();
    if (!m_shadowAtlas->Initialize(m_settings.shadowMapSize * 2))
    {
        SPARK_LOG_WARN(Spark::LogCategory::Graphics, "GraphicsEngine (Linux): ShadowAtlas::Initialize returned false");
    }

    // ScreenSpaceEffects generates CPU-side SSAO kernel and noise texture
    // data; GPU resource creation is a stub until SetDevice is called.
    m_screenSpaceEffects = std::make_unique<Spark::Graphics::ScreenSpaceEffects>();
    if (!m_screenSpaceEffects->Initialize(m_width, m_height))
    {
        SPARK_LOG_WARN(Spark::LogCategory::Graphics,
                       "GraphicsEngine (Linux): ScreenSpaceEffects::Initialize returned false");
    }

    // TerrainRenderer has a Linux-specific no-device Initialize. The CPU
    // tile LRU + heightfield sampling state runs without a GPU.
    m_terrainRenderer = std::make_unique<Spark::Graphics::TerrainRenderer>();
    if (!m_terrainRenderer->Initialize())
    {
        SPARK_LOG_WARN(Spark::LogCategory::Graphics,
                       "GraphicsEngine (Linux): TerrainRenderer::Initialize returned false");
    }

    // Phase Q: mirror the Windows denoiser activation so Linux /
    // headless builds have the same live IDenoiser instance and
    // tests exercising GraphicsEngine directly see consistent state.
    m_denoiser = std::make_unique<Spark::Graphics::SoftwareDenoiser>();
    Spark::Graphics::DenoiserSettings denoiserSettings;
    denoiserSettings.backend = Spark::Graphics::DenoiserBackend::Software;
    denoiserSettings.quality = Spark::Graphics::DenoiserQuality::Balanced;
    if (!m_denoiser->Initialize(denoiserSettings))
    {
        SPARK_LOG_WARN(Spark::LogCategory::Graphics, "Denoiser::Initialize failed — continuing with stub");
    }

    // Phase S: mirror the procedural noise graph activation on
    // Linux / headless so tests exercising GraphicsEngine see the
    // same default output node.
    m_proceduralNoise = std::make_unique<Spark::Graphics::NoiseGraph>();
    {
        auto defaultNode = std::make_unique<Spark::Graphics::SimplexNode>();
        auto* nodePtr = m_proceduralNoise->AddNode(std::move(defaultNode));
        m_proceduralNoise->SetOutputNode(nodePtr);
    }

    // Phase T: mirror the VCT system activation on the Linux
    // path. Same small default grid so headless builds keep a
    // trivial memory footprint.
    m_vctSystem = std::make_unique<Spark::Graphics::VCTSystem>();
    {
        Spark::Graphics::VCTSettings vctSettings;
        vctSettings.enabled = false;
        vctSettings.voxelResolution = 32;
        vctSettings.worldExtent = 50.0f;
        if (!m_vctSystem->Initialize(vctSettings))
        {
            SPARK_LOG_WARN(Spark::LogCategory::Graphics, "VCTSystem::Initialize failed — continuing without VCT");
        }
    }

    SPARK_LOG_INFO(Spark::LogCategory::Graphics, "Initialized on Linux via RHI (%s)",
                   rhi.bridge.GetBackendName().c_str());

    return S_OK;
}

// ============================================================================
// Shutdown
// ============================================================================

void GraphicsEngine::Shutdown()
{
    SPARK_DEBUG_HOOK_SYSTEM(SystemPreShutdown, "Graphics.RHI", 0.0);
    SPARK_LOG_INFO(Spark::LogCategory::Graphics, "GraphicsEngine::Shutdown (RHI path) — beginning teardown");
    auto& rhi = GetRHI();
    if (!rhi.initialized)
        return;

    // Explicit Shutdown() on all subsystems that were initialized in
    // Initialize(), in reverse order. Mirrors the Windows path — destructors
    // alone are insufficient because some subsystems hold references or
    // emit diagnostic logs only from Shutdown.
    if (m_terrainRenderer)
        m_terrainRenderer->Shutdown();
    if (m_screenSpaceEffects)
        m_screenSpaceEffects->Shutdown();
    if (m_shadowAtlas)
        m_shadowAtlas->Shutdown();
    if (m_temporalEffects)
        m_temporalEffects->Shutdown();
    if (m_upscalingSystem)
        m_upscalingSystem->Shutdown();
    if (m_lightManager)
        m_lightManager->Shutdown();
    if (m_postProcessing)
        m_postProcessing->Shutdown();
    if (m_assetPipeline)
        m_assetPipeline->Shutdown();
    if (m_lightingSystem)
        m_lightingSystem->Shutdown();
    if (m_materialSystem)
        m_materialSystem->Shutdown();
    if (m_textureSystem)
        m_textureSystem->Shutdown();

    m_textureSystem.reset();
    m_materialSystem.reset();
    m_lightingSystem.reset();
    m_assetPipeline.reset();
    m_upscalingSystem.reset();
    m_vramBudgetMonitor.reset();
    m_physicsSystem = nullptr;
    m_lightManager.reset();
    m_postProcessing.reset();
    m_temporalEffects.reset();

    // Phase Q: tear down the denoiser on the Linux path too.
    if (m_denoiser)
    {
        m_denoiser->Shutdown();
        m_denoiser.reset();
    }

    // Phase S: drop the procedural noise graph (Linux stub path).
    m_proceduralNoise.reset();

    // Phase T: tear down the VCT system (Linux stub path).
    if (m_vctSystem)
    {
        m_vctSystem->Shutdown();
        m_vctSystem.reset();
    }

    // The GPU may still read the forward and tone-mapping passes' pipelines, buffers and the
    // HDR scene target from the last frame, so it drains before any of them is released.
    if (Spark::RHI::IRHIDevice* device = rhi.bridge.GetDevice())
    {
        device->WaitForIdle();
    }
    // Deregister + release GBuffer/HDR/depth textures before bridge shutdown —
    // the bridge's registry stores non-owning pointers and must not be left
    // dangling. Calling RegisterRenderTarget(slot, nullptr) clears the slot.
    ReleasePlatformRenderTargets();
    rhi.sceneTarget = nullptr;
    rhi.basicForward = BasicForwardPass{};
    rhi.tonemap = TonemapPass{};
    rhi.defaultTexture.reset();

    rhi.bridge.Shutdown();
    rhi.initialized = false;

    SPARK_LOG_INFO(Spark::LogCategory::Graphics, "Shutdown complete");
    SPARK_DEBUG_HOOK_SYSTEM(SystemPostShutdown, "Graphics.RHI", 0.0);
}

// ============================================================================
// Resize
// ============================================================================

HRESULT GraphicsEngine::Resize(uint32_t width, uint32_t height)
{
    if (width == 0 || height == 0)
    {
        return E_INVALIDARG;
    }

    auto& rhi = GetRHI();
    if (!rhi.initialized)
    {
        return E_FAIL;
    }

    if (!rhi.bridge.Resize(width, height))
    {
        return E_FAIL;
    }
    if (const auto* chain = rhi.bridge.GetSwapChain())
    {
        width = chain->GetWidth();
        height = chain->GetHeight();
    }

    m_width = width;
    m_height = height;
    m_windowWidth = width;
    m_windowHeight = height;
    rhi.width = width;
    rhi.height = height;

    // GBuffer/HDR/depth textures are tied to the swapchain dimensions — drop
    // the old ones and create fresh at the new size. Registry pointers are
    // non-owning, so the release helper clears the slots before the
    // underlying textures are freed (contract: see RHIBridge.h comments).
    ReleasePlatformRenderTargets();
    CreatePlatformRenderTargets(m_width, m_height);

    // Propagate the new viewport to every subsystem that tracks resolution.
    // Without this, the subsystems keep their initial m_width/m_height and
    // any subsequent render would use stale data.
    rhi.sceneTarget = nullptr;
    if (m_postProcessing)
    {
        m_postProcessing->Resize(width, height);
    }
    if (m_temporalEffects)
    {
        m_temporalEffects->Resize(width, height);
    }
    if (m_screenSpaceEffects)
    {
        m_screenSpaceEffects->Resize(width, height);
    }
    if (m_lightManager)
    {
        m_lightManager->Resize(width, height);
    }

    return S_OK;
}

#endif // !SPARK_PLATFORM_WINDOWS
