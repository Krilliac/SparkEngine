/**
 * @file RTCompositor.cpp
 * @brief RT/SS result compositing with temporal accumulation
 *
 * Dispatches RTComposite.hlsl to blend screen-space and ray-traced results.
 * Coordinates with existing SSR via SSRSettings to determine fallback weights.
 */

#include "RTCompositor.h"
#include "HybridRTComputeBindings.h"
#include "../RHI/RHIDevice.h"
#include "../RHI/RHIResources.h"
#include "../../Utils/LogMacros.h"
#include <vector>
#include <algorithm>

namespace Spark::Graphics
{

    RTCompositor::~RTCompositor()
    {
        Shutdown();
    }

    bool RTCompositor::Initialize(RHI::IRHIDevice* device, uint32_t width, uint32_t height)
    {
        if (!device || width == 0 || height == 0)
        {
            return false;
        }
        Shutdown();
        m_device = device;
        m_width = width;
        m_height = height;

        // Create composite compute shader
        RHI::RHIShaderDesc csDesc;
        csDesc.stage = RHI::RHIShaderStage::Compute;
        csDesc.filePath = "Shaders/HLSL/RayTracing/RTComposite.hlsl";
        csDesc.entryPoint = "CSComposite";
        csDesc.debugName = "RT_Composite_CS";
        m_compositeCS = CreateHybridRTComputeShader(device, csDesc);

        // Constant buffer
        RHI::RHIBufferDesc cbDesc;
        cbDesc.size = sizeof(CompositeConstants);
        cbDesc.usage = RHI::RHIBufferUsage::Constant;
        cbDesc.access = RHI::RHIBufferAccess::Dynamic;
        cbDesc.debugName = "RT_CompositeConstants";
        m_constantBuffer = device->CreateBuffer(cbDesc);

        // History buffer for temporal accumulation
        RHI::RHITextureDesc histDesc;
        histDesc.width = width;
        histDesc.height = height;
        histDesc.format = RHI::PixelFormat::R16G16B16A16_FLOAT;
        histDesc.usage = RHI::RHITextureUsage::ShaderResource | RHI::RHITextureUsage::UnorderedAccess;
        histDesc.debugName = "RT_HistoryBuffer";
        m_historyBuffer = device->CreateTexture(histDesc);

        m_constants.screenWidth = static_cast<float>(width);
        m_constants.screenHeight = static_cast<float>(height);

        m_initialized = (m_compositeCS && m_constantBuffer && m_historyBuffer);
        if (m_initialized)
        {
            SPARK_LOG_INFO(Spark::LogCategory::Graphics, "RTCompositor initialized (%ux%u)", width, height);
        }
        else
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Graphics, "RTCompositor initialization failed");
            Shutdown();
        }
        return m_initialized;
    }

    void RTCompositor::Shutdown()
    {
        m_compositeCS.reset();
        m_constantBuffer.reset();
        m_historyBuffer.reset();
        m_neutralAO.reset();
        m_historyValid = false;
        m_device = nullptr;
        m_initialized = false;
        m_width = 0;
        m_height = 0;
        m_constants.screenWidth = 0.0f;
        m_constants.screenHeight = 0.0f;
    }

    void RTCompositor::Resize(uint32_t width, uint32_t height)
    {
        if (width == m_width && height == m_height)
        {
            return;
        }
        SPARK_LOG_DEBUG(Spark::LogCategory::Graphics, "Resizing RTCompositor to %ux%u", width, height);

        m_width = width;
        m_height = height;
        m_constants.screenWidth = static_cast<float>(width);
        m_constants.screenHeight = static_cast<float>(height);

        m_historyValid = false;

        m_historyBuffer.reset();
        m_neutralAO.reset();
        if (!HasRenderExtent())
        {
            return;
        }

        // Recreate history buffer at new size, including restoration after a minimized viewport.
        if (m_initialized && m_device)
        {
            RHI::RHITextureDesc histDesc;
            histDesc.width = width;
            histDesc.height = height;
            histDesc.format = RHI::PixelFormat::R16G16B16A16_FLOAT;
            histDesc.usage = RHI::RHITextureUsage::ShaderResource | RHI::RHITextureUsage::UnorderedAccess;
            histDesc.debugName = "RT_HistoryBuffer";
            m_historyBuffer = m_device->CreateTexture(histDesc);
        }
    }

    bool RTCompositor::Composite(RHI::IRHICommandList* cmd, RHI::IRHITexture* rtReflections, RHI::IRHITexture* rtGI,
                                 RHI::IRHITexture* rtShadows, RHI::IRHITexture* ssReflections, RHI::IRHITexture* ssao,
                                 RHI::IRHITexture* lightingBuffer, RHI::IRHITexture* gbufferNormals,
                                 RHI::IRHITexture* gbufferAlbedo, RHI::IRHITexture* output,
                                 const SSRSettings& ssrSettings, float frameIndex)
    {
        if (!m_initialized || !cmd || !output || !HasRenderExtent() || !std::isfinite(frameIndex) ||
            !std::isfinite(ssrSettings.temporalBlend))
        {
            return false;
        }

        if (!lightingBuffer || output->GetWidth() != m_width || output->GetHeight() != m_height ||
            lightingBuffer->GetFormat() != output->GetFormat() || lightingBuffer->GetWidth() != m_width ||
            lightingBuffer->GetHeight() != m_height || lightingBuffer->GetDesc().sampleCount != 1 ||
            output->GetDesc().sampleCount != 1)
        {
            return false;
        }
        if (!m_historyBuffer || m_historyBuffer->GetFormat() != output->GetFormat() ||
            m_historyBuffer->GetWidth() != m_width || m_historyBuffer->GetHeight() != m_height)
        {
            auto desc = output->GetDesc();
            desc.usage = RHI::RHITextureUsage::ShaderResource | RHI::RHITextureUsage::UnorderedAccess;
            desc.debugName = "RT_HistoryBuffer";
            m_historyBuffer = m_device->CreateTexture(desc);
            m_historyValid = false;
            if (!m_historyBuffer)
            {
                return false;
            }
        }
        if (!ssao)
        {
            if (!m_neutralAO || m_neutralAO->GetWidth() != m_width || m_neutralAO->GetHeight() != m_height)
            {
                RHI::RHITextureDesc desc;
                desc.width = m_width;
                desc.height = m_height;
                desc.format = RHI::PixelFormat::R8_UNORM;
                desc.usage = RHI::RHITextureUsage::ShaderResource;
                desc.debugName = "RT_NeutralAO";
                m_neutralAO = m_device->CreateTexture(desc);
                if (!m_neutralAO)
                {
                    return false;
                }
                const std::vector<uint8_t> white(size_t(m_width) * m_height, 255);
                m_device->UpdateTexture(m_neutralAO.get(), white.data());
            }
            ssao = m_neutralAO.get();
        }
        RHI::IRHITexture* inputs[] = {rtReflections,  rtGI,           rtShadows,     ssReflections,        ssao,
                                      lightingBuffer, gbufferNormals, gbufferAlbedo, m_historyBuffer.get()};
        for (auto* input : inputs)
        {
            if (input && (input == output || input->GetNativeHandle() == output->GetNativeHandle()))
            {
                return false;
            }
        }
        HybridRTComputeBindings bindings(m_device, cmd);
        if (!bindings.BindShader(m_compositeCS.get()) || !bindings.BindTextureOutput(output))
        {
            return false;
        }
        if (!m_historyValid)
        {
            cmd->CopyTexture(m_historyBuffer.get(), lightingBuffer);
            m_historyValid = true;
        }
        cmd->BeginEvent("RT_Composite");

        // Coordinate SSR fallback weight with existing screen-space settings:
        // If SSR is enabled and high quality, use more SS; if disabled, rely fully on RT
        m_constants.ssrFallbackWeight =
            ssrSettings.enabled ? std::clamp(ssrSettings.temporalBlend, 0.0f, 1.0f) * 0.5f : 0.0f;
        m_constants.frameIndex = frameIndex;

        // Update constant buffer
        auto constants = m_constants;
        if (!rtShadows)
        {
            constants.shadowStrength = 0.0f;
        }
        m_device->UpdateBuffer(m_constantBuffer.get(), &constants, sizeof(constants));

        // Bind all inputs as SRVs (t0..t8)
        cmd->SetConstantBuffer(RHI::RHIShaderStage::Compute, 0, m_constantBuffer.get());
        cmd->SetShaderResource(RHI::RHIShaderStage::Compute, 0, rtReflections);
        cmd->SetShaderResource(RHI::RHIShaderStage::Compute, 1, rtGI);
        cmd->SetShaderResource(RHI::RHIShaderStage::Compute, 2, rtShadows);
        cmd->SetShaderResource(RHI::RHIShaderStage::Compute, 3, ssReflections);
        cmd->SetShaderResource(RHI::RHIShaderStage::Compute, 4, ssao);
        cmd->SetShaderResource(RHI::RHIShaderStage::Compute, 5, lightingBuffer);
        cmd->SetShaderResource(RHI::RHIShaderStage::Compute, 6, gbufferNormals);
        cmd->SetShaderResource(RHI::RHIShaderStage::Compute, 7, gbufferAlbedo);
        cmd->SetShaderResource(RHI::RHIShaderStage::Compute, 8, m_historyBuffer.get());

        // Dispatch composite
        uint32_t dispatchX = m_width / 8 + (m_width % 8 != 0);
        uint32_t dispatchY = m_height / 8 + (m_height % 8 != 0);
        cmd->Dispatch(dispatchX, dispatchY, 1);

        bindings.Unbind();

        // Copy composite output to history buffer for next frame's temporal accumulation
        if (m_historyBuffer)
        {
            cmd->CopyTexture(m_historyBuffer.get(), output);
        }

        cmd->EndEvent();
        return true;
    }

    void RTCompositor::SetStrengths(float reflections, float gi, float shadows)
    {
        m_constants.reflectionStrength = std::isfinite(reflections) ? std::max(0.0f, reflections) : 0.0f;
        m_constants.giStrength = std::isfinite(gi) ? std::max(0.0f, gi) : 0.0f;
        m_constants.shadowStrength = std::isfinite(shadows) ? std::max(0.0f, shadows) : 0.0f;
    }

    void RTCompositor::SetTemporalBlend(float blend)
    {
        m_constants.temporalBlend = std::isfinite(blend) ? std::clamp(blend, 0.0f, 1.0f) : 0.0f;
    }

} // namespace Spark::Graphics
