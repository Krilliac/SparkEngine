#include "Core/Platform.h"
#ifdef SPARK_PLATFORM_WINDOWS
/**
 * @file D3D11Device.cpp
 * @brief DirectX 11 RHI backend implementation
 * @author Spark Engine Team
 * @date 2025
 *
 * RHI Ownership Model: Create*() methods return raw pointers. The RHI device
 * owns the underlying GPU resource. Callers must call the corresponding
 * Destroy*() method to release. This pattern is intentional — it matches
 * the D3D11/D3D12/Vulkan/OpenGL resource lifecycle and avoids forcing
 * std::unique_ptr across the backend-agnostic RHI boundary.
 */

#include "D3D11Device.h"
#include "D3DValidation.h"
#include "../RHIFormatUtils.h"
#include "../../../Utils/LogMacros.h"
#include "../../../Utils/Validate.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cassert>
#include <chrono>
#include <climits>
#include <cstring>
#include <cwchar>
#include <thread>
#include <vector>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "d3dcompiler.lib")
#pragma comment(lib, "dxguid.lib")

namespace Spark
{
    namespace RHI
    {
        namespace D3D11
        {
            namespace
            {
                /// D3DCompile source name for a shader with neither a debug name nor a file path.
                const std::string kUnnamedShaderSource = "SparkShader";

                uint64_t NextD3D11ResourceId() noexcept
                {
                    static std::atomic<uint64_t> s_counter{1};
                    return s_counter.fetch_add(1, std::memory_order_relaxed);
                }
            } // namespace

            // ============================================================================
            // D3D11 BUFFER
            // ============================================================================

            D3D11Buffer::D3D11Buffer(const RHIBufferDesc& desc, ComPtr<ID3D11Buffer> buffer,
                                     ComPtr<ID3D11ShaderResourceView> srv, ComPtr<ID3D11UnorderedAccessView> uav)
                : m_desc(desc), m_buffer(std::move(buffer)), m_srv(std::move(srv)), m_uav(std::move(uav)),
                  m_resourceId(NextD3D11ResourceId())
            {
                Spark::Graphics::RHIValidationLayer::GetInstance().TrackResource(
                    reinterpret_cast<uint64_t>(m_buffer.Get()), m_desc.debugName, "Buffer");
            }

            D3D11Buffer::~D3D11Buffer()
            {
                Spark::Graphics::RHIValidationLayer::GetInstance().UntrackResource(
                    reinterpret_cast<uint64_t>(m_buffer.Get()));
            }

            // ============================================================================
            // D3D11 TEXTURE
            // ============================================================================

            D3D11Texture::D3D11Texture(const RHITextureDesc& desc, ComPtr<ID3D11Resource> resource,
                                       ComPtr<ID3D11ShaderResourceView> srv, ComPtr<ID3D11RenderTargetView> rtv,
                                       ComPtr<ID3D11DepthStencilView> dsv)
                : m_desc(desc), m_resource(std::move(resource)), m_srv(std::move(srv)), m_rtv(std::move(rtv)),
                  m_dsv(std::move(dsv)), m_resourceId(NextD3D11ResourceId())
            {
                const char* kind = (m_desc.type == RHITextureType::Texture3D) ? "Texture3D" : "Texture2D";
                Spark::Graphics::RHIValidationLayer::GetInstance().TrackResource(
                    reinterpret_cast<uint64_t>(m_resource.Get()), m_desc.debugName, kind);
            }

            D3D11Texture::~D3D11Texture()
            {
                Spark::Graphics::RHIValidationLayer::GetInstance().UntrackResource(
                    reinterpret_cast<uint64_t>(m_resource.Get()));
            }

            // ============================================================================
            // D3D11 SHADER
            // ============================================================================

            D3D11Shader::D3D11Shader(const RHIShaderDesc& desc, ComPtr<ID3D11DeviceChild> shader,
                                     ComPtr<ID3DBlob> bytecodeBlob)
                : m_desc(desc), m_shader(std::move(shader)), m_bytecodeBlob(std::move(bytecodeBlob))
            {
            }

            const void* D3D11Shader::GetBytecode() const
            {
                return m_bytecodeBlob ? m_bytecodeBlob->GetBufferPointer() : nullptr;
            }

            size_t D3D11Shader::GetBytecodeSize() const
            {
                return m_bytecodeBlob ? m_bytecodeBlob->GetBufferSize() : 0;
            }

            ID3D11VertexShader* D3D11Shader::GetVertexShader() const
            {
                if (m_desc.stage != RHIShaderStage::Vertex)
                    return nullptr;
                ComPtr<ID3D11VertexShader> vs;
                m_shader.As(&vs);
                return vs.Get();
            }

            ID3D11PixelShader* D3D11Shader::GetPixelShader() const
            {
                if (m_desc.stage != RHIShaderStage::Pixel)
                    return nullptr;
                ComPtr<ID3D11PixelShader> ps;
                m_shader.As(&ps);
                return ps.Get();
            }

            ID3D11GeometryShader* D3D11Shader::GetGeometryShader() const
            {
                if (m_desc.stage != RHIShaderStage::Geometry)
                    return nullptr;
                ComPtr<ID3D11GeometryShader> gs;
                m_shader.As(&gs);
                return gs.Get();
            }

            ID3D11HullShader* D3D11Shader::GetHullShader() const
            {
                if (m_desc.stage != RHIShaderStage::Hull)
                    return nullptr;
                ComPtr<ID3D11HullShader> hs;
                m_shader.As(&hs);
                return hs.Get();
            }

            ID3D11DomainShader* D3D11Shader::GetDomainShader() const
            {
                if (m_desc.stage != RHIShaderStage::Domain)
                    return nullptr;
                ComPtr<ID3D11DomainShader> ds;
                m_shader.As(&ds);
                return ds.Get();
            }

            ID3D11ComputeShader* D3D11Shader::GetComputeShader() const
            {
                if (m_desc.stage != RHIShaderStage::Compute)
                    return nullptr;
                ComPtr<ID3D11ComputeShader> cs;
                m_shader.As(&cs);
                return cs.Get();
            }

            // ============================================================================
            // D3D11 SAMPLER
            // ============================================================================

            D3D11Sampler::D3D11Sampler(const RHISamplerDesc& desc, ComPtr<ID3D11SamplerState> sampler)
                : m_desc(desc), m_sampler(std::move(sampler)), m_resourceId(NextD3D11ResourceId())
            {
            }

            // ============================================================================
            // D3D11 PIPELINE STATE
            // ============================================================================

            D3D11PipelineState::D3D11PipelineState(const RHIPipelineStateDesc& desc,
                                                   ComPtr<ID3D11InputLayout> inputLayout,
                                                   ComPtr<ID3D11RasterizerState> rasterizerState,
                                                   ComPtr<ID3D11DepthStencilState> depthStencilState,
                                                   ComPtr<ID3D11BlendState> blendState, D3D11Shader* vs,
                                                   D3D11Shader* ps)
                : m_desc(desc), m_inputLayout(std::move(inputLayout)), m_rasterizerState(std::move(rasterizerState)),
                  m_depthStencilState(std::move(depthStencilState)), m_blendState(std::move(blendState)),
                  m_vertexShader(vs ? vs->GetVertexShader() : nullptr),
                  m_pixelShader(ps ? ps->GetPixelShader() : nullptr), m_resourceId(NextD3D11ResourceId())
            {
            }

            // ============================================================================
            // D3D11 SWAP CHAIN
            // ============================================================================

            D3D11SwapChain::D3D11SwapChain(ID3D11Device* device, const RHISwapChainDesc& desc)
                : m_desc(desc), m_device(device)
            {
                ComPtr<IDXGIDevice> dxgiDevice;
                HRESULT hr = device->QueryInterface(__uuidof(IDXGIDevice), &dxgiDevice);
                if (FAILED(hr))
                {
                    SPARK_LOG_ERROR(Spark::LogCategory::Graphics,
                                    "D3D11SwapChain: QueryInterface(IDXGIDevice) failed (HRESULT 0x%08lX)", hr);
                    return;
                }

                ComPtr<IDXGIAdapter> dxgiAdapter;
                hr = dxgiDevice->GetAdapter(&dxgiAdapter);
                if (FAILED(hr))
                {
                    SPARK_LOG_ERROR(Spark::LogCategory::Graphics, "D3D11SwapChain: GetAdapter failed (HRESULT 0x%08lX)",
                                    hr);
                    return;
                }

                ComPtr<IDXGIFactory2> dxgiFactory;
                hr = dxgiAdapter->GetParent(__uuidof(IDXGIFactory2), &dxgiFactory);
                if (FAILED(hr))
                {
                    SPARK_LOG_ERROR(Spark::LogCategory::Graphics,
                                    "D3D11SwapChain: GetParent(IDXGIFactory2) failed (HRESULT 0x%08lX)", hr);
                    return;
                }

                HWND hwnd = static_cast<HWND>(desc.windowHandle);

                // Try swapchain creation with fallback configurations
                struct SwapChainFallback
                {
                    DXGI_FORMAT format;
                    DXGI_SWAP_EFFECT swapEffect;
                    UINT sampleCount;
                    const char* description;
                };

                const SwapChainFallback fallbacks[] = {
                    {DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_SWAP_EFFECT_FLIP_DISCARD, desc.sampleCount, "preferred"},
                    {DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_SWAP_EFFECT_FLIP_DISCARD, desc.sampleCount, "BGRA format"},
                    {DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_SWAP_EFFECT_DISCARD, 1, "legacy swap effect"},
                    {DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_SWAP_EFFECT_DISCARD, 1, "BGRA + legacy swap"},
                };

                for (const auto& fb : fallbacks)
                {
                    DXGI_SWAP_CHAIN_DESC1 swapChainDesc = {};
                    swapChainDesc.Width = desc.width;
                    swapChainDesc.Height = desc.height;
                    swapChainDesc.Format = fb.format;
                    swapChainDesc.SampleDesc.Count = fb.sampleCount;
                    swapChainDesc.SampleDesc.Quality = 0;
                    swapChainDesc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
                    swapChainDesc.BufferCount = desc.bufferCount;
                    swapChainDesc.SwapEffect = fb.swapEffect;

                    hr = dxgiFactory->CreateSwapChainForHwnd(device, hwnd, &swapChainDesc, nullptr, nullptr,
                                                             &m_swapChain);
                    if (SUCCEEDED(hr))
                    {
                        if (fb.format != DXGI_FORMAT_R8G8B8A8_UNORM || fb.swapEffect != DXGI_SWAP_EFFECT_FLIP_DISCARD ||
                            fb.sampleCount != desc.sampleCount)
                        {
                            SPARK_LOG_WARN(Spark::LogCategory::Graphics,
                                           "D3D11SwapChain: created with fallback config (%s)", fb.description);
                        }
                        break;
                    }

                    SPARK_LOG_WARN(Spark::LogCategory::Graphics,
                                   "D3D11SwapChain: %s config failed (HRESULT 0x%08lX) — trying next fallback",
                                   fb.description, hr);
                }

                if (!m_swapChain)
                {
                    SPARK_LOG_ERROR(Spark::LogCategory::Graphics,
                                    "D3D11SwapChain: all swapchain configurations failed (last HRESULT 0x%08lX)", hr);
                    return;
                }

                CreateBackBufferViews();
            }

            D3D11SwapChain::~D3D11SwapChain()
            {
                m_backBuffer.reset();
            }

            bool D3D11SwapChain::Present(bool vsync)
            {
                if (!m_swapChain)
                    return false;
                HRESULT hr = m_swapChain->Present(vsync ? 1 : 0, 0);
                if (FAILED(hr))
                {
                    // A bare `false` hid device removal: callers saw a failed frame with
                    // no reason. Name the HRESULT and, for removal/reset, the device's
                    // removed reason (TDR, driver update, hang) so the log shows why.
                    const bool deviceLost = hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET;
                    const HRESULT reason = (deviceLost && m_device) ? m_device->GetDeviceRemovedReason() : S_OK;
                    SPARK_LOG_EVERY_SECONDS(Spark::LogLevel::Error, Spark::LogCategory::Graphics, 5,
                                            "D3D11SwapChain::Present failed (HRESULT 0x%08lX%s, removed reason "
                                            "0x%08lX)",
                                            static_cast<unsigned long>(hr), deviceLost ? ", device lost" : "",
                                            static_cast<unsigned long>(reason));
                }
                return SUCCEEDED(hr);
            }

            bool D3D11SwapChain::Resize(uint32_t width, uint32_t height)
            {
                if (!m_swapChain || !IsValidTextureExtent(width, height, D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION))
                {
                    return false;
                }

                // A bound RTV retains the old DXGI buffer even after its wrapper is dropped.
                ComPtr<ID3D11DeviceContext> context;
                m_device->GetImmediateContext(&context);
                if (context)
                {
                    context->OMSetRenderTargets(0, nullptr, nullptr);
                }
                MarkDestructiveResize();
                m_backBuffer.reset();
                HRESULT hr = m_swapChain->ResizeBuffers(0, width, height, DXGI_FORMAT_UNKNOWN, 0);
                if (FAILED(hr))
                {
                    CreateBackBufferViews();
                    return false;
                }

                m_desc.width = width;
                m_desc.height = height;
                return CreateBackBufferViews();
            }

            IRHITexture* D3D11SwapChain::GetBackBuffer()
            {
                return m_backBuffer.get();
            }

            bool D3D11SwapChain::CreateBackBufferViews()
            {
                if (!m_swapChain || !m_device)
                    return false;

                ComPtr<ID3D11Texture2D> backBufferTex;
                HRESULT hr = m_swapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), &backBufferTex);
                if (FAILED(hr))
                    return false;

                ComPtr<ID3D11RenderTargetView> rtv;
                hr = m_device->CreateRenderTargetView(backBufferTex.Get(), nullptr, &rtv);
                if (FAILED(hr))
                    return false;

                RHITextureDesc desc;
                desc.width = m_desc.width;
                desc.height = m_desc.height;
                desc.format = m_desc.format;
                desc.usage = RHITextureUsage::RenderTarget;
                desc.debugName = "BackBuffer";

                m_backBuffer = std::make_unique<D3D11Texture>(desc, backBufferTex, nullptr, rtv, nullptr);
                return true;
            }

            // ============================================================================
            // D3D11 COMMAND LIST
            // ============================================================================

            D3D11CommandList::D3D11CommandList(ID3D11DeviceContext* context, bool isImmediate)
                : m_context(context), m_isImmediate(isImmediate)
            {
                if (context && isImmediate)
                {
                    ComPtr<ID3D11Device> device;
                    context->GetDevice(&device);
                    if (device && device->GetFeatureLevel() >= D3D_FEATURE_LEVEL_11_1)
                    {
                        m_computeSlots = D3D11_1_UAV_SLOT_COUNT;
                    }
                }
            }

            D3D11CommandList::D3D11CommandList(ComPtr<ID3D11DeviceContext> deferredContext)
                : m_ownedContext(std::move(deferredContext)), m_context(m_ownedContext.Get()), m_isImmediate(false)
            {
            }

            void D3D11CommandList::InvalidateStateCache()
            {
                m_currentPipeline = nullptr;
                m_currentPipelineId = 0;
                m_topologyValid = false;
                std::memset(m_boundVBIds, 0, sizeof(m_boundVBIds));
                std::memset(m_boundVBStrides, 0, sizeof(m_boundVBStrides));
                std::memset(m_boundVBOffsets, 0, sizeof(m_boundVBOffsets));
                m_boundIBId = 0;
                m_boundIBFormat = DXGI_FORMAT_UNKNOWN;
                m_boundIBOffset = 0;
                std::memset(m_boundCBIds, 0, sizeof(m_boundCBIds));
                std::memset(m_boundSRVIds, 0, sizeof(m_boundSRVIds));
                std::memset(m_srvSlotValid, 0, sizeof(m_srvSlotValid));
                std::memset(m_boundSamplerIds, 0, sizeof(m_boundSamplerIds));
                std::memset(m_samplerSlotValid, 0, sizeof(m_samplerSlotValid));
                std::memset(m_deferredInputs, 0, sizeof(m_deferredInputs));
                for (auto& target : m_deferredTargets)
                {
                    target.Reset();
                }
                m_deferredDepth.Reset();
                m_redundantBindCount = 0;
            }

            void D3D11CommandList::Begin()
            {
                if (!m_isImmediate && m_context)
                {
                    m_context->ClearState();
                    ComPtr<ID3D11CommandList> discarded;
                    (void)m_context->FinishCommandList(FALSE, &discarded);
                }
                m_recordedCommands.Reset();
                InvalidateStateCache();
            }

            void D3D11CommandList::End()
            {
                if (m_isImmediate || !m_context)
                    return;

                // Deferred contexts must be finished into an ID3D11CommandList before
                // D3D11Device::ExecuteCommandList can replay them on the immediate context.
                m_recordedCommands.Reset();
                HRESULT hr = m_context->FinishCommandList(FALSE, &m_recordedCommands);
                if (FAILED(hr))
                {
                    SPARK_LOG_ERROR(Spark::LogCategory::Graphics,
                                    "D3D11CommandList::End: FinishCommandList failed (HRESULT 0x%08lX)", hr);
                    m_recordedCommands.Reset();
                }
                InvalidateStateCache();
            }

            void D3D11CommandList::Reset()
            {
                if (!m_isImmediate && m_context)
                {
                    m_context->ClearState();
                    ComPtr<ID3D11CommandList> discarded;
                    (void)m_context->FinishCommandList(FALSE, &discarded);
                }
                m_recordedCommands.Reset();
                InvalidateStateCache();
            }

            namespace
            {
                bool ReferencesAny(ID3D11View* view, ID3D11Resource* const* resources, UINT count)
                {
                    if (!view)
                    {
                        return false;
                    }
                    ComPtr<ID3D11Resource> resource;
                    view->GetResource(&resource);
                    return std::find(resources, resources + count, resource.Get()) != resources + count;
                }

                // Indexed by the six graphics/compute RHIShaderStage values.
                constexpr auto kGetInputs =
                    std::array{&ID3D11DeviceContext::VSGetShaderResources, &ID3D11DeviceContext::PSGetShaderResources,
                               &ID3D11DeviceContext::GSGetShaderResources, &ID3D11DeviceContext::HSGetShaderResources,
                               &ID3D11DeviceContext::DSGetShaderResources, &ID3D11DeviceContext::CSGetShaderResources};
                constexpr auto kSetInputs =
                    std::array{&ID3D11DeviceContext::VSSetShaderResources, &ID3D11DeviceContext::PSSetShaderResources,
                               &ID3D11DeviceContext::GSSetShaderResources, &ID3D11DeviceContext::HSSetShaderResources,
                               &ID3D11DeviceContext::DSSetShaderResources, &ID3D11DeviceContext::CSSetShaderResources};
            } // namespace

            void D3D11CommandList::UnbindShaderInputs(ID3D11Resource* const* resources, UINT count)
            {
                // Native draws share the immediate context. Query it once per stage for the
                // entire MRT set, including slots bound outside the RHI or before Begin().
                for (UINT stage = 0; stage < kShaderStageCount; ++stage)
                {
                    ID3D11ShaderResourceView* views[kCachedSRVSlots]{};
                    if (m_isImmediate)
                    {
                        (m_context->*kGetInputs[stage])(0, kCachedSRVSlots, views);
                    }
                    for (UINT slot = 0; slot < kCachedSRVSlots; ++slot)
                    {
                        auto* input = m_deferredInputs[stage][slot];
                        if (!views[slot] && !input)
                        {
                            continue;
                        }
                        ComPtr<ID3D11ShaderResourceView> view;
                        view.Attach(views[slot]);
                        const bool conflict = m_isImmediate
                                                  ? ReferencesAny(view.Get(), resources, count)
                                                  : std::find(resources, resources + count, input) != resources + count;
                        if (conflict)
                        {
                            ID3D11ShaderResourceView* empty = nullptr;
                            (m_context->*kSetInputs[stage])(slot, 1, &empty);
                            m_deferredInputs[stage][slot] = nullptr;
                            m_boundSRVIds[stage][slot] = 0;
                            m_srvSlotValid[stage][slot] = true;
                        }
                    }
                }
            }

            void D3D11CommandList::UnbindComputeWrites(ID3D11Resource* const* resources, UINT count)
            {
                if (!m_isImmediate)
                {
                    return; // Only native immediate callers bind UAVs in this RHI.
                }
                ID3D11UnorderedAccessView* views[D3D11_1_UAV_SLOT_COUNT]{};
                m_context->CSGetUnorderedAccessViews(0, m_computeSlots, views);
                for (UINT i = 0; i < m_computeSlots; ++i)
                {
                    if (!views[i])
                    {
                        continue;
                    }
                    ComPtr<ID3D11UnorderedAccessView> view;
                    view.Attach(views[i]);
                    if (ReferencesAny(view.Get(), resources, count))
                    {
                        ID3D11UnorderedAccessView* empty = nullptr;
                        m_context->CSSetUnorderedAccessViews(i, 1, &empty, nullptr);
                    }
                }
            }

            void D3D11CommandList::UnbindOutputs(ID3D11Resource* resource)
            {
                UnbindComputeWrites(&resource, 1);
                constexpr UINT slots = D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT;
                ID3D11RenderTargetView* targets[slots]{};
                ComPtr<ID3D11DepthStencilView> depth;
                if (m_isImmediate)
                {
                    m_context->OMGetRenderTargets(slots, targets, &depth);
                }
                else
                {
                    depth = m_deferredDepth;
                }
                bool changed = ReferencesAny(depth.Get(), &resource, 1);
                if (changed)
                {
                    depth.Reset();
                    m_deferredDepth.Reset();
                }
                ComPtr<ID3D11RenderTargetView> retained[slots];
                UINT count = 0;
                for (UINT i = 0; i < slots; ++i)
                {
                    retained[i].Attach(targets[i]);
                    if (!m_isImmediate)
                    {
                        targets[i] = m_deferredTargets[i].Get();
                    }
                    if (ReferencesAny(targets[i], &resource, 1))
                    {
                        targets[i] = nullptr;
                        m_deferredTargets[i].Reset();
                        changed = true;
                    }
                    if (targets[i])
                    {
                        count = i + 1;
                    }
                }
                if (changed)
                {
                    m_context->OMSetRenderTargets(count, targets, depth.Get());
                }
            }

            void D3D11CommandList::SetRenderTargets(IRHITexture* const* renderTargets, uint32_t count,
                                                    IRHITexture* depthStencil)
            {
                // D3D11 binds at most 8 targets. Passing a larger count straight through
                // read past `rtvs` and made the runtime reject the whole call, leaving the
                // previous targets bound so every following draw landed in the wrong place.
                constexpr uint32_t kMaxTargets = D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT;
                if (count > kMaxTargets)
                {
                    SPARK_LOG_EVERY_SECONDS(Spark::LogLevel::Error, Spark::LogCategory::Graphics, 5,
                                            "D3D11CommandList::SetRenderTargets: %u targets requested, D3D11 binds "
                                            "at most %u — extra targets ignored",
                                            count, kMaxTargets);
                    count = kMaxTargets;
                }
                if (count > 0 && !renderTargets)
                {
                    count = 0;
                }

                ID3D11Resource* writes[kMaxTargets + 1]{};
                UINT writeCount = 0;
                ID3D11RenderTargetView* rtvs[kMaxTargets] = {};
                for (uint32_t i = 0; i < count; ++i)
                {
                    if (renderTargets[i])
                    {
                        auto* d3dTex = static_cast<D3D11Texture*>(renderTargets[i]);
                        rtvs[i] = d3dTex->GetD3D11RTV();
                        if (rtvs[i])
                        {
                            writes[writeCount++] = d3dTex->GetD3D11Resource();
                        }
                        if (!rtvs[i])
                        {
                            // Binding nullptr here silently discards every draw into this
                            // slot; the frame keeps its clear colour and nothing reports it.
                            SPARK_LOG_EVERY_SECONDS(Spark::LogLevel::Error, Spark::LogCategory::Graphics, 5,
                                                    "D3D11CommandList::SetRenderTargets: '%s' in slot %u has no "
                                                    "render-target view — draws to it are discarded",
                                                    d3dTex->GetDebugName().c_str(), i);
                        }
                    }
                }

                ID3D11DepthStencilView* dsv = nullptr;
                if (depthStencil)
                {
                    auto* d3dDS = static_cast<D3D11Texture*>(depthStencil);
                    dsv = d3dDS->GetD3D11DSV();
                    if (dsv)
                    {
                        writes[writeCount++] = d3dDS->GetD3D11Resource();
                    }
                }

                if (writeCount)
                {
                    UnbindShaderInputs(writes, writeCount);
                    UnbindComputeWrites(writes, writeCount);
                }
                if (!m_isImmediate)
                {
                    for (UINT i = 0; i < kMaxTargets; ++i)
                    {
                        m_deferredTargets[i] = rtvs[i];
                    }
                    m_deferredDepth = dsv;
                }
                m_context->OMSetRenderTargets(count, rtvs, dsv);
            }

            void D3D11CommandList::ClearRenderTarget(IRHITexture* target, const float color[4])
            {
                if (!target)
                    return;
                auto* d3dTex = static_cast<D3D11Texture*>(target);
                if (d3dTex->GetD3D11RTV())
                {
                    m_context->ClearRenderTargetView(d3dTex->GetD3D11RTV(), color);
                    return;
                }
                SPARK_LOG_EVERY_SECONDS(Spark::LogLevel::Error, Spark::LogCategory::Graphics, 5,
                                        "D3D11CommandList::ClearRenderTarget: '%s' has no render-target view — "
                                        "clear skipped",
                                        d3dTex->GetDebugName().c_str());
            }

            void D3D11CommandList::ClearDepthStencil(IRHITexture* target, float depth, uint8_t stencil)
            {
                if (!target)
                    return;
                auto* d3dTex = static_cast<D3D11Texture*>(target);
                if (d3dTex->GetD3D11DSV())
                    m_context->ClearDepthStencilView(d3dTex->GetD3D11DSV(), D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL,
                                                     depth, stencil);
            }

            void D3D11CommandList::SetViewport(const RHIViewport& viewport)
            {
                auto safe = viewport;
                if (!D3D::SanitizeViewport(safe))
                {
                    return;
                }
                const D3D11_VIEWPORT vp = {safe.x, safe.y, safe.width, safe.height, safe.minDepth, safe.maxDepth};
                m_context->RSSetViewports(1, &vp);
            }

            void D3D11CommandList::SetScissorRect(const RHIScissorRect& rect)
            {
                const auto safe = D3D::SanitizeScissor(rect);
                const D3D11_RECT r = {safe.left, safe.top, safe.right, safe.bottom};
                m_context->RSSetScissorRects(1, &r);
            }

            void D3D11CommandList::SetPipelineState(IRHIPipelineState* pipelineState)
            {
                if (!pipelineState)
                    return;
                auto* d3dPSO = static_cast<D3D11PipelineState*>(pipelineState);
                if (pipelineState == m_currentPipeline && d3dPSO->GetResourceId() == m_currentPipelineId)
                {
                    ++m_redundantBindCount;
                    return; // Skip redundant pipeline bind (saves 7 D3D11 state calls)
                }
                m_currentPipeline = pipelineState;
                m_currentPipelineId = d3dPSO->GetResourceId();

                m_context->IASetInputLayout(d3dPSO->GetInputLayout());
                m_context->RSSetState(d3dPSO->GetRasterizerState());
                m_context->OMSetDepthStencilState(d3dPSO->GetDepthStencilState(), 0);

                float blendFactor[4] = {0, 0, 0, 0};
                m_context->OMSetBlendState(d3dPSO->GetBlendState(), blendFactor, 0xFFFFFFFF);

                m_context->VSSetShader(d3dPSO->GetVertexShader(), nullptr, 0);
                // A depth-only pass must clear the previous pixel shader.
                m_context->PSSetShader(d3dPSO->GetPixelShader(), nullptr, 0);
            }

            void D3D11CommandList::SetPrimitiveTopology(RHIPrimitiveTopology topology)
            {
                if (m_topologyValid && m_currentTopology == topology)
                {
                    ++m_redundantBindCount;
                    return;
                }
                static const D3D11_PRIMITIVE_TOPOLOGY d3dTopology[] = {
                    D3D11_PRIMITIVE_TOPOLOGY_POINTLIST,     D3D11_PRIMITIVE_TOPOLOGY_LINELIST,
                    D3D11_PRIMITIVE_TOPOLOGY_LINESTRIP,     D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST,
                    D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP, D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED};
                const int idx = static_cast<int>(topology);
                if (idx < 0 || idx >= static_cast<int>(sizeof(d3dTopology) / sizeof(d3dTopology[0])))
                    return;
                m_currentTopology = topology;
                m_topologyValid = true;
                m_context->IASetPrimitiveTopology(d3dTopology[idx]);
            }

            void D3D11CommandList::SetVertexBuffer(IRHIBuffer* buffer, uint32_t slot, uint32_t offset)
            {
                if (!buffer)
                    return;
                auto* d3dBuf = static_cast<D3D11Buffer*>(buffer);
                const uint64_t resId = d3dBuf->GetResourceId();
                d3dBuf->FinalizeTransientUploads();
                const UINT stride = d3dBuf->GetBindingStride(offset);
                const UINT off = offset;
                if (slot < kCachedVBSlots)
                {
                    if (m_boundVBIds[slot] == resId && m_boundVBStrides[slot] == stride &&
                        m_boundVBOffsets[slot] == off)
                    {
                        ++m_redundantBindCount;
                        return;
                    }
                    m_boundVBIds[slot] = resId;
                    m_boundVBStrides[slot] = stride;
                    m_boundVBOffsets[slot] = off;
                }
                ID3D11Buffer* buf = d3dBuf->GetD3D11Buffer();
                m_context->IASetVertexBuffers(slot, 1, &buf, &stride, &off);
            }

            void D3D11CommandList::SetIndexBuffer(IRHIBuffer* buffer, uint32_t offset)
            {
                if (!buffer)
                    return;
                auto* d3dBuf = static_cast<D3D11Buffer*>(buffer);
                const uint64_t resId = d3dBuf->GetResourceId();
                d3dBuf->FinalizeTransientUploads();
                const DXGI_FORMAT fmt =
                    (d3dBuf->GetBindingStride(offset) == 4) ? DXGI_FORMAT_R32_UINT : DXGI_FORMAT_R16_UINT;
                if (m_boundIBId == resId && m_boundIBFormat == fmt && m_boundIBOffset == offset)
                {
                    ++m_redundantBindCount;
                    return;
                }
                m_boundIBId = resId;
                m_boundIBFormat = fmt;
                m_boundIBOffset = offset;
                m_context->IASetIndexBuffer(d3dBuf->GetD3D11Buffer(), fmt, offset);
            }

            void D3D11CommandList::SetConstantBuffer(RHIShaderStage stage, uint32_t slot, IRHIBuffer* buffer)
            {
                if (!buffer)
                    return;
                auto* d3dBuf = static_cast<D3D11Buffer*>(buffer);
                const uint32_t stageIdx = static_cast<uint32_t>(stage);
                if (stageIdx < kShaderStageCount && slot < kCachedCBSlots)
                {
                    const uint64_t resId = d3dBuf->GetResourceId();
                    if (m_boundCBIds[stageIdx][slot] == resId)
                    {
                        ++m_redundantBindCount;
                        return;
                    }
                    m_boundCBIds[stageIdx][slot] = resId;
                }
                ID3D11Buffer* buf = d3dBuf->GetD3D11Buffer();

                switch (stage)
                {
                case RHIShaderStage::Vertex:
                    m_context->VSSetConstantBuffers(slot, 1, &buf);
                    break;
                case RHIShaderStage::Pixel:
                    m_context->PSSetConstantBuffers(slot, 1, &buf);
                    break;
                case RHIShaderStage::Geometry:
                    m_context->GSSetConstantBuffers(slot, 1, &buf);
                    break;
                case RHIShaderStage::Hull:
                    m_context->HSSetConstantBuffers(slot, 1, &buf);
                    break;
                case RHIShaderStage::Domain:
                    m_context->DSSetConstantBuffers(slot, 1, &buf);
                    break;
                case RHIShaderStage::Compute:
                    m_context->CSSetConstantBuffers(slot, 1, &buf);
                    break;
                default:
                    break;
                }
            }

            void D3D11CommandList::SetShaderResource(RHIShaderStage stage, uint32_t slot, IRHITexture* texture)
            {
                const auto index = static_cast<UINT>(stage);
                if (index >= kShaderStageCount || slot >= kCachedSRVSlots)
                {
                    return;
                }
                auto* tex = static_cast<D3D11Texture*>(texture);
                auto* srv = tex ? tex->GetD3D11SRV() : nullptr;
                auto* resource = srv ? tex->GetD3D11Resource() : nullptr;
                const uint64_t id = srv ? tex->GetResourceId() : 0;
                if (m_srvSlotValid[index][slot] && m_boundSRVIds[index][slot] == id)
                {
                    ComPtr<ID3D11ShaderResourceView> current;
                    if (m_isImmediate)
                    {
                        (m_context->*kGetInputs[index])(slot, 1, &current);
                    }
                    if (!m_isImmediate || current.Get() == srv)
                    {
                        ++m_redundantBindCount;
                        return;
                    }
                }
                if (resource)
                {
                    UnbindOutputs(resource);
                }
                (m_context->*kSetInputs[index])(slot, 1, &srv);
                if (!m_isImmediate)
                {
                    m_deferredInputs[index][slot] = resource;
                }
                m_boundSRVIds[index][slot] = id;
                m_srvSlotValid[index][slot] = true;
            }

            void D3D11CommandList::SetSampler(RHIShaderStage stage, uint32_t slot, IRHISampler* sampler)
            {
                ID3D11SamplerState* ss = nullptr;
                uint64_t resId = 0;
                if (sampler)
                {
                    auto* d3dSamp = static_cast<D3D11Sampler*>(sampler);
                    ss = d3dSamp->GetD3D11Sampler();
                    resId = ss ? d3dSamp->GetResourceId() : 0;
                }

                const uint32_t stageIdx = static_cast<uint32_t>(stage);
                if (stageIdx < kShaderStageCount && slot < kCachedSamplerSlots)
                {
                    if (m_samplerSlotValid[stageIdx][slot] && m_boundSamplerIds[stageIdx][slot] == resId)
                    {
                        ++m_redundantBindCount;
                        return;
                    }
                    m_boundSamplerIds[stageIdx][slot] = resId;
                    m_samplerSlotValid[stageIdx][slot] = true;
                }

                switch (stage)
                {
                case RHIShaderStage::Vertex:
                    m_context->VSSetSamplers(slot, 1, &ss);
                    break;
                case RHIShaderStage::Pixel:
                    m_context->PSSetSamplers(slot, 1, &ss);
                    break;
                case RHIShaderStage::Geometry:
                    m_context->GSSetSamplers(slot, 1, &ss);
                    break;
                case RHIShaderStage::Hull:
                    m_context->HSSetSamplers(slot, 1, &ss);
                    break;
                case RHIShaderStage::Domain:
                    m_context->DSSetSamplers(slot, 1, &ss);
                    break;
                case RHIShaderStage::Compute:
                    m_context->CSSetSamplers(slot, 1, &ss);
                    break;
                default:
                    break;
                }
            }

            void D3D11CommandList::Draw(uint32_t vertexCount, uint32_t startVertex)
            {
                // Debug builds only — the release build of RHIValidationLayer is an
                // inline no-op, so this costs nothing in shipping configurations.
                Spark::Graphics::RHIValidationLayer::GetInstance().ValidateDrawCall(vertexCount, 0);
                m_context->Draw(vertexCount, startVertex);
            }

            void D3D11CommandList::DrawIndexed(uint32_t indexCount, uint32_t startIndex, int32_t baseVertex)
            {
                m_context->DrawIndexed(indexCount, startIndex, baseVertex);
            }

            void D3D11CommandList::DrawInstanced(uint32_t vertexCount, uint32_t instanceCount, uint32_t startVertex,
                                                 uint32_t startInstance)
            {
                Spark::Graphics::RHIValidationLayer::GetInstance().ValidateDrawCall(vertexCount, 0);
                m_context->DrawInstanced(vertexCount, instanceCount, startVertex, startInstance);
            }

            void D3D11CommandList::DrawIndexedInstanced(uint32_t indexCount, uint32_t instanceCount,
                                                        uint32_t startIndex, int32_t baseVertex, uint32_t startInstance)
            {
                m_context->DrawIndexedInstanced(indexCount, instanceCount, startIndex, baseVertex, startInstance);
            }

            void D3D11CommandList::Dispatch(uint32_t x, uint32_t y, uint32_t z)
            {
                m_context->Dispatch(x, y, z);
            }

            namespace
            {
                /// D3D11 rejects indirect draws whose args buffer lacks MISC_DRAWINDIRECT_ARGS.
                /// Fail loudly instead of letting the runtime drop the call silently.
                bool IsUsableIndirectArgsBuffer(const D3D11Buffer* buffer, const char* callSite)
                {
                    if (buffer->GetDesc().usage & RHIBufferUsage::IndirectArgs)
                        return true;

                    SPARK_LOG_ERROR(Spark::LogCategory::Graphics,
                                    "%s: args buffer '%s' was not created with RHIBufferUsage::IndirectArgs — "
                                    "the D3D11 runtime would reject the call",
                                    callSite, buffer->GetDebugName().c_str());
                    return false;
                }
            } // namespace

            void D3D11CommandList::DrawInstancedIndirect(IRHIBuffer* argsBuffer, uint32_t argsOffset)
            {
                if (!argsBuffer)
                    return;
                auto* d3dBuf = static_cast<D3D11Buffer*>(argsBuffer);
                if (!IsUsableIndirectArgsBuffer(d3dBuf, "DrawInstancedIndirect"))
                    return;
                m_context->DrawInstancedIndirect(d3dBuf->GetD3D11Buffer(), argsOffset);
            }

            void D3D11CommandList::DrawIndexedInstancedIndirect(IRHIBuffer* argsBuffer, uint32_t argsOffset)
            {
                if (!argsBuffer)
                    return;
                auto* d3dBuf = static_cast<D3D11Buffer*>(argsBuffer);
                if (!IsUsableIndirectArgsBuffer(d3dBuf, "DrawIndexedInstancedIndirect"))
                    return;
                m_context->DrawIndexedInstancedIndirect(d3dBuf->GetD3D11Buffer(), argsOffset);
            }

            void D3D11CommandList::DispatchIndirect(IRHIBuffer* argsBuffer, uint32_t argsOffset)
            {
                if (!argsBuffer)
                    return;
                auto* d3dBuf = static_cast<D3D11Buffer*>(argsBuffer);
                if (!IsUsableIndirectArgsBuffer(d3dBuf, "DispatchIndirect"))
                    return;
                m_context->DispatchIndirect(d3dBuf->GetD3D11Buffer(), argsOffset);
            }

            void D3D11CommandList::CopyTexture(IRHITexture* dst, IRHITexture* src)
            {
                if (!dst || !src)
                    return;
                auto* d3dDst = static_cast<D3D11Texture*>(dst);
                auto* d3dSrc = static_cast<D3D11Texture*>(src);
                m_context->CopyResource(d3dDst->GetD3D11Resource(), d3dSrc->GetD3D11Resource());
            }

            void D3D11CommandList::BeginEvent(const char*) {}
            void D3D11CommandList::EndEvent() {}
            void D3D11CommandList::SetMarker(const char*) {}

            // ============================================================================
            // D3D11 DEVICE
            // ============================================================================

            D3D11Device::D3D11Device()
            {
                m_capabilities.backend = GraphicsBackend::D3D11;
            }

            D3D11Device::~D3D11Device()
            {
                Shutdown();
            }

            bool D3D11Device::Initialize(const RHIDeviceDesc& desc)
            {
                SPARK_TRACE_ENTER(Spark::LogCategory::Graphics);
                SPARK_LOG_INFO(Spark::LogCategory::Graphics, "D3D11Device::Initialize starting");
                m_debugEnabled = desc.enableDebugLayer;

                // Detect Wine environment. Under Wine+DXVK, D3D11 is translated to
                // Vulkan. WARP is unavailable and repeated D3D11 device creation can
                // crash with Lavapipe (software Vulkan) due to DXVK state corruption.
                static int s_wineDetected = -1;
                static bool s_wineD3D11Failed = false;
                if (s_wineDetected < 0)
                {
                    HMODULE ntdll = GetModuleHandleA("ntdll.dll");
                    s_wineDetected = (ntdll && GetProcAddress(ntdll, "wine_get_version")) ? 1 : 0;
                }

                // If a previous D3D11 init already failed under Wine, don't retry —
                // DXVK state may be corrupted and retrying can cause ACCESS_VIOLATION.
                if (s_wineD3D11Failed)
                {
                    SPARK_LOG_WARN(Spark::LogCategory::Graphics,
                                   "D3D11: Skipping init — previous attempt failed under Wine");
                    return false;
                }

                UINT createFlags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
                if (desc.enableDebugLayer)
                    createFlags |= D3D11_CREATE_DEVICE_DEBUG;

                // Feature level 11_0 is the floor: every shader the engine compiles targets
                // Shader Model 5.0, which a FL10.x device cannot create. Accepting 10_x here
                // produced a device that initialized "successfully" and then failed every
                // CreateVertexShader call.
                D3D_FEATURE_LEVEL featureLevels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};

                ComPtr<ID3D11Device> device;
                ComPtr<ID3D11DeviceContext> context;
                D3D_FEATURE_LEVEL achievedLevel{};

                wchar_t driverEnv[16] = {};
                const DWORD driverLen = GetEnvironmentVariableW(L"SPARK_D3D11_DRIVER", driverEnv, _countof(driverEnv));
                wchar_t adapterEnv[32] = {};
                const DWORD adapterLen =
                    GetEnvironmentVariableW(L"SPARK_RHI_ADAPTER", adapterEnv, _countof(adapterEnv));

                if (driverLen != 0 && !(driverLen == 4 && _wcsicmp(driverEnv, L"warp") == 0))
                {
                    SPARK_LOG_ERROR(Spark::LogCategory::Graphics,
                                    "D3D11: Unsupported SPARK_D3D11_DRIVER value; expected 'warp' or unset");
                    return false;
                }

                const bool forceWarp = (driverLen == 4 && _wcsicmp(driverEnv, L"warp") == 0) ||
                                       (adapterLen == 4 && _wcsicmp(adapterEnv, L"warp") == 0);
                const bool preferIgpu = !forceWarp && adapterLen == 4 && _wcsicmp(adapterEnv, L"igpu") == 0;
                UINT explicitVendor = 0;
                UINT explicitDevice = 0;
                bool hasExplicitIds = false;
                if (!forceWarp && !preferIgpu && adapterLen != 0)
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

                    const wchar_t* colon = (adapterLen < _countof(adapterEnv)) ? wcschr(adapterEnv, L':') : nullptr;
                    if (colon && parseHex16(adapterEnv, colon, explicitVendor) &&
                        parseHex16(colon + 1, adapterEnv + adapterLen, explicitDevice))
                    {
                        hasExplicitIds = true;
                    }
                    else
                    {
                        SPARK_LOG_ERROR(Spark::LogCategory::Graphics,
                                        "D3D11: Unsupported SPARK_RHI_ADAPTER value; expected 'warp', 'igpu', or "
                                        "'<vendor>:<device>'");
                        return false;
                    }
                }

                HRESULT hr = E_FAIL;
                if (forceWarp)
                {
                    if (s_wineDetected)
                    {
                        SPARK_LOG_WARN(Spark::LogCategory::Graphics,
                                       "D3D11: Running under Wine — explicit WARP device unavailable");
                        s_wineD3D11Failed = true;
                        return false;
                    }
                    hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, createFlags, featureLevels,
                                           _countof(featureLevels), D3D11_SDK_VERSION, &device, &achievedLevel,
                                           &context);
                    if (FAILED(hr))
                    {
                        return false;
                    }
                    m_isSoftwareDevice = true;
                }
                else if (preferIgpu || hasExplicitIds || !s_wineDetected)
                {
                    // Share the explicit hardware probes. Only the default path may fall back
                    // to the system adapter if DXGI enumeration or every probe fails.
                    ComPtr<IDXGIFactory1> factory;
                    const HRESULT factoryResult = CreateDXGIFactory1(IID_PPV_ARGS(&factory));
                    struct AdapterCandidate
                    {
                        ComPtr<IDXGIAdapter1> adapter;
                        SIZE_T dedicatedVram = 0;
                    };
                    std::vector<AdapterCandidate> candidates;
                    constexpr SIZE_T kMaxIgpuDedicatedCarveout =
                        static_cast<SIZE_T>(4ULL * 1024ULL * 1024ULL * 1024ULL);
                    for (UINT i = 0; SUCCEEDED(factoryResult); ++i)
                    {
                        ComPtr<IDXGIAdapter1> candidate;
                        if (FAILED(factory->EnumAdapters1(i, &candidate)))
                        {
                            break;
                        }
                        DXGI_ADAPTER_DESC1 adapterDesc{};
                        if (FAILED(candidate->GetDesc1(&adapterDesc)))
                        {
                            continue;
                        }
                        if ((adapterDesc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0 ||
                            (adapterDesc.VendorId == 0x1414 && adapterDesc.DeviceId == 0x8C))
                        {
                            continue;
                        }
                        if (hasExplicitIds &&
                            (adapterDesc.VendorId != explicitVendor || adapterDesc.DeviceId != explicitDevice))
                        {
                            continue;
                        }
                        if (preferIgpu && (adapterDesc.DedicatedVideoMemory > kMaxIgpuDedicatedCarveout ||
                                           (adapterDesc.SharedSystemMemory > 0 &&
                                            adapterDesc.DedicatedVideoMemory >= adapterDesc.SharedSystemMemory)))
                        {
                            continue;
                        }
                        candidates.push_back({candidate, adapterDesc.DedicatedVideoMemory});
                    }
                    if (preferIgpu)
                    {
                        std::stable_sort(candidates.begin(), candidates.end(),
                                         [](const AdapterCandidate& a, const AdapterCandidate& b)
                                         { return a.dedicatedVram < b.dedicatedVram; });
                    }
                    else if (!hasExplicitIds)
                    {
                        // Match D3D12's strict ">" comparison: the first adapter wins ties.
                        std::stable_sort(candidates.begin(), candidates.end(),
                                         [](const AdapterCandidate& a, const AdapterCandidate& b)
                                         { return a.dedicatedVram > b.dedicatedVram; });
                    }
                    for (const auto& entry : candidates)
                    {
                        ComPtr<ID3D11Device> probeDevice;
                        ComPtr<ID3D11DeviceContext> probeContext;
                        D3D_FEATURE_LEVEL probeLevel{};
                        if (FAILED(D3D11CreateDevice(entry.adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, createFlags,
                                                     featureLevels, _countof(featureLevels), D3D11_SDK_VERSION,
                                                     &probeDevice, &probeLevel, &probeContext)))
                        {
                            continue;
                        }
                        if (preferIgpu)
                        {
                            D3D11_FEATURE_DATA_D3D11_OPTIONS2 options2{};
                            if (FAILED(probeDevice->CheckFeatureSupport(D3D11_FEATURE_D3D11_OPTIONS2, &options2,
                                                                        sizeof(options2))) ||
                                !options2.UnifiedMemoryArchitecture)
                            {
                                continue;
                            }
                        }
                        device = probeDevice;
                        context = probeContext;
                        achievedLevel = probeLevel;
                        hr = S_OK;
                        break;
                    }
                    if ((preferIgpu || hasExplicitIds) && (FAILED(hr) || !device))
                    {
                        SPARK_LOG_ERROR(Spark::LogCategory::Graphics,
                                        "D3D11: Requested SPARK_RHI_ADAPTER hardware adapter was not found");
                        return false;
                    }
                }

                if (FAILED(hr) || !device)
                {
                    // Try hardware first, fall back to WARP (Microsoft's software rasterizer)
                    // if no GPU is available (e.g. CI runners, headless servers)
                    hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, createFlags, featureLevels,
                                           _countof(featureLevels), D3D11_SDK_VERSION, &device, &achievedLevel,
                                           &context);

                    if (FAILED(hr))
                    {
                        // Wine/DXVK does not support WARP (D3D_DRIVER_TYPE_WARP) and
                        // will crash with ACCESS_VIOLATION instead of returning a clean
                        // HRESULT failure. Skip WARP entirely when running under Wine.
                        if (s_wineDetected)
                        {
                            SPARK_LOG_WARN(Spark::LogCategory::Graphics,
                                           "D3D11: Running under Wine — WARP fallback unavailable");
                            s_wineD3D11Failed = true;
                            return false;
                        }

                        SPARK_LOG_WARN(
                            Spark::LogCategory::Graphics,
                            "D3D11: Hardware device creation failed — falling back to WARP software rasterizer");
                        hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, createFlags, featureLevels,
                                               _countof(featureLevels), D3D11_SDK_VERSION, &device, &achievedLevel,
                                               &context);
                        if (FAILED(hr))
                        {
                            return false;
                        }
                        m_isSoftwareDevice = true;
                    }
                }

                hr = device.As(&m_device);
                if (FAILED(hr))
                    return false;

                hr = context.As(&m_immediateContext);
                if (FAILED(hr))
                    return false;

                if (desc.enableDebugLayer)
                {
                    // A debug device always exposes its info queue; failing here means
                    // validation was requested but cannot be observed. The default
                    // storage limit stays: nothing drains this queue every frame.
                    hr = m_device.As(&m_infoQueue);
                    if (FAILED(hr))
                        return false;
                    m_infoQueue->SetBreakOnSeverity(D3D11_MESSAGE_SEVERITY_CORRUPTION, FALSE);
                    m_infoQueue->SetBreakOnSeverity(D3D11_MESSAGE_SEVERITY_ERROR, FALSE);
                }

                // Get DXGI factory
                ComPtr<IDXGIDevice> dxgiDevice;
                hr = m_device.As(&dxgiDevice);
                if (FAILED(hr))
                    return false;
                ComPtr<IDXGIAdapter> adapter;
                hr = dxgiDevice->GetAdapter(&adapter);
                if (FAILED(hr))
                    return false;
                hr = adapter->GetParent(__uuidof(IDXGIFactory2), &m_dxgiFactory);
                if (FAILED(hr))
                    return false;

                // Query capabilities
                DXGI_ADAPTER_DESC adapterDesc;
                hr = adapter->GetDesc(&adapterDesc);
                if (FAILED(hr))
                    return false;

                char deviceName[256];
                wcstombs(deviceName, adapterDesc.Description, 256);
                m_capabilities.deviceName = deviceName;
                m_capabilities.dedicatedVideoMemory = adapterDesc.DedicatedVideoMemory;
                m_capabilities.sharedSystemMemory = adapterDesc.SharedSystemMemory;
                // On a GPU-less host the hardware driver type succeeds on the Microsoft Basic Render
                // Driver (1414:008C), which is WARP: report it as software like the explicit fallback.
                if (adapterDesc.VendorId == 0x1414 && adapterDesc.DeviceId == 0x8C)
                    m_isSoftwareDevice = true;

                switch (adapterDesc.VendorId)
                {
                case 0x10DE:
                    m_capabilities.vendorName = "NVIDIA";
                    break;
                case 0x1002:
                    m_capabilities.vendorName = "AMD";
                    break;
                case 0x8086:
                    m_capabilities.vendorName = "Intel";
                    break;
                case 0x1414:
                    m_capabilities.vendorName = "Microsoft";
                    break;
                default:
                    m_capabilities.vendorName = "Unknown";
                    break;
                }

                m_capabilities.tessellationSupport = (achievedLevel >= D3D_FEATURE_LEVEL_11_0);
                m_capabilities.computeShaderSupport = (achievedLevel >= D3D_FEATURE_LEVEL_11_0);
                m_capabilities.geometryShaderSupport = (achievedLevel >= D3D_FEATURE_LEVEL_10_0);
                m_capabilities.multiDrawIndirectSupport = (achievedLevel >= D3D_FEATURE_LEVEL_11_0);
                m_capabilities.maxTextureSize = (achievedLevel >= D3D_FEATURE_LEVEL_11_0) ? 16384 : 8192;
                m_capabilities.maxRenderTargets = 8;
                m_capabilities.maxAnisotropy = 16.0f;
                m_capabilities.apiVersion = (achievedLevel >= D3D_FEATURE_LEVEL_11_1) ? "DirectX 11.1" : "DirectX 11.0";
                m_capabilities.isSoftwareDevice = m_isSoftwareDevice;

                // Query actual MSAA support
                UINT msaaQuality = 0;
                for (uint32_t samples = 8; samples >= 2; samples /= 2)
                {
                    if (SUCCEEDED(m_device->CheckMultisampleQualityLevels(DXGI_FORMAT_R8G8B8A8_UNORM, samples,
                                                                          &msaaQuality)) &&
                        msaaQuality > 0)
                    {
                        m_capabilities.maxMSAASamples = samples;
                        break;
                    }
                }

                if (m_isSoftwareDevice)
                {
                    SPARK_LOG_INFO(Spark::LogCategory::Graphics, "D3D11: Using WARP software device '%s'",
                                   m_capabilities.deviceName.c_str());
                }

                // DX11 supports compute shaders (CS 5.0) for SDFGI software RT fallback
                // No hardware RT on DX11 — requires DX12 for DXR
                m_capabilities.rayTracing.bestBackend = m_capabilities.computeShaderSupport
                                                            ? RayTracingBackend::Software_SDFGI
                                                            : RayTracingBackend::Disabled;
                m_capabilities.rayTracing.supportsHardwareRT = false;
                m_capabilities.rayTracing.supportsInlineRT = false;
                m_capabilities.rayTracing.maxRecursionDepth = 0;
                m_capabilities.rayTracing.supportsVRS = false;
                FinalizeDeviceCapabilities(m_capabilities);

                // Create immediate command list wrapper
                m_immediateCommandList = std::make_unique<D3D11CommandList>(m_immediateContext.Get(), true);

                // Phase Z Theme 3B: wire the transient vertex/index allocator
                // into the lifecycle once the D3D device is ready. CreateBuffer
                // is valid from this point so TransientBufferAllocator::Initialize
                // can materialise its two persistent Dynamic buffers.
                m_transientBuffers.Initialize(this);

                return true;
            }

            void D3D11Device::Shutdown()
            {
                SPARK_TRACE_ENTER(Spark::LogCategory::Graphics);
                SPARK_LOG_INFO(Spark::LogCategory::Graphics, "D3D11Device::Shutdown");
                // Phase Z Theme 3B: release the transient allocator's GPU
                // buffers before the device itself goes away.
                m_transientBuffers.Shutdown(this);
                m_immediateCommandList.reset();
                m_immediateContext.Reset();
                m_dxgiFactory.Reset();
                m_infoQueue.Reset();
                m_device.Reset();
            }

            std::unique_ptr<IRHISwapChain> D3D11Device::CreateSwapChain(const RHISwapChainDesc& desc)
            {
                if (!m_device || !IsValidTextureExtent(desc.width, desc.height, m_capabilities.maxTextureSize))
                {
                    return nullptr;
                }

                auto swapChain = std::make_unique<D3D11SwapChain>(m_device.Get(), desc);
                if (!swapChain->IsValid())
                {
                    // The constructor already logged the DXGI failure. Returning a live
                    // object here would let callers (RHIBridge) treat a dead swap chain
                    // as success and crash on the first Present().
                    SPARK_LOG_ERROR(Spark::LogCategory::Graphics,
                                    "D3D11Device::CreateSwapChain: swap chain unusable — returning nullptr");
                    return nullptr;
                }
                return swapChain;
            }

            std::unique_ptr<IRHIBuffer> D3D11Device::CreateBuffer(const RHIBufferDesc& desc)
            {
                if (!m_device || desc.size == 0 || desc.size > UINT32_MAX)
                {
                    return nullptr;
                }

                // A D3D11 buffer UAV only exists on a DEFAULT-usage resource, so honouring a
                // Storage request can require moving the allocation off Dynamic. effectiveDesc
                // is what the buffer is really created with and what D3D11Buffer reports, so
                // MapBuffer/UpdateBuffer afterwards pick the path that matches the resource.
                RHIBufferDesc effectiveDesc = desc;

                D3D11_BUFFER_DESC d3dDesc = {};
                d3dDesc.ByteWidth = (desc.usage & RHIBufferUsage::Constant) ? D3D::ConstantBufferWidth(desc.size, 16)
                                                                            : static_cast<UINT>(desc.size);
                if (!d3dDesc.ByteWidth)
                {
                    return nullptr;
                }
                // D3D11 only accepts a structure stride on structured buffers; the RHI
                // stride for vertex/index buffers lives in D3D11Buffer::GetStride().
                if (effectiveDesc.usage & RHIBufferUsage::Structured)
                    d3dDesc.StructureByteStride = effectiveDesc.stride;

                if (effectiveDesc.usage & RHIBufferUsage::Vertex)
                    d3dDesc.BindFlags |= D3D11_BIND_VERTEX_BUFFER;
                if (effectiveDesc.usage & RHIBufferUsage::Index)
                    d3dDesc.BindFlags |= D3D11_BIND_INDEX_BUFFER;
                if (effectiveDesc.usage & RHIBufferUsage::Constant)
                    d3dDesc.BindFlags |= D3D11_BIND_CONSTANT_BUFFER;
                if (effectiveDesc.usage & RHIBufferUsage::Structured)
                {
                    if (effectiveDesc.stride == 0)
                    {
                        SPARK_LOG_ERROR(Spark::LogCategory::Graphics,
                                        "D3D11Device::CreateBuffer: structured buffer '%s' needs a non-zero stride",
                                        effectiveDesc.debugName.c_str());
                        return nullptr;
                    }
                    if (effectiveDesc.size % effectiveDesc.stride != 0)
                    {
                        SPARK_LOG_ERROR(Spark::LogCategory::Graphics,
                                        "D3D11Device::CreateBuffer: structured buffer '%s' size %llu is not a whole "
                                        "multiple of stride %u",
                                        effectiveDesc.debugName.c_str(),
                                        static_cast<unsigned long long>(effectiveDesc.size), effectiveDesc.stride);
                        return nullptr;
                    }
                    d3dDesc.BindFlags |= D3D11_BIND_SHADER_RESOURCE;
                    d3dDesc.MiscFlags |= D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
                }
                if (effectiveDesc.usage & RHIBufferUsage::Storage)
                {
                    // Never hand back a live buffer whose GetD3D11UAV() is null: a compute pass
                    // would bind nothing and write nowhere while the caller's null check passes.
                    // Either the UAV is created, or CreateBuffer fails loudly.
                    if (!(effectiveDesc.usage & RHIBufferUsage::Structured))
                    {
                        SPARK_LOG_ERROR(Spark::LogCategory::Graphics,
                                        "D3D11Device::CreateBuffer: '%s' requested Storage (UAV) without Structured "
                                        "usage — this backend has no UAV for a plain buffer",
                                        effectiveDesc.debugName.c_str());
                        return nullptr;
                    }
                    if (effectiveDesc.access == RHIBufferAccess::Staging ||
                        effectiveDesc.access == RHIBufferAccess::ReadBack)
                    {
                        SPARK_LOG_ERROR(Spark::LogCategory::Graphics,
                                        "D3D11Device::CreateBuffer: '%s' requested Storage (UAV) on a staging/readback "
                                        "buffer — D3D11 forbids bind flags on STAGING resources",
                                        effectiveDesc.debugName.c_str());
                        return nullptr;
                    }
                    if (effectiveDesc.access == RHIBufferAccess::Dynamic)
                    {
                        // A DYNAMIC buffer cannot carry a UAV. The UAV is the load-bearing half
                        // of the request, so promote the allocation to DEFAULT and keep it:
                        // UpdateBuffer falls back to UpdateSubresource for a Static buffer, so
                        // CPU-side writes still land. Only MapBuffer becomes unavailable.
                        SPARK_LOG_WARN(Spark::LogCategory::Graphics,
                                       "D3D11Device::CreateBuffer: '%s' requested Storage (UAV) with Dynamic access — "
                                       "promoting to Static (DEFAULT) usage; MapBuffer is unavailable on it",
                                       effectiveDesc.debugName.c_str());
                        effectiveDesc.access = RHIBufferAccess::Static;
                    }
                    d3dDesc.BindFlags |= D3D11_BIND_UNORDERED_ACCESS;
                }
                if (effectiveDesc.usage & RHIBufferUsage::IndirectArgs)
                {
                    // D3D11 rejects a buffer carrying both of these misc flags; without the
                    // check the create fails with an opaque HRESULT.
                    if (d3dDesc.MiscFlags & D3D11_RESOURCE_MISC_BUFFER_STRUCTURED)
                    {
                        SPARK_LOG_ERROR(Spark::LogCategory::Graphics,
                                        "D3D11Device::CreateBuffer: '%s' combines Structured and IndirectArgs usage — "
                                        "D3D11 misc flags are mutually exclusive",
                                        effectiveDesc.debugName.c_str());
                        return nullptr;
                    }
                    d3dDesc.MiscFlags |= D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS;
                }

                switch (effectiveDesc.access)
                {
                case RHIBufferAccess::Static:
                    d3dDesc.Usage = D3D11_USAGE_DEFAULT;
                    break;
                case RHIBufferAccess::Dynamic:
                    d3dDesc.Usage = D3D11_USAGE_DYNAMIC;
                    d3dDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
                    break;
                case RHIBufferAccess::Staging:
                    d3dDesc.Usage = D3D11_USAGE_STAGING;
                    d3dDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ | D3D11_CPU_ACCESS_WRITE;
                    d3dDesc.BindFlags = 0;
                    break;
                case RHIBufferAccess::ReadBack:
                    d3dDesc.Usage = D3D11_USAGE_STAGING;
                    d3dDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
                    d3dDesc.BindFlags = 0;
                    break;
                }

                D3D11_SUBRESOURCE_DATA initData = {};
                initData.pSysMem = effectiveDesc.initialData;
                // CreateBuffer reads ByteWidth bytes, even when the caller supplied fewer.
                const bool keepShadow =
                    (effectiveDesc.usage & RHIBufferUsage::Constant) && effectiveDesc.access == RHIBufferAccess::Static;
                std::vector<uint8_t> padded;
                if (keepShadow || (desc.initialData && d3dDesc.ByteWidth > desc.size))
                {
                    padded.resize(d3dDesc.ByteWidth);
                    if (desc.initialData)
                    {
                        std::memcpy(padded.data(), desc.initialData, static_cast<size_t>(desc.size));
                        initData.pSysMem = padded.data();
                    }
                }

                ComPtr<ID3D11Buffer> buffer;
                HRESULT hr = m_device->CreateBuffer(&d3dDesc, effectiveDesc.initialData ? &initData : nullptr, &buffer);
                if (FAILED(hr))
                {
                    SPARK_LOG_ERROR(
                        Spark::LogCategory::Graphics,
                        "D3D11Device::CreateBuffer: '%s' failed (HRESULT 0x%08lX, bind 0x%04X, misc 0x%04X)",
                        effectiveDesc.debugName.c_str(), hr, d3dDesc.BindFlags, d3dDesc.MiscFlags);
                    return nullptr;
                }

                const UINT elementCount =
                    effectiveDesc.stride > 0 ? static_cast<UINT>(effectiveDesc.size / effectiveDesc.stride) : 0;

                ComPtr<ID3D11ShaderResourceView> srv;
                if ((d3dDesc.BindFlags & D3D11_BIND_SHADER_RESOURCE) && elementCount > 0)
                {
                    D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc = {};
                    srvDesc.Format = DXGI_FORMAT_UNKNOWN; // Structured buffers use the structure stride
                    srvDesc.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
                    srvDesc.Buffer.FirstElement = 0;
                    srvDesc.Buffer.NumElements = elementCount;
                    hr = m_device->CreateShaderResourceView(buffer.Get(), &srvDesc, &srv);
                    if (FAILED(hr))
                    {
                        SPARK_LOG_ERROR(Spark::LogCategory::Graphics,
                                        "D3D11Device::CreateBuffer: SRV creation failed for '%s' (HRESULT 0x%08lX)",
                                        effectiveDesc.debugName.c_str(), hr);
                        return nullptr;
                    }
                }

                ComPtr<ID3D11UnorderedAccessView> uav;
                if ((d3dDesc.BindFlags & D3D11_BIND_UNORDERED_ACCESS) && elementCount > 0)
                {
                    D3D11_UNORDERED_ACCESS_VIEW_DESC uavDesc = {};
                    uavDesc.Format = DXGI_FORMAT_UNKNOWN;
                    uavDesc.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
                    uavDesc.Buffer.FirstElement = 0;
                    uavDesc.Buffer.NumElements = elementCount;
                    hr = m_device->CreateUnorderedAccessView(buffer.Get(), &uavDesc, &uav);
                    if (FAILED(hr))
                    {
                        SPARK_LOG_ERROR(Spark::LogCategory::Graphics,
                                        "D3D11Device::CreateBuffer: UAV creation failed for '%s' (HRESULT 0x%08lX)",
                                        effectiveDesc.debugName.c_str(), hr);
                        return nullptr;
                    }
                }

                // effectiveDesc, not desc: a promoted Storage buffer must report Static so
                // MapBuffer refuses it and UpdateBuffer takes the UpdateSubresource path.
                auto result =
                    std::make_unique<D3D11Buffer>(effectiveDesc, std::move(buffer), std::move(srv), std::move(uav));
                if (keepShadow)
                {
                    result->m_constantData = std::move(padded);
                }
                return result;
            }

            namespace
            {
                /// @brief Typeless resource format a depth texture must use to also carry an SRV.
                /// Returns DXGI_FORMAT_UNKNOWN for non-depth formats.
                DXGI_FORMAT DepthTypelessFormat(DXGI_FORMAT depthFormat)
                {
                    switch (depthFormat)
                    {
                    case DXGI_FORMAT_D16_UNORM:
                        return DXGI_FORMAT_R16_TYPELESS;
                    case DXGI_FORMAT_D24_UNORM_S8_UINT:
                        return DXGI_FORMAT_R24G8_TYPELESS;
                    case DXGI_FORMAT_D32_FLOAT:
                        return DXGI_FORMAT_R32_TYPELESS;
                    default:
                        return DXGI_FORMAT_UNKNOWN;
                    }
                }

                /// @brief SRV format that reads the depth channel of a depth texture.
                DXGI_FORMAT DepthShaderResourceFormat(DXGI_FORMAT depthFormat)
                {
                    switch (depthFormat)
                    {
                    case DXGI_FORMAT_D16_UNORM:
                        return DXGI_FORMAT_R16_UNORM;
                    case DXGI_FORMAT_D24_UNORM_S8_UINT:
                        return DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
                    case DXGI_FORMAT_D32_FLOAT:
                        return DXGI_FORMAT_R32_FLOAT;
                    default:
                        return DXGI_FORMAT_UNKNOWN;
                    }
                }
            } // namespace

            std::unique_ptr<IRHITexture> D3D11Device::CreateTexture(const RHITextureDesc& desc)
            {
                if (desc.type != RHITextureType::Texture2D && desc.type != RHITextureType::Texture2DArray &&
                    desc.type != RHITextureType::Texture3D)
                {
                    SPARK_LOG_ERROR(Spark::LogCategory::Graphics,
                                    "D3D11Device::CreateTexture: '%s' requested texture type %d — the D3D11 backend "
                                    "only implements Texture2D/Texture2DArray/Texture3D",
                                    desc.debugName.c_str(), static_cast<int>(desc.type));
                    return nullptr;
                }

                const DXGI_FORMAT format = ConvertFormat(desc.format);
                if (format == DXGI_FORMAT_UNKNOWN)
                {
                    SPARK_LOG_ERROR(Spark::LogCategory::Graphics,
                                    "D3D11Device::CreateTexture: '%s' has an unsupported pixel format",
                                    desc.debugName.c_str());
                    return nullptr;
                }

                if (desc.type == RHITextureType::Texture3D)
                {
                    if (desc.width == 0 || desc.height == 0 || desc.depth == 0 ||
                        (desc.usage & RHITextureUsage::DepthStencil))
                    {
                        SPARK_LOG_ERROR(Spark::LogCategory::Graphics,
                                        "D3D11Device::CreateTexture: '%s' invalid Texture3D dimensions or usage",
                                        desc.debugName.c_str());
                        return nullptr;
                    }

                    D3D11_TEXTURE3D_DESC tex3dDesc = {};
                    tex3dDesc.Width = desc.width;
                    tex3dDesc.Height = desc.height;
                    tex3dDesc.Depth = desc.depth;
                    tex3dDesc.MipLevels = desc.mipLevels;
                    tex3dDesc.Format = format;
                    tex3dDesc.Usage = D3D11_USAGE_DEFAULT;

                    if (desc.usage & RHITextureUsage::ShaderResource)
                        tex3dDesc.BindFlags |= D3D11_BIND_SHADER_RESOURCE;
                    if (desc.usage & RHITextureUsage::RenderTarget)
                        tex3dDesc.BindFlags |= D3D11_BIND_RENDER_TARGET;
                    if (desc.usage & RHITextureUsage::UnorderedAccess)
                        tex3dDesc.BindFlags |= D3D11_BIND_UNORDERED_ACCESS;

                    ComPtr<ID3D11Texture3D> tex3d;
                    if (FAILED(m_device->CreateTexture3D(&tex3dDesc, nullptr, &tex3d)))
                        return nullptr;

                    ComPtr<ID3D11ShaderResourceView> srv3d;
                    if (desc.usage & RHITextureUsage::ShaderResource)
                    {
                        D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc = {};
                        srvDesc.Format = format;
                        srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE3D;
                        srvDesc.Texture3D.MostDetailedMip = 0;
                        srvDesc.Texture3D.MipLevels = desc.mipLevels;
                        if (FAILED(m_device->CreateShaderResourceView(tex3d.Get(), &srvDesc, &srv3d)))
                            return nullptr;
                    }

                    ComPtr<ID3D11RenderTargetView> rtv3d;
                    if (desc.usage & RHITextureUsage::RenderTarget)
                    {
                        D3D11_RENDER_TARGET_VIEW_DESC rtvDesc = {};
                        rtvDesc.Format = format;
                        rtvDesc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE3D;
                        rtvDesc.Texture3D.MipSlice = 0;
                        rtvDesc.Texture3D.FirstWSlice = 0;
                        rtvDesc.Texture3D.WSize = desc.depth;
                        if (FAILED(m_device->CreateRenderTargetView(tex3d.Get(), &rtvDesc, &rtv3d)))
                            return nullptr;
                    }

                    return std::make_unique<D3D11Texture>(desc, tex3d, std::move(srv3d), std::move(rtv3d), nullptr);
                }

                if (desc.sampleCount > 1)
                {
                    UINT qualityLevels = 0;
                    if (FAILED(m_device->CheckMultisampleQualityLevels(format, desc.sampleCount, &qualityLevels)) ||
                        qualityLevels == 0)
                    {
                        SPARK_LOG_ERROR(Spark::LogCategory::Graphics,
                                        "D3D11Device::CreateTexture: '%s' requested %u MSAA samples, unsupported for "
                                        "this format",
                                        desc.debugName.c_str(), desc.sampleCount);
                        return nullptr;
                    }
                }

                // A depth texture that is also sampled must be allocated typeless, with a
                // typed DSV and a typed SRV — D3D11 rejects an SRV on a DXGI_FORMAT_D* resource.
                const DXGI_FORMAT typelessFormat = DepthTypelessFormat(format);
                const bool depthReadback = typelessFormat != DXGI_FORMAT_UNKNOWN &&
                                           (desc.usage & RHITextureUsage::ShaderResource) &&
                                           (desc.usage & RHITextureUsage::DepthStencil);

                D3D11_TEXTURE2D_DESC texDesc = {};
                texDesc.Width = desc.width;
                texDesc.Height = desc.height;
                texDesc.MipLevels = desc.mipLevels;
                texDesc.ArraySize = desc.arraySize;
                texDesc.Format = depthReadback ? typelessFormat : format;
                texDesc.SampleDesc.Count = desc.sampleCount;
                texDesc.SampleDesc.Quality = 0;
                texDesc.Usage = D3D11_USAGE_DEFAULT;

                if (desc.usage & RHITextureUsage::ShaderResource)
                    texDesc.BindFlags |= D3D11_BIND_SHADER_RESOURCE;
                if (desc.usage & RHITextureUsage::RenderTarget)
                    texDesc.BindFlags |= D3D11_BIND_RENDER_TARGET;
                if (desc.usage & RHITextureUsage::DepthStencil)
                    texDesc.BindFlags |= D3D11_BIND_DEPTH_STENCIL;
                if (desc.usage & RHITextureUsage::UnorderedAccess)
                    texDesc.BindFlags |= D3D11_BIND_UNORDERED_ACCESS;

                ComPtr<ID3D11Texture2D> texture;
                HRESULT hr = m_device->CreateTexture2D(&texDesc, nullptr, &texture);
                if (FAILED(hr))
                    return nullptr;

                ComPtr<ID3D11ShaderResourceView> srv;
                if (desc.usage & RHITextureUsage::ShaderResource)
                {
                    D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc = {};
                    srvDesc.Format = depthReadback ? DepthShaderResourceFormat(format) : format;
                    if (desc.sampleCount > 1)
                    {
                        srvDesc.ViewDimension = desc.type == RHITextureType::Texture2DArray
                                                    ? D3D11_SRV_DIMENSION_TEXTURE2DMSARRAY
                                                    : D3D11_SRV_DIMENSION_TEXTURE2DMS;
                        if (srvDesc.ViewDimension == D3D11_SRV_DIMENSION_TEXTURE2DMSARRAY)
                            srvDesc.Texture2DMSArray.ArraySize = desc.arraySize;
                    }
                    else
                    {
                        srvDesc.ViewDimension = desc.type == RHITextureType::Texture2DArray
                                                    ? D3D11_SRV_DIMENSION_TEXTURE2DARRAY
                                                    : D3D11_SRV_DIMENSION_TEXTURE2D;
                        if (srvDesc.ViewDimension == D3D11_SRV_DIMENSION_TEXTURE2DARRAY)
                        {
                            srvDesc.Texture2DArray.MipLevels = desc.mipLevels;
                            srvDesc.Texture2DArray.ArraySize = desc.arraySize;
                        }
                        else
                        {
                            srvDesc.Texture2D.MipLevels = desc.mipLevels;
                        }
                    }
                    hr = m_device->CreateShaderResourceView(texture.Get(), &srvDesc, &srv);
                    if (FAILED(hr))
                        return nullptr;
                }

                ComPtr<ID3D11RenderTargetView> rtv;
                if (desc.usage & RHITextureUsage::RenderTarget)
                {
                    hr = m_device->CreateRenderTargetView(texture.Get(), nullptr, &rtv);
                    if (FAILED(hr))
                        return nullptr;
                }

                ComPtr<ID3D11DepthStencilView> dsv;
                if (desc.usage & RHITextureUsage::DepthStencil)
                {
                    D3D11_DEPTH_STENCIL_VIEW_DESC dsvDesc = {};
                    dsvDesc.Format = format;
                    if (desc.sampleCount > 1)
                    {
                        dsvDesc.ViewDimension = desc.type == RHITextureType::Texture2DArray
                                                    ? D3D11_DSV_DIMENSION_TEXTURE2DMSARRAY
                                                    : D3D11_DSV_DIMENSION_TEXTURE2DMS;
                        if (dsvDesc.ViewDimension == D3D11_DSV_DIMENSION_TEXTURE2DMSARRAY)
                            dsvDesc.Texture2DMSArray.ArraySize = desc.arraySize;
                    }
                    else
                    {
                        dsvDesc.ViewDimension = desc.type == RHITextureType::Texture2DArray
                                                    ? D3D11_DSV_DIMENSION_TEXTURE2DARRAY
                                                    : D3D11_DSV_DIMENSION_TEXTURE2D;
                        if (dsvDesc.ViewDimension == D3D11_DSV_DIMENSION_TEXTURE2DARRAY)
                        {
                            dsvDesc.Texture2DArray.MipSlice = 0;
                            dsvDesc.Texture2DArray.FirstArraySlice = 0;
                            dsvDesc.Texture2DArray.ArraySize = desc.arraySize;
                        }
                    }
                    hr = m_device->CreateDepthStencilView(texture.Get(), &dsvDesc, &dsv);
                    if (FAILED(hr))
                        return nullptr;
                }

                return std::make_unique<D3D11Texture>(desc, texture, std::move(srv), std::move(rtv), std::move(dsv));
            }

            std::unique_ptr<IRHITexture> D3D11Device::WrapNativeTexture(void* nativeHandle, const RHITextureDesc& desc)
            {
                if (!nativeHandle)
                    return nullptr;

                auto* texture = static_cast<ID3D11Texture2D*>(nativeHandle);
                ComPtr<ID3D11Resource> resource;
                HRESULT hr = texture->QueryInterface(IID_PPV_ARGS(&resource));
                if (FAILED(hr) || !resource)
                    return nullptr;

                ComPtr<ID3D11ShaderResourceView> srv;
                if (desc.usage & RHITextureUsage::ShaderResource)
                {
                    const DXGI_FORMAT format = ConvertFormat(desc.format);
                    // Depth resources are allocated typeless by the renderer; an SRV on
                    // them must use the R-typed view format, never DXGI_FORMAT_D*.
                    const DXGI_FORMAT depthSRVFormat = DepthShaderResourceFormat(format);

                    D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc = {};
                    srvDesc.Format = depthSRVFormat != DXGI_FORMAT_UNKNOWN ? depthSRVFormat : format;
                    const bool isArray = desc.type == RHITextureType::Texture2DArray;
                    if (desc.sampleCount > 1)
                    {
                        srvDesc.ViewDimension =
                            isArray ? D3D11_SRV_DIMENSION_TEXTURE2DMSARRAY : D3D11_SRV_DIMENSION_TEXTURE2DMS;
                        if (isArray)
                        {
                            srvDesc.Texture2DMSArray.FirstArraySlice = 0;
                            srvDesc.Texture2DMSArray.ArraySize = desc.arraySize;
                        }
                    }
                    else if (isArray)
                    {
                        srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
                        srvDesc.Texture2DArray.MostDetailedMip = 0;
                        srvDesc.Texture2DArray.MipLevels = desc.mipLevels;
                        srvDesc.Texture2DArray.FirstArraySlice = 0;
                        srvDesc.Texture2DArray.ArraySize = desc.arraySize;
                    }
                    else
                    {
                        srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
                        srvDesc.Texture2D.MostDetailedMip = 0;
                        srvDesc.Texture2D.MipLevels = desc.mipLevels;
                    }
                    HRESULT srvHr = m_device->CreateShaderResourceView(resource.Get(), &srvDesc, &srv);
                    if (FAILED(srvHr))
                    {
                        SPARK_LOG_ERROR(Spark::LogCategory::Graphics,
                                        "D3D11Device::WrapNativeTexture: SRV creation failed for '%s' "
                                        "(HRESULT 0x%08lX)",
                                        desc.debugName.c_str(), srvHr);
                        return nullptr;
                    }
                }

                ComPtr<ID3D11DepthStencilView> dsv;
                if (desc.usage & RHITextureUsage::DepthStencil)
                {
                    const DXGI_FORMAT format = ConvertFormat(desc.format);
                    D3D11_DEPTH_STENCIL_VIEW_DESC dsvDesc = {};
                    dsvDesc.Format = format;
                    const bool isArray = desc.type == RHITextureType::Texture2DArray;
                    if (desc.sampleCount > 1)
                    {
                        dsvDesc.ViewDimension =
                            isArray ? D3D11_DSV_DIMENSION_TEXTURE2DMSARRAY : D3D11_DSV_DIMENSION_TEXTURE2DMS;
                        if (isArray)
                        {
                            dsvDesc.Texture2DMSArray.FirstArraySlice = 0;
                            dsvDesc.Texture2DMSArray.ArraySize = desc.arraySize;
                        }
                    }
                    else if (isArray)
                    {
                        dsvDesc.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2DARRAY;
                        dsvDesc.Texture2DArray.MipSlice = 0;
                        dsvDesc.Texture2DArray.FirstArraySlice = 0;
                        dsvDesc.Texture2DArray.ArraySize = desc.arraySize;
                    }
                    else
                    {
                        dsvDesc.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
                        dsvDesc.Texture2D.MipSlice = 0;
                    }

                    const HRESULT dsvHr = m_device->CreateDepthStencilView(resource.Get(), &dsvDesc, &dsv);
                    if (FAILED(dsvHr))
                    {
                        SPARK_LOG_ERROR(Spark::LogCategory::Graphics,
                                        "D3D11Device::WrapNativeTexture: DSV creation failed for '%s' "
                                        "(HRESULT 0x%08lX)",
                                        desc.debugName.c_str(), dsvHr);
                        return nullptr;
                    }
                }

                // Honour RenderTarget usage like CreateTexture does. Handing back a wrapper
                // with a null RTV let SetRenderTargets bind nothing, so draws and clears to
                // the wrapped target were silently dropped and it kept its old contents.
                ComPtr<ID3D11RenderTargetView> rtv;
                if (desc.usage & RHITextureUsage::RenderTarget)
                {
                    D3D11_RENDER_TARGET_VIEW_DESC rtvDesc = {};
                    rtvDesc.Format = ConvertFormat(desc.format);
                    const bool isArray = desc.type == RHITextureType::Texture2DArray;
                    if (desc.sampleCount > 1)
                    {
                        rtvDesc.ViewDimension =
                            isArray ? D3D11_RTV_DIMENSION_TEXTURE2DMSARRAY : D3D11_RTV_DIMENSION_TEXTURE2DMS;
                        if (isArray)
                        {
                            rtvDesc.Texture2DMSArray.FirstArraySlice = 0;
                            rtvDesc.Texture2DMSArray.ArraySize = desc.arraySize;
                        }
                    }
                    else if (isArray)
                    {
                        rtvDesc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DARRAY;
                        rtvDesc.Texture2DArray.MipSlice = 0;
                        rtvDesc.Texture2DArray.FirstArraySlice = 0;
                        rtvDesc.Texture2DArray.ArraySize = desc.arraySize;
                    }
                    else
                    {
                        rtvDesc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
                        rtvDesc.Texture2D.MipSlice = 0;
                    }

                    const HRESULT rtvHr = m_device->CreateRenderTargetView(resource.Get(), &rtvDesc, &rtv);
                    if (FAILED(rtvHr))
                    {
                        SPARK_LOG_ERROR(Spark::LogCategory::Graphics,
                                        "D3D11Device::WrapNativeTexture: RTV creation failed for '%s' "
                                        "(HRESULT 0x%08lX)",
                                        desc.debugName.c_str(), rtvHr);
                        return nullptr;
                    }
                }

                return std::make_unique<D3D11Texture>(desc, resource, std::move(srv), std::move(rtv), std::move(dsv));
            }

            std::unique_ptr<IRHIShader> D3D11Device::CreateShader(const RHIShaderDesc& desc)
            {
                ComPtr<ID3DBlob> bytecodeBlob;
                ComPtr<ID3DBlob> errorBlob;

                // Compile from source if provided
                if (!desc.sourceCode.empty())
                {
                    const char* target = nullptr;
                    switch (desc.stage)
                    {
                    case RHIShaderStage::Vertex:
                        target = "vs_5_0";
                        break;
                    case RHIShaderStage::Pixel:
                        target = "ps_5_0";
                        break;
                    case RHIShaderStage::Geometry:
                        target = "gs_5_0";
                        break;
                    case RHIShaderStage::Hull:
                        target = "hs_5_0";
                        break;
                    case RHIShaderStage::Domain:
                        target = "ds_5_0";
                        break;
                    case RHIShaderStage::Compute:
                        target = "cs_5_0";
                        break;
                    default: // RT stages are not supported in D3D11
                        SPARK_LOG_ERROR(Spark::LogCategory::Graphics,
                                        "CreateShader (%s): stage %d has no D3D11 compile target",
                                        desc.debugName.c_str(), static_cast<int>(desc.stage));
                        return nullptr;
                    }

                    UINT flags = D3DCOMPILE_ENABLE_STRICTNESS | D3DCOMPILE_OPTIMIZATION_LEVEL3;

                    // D3D_COMPILE_STANDARD_FILE_INCLUDE resolves #include relative to the source name,
                    // and an empty name fails the whole compile with ERROR_INVALID_NAME and no error
                    // blob. Prefer the debug name, then the file the source came from.
                    const std::string& sourceName = !desc.debugName.empty()  ? desc.debugName
                                                    : !desc.filePath.empty() ? desc.filePath
                                                                             : kUnnamedShaderSource;
                    HRESULT hr = D3DCompile(desc.sourceCode.c_str(), desc.sourceCode.size(), sourceName.c_str(),
                                            nullptr, D3D_COMPILE_STANDARD_FILE_INCLUDE, desc.entryPoint.c_str(), target,
                                            flags, 0, &bytecodeBlob, &errorBlob);
                    if (FAILED(hr))
                    {
                        SPARK_LOG_ERROR(Spark::LogCategory::Graphics, "Shader compile failed (%s, hr=0x%08lX): %s",
                                        sourceName.c_str(), static_cast<unsigned long>(hr),
                                        errorBlob ? static_cast<const char*>(errorBlob->GetBufferPointer())
                                                  : "no compiler diagnostics");
                        return nullptr;
                    }
                }
                else if (desc.bytecode && desc.bytecodeSize > 0)
                {
                    HRESULT hr = D3DCreateBlob(desc.bytecodeSize, &bytecodeBlob);
                    if (FAILED(hr))
                    {
                        SPARK_LOG_ERROR(Spark::LogCategory::Graphics,
                                        "Shader bytecode blob allocation failed (%s, hr=0x%08lX)",
                                        desc.debugName.c_str(), static_cast<unsigned long>(hr));
                        return nullptr;
                    }
                    memcpy(bytecodeBlob->GetBufferPointer(), desc.bytecode, desc.bytecodeSize);
                }
                else
                {
                    SPARK_LOG_ERROR(Spark::LogCategory::Graphics,
                                    "CreateShader (%s): neither source nor bytecode given", desc.debugName.c_str());
                    return nullptr;
                }

                ComPtr<ID3D11DeviceChild> shaderObj;
                HRESULT hr = E_FAIL;

                switch (desc.stage)
                {
                case RHIShaderStage::Vertex:
                {
                    ComPtr<ID3D11VertexShader> vs;
                    hr = m_device->CreateVertexShader(bytecodeBlob->GetBufferPointer(), bytecodeBlob->GetBufferSize(),
                                                      nullptr, &vs);
                    if (SUCCEEDED(hr))
                        vs.As(&shaderObj);
                    break;
                }
                case RHIShaderStage::Pixel:
                {
                    ComPtr<ID3D11PixelShader> ps;
                    hr = m_device->CreatePixelShader(bytecodeBlob->GetBufferPointer(), bytecodeBlob->GetBufferSize(),
                                                     nullptr, &ps);
                    if (SUCCEEDED(hr))
                        ps.As(&shaderObj);
                    break;
                }
                case RHIShaderStage::Geometry:
                {
                    ComPtr<ID3D11GeometryShader> gs;
                    hr = m_device->CreateGeometryShader(bytecodeBlob->GetBufferPointer(), bytecodeBlob->GetBufferSize(),
                                                        nullptr, &gs);
                    if (SUCCEEDED(hr))
                        gs.As(&shaderObj);
                    break;
                }
                case RHIShaderStage::Hull:
                {
                    ComPtr<ID3D11HullShader> hs;
                    hr = m_device->CreateHullShader(bytecodeBlob->GetBufferPointer(), bytecodeBlob->GetBufferSize(),
                                                    nullptr, &hs);
                    if (SUCCEEDED(hr))
                        hs.As(&shaderObj);
                    break;
                }
                case RHIShaderStage::Domain:
                {
                    ComPtr<ID3D11DomainShader> ds;
                    hr = m_device->CreateDomainShader(bytecodeBlob->GetBufferPointer(), bytecodeBlob->GetBufferSize(),
                                                      nullptr, &ds);
                    if (SUCCEEDED(hr))
                        ds.As(&shaderObj);
                    break;
                }
                case RHIShaderStage::Compute:
                {
                    ComPtr<ID3D11ComputeShader> cs;
                    hr = m_device->CreateComputeShader(bytecodeBlob->GetBufferPointer(), bytecodeBlob->GetBufferSize(),
                                                       nullptr, &cs);
                    if (SUCCEEDED(hr))
                        cs.As(&shaderObj);
                    break;
                }
                default: // RT stages are not supported in D3D11
                    SPARK_LOG_ERROR(Spark::LogCategory::Graphics,
                                    "CreateShader (%s): stage %d has no D3D11 shader object", desc.debugName.c_str(),
                                    static_cast<int>(desc.stage));
                    return nullptr;
                }

                if (FAILED(hr) || !shaderObj)
                {
                    SPARK_LOG_ERROR(Spark::LogCategory::Graphics, "Shader object creation failed (%s, hr=0x%08lX)",
                                    desc.debugName.c_str(), static_cast<unsigned long>(hr));
                    return nullptr;
                }

                return std::make_unique<D3D11Shader>(desc, std::move(shaderObj), std::move(bytecodeBlob));
            }

            std::unique_ptr<IRHISampler> D3D11Device::CreateSampler(const RHISamplerDesc& desc)
            {
                D3D11_SAMPLER_DESC d3dDesc = {};
                d3dDesc.Filter = ConvertFilter(desc);
                d3dDesc.AddressU = ConvertAddressMode(desc.addressU);
                d3dDesc.AddressV = ConvertAddressMode(desc.addressV);
                d3dDesc.AddressW = ConvertAddressMode(desc.addressW);
                d3dDesc.MipLODBias = desc.mipLodBias;
                d3dDesc.MaxAnisotropy = desc.maxAnisotropy;
                d3dDesc.ComparisonFunc = ConvertCompareOp(desc.compareOp);
                memcpy(d3dDesc.BorderColor, desc.borderColor, sizeof(float) * 4);
                d3dDesc.MinLOD = desc.minLod;
                d3dDesc.MaxLOD = desc.maxLod;

                ComPtr<ID3D11SamplerState> sampler;
                HRESULT hr = m_device->CreateSamplerState(&d3dDesc, &sampler);
                if (FAILED(hr))
                    return nullptr;

                return std::make_unique<D3D11Sampler>(desc, std::move(sampler));
            }

            std::unique_ptr<IRHIPipelineState> D3D11Device::CreatePipelineState(const RHIPipelineStateDesc& desc,
                                                                                IRHIShader* vertexShader,
                                                                                IRHIShader* pixelShader)
            {
                if (!m_device || !IsValidPipelineInput(desc, D3D11_IA_VERTEX_INPUT_STRUCTURE_ELEMENT_COUNT,
                                                       D3D11_IA_VERTEX_INPUT_RESOURCE_SLOT_COUNT, true))
                {
                    return nullptr;
                }
                auto* d3dVS = static_cast<D3D11Shader*>(vertexShader);
                auto* d3dPS = static_cast<D3D11Shader*>(pixelShader);

                // Create input layout
                std::vector<D3D11_INPUT_ELEMENT_DESC> elements;
                for (const auto& elem : desc.inputLayout.elements)
                {
                    D3D11_INPUT_ELEMENT_DESC d3dElem = {};
                    d3dElem.SemanticName = elem.semanticName.c_str();
                    d3dElem.SemanticIndex = elem.semanticIndex;
                    d3dElem.Format = ConvertVertexFormat(elem.format);
                    d3dElem.InputSlot = elem.inputSlot;
                    d3dElem.AlignedByteOffset = elem.byteOffset;
                    d3dElem.InputSlotClass =
                        elem.perInstance ? D3D11_INPUT_PER_INSTANCE_DATA : D3D11_INPUT_PER_VERTEX_DATA;
                    d3dElem.InstanceDataStepRate = elem.instanceStepRate;
                    elements.push_back(d3dElem);
                }

                ComPtr<ID3D11InputLayout> inputLayout;
                if (!elements.empty() && d3dVS)
                {
                    HRESULT hr =
                        m_device->CreateInputLayout(elements.data(), static_cast<UINT>(elements.size()),
                                                    d3dVS->GetBytecode(), d3dVS->GetBytecodeSize(), &inputLayout);
                    if (FAILED(hr))
                        return nullptr;
                }

                // Create rasterizer state
                D3D11_RASTERIZER_DESC rasterDesc = {};
                rasterDesc.FillMode =
                    (desc.rasterizer.fillMode == RHIFillMode::Wireframe) ? D3D11_FILL_WIREFRAME : D3D11_FILL_SOLID;
                rasterDesc.CullMode = (desc.rasterizer.cullMode == RHICullMode::None)    ? D3D11_CULL_NONE
                                      : (desc.rasterizer.cullMode == RHICullMode::Front) ? D3D11_CULL_FRONT
                                                                                         : D3D11_CULL_BACK;
                rasterDesc.FrontCounterClockwise = desc.rasterizer.frontCounterClockwise;
                rasterDesc.DepthBias = desc.rasterizer.depthBias;
                rasterDesc.DepthBiasClamp = desc.rasterizer.depthBiasClamp;
                rasterDesc.SlopeScaledDepthBias = desc.rasterizer.slopeScaledDepthBias;
                rasterDesc.DepthClipEnable = desc.rasterizer.depthClipEnable;
                rasterDesc.ScissorEnable = desc.rasterizer.scissorEnable;
                rasterDesc.MultisampleEnable = desc.rasterizer.multisampleEnable;
                rasterDesc.AntialiasedLineEnable = desc.rasterizer.antialiasedLineEnable;

                ComPtr<ID3D11RasterizerState> rasterizerState;
                HRESULT hr = m_device->CreateRasterizerState(&rasterDesc, &rasterizerState);
                if (FAILED(hr))
                    return nullptr;

                // Create depth stencil state
                D3D11_DEPTH_STENCIL_DESC dsDesc = {};
                dsDesc.DepthEnable = desc.depthStencil.depthEnable;
                dsDesc.DepthWriteMask =
                    desc.depthStencil.depthWrite ? D3D11_DEPTH_WRITE_MASK_ALL : D3D11_DEPTH_WRITE_MASK_ZERO;
                dsDesc.DepthFunc = ConvertCompareOp(desc.depthStencil.depthFunc);
                dsDesc.StencilEnable = desc.depthStencil.stencilEnable;
                dsDesc.StencilReadMask = desc.depthStencil.stencilReadMask;
                dsDesc.StencilWriteMask = desc.depthStencil.stencilWriteMask;

                dsDesc.FrontFace.StencilFailOp = ConvertStencilOp(desc.depthStencil.frontFace.stencilFail);
                dsDesc.FrontFace.StencilDepthFailOp = ConvertStencilOp(desc.depthStencil.frontFace.stencilDepthFail);
                dsDesc.FrontFace.StencilPassOp = ConvertStencilOp(desc.depthStencil.frontFace.stencilPass);
                dsDesc.FrontFace.StencilFunc = ConvertCompareOp(desc.depthStencil.frontFace.stencilFunc);

                dsDesc.BackFace.StencilFailOp = ConvertStencilOp(desc.depthStencil.backFace.stencilFail);
                dsDesc.BackFace.StencilDepthFailOp = ConvertStencilOp(desc.depthStencil.backFace.stencilDepthFail);
                dsDesc.BackFace.StencilPassOp = ConvertStencilOp(desc.depthStencil.backFace.stencilPass);
                dsDesc.BackFace.StencilFunc = ConvertCompareOp(desc.depthStencil.backFace.stencilFunc);

                ComPtr<ID3D11DepthStencilState> depthStencilState;
                hr = m_device->CreateDepthStencilState(&dsDesc, &depthStencilState);
                if (FAILED(hr))
                    return nullptr;

                // Create blend state
                D3D11_BLEND_DESC blendDesc = {};
                blendDesc.AlphaToCoverageEnable = desc.blend.alphaToCoverageEnable;
                blendDesc.IndependentBlendEnable = desc.blend.independentBlendEnable;

                for (int i = 0; i < 8; ++i)
                {
                    blendDesc.RenderTarget[i].BlendEnable = desc.blend.renderTargets[i].blendEnable;
                    blendDesc.RenderTarget[i].SrcBlend = ConvertBlendFactor(desc.blend.renderTargets[i].srcBlend);
                    blendDesc.RenderTarget[i].DestBlend = ConvertBlendFactor(desc.blend.renderTargets[i].dstBlend);
                    blendDesc.RenderTarget[i].BlendOp = ConvertBlendOp(desc.blend.renderTargets[i].blendOp);
                    blendDesc.RenderTarget[i].SrcBlendAlpha =
                        ConvertBlendFactor(desc.blend.renderTargets[i].srcBlendAlpha);
                    blendDesc.RenderTarget[i].DestBlendAlpha =
                        ConvertBlendFactor(desc.blend.renderTargets[i].dstBlendAlpha);
                    blendDesc.RenderTarget[i].BlendOpAlpha = ConvertBlendOp(desc.blend.renderTargets[i].blendOpAlpha);
                    blendDesc.RenderTarget[i].RenderTargetWriteMask = desc.blend.renderTargets[i].writeMask;
                }

                ComPtr<ID3D11BlendState> blendState;
                hr = m_device->CreateBlendState(&blendDesc, &blendState);
                if (FAILED(hr))
                    return nullptr;

                return std::make_unique<D3D11PipelineState>(desc, std::move(inputLayout), std::move(rasterizerState),
                                                            std::move(depthStencilState), std::move(blendState), d3dVS,
                                                            d3dPS);
            }

            void* D3D11Device::MapBuffer(IRHIBuffer* buffer)
            {
                if (!buffer || !buffer->GetSize() || !m_immediateContext)
                {
                    return nullptr;
                }
                auto* d3dBuf = static_cast<D3D11Buffer*>(buffer);
                if (!d3dBuf->GetD3D11Buffer())
                {
                    return nullptr;
                }

                // The map type must match how the buffer was created. A ReadBack/Staging
                // buffer has CPU read access and D3D11 rejects a WRITE_DISCARD map on it.
                D3D11_MAP mapType{};
                switch (d3dBuf->GetDesc().access)
                {
                case RHIBufferAccess::Dynamic:
                    mapType = D3D11_MAP_WRITE_DISCARD;
                    break;
                case RHIBufferAccess::ReadBack:
                    mapType = D3D11_MAP_READ;
                    break;
                case RHIBufferAccess::Staging:
                    mapType = D3D11_MAP_READ_WRITE;
                    break;
                default:
                    // Static/Default buffers are GPU-only and cannot be mapped.
                    return nullptr;
                }

                D3D11_MAPPED_SUBRESOURCE mapped{};
                const HRESULT hr = m_immediateContext->Map(d3dBuf->GetD3D11Buffer(), 0, mapType, 0, &mapped);
                if (FAILED(hr) || !mapped.pData)
                {
                    return nullptr;
                }
                if (mapType == D3D11_MAP_WRITE_DISCARD && (d3dBuf->GetDesc().usage & RHIBufferUsage::Constant))
                {
                    const auto size = d3dBuf->GetSize();
                    const auto width = D3D::ConstantBufferWidth(size, 16);
                    if (width > size)
                    {
                        std::memset(static_cast<uint8_t*>(mapped.pData) + size, 0, static_cast<size_t>(width - size));
                    }
                }
                return mapped.pData;
            }

            void D3D11Device::UnmapBuffer(IRHIBuffer* buffer)
            {
                if (!buffer || !m_immediateContext)
                {
                    return;
                }
                auto* d3dBuf = static_cast<D3D11Buffer*>(buffer);
                if (!d3dBuf->GetD3D11Buffer())
                {
                    return;
                }
                m_immediateContext->Unmap(d3dBuf->GetD3D11Buffer(), 0);
            }

            void D3D11Device::UpdateBuffer(IRHIBuffer* buffer, const void* data, size_t size, size_t offset)
            {
                auto* d3dBuf = static_cast<D3D11Buffer*>(buffer);
                if (!d3dBuf || !d3dBuf->IsValid() || !m_immediateContext || !data || !size ||
                    d3dBuf->GetDesc().access == RHIBufferAccess::ReadBack)
                {
                    return;
                }
                // Check the logical size, never the extra bytes reserved for alignment.
                const uint64_t bufferSize = d3dBuf->GetSize();
                if (!IsBufferRangeValid(bufferSize, offset, size) || bufferSize > UINT_MAX)
                {
                    SPARK_LOG_EVERY_SECONDS(Spark::LogLevel::Error, Spark::LogCategory::Graphics, 5,
                                            "D3D11Device::UpdateBuffer: range [%llu, +%llu) outside '%s' (%llu bytes) "
                                            "- update dropped",
                                            static_cast<unsigned long long>(offset),
                                            static_cast<unsigned long long>(size), d3dBuf->GetDebugName().c_str(),
                                            static_cast<unsigned long long>(bufferSize));
                    return;
                }

                if (d3dBuf->GetDesc().access == RHIBufferAccess::Dynamic ||
                    d3dBuf->GetDesc().access == RHIBufferAccess::Staging)
                {
                    void* mapped = MapBuffer(buffer);
                    if (mapped)
                    {
                        memcpy(static_cast<uint8_t*>(mapped) + offset, data, size);
                        UnmapBuffer(buffer);
                    }
                }
                else if (d3dBuf->GetDesc().usage & RHIBufferUsage::Constant)
                {
                    // D3D11 forbids a box for constant buffers. Supply every byte, including padding.
                    auto& bytes = d3dBuf->m_constantData;
                    if (bytes.size() < bufferSize)
                    {
                        return;
                    }
                    std::memcpy(bytes.data() + offset, data, size);
                    m_immediateContext->UpdateSubresource(d3dBuf->GetD3D11Buffer(), 0, nullptr, bytes.data(), 0, 0);
                }
                else
                {
                    // A null D3D11_BOX updates the whole resource and ignores size/offset.
                    // For a partial update, describe the exact byte range to write.
                    if (offset != 0 || size < bufferSize)
                    {
                        D3D11_BOX box = {};
                        box.left = static_cast<UINT>(offset);
                        box.right = static_cast<UINT>(offset + size);
                        box.top = 0;
                        box.bottom = 1;
                        box.front = 0;
                        box.back = 1;
                        m_immediateContext->UpdateSubresource(d3dBuf->GetD3D11Buffer(), 0, &box, data, 0, 0);
                    }
                    else
                    {
                        m_immediateContext->UpdateSubresource(d3dBuf->GetD3D11Buffer(), 0, nullptr, data, 0, 0);
                    }
                }
            }

            void D3D11Device::UpdateTexture(IRHITexture* texture, const void* data, uint32_t mipLevel,
                                            uint32_t arraySlice)
            {
                if (!texture || !data || !m_immediateContext)
                    return;
                auto* d3dTex = static_cast<D3D11Texture*>(texture);
                const auto& desc = d3dTex->GetDesc();
                const auto layout = GetTextureUploadLayout(desc, mipLevel);
                const auto planeBytes = layout.ByteSize();
                if (!planeBytes || planeBytes > UINT32_MAX || desc.sampleCount != 1 ||
                    (desc.usage & RHITextureUsage::DepthStencil))
                {
                    return;
                }
                const bool volume = desc.type == RHITextureType::Texture3D;
                if (!volume && (arraySlice >= desc.arraySize || arraySlice > (UINT32_MAX - mipLevel) / desc.mipLevels))
                {
                    return;
                }
                D3D11_BOX slice = {};
                const bool onePlane = volume && arraySlice != ALL_DEPTH_SLICES;
                if (onePlane)
                {
                    if (arraySlice >= std::max(1u, desc.depth >> mipLevel))
                    {
                        return;
                    }
                    slice = {0, 0, arraySlice, layout.width, layout.height, arraySlice + 1};
                }
                const uint32_t subresource = D3D11CalcSubresource(mipLevel, volume ? 0 : arraySlice, desc.mipLevels);
                const auto pitch = static_cast<UINT>(layout.rowBytes);
                m_immediateContext->UpdateSubresource(d3dTex->GetD3D11Resource(), subresource,
                                                      onePlane ? &slice : nullptr, data, pitch,
                                                      static_cast<UINT>(planeBytes));
            }

            IRHICommandList* D3D11Device::GetImmediateCommandList()
            {
                return m_immediateCommandList.get();
            }

            std::unique_ptr<IRHICommandList> D3D11Device::CreateDeferredCommandList()
            {
                if (!m_device)
                    return nullptr;

                ComPtr<ID3D11DeviceContext> deferredContext;
                HRESULT hr = m_device->CreateDeferredContext(0, &deferredContext);
                if (FAILED(hr))
                {
                    SPARK_LOG_ERROR(Spark::LogCategory::Graphics,
                                    "D3D11Device::CreateDeferredCommandList: CreateDeferredContext failed "
                                    "(HRESULT 0x%08lX)",
                                    hr);
                    return nullptr;
                }
                // The command list owns the deferred context — a raw pointer here would
                // dangle as soon as this local ComPtr released the last reference.
                return std::make_unique<D3D11CommandList>(std::move(deferredContext));
            }

            void D3D11Device::ExecuteCommandList(IRHICommandList* commandList)
            {
                if (!commandList || !m_immediateContext)
                    return;

                auto* d3dList = static_cast<D3D11CommandList*>(commandList);
                if (d3dList->IsImmediate())
                    return; // Immediate work has already been submitted.

                ID3D11CommandList* recorded = d3dList->GetRecordedCommandList();
                if (!recorded)
                {
                    SPARK_LOG_WARN(Spark::LogCategory::Graphics,
                                   "D3D11Device::ExecuteCommandList: deferred list has no recorded commands — "
                                   "call End() before executing");
                    return;
                }

                // RestoreContextState = TRUE. The Windows renderer draws directly on the
                // immediate context and keeps its shaders, input layout, constant buffers
                // and render targets bound across a frame; replaying a deferred list with
                // FALSE clears all of that, so a mid-frame execute would silently blank
                // the following draws. The save/restore costs a little per execute and
                // buys back the contract every caller assumes.
                m_immediateContext->ExecuteCommandList(recorded, TRUE);
                d3dList->ReleaseRecordedCommandList();
            }

            void D3D11Device::BeginFrame()
            {
                ResetStatistics();
                if (m_immediateCommandList)
                {
                    m_immediateCommandList->InvalidateStateCache();
                }
                // Phase Z Theme 3B: pump the transient allocator each frame.
                m_transientBuffers.BeginFrame(this);
            }
            void D3D11Device::EndFrame()
            {
                // Phase Z Theme 3B: release the frame's transient mapping.
                m_transientBuffers.EndFrame(this);
            }
            void D3D11Device::WaitForIdle()
            {
                if (!m_device || !m_immediateContext)
                {
                    return;
                }

                const D3D11_QUERY_DESC desc{D3D11_QUERY_EVENT, 0};
                ComPtr<ID3D11Query> query;
                if (FAILED(m_device->CreateQuery(&desc, query.GetAddressOf())))
                {
                    SPARK_LOG_WARN(Spark::LogCategory::Graphics, "D3D11 idle query unavailable, flushing only");
                    m_immediateContext->Flush();
                    return;
                }

                m_immediateContext->End(query.Get());
                m_immediateContext->Flush();
                const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
                for (unsigned poll = 0; std::chrono::steady_clock::now() < deadline; ++poll)
                {
                    BOOL completed = FALSE;
                    const HRESULT hr = m_immediateContext->GetData(query.Get(), &completed, sizeof(completed),
                                                                   D3D11_ASYNC_GETDATA_DONOTFLUSH);
                    if (hr == S_OK && completed != FALSE)
                    {
                        return;
                    }
                    if (FAILED(hr))
                    {
                        SPARK_LOG_WARN(Spark::LogCategory::Graphics, "D3D11 idle query failed (0x%08lX)",
                                       static_cast<unsigned long>(hr));
                        return;
                    }
                    if (poll >= 32)
                    {
                        std::this_thread::yield();
                    }
                }
                SPARK_LOG_WARN(Spark::LogCategory::Graphics, "D3D11 GPU idle wait timed out after 2000 ms");
            }

            std::string D3D11Device::GetDeviceInfo() const
            {
                std::string info = "=== D3D11 Device Info ===\n";
                info += "Device: " + m_capabilities.deviceName + "\n";
                info += "API: " + m_capabilities.apiVersion + "\n";
                if (m_isSoftwareDevice)
                    info += "Type: Software (WARP)\n";
                info += "VRAM: " + std::to_string(m_capabilities.dedicatedVideoMemory / (1024 * 1024)) + " MB\n";
                info += "Max Texture Size: " + std::to_string(m_capabilities.maxTextureSize) + "\n";
                info += "Compute Shaders: " + std::string(m_capabilities.computeShaderSupport ? "Yes" : "No") + "\n";
                info += "Tessellation: " + std::string(m_capabilities.tessellationSupport ? "Yes" : "No") + "\n";
                return info;
            }

            // ============================================================================
            // FORMAT CONVERSION HELPERS
            // ============================================================================

            DXGI_FORMAT D3D11Device::ConvertFormat(PixelFormat format) const
            {
                switch (format)
                {
                case PixelFormat::R8_UNORM:
                    return DXGI_FORMAT_R8_UNORM;
                case PixelFormat::R8G8_UNORM:
                    return DXGI_FORMAT_R8G8_UNORM;
                case PixelFormat::R8G8B8A8_UNORM:
                    return DXGI_FORMAT_R8G8B8A8_UNORM;
                case PixelFormat::R8G8B8A8_UNORM_SRGB:
                    return DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
                case PixelFormat::B8G8R8A8_UNORM:
                    return DXGI_FORMAT_B8G8R8A8_UNORM;
                case PixelFormat::R10G10B10A2_UNORM:
                    return DXGI_FORMAT_R10G10B10A2_UNORM;
                case PixelFormat::R11G11B10_FLOAT:
                    return DXGI_FORMAT_R11G11B10_FLOAT;
                case PixelFormat::R16_FLOAT:
                    return DXGI_FORMAT_R16_FLOAT;
                case PixelFormat::R16G16_FLOAT:
                    return DXGI_FORMAT_R16G16_FLOAT;
                case PixelFormat::R16G16B16A16_FLOAT:
                    return DXGI_FORMAT_R16G16B16A16_FLOAT;
                case PixelFormat::R32_FLOAT:
                    return DXGI_FORMAT_R32_FLOAT;
                case PixelFormat::R32G32_FLOAT:
                    return DXGI_FORMAT_R32G32_FLOAT;
                case PixelFormat::R32G32B32_FLOAT:
                    return DXGI_FORMAT_R32G32B32_FLOAT;
                case PixelFormat::R32G32B32A32_FLOAT:
                    return DXGI_FORMAT_R32G32B32A32_FLOAT;
                case PixelFormat::BC1_UNORM:
                    return DXGI_FORMAT_BC1_UNORM;
                case PixelFormat::BC3_UNORM:
                    return DXGI_FORMAT_BC3_UNORM;
                case PixelFormat::BC5_UNORM:
                    return DXGI_FORMAT_BC5_UNORM;
                case PixelFormat::BC6H_UF16:
                    return DXGI_FORMAT_BC6H_UF16;
                case PixelFormat::BC7_UNORM:
                    return DXGI_FORMAT_BC7_UNORM;
                case PixelFormat::D16_UNORM:
                    return DXGI_FORMAT_D16_UNORM;
                case PixelFormat::D24_UNORM_S8_UINT:
                    return DXGI_FORMAT_D24_UNORM_S8_UINT;
                case PixelFormat::D32_FLOAT:
                    return DXGI_FORMAT_D32_FLOAT;
                default:
                    return DXGI_FORMAT_UNKNOWN;
                }
            }

            D3D11_FILTER D3D11Device::ConvertFilter(const RHISamplerDesc& desc) const
            {
                if (desc.minFilter == RHIFilterMode::Anisotropic || desc.magFilter == RHIFilterMode::Anisotropic)
                    return D3D11_FILTER_ANISOTROPIC;
                if (desc.minFilter == RHIFilterMode::Linear && desc.magFilter == RHIFilterMode::Linear)
                    return D3D11_FILTER_MIN_MAG_MIP_LINEAR;
                if (desc.minFilter == RHIFilterMode::Nearest && desc.magFilter == RHIFilterMode::Nearest)
                    return D3D11_FILTER_MIN_MAG_MIP_POINT;
                return D3D11_FILTER_MIN_MAG_MIP_LINEAR;
            }

            D3D11_TEXTURE_ADDRESS_MODE D3D11Device::ConvertAddressMode(RHIAddressMode mode) const
            {
                switch (mode)
                {
                case RHIAddressMode::Wrap:
                    return D3D11_TEXTURE_ADDRESS_WRAP;
                case RHIAddressMode::Clamp:
                    return D3D11_TEXTURE_ADDRESS_CLAMP;
                case RHIAddressMode::Mirror:
                    return D3D11_TEXTURE_ADDRESS_MIRROR;
                case RHIAddressMode::Border:
                    return D3D11_TEXTURE_ADDRESS_BORDER;
                case RHIAddressMode::MirrorOnce:
                    return D3D11_TEXTURE_ADDRESS_MIRROR_ONCE;
                default:
                    return D3D11_TEXTURE_ADDRESS_WRAP;
                }
            }

            D3D11_COMPARISON_FUNC D3D11Device::ConvertCompareOp(RHICompareOp op) const
            {
                switch (op)
                {
                case RHICompareOp::Never:
                    return D3D11_COMPARISON_NEVER;
                case RHICompareOp::Less:
                    return D3D11_COMPARISON_LESS;
                case RHICompareOp::Equal:
                    return D3D11_COMPARISON_EQUAL;
                case RHICompareOp::LessEqual:
                    return D3D11_COMPARISON_LESS_EQUAL;
                case RHICompareOp::Greater:
                    return D3D11_COMPARISON_GREATER;
                case RHICompareOp::NotEqual:
                    return D3D11_COMPARISON_NOT_EQUAL;
                case RHICompareOp::GreaterEqual:
                    return D3D11_COMPARISON_GREATER_EQUAL;
                case RHICompareOp::Always:
                    return D3D11_COMPARISON_ALWAYS;
                default:
                    return D3D11_COMPARISON_LESS;
                }
            }

            D3D11_STENCIL_OP D3D11Device::ConvertStencilOp(RHIStencilOp op) const
            {
                switch (op)
                {
                case RHIStencilOp::Keep:
                    return D3D11_STENCIL_OP_KEEP;
                case RHIStencilOp::Zero:
                    return D3D11_STENCIL_OP_ZERO;
                case RHIStencilOp::Replace:
                    return D3D11_STENCIL_OP_REPLACE;
                case RHIStencilOp::IncrSat:
                    return D3D11_STENCIL_OP_INCR_SAT;
                case RHIStencilOp::DecrSat:
                    return D3D11_STENCIL_OP_DECR_SAT;
                case RHIStencilOp::Invert:
                    return D3D11_STENCIL_OP_INVERT;
                case RHIStencilOp::IncrWrap:
                    return D3D11_STENCIL_OP_INCR;
                case RHIStencilOp::DecrWrap:
                    return D3D11_STENCIL_OP_DECR;
                default:
                    return D3D11_STENCIL_OP_KEEP;
                }
            }

            D3D11_BLEND D3D11Device::ConvertBlendFactor(RHIBlendFactor factor) const
            {
                switch (factor)
                {
                case RHIBlendFactor::Zero:
                    return D3D11_BLEND_ZERO;
                case RHIBlendFactor::One:
                    return D3D11_BLEND_ONE;
                case RHIBlendFactor::SrcColor:
                    return D3D11_BLEND_SRC_COLOR;
                case RHIBlendFactor::InvSrcColor:
                    return D3D11_BLEND_INV_SRC_COLOR;
                case RHIBlendFactor::SrcAlpha:
                    return D3D11_BLEND_SRC_ALPHA;
                case RHIBlendFactor::InvSrcAlpha:
                    return D3D11_BLEND_INV_SRC_ALPHA;
                case RHIBlendFactor::DstAlpha:
                    return D3D11_BLEND_DEST_ALPHA;
                case RHIBlendFactor::InvDstAlpha:
                    return D3D11_BLEND_INV_DEST_ALPHA;
                case RHIBlendFactor::DstColor:
                    return D3D11_BLEND_DEST_COLOR;
                case RHIBlendFactor::InvDstColor:
                    return D3D11_BLEND_INV_DEST_COLOR;
                default:
                    return D3D11_BLEND_ZERO;
                }
            }

            D3D11_BLEND_OP D3D11Device::ConvertBlendOp(RHIBlendOp op) const
            {
                switch (op)
                {
                case RHIBlendOp::Add:
                    return D3D11_BLEND_OP_ADD;
                case RHIBlendOp::Subtract:
                    return D3D11_BLEND_OP_SUBTRACT;
                case RHIBlendOp::RevSubtract:
                    return D3D11_BLEND_OP_REV_SUBTRACT;
                case RHIBlendOp::Min:
                    return D3D11_BLEND_OP_MIN;
                case RHIBlendOp::Max:
                    return D3D11_BLEND_OP_MAX;
                default:
                    return D3D11_BLEND_OP_ADD;
                }
            }

            DXGI_FORMAT D3D11Device::ConvertVertexFormat(RHIVertexFormat format) const
            {
                switch (format)
                {
                case RHIVertexFormat::Float1:
                    return DXGI_FORMAT_R32_FLOAT;
                case RHIVertexFormat::Float2:
                    return DXGI_FORMAT_R32G32_FLOAT;
                case RHIVertexFormat::Float3:
                    return DXGI_FORMAT_R32G32B32_FLOAT;
                case RHIVertexFormat::Float4:
                    return DXGI_FORMAT_R32G32B32A32_FLOAT;
                case RHIVertexFormat::Int1:
                    return DXGI_FORMAT_R32_SINT;
                case RHIVertexFormat::Int2:
                    return DXGI_FORMAT_R32G32_SINT;
                case RHIVertexFormat::Int3:
                    return DXGI_FORMAT_R32G32B32_SINT;
                case RHIVertexFormat::Int4:
                    return DXGI_FORMAT_R32G32B32A32_SINT;
                case RHIVertexFormat::UInt1:
                    return DXGI_FORMAT_R32_UINT;
                case RHIVertexFormat::UInt2:
                    return DXGI_FORMAT_R32G32_UINT;
                case RHIVertexFormat::UInt3:
                    return DXGI_FORMAT_R32G32B32_UINT;
                case RHIVertexFormat::UInt4:
                    return DXGI_FORMAT_R32G32B32A32_UINT;
                case RHIVertexFormat::UNorm8x4:
                    return DXGI_FORMAT_R8G8B8A8_UNORM;
                case RHIVertexFormat::SNorm8x4:
                    return DXGI_FORMAT_R8G8B8A8_SNORM;
                default:
                    return DXGI_FORMAT_UNKNOWN;
                }
            }

        } // namespace D3D11
    } // namespace RHI
} // namespace Spark

#endif // SPARK_PLATFORM_WINDOWS
