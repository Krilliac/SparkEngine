/**
 * @file D3D12CommandList.cpp
 * @brief D3D12SwapChain and D3D12CommandList implementations
 *
 * Split from D3D12Device.cpp for maintainability.
 */

#ifdef _WIN32

#include "D3D12Device.h"
#include "../RHIFormatUtils.h"
#include "../D3D11/D3DValidation.h"
#include "../../../Utils/LogMacros.h"
#include "../../../Utils/Validate.h"

#include <algorithm>

namespace Spark
{
    namespace RHI
    {
        namespace D3D12
        {

            // ============================================================================
            // D3D12 SWAP CHAIN
            // ============================================================================

            DXGI_FORMAT ResolveD3D12SwapChainBufferFormat(PixelFormat format)
            {
                // Flip-model buffers must be linear even for an sRGB render target.
                switch (format)
                {
                case PixelFormat::B8G8R8A8_UNORM:
                case PixelFormat::B8G8R8A8_UNORM_SRGB:
                    return DXGI_FORMAT_B8G8R8A8_UNORM;
                case PixelFormat::R16G16B16A16_FLOAT:
                    return DXGI_FORMAT_R16G16B16A16_FLOAT;
                case PixelFormat::R10G10B10A2_UNORM:
                    return DXGI_FORMAT_R10G10B10A2_UNORM;
                default:
                    return DXGI_FORMAT_R8G8B8A8_UNORM;
                }
            }

            DXGI_FORMAT ResolveD3D12SwapChainRtvFormat(PixelFormat format)
            {
                switch (format)
                {
                case PixelFormat::R8G8B8A8_UNORM_SRGB:
                    return DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
                case PixelFormat::B8G8R8A8_UNORM_SRGB:
                    return DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
                default:
                    return ResolveD3D12SwapChainBufferFormat(format);
                }
            }

            D3D12SwapChain::D3D12SwapChain(ID3D12Device* device, ID3D12CommandQueue* commandQueue,
                                           IDXGIFactory4* dxgiFactory, DescriptorHeapAllocator* rtvAllocator,
                                           const RHISwapChainDesc& desc)
                : m_desc(desc), m_device(device), m_commandQueue(commandQueue), m_rtvAllocator(rtvAllocator)
            {
                m_desc.bufferCount = std::clamp(desc.bufferCount, 2u, MAX_BACK_BUFFER_COUNT);
                ComPtr<IDXGIFactory5> factory5;
                BOOL allowTearing = FALSE;
                m_allowTearing = SUCCEEDED(dxgiFactory->QueryInterface(IID_PPV_ARGS(&factory5))) &&
                                 SUCCEEDED(factory5->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING,
                                                                         &allowTearing, sizeof(allowTearing))) &&
                                 allowTearing;
                if (!m_presentFence.Initialize(device, 0) ||
                    FAILED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
                                                          IID_PPV_ARGS(&m_presentAllocator))) ||
                    FAILED(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, m_presentAllocator.Get(),
                                                     nullptr, IID_PPV_ARGS(&m_presentCommandList))) ||
                    FAILED(m_presentCommandList->Close()))
                {
                    return;
                }
                DXGI_SWAP_CHAIN_DESC1 swapChainDesc = {};
                swapChainDesc.Width = desc.width;
                swapChainDesc.Height = desc.height;
                swapChainDesc.Format = ResolveD3D12SwapChainBufferFormat(m_desc.format);
                // Report the effective view format even for unsupported requests.
                if (ResolveD3D12SwapChainRtvFormat(m_desc.format) == DXGI_FORMAT_R8G8B8A8_UNORM)
                {
                    m_desc.format = PixelFormat::R8G8B8A8_UNORM;
                }
                swapChainDesc.SampleDesc.Count = 1;
                swapChainDesc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
                swapChainDesc.BufferCount = m_desc.bufferCount;
                swapChainDesc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
                swapChainDesc.Flags = m_allowTearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0;

                ComPtr<IDXGISwapChain1> swapChain1;
                HRESULT hr = dxgiFactory->CreateSwapChainForHwnd(commandQueue, static_cast<HWND>(desc.windowHandle),
                                                                 &swapChainDesc, nullptr, nullptr, &swapChain1);
                if (SUCCEEDED(hr))
                {
                    swapChain1.As(&m_swapChain);
                    CreateBackBufferResources();
                }
                else
                {
                    SPARK_LOG_ERROR(Spark::LogCategory::Graphics, "D3D12: Failed to create swap chain");
                }
            }

            D3D12SwapChain::~D3D12SwapChain()
            {
                WaitForGPUIdle();
                ReleaseBackBufferResources();
            }

            void D3D12SwapChain::WaitForGPUIdle()
            {
                if (m_presentFence.GetFence() && m_commandQueue)
                {
                    m_presentFenceValue = m_presentFence.Signal(m_commandQueue);
                    m_presentFence.WaitForValue(m_presentFenceValue);
                }
            }

            bool D3D12SwapChain::Present(bool vsync)
            {
                if (!m_swapChain)
                    return false;
                auto* backBuffer = static_cast<D3D12Texture*>(GetBackBuffer());
                if (!backBuffer)
                    return false;
                if (RequiresResourceStateTransition(backBuffer->GetCurrentState(), D3D12_RESOURCE_STATE_PRESENT))
                {
                    m_presentFence.WaitForValue(m_presentFenceValue);
                    if (FAILED(m_presentAllocator->Reset()) ||
                        FAILED(m_presentCommandList->Reset(m_presentAllocator.Get(), nullptr)))
                        return false;
                    D3D12_RESOURCE_BARRIER barrier = {};
                    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
                    barrier.Transition.pResource = backBuffer->GetD3D12Resource();
                    barrier.Transition.StateBefore = backBuffer->GetCurrentState();
                    barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_PRESENT;
                    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
                    m_presentCommandList->ResourceBarrier(1, &barrier);
                    if (FAILED(m_presentCommandList->Close()))
                        return false;
                    ID3D12CommandList* lists[] = {m_presentCommandList.Get()};
                    m_commandQueue->ExecuteCommandLists(1, lists);
                    m_presentFenceValue = m_presentFence.Signal(m_commandQueue);
                    backBuffer->SetCurrentState(D3D12_RESOURCE_STATE_PRESENT);
                }
                UINT syncInterval = vsync ? 1 : 0;
                UINT flags = !vsync && m_allowTearing ? DXGI_PRESENT_ALLOW_TEARING : 0;
                HRESULT hr = m_swapChain->Present(syncInterval, flags);
                return SUCCEEDED(hr);
            }

            bool D3D12SwapChain::Resize(uint32_t width, uint32_t height)
            {
                if (!m_swapChain || !IsValidTextureExtent(width, height, D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION))
                {
                    return false;
                }
                WaitForGPUIdle();
                MarkDestructiveResize();
                ReleaseBackBufferResources();
                HRESULT hr = m_swapChain->ResizeBuffers(m_desc.bufferCount, width, height,
                                                        ResolveD3D12SwapChainBufferFormat(m_desc.format),
                                                        m_allowTearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0);
                if (FAILED(hr))
                {
                    CreateBackBufferResources();
                    return false;
                }
                m_desc.width = width;
                m_desc.height = height;
                return CreateBackBufferResources();
            }

            IRHITexture* D3D12SwapChain::GetBackBuffer()
            {
                if (!m_swapChain)
                    return nullptr;
                uint32_t idx = m_swapChain->GetCurrentBackBufferIndex();
                return idx < m_backBuffers.size() ? m_backBuffers[idx].get() : nullptr;
            }

            bool D3D12SwapChain::CreateBackBufferResources()
            {
                for (uint32_t i = 0; i < m_desc.bufferCount && i < MAX_BACK_BUFFER_COUNT; i++)
                {
                    ComPtr<ID3D12Resource> backBuffer;
                    HRESULT hr = m_swapChain->GetBuffer(i, IID_PPV_ARGS(&backBuffer));
                    if (FAILED(hr))
                    {
                        ReleaseBackBufferResources();
                        return false;
                    }

                    auto rtvAlloc = m_rtvAllocator->Allocate(1);
                    if (!rtvAlloc.IsValid())
                    {
                        ReleaseBackBufferResources();
                        return false;
                    }
                    D3D12_RENDER_TARGET_VIEW_DESC rtvDesc = {};
                    rtvDesc.Format = ResolveD3D12SwapChainRtvFormat(m_desc.format);
                    rtvDesc.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
                    m_device->CreateRenderTargetView(backBuffer.Get(), &rtvDesc, rtvAlloc.cpuHandle);

                    RHITextureDesc texDesc;
                    texDesc.width = m_desc.width;
                    texDesc.height = m_desc.height;
                    texDesc.format = m_desc.format;
                    texDesc.usage = RHITextureUsage::RenderTarget;

                    m_backBuffers[i] = std::make_unique<D3D12Texture>(texDesc, std::move(backBuffer),
                                                                      DescriptorAllocation{}, rtvAlloc);
                    m_backBufferRTVs[i] = rtvAlloc;
                }
                return true;
            }

            void D3D12SwapChain::ReleaseBackBufferResources()
            {
                for (uint32_t i = 0; i < MAX_BACK_BUFFER_COUNT; i++)
                {
                    if (m_backBuffers[i])
                    {
                        m_rtvAllocator->Free(m_backBufferRTVs[i]);
                        m_backBuffers[i].reset();
                    }
                }
            }

            // ============================================================================
            // D3D12 COMMAND LIST
            // ============================================================================

            D3D12CommandList::D3D12CommandList(ID3D12Device* device, D3D12_COMMAND_LIST_TYPE type,
                                               std::shared_ptr<D3D12DescriptorTables> tables,
                                               ID3D12PipelineState* initialPSO)
                : m_type(type), m_device(device), m_tables(std::move(tables))
            {
                HRESULT hr = device->CreateCommandAllocator(type, IID_PPV_ARGS(&m_commandAllocator));
                if (FAILED(hr))
                    return;
                hr = device->CreateCommandList(0, type, m_commandAllocator.Get(), initialPSO,
                                               IID_PPV_ARGS(&m_commandList));
                if (FAILED(hr))
                    return;
                m_commandList->Close();

                // ExecuteIndirect needs a command signature describing the argument
                // layout: one per indirect entry point, with no root signature since
                // none of them carries root arguments. A failed creation leaves the
                // member null and the matching entry point skips its draw.
                const auto createSignature = [device](D3D12_INDIRECT_ARGUMENT_TYPE argumentType, size_t byteStride,
                                                      ComPtr<ID3D12CommandSignature>& signature, const char* name)
                {
                    D3D12_INDIRECT_ARGUMENT_DESC argument = {};
                    argument.Type = argumentType;
                    D3D12_COMMAND_SIGNATURE_DESC desc = {};
                    desc.ByteStride = static_cast<UINT>(byteStride);
                    desc.NumArgumentDescs = 1;
                    desc.pArgumentDescs = &argument;
                    desc.NodeMask = 0;
                    const HRESULT signatureResult =
                        device->CreateCommandSignature(&desc, nullptr, IID_PPV_ARGS(&signature));
                    if (FAILED(signatureResult))
                    {
                        SPARK_LOG_ERROR(Spark::LogCategory::Graphics, "D3D12: Failed to create %s command signature",
                                        name);
                    }
                };
                createSignature(D3D12_INDIRECT_ARGUMENT_TYPE_DRAW, sizeof(D3D12_DRAW_ARGUMENTS), m_drawSignature,
                                "draw");
                createSignature(D3D12_INDIRECT_ARGUMENT_TYPE_DRAW_INDEXED, sizeof(D3D12_DRAW_INDEXED_ARGUMENTS),
                                m_drawIndexedSignature, "draw-indexed");
                createSignature(D3D12_INDIRECT_ARGUMENT_TYPE_DISPATCH, sizeof(D3D12_DISPATCH_ARGUMENTS),
                                m_dispatchSignature, "dispatch");
            }

            void D3D12CommandList::Begin()
            {
                Reset();
            }

            void D3D12CommandList::End()
            {
                FlushBarriers();
                m_commandList->Close();
                m_isRecording = false;
            }

            void D3D12CommandList::Reset()
            {
                if (m_isRecording || !m_commandAllocator || !m_commandList || FAILED(m_commandAllocator->Reset()) ||
                    FAILED(m_commandList->Reset(m_commandAllocator.Get(), nullptr)))
                    return;
                m_isRecording = true;
                m_pendingBarriers.clear();
                m_currentPSO = nullptr;
                m_currentRootSignature = nullptr;
                ResetBindings();
                BindDescriptorHeaps();
            }

            void D3D12CommandList::RetireUploads(D3D12DeferredReleaseQueue& queue, uint64_t fenceValue)
            {
                for (auto& resource : m_uploads)
                {
                    queue.EnqueueAtFence(std::move(resource), fenceValue);
                }
                m_uploads.clear();
            }

            void D3D12CommandList::SetRenderTargets(IRHITexture* const* renderTargets, uint32_t count,
                                                    IRHITexture* depthStencil)
            {
                // D3D12 binds at most 8 targets. The old loop stopped filling at 8 but still
                // passed the caller's count to OMSetRenderTargets, so the runtime read handles
                // past the end of this stack array. Clamp once and use the same count for both.
                constexpr uint32_t kMaxTargets = D3D12_SIMULTANEOUS_RENDER_TARGET_COUNT;
                if (count > kMaxTargets)
                {
                    SPARK_LOG_EVERY_SECONDS(Spark::LogLevel::Error, Spark::LogCategory::Graphics, 5,
                                            "D3D12CommandList::SetRenderTargets: %u targets requested, D3D12 binds "
                                            "at most %u - extra targets ignored",
                                            count, kMaxTargets);
                    count = kMaxTargets;
                }
                if (count > 0 && !renderTargets)
                    count = 0;

                // Targets move to their write state here (batched; flushed by the next clear or
                // draw), so a texture sampled by an earlier pass can be rendered to again.
                D3D12_CPU_DESCRIPTOR_HANDLE rtvHandles[kMaxTargets] = {};
                for (uint32_t i = 0; i < count; i++)
                {
                    auto* tex = static_cast<D3D12Texture*>(renderTargets[i]);
                    if (tex && tex->GetRTVDescriptor().IsValid())
                    {
                        rtvHandles[i] = tex->GetRTVDescriptor().cpuHandle;
                        RequireState(tex, D3D12_RESOURCE_STATE_RENDER_TARGET);
                    }
                }

                D3D12_CPU_DESCRIPTOR_HANDLE* dsvHandle = nullptr;
                D3D12_CPU_DESCRIPTOR_HANDLE dsvLocal = {};
                if (depthStencil)
                {
                    auto* dsTex = static_cast<D3D12Texture*>(depthStencil);
                    if (dsTex->GetDSVDescriptor().IsValid())
                    {
                        dsvLocal = dsTex->GetDSVDescriptor().cpuHandle;
                        dsvHandle = &dsvLocal;
                        RequireState(dsTex, D3D12_RESOURCE_STATE_DEPTH_WRITE);
                    }
                }

                m_commandList->OMSetRenderTargets(count, rtvHandles, FALSE, dsvHandle);
            }

            void D3D12CommandList::ClearRenderTarget(IRHITexture* target, const float color[4])
            {
                auto* tex = static_cast<D3D12Texture*>(target);
                if (!tex || !tex->GetRTVDescriptor().IsValid())
                    return;
                RequireState(tex, D3D12_RESOURCE_STATE_RENDER_TARGET);
                FlushBarriers();
                m_commandList->ClearRenderTargetView(tex->GetRTVDescriptor().cpuHandle, color, 0, nullptr);
            }

            void D3D12CommandList::ClearDepthStencil(IRHITexture* target, float depth, uint8_t stencil)
            {
                auto* tex = static_cast<D3D12Texture*>(target);
                if (!tex || !tex->GetDSVDescriptor().IsValid())
                    return;
                RequireState(tex, D3D12_RESOURCE_STATE_DEPTH_WRITE);
                FlushBarriers();
                // A stencil clear on a format without stencil is a debug-layer error; D3D11 ignores it.
                const PixelFormat format = tex->GetFormat();
                const bool hasStencil =
                    format == PixelFormat::D24_UNORM_S8_UINT || format == PixelFormat::D32_FLOAT_S8_UINT;
                const D3D12_CLEAR_FLAGS flags =
                    hasStencil ? D3D12_CLEAR_FLAG_DEPTH | D3D12_CLEAR_FLAG_STENCIL : D3D12_CLEAR_FLAG_DEPTH;
                m_commandList->ClearDepthStencilView(tex->GetDSVDescriptor().cpuHandle, flags, depth, stencil, 0,
                                                     nullptr);
            }

            void D3D12CommandList::SetViewport(const RHIViewport& viewport)
            {
                auto safe = viewport;
                if (!D3D::SanitizeViewport(safe))
                {
                    return;
                }
                const D3D12_VIEWPORT vp = {safe.x, safe.y, safe.width, safe.height, safe.minDepth, safe.maxDepth};
                m_commandList->RSSetViewports(1, &vp);
            }

            void D3D12CommandList::SetScissorRect(const RHIScissorRect& rect)
            {
                const auto safe = D3D::SanitizeScissor(rect);
                const D3D12_RECT r = {safe.left, safe.top, safe.right, safe.bottom};
                m_commandList->RSSetScissorRects(1, &r);
            }

            void D3D12CommandList::SetPipelineState(IRHIPipelineState* pipelineState)
            {
                auto* pso = static_cast<D3D12PipelineState*>(pipelineState);
                if (!pso)
                    return;
                ID3D12PipelineState* nativePSO = pso->GetPSO();
                if (nativePSO == m_currentPSO)
                    return; // Skip redundant PSO + root signature binds
                m_currentPSO = nativePSO;
                m_commandList->SetPipelineState(nativePSO);
                if (pso->GetRootSignature() != m_currentRootSignature)
                {
                    m_commandList->SetGraphicsRootSignature(pso->GetRootSignature());
                    m_currentRootSignature = pso->GetRootSignature();
                    // A new root signature clears every root argument: re-apply what is staged.
                    for (uint32_t slot = 0; slot < DefaultRootLayout::kConstantBufferCount; ++slot)
                    {
                        if (m_constantBuffers[slot] != 0)
                            m_dirtyConstantBuffers |= 1u << slot;
                    }
                    m_shaderResourcesDirty = m_currentRootSignature != nullptr;
                    m_samplersDirty = m_currentRootSignature != nullptr;
                }
            }

            void D3D12CommandList::SetPrimitiveTopology(RHIPrimitiveTopology topology)
            {
                D3D_PRIMITIVE_TOPOLOGY d3dTopology = D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
                switch (topology)
                {
                case RHIPrimitiveTopology::PointList:
                    d3dTopology = D3D_PRIMITIVE_TOPOLOGY_POINTLIST;
                    break;
                case RHIPrimitiveTopology::LineList:
                    d3dTopology = D3D_PRIMITIVE_TOPOLOGY_LINELIST;
                    break;
                case RHIPrimitiveTopology::LineStrip:
                    d3dTopology = D3D_PRIMITIVE_TOPOLOGY_LINESTRIP;
                    break;
                case RHIPrimitiveTopology::TriangleList:
                    d3dTopology = D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
                    break;
                case RHIPrimitiveTopology::TriangleStrip:
                    d3dTopology = D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP;
                    break;
                default:
                    break;
                }
                m_commandList->IASetPrimitiveTopology(d3dTopology);
            }

            void D3D12CommandList::SetVertexBuffer(IRHIBuffer* buffer, uint32_t slot, uint32_t offset)
            {
                auto* buf = static_cast<D3D12Buffer*>(buffer);
                if (!buf || offset > buf->GetSize() || buf->GetSize() - offset > UINT_MAX)
                    return;
                D3D12_VERTEX_BUFFER_VIEW vbv = {};
                vbv.BufferLocation = buf->GetGPUVirtualAddress() + offset;
                vbv.SizeInBytes = static_cast<UINT>(buf->GetSize() - offset);
                vbv.StrideInBytes = buf->GetBindingStride(offset);
                m_commandList->IASetVertexBuffers(slot, 1, &vbv);
            }

            void D3D12CommandList::SetIndexBuffer(IRHIBuffer* buffer, uint32_t offset)
            {
                auto* buf = static_cast<D3D12Buffer*>(buffer);
                if (!buf || offset > buf->GetSize() || buf->GetSize() - offset > UINT_MAX)
                    return;
                D3D12_INDEX_BUFFER_VIEW ibv = {};
                ibv.BufferLocation = buf->GetGPUVirtualAddress() + offset;
                ibv.SizeInBytes = static_cast<UINT>(buf->GetSize() - offset);
                ibv.Format = (buf->GetBindingStride(offset) == 2) ? DXGI_FORMAT_R16_UINT : DXGI_FORMAT_R32_UINT;
                m_commandList->IASetIndexBuffer(&ibv);
            }

            void D3D12CommandList::Draw(uint32_t vertexCount, uint32_t startVertex)
            {
                if (!PrepareDraw())
                    return;
                m_commandList->DrawInstanced(vertexCount, 1, startVertex, 0);
            }

            void D3D12CommandList::DrawIndexed(uint32_t indexCount, uint32_t startIndex, int32_t baseVertex)
            {
                if (!PrepareDraw())
                    return;
                m_commandList->DrawIndexedInstanced(indexCount, 1, startIndex, baseVertex, 0);
            }

            void D3D12CommandList::DrawInstanced(uint32_t vertexCount, uint32_t instanceCount, uint32_t startVertex,
                                                 uint32_t startInstance)
            {
                if (!PrepareDraw())
                    return;
                m_commandList->DrawInstanced(vertexCount, instanceCount, startVertex, startInstance);
            }

            void D3D12CommandList::DrawIndexedInstanced(uint32_t indexCount, uint32_t instanceCount,
                                                        uint32_t startIndex, int32_t baseVertex, uint32_t startInstance)
            {
                if (!PrepareDraw())
                    return;
                m_commandList->DrawIndexedInstanced(indexCount, instanceCount, startIndex, baseVertex, startInstance);
            }

            void D3D12CommandList::Dispatch(uint32_t x, uint32_t y, uint32_t z)
            {
                FlushBarriers();
                m_commandList->Dispatch(x, y, z);
            }

            void D3D12CommandList::DrawInstancedIndirect(IRHIBuffer* argsBuffer, uint32_t argsOffset)
            {
                if (!argsBuffer || !m_drawSignature || !PrepareDraw())
                    return;
                auto* d3dBuf = static_cast<D3D12Buffer*>(argsBuffer);
                m_commandList->ExecuteIndirect(m_drawSignature.Get(), 1, d3dBuf->GetD3D12Resource(), argsOffset,
                                               nullptr, 0);
            }

            void D3D12CommandList::DrawIndexedInstancedIndirect(IRHIBuffer* argsBuffer, uint32_t argsOffset)
            {
                if (!argsBuffer || !m_drawIndexedSignature || !PrepareDraw())
                    return;
                auto* d3dBuf = static_cast<D3D12Buffer*>(argsBuffer);
                m_commandList->ExecuteIndirect(m_drawIndexedSignature.Get(), 1, d3dBuf->GetD3D12Resource(), argsOffset,
                                               nullptr, 0);
            }

            void D3D12CommandList::DispatchIndirect(IRHIBuffer* argsBuffer, uint32_t argsOffset)
            {
                if (!argsBuffer || !m_dispatchSignature)
                    return;
                FlushBarriers();
                auto* d3dBuf = static_cast<D3D12Buffer*>(argsBuffer);
                m_commandList->ExecuteIndirect(m_dispatchSignature.Get(), 1, d3dBuf->GetD3D12Resource(), argsOffset,
                                               nullptr, 0);
            }

            void D3D12CommandList::CopyTexture(IRHITexture* dst, IRHITexture* src)
            {
                if (!dst || !src || dst == src)
                    return;
                auto* d3dDst = static_cast<D3D12Texture*>(dst);
                auto* d3dSrc = static_cast<D3D12Texture*>(src);
                RequireState(d3dSrc, D3D12_RESOURCE_STATE_COPY_SOURCE);
                RequireState(d3dDst, D3D12_RESOURCE_STATE_COPY_DEST);
                FlushBarriers();
                m_commandList->CopyResource(d3dDst->GetD3D12Resource(), d3dSrc->GetD3D12Resource());
            }

            void D3D12CommandList::BeginEvent(const char* name)
            {
                // PIX event markers (requires pix3.h for full support)
                (void)name;
            }

            void D3D12CommandList::EndEvent() {}

            void D3D12CommandList::SetMarker(const char* name)
            {
                (void)name;
            }

            void D3D12CommandList::TransitionBarrier(D3D12Texture* resource, D3D12_RESOURCE_STATES stateBefore,
                                                     D3D12_RESOURCE_STATES stateAfter)
            {
                if (!m_isRecording || !resource || !resource->GetD3D12Resource() || stateBefore == stateAfter)
                {
                    return;
                }
                // A previous pending barrier may already have advanced the texture. Never replay
                // a stale before-state, even when a caller repeats the same explicit transition.
                const auto current = resource->GetCurrentState();
                if (current == stateAfter)
                {
                    return;
                }
                auto* native = resource->GetD3D12Resource();
                if (m_boundShaderResources &&
                    (stateAfter & (D3D12_RESOURCE_STATE_RENDER_TARGET | D3D12_RESOURCE_STATE_DEPTH_WRITE |
                                   D3D12_RESOURCE_STATE_UNORDERED_ACCESS)))
                {
                    for (UINT slot = 0; slot < m_shaderResourceIds.size(); ++slot)
                    {
                        if (m_shaderResourceIds[slot] == native)
                        {
                            SetShaderResource(RHIShaderStage::Pixel, slot, nullptr);
                        }
                    }
                }
                QueueTransition(native, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, current, stateAfter);
                resource->SetCurrentState(stateAfter);
            }

            void D3D12CommandList::QueueTransition(ID3D12Resource* resource, UINT subresource,
                                                   D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after)
            {
                if (before == after)
                {
                    return;
                }
                D3D12_RESOURCE_BARRIER barrier{};
                barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
                barrier.Transition.pResource = resource;
                barrier.Transition.StateBefore = before;
                barrier.Transition.StateAfter = after;
                barrier.Transition.Subresource = subresource;
                m_pendingBarriers.push_back(barrier);
            }

            void D3D12CommandList::RequireState(D3D12Texture* texture, D3D12_RESOURCE_STATES state)
            {
                if (texture && RequiresResourceStateTransition(texture->GetCurrentState(), state))
                {
                    TransitionBarrier(texture, texture->GetCurrentState(), state);
                }
            }

            void D3D12CommandList::UAVBarrier(ID3D12Resource* resource)
            {
                D3D12_RESOURCE_BARRIER barrier = {};
                barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
                barrier.UAV.pResource = resource;
                m_pendingBarriers.push_back(barrier);
            }

            void D3D12CommandList::FlushBarriers()
            {
                if (!m_pendingBarriers.empty())
                {
                    m_commandList->ResourceBarrier(static_cast<UINT>(m_pendingBarriers.size()),
                                                   m_pendingBarriers.data());
                    m_pendingBarriers.clear();
                }
            }


        } // namespace D3D12
    } // namespace RHI
} // namespace Spark

#endif // _WIN32
