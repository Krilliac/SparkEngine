/**
 * @file MaterialSystemWindows.cpp
 * @brief Windows/D3D11 MaterialSystem methods — binding, samplers, GPU state
 *
 * Contains GetSampler, BindMaterial, CreateDefaultMaterials, CreateSampler,
 * PerformPeriodicMaintenance.
 * Platform-independent code (lifecycle, CRUD, metrics) stays in MaterialSystem.cpp.
 * Linux counterpart lives in MaterialSystemLinux.cpp.
 */

#include "Core/Platform.h"
#ifdef SPARK_PLATFORM_WINDOWS

#include "MaterialSystem.h"
#include "../Utils/Hash.h"
#include "../Utils/SparkConsole.h"
#include <chrono>
#include <cstdint>
#include <cstring>

ComPtr<ID3D11SamplerState> MaterialSystem::GetSampler(const TextureSampling& sampling)
{
    size_t hash = HashSampling(sampling);
    auto it = m_samplerCache.find(hash);
    if (it != m_samplerCache.end())
    {
        return it->second;
    }

    ComPtr<ID3D11SamplerState> sampler;
    HRESULT hr = CreateSampler(sampling, &sampler);
    if (SUCCEEDED(hr))
    {
        m_samplerCache[hash] = sampler;
    }
    return sampler;
}

void MaterialSystem::BindMaterial(const std::shared_ptr<Material>& material)
{
    if (!material || !m_context)
    {
        return;
    }

    // Auto-compile if needed
    if (!material->m_compiled && m_device)
    {
        material->CompileMaterial(m_device);
    }

    // Update the constant buffer with current PBR properties (skip Map/Unmap when
    // m_persistentCB's content hash reports unchanged data after initial upload).
    const auto& pbr = material->GetPBRProperties();
    MaterialConstants constants = {};
    constants.albedoColor = pbr.albedoColor;
    constants.metallicFactor = pbr.metallicFactor;
    constants.roughnessFactor = pbr.roughnessFactor;
    constants.normalScale = pbr.normalScale;
    constants.occlusionStrength = pbr.occlusionStrength;
    constants.emissiveColor = pbr.emissiveColor;
    constants.emissiveFactor = pbr.emissiveFactor;
    constants.alphaCutoff = pbr.alphaCutoff;
    constants.indexOfRefraction = pbr.indexOfRefraction;
    constants.pad0 = 0.0f;
    constants.pad1 = 0.0f;

    bool shouldUploadCB = true;
    if (m_persistentCB.IsInitialized() && material->m_constantBuffer)
    {
        const size_t combinedKey =
            Spark::HashCombine(static_cast<size_t>(Spark::FNV1a64(material->GetName())),
                               static_cast<size_t>(reinterpret_cast<uintptr_t>(material->m_constantBuffer.Get())));
        const uint64_t combined64 = static_cast<uint64_t>(combinedKey);
        const uint32_t matId = static_cast<uint32_t>(combined64 ^ (combined64 >> 32));
        const bool newlyRegistered = (m_persistentCB.GetBufferOffset(matId) == UINT32_MAX);
        if (newlyRegistered)
        {
            m_persistentCB.RegisterMaterial(matId);
        }
        const bool dataChanged =
            m_persistentCB.UpdateMaterial(matId, &constants, static_cast<uint32_t>(sizeof(MaterialConstants)));
        shouldUploadCB = newlyRegistered || dataChanged;
    }

    if (material->m_constantBuffer)
    {
        if (shouldUploadCB)
        {
            D3D11_MAPPED_SUBRESOURCE mapped = {};
            HRESULT hr = m_context->Map(material->m_constantBuffer.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped);
            if (SUCCEEDED(hr) && mapped.pData)
            {
                std::memcpy(mapped.pData, &constants, sizeof(MaterialConstants));
                m_context->Unmap(material->m_constantBuffer.Get(), 0);
            }
        }

        ID3D11Buffer* cbuffers[] = {material->m_constantBuffer.Get()};
        m_context->PSSetConstantBuffers(1, 1, cbuffers);
    }

    // Batch all 6 PBR texture SRVs and cached samplers into single D3D11 calls
    // instead of 6 separate per-slot driver round-trips.
    static constexpr MaterialTextureType kSlotTypes[6] = {
        MaterialTextureType::Albedo,    MaterialTextureType::Normal,    MaterialTextureType::Metallic,
        MaterialTextureType::Roughness, MaterialTextureType::Occlusion, MaterialTextureType::Emissive,
    };

    ID3D11ShaderResourceView* srvs[6] = {};
    ID3D11SamplerState* samplers[6] = {};
    bool hasAnySampler = false;
    int boundTextures = 0;
    for (UINT slot = 0; slot < 6; ++slot)
    {
        const MaterialTextureType texType = kSlotTypes[slot];
        if (material->HasTexture(texType))
        {
            const auto& matTex = material->GetTexture(texType);
            if (matTex.enabled && matTex.texture)
            {
                srvs[slot] = matTex.texture.Get();
                ComPtr<ID3D11SamplerState> samp = GetSampler(matTex.sampling);
                samplers[slot] = samp.Get();
                hasAnySampler = hasAnySampler || (samplers[slot] != nullptr);
                boundTextures++;
            }
        }
    }
    m_context->PSSetShaderResources(0, 6, srvs);
    if (hasAnySampler)
    {
        m_context->PSSetSamplers(0, 6, samplers);
    }

    // Set blend state
    if (material->m_blendState)
    {
        const FLOAT blendFactor[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        m_context->OMSetBlendState(material->m_blendState.Get(), blendFactor, 0xFFFFFFFF);
    }

    if (material->m_depthStencilState)
    {
        m_context->OMSetDepthStencilState(material->m_depthStencilState.Get(), 0);
    }

    if (material->m_rasterizerState)
    {
        m_context->RSSetState(material->m_rasterizerState.Get());
    }

    {
        std::lock_guard<std::mutex> lock(m_metricsMutex);
        m_metrics.materialSwitches++;
        m_metrics.textureBinds += boundTextures;
    }
}

HRESULT MaterialSystem::CreateDefaultMaterials()
{
    m_defaultMaterial = std::make_shared<Material>("Default");
    PBRProperties defaultPbr = {};
    defaultPbr.albedoColor = {0.7f, 0.7f, 0.7f, 1.0f};
    defaultPbr.metallicFactor = 0.0f;
    defaultPbr.roughnessFactor = 0.8f;
    defaultPbr.normalScale = 1.0f;
    defaultPbr.occlusionStrength = 1.0f;
    defaultPbr.emissiveColor = {0.0f, 0.0f, 0.0f};
    defaultPbr.emissiveFactor = 0.0f;
    defaultPbr.alphaCutoff = 0.5f;
    defaultPbr.indexOfRefraction = 1.5f;
    m_defaultMaterial->SetPBRProperties(defaultPbr);

    m_errorMaterial = std::make_shared<Material>("Error");
    PBRProperties errorPbr = defaultPbr;
    errorPbr.albedoColor = {1.0f, 0.0f, 1.0f, 1.0f};
    errorPbr.emissiveColor = {0.2f, 0.0f, 0.2f};
    errorPbr.emissiveFactor = 0.5f;
    m_errorMaterial->SetPBRProperties(errorPbr);

    if (m_device)
    {
        m_defaultMaterial->CompileMaterial(m_device);
        m_errorMaterial->CompileMaterial(m_device);
    }

    return S_OK;
}

HRESULT MaterialSystem::CreateSampler(const TextureSampling& sampling, ID3D11SamplerState** sampler)
{
    if (!m_device)
        return E_FAIL;

    D3D11_SAMPLER_DESC desc = {};
    desc.Filter = sampling.filter;
    desc.AddressU = sampling.addressU;
    desc.AddressV = sampling.addressV;
    desc.AddressW = sampling.addressW;
    desc.MaxAnisotropy = sampling.maxAnisotropy;
    desc.MipLODBias = sampling.mipLODBias;
    desc.MinLOD = sampling.minLOD;
    desc.MaxLOD = sampling.maxLOD;
    desc.BorderColor[0] = sampling.borderColor.x;
    desc.BorderColor[1] = sampling.borderColor.y;
    desc.BorderColor[2] = sampling.borderColor.z;
    desc.BorderColor[3] = sampling.borderColor.w;

    return m_device->CreateSamplerState(&desc, sampler);
}

void MaterialSystem::PerformPeriodicMaintenance()
{
    static auto lastMaintenanceTime = std::chrono::high_resolution_clock::now();
    auto currentTime = std::chrono::high_resolution_clock::now();
    auto deltaTime = std::chrono::duration_cast<std::chrono::seconds>(currentTime - lastMaintenanceTime);

    if (deltaTime.count() >= 60)
    {
        lastMaintenanceTime = currentTime;

        if (m_samplerCache.size() > 50)
        {
            Spark::SimpleConsole::GetInstance().LogInfo(
                "MaterialSystem maintenance: " + std::to_string(m_samplerCache.size()) + " samplers in cache");
        }
    }
}

#endif // SPARK_PLATFORM_WINDOWS
