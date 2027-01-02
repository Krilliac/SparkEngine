/**
 * @file SDFSceneManager.cpp
 * @brief SDF scene management and SDFGI compute shader dispatch
 *
 * Implements the software ray tracing fallback using SDF sphere tracing.
 * Works on any backend that supports compute shaders (DX11 CS 5.0+).
 *
 * Key data flow:
 *   1. UpdateScene() uploads SDF primitives to structured buffer
 *   2. TraceReflections/GI/Shadows() dispatch SDFTrace.hlsl compute shaders
 *   3. Output textures consumed by RTCompositor for final compositing
 */

#include "SDFSceneManager.h"
#include "HybridRTComputeBindings.h"
#include "../RHI/RHIDevice.h"
#include "../RHI/RHIResources.h"
#include "../../Utils/Validate.h"
#include "../../Utils/LogMacros.h"

#include <algorithm>
#include <cstring>

namespace Spark::Graphics
{

    SDFSceneManager::~SDFSceneManager()
    {
        Shutdown();
    }

    bool SDFSceneManager::Initialize(RHI::IRHIDevice* device, uint32_t width, uint32_t height)
    {
        if (!device || width == 0 || height == 0)
        {
            return false;
        }
        Shutdown();

        // Require compute shader support for SDFGI
        if (!device->GetCapabilities().computeShaderSupport)
        {
            SPARK_LOG_WARN(Spark::LogCategory::Graphics,
                           "SDFSceneManager: compute shader support not available, cannot initialize");
            return false;
        }

        m_device = device;
        m_width = width;
        m_height = height;
        m_validPrimitives.reserve(kMaxPrimitives);

        // Create structured buffer for SDF primitives (64 bytes each)
        RHI::RHIBufferDesc primBufDesc;
        primBufDesc.size = sizeof(SDFPrimitive) * kMaxPrimitives;
        primBufDesc.stride = sizeof(SDFPrimitive);
        primBufDesc.usage = RHI::RHIBufferUsage::Structured;
        primBufDesc.access = RHI::RHIBufferAccess::Static;
        primBufDesc.debugName = "SDF_PrimitiveBuffer";
        m_primitiveBuffer = device->CreateBuffer(primBufDesc);
        if (!m_primitiveBuffer)
        {
            Shutdown();
            return false;
        }

        // Create constant buffer for trace parameters
        RHI::RHIBufferDesc cbDesc;
        cbDesc.size = sizeof(SDFTraceConstants);
        cbDesc.usage = RHI::RHIBufferUsage::Constant;
        cbDesc.access = RHI::RHIBufferAccess::Dynamic;
        cbDesc.debugName = "SDF_TraceConstants";
        m_traceConstantBuffer = device->CreateBuffer(cbDesc);
        if (!m_traceConstantBuffer)
        {
            Shutdown();
            return false;
        }

        // Load compute shaders for each trace mode
        RHI::RHIShaderDesc reflCS;
        reflCS.stage = RHI::RHIShaderStage::Compute;
        reflCS.filePath = "Shaders/HLSL/RayTracing/SDFTrace.hlsl";
        reflCS.entryPoint = "CSTraceReflections";
        reflCS.debugName = "SDFGI_TraceReflections_CS";
        m_traceReflectionsCS = CreateHybridRTComputeShader(device, reflCS);

        RHI::RHIShaderDesc giCS;
        giCS.stage = RHI::RHIShaderStage::Compute;
        giCS.filePath = "Shaders/HLSL/RayTracing/SDFTrace.hlsl";
        giCS.entryPoint = "CSTraceGI";
        giCS.debugName = "SDFGI_TraceGI_CS";
        m_traceGICS = CreateHybridRTComputeShader(device, giCS);

        RHI::RHIShaderDesc shadowCS;
        shadowCS.stage = RHI::RHIShaderStage::Compute;
        shadowCS.filePath = "Shaders/HLSL/RayTracing/SDFTrace.hlsl";
        shadowCS.entryPoint = "CSTraceShadows";
        shadowCS.debugName = "SDFGI_TraceShadows_CS";
        m_traceShadowsCS = CreateHybridRTComputeShader(device, shadowCS);

        // Generate noise data using existing SSAOKernel utilities for trace jitter
        // This reuses the ScreenSpaceEffects infrastructure rather than duplicating it
        m_noiseData = SSAOKernel::GenerateNoiseTexture(4, 42);

        if (!m_traceReflectionsCS || !m_traceGICS || !m_traceShadowsCS)
        {
            Shutdown();
            return false;
        }
        m_initialized = true;
        SPARK_LOG_INFO(Spark::LogCategory::Graphics, "SDFSceneManager initialized (%ux%u, max %u primitives)", width,
                       height, kMaxPrimitives);
        return true;
    }

    void SDFSceneManager::Shutdown()
    {
        m_primitiveBuffer.reset();
        m_traceConstantBuffer.reset();
        m_traceReflectionsCS.reset();
        m_traceGICS.reset();
        m_traceShadowsCS.reset();
        m_device = nullptr;
        m_initialized = false;
        m_primitiveCount = 0;
        m_width = 0;
        m_height = 0;
        std::vector<SamplePoint>().swap(m_noiseData);
        std::vector<SDFPrimitive>().swap(m_validPrimitives);
    }

    void SDFSceneManager::Resize(uint32_t width, uint32_t height)
    {
        m_width = width;
        m_height = height;
    }

    void SDFSceneManager::UpdateScene(const std::vector<SDFPrimitive>& primitives)
    {
        if (!m_initialized || !m_primitiveBuffer)
        {
            return;
        }

        // Initialization reserves the fixed limit. Uploading does not allocate or grow it.
        m_validPrimitives.clear();
        m_primitiveCount = 0;
        for (const auto& primitive : primitives)
        {
            if (m_primitiveCount == kMaxPrimitives)
            {
                break;
            }
            if (IsValidSDFPrimitive(primitive))
            {
                m_validPrimitives.push_back(primitive);
                ++m_primitiveCount;
            }
        }
        if (m_primitiveCount > 0)
        {
            m_device->UpdateBuffer(m_primitiveBuffer.get(), m_validPrimitives.data(),
                                   sizeof(SDFPrimitive) * m_primitiveCount);
        }
    }

    bool SDFSceneManager::TraceReflections(RHI::IRHICommandList* cmd, const SDFTraceConstants& constants,
                                           RHI::IRHITexture* gbufferNormals, RHI::IRHITexture* gbufferDepth,
                                           RHI::IRHITexture* output)
    {
        if (!m_initialized || !m_traceReflectionsCS || m_primitiveCount == 0)
        {
            return false;
        }

        RHI::IRHITexture* srvs[] = {gbufferNormals, gbufferDepth};
        return DispatchTrace(cmd, m_traceReflectionsCS.get(), constants, srvs, 2, output);
    }

    bool SDFSceneManager::TraceGI(RHI::IRHICommandList* cmd, const SDFTraceConstants& constants,
                                  RHI::IRHITexture* gbufferNormals, RHI::IRHITexture* gbufferDepth,
                                  RHI::IRHITexture* gbufferAlbedo, RHI::IRHITexture* output)
    {
        if (!m_initialized || !m_traceGICS || m_primitiveCount == 0)
        {
            return false;
        }

        RHI::IRHITexture* srvs[] = {gbufferNormals, gbufferDepth, gbufferAlbedo};
        return DispatchTrace(cmd, m_traceGICS.get(), constants, srvs, 3, output);
    }

    bool SDFSceneManager::TraceShadows(RHI::IRHICommandList* cmd, const SDFTraceConstants& constants,
                                       RHI::IRHITexture* gbufferNormals, RHI::IRHITexture* gbufferDepth,
                                       RHI::IRHITexture* output)
    {
        if (!m_initialized || !m_traceShadowsCS || m_primitiveCount == 0)
        {
            return false;
        }

        RHI::IRHITexture* srvs[] = {gbufferNormals, gbufferDepth};
        return DispatchTrace(cmd, m_traceShadowsCS.get(), constants, srvs, 2, output);
    }

    bool SDFSceneManager::DispatchTrace(RHI::IRHICommandList* cmd, RHI::IRHIShader* shader,
                                        const SDFTraceConstants& constants, RHI::IRHITexture** srvs, uint32_t srvCount,
                                        RHI::IRHITexture* output)
    {
        if (!cmd || !shader || !output || m_width == 0 || m_height == 0 || output->GetWidth() < m_width ||
            output->GetHeight() < m_height || !IsFiniteRTVector(constants.cameraPos) ||
            !IsFiniteRTVector(constants.lightDir) ||
            (constants.lightDir.x == 0.0f && constants.lightDir.y == 0.0f && constants.lightDir.z == 0.0f) ||
            !IsFiniteRTMatrix(constants.invViewProj) || !std::isfinite(constants.maxDistance) ||
            constants.maxDistance <= 0.0f || constants.maxSteps <= 0 || constants.maxSteps > 4096 ||
            !std::isfinite(constants.sdfBias) || constants.sdfBias <= 0.0f ||
            !std::isfinite(constants.shadowSoftness) || constants.shadowSoftness < 0.0f ||
            !std::isfinite(constants.giIntensity) || constants.giIntensity < 0.0f ||
            !std::isfinite(constants.temporalBlend))
        {
            return false;
        }

        HybridRTComputeBindings bindings(m_device, cmd);
        if (!bindings.BindShader(shader) || !bindings.BindBufferResource(0, m_primitiveBuffer.get()) ||
            !bindings.BindTextureOutput(output))
        {
            return false;
        }
        cmd->BeginEvent("SDFGI_Trace");

        // Update constant buffer with trace parameters
        auto validated = constants;
        validated.primitiveCount = static_cast<int>(m_primitiveCount);
        validated.outputWidth = static_cast<float>(m_width);
        validated.outputHeight = static_cast<float>(m_height);
        validated.temporalBlend = std::clamp(validated.temporalBlend, 0.0f, 1.0f);
        m_device->UpdateBuffer(m_traceConstantBuffer.get(), &validated, sizeof(validated));

        // Bind resources:
        // t0 = SDF primitive structured buffer (bound as shader resource on the buffer)
        // t1..tN = GBuffer textures
        // u0 = Output UAV texture
        // b0 = Trace constants

        cmd->SetConstantBuffer(RHI::RHIShaderStage::Compute, 0, m_traceConstantBuffer.get());

        // Bind GBuffer SRVs starting at slot 1 (slot 0 is the structured buffer, bound separately)
        for (uint32_t i = 0; i < srvCount; ++i)
        {
            if (!srvs[i] || srvs[i] == output || srvs[i]->GetNativeHandle() == output->GetNativeHandle() ||
                srvs[i]->GetWidth() < m_width || srvs[i]->GetHeight() < m_height)
            {
                cmd->EndEvent();
                return false;
            }
            cmd->SetShaderResource(RHI::RHIShaderStage::Compute, i + 1, srvs[i]);
        }

        // Dispatch compute shader: ceil(width/8) x ceil(height/8) x 1
        uint32_t dispatchX = m_width / 8 + (m_width % 8 != 0);
        uint32_t dispatchY = m_height / 8 + (m_height % 8 != 0);
        cmd->Dispatch(dispatchX, dispatchY, 1);

        cmd->EndEvent();
        return true;
    }

} // namespace Spark::Graphics
