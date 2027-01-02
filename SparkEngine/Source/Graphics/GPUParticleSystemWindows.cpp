/**
 * @file GPUParticleSystemWindows.cpp
 * @brief Windows/D3D11 GPU particle system — compute shader pipeline, buffer management, rendering
 *
 * Contains all D3D11-dependent methods: Initialize, CompileComputeShaders,
 * Shutdown, CreateEmitter, DestroyEmitter, CreateEmitterBuffers, emitter control,
 * Update/DispatchEmitter, BitonicSort, Render, and status queries.
 * Linux counterpart (stubs) lives in GPUParticleSystemLinux.cpp.
 */

#include "Core/Platform.h"
#ifdef SPARK_PLATFORM_WINDOWS

#include "GPUParticleSystem.h"
#include "Utils/LogMacros.h"
#include <d3dcompiler.h>
#include <cstring>
#include <algorithm>
#include <format>
#include <cmath>

static const wchar_t* kEmitShaderPath = L"Shaders/HLSL/Compute/ParticleEmit.hlsl";
static const wchar_t* kSimulateShaderPath = L"Shaders/HLSL/Compute/ParticleSimulate.hlsl";
static const wchar_t* kBitonicSortShaderPath = L"Shaders/HLSL/Compute/ParticleBitonicSort.hlsl";
static const char* kCSEntryPoint = "CSMain";
static const char* kCSShaderModel = "cs_5_0";

static uint32_t NextPowerOfTwo(uint32_t v)
{
    if (v == 0)
        return 1;
    v--;
    v |= v >> 1;
    v |= v >> 2;
    v |= v >> 4;
    v |= v >> 8;
    v |= v >> 16;
    return v + 1;
}

static HRESULT CompileCSFromFile(const wchar_t* path, ID3D11Device* device,
                                 Microsoft::WRL::ComPtr<ID3D11ComputeShader>& outShader,
                                 const char* entryPoint = kCSEntryPoint)
{
    Microsoft::WRL::ComPtr<ID3DBlob> shaderBlob;
    Microsoft::WRL::ComPtr<ID3DBlob> errorBlob;
    UINT compileFlags = 0;
#ifdef _DEBUG
    compileFlags |= D3DCOMPILE_DEBUG | D3DCOMPILE_SKIP_OPTIMIZATION;
#endif
    HRESULT hr = D3DCompileFromFile(path, nullptr, D3D_COMPILE_STANDARD_FILE_INCLUDE, entryPoint, kCSShaderModel,
                                    compileFlags, 0, shaderBlob.GetAddressOf(), errorBlob.GetAddressOf());
    if (FAILED(hr))
        return hr;
    return device->CreateComputeShader(shaderBlob->GetBufferPointer(), shaderBlob->GetBufferSize(), nullptr,
                                       outShader.GetAddressOf());
}

static HRESULT CreateStructuredBuffer(ID3D11Device* device, uint32_t elementCount, uint32_t stride,
                                      const void* initData, UINT bindFlags, UINT uavFlags,
                                      ComPtr<ID3D11Buffer>& outBuffer, ComPtr<ID3D11UnorderedAccessView>& outUAV,
                                      ComPtr<ID3D11ShaderResourceView>* outSRV = nullptr)
{
    D3D11_BUFFER_DESC desc = {};
    desc.ByteWidth = elementCount * stride;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = bindFlags;
    desc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
    desc.StructureByteStride = stride;

    D3D11_SUBRESOURCE_DATA initSub = {};
    initSub.pSysMem = initData;
    HRESULT hr = device->CreateBuffer(&desc, initData ? &initSub : nullptr, outBuffer.GetAddressOf());
    if (FAILED(hr))
        return hr;

    D3D11_UNORDERED_ACCESS_VIEW_DESC uavDesc = {};
    uavDesc.Format = DXGI_FORMAT_UNKNOWN;
    uavDesc.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
    uavDesc.Buffer.NumElements = elementCount;
    uavDesc.Buffer.Flags = uavFlags;
    hr = device->CreateUnorderedAccessView(outBuffer.Get(), &uavDesc, outUAV.GetAddressOf());
    if (FAILED(hr))
        return hr;

    if (outSRV)
    {
        D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc = {};
        srvDesc.Format = DXGI_FORMAT_UNKNOWN;
        srvDesc.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
        srvDesc.Buffer.NumElements = elementCount;
        hr = device->CreateShaderResourceView(outBuffer.Get(), &srvDesc, outSRV->GetAddressOf());
    }
    return hr;
}

// ============================================================================
// Lifecycle
// ============================================================================

HRESULT GPUParticleSystem::Initialize(ID3D11Device* device, ID3D11DeviceContext* context)
{
    if (m_initialized)
        return S_OK;
    if (!device || !context)
        return E_INVALIDARG;
    m_device = device;
    m_context = context;
    HRESULT hr = CompileComputeShaders();
    if (FAILED(hr))
        return hr;
    m_nextEmitterId = 1;
    m_initialized = true;
    SPARK_LOG_INFO(Spark::LogCategory::Graphics, "GPUParticleSystem initialized (D3D11 compute pipeline)");
    return S_OK;
}

HRESULT GPUParticleSystem::CompileComputeShaders()
{
    HRESULT hr = CompileCSFromFile(kEmitShaderPath, m_device, m_emitCS);
    if (FAILED(hr))
        return hr;
    hr = CompileCSFromFile(kSimulateShaderPath, m_device, m_simulateCS);
    if (FAILED(hr))
        return hr;
    hr = CompileCSFromFile(kBitonicSortShaderPath, m_device, m_bitonicSortCS, "CSBitonicSort");
    if (FAILED(hr))
        return hr;
    hr = CompileCSFromFile(kBitonicSortShaderPath, m_device, m_bitonicMergeCS, "CSBitonicMerge");
    if (FAILED(hr))
        return hr;
    m_clearAliveCS = nullptr;
    return S_OK;
}

void GPUParticleSystem::Shutdown()
{
    if (!m_initialized)
        return;
    SPARK_LOG_INFO(Spark::LogCategory::Graphics, "GPUParticleSystem shutting down");
    m_emitters.clear();
    m_emitCS.Reset();
    m_simulateCS.Reset();
    m_bitonicSortCS.Reset();
    m_bitonicMergeCS.Reset();
    m_clearAliveCS.Reset();
    m_device = nullptr;
    m_context = nullptr;
    m_nextEmitterId = 0;
    m_initialized = false;
}

// ============================================================================
// Emitter creation / destruction
// ============================================================================

uint32_t GPUParticleSystem::CreateEmitter(const ParticleEmitterDesc& desc, uint32_t capacity)
{
    if (!m_initialized)
        return UINT32_MAX;

    capacity = std::min(capacity, kMaxGPUParticlesPerEmitter);
    capacity = std::max(capacity, 256u);
    capacity = NextPowerOfTwo(capacity);

    auto emitter = std::make_unique<GPUEmitterResources>();
    emitter->desc = desc;
    emitter->capacity = capacity;
    emitter->playing = desc.playOnAwake;

    HRESULT hr = CreateEmitterBuffers(*emitter);
    if (FAILED(hr))
        return UINT32_MAX;

    uint32_t id = m_nextEmitterId++;
    m_emitters[id] = std::move(emitter);
    SPARK_LOG_INFO(Spark::LogCategory::Graphics, "GPU particle emitter created: id=%u capacity=%u", id, capacity);
    return id;
}

void GPUParticleSystem::DestroyEmitter(uint32_t emitterId)
{
    SPARK_LOG_DEBUG(Spark::LogCategory::Graphics, "GPU particle emitter destroyed: id=%u", emitterId);
    m_emitters.erase(emitterId);
}

void GPUParticleSystem::DestroyAllEmitters()
{
    m_emitters.clear();
}

// ============================================================================
// Buffer creation
// ============================================================================

HRESULT GPUParticleSystem::CreateEmitterBuffers(GPUEmitterResources& emitter)
{
    const uint32_t cap = emitter.capacity;
    const UINT rwFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
    HRESULT hr;

    const std::vector<GPUParticleData> emptyParticles(cap);
    hr = CreateStructuredBuffer(m_device, cap, sizeof(GPUParticleData), emptyParticles.data(), rwFlags, 0,
                                emitter.particleBuffer, emitter.particleUAV, &emitter.particleSRV);
    if (FAILED(hr))
        return hr;

    std::vector<uint32_t> deadIndices(cap);
    for (uint32_t i = 0; i < cap; ++i)
        deadIndices[i] = i;
    hr = CreateStructuredBuffer(m_device, cap, sizeof(uint32_t), deadIndices.data(), D3D11_BIND_UNORDERED_ACCESS,
                                D3D11_BUFFER_UAV_FLAG_APPEND, emitter.deadListBuffer, emitter.deadListUAV);
    if (FAILED(hr))
        return hr;

    hr = CreateStructuredBuffer(m_device, cap, sizeof(uint32_t), nullptr, rwFlags, 0, emitter.aliveListBuffer,
                                emitter.aliveListUAV, &emitter.aliveListSRV);
    if (FAILED(hr))
        return hr;

    hr = CreateStructuredBuffer(m_device, cap, sizeof(uint32_t), nullptr, rwFlags, 0, emitter.aliveListSwapBuffer,
                                emitter.aliveListSwapUAV);
    if (FAILED(hr))
        return hr;

    hr = CreateStructuredBuffer(m_device, cap, sizeof(float), nullptr, rwFlags, 0, emitter.sortKeysBuffer,
                                emitter.sortKeysUAV, &emitter.sortKeysSRV);
    if (FAILED(hr))
        return hr;

    {
        uint32_t initArgs[4] = {6, 0, 0, 0};
        D3D11_BUFFER_DESC bufDesc = {};
        bufDesc.ByteWidth = sizeof(initArgs);
        bufDesc.Usage = D3D11_USAGE_DEFAULT;
        bufDesc.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
        bufDesc.MiscFlags = D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS;
        D3D11_SUBRESOURCE_DATA initData = {};
        initData.pSysMem = initArgs;
        hr = m_device->CreateBuffer(&bufDesc, &initData, emitter.indirectArgsBuffer.GetAddressOf());
        if (FAILED(hr))
            return hr;

        D3D11_UNORDERED_ACCESS_VIEW_DESC uavDesc = {};
        uavDesc.Format = DXGI_FORMAT_R32_UINT;
        uavDesc.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
        uavDesc.Buffer.NumElements = 4;
        hr = m_device->CreateUnorderedAccessView(emitter.indirectArgsBuffer.Get(), &uavDesc,
                                                 emitter.indirectArgsUAV.GetAddressOf());
        if (FAILED(hr))
            return hr;
    }

    {
        D3D11_BUFFER_DESC bufDesc = {};
        bufDesc.ByteWidth = sizeof(GPUParticleEmitterCB);
        bufDesc.Usage = D3D11_USAGE_DYNAMIC;
        bufDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        bufDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        hr = m_device->CreateBuffer(&bufDesc, nullptr, emitter.emitterCBBuffer.GetAddressOf());
        if (FAILED(hr))
            return hr;
    }

    // Initialize the consume counter to the number of free particle indices.
    ID3D11UnorderedAccessView* deadUAV = emitter.deadListUAV.Get();
    const UINT deadCount = cap;
    m_context->CSSetUnorderedAccessViews(1, 1, &deadUAV, &deadCount);
    ID3D11UnorderedAccessView* nullUAV = nullptr;
    m_context->CSSetUnorderedAccessViews(1, 1, &nullUAV, nullptr);
    emitter.initialized = true;
    return S_OK;
}

// ============================================================================
// Emitter control
// ============================================================================

void GPUParticleSystem::SetEmitterPosition(uint32_t emitterId, const XMFLOAT3& position)
{
    auto it = m_emitters.find(emitterId);
    if (it != m_emitters.end())
        it->second->position = position;
}

void GPUParticleSystem::SetEmitterPlaying(uint32_t emitterId, bool playing)
{
    auto it = m_emitters.find(emitterId);
    if (it != m_emitters.end())
        it->second->playing = playing;
}

// ============================================================================
// Update: dispatch compute pipeline
// ============================================================================

void GPUParticleSystem::Update(float deltaTime)
{
    if (!m_initialized)
        return;
    for (auto& [id, emitter] : m_emitters)
    {
        if (emitter->playing && emitter->initialized)
            DispatchEmitter(*emitter, deltaTime);
    }
}

void GPUParticleSystem::DispatchEmitter(GPUEmitterResources& emitter, float deltaTime)
{
    if (!std::isfinite(deltaTime) || deltaTime <= 0.0f || !std::isfinite(emitter.desc.emissionRate) ||
        emitter.desc.emissionRate < 0.0f)
    {
        return;
    }
    // The CB and dispatch use the same pending count before retaining the fraction.
    const double pending = double(emitter.emissionAccumulator) + double(emitter.desc.emissionRate) * deltaTime;
    const uint32_t emitCount = static_cast<uint32_t>(std::min(pending, double(emitter.capacity)));
    if (!UpdateEmitterCB(emitter, deltaTime, emitCount))
        return;
    emitter.emissionAccumulator = static_cast<float>(pending - std::floor(pending));
    emitter.elapsedTime += deltaTime;

    ID3D11Buffer* cbs[] = {emitter.emitterCBBuffer.Get()};
    if (emitCount > 0)
    {
        // Emission also checks this GPU-side count before consuming a free index.
        m_context->CopyStructureCount(emitter.indirectArgsBuffer.Get(), 12, emitter.deadListUAV.Get());
        m_context->CSSetShader(m_emitCS.Get(), nullptr, 0);
        m_context->CSSetConstantBuffers(0, 1, cbs);
        ID3D11UnorderedAccessView* uavs[] = {emitter.particleUAV.Get(), emitter.deadListUAV.Get(),
                                             emitter.indirectArgsUAV.Get()};
        m_context->CSSetUnorderedAccessViews(0, 3, uavs, nullptr);
        m_context->Dispatch((emitCount + kParticleThreadGroupSize - 1) / kParticleThreadGroupSize, 1, 1);
    }

    ID3D11UnorderedAccessView* nullUAVs[6] = {};
    m_context->CSSetUnorderedAccessViews(0, 6, nullUAVs, nullptr);
    const uint32_t args[4] = {6, 0, 0, 0};
    m_context->UpdateSubresource(emitter.indirectArgsBuffer.Get(), 0, nullptr, args, 0, 0);
    m_context->CSSetShader(m_simulateCS.Get(), nullptr, 0);
    m_context->CSSetConstantBuffers(0, 1, cbs);
    ID3D11Buffer* nullCBs[2] = {};
    m_context->CSSetConstantBuffers(1, 2, nullCBs);
    ID3D11UnorderedAccessView* uavs[] = {emitter.particleUAV.Get(), emitter.deadListUAV.Get(),
                                         emitter.indirectArgsUAV.Get(), emitter.aliveListUAV.Get()};
    m_context->CSSetUnorderedAccessViews(0, 4, uavs, nullptr);
    m_context->Dispatch((emitter.capacity + kParticleThreadGroupSize - 1) / kParticleThreadGroupSize, 1, 1);
    m_context->CSSetUnorderedAccessViews(0, 6, nullUAVs, nullptr);
    m_context->CSSetShader(nullptr, nullptr, 0);
}

void GPUParticleSystem::DispatchBitonicSort(GPUEmitterResources& emitter)
{
    // Render-thread only. Reuse this emitter's dynamic CB after simulation.
    // Each dispatch handles disjoint compare pairs, with dispatch boundaries
    // providing synchronization for the next global bitonic stage.
    m_context->CSSetShader(m_bitonicMergeCS.Get(), nullptr, 0);
    ID3D11Buffer* cb = emitter.emitterCBBuffer.Get();
    m_context->CSSetConstantBuffers(0, 1, &cb);
    ID3D11UnorderedAccessView* uavs[] = {emitter.sortKeysUAV.Get(), emitter.aliveListUAV.Get(),
                                         emitter.indirectArgsUAV.Get()};
    m_context->CSSetUnorderedAccessViews(0, 3, uavs, nullptr);
    for (uint32_t level = 2; level <= emitter.capacity; level <<= 1)
    {
        for (uint32_t mask = level >> 1; mask != 0; mask >>= 1)
        {
            const uint32_t constants[4] = {level, mask, emitter.capacity, 0};
            D3D11_MAPPED_SUBRESOURCE mapped = {};
            if (FAILED(m_context->Map(cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
            {
                ID3D11UnorderedAccessView* nullUAVs[3] = {};
                m_context->CSSetUnorderedAccessViews(0, 3, nullUAVs, nullptr);
                return;
            }
            std::memcpy(mapped.pData, constants, sizeof(constants));
            m_context->Unmap(cb, 0);
            m_context->Dispatch((emitter.capacity + 1023) / 1024, 1, 1);
        }
    }
    ID3D11UnorderedAccessView* nullUAVs[3] = {};
    m_context->CSSetUnorderedAccessViews(0, 3, nullUAVs, nullptr);
}

bool GPUParticleSystem::UpdateEmitterCB(GPUEmitterResources& emitter, float deltaTime, uint32_t emitCount)
{
    D3D11_MAPPED_SUBRESOURCE mapped = {};
    HRESULT hr = m_context->Map(emitter.emitterCBBuffer.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped);
    if (FAILED(hr))
        return false;
    if (!mapped.pData)
    {
        m_context->Unmap(emitter.emitterCBBuffer.Get(), 0);
        return false;
    }

    GPUParticleEmitterCB cb = {};
    cb.emitterPosition = emitter.position;
    cb.deltaTime = deltaTime;
    cb.gravity = emitter.desc.gravity;
    cb.drag = emitter.desc.drag;
    cb.emissionRate = emitter.desc.emissionRate;
    cb.shapeRadius = emitter.desc.shapeRadius;
    cb.coneAngle = emitter.desc.coneAngle;
    cb.maxParticles = emitter.capacity;
    cb.lifetimeRange = {emitter.desc.lifetime.min, emitter.desc.lifetime.max, emitter.desc.startSpeed.min,
                        emitter.desc.startSpeed.max};
    cb.sizeRange = {emitter.desc.startSize.min, emitter.desc.startSize.max, emitter.desc.startRotation.min,
                    emitter.desc.startRotation.max};
    cb.rotSpeedRange = {emitter.desc.rotationSpeed.min, emitter.desc.rotationSpeed.max, 0.0f, 0.0f};
    cb.emitCount = emitCount;
    cb.emitterShape = static_cast<uint32_t>(emitter.desc.shape);
    cb.gravityMultiplier = emitter.desc.gravityMultiplier;
    cb.totalTime = emitter.elapsedTime;

    std::memcpy(mapped.pData, &cb, sizeof(GPUParticleEmitterCB));
    m_context->Unmap(emitter.emitterCBBuffer.Get(), 0);
    return true;
}

void GPUParticleSystem::DispatchCS(ID3D11ComputeShader* shader, uint32_t threadGroupCountX)
{
    m_context->CSSetShader(shader, nullptr, 0);
    m_context->Dispatch(threadGroupCountX, 1, 1);
}

// ============================================================================
// Render
// ============================================================================

void GPUParticleSystem::Render(const XMMATRIX& view, const XMMATRIX& projection)
{
    if (!m_initialized)
        return;
    (void)projection;
    // For row-vector transforms the third column gives LH view-space depth.
    XMFLOAT4 viewDepth;
    XMStoreFloat4(&viewDepth, XMMatrixTranspose(view).r[2]);
    for (const auto& [id, emitter] : m_emitters)
    {
        if (!emitter->playing || !emitter->initialized)
            continue;

        // Simulation does not know the active camera. Build keys before each view's draw.
        struct alignas(16) KeyConstants
        {
            uint32_t level, mask, count, padding;
            XMFLOAT4 depth;
        };
        const KeyConstants keys{0, 0, emitter->capacity, 0, viewDepth};
        auto* cb = emitter->emitterCBBuffer.Get();
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(m_context->Map(cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
        {
            continue;
        }
        std::memcpy(mapped.pData, &keys, sizeof(keys));
        m_context->Unmap(cb, 0);
        m_context->CSSetConstantBuffers(0, 1, &cb);
        m_context->CSSetShaderResources(0, 1, emitter->particleSRV.GetAddressOf());
        ID3D11UnorderedAccessView* views[] = {emitter->sortKeysUAV.Get(), emitter->aliveListUAV.Get(),
                                              emitter->indirectArgsUAV.Get()};
        m_context->CSSetUnorderedAccessViews(0, 3, views, nullptr);
        DispatchCS(m_bitonicSortCS.Get(), (emitter->capacity + 1023) / 1024);
        DispatchBitonicSort(*emitter);
        ID3D11ShaderResourceView* nullResource = nullptr;
        m_context->CSSetShaderResources(0, 1, &nullResource);
        m_context->CSSetShader(nullptr, nullptr, 0);

        ID3D11ShaderResourceView* srvs[] = {emitter->particleSRV.Get(), emitter->aliveListSRV.Get()};
        m_context->VSSetShaderResources(0, 2, srvs);
        m_context->DrawInstancedIndirect(emitter->indirectArgsBuffer.Get(), 0);

        ID3D11ShaderResourceView* nullSRVs[2] = {nullptr, nullptr};
        m_context->VSSetShaderResources(0, 2, nullSRVs);
    }
}

// ============================================================================
// Queries
// ============================================================================

uint32_t GPUParticleSystem::GetEmitterCount() const
{
    return static_cast<uint32_t>(m_emitters.size());
}

std::string GPUParticleSystem::GetStatus() const
{
    if (!m_initialized)
        return "GPU Particle System: Not initialized\n";

    std::string status = "GPU Particle System:\n";
    uint32_t totalCapacity = 0;
    size_t gpuMemory = 0;

    for (const auto& [id, emitter] : m_emitters)
    {
        totalCapacity += emitter->capacity;
        gpuMemory += emitter->capacity * (sizeof(GPUParticleData) + sizeof(uint32_t) * 5);
        gpuMemory += sizeof(uint32_t) * 4 + sizeof(GPUParticleEmitterCB);
    }

    status += std::format("  Emitters:          {}\n", m_emitters.size());
    status += std::format("  Total capacity:    {}\n", totalCapacity);
    status += std::format("  GPU memory (est):  {} KB\n", gpuMemory / 1024);

    for (const auto& [id, emitter] : m_emitters)
    {
        status += std::format("  [{}] \"{}\": cap={}, playing={}, elapsed={:.1f}s\n", id, emitter->desc.name,
                              emitter->capacity, emitter->playing, emitter->elapsedTime);
    }
    return status;
}

#endif // SPARK_PLATFORM_WINDOWS
