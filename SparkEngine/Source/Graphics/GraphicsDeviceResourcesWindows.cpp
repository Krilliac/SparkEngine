/**
 * @file GraphicsDeviceResourcesWindows.cpp
 * @brief D3D11 device creation, render targets, render states, and pipeline setup
 *
 * D3D11 device/swap chain creation, render target and depth stencil creation,
 * render state objects, and pipeline setup. The basic shader system is split
 * across GraphicsDeviceResourcesWindowsShaders.cpp (initialization and shader
 * compilation), GraphicsDeviceResourcesWindowsBasicState.cpp (binding,
 * constants and the basic material cache), GraphicsDeviceResourcesWindowsTextures.cpp
 * (default/procedural/loaded textures) and
 * GraphicsDeviceResourcesWindowsInstanced.cpp (instanced draw path).
 * Linux counterpart lives in GraphicsDeviceResourcesLinux.cpp.
 */
#include "../Core/Platform.h"
#ifdef SPARK_PLATFORM_WINDOWS

#include "GraphicsEngine.h"
#include "Shader.h"
#include "LightingSystem.h"
#include "MaterialSystem.h"
#include "../Utils/LogMacros.h"
#include "../Utils/SparkConsole.h"

#include <windows.h>
#include <d3d11_1.h>
#include <dxgi1_2.h>
#include <wrl.h>

#include <algorithm>
#include <string>
#include <cstdint>
#include <cstdio>
#include <cwchar>
#include <cstring>
#include <utility>
#include <vector>

using namespace DirectX;
using Microsoft::WRL::ComPtr;

// ============================================================================
// DEVICE CREATION METHODS
// ============================================================================

HRESULT GraphicsEngine::CreateDeviceAndSwapChain(HWND hWnd)
{
    UINT createDeviceFlags = 0;
#ifdef _DEBUG
    createDeviceFlags |= D3D11_CREATE_DEVICE_DEBUG;
#endif

    // Feature level 11_0 is the floor: every shader this renderer compiles targets
    // Shader Model 5.0 (vs_5_0/ps_5_0), which a FL10.x device cannot create. Listing
    // 10_x only converted a clean device-creation failure into a black screen later.
    D3D_FEATURE_LEVEL featureLevels[] = {
        D3D_FEATURE_LEVEL_11_1,
        D3D_FEATURE_LEVEL_11_0,
    };

    D3D_FEATURE_LEVEL featureLevel;
    ComPtr<ID3D11Device> baseDevice;
    ComPtr<ID3D11DeviceContext> baseContext;

    // Standard GitHub-hosted Windows runners do not guarantee a hardware GPU.
    // Keep interactive runtime behavior hardware-only, but allow an explicit
    // software D3D11 mode for the production-host lifecycle smoke. Unknown
    // values fail closed instead of silently changing the selected driver.
    wchar_t driverOverride[16] = {};
    const DWORD driverOverrideLength =
        GetEnvironmentVariableW(L"SPARK_D3D11_DRIVER", driverOverride, ARRAYSIZE(driverOverride));
    const bool useWarp = driverOverrideLength == 4 && _wcsicmp(driverOverride, L"warp") == 0;
    if (driverOverrideLength != 0 && !useWarp)
    {
        SPARK_LOG_FATAL("Graphics",
                        "Unsupported SPARK_D3D11_DRIVER override; expected exactly 'warp' or an unset variable.");
        return E_INVALIDARG;
    }
    const D3D_DRIVER_TYPE driverType = useWarp ? D3D_DRIVER_TYPE_WARP : D3D_DRIVER_TYPE_HARDWARE;

    // RHI-210: SPARK_D3D11_DEBUG_LAYER=1 turns the D3D11 debug layer on in any
    // build, so Release frames can be validated. It is parsed like the driver
    // override: exactly "1" enables it and any other value fails closed rather
    // than silently running unvalidated.
    wchar_t debugLayerOverride[4] = {};
    const DWORD debugLayerOverrideLength =
        GetEnvironmentVariableW(L"SPARK_D3D11_DEBUG_LAYER", debugLayerOverride, ARRAYSIZE(debugLayerOverride));
    const bool debugLayerRequested = debugLayerOverrideLength == 1 && debugLayerOverride[0] == L'1';
    if (debugLayerOverrideLength != 0 && !debugLayerRequested)
    {
        SPARK_LOG_FATAL("Graphics",
                        "Unsupported SPARK_D3D11_DEBUG_LAYER override; expected exactly '1' or an unset variable.");
        return E_INVALIDARG;
    }
    if (debugLayerRequested)
        createDeviceFlags |= D3D11_CREATE_DEVICE_DEBUG;
    const bool debugLayerEnabled = (createDeviceFlags & D3D11_CREATE_DEVICE_DEBUG) != 0;

    wchar_t adapterOverride[32] = {};
    const DWORD adapterOverrideLength =
        GetEnvironmentVariableW(L"SPARK_RHI_ADAPTER", adapterOverride, ARRAYSIZE(adapterOverride));
    const bool adapterWarp = adapterOverrideLength == 4 && _wcsicmp(adapterOverride, L"warp") == 0;
    const bool preferIgpu =
        !useWarp && !adapterWarp && adapterOverrideLength == 4 && _wcsicmp(adapterOverride, L"igpu") == 0;
    UINT explicitVendor = 0;
    UINT explicitDevice = 0;
    bool hasExplicitIds = false;
    if (!useWarp && !adapterWarp && !preferIgpu && adapterOverrideLength != 0)
    {
        auto parseHex16 = [](const wchar_t* begin, const wchar_t* end, UINT& out) -> bool
        {
            if (begin >= end || (end - begin) > 4)
            {
                return false;
            }
            UINT val = 0;
            for (const wchar_t* p = begin; p < end; ++p)
            {
                UINT nibble = 0;
                if (*p >= L'0' && *p <= L'9')
                {
                    nibble = static_cast<UINT>(*p - L'0');
                }
                else if (*p >= L'a' && *p <= L'f')
                {
                    nibble = static_cast<UINT>(*p - L'a') + 10u;
                }
                else if (*p >= L'A' && *p <= L'F')
                {
                    nibble = static_cast<UINT>(*p - L'A') + 10u;
                }
                else
                {
                    return false;
                }
                val = (val << 4) | nibble;
            }
            out = val;
            return true;
        };

        const wchar_t* colon =
            (adapterOverrideLength < ARRAYSIZE(adapterOverride)) ? wcschr(adapterOverride, L':') : nullptr;
        if (colon && parseHex16(adapterOverride, colon, explicitVendor) &&
            parseHex16(colon + 1, adapterOverride + adapterOverrideLength, explicitDevice))
        {
            hasExplicitIds = true;
        }
        else
        {
            SPARK_LOG_FATAL("Graphics",
                            "Unsupported SPARK_RHI_ADAPTER override; expected 'warp', 'igpu', or '<vendor>:<device>'.");
            return E_INVALIDARG;
        }
    }

    const bool effectiveWarp = useWarp || adapterWarp;
    const D3D_DRIVER_TYPE effectiveDriverType = effectiveWarp ? D3D_DRIVER_TYPE_WARP : driverType;
    HRESULT hr = E_FAIL;
    if (!effectiveWarp && (preferIgpu || hasExplicitIds))
    {
        ComPtr<IDXGIFactory1> dxgiFactory;
        HRESULT factoryHr = CreateDXGIFactory1(IID_PPV_ARGS(&dxgiFactory));
        if (FAILED(factoryHr))
        {
            SPARK_LOG_FATAL("Graphics", "CreateDXGIFactory1 failed while resolving SPARK_RHI_ADAPTER (HR=0x%08lX).",
                            static_cast<long>(factoryHr));
            return factoryHr;
        }
        struct AdapterCandidate
        {
            ComPtr<IDXGIAdapter1> adapter;
            SIZE_T dedicatedVram = 0;
        };
        std::vector<AdapterCandidate> candidates;
        constexpr SIZE_T kMaxIgpuDedicatedCarveout = static_cast<SIZE_T>(4ULL * 1024ULL * 1024ULL * 1024ULL);
        for (UINT i = 0;; ++i)
        {
            ComPtr<IDXGIAdapter1> candidate;
            if (dxgiFactory->EnumAdapters1(i, &candidate) == DXGI_ERROR_NOT_FOUND)
            {
                break;
            }
            DXGI_ADAPTER_DESC1 desc{};
            if (FAILED(candidate->GetDesc1(&desc)))
            {
                continue;
            }
            if ((desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0 || (desc.VendorId == 0x1414 && desc.DeviceId == 0x8C))
            {
                continue;
            }
            if (hasExplicitIds && (desc.VendorId != explicitVendor || desc.DeviceId != explicitDevice))
            {
                continue;
            }
            if (preferIgpu && (desc.DedicatedVideoMemory > kMaxIgpuDedicatedCarveout ||
                               (desc.SharedSystemMemory > 0 && desc.DedicatedVideoMemory >= desc.SharedSystemMemory)))
            {
                continue;
            }
            candidates.push_back({candidate, desc.DedicatedVideoMemory});
        }
        if (preferIgpu)
        {
            std::stable_sort(candidates.begin(), candidates.end(),
                             [](const AdapterCandidate& a, const AdapterCandidate& b)
                             { return a.dedicatedVram < b.dedicatedVram; });
        }
        SPARK_LOG_INFO("Graphics", "Creating filtered hardware D3D11 device (flags=0x%X)...", createDeviceFlags);
        for (const auto& entry : candidates)
        {
            ComPtr<ID3D11Device> probeDevice;
            ComPtr<ID3D11DeviceContext> probeContext;
            D3D_FEATURE_LEVEL probeLevel{};
            const HRESULT probeHr = D3D11CreateDevice(entry.adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr,
                                                      createDeviceFlags, featureLevels, ARRAYSIZE(featureLevels),
                                                      D3D11_SDK_VERSION, &probeDevice, &probeLevel, &probeContext);
            if (probeHr == DXGI_ERROR_SDK_COMPONENT_MISSING && debugLayerEnabled)
            {
                hr = probeHr;
                break;
            }
            if (FAILED(probeHr))
            {
                continue;
            }
            if (preferIgpu)
            {
                D3D11_FEATURE_DATA_D3D11_OPTIONS2 options2{};
                if (FAILED(
                        probeDevice->CheckFeatureSupport(D3D11_FEATURE_D3D11_OPTIONS2, &options2, sizeof(options2))) ||
                    !options2.UnifiedMemoryArchitecture)
                {
                    continue;
                }
            }
            baseDevice = probeDevice;
            baseContext = probeContext;
            featureLevel = probeLevel;
            hr = S_OK;
            break;
        }
        if (hr != DXGI_ERROR_SDK_COMPONENT_MISSING && (FAILED(hr) || !baseDevice))
        {
            SPARK_LOG_FATAL("Graphics", "Requested SPARK_RHI_ADAPTER hardware adapter was not found.");
            return DXGI_ERROR_NOT_FOUND;
        }
    }
    else
    {
        if (effectiveWarp)
        {
            SPARK_LOG_INFO("Graphics", "Creating explicit WARP D3D11 device (flags=0x%X)", createDeviceFlags);
        }
        else
        {
            SPARK_LOG_INFO("Graphics", "Creating hardware D3D11 device (flags=0x%X)...", createDeviceFlags);
        }

        hr = D3D11CreateDevice(nullptr, effectiveDriverType, nullptr, createDeviceFlags, featureLevels,
                               ARRAYSIZE(featureLevels), D3D11_SDK_VERSION, &baseDevice, &featureLevel, &baseContext);
    }

    if (hr == DXGI_ERROR_SDK_COMPONENT_MISSING && debugLayerEnabled)
    {
        // Never retry without the layer: a validation run that silently drops
        // validation would report "clean" for frames nothing checked.
        SPARK_LOG_FATAL("Graphics",
                        "The D3D11 debug layer was requested but is not installed (HR=0x%08lX). Install "
                        "the Windows 'Graphics Tools' optional feature, or unset SPARK_D3D11_DEBUG_LAYER.",
                        static_cast<long>(hr));
        return hr;
    }
    if (FAILED(hr))
    {
        SPARK_LOG_FATAL("Graphics", "%s D3D11CreateDevice failed with HR=0x%08lX.%s",
                        effectiveWarp ? "WARP" : "Hardware", static_cast<long>(hr),
                        effectiveWarp ? " The software-only lifecycle smoke cannot continue."
                                      : " Check GPU driver installation and DirectX 11 support.");
        return hr;
    }

    // Emit one fixed, logger-free wire record after successful creation. The
    // release smoke parser treats any prefixed or malformed token as invalid,
    // so this marker cannot be supplied by a logger decoration or lookalike.
    if (effectiveWarp)
    {
        std::fputs("SPARK_D3D11_DEVICE driver=warp certification=software-only\n", stdout);
        std::fflush(stdout);
    }
    else
    {
        // Report the adapter actually used by the device, not the first GPU in a host inventory.
        wchar_t trace[2]{};
        if (GetEnvironmentVariableW(L"SPARK_D3D11_TRACE_ADAPTER", trace, 2) == 1 && trace[0] == L'1')
        {
            ComPtr<IDXGIDevice> dxgi;
            ComPtr<IDXGIAdapter> adapter;
            ComPtr<IDXGIAdapter1> adapter1;
            DXGI_ADAPTER_DESC1 desc{};
            LARGE_INTEGER version{};
            if (SUCCEEDED(baseDevice.As(&dxgi)) && SUCCEEDED(dxgi->GetAdapter(&adapter)) &&
                SUCCEEDED(adapter.As(&adapter1)) && SUCCEEDED(adapter1->GetDesc1(&desc)) &&
                !(desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) &&
                SUCCEEDED(adapter->CheckInterfaceSupport(__uuidof(IDXGIDevice), &version)))
            {
                char description[512]{};
                if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, desc.Description, -1, description,
                                        sizeof(description), nullptr, nullptr) > 0)
                {
                    std::printf("SPARK_D3D11_ADAPTER vendor=%04x device=%04x driver=%u.%u.%u.%u name=%s\n",
                                desc.VendorId, desc.DeviceId, static_cast<unsigned>(HIWORD(version.HighPart)),
                                static_cast<unsigned>(LOWORD(version.HighPart)),
                                static_cast<unsigned>(HIWORD(version.LowPart)),
                                static_cast<unsigned>(LOWORD(version.LowPart)), description);
                    std::fflush(stdout);
                }
            }
        }
    }

    // Log the feature level we got
    const char* featureLevelStr = "Unknown";
    switch (featureLevel)
    {
    case D3D_FEATURE_LEVEL_11_1:
        featureLevelStr = "11.1";
        break;
    case D3D_FEATURE_LEVEL_11_0:
        featureLevelStr = "11.0";
        break;
    case D3D_FEATURE_LEVEL_10_1:
        featureLevelStr = "10.1";
        break;
    case D3D_FEATURE_LEVEL_10_0:
        featureLevelStr = "10.0";
        break;
    default:
        break;
    }
    SPARK_LOG_INFO("Graphics", "%s D3D11 device created -- Feature Level %s", useWarp ? "WARP software" : "Hardware",
                   featureLevelStr);

    // Query for ID3D11Device1 interface
    hr = baseDevice.As(&m_device);
    if (FAILED(hr))
    {
        LOG_TO_CONSOLE_IMMEDIATE(L"Failed to query ID3D11Device1", L"ERROR");
        return hr;
    }

    hr = baseContext.As(&m_context);
    if (FAILED(hr))
    {
        LOG_TO_CONSOLE_IMMEDIATE(L"Failed to query ID3D11DeviceContext1", L"ERROR");
        return hr;
    }

    if (debugLayerEnabled)
    {
        hr = m_device.As(&m_infoQueue);
        if (FAILED(hr))
        {
            SPARK_LOG_FATAL("Graphics", "D3D11 debug layer is on but ID3D11InfoQueue is unavailable (HR=0x%08lX)",
                            static_cast<long>(hr));
            return hr;
        }
        // Never break into a debugger on a message: validation runs must keep
        // rendering so every message of the run is counted. EndFrame drains the
        // queue every frame, so no storage limit is needed and nothing is dropped
        // unclassified.
        m_infoQueue->SetBreakOnSeverity(D3D11_MESSAGE_SEVERITY_CORRUPTION, FALSE);
        m_infoQueue->SetBreakOnSeverity(D3D11_MESSAGE_SEVERITY_ERROR, FALSE);
        m_infoQueue->SetMessageCountLimit(static_cast<UINT64>(-1));
        SPARK_LOG_INFO("Graphics", "D3D11 debug layer active; validation messages are counted per frame");
    }

    // Create DXGI factory
    ComPtr<IDXGIFactory1> dxgiFactory;
    hr = CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void**)&dxgiFactory);
    if (FAILED(hr))
    {
        LOG_TO_CONSOLE_IMMEDIATE(L"CreateDXGIFactory1 failed", L"ERROR");
        return hr;
    }

    // Create swap chain
    DXGI_SWAP_CHAIN_DESC swapChainDesc = {};
    swapChainDesc.BufferCount = 1;
    swapChainDesc.BufferDesc.Width = m_windowWidth;
    swapChainDesc.BufferDesc.Height = m_windowHeight;
    swapChainDesc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    swapChainDesc.BufferDesc.RefreshRate.Numerator = 60;
    swapChainDesc.BufferDesc.RefreshRate.Denominator = 1;
    // Post-processing reads the completed scene color before compositing back
    // into this buffer, so the swap-chain image must support both view types.
    swapChainDesc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT | DXGI_USAGE_SHADER_INPUT;
    swapChainDesc.OutputWindow = hWnd;
    swapChainDesc.SampleDesc.Count = 1;
    swapChainDesc.SampleDesc.Quality = 0;
    swapChainDesc.Windowed = TRUE;
    swapChainDesc.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

    ComPtr<IDXGISwapChain> tempSwapChain;
    hr = dxgiFactory->CreateSwapChain(m_device.Get(), &swapChainDesc, &tempSwapChain);
    if (FAILED(hr))
    {
        LOG_TO_CONSOLE_IMMEDIATE(L"CreateSwapChain failed", L"ERROR");
        return hr;
    }

    hr = tempSwapChain.As(&m_swapChain);
    if (FAILED(hr))
    {
        LOG_TO_CONSOLE_IMMEDIATE(L"Failed to query IDXGISwapChain1", L"ERROR");
        return hr;
    }

    LOG_TO_CONSOLE_IMMEDIATE(L"DirectX device and swap chain created successfully", L"SUCCESS");
    return S_OK;
}

HRESULT GraphicsEngine::CreateRenderTargetView()
{
    ComPtr<ID3D11Texture2D> backBuffer;
    HRESULT hr = m_swapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&backBuffer);
    if (FAILED(hr))
    {
        LOG_TO_CONSOLE_IMMEDIATE(L"Failed to get back buffer", L"ERROR");
        return hr;
    }

    ComPtr<ID3D11RenderTargetView> renderTargetView;
    hr = m_device->CreateRenderTargetView(backBuffer.Get(), nullptr, renderTargetView.GetAddressOf());
    if (FAILED(hr))
    {
        LOG_TO_CONSOLE_IMMEDIATE(L"Failed to create render target view", L"ERROR");
        return hr;
    }

    ComPtr<ID3D11ShaderResourceView> backBufferSRV;
    hr = m_device->CreateShaderResourceView(backBuffer.Get(), nullptr, backBufferSRV.GetAddressOf());
    if (FAILED(hr))
    {
        LOG_TO_CONSOLE_IMMEDIATE(L"Failed to create back buffer shader resource view", L"ERROR");
        return hr;
    }

    m_renderTargetView = std::move(renderTargetView);
    m_backBufferSRV = std::move(backBufferSRV);

    LOG_TO_CONSOLE_IMMEDIATE(L"Render target and shader resource views created successfully", L"SUCCESS");
    return S_OK;
}

HRESULT GraphicsEngine::CreateDepthStencilView()
{
    // Use typeless format so we can create both DSV and SRV views.
    // The SRV is needed by GPUDrivenRenderer for HiZ mip chain construction.
    D3D11_TEXTURE2D_DESC depthStencilDesc = {};
    depthStencilDesc.Width = m_windowWidth;
    depthStencilDesc.Height = m_windowHeight;
    depthStencilDesc.MipLevels = 1;
    depthStencilDesc.ArraySize = 1;
    depthStencilDesc.Format = DXGI_FORMAT_R24G8_TYPELESS;
    depthStencilDesc.SampleDesc.Count = 1;
    depthStencilDesc.SampleDesc.Quality = 0;
    depthStencilDesc.Usage = D3D11_USAGE_DEFAULT;
    depthStencilDesc.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
    depthStencilDesc.CPUAccessFlags = 0;
    depthStencilDesc.MiscFlags = 0;

    HRESULT hr = m_device->CreateTexture2D(&depthStencilDesc, nullptr, &m_depthStencilTexture);
    if (FAILED(hr))
    {
        LOG_TO_CONSOLE_IMMEDIATE(L"Failed to create depth stencil texture", L"ERROR");
        return hr;
    }

    D3D11_DEPTH_STENCIL_VIEW_DESC depthStencilViewDesc = {};
    depthStencilViewDesc.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
    depthStencilViewDesc.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
    depthStencilViewDesc.Texture2D.MipSlice = 0;

    hr = m_device->CreateDepthStencilView(m_depthStencilTexture.Get(), &depthStencilViewDesc, &m_depthStencilView);
    if (FAILED(hr))
    {
        LOG_TO_CONSOLE_IMMEDIATE(L"Failed to create depth stencil view", L"ERROR");
        return hr;
    }

    // Create SRV for depth reads (HiZ construction, post-processing)
    D3D11_SHADER_RESOURCE_VIEW_DESC depthSRVDesc = {};
    depthSRVDesc.Format = DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
    depthSRVDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    depthSRVDesc.Texture2D.MipLevels = 1;
    depthSRVDesc.Texture2D.MostDetailedMip = 0;

    hr = m_device->CreateShaderResourceView(m_depthStencilTexture.Get(), &depthSRVDesc, &m_depthStencilSRV);
    if (FAILED(hr))
    {
        LOG_TO_CONSOLE_IMMEDIATE(L"Failed to create depth stencil SRV", L"ERROR");
        return hr;
    }

    LOG_TO_CONSOLE_IMMEDIATE(L"Depth stencil view created successfully", L"SUCCESS");
    return S_OK;
}

void GraphicsEngine::SetViewport()
{
    D3D11_VIEWPORT viewport = {};
    viewport.TopLeftX = 0.0f;
    viewport.TopLeftY = 0.0f;
    viewport.Width = static_cast<float>(m_windowWidth);
    viewport.Height = static_cast<float>(m_windowHeight);
    viewport.MinDepth = 0.0f;
    viewport.MaxDepth = 1.0f;

    m_context->RSSetViewports(1, &viewport);
}

// ============================================================================
// ADVANCED RENDER TARGET CREATION
// ============================================================================

HRESULT GraphicsEngine::CreateAdvancedRenderTargets()
{
    LOG_TO_CONSOLE_IMMEDIATE(L"Creating advanced render targets", L"INFO");

    if (m_hdrEnabled)
    {
        D3D11_TEXTURE2D_DESC hdrDesc = {};
        hdrDesc.Width = m_windowWidth;
        hdrDesc.Height = m_windowHeight;
        hdrDesc.MipLevels = 1;
        hdrDesc.ArraySize = 1;
        hdrDesc.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        // HDR and deferred targets share the single-sample depth surface.
        // The lighting shaders read Texture2D, with no multisample resolve here.
        hdrDesc.SampleDesc.Count = 1;
        hdrDesc.SampleDesc.Quality = 0;
        hdrDesc.Usage = D3D11_USAGE_DEFAULT;
        hdrDesc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        hdrDesc.CPUAccessFlags = 0;
        hdrDesc.MiscFlags = 0;

        HRESULT hr = m_device->CreateTexture2D(&hdrDesc, nullptr, &m_hdrTexture);
        if (FAILED(hr))
        {
            LOG_TO_CONSOLE_IMMEDIATE(L"Failed to create HDR texture", L"ERROR");
            return hr;
        }

        hr = m_device->CreateRenderTargetView(m_hdrTexture.Get(), nullptr, &m_hdrRTV);
        if (FAILED(hr))
        {
            LOG_TO_CONSOLE_IMMEDIATE(L"Failed to create HDR RTV", L"ERROR");
            return hr;
        }

        hr = m_device->CreateShaderResourceView(m_hdrTexture.Get(), nullptr, &m_hdrSRV);
        if (FAILED(hr))
        {
            LOG_TO_CONSOLE_IMMEDIATE(L"Failed to create HDR SRV", L"ERROR");
            return hr;
        }

        LOG_TO_CONSOLE_IMMEDIATE(L"HDR render targets created successfully", L"SUCCESS");
    }

    if (m_currentPipeline == RenderingPipeline::Deferred)
    {
        DXGI_FORMAT gBufferFormats[4] = {DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_R10G10B10A2_UNORM,
                                         DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_R11G11B10_FLOAT};

        for (int i = 0; i < 4; i++)
        {
            D3D11_TEXTURE2D_DESC gBufferDesc = {};
            gBufferDesc.Width = m_windowWidth;
            gBufferDesc.Height = m_windowHeight;
            gBufferDesc.MipLevels = 1;
            gBufferDesc.ArraySize = 1;
            gBufferDesc.Format = gBufferFormats[i];
            gBufferDesc.SampleDesc.Count = 1; // Match the DSV and CanResolveDeferredLighting().
            gBufferDesc.SampleDesc.Quality = 0;
            gBufferDesc.Usage = D3D11_USAGE_DEFAULT;
            gBufferDesc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
            gBufferDesc.CPUAccessFlags = 0;
            gBufferDesc.MiscFlags = 0;

            HRESULT hr = m_device->CreateTexture2D(&gBufferDesc, nullptr, &m_gBufferTextures[i]);
            if (FAILED(hr))
            {
                LOG_TO_CONSOLE_IMMEDIATE(L"Failed to create G-Buffer texture " + std::to_wstring(i), L"ERROR");
                return hr;
            }

            hr = m_device->CreateRenderTargetView(m_gBufferTextures[i].Get(), nullptr, &m_gBufferRTVs[i]);
            if (FAILED(hr))
            {
                LOG_TO_CONSOLE_IMMEDIATE(L"Failed to create G-Buffer RTV " + std::to_wstring(i), L"ERROR");
                return hr;
            }

            hr = m_device->CreateShaderResourceView(m_gBufferTextures[i].Get(), nullptr, &m_gBufferSRVs[i]);
            if (FAILED(hr))
            {
                LOG_TO_CONSOLE_IMMEDIATE(L"Failed to create G-Buffer SRV " + std::to_wstring(i), L"ERROR");
                return hr;
            }
        }

        LOG_TO_CONSOLE_IMMEDIATE(L"G-Buffer render targets created successfully", L"SUCCESS");
    }

    return S_OK;
}

HRESULT GraphicsEngine::CreateRenderStates()
{
    LOG_TO_CONSOLE_IMMEDIATE(L"Creating advanced render states", L"INFO");

    // Rasterizer states (solid + wireframe). Shared between the windowed
    // Initialize(hWnd) path and the device-attach InitializeFromDevice() path
    // so ApplyGraphicsState()/ApplyBasicRenderStates() have real state objects
    // to bind in BOTH modes instead of only when a swapchain exists.
    D3D11_RASTERIZER_DESC rastDesc = {};
    rastDesc.FillMode = D3D11_FILL_SOLID;
    rastDesc.CullMode = D3D11_CULL_BACK;
    rastDesc.FrontCounterClockwise = FALSE;
    rastDesc.DepthBias = 0;
    rastDesc.DepthBiasClamp = 0.0f;
    rastDesc.SlopeScaledDepthBias = 0.0f;
    rastDesc.DepthClipEnable = TRUE;
    rastDesc.ScissorEnable = FALSE;
    rastDesc.MultisampleEnable = FALSE;
    rastDesc.AntialiasedLineEnable = FALSE;

    HRESULT hrRast = m_device->CreateRasterizerState(&rastDesc, &m_solidRasterState);
    if (FAILED(hrRast))
    {
        LOG_TO_CONSOLE_IMMEDIATE(L"Failed to create solid rasterizer state", L"ERROR");
        return hrRast;
    }

    rastDesc.FillMode = D3D11_FILL_WIREFRAME;
    hrRast = m_device->CreateRasterizerState(&rastDesc, &m_wireframeRasterState);
    if (FAILED(hrRast))
    {
        LOG_TO_CONSOLE_IMMEDIATE(L"Failed to create wireframe rasterizer state", L"ERROR");
        return hrRast;
    }

    D3D11_DEPTH_STENCIL_DESC depthStencilDesc = {};
    depthStencilDesc.DepthEnable = TRUE;
    depthStencilDesc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
    depthStencilDesc.DepthFunc = D3D11_COMPARISON_LESS;
    depthStencilDesc.StencilEnable = FALSE;

    HRESULT hr = m_device->CreateDepthStencilState(&depthStencilDesc, &m_defaultDepthState);
    if (FAILED(hr))
    {
        LOG_TO_CONSOLE_IMMEDIATE(L"Failed to create default depth state", L"ERROR");
        return hr;
    }

    D3D11_BLEND_DESC blendDesc = {};
    blendDesc.RenderTarget[0].BlendEnable = FALSE;
    blendDesc.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;

    hr = m_device->CreateBlendState(&blendDesc, &m_defaultBlendState);
    if (FAILED(hr))
    {
        LOG_TO_CONSOLE_IMMEDIATE(L"Failed to create default blend state", L"ERROR");
        return hr;
    }

    LOG_TO_CONSOLE_IMMEDIATE(L"Advanced render states created successfully", L"SUCCESS");
    return S_OK;
}

// ============================================================================
// PIPELINE SETUP METHODS
// ============================================================================

void GraphicsEngine::SetupDeferredPipeline()
{
    LOG_TO_CONSOLE_IMMEDIATE(L"Setting up deferred rendering pipeline", L"INFO");
    m_currentPipeline = RenderingPipeline::Deferred;

    // Create G-Buffer render targets if not already created
    if (!m_gBufferTextures[0])
    {
        HRESULT hr = CreateAdvancedRenderTargets();
        if (FAILED(hr))
        {
            LOG_TO_CONSOLE_IMMEDIATE(L"Failed to create G-Buffer render targets", L"ERROR");
        }
    }

    LOG_TO_CONSOLE_IMMEDIATE(L"Deferred pipeline setup complete", L"SUCCESS");
}

void GraphicsEngine::SetupForwardPlusPipeline()
{
    LOG_TO_CONSOLE_IMMEDIATE(L"Setting up Forward+ rendering pipeline", L"INFO");

    uint32_t tileSize = 16;
    uint32_t tilesX = (m_windowWidth + tileSize - 1) / tileSize;
    uint32_t tilesY = (m_windowHeight + tileSize - 1) / tileSize;

    LOG_TO_CONSOLE_IMMEDIATE(L"Forward+ pipeline setup: " + std::to_wstring(tilesX) + L"x" + std::to_wstring(tilesY) +
                                 L" tiles (" + std::to_wstring(tileSize) + L"x" + std::to_wstring(tileSize) + L" each)",
                             L"INFO");

    m_currentPipeline = RenderingPipeline::ForwardPlus;
    LOG_TO_CONSOLE_IMMEDIATE(L"Forward+ pipeline setup complete", L"SUCCESS");
}
#endif // SPARK_PLATFORM_WINDOWS
