/**
 * @file FroxelVolumetricFog.cpp
 * @brief CPU reference implementation of froxel-based volumetric fog
 *
 * Three-pass pipeline:
 * 1. InjectMedia  - fill froxel grid with extinction/inscattering from global
 *                   fog parameters and overlapping local fog volumes
 * 2. ScatterLight - evaluate point lights per froxel using Henyey-Greenstein
 *                   phase function and distance attenuation
 * 3. Integrate    - front-to-back Beer-Lambert ray march per screen column
 *
 * Temporal filtering blends with the previous frame to reduce noise.
 * QueryFog provides trilinear-interpolated fog lookup for final compositing.
 *
 * GPU implementation: each pass maps to a compute shader dispatch over
 * the 3D froxel grid (gridWidth x gridHeight x gridDepth).
 */

#include "FroxelVolumetricFog.h"
#include "Utils/LogMacros.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace Spark::Graphics
{
    namespace
    {
        uint16_t PackFloat32ToFloat16(float value) noexcept
        {
            if (!std::isfinite(value))
            {
                return 0u;
            }
            // Clamp to finite binary16 dynamic range [-65504, +65504] so HDR
            // inscattering spikes saturate cleanly rather than encoding Inf.
            value = std::clamp(value, -65504.0f, 65504.0f);

            uint32_t bits = 0;
            std::memcpy(&bits, &value, sizeof(bits));

            const uint32_t sign = (bits >> 16) & 0x8000u;
            int32_t exp = static_cast<int32_t>((bits >> 23) & 0xFFu) - 127 + 15;
            uint32_t mantissa = bits & 0x007FFFFFu;

            if (exp <= 0)
            {
                if (exp < -10)
                {
                    return static_cast<uint16_t>(sign);
                }
                mantissa |= 0x00800000u;
                const uint32_t shift = static_cast<uint32_t>(14 - exp);
                const uint32_t halfMantissa = (mantissa + (1u << (shift - 1))) >> shift;
                return static_cast<uint16_t>(sign | halfMantissa);
            }
            if (exp >= 31)
            {
                return static_cast<uint16_t>(sign | 0x7BFFu);
            }

            const uint32_t rounded = mantissa + 0x00001000u;
            if (rounded & 0x00800000u)
            {
                ++exp;
                if (exp >= 31)
                {
                    return static_cast<uint16_t>(sign | 0x7BFFu);
                }
                return static_cast<uint16_t>(sign | (static_cast<uint32_t>(exp) << 10));
            }
            return static_cast<uint16_t>(sign | (static_cast<uint32_t>(exp) << 10) | (rounded >> 13));
        }
    } // namespace

    bool FroxelVolumetricFog::Initialize(const FroxelFogSettings& settings)
    {
        if (settings.gridWidth == 0 || settings.gridHeight == 0 || settings.gridDepth == 0)
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Graphics,
                            "FroxelVolumetricFog::Initialize: invalid zero grid dimension (%ux%ux%u)",
                            settings.gridWidth, settings.gridHeight, settings.gridDepth);
            return false;
        }

        uint64_t total64 = static_cast<uint64_t>(settings.gridWidth) * settings.gridHeight;
        // Check before the third multiplication, which can overflow even uint64_t.
        if (total64 > (UINT32_MAX / 4u) / settings.gridDepth)
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Graphics, "FroxelVolumetricFog::Initialize: grid size overflow");
            return false;
        }
        total64 *= settings.gridDepth;

        m_settings = settings;
        m_settings.nearPlane = std::max(settings.nearPlane, 1.0e-4f);
        m_settings.farPlane = std::max(settings.farPlane, m_settings.nearPlane + 1.0e-4f);
        m_settings.logDistribution = std::clamp(settings.logDistribution, 0.0f, 1.0f);

        uint32_t total = static_cast<uint32_t>(total64);
        m_currentGrid.assign(total, FroxelData{});
        m_historyGrid.assign(total, FroxelData{});
        m_integratedGrid.assign(total, FroxelData{});
        m_uploadScratchFp16.clear();
        m_frameCount = 0;
        m_initialized = true;
        SPARK_LOG_INFO(Spark::LogCategory::Graphics,
                       "FroxelVolumetricFog initialized: grid %ux%ux%u (%u froxels), near=%.1f far=%.1f",
                       m_settings.gridWidth, m_settings.gridHeight, m_settings.gridDepth, total, m_settings.nearPlane,
                       m_settings.farPlane);
        return true;
    }

    void FroxelVolumetricFog::Shutdown()
    {
        SPARK_LOG_INFO(Spark::LogCategory::Graphics, "FroxelVolumetricFog shutting down (%u frames processed)",
                       m_frameCount);
        m_gpuFogVolumeTexture.reset();
        m_gpuConstantBuffer.reset();
        m_uploadScratchFp16.clear();
        m_currentGrid.clear();
        m_historyGrid.clear();
        m_integratedGrid.clear();
        m_initialized = false;
    }

    float FroxelVolumetricFog::SliceToDepth(uint32_t slice) const
    {
        const float nearZ = std::max(m_settings.nearPlane, 1.0e-4f);
        const float farZ = std::max(m_settings.farPlane, nearZ + 1.0e-4f);
        if (m_settings.gridDepth == 0)
        {
            return nearZ;
        }

        const float t = (static_cast<float>(slice) + 0.5f) / static_cast<float>(m_settings.gridDepth);
        const float blend = std::clamp(m_settings.logDistribution, 0.0f, 1.0f);

        const float linearDepth = nearZ + t * (farZ - nearZ);
        const float logDepth = nearZ * std::pow(farZ / nearZ, t);

        return std::lerp(linearDepth, logDepth, blend);
    }

    float FroxelVolumetricFog::DepthToSlice(float depth) const
    {
        if (m_settings.gridDepth == 0)
        {
            return 0.0f;
        }

        const float nearZ = std::max(m_settings.nearPlane, 1.0e-4f);
        const float farZ = std::max(m_settings.farPlane, nearZ + 1.0e-4f);
        if (!std::isfinite(depth) || depth <= nearZ)
        {
            return 0.0f;
        }
        if (depth >= farZ)
        {
            return static_cast<float>(m_settings.gridDepth);
        }

        const float clampedDepth = std::clamp(depth, nearZ, farZ);
        const float blend = std::clamp(m_settings.logDistribution, 0.0f, 1.0f);

        float t = 0.0f;
        if (blend <= 0.0f)
        {
            t = (clampedDepth - nearZ) / (farZ - nearZ);
        }
        else if (blend >= 1.0f)
        {
            const float logDenom = std::log(farZ / nearZ);
            t = (logDenom > 1.0e-6f) ? (std::log(clampedDepth / nearZ) / logDenom)
                                     : ((clampedDepth - nearZ) / (farZ - nearZ));
        }
        else
        {
            // SliceToDepth blends linearDepth(t) and logDepth(t) in depth space,
            // which is strictly increasing on [0, 1]; invert via monotone bisection.
            const float ratio = farZ / nearZ;
            float lo = 0.0f;
            float hi = 1.0f;
            for (int iter = 0; iter < 16; ++iter)
            {
                const float mid = 0.5f * (lo + hi);
                const float midLinear = nearZ + mid * (farZ - nearZ);
                const float midLog = nearZ * std::pow(ratio, mid);
                const float midDepth = std::lerp(midLinear, midLog, blend);
                if (midDepth < clampedDepth)
                {
                    lo = mid;
                }
                else
                {
                    hi = mid;
                }
            }
            t = 0.5f * (lo + hi);
        }

        return std::clamp(t, 0.0f, 1.0f) * static_cast<float>(m_settings.gridDepth);
    }

    void FroxelVolumetricFog::InjectMedia(const FogVolume* volumes, int volumeCount)
    {
        if (!m_initialized)
        {
            return;
        }
        SPARK_LOG_TRACE(Spark::LogCategory::Graphics, "FroxelFog InjectMedia: %d local fog volumes", volumeCount);

        uint32_t w = m_settings.gridWidth;
        uint32_t h = m_settings.gridHeight;
        uint32_t d = m_settings.gridDepth;

        for (uint32_t z = 0; z < d; ++z)
        {
            float depth = SliceToDepth(z);

            for (uint32_t y = 0; y < h; ++y)
            {
                for (uint32_t x = 0; x < w; ++x)
                {
                    uint32_t idx = FroxelIndex(x, y, z);
                    FroxelData& froxel = m_currentGrid[idx];

                    // Base media from global settings
                    froxel.extinction = m_settings.globalDensity;
                    froxel.inscatterR = m_settings.ambientR * m_settings.globalScattering;
                    froxel.inscatterG = m_settings.ambientG * m_settings.globalScattering;
                    froxel.inscatterB = m_settings.ambientB * m_settings.globalScattering;

                    // Approximate world position (assumes identity view for reference)
                    float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(w);
                    float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(h);
                    float worldX = (u * 2.0f - 1.0f) * depth;
                    float worldY = (v * 2.0f - 1.0f) * depth;
                    float worldZ = depth;

                    // Accumulate local fog volumes with smooth edge falloff
                    if (volumes && volumeCount > 0)
                    {
                        for (int vi = 0; vi < volumeCount; ++vi)
                        {
                            const FogVolume& vol = volumes[vi];
                            if (vol.extentX <= 1.0e-6f || vol.extentY <= 1.0e-6f || vol.extentZ <= 1.0e-6f)
                            {
                                continue;
                            }
                            float dx = std::abs(worldX - vol.posX);
                            float dy = std::abs(worldY - vol.posY);
                            float dz = std::abs(worldZ - vol.posZ);

                            if (dx <= vol.extentX && dy <= vol.extentY && dz <= vol.extentZ)
                            {
                                float fx = 1.0f - (dx / vol.extentX);
                                float fy = 1.0f - (dy / vol.extentY);
                                float fz = 1.0f - (dz / vol.extentZ);
                                float falloff = fx * fy * fz;

                                froxel.extinction += vol.density * falloff;
                                float scatter = vol.scattering * falloff;
                                froxel.inscatterR += scatter;
                                froxel.inscatterG += scatter;
                                froxel.inscatterB += scatter;
                            }
                        }
                    }
                }
            }
        }
    }

    void FroxelVolumetricFog::ScatterLight(const FroxelLight* lights, int lightCount, float cameraPosX,
                                           float cameraPosY, float cameraPosZ)
    {
        if (!m_initialized || !lights || lightCount <= 0)
        {
            return;
        }

        uint32_t w = m_settings.gridWidth;
        uint32_t h = m_settings.gridHeight;
        uint32_t d = m_settings.gridDepth;

        for (uint32_t z = 0; z < d; ++z)
        {
            float depth = SliceToDepth(z);

            for (uint32_t y = 0; y < h; ++y)
            {
                for (uint32_t x = 0; x < w; ++x)
                {
                    uint32_t idx = FroxelIndex(x, y, z);
                    FroxelData& froxel = m_currentGrid[idx];

                    float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(w);
                    float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(h);
                    float worldX = (u * 2.0f - 1.0f) * depth;
                    float worldY = (v * 2.0f - 1.0f) * depth;
                    float worldZ = depth;

                    // View direction from camera to froxel center
                    float viewDirX = worldX - cameraPosX;
                    float viewDirY = worldY - cameraPosY;
                    float viewDirZ = worldZ - cameraPosZ;
                    float viewLen = std::sqrt(viewDirX * viewDirX + viewDirY * viewDirY + viewDirZ * viewDirZ);
                    if (viewLen > 0.0001f)
                    {
                        viewDirX /= viewLen;
                        viewDirY /= viewLen;
                        viewDirZ /= viewLen;
                    }

                    for (int li = 0; li < lightCount; ++li)
                    {
                        const FroxelLight& light = lights[li];

                        float toX = light.posX - worldX;
                        float toY = light.posY - worldY;
                        float toZ = light.posZ - worldZ;
                        float dist = std::sqrt(toX * toX + toY * toY + toZ * toZ);

                        if (dist > light.radius || dist < 0.001f)
                        {
                            continue;
                        }

                        // Normalized light direction
                        float lx = toX / dist;
                        float ly = toY / dist;
                        float lz = toZ / dist;

                        // Henyey-Greenstein phase function
                        float cosTheta = viewDirX * lx + viewDirY * ly + viewDirZ * lz;
                        float phase = HenyeyGreenstein(cosTheta, m_settings.phaseG);

                        // Smooth inverse-square attenuation with radius falloff
                        float normDist = dist / light.radius;
                        float attenuation = std::max(0.0f, 1.0f - normDist * normDist);
                        attenuation *= attenuation;
                        attenuation *= light.intensity / (dist * dist + 1.0f);

                        float scatter = froxel.extinction * phase * attenuation;
                        froxel.inscatterR += light.colorR * scatter;
                        froxel.inscatterG += light.colorG * scatter;
                        froxel.inscatterB += light.colorB * scatter;
                    }
                }
            }
        }
    }

    void FroxelVolumetricFog::TemporalFilter(float motionScale)
    {
        if (!m_initialized)
        {
            return;
        }

        m_frameCount++;
        uint32_t total = m_settings.gridWidth * m_settings.gridHeight * m_settings.gridDepth;

        float blend = m_settings.temporalBlend;

        // Reduce history blend when the camera is moving fast
        if (motionScale > m_settings.temporalRejectionThreshold)
        {
            float rejection = std::exp(-motionScale * 10.0f);
            blend *= rejection;
        }

        for (uint32_t i = 0; i < total; ++i)
        {
            if (m_frameCount <= 1)
            {
                m_historyGrid[i] = m_currentGrid[i];
            }
            else
            {
                FroxelData& curr = m_currentGrid[i];
                FroxelData& hist = m_historyGrid[i];

                hist.inscatterR = std::lerp(curr.inscatterR, hist.inscatterR, blend);
                hist.inscatterG = std::lerp(curr.inscatterG, hist.inscatterG, blend);
                hist.inscatterB = std::lerp(curr.inscatterB, hist.inscatterB, blend);
                hist.extinction = std::lerp(curr.extinction, hist.extinction, blend);

                curr = hist;
            }
        }
    }

    void FroxelVolumetricFog::Integrate()
    {
        if (!m_initialized)
        {
            return;
        }

        uint32_t w = m_settings.gridWidth;
        uint32_t h = m_settings.gridHeight;
        uint32_t d = m_settings.gridDepth;

        // Front-to-back ray march per screen-space column
        for (uint32_t y = 0; y < h; ++y)
        {
            for (uint32_t x = 0; x < w; ++x)
            {
                float accumR = 0.0f;
                float accumG = 0.0f;
                float accumB = 0.0f;
                float transmittance = 1.0f;
                float prevDepth = m_settings.nearPlane;

                for (uint32_t z = 0; z < d; ++z)
                {
                    uint32_t idx = FroxelIndex(x, y, z);
                    const FroxelData& froxel = m_currentGrid[idx];

                    float currDepth = SliceToDepth(z);
                    float sliceThickness = currDepth - prevDepth;
                    prevDepth = currDepth;

                    // Beer-Lambert transmittance for this slice
                    float opticalDepth = froxel.extinction * sliceThickness;
                    float sliceTransmittance = std::exp(-opticalDepth);

                    // Analytical integration of inscattered light
                    float integrationFactor = (froxel.extinction > 0.0001f)
                                                  ? (1.0f - sliceTransmittance) / froxel.extinction
                                                  : sliceThickness;

                    accumR += transmittance * froxel.inscatterR * integrationFactor;
                    accumG += transmittance * froxel.inscatterG * integrationFactor;
                    accumB += transmittance * froxel.inscatterB * integrationFactor;

                    transmittance *= sliceTransmittance;

                    // Store integrated result for this depth slice
                    m_integratedGrid[idx].inscatterR = accumR;
                    m_integratedGrid[idx].inscatterG = accumG;
                    m_integratedGrid[idx].inscatterB = accumB;
                    m_integratedGrid[idx].extinction = transmittance;
                }
            }
        }
    }

    FroxelFogResult FroxelVolumetricFog::QueryFog(float u, float v, float depth) const
    {
        FroxelFogResult result{};
        if (!m_initialized)
        {
            return result;
        }

        result.transmittance = 0.0f;

        const float safeU = std::isfinite(u) ? std::clamp(u, 0.0f, 1.0f) : 0.5f;
        const float safeV = std::isfinite(v) ? std::clamp(v, 0.0f, 1.0f) : 0.5f;
        float sliceF = DepthToSlice(depth);
        float fx = safeU * static_cast<float>(m_settings.gridWidth) - 0.5f;
        float fy = safeV * static_cast<float>(m_settings.gridHeight) - 0.5f;
        float fz = sliceF - 0.5f;

        // Trilinear interpolation across the 8 surrounding froxels
        int x0 = std::clamp(static_cast<int>(fx), 0, static_cast<int>(m_settings.gridWidth - 1));
        int y0 = std::clamp(static_cast<int>(fy), 0, static_cast<int>(m_settings.gridHeight - 1));
        int z0 = std::clamp(static_cast<int>(fz), 0, static_cast<int>(m_settings.gridDepth - 1));
        int x1 = std::min(x0 + 1, static_cast<int>(m_settings.gridWidth - 1));
        int y1 = std::min(y0 + 1, static_cast<int>(m_settings.gridHeight - 1));
        int z1 = std::min(z0 + 1, static_cast<int>(m_settings.gridDepth - 1));

        float wx = std::clamp(fx - x0, 0.0f, 1.0f);
        float wy = std::clamp(fy - y0, 0.0f, 1.0f);
        float wz = std::clamp(fz - z0, 0.0f, 1.0f);

        // 8-corner trilinear weights
        float weights[8] = {
            (1 - wx) * (1 - wy) * (1 - wz), wx * (1 - wy) * (1 - wz), (1 - wx) * wy * (1 - wz), wx * wy * (1 - wz),
            (1 - wx) * (1 - wy) * wz,       wx * (1 - wy) * wz,       (1 - wx) * wy * wz,       wx * wy * wz,
        };

        uint32_t indices[8] = {
            FroxelIndex(x0, y0, z0), FroxelIndex(x1, y0, z0), FroxelIndex(x0, y1, z0), FroxelIndex(x1, y1, z0),
            FroxelIndex(x0, y0, z1), FroxelIndex(x1, y0, z1), FroxelIndex(x0, y1, z1), FroxelIndex(x1, y1, z1),
        };

        for (int i = 0; i < 8; ++i)
        {
            const FroxelData& f = m_integratedGrid[indices[i]];
            result.fogR += f.inscatterR * weights[i];
            result.fogG += f.inscatterG * weights[i];
            result.fogB += f.inscatterB * weights[i];
            result.transmittance += f.extinction * weights[i];
        }

        result.transmittance = std::clamp(result.transmittance, 0.0f, 1.0f);
        return result;
    }

    float FroxelVolumetricFog::HenyeyGreenstein(float cosTheta, float g)
    {
        float g2 = g * g;
        float denom = 1.0f + g2 - 2.0f * g * cosTheta;
        if (denom < 0.0001f)
        {
            return 1.0f / (4.0f * FROXEL_PI);
        }
        return (1.0f - g2) / (4.0f * FROXEL_PI * std::pow(denom, 1.5f));
    }

    // =========================================================================
    // GPU Resource Management
    // =========================================================================

    bool FroxelVolumetricFog::CreateGPUResources(Spark::RHI::IRHIDevice* device)
    {
        if (!device)
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Graphics, "FroxelVolumetricFog::CreateGPUResources: null device");
            return false;
        }

        if (!m_initialized)
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Graphics,
                            "FroxelVolumetricFog::CreateGPUResources: system not initialized");
            return false;
        }

        // Create 3D texture for the integrated froxel grid (RGBA16F)
        Spark::RHI::RHITextureDesc texDesc;
        texDesc.width = m_settings.gridWidth;
        texDesc.height = m_settings.gridHeight;
        texDesc.depth = m_settings.gridDepth;
        texDesc.mipLevels = 1;
        texDesc.format = Spark::RHI::PixelFormat::R16G16B16A16_FLOAT;
        texDesc.type = Spark::RHI::RHITextureType::Texture3D;
        texDesc.usage = Spark::RHI::RHITextureUsage::ShaderResource;
        texDesc.debugName = "FroxelFog_VolumeTexture";

        m_gpuFogVolumeTexture = device->CreateTexture(texDesc);
        if (!m_gpuFogVolumeTexture)
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Graphics,
                            "FroxelVolumetricFog::CreateGPUResources: failed to create 3D fog texture");
            return false;
        }

        // Create constant buffer for fog settings
        struct alignas(16) FogSettingsCB
        {
            uint32_t gridWidth;
            uint32_t gridHeight;
            uint32_t gridDepth;
            float nearPlane;
            float farPlane;
            float logDistribution;
            float globalDensity;
            float phaseG;
        };

        FogSettingsCB cbData = {};
        cbData.gridWidth = m_settings.gridWidth;
        cbData.gridHeight = m_settings.gridHeight;
        cbData.gridDepth = m_settings.gridDepth;
        cbData.nearPlane = m_settings.nearPlane;
        cbData.farPlane = m_settings.farPlane;
        cbData.logDistribution = m_settings.logDistribution;
        cbData.globalDensity = m_settings.globalDensity;
        cbData.phaseG = m_settings.phaseG;

        Spark::RHI::RHIBufferDesc cbDesc;
        cbDesc.size = sizeof(FogSettingsCB);
        cbDesc.stride = 0;
        cbDesc.usage = Spark::RHI::RHIBufferUsage::Constant;
        cbDesc.access = Spark::RHI::RHIBufferAccess::Dynamic;
        cbDesc.initialData = &cbData;
        cbDesc.debugName = "FroxelFog_SettingsCB";

        m_gpuConstantBuffer = device->CreateBuffer(cbDesc);
        if (!m_gpuConstantBuffer)
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Graphics,
                            "FroxelVolumetricFog::CreateGPUResources: failed to create constant buffer");
            m_gpuFogVolumeTexture.reset();
            return false;
        }

        SPARK_LOG_INFO(Spark::LogCategory::Graphics,
                       "FroxelVolumetricFog: GPU resources created (3D texture %ux%ux%u RGBA16F, settings CB)",
                       m_settings.gridWidth, m_settings.gridHeight, m_settings.gridDepth);
        return true;
    }

    void FroxelVolumetricFog::UploadGridToGPU(Spark::RHI::IRHIDevice* device)
    {
        if (!device || !m_gpuFogVolumeTexture)
        {
            return;
        }

        if (!m_initialized || m_integratedGrid.empty())
        {
            return;
        }

        // Pack 4x float32 FroxelData into IEEE-754 binary16 (8 B/texel) to match
        // m_gpuFogVolumeTexture's PixelFormat::R16G16B16A16_FLOAT layout, reusing
        // m_uploadScratchFp16 so steady-state frames make zero heap allocations.
        m_uploadScratchFp16.resize(m_integratedGrid.size() * 4);
        for (size_t i = 0; i < m_integratedGrid.size(); ++i)
        {
            const FroxelData& froxel = m_integratedGrid[i];
            const size_t base = i * 4;
            m_uploadScratchFp16[base + 0] = PackFloat32ToFloat16(froxel.inscatterR);
            m_uploadScratchFp16[base + 1] = PackFloat32ToFloat16(froxel.inscatterG);
            m_uploadScratchFp16[base + 2] = PackFloat32ToFloat16(froxel.inscatterB);
            m_uploadScratchFp16[base + 3] = PackFloat32ToFloat16(froxel.extinction);
        }

        device->UpdateTexture(m_gpuFogVolumeTexture.get(), m_uploadScratchFp16.data());

        SPARK_LOG_TRACE(Spark::LogCategory::Graphics,
                        "FroxelVolumetricFog: uploaded integrated grid to GPU (%u froxels, RGBA16F)", GetFroxelCount());
    }

} // namespace Spark::Graphics
