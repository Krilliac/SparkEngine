/**
 * @file ScreenSpaceEffects.cpp
 * @brief Implementation of screen-space rendering effects manager
 *
 * Provides CPU-side configuration, SSAO kernel generation, and noise texture
 * creation for screen-space rendering techniques. Actual GPU shader dispatch
 * is handled by the renderer -- this file manages the CPU-side state and
 * generates the data buffers that would be uploaded to constant buffers
 * and textures for compute shader passes.
 */

#include "ScreenSpaceEffects.h"
#include "../Utils/LogMacros.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace Spark::Graphics
{
    namespace
    {
        uint16_t FloatToHalfBits(float value) noexcept
        {
            if (!std::isfinite(value))
            {
                return 0u;
            }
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
                return static_cast<uint16_t>(sign | ((mantissa + (1u << (shift - 1))) >> shift));
            }
            if (exp >= 31)
            {
                return static_cast<uint16_t>(sign | 0x7BFFu);
            }
            const uint32_t rounded = mantissa + 0x00001000u;
            if (rounded & 0x00800000u)
            {
                ++exp;
                return static_cast<uint16_t>(sign | ((exp >= 31) ? 0x7BFFu : (static_cast<uint32_t>(exp) << 10)));
            }
            return static_cast<uint16_t>(sign | (static_cast<uint32_t>(exp) << 10) | (rounded >> 13));
        }
    } // namespace

    bool ScreenSpaceEffects::Initialize(uint32_t width, uint32_t height)
    {
        if (width == 0 || height == 0 || width > 16384 || height > 16384)
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Graphics, "ScreenSpaceEffects::Initialize: invalid dimensions (%ux%u)",
                            width, height);
            return false;
        }

        if (!ValidateSettings())
        {
            return false;
        }

        m_width = width;
        m_height = height;
        m_ssaoKernel = SSAOKernel::GenerateKernel(m_ssaoSettings.kernelSize);
        m_noiseTexture = SSAOKernel::GenerateNoiseTexture(m_ssaoSettings.noiseSize);

        // GPU resource creation would happen here:
        // - Allocate half-res or full-res SSAO render target
        // - Allocate SSR ray-march render target
        // - Create constant buffers for kernel data
        // - Upload noise texture to GPU

        m_initialized = true;
        SPARK_LOG_INFO(Spark::LogCategory::Graphics, "ScreenSpaceEffects initialized (%ux%u, SSAO kernel=%d)", width,
                       height, m_ssaoSettings.kernelSize);
        return true;
    }

    void ScreenSpaceEffects::Shutdown()
    {
        SPARK_LOG_INFO(Spark::LogCategory::Graphics, "ScreenSpaceEffects shutting down");
        m_gpuSSAOTexture.reset();
        m_gpuKernelBuffer.reset();
        m_gpuNoiseTexture.reset();
        m_hasGPUResources = false;
        m_ssaoKernel.clear();
        m_noiseTexture.clear();
        m_initialized = false;
    }

    void ScreenSpaceEffects::Resize(uint32_t width, uint32_t height)
    {
        if (width == 0 || height == 0 || width > 16384 || height > 16384)
        {
            return;
        }
        m_width = width;
        m_height = height;
    }

    // =========================================================================
    // SSAO configuration
    // =========================================================================

    void ScreenSpaceEffects::SetSSAOEnabled(bool enabled)
    {
        m_ssaoSettings.enabled = enabled;
    }

    void ScreenSpaceEffects::SetSSAORadius(float radius)
    {
        if (std::isfinite(radius))
        {
            m_ssaoSettings.radius = std::clamp(radius, 0.01f, 1000000.0f);
            m_ssaoSettings.bias = std::clamp(m_ssaoSettings.bias, 0.0f, m_ssaoSettings.radius);
        }
    }

    void ScreenSpaceEffects::SetSSAOIntensity(float intensity)
    {
        if (std::isfinite(intensity))
        {
            m_ssaoSettings.intensity = std::clamp(intensity, 0.0f, 100.0f);
        }
    }

    void ScreenSpaceEffects::SetSSAOQuality(SSAOQuality quality)
    {
        m_ssaoSettings.quality =
            quality >= SSAOQuality::Low && quality <= SSAOQuality::Ultra ? quality : SSAOQuality::Medium;
        m_ssaoSettings.kernelSize = m_ssaoSettings.GetSampleCount();
        m_ssaoSettings.halfResolution = m_ssaoSettings.IsHalfRes();

        // Regenerate kernel with new sample count
        m_ssaoKernel = SSAOKernel::GenerateKernel(m_ssaoSettings.kernelSize);

        // GPU: re-upload kernel buffer, resize render targets if half-res changed
    }

    std::vector<SamplePoint> ScreenSpaceEffects::GenerateSSAOKernel(int sampleCount, uint32_t seed)
    {
        m_ssaoKernel = SSAOKernel::GenerateKernel(sampleCount, seed);

        // GPU: upload new kernel data to constant buffer
        // The kernel is a hemisphere of sample offsets that the SSAO compute
        // shader uses to probe depth around each pixel

        return m_ssaoKernel;
    }

    std::vector<SamplePoint> ScreenSpaceEffects::GenerateNoiseTexture(int size, uint32_t seed)
    {
        m_noiseTexture = SSAOKernel::GenerateNoiseTexture(size, seed);

        // GPU: upload noise data to a small tiled texture (typically 4x4)
        // The noise rotates the sample kernel per-pixel to reduce banding

        return m_noiseTexture;
    }

    // =========================================================================
    // SSR configuration
    // =========================================================================

    void ScreenSpaceEffects::SetSSREnabled(bool enabled)
    {
        m_ssrSettings.enabled = enabled;
    }

    void ScreenSpaceEffects::SetSSRQuality(SSRQuality quality)
    {
        m_ssrSettings.quality =
            quality >= SSRQuality::Low && quality <= SSRQuality::Ultra ? quality : SSRQuality::Medium;
        m_ssrSettings.maxSteps = m_ssrSettings.GetStepCount();

        // GPU: update SSR constant buffer with new step count
        // Higher quality = more ray march steps + binary search refinement
    }

    // =========================================================================
    // Contact Shadows configuration
    // =========================================================================

    void ScreenSpaceEffects::SetContactShadowsEnabled(bool enabled)
    {
        m_contactShadowSettings.enabled = enabled;
    }

    // =========================================================================
    // Metrics and diagnostics
    // =========================================================================

    ScreenSpaceMetrics ScreenSpaceEffects::GetMetrics() const
    {
        ScreenSpaceMetrics m;
        m.ssaoActive = m_ssaoSettings.enabled;
        m.ssrActive = m_ssrSettings.enabled;
        m.contactShadowsActive = m_contactShadowSettings.enabled;
        m.ssaoSamples = m_ssaoSettings.enabled ? m_ssaoSettings.GetSampleCount() : 0;
        m.ssrSteps = m_ssrSettings.enabled ? m_ssrSettings.GetStepCount() : 0;
        m.totalEffects = (m.ssaoActive ? 1 : 0) + (m.ssrActive ? 1 : 0) + (m.contactShadowsActive ? 1 : 0);
        return m;
    }

    std::string ScreenSpaceEffects::Console_GetStatus() const
    {
        std::string s = "Screen-Space Effects:\n";
        s += "  SSAO: " + std::string(m_ssaoSettings.enabled ? "ON" : "OFF");
        if (m_ssaoSettings.enabled)
        {
            s += " (samples=" + std::to_string(m_ssaoSettings.GetSampleCount()) +
                 ", radius=" + std::to_string(m_ssaoSettings.radius) + ")";
        }
        s += "\n";
        s += "  SSR: " + std::string(m_ssrSettings.enabled ? "ON" : "OFF");
        if (m_ssrSettings.enabled)
        {
            s += " (steps=" + std::to_string(m_ssrSettings.GetStepCount()) +
                 ", maxDist=" + std::to_string(m_ssrSettings.maxDistance) + ")";
        }
        s += "\n";
        s += "  Contact Shadows: " + std::string(m_contactShadowSettings.enabled ? "ON" : "OFF") + "\n";
        return s;
    }

    // =========================================================================
    // GPU resource management
    // =========================================================================

    bool ScreenSpaceEffects::CreateGPUResources(Spark::RHI::IRHIDevice* device, uint32_t width, uint32_t height)
    {
        if (!device)
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Graphics, "ScreenSpaceEffects::CreateGPUResources: null device");
            return false;
        }

        if (width == 0 || height == 0 || width > 16384 || height > 16384)
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Graphics,
                            "ScreenSpaceEffects::CreateGPUResources: invalid dimensions (%ux%u)", width, height);
            return false;
        }

        if (!ValidateSettings())
        {
            return false;
        }

        m_hasGPUResources = false;

        // SSAO render target (half-res or full-res according to m_ssaoSettings.halfResolution, clamped >= 1x1)
        const uint32_t ssaoWidth = std::max(1u, m_ssaoSettings.halfResolution ? (width / 2) : width);
        const uint32_t ssaoHeight = std::max(1u, m_ssaoSettings.halfResolution ? (height / 2) : height);

        Spark::RHI::RHITextureDesc ssaoDesc;
        ssaoDesc.width = ssaoWidth;
        ssaoDesc.height = ssaoHeight;
        ssaoDesc.format = Spark::RHI::PixelFormat::R8_UNORM;
        ssaoDesc.type = Spark::RHI::RHITextureType::Texture2D;
        ssaoDesc.usage = Spark::RHI::RHITextureUsage::RenderTarget | Spark::RHI::RHITextureUsage::ShaderResource;
        ssaoDesc.debugName = "SSAO_RenderTarget";

        m_gpuSSAOTexture = device->CreateTexture(ssaoDesc);
        if (!m_gpuSSAOTexture || !m_gpuSSAOTexture->IsValid())
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Graphics,
                            "ScreenSpaceEffects: failed to create SSAO render target (%ux%u)", ssaoWidth, ssaoHeight);
            m_gpuSSAOTexture.reset();
            return false;
        }

        // Kernel constant buffer (each sample is 3 floats + 1 padding = 16 bytes)
        if (m_ssaoKernel.size() != static_cast<size_t>(m_ssaoSettings.kernelSize))
        {
            m_ssaoKernel = SSAOKernel::GenerateKernel(m_ssaoSettings.kernelSize);
        }

        uint64_t kernelBufferSize = m_ssaoKernel.size() * sizeof(float) * 4; // vec4 per sample
        Spark::RHI::RHIBufferDesc kernelDesc;
        kernelDesc.size = kernelBufferSize;
        kernelDesc.usage = Spark::RHI::RHIBufferUsage::Constant;
        kernelDesc.access = Spark::RHI::RHIBufferAccess::Dynamic;
        kernelDesc.debugName = "SSAO_KernelCB";

        m_gpuKernelBuffer = device->CreateBuffer(kernelDesc);
        if (!m_gpuKernelBuffer || !m_gpuKernelBuffer->IsValid())
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Graphics,
                            "ScreenSpaceEffects: failed to create SSAO kernel constant buffer");
            m_gpuSSAOTexture.reset();
            m_gpuKernelBuffer.reset();
            return false;
        }

        // Upload kernel data (pack SamplePoint into vec4 with w=0)
        std::vector<float> kernelData;
        kernelData.reserve(m_ssaoKernel.size() * 4);
        for (const auto& sample : m_ssaoKernel)
        {
            kernelData.push_back(sample.x);
            kernelData.push_back(sample.y);
            kernelData.push_back(sample.z);
            kernelData.push_back(0.0f); // padding
        }
        device->UpdateBuffer(m_gpuKernelBuffer.get(), kernelData.data(), kernelData.size() * sizeof(float));

        // Noise texture (noiseSize x noiseSize, R16G16_FLOAT for rotation vectors)
        const int noiseSize = m_ssaoSettings.noiseSize;
        if (m_noiseTexture.size() != static_cast<size_t>(noiseSize) * noiseSize)
        {
            m_noiseTexture = SSAOKernel::GenerateNoiseTexture(noiseSize);
        }

        // Pack noise rotation vectors into true IEEE-754 R16G16_FLOAT (4 bytes/texel)
        std::vector<uint16_t> noiseFp16;
        noiseFp16.reserve(static_cast<size_t>(noiseSize) * noiseSize * 2);
        for (const auto& n : m_noiseTexture)
        {
            noiseFp16.push_back(FloatToHalfBits(n.x));
            noiseFp16.push_back(FloatToHalfBits(n.y));
        }

        Spark::RHI::RHITextureDesc noiseDesc;
        noiseDesc.width = static_cast<uint32_t>(noiseSize);
        noiseDesc.height = static_cast<uint32_t>(noiseSize);
        noiseDesc.format = Spark::RHI::PixelFormat::R16G16_FLOAT;
        noiseDesc.type = Spark::RHI::RHITextureType::Texture2D;
        noiseDesc.usage = Spark::RHI::RHITextureUsage::ShaderResource;
        noiseDesc.debugName = "SSAO_NoiseTexture";

        m_gpuNoiseTexture = device->CreateTexture(noiseDesc);
        if (!m_gpuNoiseTexture || !m_gpuNoiseTexture->IsValid())
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Graphics,
                            "ScreenSpaceEffects: failed to create SSAO noise texture (%dx%d)", noiseSize, noiseSize);
            m_gpuSSAOTexture.reset();
            m_gpuKernelBuffer.reset();
            m_gpuNoiseTexture.reset();
            return false;
        }
        device->UpdateTexture(m_gpuNoiseTexture.get(), noiseFp16.data());

        m_hasGPUResources = true;
        SPARK_LOG_INFO(Spark::LogCategory::Graphics,
                       "ScreenSpaceEffects GPU resources created (SSAO %ux%u, kernel=%zu samples, noise=%dx%d)",
                       ssaoWidth, ssaoHeight, m_ssaoKernel.size(), noiseSize, noiseSize);
        return true;
    }

    void ScreenSpaceEffects::ResizeGPUResources(Spark::RHI::IRHIDevice* device, uint32_t width, uint32_t height)
    {
        if (!device || !m_hasGPUResources || !ValidateSettings())
        {
            return;
        }

        if (width == 0 || height == 0 || width > 16384 || height > 16384)
        {
            return;
        }

        // Recreate only the SSAO render target at the new resolution
        const uint32_t ssaoWidth = std::max(1u, m_ssaoSettings.halfResolution ? (width / 2) : width);
        const uint32_t ssaoHeight = std::max(1u, m_ssaoSettings.halfResolution ? (height / 2) : height);

        Spark::RHI::RHITextureDesc ssaoDesc;
        ssaoDesc.width = ssaoWidth;
        ssaoDesc.height = ssaoHeight;
        ssaoDesc.format = Spark::RHI::PixelFormat::R8_UNORM;
        ssaoDesc.type = Spark::RHI::RHITextureType::Texture2D;
        ssaoDesc.usage = Spark::RHI::RHITextureUsage::RenderTarget | Spark::RHI::RHITextureUsage::ShaderResource;
        ssaoDesc.debugName = "SSAO_RenderTarget";

        m_gpuSSAOTexture = device->CreateTexture(ssaoDesc);
        if (!m_gpuSSAOTexture || !m_gpuSSAOTexture->IsValid())
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Graphics,
                            "ScreenSpaceEffects::ResizeGPUResources: failed to recreate SSAO target (%ux%u)", ssaoWidth,
                            ssaoHeight);
            m_gpuSSAOTexture.reset();
            m_hasGPUResources = false;
            return;
        }

        SPARK_LOG_INFO(Spark::LogCategory::Graphics, "ScreenSpaceEffects GPU resources resized (SSAO %ux%u)", ssaoWidth,
                       ssaoHeight);
    }

    Spark::RHI::IRHITexture* ScreenSpaceEffects::GetSSAOTexture() const
    {
        return m_gpuSSAOTexture.get();
    }

    bool ScreenSpaceEffects::HasGPUResources() const
    {
        return m_hasGPUResources;
    }

} // namespace Spark::Graphics
