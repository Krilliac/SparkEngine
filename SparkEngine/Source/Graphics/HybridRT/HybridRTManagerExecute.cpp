/**
 * @file HybridRTManagerExecute.cpp
 * @brief HybridRTManager per-frame execution: the Execute() backend dispatch
 *        (SDFGI software, DXR, Vulkan RT fallback, Metal RT with TLAS
 *        rebuild), the probe update + compositor follow-up, and the
 *        ExecuteSDFGI compute trace path. Split from HybridRTManager.cpp.
 */

#include "HybridRTManager.h"
#include "../RHI/RHIDevice.h"
#include "../RHI/RHIResources.h"

#ifdef SPARK_HARDWARE_RT
#include "../RHI/DXRSupport.h"
#endif

#ifdef SPARK_METAL_SUPPORT
#include "../RHI/Metal/MetalRayTracing.h"
#endif

#include <algorithm>
#include <cstring>

namespace Spark::Graphics
{

    void HybridRTManager::Execute(RHI::IRHICommandList* cmd, const DirectX::XMMATRIX& view,
                                  const DirectX::XMMATRIX& proj, const DirectX::XMFLOAT3& cameraPos,
                                  const DirectX::XMFLOAT3& lightDir, RHI::IRHITexture* gbufferNormals,
                                  RHI::IRHITexture* gbufferDepth, RHI::IRHITexture* gbufferAlbedo,
                                  RHI::IRHITexture* ssReflections, RHI::IRHITexture* ssao,
                                  RHI::IRHITexture* lightingOutput, const SSRSettings& ssrSettings)
    {
        if (!m_initialized || !cmd || m_quality == RHI::RayTracingQuality::Off || m_width == 0 || m_height == 0 ||
            !IsFiniteRTVector(cameraPos) || !IsFiniteRTVector(lightDir) ||
            (lightDir.x == 0.0f && lightDir.y == 0.0f && lightDir.z == 0.0f))
        {
            return;
        }
        DirectX::XMFLOAT4X4 storedView;
        DirectX::XMFLOAT4X4 storedProj;
        DirectX::XMStoreFloat4x4(&storedView, view);
        DirectX::XMStoreFloat4x4(&storedProj, proj);
        if (!IsFiniteRTMatrix(storedView) || !IsFiniteRTMatrix(storedProj))
        {
            return;
        }

        DirectX::XMFLOAT4X4 inverseViewProj;
        DirectX::XMStoreFloat4x4(&inverseViewProj,
                                 DirectX::XMMatrixInverse(nullptr, DirectX::XMMatrixMultiply(view, proj)));
        if (!IsFiniteRTMatrix(inverseViewProj))
        {
            return;
        }

        // Use override if set, otherwise use detected backend
        auto backend = (m_overrideBackend != RHI::RayTracingBackend::Disabled) ? m_overrideBackend : m_activeBackend;

        if (backend == RHI::RayTracingBackend::Disabled)
        {
            return;
        }

        cmd->BeginEvent("HybridRT");

        // Build frame parameters
        RTFrameParams params;
        params.view = view;
        params.proj = proj;
        params.cameraPos = cameraPos;
        params.lightDir = lightDir;
        params.width = m_width;
        params.height = m_height;

        // Update probe grid origin to follow camera
        if (m_probes)
        {
            m_probes->UpdateGridOrigin(cameraPos);
        }

        // Dispatch based on active backend
        bool traced = false;
        switch (backend)
        {
        case RHI::RayTracingBackend::Software_SDFGI:
            traced = ExecuteSDFGI(cmd, params, inverseViewProj, gbufferNormals, gbufferDepth, gbufferAlbedo);
            break;

        case RHI::RayTracingBackend::HardwareDXR:
#ifdef SPARK_HARDWARE_RT
        {
            // Delegate to existing DXRManager for hardware path
            auto& dxr = DXRManager::GetInstance();
            if (dxr.IsAvailable())
            {
                DirectX::XMMATRIX viewProj = DirectX::XMMatrixMultiply(view, proj);
                if (RHI::HasEffect(m_enabledEffects, RHI::RTEffect::Reflections))
                {
                    dxr.TraceReflections(viewProj, cameraPos);
                }
                if (RHI::HasEffect(m_enabledEffects, RHI::RTEffect::Shadows))
                {
                    dxr.TraceShadows(lightDir);
                }
                if (RHI::HasEffect(m_enabledEffects, RHI::RTEffect::AmbientOcclusion))
                {
                    dxr.TraceAmbientOcclusion(viewProj, cameraPos);
                }
                if (RHI::HasEffect(m_enabledEffects, RHI::RTEffect::GlobalIllumination))
                {
                    dxr.TraceGlobalIllumination(viewProj, cameraPos);
                }
            }
        }
#endif
        break;

        case RHI::RayTracingBackend::HardwareVKRT:
            // Vulkan RT: fall back to SDFGI until the backend matures.
            traced = ExecuteSDFGI(cmd, params, inverseViewProj, gbufferNormals, gbufferDepth, gbufferAlbedo);
            break;

        case RHI::RayTracingBackend::HardwareMetalRT:
#ifdef SPARK_METAL_SUPPORT
            // Consult the Metal RT system. Feed this frame's uniforms and
            // GBuffer/output textures, then DispatchFrame. The returned mask
            // tells us which passes actually ran; we back-fill the rest with
            // SDFGI so the compositor always has data to blend.
            if (m_metalRT && m_metalRT->IsAvailable())
            {
                // Rebuild the TLAS when scene pushes invalidated it.
                if (m_metalRTTLASDirty && !m_metalRTMeshes.empty())
                {
                    std::vector<Spark::RHI::Metal::TLASInstance> instances;
                    instances.reserve(m_metalRTMeshes.size());
                    for (const auto& m : m_metalRTMeshes)
                    {
                        Spark::RHI::Metal::TLASInstance inst{};
                        inst.blasIndex = m.blasIndex;
                        std::memcpy(inst.transform, m.transform, sizeof(inst.transform));
                        inst.instanceMask = m.isOpaque ? 0xFF : 0x01;
                        instances.push_back(inst);
                    }
                    m_metalRT->BuildTLAS(instances);
                    m_metalRTTLASDirty = false;
                }
                Spark::RHI::Metal::FrameParams mrtp{};
                std::memcpy(mrtp.invViewProj, &inverseViewProj, sizeof(mrtp.invViewProj));
                mrtp.cameraPos[0] = cameraPos.x;
                mrtp.cameraPos[1] = cameraPos.y;
                mrtp.cameraPos[2] = cameraPos.z;
                mrtp.lightDir[0] = lightDir.x;
                mrtp.lightDir[1] = lightDir.y;
                mrtp.lightDir[2] = lightDir.z;
                mrtp.resolutionX = m_width;
                mrtp.resolutionY = m_height;
                m_metalRT->SetFrameParams(mrtp);
                m_metalRT->SetInputTextures(gbufferDepth, gbufferNormals);
                m_metalRT->SetOutputTextures(m_rtShadows.get(), m_rtReflections.get(),
                                             /*ao*/ nullptr, m_rtGI.get());

                auto allPasses = Spark::RHI::Metal::TracePass::Reflections | Spark::RHI::Metal::TracePass::Shadows |
                                 Spark::RHI::Metal::TracePass::AmbientOcclusion |
                                 Spark::RHI::Metal::TracePass::GlobalIllumination;
                auto executed = m_metalRT->DispatchFrame(allPasses);
                (void)executed;
            }
#endif
            // Any passes Metal RT didn't execute (or all of them if Metal
            // RT isn't available) still need data — run SDFGI as a blanket
            // fallback so the compositor has something to blend.
            traced = ExecuteSDFGI(cmd, params, inverseViewProj, gbufferNormals, gbufferDepth, gbufferAlbedo);
            break;

        default:
            break;
        }

        // Update probes with current SDF scene data
        if (m_probes)
        {
            m_probes->UpdateProbes(cmd, lightDir, 1.0f, m_sdfScene ? m_sdfScene->GetPrimitiveBuffer() : nullptr,
                                   m_sdfScene ? m_sdfScene->GetPrimitiveCount() : 0);
        }

        // Composite RT results with screen-space effects
        if (traced && m_compositor && lightingOutput && lightingOutput->GetDesc().sampleCount == 1)
        {
            // Keep lighting input and compute output in separate resources.
            if (!m_compositeOutput || m_compositeOutput->GetWidth() != lightingOutput->GetWidth() ||
                m_compositeOutput->GetHeight() != lightingOutput->GetHeight() ||
                m_compositeOutput->GetFormat() != lightingOutput->GetFormat())
            {
                auto desc = lightingOutput->GetDesc();
                desc.usage = RHI::RHITextureUsage::ShaderResource | RHI::RHITextureUsage::UnorderedAccess;
                desc.sampleCount = 1;
                desc.debugName = "RT_CompositeOutput";
                m_compositeOutput = m_device->CreateTexture(desc);
            }
            if (!m_compositeOutput)
            {
                cmd->EndEvent();
                return;
            }
            // Never sample an effect texture left over from an earlier frame.
            auto* reflections =
                RHI::HasEffect(m_enabledEffects, RHI::RTEffect::Reflections) ? m_rtReflections.get() : nullptr;
            auto* gi = RHI::HasEffect(m_enabledEffects, RHI::RTEffect::GlobalIllumination) ? m_rtGI.get() : nullptr;
            auto* shadows = RHI::HasEffect(m_enabledEffects, RHI::RTEffect::Shadows) ? m_rtShadows.get() : nullptr;
            if (m_compositor->Composite(cmd, reflections, gi, shadows, ssReflections, ssao, lightingOutput,
                                        gbufferNormals, gbufferAlbedo, m_compositeOutput.get(), ssrSettings,
                                        static_cast<float>(m_frameIndex)))
            {
                cmd->CopyTexture(lightingOutput, m_compositeOutput.get());
            }
        }

        m_frameIndex++;
        cmd->EndEvent();
    }

    bool HybridRTManager::ExecuteSDFGI(RHI::IRHICommandList* cmd, const RTFrameParams& params,
                                       const DirectX::XMFLOAT4X4& inverseViewProj, RHI::IRHITexture* gbufferNormals,
                                       RHI::IRHITexture* gbufferDepth, RHI::IRHITexture* gbufferAlbedo)
    {
        if (!m_sdfScene)
        {
            return false;
        }

        // Flush pending primitives to GPU
        FlushScene();

        auto qualityParams = GetQualityParams(m_quality);
        uint32_t rtW = std::max(1u, params.width);
        uint32_t rtH = std::max(1u, params.height);

        // Build trace constants
        SDFTraceConstants constants;
        constants.invViewProj = inverseViewProj;
        constants.cameraPos = params.cameraPos;
        constants.maxDistance = qualityParams.maxDistance;
        constants.lightDir = params.lightDir;
        constants.maxSteps = qualityParams.maxSteps;
        constants.primitiveCount = static_cast<int>(m_sdfScene->GetPrimitiveCount());
        constants.outputWidth = static_cast<float>(rtW);
        constants.outputHeight = static_cast<float>(rtH);

        bool submitted = false;
        // Dispatch enabled effects
        if (RHI::HasEffect(m_enabledEffects, RHI::RTEffect::Reflections) && m_rtReflections)
        {
            constants.traceMode = 0;
            if (!m_sdfScene->TraceReflections(cmd, constants, gbufferNormals, gbufferDepth, m_rtReflections.get()))
            {
                return false;
            }
            submitted = true;
        }

        if (RHI::HasEffect(m_enabledEffects, RHI::RTEffect::GlobalIllumination) && m_rtGI)
        {
            constants.traceMode = 1;
            if (!m_sdfScene->TraceGI(cmd, constants, gbufferNormals, gbufferDepth, gbufferAlbedo, m_rtGI.get()))
            {
                return false;
            }
            submitted = true;
        }

        if (RHI::HasEffect(m_enabledEffects, RHI::RTEffect::Shadows) && m_rtShadows)
        {
            constants.traceMode = 2;
            if (!m_sdfScene->TraceShadows(cmd, constants, gbufferNormals, gbufferDepth, m_rtShadows.get()))
            {
                return false;
            }
            submitted = true;
        }
        return submitted;
    }

} // namespace Spark::Graphics
