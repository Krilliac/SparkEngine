/**
 * @file D3D12Device.cpp
 * @brief Complete DirectX 12 RHI backend implementation
 * @author Spark Engine Team
 * @date 2026
 *
 * Full D3D12 device implementation: DXGI factory, adapter enumeration,
 * device creation, command queues, descriptor heaps, resource management,
 * command list recording, swap chain, and frame synchronization.
 *
 * RHI Ownership Model: Create*() methods return raw pointers. The RHI device
 * owns the underlying GPU resource. Callers must call the corresponding
 * Destroy*() method to release. This pattern is intentional — it matches
 * the D3D11/D3D12/Vulkan/OpenGL resource lifecycle and avoids forcing
 * std::unique_ptr across the backend-agnostic RHI boundary.
 */

#ifdef _WIN32

#include "D3D12Device.h"
#include "../D3D11/D3DValidation.h"
#include "../RHIFactory.h"
#include "../RHIFormatUtils.h"
#include "../../../Utils/LogMacros.h"
#include "../../../Utils/Validate.h"

#include <algorithm>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <cwchar>
#include <iterator>
#include <sstream>
#include <vector>

#pragma comment(lib, "d3d12.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "d3dcompiler.lib")

using Microsoft::WRL::ComPtr;

// ---------------------------------------------------------------------------
// Compatibility logging macros — bridge std::format syntax to SPARK_LOG_*
// ---------------------------------------------------------------------------
#define LOG_ERROR(fmt, ...)                                                                                            \
    SPARK_LOG_ERROR(Spark::LogCategory::Graphics, "%s", std::format(fmt __VA_OPT__(, ) __VA_ARGS__).c_str())
#define LOG_INFO(fmt, ...)                                                                                             \
    SPARK_LOG_INFO(Spark::LogCategory::Graphics, "%s", std::format(fmt __VA_OPT__(, ) __VA_ARGS__).c_str())

// ---------------------------------------------------------------------------
// D3D12CalcSubresource — normally provided by d3dx12.h helper header
// ---------------------------------------------------------------------------
static inline UINT D3D12CalcSubresource(UINT MipSlice, UINT ArraySlice, UINT PlaneSlice, UINT MipLevels, UINT ArraySize)
{
    return MipSlice + ArraySlice * MipLevels + PlaneSlice * MipLevels * ArraySize;
}

namespace Spark
{
    namespace RHI
    {
        namespace D3D12
        {

            // ============================================================================
            // D3D12 FENCE
            // ============================================================================

            D3D12Fence::~D3D12Fence()
            {
                if (m_fenceEvent)
                    CloseHandle(m_fenceEvent);
            }

            bool D3D12Fence::Initialize(ID3D12Device* device, uint64_t initialValue)
            {
                m_currentValue = initialValue;
                HRESULT hr = device->CreateFence(initialValue, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&m_fence));
                if (FAILED(hr))
                {
                    SPARK_LOG_ERROR(Spark::LogCategory::Graphics, "D3D12: Failed to create fence");
                    return false;
                }
                m_fenceEvent = CreateEvent(nullptr, FALSE, FALSE, nullptr);
                return m_fenceEvent != nullptr;
            }

            uint64_t D3D12Fence::Signal(ID3D12CommandQueue* queue)
            {
                m_currentValue++;
                queue->Signal(m_fence.Get(), m_currentValue);
                return m_currentValue;
            }

            void D3D12Fence::WaitForValue(uint64_t value) const
            {
                if (m_fence->GetCompletedValue() < value)
                {
                    m_fence->SetEventOnCompletion(value, m_fenceEvent);
                    WaitForSingleObject(m_fenceEvent, INFINITE);
                }
            }

            void D3D12Fence::WaitForIdle() const
            {
                WaitForValue(m_currentValue);
            }

            uint64_t D3D12Fence::GetCompletedValue() const
            {
                return m_fence ? m_fence->GetCompletedValue() : 0;
            }

            // ============================================================================
            // D3D12 DEFERRED RELEASE QUEUE
            // ============================================================================

            D3D12DeferredReleaseQueue::D3D12DeferredReleaseQueue(const D3D12Fence& fence,
                                                                 DescriptorHeapAllocator& cbvSrvUavHeap,
                                                                 DescriptorHeapAllocator& rtvHeap,
                                                                 DescriptorHeapAllocator& dsvHeap,
                                                                 DescriptorHeapAllocator* samplerHeap)
                : m_fence(fence), m_cbvSrvUavHeap(cbvSrvUavHeap), m_rtvHeap(rtvHeap), m_dsvHeap(dsvHeap),
                  m_samplerHeap(samplerHeap)
            {
            }

            DescriptorHeapAllocator& D3D12DeferredReleaseQueue::HeapFor(Heap heap)
            {
                switch (heap)
                {
                case Heap::Rtv:
                    return m_rtvHeap;
                case Heap::Dsv:
                    return m_dsvHeap;
                case Heap::Sampler:
                    assert(m_samplerHeap);
                    return *m_samplerHeap;
                case Heap::CbvSrvUav:
                    break;
                }
                return m_cbvSrvUavHeap;
            }

            void D3D12DeferredReleaseQueue::Enqueue(ComPtr<IUnknown> resource, std::span<const Descriptor> descriptors)
            {
                Entry entry;
                entry.resource = std::move(resource);
                for (const Descriptor& descriptor : descriptors)
                {
                    if (!descriptor.allocation.IsValid() || entry.descriptorCount >= kMaxDescriptorsPerResource)
                        continue;
                    entry.descriptors[entry.descriptorCount++] = descriptor;
                }
                if (!entry.resource && entry.descriptorCount == 0)
                    return;

                std::lock_guard<std::mutex> lock(m_mutex);
                // Every submission made before this call is covered by the next Signal(),
                // so the entry becomes releasable once the fence reaches current + 1.
                entry.fenceValue = m_fence.GetCurrentValue() + 1;
                m_entries.push_back(std::move(entry));
            }

            void D3D12DeferredReleaseQueue::EnqueueAtFence(ComPtr<IUnknown> resource, uint64_t fenceValue)
            {
                if (!resource)
                    return;
                Entry entry;
                entry.resource = std::move(resource);
                std::lock_guard<std::mutex> lock(m_mutex);
                // Keep the queue ordered: an explicit value never releases before earlier entries.
                entry.fenceValue = m_entries.empty() ? fenceValue : std::max(fenceValue, m_entries.back().fenceValue);
                m_entries.push_back(std::move(entry));
            }

            void D3D12DeferredReleaseQueue::ReleaseEntry(Entry& entry)
            {
                // Descriptors go back to their heaps only now, after the GPU is done with them;
                // recycling them earlier would let a new view overwrite a slot still being read.
                for (uint32_t i = 0; i < entry.descriptorCount; ++i)
                    HeapFor(entry.descriptors[i].heap).Free(entry.descriptors[i].allocation);
                entry.descriptorCount = 0;
                entry.resource.Reset();
            }

            void D3D12DeferredReleaseQueue::Process()
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                const uint64_t completed = m_fence.GetCompletedValue();
                while (!m_entries.empty() && m_entries.front().fenceValue <= completed)
                {
                    ReleaseEntry(m_entries.front());
                    m_entries.pop_front();
                }
            }

            void D3D12DeferredReleaseQueue::ReleaseAll()
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                for (Entry& entry : m_entries)
                    ReleaseEntry(entry);
                m_entries.clear();
            }

            size_t D3D12DeferredReleaseQueue::GetPendingCount() const
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                return m_entries.size();
            }

            // ============================================================================
            // D3D12 RESOURCE CONSTRUCTORS
            // ============================================================================

            D3D12Buffer::D3D12Buffer(const RHIBufferDesc& desc, ComPtr<ID3D12Resource> resource,
                                     ComPtr<ID3D12Resource> uploadResource)
                : m_desc(desc), m_resource(std::move(resource)), m_uploadResource(std::move(uploadResource))
            {
            }

            D3D12Buffer::~D3D12Buffer()
            {
                auto queue = m_releaseQueue.lock();
                if (!queue)
                    return; // No device to defer to: members release immediately.
                try
                {
                    const D3D12DeferredReleaseQueue::Descriptor descriptors[] = {
                        {D3D12DeferredReleaseQueue::Heap::CbvSrvUav, m_descriptor}};
                    queue->Enqueue(std::move(m_resource), descriptors);
                    queue->Enqueue(std::move(m_uploadResource), {});
                }
                catch (...)
                {
                    // Out of memory while queueing: fall back to releasing now, which is what
                    // the members' destructors do with whatever was not moved out.
                }
            }

            static UINT TextureSlices(const RHITextureDesc& desc)
            {
                return desc.type == RHITextureType::TextureCube ? std::max(6u, desc.arraySize) : desc.arraySize;
            }

            D3D12Texture::D3D12Texture(const RHITextureDesc& desc, ComPtr<ID3D12Resource> resource,
                                       const DescriptorAllocation& srvDescriptor,
                                       const DescriptorAllocation& rtvDescriptor,
                                       const DescriptorAllocation& dsvDescriptor,
                                       const DescriptorAllocation& uavDescriptor)
                : m_desc(desc), m_resource(std::move(resource)), m_srvDescriptor(srvDescriptor),
                  m_rtvDescriptor(rtvDescriptor), m_dsvDescriptor(dsvDescriptor), m_uavDescriptor(uavDescriptor)
            {
                m_desc.arraySize = TextureSlices(desc);
            }

            D3D12Texture::~D3D12Texture()
            {
                auto queue = m_releaseQueue.lock();
                if (!queue)
                    return; // Swap-chain back buffers and post-shutdown textures release immediately.
                try
                {
                    using Heap = D3D12DeferredReleaseQueue::Heap;
                    const D3D12DeferredReleaseQueue::Descriptor descriptors[] = {
                        {Heap::CbvSrvUav, m_srvDescriptor},
                        {Heap::Rtv, m_rtvDescriptor},
                        {Heap::Dsv, m_dsvDescriptor},
                        {Heap::CbvSrvUav, m_uavDescriptor},
                    };
                    queue->Enqueue(std::move(m_resource), descriptors);
                }
                catch (...)
                {
                    // Out of memory while queueing: fall back to releasing now.
                }
            }

            D3D12Shader::D3D12Shader(const RHIShaderDesc& desc, ComPtr<ID3DBlob> bytecodeBlob)
                : m_desc(desc), m_bytecodeBlob(std::move(bytecodeBlob))
            {
            }

            D3D12Sampler::D3D12Sampler(const RHISamplerDesc& desc, const DescriptorAllocation& descriptor)
                : m_desc(desc), m_descriptor(descriptor)
            {
            }

            D3D12Sampler::~D3D12Sampler()
            {
                if (auto queue = m_releaseQueue.lock())
                {
                    const D3D12DeferredReleaseQueue::Descriptor descriptor{D3D12DeferredReleaseQueue::Heap::Sampler,
                                                                           m_descriptor};
                    queue->Enqueue({}, std::span(&descriptor, 1));
                }
            }

            D3D12PipelineState::D3D12PipelineState(const RHIPipelineStateDesc& desc, ComPtr<ID3D12PipelineState> pso,
                                                   ComPtr<ID3D12RootSignature> rootSignature)
                : m_desc(desc), m_pso(std::move(pso)), m_rootSignature(std::move(rootSignature))
            {
            }

            // ============================================================================
            // D3D12 DEVICE — INITIALIZATION
            // ============================================================================

            D3D12Device::D3D12Device() = default;

            D3D12Device::~D3D12Device()
            {
                Shutdown();
            }

            bool D3D12Device::Initialize(const RHIDeviceDesc& desc)
            {
                SPARK_TRACE_ENTER(Spark::LogCategory::Graphics);
                SPARK_LOG_INFO(Spark::LogCategory::Graphics, "D3D12Device::Initialize starting");
                m_debugEnabled = desc.enableDebugLayer;
                if (!CreateDevice(desc))
                    return false;
                if (!CreateCommandQueues())
                    return false;
                if (!CreateDescriptorHeaps())
                    return false;
                if (!CreateFrameResources())
                    return false;
                if (!CreateDescriptorTables())
                    return false;
                m_defaultRootSignature = CreateDefaultRootSignature();
                if (!m_defaultRootSignature)
                {
                    SPARK_LOG_ERROR(Spark::LogCategory::Graphics, "D3D12: Failed to create the default root signature");
                    return false;
                }

                m_immediateCommandList = std::make_unique<D3D12CommandList>(
                    m_device.Get(), D3D12_COMMAND_LIST_TYPE_DIRECT, m_descriptorTables);
                m_uploadCommandList =
                    std::make_unique<D3D12CommandList>(m_device.Get(), D3D12_COMMAND_LIST_TYPE_DIRECT, nullptr);
                if (!m_immediateCommandList->GetCommandList() || !m_uploadCommandList->GetCommandList())
                    return false;

                DetectCapabilities();
                DetectDXRSupport();
                FinalizeDeviceCapabilities(m_capabilities);

                m_releaseQueue = std::make_shared<D3D12DeferredReleaseQueue>(m_frameFence, m_cbvSrvUavHeap, m_rtvHeap,
                                                                             m_dsvHeap, &m_samplerHeap);

                SPARK_LOG_INFO(Spark::LogCategory::Graphics, "D3D12: Device initialized: %s",
                               m_capabilities.deviceName.c_str());

                // Phase Z Theme 3B: wire the transient vertex/index allocator
                // into the lifecycle after the D3D12 device is ready.
                m_transientBuffers.Initialize(this);

                return true;
            }

            void D3D12Device::Shutdown()
            {
                SPARK_TRACE_ENTER(Spark::LogCategory::Graphics);
                SPARK_LOG_INFO(Spark::LogCategory::Graphics, "D3D12Device::Shutdown");
                // Phase Z Theme 3B: release transient allocator before WaitForIdle
                // so its buffers enter the deferred-release queue cleanly.
                m_transientBuffers.Shutdown(this);
                if (m_directQueue)
                    WaitForIdle();
                if (m_releaseQueue && m_infoQueue)
                {
                    // Once per Initialize(): m_releaseQueue is reset below.
                    const D3D12ValidationCounts counts = GetValidationCounts();
                    if (counts.corruption > 0 || counts.errors > 0 || counts.discarded > 0)
                    {
                        SPARK_LOG_ERROR(Spark::LogCategory::Graphics,
                                        "D3D12 validation: %llu corruption, %llu error, %llu warning message(s), "
                                        "%llu discarded",
                                        static_cast<unsigned long long>(counts.corruption),
                                        static_cast<unsigned long long>(counts.errors),
                                        static_cast<unsigned long long>(counts.warnings),
                                        static_cast<unsigned long long>(counts.discarded));
                    }
                    else
                    {
                        SPARK_LOG_INFO(Spark::LogCategory::Graphics, "D3D12 validation: clean (%llu warning(s))",
                                       static_cast<unsigned long long>(counts.warnings));
                    }
                }
                // The GPU is idle: release everything still queued, then detach so resources
                // destroyed after shutdown release directly instead of into a dead queue.
                if (m_releaseQueue)
                    m_releaseQueue->ReleaseAll();
                m_releaseQueue.reset();
                m_immediateCommandList.reset();
                m_uploadCommandList.reset();
                // Deferred lists that outlive the device keep the table heaps alive through their own reference.
                m_descriptorTables.reset();
                m_defaultRootSignature.Reset();
            }

            bool D3D12Device::CreateDevice(const RHIDeviceDesc& desc)
            {
                // Enable debug layer
                if (desc.enableDebugLayer)
                {
                    ComPtr<ID3D12Debug> debugController;
                    if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debugController))))
                    {
                        debugController->EnableDebugLayer();
                        if (desc.enableGPUValidation)
                        {
                            ComPtr<ID3D12Debug1> debugController1;
                            if (SUCCEEDED(debugController.As(&debugController1)))
                                debugController1->SetEnableGPUBasedValidation(TRUE);
                        }
                    }
                    else
                    {
                        SPARK_LOG_WARN(Spark::LogCategory::Graphics,
                                       "D3D12: debug layer requested but unavailable (install the Windows "
                                       "'Graphics Tools' optional feature for d3d12SDKLayers.dll)");
                    }
                }

                // Create DXGI factory
                UINT factoryFlags = desc.enableDebugLayer ? DXGI_CREATE_FACTORY_DEBUG : 0;
                HRESULT hr = CreateDXGIFactory2(factoryFlags, IID_PPV_ARGS(&m_dxgiFactory));
                if (FAILED(hr))
                {
                    SPARK_LOG_ERROR(Spark::LogCategory::Graphics, "D3D12: Failed to create DXGI factory");
                    return false;
                }

                wchar_t driverEnv[16] = {};
                const DWORD driverLen = GetEnvironmentVariableW(L"SPARK_D3D11_DRIVER", driverEnv, _countof(driverEnv));
                wchar_t adapterEnv[32] = {};
                const DWORD adapterLen =
                    GetEnvironmentVariableW(L"SPARK_RHI_ADAPTER", adapterEnv, _countof(adapterEnv));

                if (driverLen != 0 && !(driverLen == 4 && _wcsicmp(driverEnv, L"warp") == 0))
                {
                    SPARK_LOG_ERROR(Spark::LogCategory::Graphics,
                                    "D3D12: Unsupported SPARK_D3D11_DRIVER value; expected 'warp' or unset");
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
                                        "D3D12: Unsupported SPARK_RHI_ADAPTER value; expected 'warp', 'igpu', or "
                                        "'<vendor>:<device>'");
                        return false;
                    }
                }

                ComPtr<IDXGIAdapter1> bestAdapter;
                if (forceWarp)
                {
                    ComPtr<IDXGIAdapter> warpAdapter;
                    hr = m_dxgiFactory->EnumWarpAdapter(IID_PPV_ARGS(&warpAdapter));
                    if (FAILED(hr) || FAILED(warpAdapter.As(&bestAdapter)))
                    {
                        SPARK_LOG_ERROR(Spark::LogCategory::Graphics, "D3D12: Explicit WARP adapter not available");
                        return false;
                    }
                    m_isSoftwareDevice = true;
                }
                else if (preferIgpu || hasExplicitIds)
                {
                    struct AdapterCandidate
                    {
                        ComPtr<IDXGIAdapter1> adapter;
                        SIZE_T dedicatedVram = 0;
                    };
                    std::vector<AdapterCandidate> candidates;
                    constexpr SIZE_T kMaxIgpuDedicatedCarveout =
                        static_cast<SIZE_T>(4ULL * 1024ULL * 1024ULL * 1024ULL);
                    for (UINT i = 0;; ++i)
                    {
                        ComPtr<IDXGIAdapter1> adapter;
                        if (FAILED(m_dxgiFactory->EnumAdapters1(i, &adapter)))
                        {
                            break;
                        }
                        DXGI_ADAPTER_DESC1 adapterDesc{};
                        if (FAILED(adapter->GetDesc1(&adapterDesc)))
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
                        candidates.push_back({adapter, adapterDesc.DedicatedVideoMemory});
                    }
                    if (preferIgpu)
                    {
                        std::stable_sort(candidates.begin(), candidates.end(),
                                         [](const AdapterCandidate& a, const AdapterCandidate& b)
                                         { return a.dedicatedVram < b.dedicatedVram; });
                    }
                    for (const auto& entry : candidates)
                    {
                        ComPtr<ID3D12Device> probeDevice;
                        if (FAILED(D3D12CreateDevice(entry.adapter.Get(), D3D_FEATURE_LEVEL_12_0,
                                                     IID_PPV_ARGS(&probeDevice))))
                        {
                            continue;
                        }
                        if (preferIgpu)
                        {
                            D3D12_FEATURE_DATA_ARCHITECTURE arch{};
                            arch.NodeIndex = 0;
                            if (FAILED(probeDevice->CheckFeatureSupport(D3D12_FEATURE_ARCHITECTURE, &arch,
                                                                        sizeof(arch))) ||
                                !arch.UMA)
                            {
                                continue;
                            }
                        }
                        bestAdapter = entry.adapter;
                        break;
                    }

                    if (!bestAdapter)
                    {
                        SPARK_LOG_ERROR(Spark::LogCategory::Graphics,
                                        "D3D12: Requested SPARK_RHI_ADAPTER hardware adapter was not found");
                        return false;
                    }
                }
                else
                {
                    // Enumerate hardware adapters — pick the one with most VRAM
                    SIZE_T bestVRAM = 0;
                    for (UINT i = 0;; i++)
                    {
                        ComPtr<IDXGIAdapter1> adapter;
                        if (FAILED(m_dxgiFactory->EnumAdapters1(i, &adapter)))
                        {
                            break;
                        }
                        DXGI_ADAPTER_DESC1 adapterDesc{};
                        if (FAILED(adapter->GetDesc1(&adapterDesc)) ||
                            (adapterDesc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0 ||
                            (adapterDesc.VendorId == 0x1414 && adapterDesc.DeviceId == 0x8C))
                        {
                            continue;
                        }
                        // Check D3D12 support
                        if (SUCCEEDED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_12_0, __uuidof(ID3D12Device),
                                                        nullptr)))
                        {
                            if (adapterDesc.DedicatedVideoMemory > bestVRAM || !bestAdapter)
                            {
                                bestVRAM = adapterDesc.DedicatedVideoMemory;
                                bestAdapter = adapter;
                            }
                        }
                    }
                }

                if (!bestAdapter)
                {
                    // No hardware adapter — fall back to WARP (Microsoft's software rasterizer)
                    SPARK_LOG_WARN(Spark::LogCategory::Graphics,
                                   "D3D12: No hardware GPU found — falling back to WARP software rasterizer");
                    ComPtr<IDXGIAdapter> warpAdapter;
                    hr = m_dxgiFactory->EnumWarpAdapter(IID_PPV_ARGS(&warpAdapter));
                    if (FAILED(hr))
                    {
                        SPARK_LOG_ERROR(Spark::LogCategory::Graphics, "D3D12: WARP adapter not available");
                        return false;
                    }
                    if (FAILED(warpAdapter.As(&bestAdapter)))
                    {
                        SPARK_LOG_ERROR(Spark::LogCategory::Graphics, "D3D12: Failed to query WARP adapter");
                        return false;
                    }
                    m_isSoftwareDevice = true;
                }
                m_adapter = bestAdapter;

                // Create device
                hr = D3D12CreateDevice(m_adapter.Get(), D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&m_device));
                if (FAILED(hr))
                {
                    SPARK_LOG_ERROR(Spark::LogCategory::Graphics, "D3D12: Failed to create D3D12 device");
                    return false;
                }

                // Info queue for debug messages. Store warnings and worse only, so the queue's
                // message limit is not spent on per-object INFO chatter. Break on errors only
                // under a debugger: without one the breakpoint exception kills the process and
                // a validation run could never count or report what it found.
                if (desc.enableDebugLayer)
                {
                    m_device.As(&m_infoQueue);
                    if (m_infoQueue)
                    {
                        D3D12_MESSAGE_SEVERITY deniedSeverities[] = {D3D12_MESSAGE_SEVERITY_INFO,
                                                                     D3D12_MESSAGE_SEVERITY_MESSAGE};
                        D3D12_INFO_QUEUE_FILTER storageFilter = {};
                        storageFilter.DenyList.NumSeverities = static_cast<UINT>(std::size(deniedSeverities));
                        storageFilter.DenyList.pSeverityList = deniedSeverities;
                        m_infoQueue->PushStorageFilter(&storageFilter);
                        if (IsDebuggerPresent())
                        {
                            m_infoQueue->SetBreakOnSeverity(D3D12_MESSAGE_SEVERITY_CORRUPTION, TRUE);
                            m_infoQueue->SetBreakOnSeverity(D3D12_MESSAGE_SEVERITY_ERROR, TRUE);
                        }
                    }
                }

                return true;
            }

            bool D3D12Device::CreateCommandQueues()
            {
                D3D12_COMMAND_QUEUE_DESC queueDesc = {};
                queueDesc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
                queueDesc.Priority = D3D12_COMMAND_QUEUE_PRIORITY_NORMAL;
                if (FAILED(m_device->CreateCommandQueue(&queueDesc, IID_PPV_ARGS(&m_directQueue))))
                {
                    SPARK_LOG_ERROR(Spark::LogCategory::Graphics, "D3D12: Failed to create direct command queue");
                    return false;
                }

                queueDesc.Type = D3D12_COMMAND_LIST_TYPE_COPY;
                if (FAILED(m_device->CreateCommandQueue(&queueDesc, IID_PPV_ARGS(&m_copyQueue))))
                {
                    SPARK_LOG_ERROR(Spark::LogCategory::Graphics, "D3D12: Failed to create copy command queue");
                    return false;
                }

                queueDesc.Type = D3D12_COMMAND_LIST_TYPE_COMPUTE;
                if (FAILED(m_device->CreateCommandQueue(&queueDesc, IID_PPV_ARGS(&m_computeQueue))))
                {
                    SPARK_LOG_ERROR(Spark::LogCategory::Graphics, "D3D12: Failed to create compute command queue");
                    return false;
                }

                return true;
            }

            bool D3D12Device::CreateDescriptorHeaps()
            {
                // CPU-only (copy sources): the shader-visible heaps are the table pages.
                if (!m_cbvSrvUavHeap.Initialize(m_device.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV,
                                                CBV_SRV_UAV_HEAP_SIZE, false))
                    return false;
                if (!m_rtvHeap.Initialize(m_device.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_RTV, RTV_HEAP_SIZE, false))
                    return false;
                if (!m_dsvHeap.Initialize(m_device.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_DSV, DSV_HEAP_SIZE, false))
                    return false;
                if (!m_samplerHeap.Initialize(m_device.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER, SAMPLER_HEAP_SIZE,
                                              false))
                    return false;
                return true;
            }

            bool D3D12Device::CreateDescriptorTables()
            {
                auto tables = std::make_shared<D3D12DescriptorTables>();
                ID3D12Device* device = m_device.Get();
                if (!tables->shaderResources.Initialize(device, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV,
                                                        SRV_TABLE_PAGE_SIZE, SRV_TABLE_PAGE_COUNT,
                                                        m_frameFence.GetFence()) ||
                    !tables->samplers.Initialize(device, D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER, SAMPLER_TABLE_PAGE_SIZE,
                                                 SAMPLER_TABLE_PAGE_COUNT, m_frameFence.GetFence()) ||
                    !tables->nullDescriptors.Initialize(device, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 1, false) ||
                    !tables->nullSamplers.Initialize(device, D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER, 1, false))
                    return false;

                // Unbound SRV slots read zero through a null Texture2D view.
                tables->nullShaderResource = tables->nullDescriptors.Allocate(1).cpuHandle;
                D3D12_SHADER_RESOURCE_VIEW_DESC nullView = {};
                nullView.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
                nullView.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
                nullView.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
                nullView.Texture2D.MipLevels = 1;
                device->CreateShaderResourceView(nullptr, &nullView, tables->nullShaderResource);

                // Samplers have no null descriptor; unbound slots get a valid point/clamp sampler.
                tables->nullSampler = tables->nullSamplers.Allocate(1).cpuHandle;
                D3D12_SAMPLER_DESC pointClamp = {};
                pointClamp.Filter = D3D12_FILTER_MIN_MAG_MIP_POINT;
                pointClamp.AddressU = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
                pointClamp.AddressV = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
                pointClamp.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
                pointClamp.MaxAnisotropy = 1;
                pointClamp.ComparisonFunc = D3D12_COMPARISON_FUNC_ALWAYS;
                pointClamp.MaxLOD = D3D12_FLOAT32_MAX;
                device->CreateSampler(&pointClamp, tables->nullSampler);

                m_descriptorTables = std::move(tables);
                return true;
            }

            bool D3D12Device::CreateFrameResources()
            {
                for (auto& frame : m_frameResources)
                {
                    HRESULT hr = m_device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
                                                                  IID_PPV_ARGS(&frame.commandAllocator));
                    if (FAILED(hr))
                        return false;
                    frame.fenceValue = 0;
                }
                return m_frameFence.Initialize(m_device.Get(), 0);
            }

            void D3D12Device::DetectCapabilities()
            {
                DXGI_ADAPTER_DESC1 adapterDesc;
                m_adapter->GetDesc1(&adapterDesc);

                // Convert wide string to narrow
                char deviceName[256];
                wcstombs(deviceName, adapterDesc.Description, sizeof(deviceName));
                m_capabilities.deviceName = deviceName;
                m_capabilities.backend = GraphicsBackend::D3D12;
                m_capabilities.dedicatedVideoMemory = adapterDesc.DedicatedVideoMemory;
                m_capabilities.sharedSystemMemory = adapterDesc.SharedSystemMemory;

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
                    break; // WARP
                default:
                    m_capabilities.vendorName = "Unknown";
                    break;
                }

                m_capabilities.apiVersion = "Direct3D 12.0";
                m_capabilities.isSoftwareDevice = m_isSoftwareDevice;
                m_capabilities.tessellationSupport = true;
                m_capabilities.computeShaderSupport = true;
                m_capabilities.geometryShaderSupport = true;
                m_capabilities.multiDrawIndirectSupport = true; // Always available in D3D12

                // Check feature levels
                D3D12_FEATURE_DATA_D3D12_OPTIONS options = {};
                if (SUCCEEDED(m_device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS, &options, sizeof(options))))
                {
                    m_capabilities.conservativeRasterSupport =
                        (options.ConservativeRasterizationTier != D3D12_CONSERVATIVE_RASTERIZATION_TIER_NOT_SUPPORTED);
                    m_capabilities.bindlessResourceSupport =
                        (options.ResourceBindingTier >= D3D12_RESOURCE_BINDING_TIER_3);
                }

                D3D12_FEATURE_DATA_D3D12_OPTIONS7 options7 = {};
                if (SUCCEEDED(m_device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS7, &options7, sizeof(options7))))
                {
                    m_capabilities.meshShaderSupport =
                        (options7.MeshShaderTier != D3D12_MESH_SHADER_TIER_NOT_SUPPORTED);
                }

                // D3D12 root descriptors are the equivalent of Vulkan push descriptors —
                // always available in D3D12 via root signature inline descriptors.
                m_capabilities.pushDescriptorSupport = true;

                // Enhanced Barriers (D3D12_OPTIONS12) — modern barrier model that
                // parallels Vulkan's synchronization2. Available in Windows 11 22H2+
                // with Agility SDK 1.706.4+ or compatible drivers.
#ifdef __ID3D12Device10_FWD_DEFINED__
                D3D12_FEATURE_DATA_D3D12_OPTIONS12 options12 = {};
                if (SUCCEEDED(
                        m_device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS12, &options12, sizeof(options12))))
                {
                    m_capabilities.enhancedBarrierSupport = (options12.EnhancedBarriersSupported == TRUE);
                }
#endif

                // GPU Upload Heaps (D3D12_OPTIONS16) — allows GPU to read directly from
                // upload heaps, eliminating the copy step for frequently updated resources.
                // Equivalent to Vulkan 1.4's host image copy capability.
#ifdef __ID3D12Device12_FWD_DEFINED__
                D3D12_FEATURE_DATA_D3D12_OPTIONS16 options16 = {};
                if (SUCCEEDED(
                        m_device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS16, &options16, sizeof(options16))))
                {
                    m_capabilities.hostImageCopySupport = (options16.GPUUploadHeapSupported == TRUE);
                }
#endif

                // Query actual max MSAA sample count
                for (uint32_t samples = 8; samples >= 2; samples /= 2)
                {
                    D3D12_FEATURE_DATA_MULTISAMPLE_QUALITY_LEVELS msaaLevels = {};
                    msaaLevels.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
                    msaaLevels.SampleCount = samples;
                    if (SUCCEEDED(m_device->CheckFeatureSupport(D3D12_FEATURE_MULTISAMPLE_QUALITY_LEVELS, &msaaLevels,
                                                                sizeof(msaaLevels))) &&
                        msaaLevels.NumQualityLevels > 0)
                    {
                        m_capabilities.maxMSAASamples = samples;
                        break;
                    }
                }
            }

            void D3D12Device::DetectDXRSupport()
            {
                if (SUCCEEDED(m_device.As(&m_dxrDevice)))
                {
                    D3D12_FEATURE_DATA_D3D12_OPTIONS5 options5 = {};
                    if (SUCCEEDED(
                            m_device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5, &options5, sizeof(options5))))
                    {
                        m_dxrSupported = (options5.RaytracingTier != D3D12_RAYTRACING_TIER_NOT_SUPPORTED);
                        m_capabilities.rayTracingSupport = m_dxrSupported;

                        // Populate detailed RT capabilities for HybridRTManager
                        // Per DirectX-Graphics-Samples patterns: check tier for feature level
                        m_capabilities.rayTracing.supportsHardwareRT = m_dxrSupported;
                        m_capabilities.rayTracing.raytracingTier = static_cast<uint32_t>(options5.RaytracingTier);
                        // Tier 1.1 enables inline RT (RayQuery in any shader stage),
                        // GPU-driven DispatchRays, and AddToStateObject for incremental PSO builds
                        m_capabilities.rayTracing.supportsInlineRT =
                            (options5.RaytracingTier >= D3D12_RAYTRACING_TIER_1_1);
                        m_capabilities.rayTracing.maxRecursionDepth =
                            m_dxrSupported ? 31 : 0; // DXR spec max recursion is 31
                        m_capabilities.rayTracing.bestBackend =
                            m_dxrSupported ? RayTracingBackend::HardwareDXR : RayTracingBackend::Software_SDFGI;
                    }
                }
                if (!m_dxrSupported)
                {
                    // Same answer whichever query failed (no ID3D12Device5, no OPTIONS5, or no
                    // tier): no DXR device to misuse, and the compute (SDFGI) path is the backend.
                    m_dxrDevice.Reset();
                    m_capabilities.rayTracing.supportsHardwareRT = false;
                    m_capabilities.rayTracing.supportsInlineRT = false;
                    m_capabilities.rayTracing.raytracingTier = 0;
                    m_capabilities.rayTracing.maxRecursionDepth = 0;
                    m_capabilities.rayTracing.bestBackend = RayTracingBackend::Software_SDFGI;
                }

                // VRS detection (independent of DXR — VRS works for rasterization too)
                D3D12_FEATURE_DATA_D3D12_OPTIONS6 options6 = {};
                if (SUCCEEDED(m_device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS6, &options6, sizeof(options6))))
                {
                    bool hasVRS = (options6.VariableShadingRateTier != D3D12_VARIABLE_SHADING_RATE_TIER_NOT_SUPPORTED);
                    m_capabilities.variableRateShadingSupport = hasVRS;
                    m_capabilities.rayTracing.supportsVRS = hasVRS;
                }
            }

            // ============================================================================
            // D3D12 DEVICE — SWAP CHAIN
            // ============================================================================

            std::unique_ptr<IRHISwapChain> D3D12Device::CreateSwapChain(const RHISwapChainDesc& desc)
            {
                if (!m_device || !m_directQueue || !m_dxgiFactory ||
                    !IsValidTextureExtent(desc.width, desc.height, m_capabilities.maxTextureSize))
                {
                    return nullptr;
                }
                auto chain = std::make_unique<D3D12SwapChain>(m_device.Get(), m_directQueue.Get(), m_dxgiFactory.Get(),
                                                              &m_rtvHeap, desc);
                if (!chain->GetBackBuffer())
                {
                    return nullptr;
                }
                return chain;
            }

            // ============================================================================
            // D3D12 DEVICE — RESOURCE CREATION
            // ============================================================================

            std::unique_ptr<IRHIBuffer> D3D12Device::CreateBuffer(const RHIBufferDesc& desc)
            {
                if (!m_device || !desc.size || desc.size > SIZE_MAX)
                {
                    return nullptr;
                }
                // READBACK heaps are copy destinations for their entire lifetime. They cannot
                // be bound for drawing or follow the static upload path to GENERIC_READ.
                const bool isReadBack = desc.access == RHIBufferAccess::ReadBack;
                if (isReadBack && (desc.usage != RHIBufferUsage::CopyDst || desc.initialData))
                {
                    return nullptr;
                }
                const uint64_t width =
                    (desc.usage & RHIBufferUsage::Constant)
                        ? D3D::ConstantBufferWidth(desc.size, D3D12_CONSTANT_BUFFER_DATA_PLACEMENT_ALIGNMENT)
                        : desc.size;
                if (!width)
                {
                    return nullptr;
                }

                D3D12_HEAP_PROPERTIES heapProps = {};
                const bool isDynamic =
                    desc.access == RHIBufferAccess::Dynamic || desc.access == RHIBufferAccess::Staging;
                heapProps.Type = isDynamic ? D3D12_HEAP_TYPE_UPLOAD : D3D12_HEAP_TYPE_DEFAULT;
                if (isReadBack)
                    heapProps.Type = D3D12_HEAP_TYPE_READBACK;
                const auto initialState = GetInitialResourceState(desc.access);

                D3D12_RESOURCE_DESC bufferDesc = {};
                bufferDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
                bufferDesc.Width = width;
                bufferDesc.Height = 1;
                bufferDesc.DepthOrArraySize = 1;
                bufferDesc.MipLevels = 1;
                bufferDesc.SampleDesc.Count = 1;
                bufferDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

                ComPtr<ID3D12Resource> resource;
                HRESULT hr = m_device->CreateCommittedResource(&heapProps, D3D12_HEAP_FLAG_NONE, &bufferDesc,
                                                               initialState, nullptr, IID_PPV_ARGS(&resource));
                if (FAILED(hr) || !resource)
                {
                    return nullptr;
                }

                // The source spans the logical size only. Zero the padding in both upload paths.
                const auto initializeBytes = [&desc, width](void* mapped)
                {
                    if (desc.initialData)
                    {
                        std::memcpy(mapped, desc.initialData, static_cast<size_t>(desc.size));
                    }
                    if (width > desc.size)
                    {
                        std::memset(static_cast<uint8_t*>(mapped) + desc.size, 0,
                                    static_cast<size_t>(width - desc.size));
                    }
                };

                ComPtr<ID3D12Resource> uploadResource;
                if (!isDynamic && desc.initialData)
                {
                    // Create upload buffer for initial data
                    D3D12_HEAP_PROPERTIES uploadHeap = {};
                    uploadHeap.Type = D3D12_HEAP_TYPE_UPLOAD;
                    hr = m_device->CreateCommittedResource(&uploadHeap, D3D12_HEAP_FLAG_NONE, &bufferDesc,
                                                           D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
                                                           IID_PPV_ARGS(&uploadResource));
                    void* mapped = nullptr;
                    if (FAILED(hr) || !uploadResource || FAILED(uploadResource->Map(0, nullptr, &mapped)) || !mapped)
                    {
                        SPARK_LOG_ERROR(Spark::LogCategory::Graphics,
                                        "D3D12: Failed to stage initial data for static buffer '%s'",
                                        desc.debugName.c_str());
                        return nullptr;
                    }
                    initializeBytes(mapped);
                    uploadResource->Unmap(0, nullptr);

                    // The data only reaches the DEFAULT-heap buffer through a GPU copy. The buffer
                    // is in COMMON, which a copy promotes to COPY_DEST and which it decays back
                    // to once the submission finishes. An open frame retains its staging memory.
                    const bool inFrame = m_immediateCommandList->IsRecording();
                    auto* uploadList = inFrame ? m_immediateCommandList.get() : m_uploadCommandList.get();
                    if (!inFrame)
                        uploadList->Begin();
                    if (!uploadList->IsRecording())
                        return nullptr;
                    uploadList->FlushBarriers();
                    uploadList->GetCommandList()->CopyBufferRegion(resource.Get(), 0, uploadResource.Get(), 0, width);
                    if (inFrame)
                    {
                        // The buffer is consumed before this submission can decay its copy state.
                        D3D12_RESOURCE_BARRIER barrier = {};
                        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
                        barrier.Transition.pResource = resource.Get();
                        barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
                        barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_GENERIC_READ;
                        barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
                        uploadList->GetCommandList()->ResourceBarrier(1, &barrier);
                        uploadList->RetainUpload(uploadResource);
                    }
                    else
                    {
                        uploadList->End();
                        std::lock_guard<std::mutex> lock(m_submitMutex);
                        ID3D12CommandList* lists[] = {uploadList->GetCommandList()};
                        m_directQueue->ExecuteCommandLists(1, lists);
                        const uint64_t copyFence = m_frameFence.Signal(m_directQueue.Get());
                        m_frameFence.WaitForValue(copyFence);
                    }
                }

                auto buffer = std::make_unique<D3D12Buffer>(desc, std::move(resource), std::move(uploadResource));
                buffer->SetReleaseQueue(m_releaseQueue);

                // Map persistent pointer for dynamic buffers
                if (isDynamic)
                {
                    void* mapped = nullptr;
                    hr = buffer->GetD3D12Resource()->Map(0, nullptr, &mapped);
                    if (FAILED(hr) || !mapped)
                    {
                        return nullptr;
                    }
                    buffer->SetMappedPointer(mapped);
                    initializeBytes(mapped);
                }

                if (!desc.debugName.empty())
                {
                    std::wstring wname(desc.debugName.begin(), desc.debugName.end());
                    buffer->GetD3D12Resource()->SetName(wname.c_str());
                }

                return buffer;
            }

            static DXGI_FORMAT ToTypedFormat(PixelFormat format);

            static bool IsTextureArray(const RHITextureDesc& desc)
            {
                return desc.type == RHITextureType::Texture2DArray || desc.type == RHITextureType::TextureCube ||
                       desc.type == RHITextureType::TextureCubeArray || desc.arraySize > 1;
            }

            static bool IsSampledDepth(const RHITextureDesc& desc)
            {
                return (desc.usage & RHITextureUsage::DepthStencil) && (desc.usage & RHITextureUsage::ShaderResource);
            }

            struct DepthFormats
            {
                DXGI_FORMAT resource;
                DXGI_FORMAT srv;
            };

            static DepthFormats GetDepthFormats(const RHITextureDesc& desc)
            {
                if (IsSampledDepth(desc))
                {
                    switch (desc.format)
                    {
                    case PixelFormat::D32_FLOAT:
                        return {DXGI_FORMAT_R32_TYPELESS, DXGI_FORMAT_R32_FLOAT};
                    case PixelFormat::D24_UNORM_S8_UINT:
                        return {DXGI_FORMAT_R24G8_TYPELESS, DXGI_FORMAT_R24_UNORM_X8_TYPELESS};
                    case PixelFormat::D16_UNORM:
                        return {DXGI_FORMAT_R16_TYPELESS, DXGI_FORMAT_R16_UNORM};
                    case PixelFormat::D32_FLOAT_S8_UINT:
                        return {DXGI_FORMAT_R32G8X24_TYPELESS, DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS};
                    default:
                        break;
                    }
                }
                const auto typed = ToTypedFormat(desc.format);
                return {typed, typed};
            }

            DXGI_FORMAT BuildD3D12ResourceFormat(const RHITextureDesc& desc)
            {
                return GetDepthFormats(desc).resource;
            }

            D3D12_SHADER_RESOURCE_VIEW_DESC BuildD3D12SrvDesc(const RHITextureDesc& desc)
            {
                D3D12_SHADER_RESOURCE_VIEW_DESC view{};
                view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
                view.Format = GetDepthFormats(desc).srv;
                const UINT mips = desc.mipLevels ? desc.mipLevels : UINT_MAX;
                if (desc.sampleCount > 1)
                {
                    if (IsTextureArray(desc))
                    {
                        view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DMSARRAY;
                        view.Texture2DMSArray.ArraySize = TextureSlices(desc);
                    }
                    else
                    {
                        view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DMS;
                    }
                }
                else if (desc.type == RHITextureType::Texture3D)
                {
                    view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE3D;
                    view.Texture3D.MipLevels = mips;
                }
                else if (desc.type == RHITextureType::TextureCube)
                {
                    view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURECUBE;
                    view.TextureCube.MipLevels = mips;
                }
                else if (desc.type == RHITextureType::TextureCubeArray)
                {
                    view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURECUBEARRAY;
                    view.TextureCubeArray.MipLevels = mips;
                    view.TextureCubeArray.NumCubes = desc.arraySize / 6;
                }
                else if (IsTextureArray(desc))
                {
                    view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
                    view.Texture2DArray.MipLevels = mips;
                    view.Texture2DArray.ArraySize = desc.arraySize;
                }
                else
                {
                    view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
                    view.Texture2D.MipLevels = mips;
                }
                return view;
            }

            D3D12_RENDER_TARGET_VIEW_DESC BuildD3D12RtvDesc(const RHITextureDesc& desc)
            {
                D3D12_RENDER_TARGET_VIEW_DESC view{};
                view.Format = ToTypedFormat(desc.format);
                if (desc.type == RHITextureType::Texture3D)
                {
                    view.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE3D;
                    view.Texture3D.WSize = desc.depth;
                }
                else if (IsTextureArray(desc))
                {
                    if (desc.sampleCount > 1)
                    {
                        view.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2DMSARRAY;
                        view.Texture2DMSArray.ArraySize = TextureSlices(desc);
                    }
                    else
                    {
                        view.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2DARRAY;
                        view.Texture2DArray.ArraySize = TextureSlices(desc);
                    }
                }
                else
                {
                    view.ViewDimension =
                        desc.sampleCount > 1 ? D3D12_RTV_DIMENSION_TEXTURE2DMS : D3D12_RTV_DIMENSION_TEXTURE2D;
                }
                return view;
            }

            D3D12_DEPTH_STENCIL_VIEW_DESC BuildD3D12DsvDesc(const RHITextureDesc& desc)
            {
                D3D12_DEPTH_STENCIL_VIEW_DESC view{};
                view.Format = ToTypedFormat(desc.format);
                if (IsTextureArray(desc))
                {
                    if (desc.sampleCount > 1)
                    {
                        view.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2DMSARRAY;
                        view.Texture2DMSArray.ArraySize = TextureSlices(desc);
                    }
                    else
                    {
                        view.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2DARRAY;
                        view.Texture2DArray.ArraySize = TextureSlices(desc);
                    }
                }
                else
                {
                    view.ViewDimension =
                        desc.sampleCount > 1 ? D3D12_DSV_DIMENSION_TEXTURE2DMS : D3D12_DSV_DIMENSION_TEXTURE2D;
                }
                return view;
            }

            D3D12_UNORDERED_ACCESS_VIEW_DESC BuildD3D12UavDesc(const RHITextureDesc& desc)
            {
                D3D12_UNORDERED_ACCESS_VIEW_DESC view{};
                if (desc.sampleCount > 1)
                {
                    return view;
                }
                view.Format = ToTypedFormat(desc.format);
                if (desc.type == RHITextureType::Texture3D)
                {
                    view.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE3D;
                    view.Texture3D.WSize = desc.depth;
                }
                else if (IsTextureArray(desc))
                {
                    view.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2DARRAY;
                    view.Texture2DArray.ArraySize = TextureSlices(desc);
                }
                else
                {
                    view.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
                }
                return view;
            }

            static bool ValidTextureShape(const RHITextureDesc& desc)
            {
                if (desc.sampleCount == 0 || desc.arraySize > UINT16_MAX || desc.mipLevels > UINT16_MAX ||
                    (desc.sampleCount > 1 && desc.mipLevels != 1))
                {
                    return false;
                }
                if (desc.type == RHITextureType::Texture3D)
                {
                    return desc.depth > 0 && desc.depth <= UINT16_MAX && desc.sampleCount == 1 &&
                           !(desc.usage & RHITextureUsage::DepthStencil);
                }
                if (desc.type == RHITextureType::TextureCubeArray && desc.arraySize % 6 != 0)
                {
                    return false;
                }
                return TextureSlices(desc) > 0;
            }

            static D3D12_RESOURCE_FLAGS TextureResourceFlags(const RHITextureDesc& desc)
            {
                auto flags = D3D12_RESOURCE_FLAG_NONE;
                if (desc.usage & RHITextureUsage::RenderTarget)
                {
                    flags |= D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
                }
                if (desc.usage & RHITextureUsage::DepthStencil)
                {
                    flags |= D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
                }
                if (desc.sampleCount == 1 && (desc.usage & RHITextureUsage::UnorderedAccess))
                {
                    flags |= D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
                }
                return flags;
            }

            static std::unique_ptr<D3D12Texture> CreateTextureViews(
                D3D12Device& device, ComPtr<ID3D12Resource> resource, const RHITextureDesc& desc,
                const std::shared_ptr<D3D12DeferredReleaseQueue>& releaseQueue)
            {
                auto texture = std::make_unique<D3D12Texture>(desc, std::move(resource));
                texture->SetReleaseQueue(releaseQueue);
                auto* native = texture->GetD3D12Resource();
                auto* d3d = device.GetD3D12Device();
                if (desc.usage & RHITextureUsage::ShaderResource)
                {
                    const auto slot = device.GetCBVSRVUAVHeap().Allocate(1);
                    if (!slot.IsValid())
                    {
                        return nullptr;
                    }
                    const auto view = BuildD3D12SrvDesc(desc);
                    d3d->CreateShaderResourceView(native, &view, slot.cpuHandle);
                    texture->SetSRVDescriptor(slot);
                }
                if (desc.usage & RHITextureUsage::RenderTarget)
                {
                    const auto slot = device.GetRTVHeap().Allocate(1);
                    if (!slot.IsValid())
                    {
                        return nullptr;
                    }
                    const auto view = BuildD3D12RtvDesc(desc);
                    d3d->CreateRenderTargetView(native, &view, slot.cpuHandle);
                    texture->SetRTVDescriptor(slot);
                }
                if (desc.usage & RHITextureUsage::DepthStencil)
                {
                    const auto slot = device.GetDSVHeap().Allocate(1);
                    if (!slot.IsValid())
                    {
                        return nullptr;
                    }
                    const auto view = BuildD3D12DsvDesc(desc);
                    d3d->CreateDepthStencilView(native, &view, slot.cpuHandle);
                    texture->SetDSVDescriptor(slot);
                }
                if (desc.sampleCount == 1 && (desc.usage & RHITextureUsage::UnorderedAccess))
                {
                    const auto slot = device.GetCBVSRVUAVHeap().Allocate(1);
                    if (!slot.IsValid())
                    {
                        return nullptr;
                    }
                    const auto view = BuildD3D12UavDesc(desc);
                    d3d->CreateUnorderedAccessView(native, nullptr, &view, slot.cpuHandle);
                    texture->SetUAVDescriptor(slot);
                }
                return texture;
            }

            std::unique_ptr<IRHITexture> D3D12Device::CreateTexture(const RHITextureDesc& desc)
            {
                if (!ValidTextureShape(desc))
                {
                    return nullptr;
                }
                const bool is3D = desc.type == RHITextureType::Texture3D;
                D3D12_RESOURCE_DESC texDesc = {};
                texDesc.Dimension = is3D ? D3D12_RESOURCE_DIMENSION_TEXTURE3D : D3D12_RESOURCE_DIMENSION_TEXTURE2D;
                texDesc.Width = desc.width;
                texDesc.Height = desc.height;
                texDesc.DepthOrArraySize = static_cast<UINT16>(is3D ? desc.depth : TextureSlices(desc));
                texDesc.MipLevels = static_cast<UINT16>(desc.mipLevels);
                texDesc.Format = BuildD3D12ResourceFormat(desc);
                texDesc.SampleDesc.Count = desc.sampleCount;
                texDesc.Flags = TextureResourceFlags(desc);

                D3D12_HEAP_PROPERTIES heapProps = {};
                heapProps.Type = D3D12_HEAP_TYPE_DEFAULT;

                D3D12_CLEAR_VALUE* clearValue = nullptr;
                D3D12_CLEAR_VALUE cv = {};
                if (desc.usage & RHITextureUsage::RenderTarget)
                {
                    cv.Format = texDesc.Format;
                    memcpy(cv.Color, desc.clearColor, sizeof(float) * 4);
                    clearValue = &cv;
                }
                else if (desc.usage & RHITextureUsage::DepthStencil)
                {
                    cv.Format = ToTypedFormat(desc.format);
                    cv.DepthStencil.Depth = desc.clearDepth;
                    cv.DepthStencil.Stencil = desc.clearStencil;
                    clearValue = &cv;
                }

                ComPtr<ID3D12Resource> resource;
                HRESULT hr =
                    m_device->CreateCommittedResource(&heapProps, D3D12_HEAP_FLAG_NONE, &texDesc,
                                                      D3D12_RESOURCE_STATE_COMMON, clearValue, IID_PPV_ARGS(&resource));
                if (FAILED(hr))
                {
                    return nullptr;
                }

                return CreateTextureViews(*this, std::move(resource), desc, m_releaseQueue);
            }

            std::unique_ptr<IRHITexture> D3D12Device::WrapNativeTexture(void* nativeHandle, const RHITextureDesc& desc)
            {
                if (!nativeHandle || !ValidTextureShape(desc))
                {
                    return nullptr;
                }

                auto* nativeResource = static_cast<ID3D12Resource*>(nativeHandle);
                ComPtr<ID3D12Resource> resource;
                if (FAILED(nativeResource->QueryInterface(IID_PPV_ARGS(&resource))))
                {
                    return nullptr;
                }

                // A wrapped resource cannot be promoted to typeless, change extent, or gain missing bind flags.
                const auto native = resource->GetDesc();
                const auto requiredFlags = TextureResourceFlags(desc);
                const auto expectedResourceFormat = BuildD3D12ResourceFormat(desc);
                const auto expectedTypedFormat = ToTypedFormat(desc.format);
                const bool is3D = desc.type == RHITextureType::Texture3D;
                const bool formatCompatible = expectedTypedFormat != DXGI_FORMAT_UNKNOWN &&
                                              (IsSampledDepth(desc) ? (native.Format == expectedResourceFormat)
                                                                    : (native.Format == expectedResourceFormat ||
                                                                       native.Format == expectedTypedFormat));
                if (native.Dimension !=
                        (is3D ? D3D12_RESOURCE_DIMENSION_TEXTURE3D : D3D12_RESOURCE_DIMENSION_TEXTURE2D) ||
                    native.Width != desc.width || native.Height != desc.height ||
                    native.DepthOrArraySize < (is3D ? desc.depth : TextureSlices(desc)) ||
                    native.SampleDesc.Count != desc.sampleCount || native.MipLevels < desc.mipLevels ||
                    !formatCompatible ||
                    ((desc.usage & RHITextureUsage::ShaderResource) &&
                     (native.Flags & D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE)) ||
                    (native.Flags & requiredFlags) != requiredFlags)
                {
                    return nullptr;
                }
                return CreateTextureViews(*this, std::move(resource), desc, m_releaseQueue);
            }

            std::unique_ptr<IRHIShader> D3D12Device::CreateShader(const RHIShaderDesc& desc)
            {
                if (desc.bytecode && desc.bytecodeSize > 0)
                {
                    ComPtr<ID3DBlob> blob;
                    HRESULT hr = D3DCreateBlob(desc.bytecodeSize, &blob);
                    if (FAILED(hr))
                        return nullptr;
                    memcpy(blob->GetBufferPointer(), desc.bytecode, desc.bytecodeSize);
                    return std::make_unique<D3D12Shader>(desc, std::move(blob));
                }

                if (!desc.sourceCode.empty())
                {
                    const char* target = nullptr;
                    switch (desc.stage)
                    {
                    case RHIShaderStage::Vertex:
                        target = "vs_5_1";
                        break;
                    case RHIShaderStage::Pixel:
                        target = "ps_5_1";
                        break;
                    case RHIShaderStage::Geometry:
                        target = "gs_5_1";
                        break;
                    case RHIShaderStage::Hull:
                        target = "hs_5_1";
                        break;
                    case RHIShaderStage::Domain:
                        target = "ds_5_1";
                        break;
                    case RHIShaderStage::Compute:
                        target = "cs_5_1";
                        break;
                    case RHIShaderStage::RayGeneration:
                    case RHIShaderStage::ClosestHit:
                    case RHIShaderStage::Miss:
                    case RHIShaderStage::AnyHit:
                    case RHIShaderStage::Intersection:
                    case RHIShaderStage::Callable:
                        target = "lib_6_5"; // DXR shader library target
                        break;
                    }

                    UINT compileFlags = D3DCOMPILE_OPTIMIZATION_LEVEL3;
                    if (m_debugEnabled)
                        compileFlags = D3DCOMPILE_DEBUG | D3DCOMPILE_SKIP_OPTIMIZATION;

                    ComPtr<ID3DBlob> bytecode;
                    ComPtr<ID3DBlob> errors;
                    HRESULT hr = D3DCompile(desc.sourceCode.data(), desc.sourceCode.size(), desc.filePath.c_str(),
                                            nullptr, D3D_COMPILE_STANDARD_FILE_INCLUDE, desc.entryPoint.c_str(), target,
                                            compileFlags, 0, &bytecode, &errors);
                    if (FAILED(hr))
                    {
                        if (errors)
                            SPARK_LOG_ERROR(Spark::LogCategory::Graphics, "D3D12: Shader compile error: %s",
                                            static_cast<const char*>(errors->GetBufferPointer()));
                        return nullptr;
                    }
                    return std::make_unique<D3D12Shader>(desc, std::move(bytecode));
                }

                return nullptr;
            }

            std::unique_ptr<IRHISampler> D3D12Device::CreateSampler(const RHISamplerDesc& desc)
            {
                auto alloc = m_samplerHeap.Allocate(1);
                if (!alloc.IsValid())
                    return nullptr;

                D3D12_SAMPLER_DESC samplerDesc = {};
                samplerDesc.Filter = ConvertFilter(desc);
                samplerDesc.AddressU = ConvertAddressMode(desc.addressU);
                samplerDesc.AddressV = ConvertAddressMode(desc.addressV);
                samplerDesc.AddressW = ConvertAddressMode(desc.addressW);
                samplerDesc.MipLODBias = desc.mipLodBias;
                samplerDesc.MaxAnisotropy = desc.maxAnisotropy;
                samplerDesc.ComparisonFunc = ConvertCompareOp(desc.compareOp);
                memcpy(samplerDesc.BorderColor, desc.borderColor, sizeof(float) * 4);
                samplerDesc.MinLOD = desc.minLod;
                samplerDesc.MaxLOD = desc.maxLod;

                m_device->CreateSampler(&samplerDesc, alloc.cpuHandle);
                auto sampler = std::make_unique<D3D12Sampler>(desc, alloc);
                sampler->SetReleaseQueue(m_releaseQueue);
                return sampler;
            }

            std::unique_ptr<IRHIPipelineState> D3D12Device::CreatePipelineState(const RHIPipelineStateDesc& desc,
                                                                                IRHIShader* vertexShader,
                                                                                IRHIShader* pixelShader)
            {
                ComPtr<ID3D12RootSignature> rootSig = m_defaultRootSignature;
                if (!rootSig || !IsValidPipelineInput(desc, D3D12_IA_VERTEX_INPUT_STRUCTURE_ELEMENT_COUNT,
                                                      D3D12_IA_VERTEX_INPUT_RESOURCE_SLOT_COUNT, true))
                {
                    return nullptr;
                }

                auto* vs = static_cast<D3D12Shader*>(vertexShader);
                auto* ps = static_cast<D3D12Shader*>(pixelShader);

                // Build input layout
                std::vector<D3D12_INPUT_ELEMENT_DESC> inputElements;
                for (const auto& elem : desc.inputLayout.elements)
                {
                    D3D12_INPUT_ELEMENT_DESC d3dElem = {};
                    d3dElem.SemanticName = elem.semanticName.c_str();
                    d3dElem.SemanticIndex = elem.semanticIndex;
                    d3dElem.Format = ConvertVertexFormat(elem.format);
                    d3dElem.InputSlot = elem.inputSlot;
                    d3dElem.AlignedByteOffset = elem.byteOffset;
                    d3dElem.InputSlotClass = elem.perInstance ? D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA
                                                              : D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA;
                    d3dElem.InstanceDataStepRate = elem.instanceStepRate;
                    inputElements.push_back(d3dElem);
                }

                D3D12_GRAPHICS_PIPELINE_STATE_DESC psoDesc = {};
                psoDesc.pRootSignature = rootSig.Get();

                if (vs)
                    psoDesc.VS = vs->GetD3D12Bytecode();
                if (ps)
                    psoDesc.PS = ps->GetD3D12Bytecode();

                psoDesc.InputLayout.pInputElementDescs = inputElements.data();
                psoDesc.InputLayout.NumElements = static_cast<UINT>(inputElements.size());

                // Rasterizer
                psoDesc.RasterizerState.FillMode = desc.rasterizer.fillMode == RHIFillMode::Wireframe
                                                       ? D3D12_FILL_MODE_WIREFRAME
                                                       : D3D12_FILL_MODE_SOLID;
                psoDesc.RasterizerState.CullMode = desc.rasterizer.cullMode == RHICullMode::None ? D3D12_CULL_MODE_NONE
                                                   : desc.rasterizer.cullMode == RHICullMode::Front
                                                       ? D3D12_CULL_MODE_FRONT
                                                       : D3D12_CULL_MODE_BACK;
                psoDesc.RasterizerState.FrontCounterClockwise = desc.rasterizer.frontCounterClockwise;
                psoDesc.RasterizerState.DepthBias = desc.rasterizer.depthBias;
                psoDesc.RasterizerState.DepthBiasClamp = desc.rasterizer.depthBiasClamp;
                psoDesc.RasterizerState.SlopeScaledDepthBias = desc.rasterizer.slopeScaledDepthBias;
                psoDesc.RasterizerState.DepthClipEnable = desc.rasterizer.depthClipEnable;
                psoDesc.RasterizerState.MultisampleEnable = desc.rasterizer.multisampleEnable;
                psoDesc.RasterizerState.AntialiasedLineEnable = desc.rasterizer.antialiasedLineEnable;

                // Depth stencil
                psoDesc.DepthStencilState.DepthEnable = desc.depthStencil.depthEnable;
                psoDesc.DepthStencilState.DepthWriteMask =
                    desc.depthStencil.depthWrite ? D3D12_DEPTH_WRITE_MASK_ALL : D3D12_DEPTH_WRITE_MASK_ZERO;
                psoDesc.DepthStencilState.DepthFunc = ConvertCompareOp(desc.depthStencil.depthFunc);
                psoDesc.DepthStencilState.StencilEnable = desc.depthStencil.stencilEnable;
                psoDesc.DepthStencilState.StencilReadMask = desc.depthStencil.stencilReadMask;
                psoDesc.DepthStencilState.StencilWriteMask = desc.depthStencil.stencilWriteMask;

                // Front face stencil
                psoDesc.DepthStencilState.FrontFace.StencilFailOp =
                    ConvertStencilOp(desc.depthStencil.frontFace.stencilFail);
                psoDesc.DepthStencilState.FrontFace.StencilDepthFailOp =
                    ConvertStencilOp(desc.depthStencil.frontFace.stencilDepthFail);
                psoDesc.DepthStencilState.FrontFace.StencilPassOp =
                    ConvertStencilOp(desc.depthStencil.frontFace.stencilPass);
                psoDesc.DepthStencilState.FrontFace.StencilFunc =
                    ConvertCompareOp(desc.depthStencil.frontFace.stencilFunc);

                // Back face stencil
                psoDesc.DepthStencilState.BackFace.StencilFailOp =
                    ConvertStencilOp(desc.depthStencil.backFace.stencilFail);
                psoDesc.DepthStencilState.BackFace.StencilDepthFailOp =
                    ConvertStencilOp(desc.depthStencil.backFace.stencilDepthFail);
                psoDesc.DepthStencilState.BackFace.StencilPassOp =
                    ConvertStencilOp(desc.depthStencil.backFace.stencilPass);
                psoDesc.DepthStencilState.BackFace.StencilFunc =
                    ConvertCompareOp(desc.depthStencil.backFace.stencilFunc);

                // Blend state
                psoDesc.BlendState.AlphaToCoverageEnable = desc.blend.alphaToCoverageEnable;
                psoDesc.BlendState.IndependentBlendEnable = desc.blend.independentBlendEnable;
                for (int i = 0; i < 8; i++)
                {
                    auto& src = desc.blend.renderTargets[i];
                    auto& dst = psoDesc.BlendState.RenderTarget[i];
                    dst.BlendEnable = src.blendEnable;
                    dst.SrcBlend = ConvertBlendFactor(src.srcBlend);
                    dst.DestBlend = ConvertBlendFactor(src.dstBlend);
                    dst.BlendOp = ConvertBlendOp(src.blendOp);
                    dst.SrcBlendAlpha = ConvertBlendFactor(src.srcBlendAlpha);
                    dst.DestBlendAlpha = ConvertBlendFactor(src.dstBlendAlpha);
                    dst.BlendOpAlpha = ConvertBlendOp(src.blendOpAlpha);
                    dst.RenderTargetWriteMask = src.writeMask;
                }

                psoDesc.SampleMask = UINT_MAX;
                psoDesc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
                psoDesc.NumRenderTargets = ClampRenderTargetCount(desc.numRenderTargets);
                for (uint32_t i = 0; i < psoDesc.NumRenderTargets; i++)
                    psoDesc.RTVFormats[i] = ConvertFormat(desc.renderTargetFormats[i]);
                psoDesc.DSVFormat = ConvertFormat(desc.depthStencilFormat);
                psoDesc.SampleDesc.Count = desc.sampleCount;

                ComPtr<ID3D12PipelineState> pso;
                HRESULT hr = m_device->CreateGraphicsPipelineState(&psoDesc, IID_PPV_ARGS(&pso));
                if (FAILED(hr))
                {
                    SPARK_LOG_ERROR(Spark::LogCategory::Graphics, "D3D12: Failed to create PSO");
                    return nullptr;
                }

                auto normalizedDesc = desc;
                normalizedDesc.numRenderTargets = psoDesc.NumRenderTargets;
                return std::make_unique<D3D12PipelineState>(normalizedDesc, std::move(pso), std::move(rootSig));
            }

            // ============================================================================
            // D3D12 DEVICE — DEFERRED GPU RESOURCE RELEASE
            // ============================================================================
            // D3D12 resources may still be referenced by in-flight command lists. Buffers
            // and textures created by this device carry a weak reference to m_releaseQueue
            // and enqueue their ID3D12Resource and descriptor slots from their destructors;
            // ProcessDeferredReleases() frees them once the frame fence passes.

            size_t D3D12Device::GetPendingReleaseCount() const
            {
                return m_releaseQueue ? m_releaseQueue->GetPendingCount() : 0;
            }

            D3D12ValidationCounts D3D12Device::GetValidationCounts() const
            {
                D3D12ValidationCounts counts;
                if (!m_infoQueue)
                    return counts;
                counts.active = true;
                counts.discarded = m_infoQueue->GetNumMessagesDiscardedByMessageCountLimit();

                std::vector<uint64_t> storage; // 8-byte aligned backing for D3D12_MESSAGE
                const UINT64 stored = m_infoQueue->GetNumStoredMessages();
                for (UINT64 i = 0; i < stored; ++i)
                {
                    SIZE_T length = 0;
                    if (FAILED(m_infoQueue->GetMessage(i, nullptr, &length)) || length == 0)
                        continue;
                    storage.assign((length + sizeof(uint64_t) - 1) / sizeof(uint64_t), 0);
                    auto* message = reinterpret_cast<D3D12_MESSAGE*>(storage.data());
                    if (FAILED(m_infoQueue->GetMessage(i, message, &length)))
                        continue;
                    switch (message->Severity)
                    {
                    case D3D12_MESSAGE_SEVERITY_CORRUPTION:
                        ++counts.corruption;
                        break;
                    case D3D12_MESSAGE_SEVERITY_ERROR:
                        ++counts.errors;
                        break;
                    case D3D12_MESSAGE_SEVERITY_WARNING:
                        ++counts.warnings;
                        break;
                    default:
                        break;
                    }
                }
                return counts;
            }

            // ============================================================================
            // D3D12 DEVICE — RESOURCE UPDATES
            // ============================================================================

            void* D3D12Device::MapBuffer(IRHIBuffer* buffer)
            {
                auto* b = static_cast<D3D12Buffer*>(buffer);
                if (!b || !b->IsValid() || !b->GetSize() ||
                    (b->GetDesc().access != RHIBufferAccess::Dynamic &&
                     b->GetDesc().access != RHIBufferAccess::Staging &&
                     b->GetDesc().access != RHIBufferAccess::ReadBack))
                {
                    return nullptr;
                }
                if (b->GetMappedPointer())
                {
                    return b->GetMappedPointer();
                }
                void* mapped = nullptr;
                // Map does not wait for GPU writes. The caller must fence a readback copy
                // before mapping it. A null read range permits reading the entire buffer.
                HRESULT hr = b->GetD3D12Resource()->Map(0, nullptr, &mapped);
                if (FAILED(hr) || !mapped)
                {
                    return nullptr;
                }
                b->SetMappedPointer(mapped);
                return mapped;
            }

            void D3D12Device::UnmapBuffer(IRHIBuffer* buffer)
            {
                auto* b = static_cast<D3D12Buffer*>(buffer);
                if (b && b->GetMappedPointer())
                {
                    const D3D12_RANGE noWrites{};
                    const bool readOnly = b->GetDesc().access == RHIBufferAccess::ReadBack;
                    b->GetD3D12Resource()->Unmap(0, readOnly ? &noWrites : nullptr);
                    b->SetMappedPointer(nullptr);
                }
            }

            void D3D12Device::UpdateBuffer(IRHIBuffer* buffer, const void* data, size_t size, size_t offset)
            {
                auto* b = static_cast<D3D12Buffer*>(buffer);
                if (!b || !data || !size || b->GetDesc().access == RHIBufferAccess::ReadBack)
                {
                    return;
                }
                // Alignment padding is not part of the caller's writable range.
                if (!IsBufferRangeValid(b->GetSize(), offset, size))
                {
                    SPARK_LOG_EVERY_SECONDS(Spark::LogLevel::Error, Spark::LogCategory::Graphics, 5,
                                            "D3D12Device::UpdateBuffer: range [%llu, +%llu) outside '%s' (%llu bytes) "
                                            "- update dropped",
                                            static_cast<unsigned long long>(offset),
                                            static_cast<unsigned long long>(size), b->GetDebugName().c_str(),
                                            static_cast<unsigned long long>(b->GetSize()));
                    return;
                }
                void* mapped = MapBuffer(buffer);
                if (mapped)
                {
                    memcpy(static_cast<uint8_t*>(mapped) + offset, data, size);
                }
            }

            void D3D12Device::UpdateTexture(IRHITexture* texture, const void* data, uint32_t mipLevel,
                                            uint32_t arraySlice)
            {
                auto* t = static_cast<D3D12Texture*>(texture);
                if (!t || !data)
                    return;

                const auto layout = GetTextureUploadLayout(t->GetDesc(), mipLevel);
                if (layout.rows == 0 || layout.rowBytes > UINT32_MAX || !t->GetD3D12Resource())
                    return;

                // The device supplies the aligned pitch and block-aligned footprint for small BC mips.
                const auto resourceDesc = t->GetD3D12Resource()->GetDesc();
                if (mipLevel >= resourceDesc.MipLevels)
                    return;
                const bool is3D = resourceDesc.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE3D;
                const uint32_t sliceCount = is3D ? std::max(1u, uint32_t(resourceDesc.DepthOrArraySize) >> mipLevel)
                                                 : resourceDesc.DepthOrArraySize;
                const bool fullVolume = is3D && arraySlice == ALL_DEPTH_SLICES;
                if (fullVolume)
                    arraySlice = 0;
                if (arraySlice >= sliceCount)
                    return;
                const uint32_t subresource = is3D ? mipLevel : mipLevel + arraySlice * resourceDesc.MipLevels;
                D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
                UINT rows = 0;
                UINT64 rowBytes = 0;
                UINT64 uploadSize = 0;
                m_device->GetCopyableFootprints(&resourceDesc, subresource, 1, 0, &footprint, &rows, &rowBytes,
                                                &uploadSize);
                // A Z slice shares its mip subresource. The source planes are tightly packed.
                if (is3D && !fullVolume)
                    footprint.Footprint.Depth = 1;
                const uint64_t rowPitch = footprint.Footprint.RowPitch;
                if (uploadSize == UINT64_MAX || uploadSize > SIZE_MAX || rows != layout.rows ||
                    rowBytes != layout.rowBytes || rowPitch < rowBytes)
                    return;

                // Create upload buffer
                D3D12_HEAP_PROPERTIES uploadHeap = {};
                uploadHeap.Type = D3D12_HEAP_TYPE_UPLOAD;

                D3D12_RESOURCE_DESC bufDesc = {};
                bufDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
                bufDesc.Width = is3D && !fullVolume ? rowPitch * rows : uploadSize;
                bufDesc.Height = 1;
                bufDesc.DepthOrArraySize = 1;
                bufDesc.MipLevels = 1;
                bufDesc.SampleDesc.Count = 1;
                bufDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

                ComPtr<ID3D12Resource> uploadBuffer;
                HRESULT hr = m_device->CreateCommittedResource(&uploadHeap, D3D12_HEAP_FLAG_NONE, &bufDesc,
                                                               D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
                                                               IID_PPV_ARGS(&uploadBuffer));
                if (FAILED(hr))
                {
                    SPARK_LOG_ERROR(Spark::LogCategory::Graphics, "D3D12: Failed to create texture upload buffer");
                    return;
                }

                // Copy source data into upload buffer row-by-row (respecting alignment)
                uint8_t* mapped = nullptr;
                hr = uploadBuffer->Map(0, nullptr, reinterpret_cast<void**>(&mapped));
                if (FAILED(hr) || !mapped)
                {
                    return;
                }
                for (uint64_t row = 0; row < uint64_t{layout.rows} * footprint.Footprint.Depth; ++row)
                {
                    memcpy(mapped + row * rowPitch, static_cast<const uint8_t*>(data) + row * layout.rowBytes,
                           static_cast<size_t>(layout.rowBytes));
                }
                uploadBuffer->Unmap(0, nullptr);

                // Record copy command
                const bool inFrame = m_immediateCommandList->IsRecording();
                auto* uploadList = inFrame ? m_immediateCommandList.get() : m_uploadCommandList.get();
                if (!inFrame)
                    uploadList->Begin();
                if (!uploadList->IsRecording())
                    return;

                // Flush any pre-existing barriers on the active list so a subresource transition
                // cannot batch into the same ResourceBarrier call as an earlier ALL_SUBRESOURCES barrier.
                uploadList->FlushBarriers();

                // Updating one mip/slice of an already readable texture need not stall all
                // the others. Restore the exact read mask after the copy, including non-pixel reads.
                const auto previous = t->GetCurrentState();
                const bool singleSubresource = (previous & (D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE |
                                                            D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE)) != 0;
                if (singleSubresource)
                {
                    uploadList->QueueTransition(t->GetD3D12Resource(), subresource, previous,
                                                D3D12_RESOURCE_STATE_COPY_DEST);
                }
                else
                {
                    uploadList->RequireState(t, D3D12_RESOURCE_STATE_COPY_DEST);
                }
                uploadList->FlushBarriers();

                D3D12_TEXTURE_COPY_LOCATION srcLoc = {};
                srcLoc.pResource = uploadBuffer.Get();
                srcLoc.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
                srcLoc.PlacedFootprint = footprint;

                D3D12_TEXTURE_COPY_LOCATION dstLoc = {};
                dstLoc.pResource = t->GetD3D12Resource();
                dstLoc.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                dstLoc.SubresourceIndex = subresource;

                uploadList->GetCommandList()->CopyTextureRegion(&dstLoc, 0, 0, is3D ? arraySlice : 0, &srcLoc, nullptr);

                if (singleSubresource)
                {
                    uploadList->QueueTransition(t->GetD3D12Resource(), subresource, D3D12_RESOURCE_STATE_COPY_DEST,
                                                previous);
                }
                else
                {
                    uploadList->RequireState(t, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
                }
                uploadList->FlushBarriers();
                if (inFrame)
                {
                    uploadList->RetainUpload(std::move(uploadBuffer));
                    return;
                }
                uploadList->End();

                // Execute with fence — only waits for this upload, not all GPU work
                std::lock_guard<std::mutex> lock(m_submitMutex);
                ID3D12CommandList* lists[] = {uploadList->GetCommandList()};
                m_directQueue->ExecuteCommandLists(1, lists);
                uint64_t uploadFenceVal = m_frameFence.Signal(m_directQueue.Get());
                m_frameFence.WaitForValue(uploadFenceVal);

                // Queue upload buffer for deferred release at this fence value
                if (m_releaseQueue)
                    m_releaseQueue->EnqueueAtFence(std::move(uploadBuffer), uploadFenceVal);
            }

            // ============================================================================
            // D3D12 DEVICE — COMMAND LISTS
            // ============================================================================

            IRHICommandList* D3D12Device::GetImmediateCommandList()
            {
                return m_immediateCommandList.get();
            }

            std::unique_ptr<IRHICommandList> D3D12Device::CreateDeferredCommandList()
            {
                return std::make_unique<D3D12CommandList>(m_device.Get(), D3D12_COMMAND_LIST_TYPE_DIRECT,
                                                          m_descriptorTables);
            }

            void D3D12Device::ExecuteCommandList(IRHICommandList* commandList)
            {
                auto* cmdList = static_cast<D3D12CommandList*>(commandList);
                if (!cmdList)
                    return;
                std::lock_guard<std::mutex> lock(m_submitMutex);
                ID3D12CommandList* lists[] = {cmdList->GetCommandList()};
                m_directQueue->ExecuteCommandLists(1, lists);
                const uint64_t submissionFence = m_frameFence.Signal(m_directQueue.Get());
                cmdList->RetireDescriptorPages(submissionFence);
                if (m_releaseQueue)
                    cmdList->RetireUploads(*m_releaseQueue, submissionFence);
                m_statistics.drawCalls++;
            }

            // ============================================================================
            // D3D12 DEVICE — FRAME MANAGEMENT
            // ============================================================================

            void D3D12Device::BeginFrame()
            {
                auto& frame = m_frameResources[m_currentFrameIndex];
                m_frameFence.WaitForValue(frame.fenceValue);
                m_immediateCommandList->SetFrameAllocator(frame.commandAllocator.Get());
                ProcessDeferredReleases();
                m_statistics = {};
                // Phase Z Theme 3B: pump the transient allocator each frame.
                m_transientBuffers.BeginFrame(this);
            }

            void D3D12Device::EndFrame()
            {
                // Phase Z Theme 3B: release the frame's transient mapping.
                m_transientBuffers.EndFrame(this);
                MoveToNextFrame();
            }

            void D3D12Device::WaitForIdle()
            {
                std::lock_guard<std::mutex> lock(m_submitMutex);
                uint64_t val = m_frameFence.Signal(m_directQueue.Get());
                m_frameFence.WaitForValue(val);
            }

            void D3D12Device::MoveToNextFrame()
            {
                std::lock_guard<std::mutex> lock(m_submitMutex);
                auto& frame = m_frameResources[m_currentFrameIndex];
                frame.fenceValue = m_frameFence.Signal(m_directQueue.Get());
                m_currentFrameIndex = (m_currentFrameIndex + 1) % MAX_FRAMES_IN_FLIGHT;
            }

            void D3D12Device::ProcessDeferredReleases()
            {
                if (m_releaseQueue)
                    m_releaseQueue->Process();
            }

            std::string D3D12Device::GetDeviceInfo() const
            {
                std::ostringstream ss;
                ss << "=== D3D12 Device ===\n";
                ss << "GPU: " << m_capabilities.deviceName << "\n";
                ss << "Vendor: " << m_capabilities.vendorName << "\n";
                if (m_isSoftwareDevice)
                    ss << "Type: Software (WARP)\n";
                ss << "VRAM: " << (m_capabilities.dedicatedVideoMemory / (1024 * 1024)) << " MB\n";
                ss << "DXR: " << (m_dxrSupported ? "Yes" : "No") << "\n";
                ss << "Mesh Shaders: " << (m_capabilities.meshShaderSupport ? "Yes" : "No") << "\n";
                ss << "Bindless: " << (m_capabilities.bindlessResourceSupport ? "Yes" : "No") << "\n";
                ss << "Enhanced Barriers: " << (m_capabilities.enhancedBarrierSupport ? "Yes" : "No") << "\n";
                ss << "GPU Upload Heaps: " << (m_capabilities.hostImageCopySupport ? "Yes" : "No") << "\n";
                return ss.str();
            }

            // ============================================================================
            // D3D12 DEVICE — ROOT SIGNATURES
            // ============================================================================

            ComPtr<ID3D12RootSignature> D3D12Device::CreateDefaultRootSignature() const
            {
                namespace Layout = DefaultRootLayout;

                // Data volatile: a caller may rewrite a texture or constant buffer between draws
                // of one submission, as D3D11 allows. Descriptors stay static (copied per draw).
                D3D12_DESCRIPTOR_RANGE1 srvRange = {};
                srvRange.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
                srvRange.NumDescriptors = Layout::kShaderResourceSlots;
                srvRange.Flags = D3D12_DESCRIPTOR_RANGE_FLAG_DATA_VOLATILE;

                D3D12_DESCRIPTOR_RANGE1 samplerRange = {};
                samplerRange.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER;
                samplerRange.NumDescriptors = Layout::kSamplerSlots;

                D3D12_DESCRIPTOR_RANGE1 uavRange = {};
                uavRange.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
                uavRange.NumDescriptors = Layout::kUnorderedAccessSlots;
                uavRange.Flags = D3D12_DESCRIPTOR_RANGE_FLAG_DATA_VOLATILE;

                D3D12_ROOT_PARAMETER1 params[Layout::kParameterCount] = {};
                for (uint32_t slot = 0; slot < Layout::kConstantBufferCount; ++slot)
                {
                    params[slot].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
                    params[slot].Descriptor.ShaderRegister = slot;
                    params[slot].Descriptor.Flags = D3D12_ROOT_DESCRIPTOR_FLAG_DATA_VOLATILE;
                    params[slot].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
                }
                const auto table = [&params](uint32_t index, const D3D12_DESCRIPTOR_RANGE1* range)
                {
                    params[index].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
                    params[index].DescriptorTable.NumDescriptorRanges = 1;
                    params[index].DescriptorTable.pDescriptorRanges = range;
                    params[index].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
                };
                table(Layout::kShaderResourceTable, &srvRange);
                table(Layout::kSamplerTable, &samplerRange);
                table(Layout::kUnorderedAccessTable, &uavRange);

                D3D12_VERSIONED_ROOT_SIGNATURE_DESC desc = {};
                desc.Version = D3D_ROOT_SIGNATURE_VERSION_1_1;
                desc.Desc_1_1.NumParameters = Layout::kParameterCount;
                desc.Desc_1_1.pParameters = params;
                desc.Desc_1_1.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;

                ComPtr<ID3DBlob> signature;
                ComPtr<ID3DBlob> error;
                HRESULT hr = D3D12SerializeVersionedRootSignature(&desc, &signature, &error);
                if (FAILED(hr) || !signature)
                    return nullptr;

                ComPtr<ID3D12RootSignature> rootSig;
                hr = m_device->CreateRootSignature(0, signature->GetBufferPointer(), signature->GetBufferSize(),
                                                   IID_PPV_ARGS(&rootSig));
                if (FAILED(hr))
                    return nullptr;
                return rootSig;
            }

            ComPtr<ID3D12RootSignature> D3D12Device::CreateRootSignature(const void* data, size_t dataSize) const
            {
                ComPtr<ID3D12RootSignature> rootSig;
                HRESULT hr = m_device->CreateRootSignature(0, data, dataSize, IID_PPV_ARGS(&rootSig));
                if (FAILED(hr))
                    return nullptr;
                return rootSig;
            }

            // ============================================================================
            // D3D12 DEVICE — FORMAT CONVERSION HELPERS
            // ============================================================================

            DXGI_FORMAT D3D12Device::ConvertFormat(PixelFormat format) const
            {
                return ToTypedFormat(format);
            }

            static DXGI_FORMAT ToTypedFormat(PixelFormat format)
            {
                switch (format)
                {
                case PixelFormat::Unknown:
                    // No attachment (a PSO without depth). Falling through to the RGBA8 default
                    // below turned "no depth buffer" into an invalid DSV format.
                    return DXGI_FORMAT_UNKNOWN;
                case PixelFormat::R8_UNORM:
                    return DXGI_FORMAT_R8_UNORM;
                case PixelFormat::R8_SNORM:
                    return DXGI_FORMAT_R8_SNORM;
                case PixelFormat::R8_UINT:
                    return DXGI_FORMAT_R8_UINT;
                case PixelFormat::R8G8_UNORM:
                    return DXGI_FORMAT_R8G8_UNORM;
                case PixelFormat::R8G8B8A8_UNORM:
                    return DXGI_FORMAT_R8G8B8A8_UNORM;
                case PixelFormat::R8G8B8A8_UNORM_SRGB:
                    return DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
                case PixelFormat::R8G8B8A8_SNORM:
                    return DXGI_FORMAT_R8G8B8A8_SNORM;
                case PixelFormat::B8G8R8A8_UNORM:
                    return DXGI_FORMAT_B8G8R8A8_UNORM;
                case PixelFormat::B8G8R8A8_UNORM_SRGB:
                    return DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
                case PixelFormat::R10G10B10A2_UNORM:
                    return DXGI_FORMAT_R10G10B10A2_UNORM;
                case PixelFormat::R11G11B10_FLOAT:
                    return DXGI_FORMAT_R11G11B10_FLOAT;
                case PixelFormat::R16_FLOAT:
                    return DXGI_FORMAT_R16_FLOAT;
                case PixelFormat::R16_UINT:
                    return DXGI_FORMAT_R16_UINT;
                case PixelFormat::R16G16_FLOAT:
                    return DXGI_FORMAT_R16G16_FLOAT;
                case PixelFormat::R16G16B16A16_FLOAT:
                    return DXGI_FORMAT_R16G16B16A16_FLOAT;
                case PixelFormat::R16G16B16A16_UNORM:
                    return DXGI_FORMAT_R16G16B16A16_UNORM;
                case PixelFormat::R32_FLOAT:
                    return DXGI_FORMAT_R32_FLOAT;
                case PixelFormat::R32_UINT:
                    return DXGI_FORMAT_R32_UINT;
                case PixelFormat::R32G32_FLOAT:
                    return DXGI_FORMAT_R32G32_FLOAT;
                case PixelFormat::R32G32B32_FLOAT:
                    return DXGI_FORMAT_R32G32B32_FLOAT;
                case PixelFormat::R32G32B32A32_FLOAT:
                    return DXGI_FORMAT_R32G32B32A32_FLOAT;
                case PixelFormat::BC1_UNORM:
                    return DXGI_FORMAT_BC1_UNORM;
                case PixelFormat::BC1_UNORM_SRGB:
                    return DXGI_FORMAT_BC1_UNORM_SRGB;
                case PixelFormat::BC2_UNORM:
                    return DXGI_FORMAT_BC2_UNORM;
                case PixelFormat::BC3_UNORM:
                    return DXGI_FORMAT_BC3_UNORM;
                case PixelFormat::BC3_UNORM_SRGB:
                    return DXGI_FORMAT_BC3_UNORM_SRGB;
                case PixelFormat::BC4_UNORM:
                    return DXGI_FORMAT_BC4_UNORM;
                case PixelFormat::BC5_UNORM:
                    return DXGI_FORMAT_BC5_UNORM;
                case PixelFormat::BC6H_UF16:
                    return DXGI_FORMAT_BC6H_UF16;
                case PixelFormat::BC7_UNORM:
                    return DXGI_FORMAT_BC7_UNORM;
                case PixelFormat::BC7_UNORM_SRGB:
                    return DXGI_FORMAT_BC7_UNORM_SRGB;
                case PixelFormat::D16_UNORM:
                    return DXGI_FORMAT_D16_UNORM;
                case PixelFormat::D24_UNORM_S8_UINT:
                    return DXGI_FORMAT_D24_UNORM_S8_UINT;
                case PixelFormat::D32_FLOAT:
                    return DXGI_FORMAT_D32_FLOAT;
                case PixelFormat::D32_FLOAT_S8_UINT:
                    return DXGI_FORMAT_D32_FLOAT_S8X24_UINT;
                default:
                    return DXGI_FORMAT_R8G8B8A8_UNORM;
                }
            }

            D3D12_FILTER D3D12Device::ConvertFilter(const RHISamplerDesc& desc) const
            {
                if (desc.minFilter == RHIFilterMode::Anisotropic)
                    return D3D12_FILTER_ANISOTROPIC;
                bool minLinear = (desc.minFilter == RHIFilterMode::Linear);
                bool magLinear = (desc.magFilter == RHIFilterMode::Linear);
                bool mipLinear = (desc.mipFilter == RHIFilterMode::Linear);
                if (minLinear && magLinear && mipLinear)
                    return D3D12_FILTER_MIN_MAG_MIP_LINEAR;
                if (minLinear && magLinear)
                    return D3D12_FILTER_MIN_MAG_LINEAR_MIP_POINT;
                if (minLinear)
                    return D3D12_FILTER_MIN_LINEAR_MAG_MIP_POINT;
                return D3D12_FILTER_MIN_MAG_MIP_POINT;
            }

            D3D12_TEXTURE_ADDRESS_MODE D3D12Device::ConvertAddressMode(RHIAddressMode mode) const
            {
                switch (mode)
                {
                case RHIAddressMode::Wrap:
                    return D3D12_TEXTURE_ADDRESS_MODE_WRAP;
                case RHIAddressMode::Clamp:
                    return D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
                case RHIAddressMode::Mirror:
                    return D3D12_TEXTURE_ADDRESS_MODE_MIRROR;
                case RHIAddressMode::Border:
                    return D3D12_TEXTURE_ADDRESS_MODE_BORDER;
                case RHIAddressMode::MirrorOnce:
                    return D3D12_TEXTURE_ADDRESS_MODE_MIRROR_ONCE;
                default:
                    return D3D12_TEXTURE_ADDRESS_MODE_WRAP;
                }
            }

            D3D12_COMPARISON_FUNC D3D12Device::ConvertCompareOp(RHICompareOp op) const
            {
                switch (op)
                {
                case RHICompareOp::Never:
                    return D3D12_COMPARISON_FUNC_NEVER;
                case RHICompareOp::Less:
                    return D3D12_COMPARISON_FUNC_LESS;
                case RHICompareOp::Equal:
                    return D3D12_COMPARISON_FUNC_EQUAL;
                case RHICompareOp::LessEqual:
                    return D3D12_COMPARISON_FUNC_LESS_EQUAL;
                case RHICompareOp::Greater:
                    return D3D12_COMPARISON_FUNC_GREATER;
                case RHICompareOp::NotEqual:
                    return D3D12_COMPARISON_FUNC_NOT_EQUAL;
                case RHICompareOp::GreaterEqual:
                    return D3D12_COMPARISON_FUNC_GREATER_EQUAL;
                case RHICompareOp::Always:
                    return D3D12_COMPARISON_FUNC_ALWAYS;
                default:
                    return D3D12_COMPARISON_FUNC_LESS;
                }
            }

            D3D12_STENCIL_OP D3D12Device::ConvertStencilOp(RHIStencilOp op) const
            {
                switch (op)
                {
                case RHIStencilOp::Keep:
                    return D3D12_STENCIL_OP_KEEP;
                case RHIStencilOp::Zero:
                    return D3D12_STENCIL_OP_ZERO;
                case RHIStencilOp::Replace:
                    return D3D12_STENCIL_OP_REPLACE;
                case RHIStencilOp::IncrSat:
                    return D3D12_STENCIL_OP_INCR_SAT;
                case RHIStencilOp::DecrSat:
                    return D3D12_STENCIL_OP_DECR_SAT;
                case RHIStencilOp::Invert:
                    return D3D12_STENCIL_OP_INVERT;
                case RHIStencilOp::IncrWrap:
                    return D3D12_STENCIL_OP_INCR;
                case RHIStencilOp::DecrWrap:
                    return D3D12_STENCIL_OP_DECR;
                default:
                    return D3D12_STENCIL_OP_KEEP;
                }
            }

            D3D12_BLEND D3D12Device::ConvertBlendFactor(RHIBlendFactor factor) const
            {
                switch (factor)
                {
                case RHIBlendFactor::Zero:
                    return D3D12_BLEND_ZERO;
                case RHIBlendFactor::One:
                    return D3D12_BLEND_ONE;
                case RHIBlendFactor::SrcColor:
                    return D3D12_BLEND_SRC_COLOR;
                case RHIBlendFactor::InvSrcColor:
                    return D3D12_BLEND_INV_SRC_COLOR;
                case RHIBlendFactor::SrcAlpha:
                    return D3D12_BLEND_SRC_ALPHA;
                case RHIBlendFactor::InvSrcAlpha:
                    return D3D12_BLEND_INV_SRC_ALPHA;
                case RHIBlendFactor::DstAlpha:
                    return D3D12_BLEND_DEST_ALPHA;
                case RHIBlendFactor::InvDstAlpha:
                    return D3D12_BLEND_INV_DEST_ALPHA;
                case RHIBlendFactor::DstColor:
                    return D3D12_BLEND_DEST_COLOR;
                case RHIBlendFactor::InvDstColor:
                    return D3D12_BLEND_INV_DEST_COLOR;
                default:
                    return D3D12_BLEND_ONE;
                }
            }

            D3D12_BLEND_OP D3D12Device::ConvertBlendOp(RHIBlendOp op) const
            {
                switch (op)
                {
                case RHIBlendOp::Add:
                    return D3D12_BLEND_OP_ADD;
                case RHIBlendOp::Subtract:
                    return D3D12_BLEND_OP_SUBTRACT;
                case RHIBlendOp::RevSubtract:
                    return D3D12_BLEND_OP_REV_SUBTRACT;
                case RHIBlendOp::Min:
                    return D3D12_BLEND_OP_MIN;
                case RHIBlendOp::Max:
                    return D3D12_BLEND_OP_MAX;
                default:
                    return D3D12_BLEND_OP_ADD;
                }
            }

            DXGI_FORMAT D3D12Device::ConvertVertexFormat(RHIVertexFormat format) const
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
                    return DXGI_FORMAT_R32G32B32_FLOAT;
                }
            }

            D3D12_RESOURCE_STATES D3D12Device::GetInitialResourceState(RHIBufferAccess access) const
            {
                switch (access)
                {
                case RHIBufferAccess::Static:
                    return D3D12_RESOURCE_STATE_COMMON;
                case RHIBufferAccess::Dynamic:
                    return D3D12_RESOURCE_STATE_GENERIC_READ;
                case RHIBufferAccess::Staging:
                    return D3D12_RESOURCE_STATE_GENERIC_READ;
                case RHIBufferAccess::ReadBack:
                    return D3D12_RESOURCE_STATE_COPY_DEST;
                default:
                    return D3D12_RESOURCE_STATE_COMMON;
                }
            }

        } // namespace D3D12
    } // namespace RHI
} // namespace Spark

// Clean up local compatibility macros
#undef LOG_ERROR
#undef LOG_INFO

#endif // _WIN32
