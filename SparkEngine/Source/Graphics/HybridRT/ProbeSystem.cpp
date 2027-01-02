/**
 * @file ProbeSystem.cpp
 * @brief Irradiance probe grid management and compute dispatch
 *
 * Manages a 3D grid of irradiance probes that cache GI via spherical harmonics.
 * Probes are placed on a regular grid and updated incrementally each frame by
 * dispatching ProbeUpdate.hlsl (sphere tracing from probe positions).
 *
 * Uses SSAOKernel::GenerateKernel() from ScreenSpaceEffects for generating
 * well-distributed hemisphere sample directions for probe ray tracing.
 */

#include "ProbeSystem.h"
#include "HybridRTComputeBindings.h"
#include "SDFSceneManager.h"
#include "../RHI/RHIDevice.h"
#include "../RHI/RHIResources.h"
#include "../../Utils/LogMacros.h"

#include <algorithm>
#include <limits>

namespace Spark::Graphics
{

    ProbeSystem::~ProbeSystem()
    {
        Shutdown();
    }

    bool ProbeSystem::IsValidConfig(const ProbeGridConfig& config)
    {
        if (config.dimensionsX <= 0 || config.dimensionsY <= 0 || config.dimensionsZ <= 0 ||
            !std::isfinite(config.spacing) || config.spacing <= 0.0f || !IsFiniteRTVector(config.origin) ||
            !std::isfinite(config.hysteresis) || config.hysteresis < 0.0f || config.hysteresis > 1.0f ||
            config.raysPerProbe <= 0 || config.raysPerProbe > 4096)
        {
            return false;
        }
        const uint64_t xy = uint64_t(config.dimensionsX) * uint64_t(config.dimensionsY);
        if (xy > kMaxProbes / uint64_t(config.dimensionsZ))
        {
            return false;
        }
        const auto finiteEnd = [&](float origin, int32_t dimension)
        {
            const double end = double(origin) + double(dimension - 1) * config.spacing;
            return std::isfinite(end) && std::abs(end) <= double(std::numeric_limits<float>::max());
        };
        return finiteEnd(config.origin.x, config.dimensionsX) && finiteEnd(config.origin.y, config.dimensionsY) &&
               finiteEnd(config.origin.z, config.dimensionsZ);
    }

    bool ProbeSystem::Initialize(RHI::IRHIDevice* device, const ProbeGridConfig& config)
    {
        if (!device || !IsValidConfig(config))
        {
            return false;
        }
        const auto validated = config;
        Shutdown();
        m_device = device;
        m_config = validated;

        uint32_t probeCount = GetProbeCount();
        if (probeCount == 0)
        {
            return false;
        }

        // Create probe structured buffer (RW for compute update)
        RHI::RHIBufferDesc probeBufDesc;
        probeBufDesc.size = sizeof(ProbeData) * probeCount;
        probeBufDesc.stride = sizeof(ProbeData);
        probeBufDesc.usage = RHI::RHIBufferUsage::Structured | RHI::RHIBufferUsage::Storage;
        probeBufDesc.access = RHI::RHIBufferAccess::Static;
        probeBufDesc.debugName = "ProbeGrid_Buffer";
        m_probeBuffer = device->CreateBuffer(probeBufDesc);
        if (!m_probeBuffer)
        {
            Shutdown();
            return false;
        }

        // Constant buffers for update and interpolation
        RHI::RHIBufferDesc cbDesc;
        cbDesc.size = 256; // Padded to 256 for alignment
        cbDesc.usage = RHI::RHIBufferUsage::Constant;
        cbDesc.access = RHI::RHIBufferAccess::Dynamic;

        cbDesc.debugName = "ProbeUpdate_Constants";
        m_updateConstants = device->CreateBuffer(cbDesc);

        cbDesc.debugName = "ProbeInterpolate_Constants";
        m_interpConstants = device->CreateBuffer(cbDesc);

        // Load compute shaders
        RHI::RHIShaderDesc updateCS;
        updateCS.stage = RHI::RHIShaderStage::Compute;
        updateCS.filePath = "Shaders/HLSL/RayTracing/ProbeUpdate.hlsl";
        updateCS.entryPoint = "CSUpdateProbes";
        updateCS.debugName = "ProbeUpdate_CS";
        m_updateCS = CreateHybridRTComputeShader(device, updateCS);

        RHI::RHIShaderDesc interpCS;
        interpCS.stage = RHI::RHIShaderStage::Compute;
        interpCS.filePath = "Shaders/HLSL/RayTracing/ProbeInterpolate.hlsl";
        interpCS.entryPoint = "CSInterpolateProbes";
        interpCS.debugName = "ProbeInterpolate_CS";
        m_interpolateCS = CreateHybridRTComputeShader(device, interpCS);

        // Generate hemisphere sample directions using existing SSAOKernel infrastructure
        // These are used as the ray directions for probe updates
        m_sampleDirections = SSAOKernel::GenerateKernel(m_config.raysPerProbe, 7919);

        // Build initial probe grid positions
        BuildProbeGrid();

        m_initialized = m_updateConstants && m_interpConstants && m_updateCS && m_interpolateCS;
        if (!m_initialized)
        {
            Shutdown();
            return false;
        }
        SPARK_LOG_INFO(Spark::LogCategory::Graphics,
                       "ProbeSystem initialized: %dx%dx%d grid (%u probes), spacing=%.1f, %d rays/probe",
                       m_config.dimensionsX, m_config.dimensionsY, m_config.dimensionsZ, GetProbeCount(),
                       m_config.spacing, m_config.raysPerProbe);
        return true;
    }

    void ProbeSystem::Shutdown()
    {
        m_probeBuffer.reset();
        m_updateConstants.reset();
        m_interpConstants.reset();
        m_updateCS.reset();
        m_interpolateCS.reset();
        m_device = nullptr;
        m_initialized = false;
        std::vector<SamplePoint>().swap(m_sampleDirections);
        m_config.dimensionsX = m_config.dimensionsY = m_config.dimensionsZ = 0;
    }

    uint32_t ProbeSystem::GetProbeCount() const
    {
        if (!IsValidConfig(m_config))
        {
            return 0;
        }
        return static_cast<uint32_t>(uint64_t(m_config.dimensionsX) * uint64_t(m_config.dimensionsY) *
                                     uint64_t(m_config.dimensionsZ));
    }

    void ProbeSystem::UpdateGridOrigin(const DirectX::XMFLOAT3& cameraPos)
    {
        if (!IsFiniteRTVector(cameraPos) || !IsValidConfig(m_config))
        {
            return;
        }
        const auto snap = [&](float camera, int32_t dimension)
        {
            const double spacing = m_config.spacing;
            return std::floor(double(camera) / spacing - double(dimension) * 0.5) * spacing;
        };
        const double x = snap(cameraPos.x, m_config.dimensionsX);
        const double y = snap(cameraPos.y, m_config.dimensionsY);
        const double z = snap(cameraPos.z, m_config.dimensionsZ);
        const double maxFloat = std::numeric_limits<float>::max();
        if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z) || std::abs(x) > maxFloat ||
            std::abs(y) > maxFloat || std::abs(z) > maxFloat)
        {
            return;
        }
        auto next = m_config;
        next.origin = {static_cast<float>(x), static_cast<float>(y), static_cast<float>(z)};
        if (!IsValidConfig(next))
        {
            return;
        }
        if (next.origin.x == m_config.origin.x && next.origin.y == m_config.origin.y &&
            next.origin.z == m_config.origin.z)
        {
            return;
        }
        m_config = next;

        // Rebuild grid with new origin
        BuildProbeGrid();
    }

    void ProbeSystem::BuildProbeGrid()
    {
        const uint32_t probeCount = GetProbeCount();
        if (!m_device || !m_probeBuffer || probeCount == 0)
        {
            return;
        }
        std::vector<ProbeData> probes(probeCount);

        uint32_t idx = 0;
        for (int32_t z = 0; z < m_config.dimensionsZ; ++z)
        {
            for (int32_t y = 0; y < m_config.dimensionsY; ++y)
            {
                for (int32_t x = 0; x < m_config.dimensionsX; ++x)
                {
                    probes[idx].position = {
                        static_cast<float>(double(m_config.origin.x) + double(x) * m_config.spacing),
                        static_cast<float>(double(m_config.origin.y) + double(y) * m_config.spacing),
                        static_cast<float>(double(m_config.origin.z) + double(z) * m_config.spacing)};
                    probes[idx].padding = 0.0f;
                    // SH coefficients start at zero — will be filled by update passes
                    for (auto& sh : probes[idx].shCoeffs)
                    {
                        sh = {0, 0, 0, 0};
                    }
                    ++idx;
                }
            }
        }

        if (m_probeBuffer && m_device)
        {
            m_device->UpdateBuffer(m_probeBuffer.get(), probes.data(), sizeof(ProbeData) * probeCount);
        }
    }

    void ProbeSystem::UpdateProbes(RHI::IRHICommandList* cmd, const DirectX::XMFLOAT3& lightDir, float lightIntensity,
                                   RHI::IRHIBuffer* sdfPrimitives, uint32_t primitiveCount)
    {
        if (!m_initialized || !cmd || !m_updateCS || !IsFiniteRTVector(lightDir) || !std::isfinite(lightIntensity) ||
            lightIntensity < 0.0f || (lightDir.x == 0.0f && lightDir.y == 0.0f && lightDir.z == 0.0f) ||
            primitiveCount > SDFSceneManager::kMaxPrimitives)
        {
            return;
        }
        if (primitiveCount != 0 && (!sdfPrimitives || sdfPrimitives->GetStride() != sizeof(SDFPrimitive) ||
                                    primitiveCount > sdfPrimitives->GetSize() / sizeof(SDFPrimitive)))
        {
            return;
        }
        SPARK_LOG_TRACE(Spark::LogCategory::Graphics, "Updating %u probes (lightIntensity=%.2f)", GetProbeCount(),
                        lightIntensity);

        HybridRTComputeBindings bindings(m_device, cmd);
        if (!bindings.BindShader(m_updateCS.get()) || !bindings.BindBufferOutput(m_probeBuffer.get()) ||
            (primitiveCount != 0 && !bindings.BindBufferResource(0, sdfPrimitives)))
        {
            return;
        }
        cmd->BeginEvent("ProbeUpdate");

        // Pack constant buffer
        struct
        {
            int32_t probeCount;
            int32_t primitiveCount;
            int32_t raysPerProbe;
            float maxTraceDistance;
            DirectX::XMFLOAT3 lightDir;
            float lightIntensity;
            float hysteresis;
            DirectX::XMFLOAT3 pad;
        } constants = {};

        constants.probeCount = static_cast<int32_t>(GetProbeCount());
        constants.primitiveCount = static_cast<int32_t>(primitiveCount);
        constants.raysPerProbe = m_config.raysPerProbe;
        constants.maxTraceDistance = 50.0f;
        constants.lightDir = lightDir;
        constants.lightIntensity = lightIntensity;
        constants.hysteresis = m_config.hysteresis;
        constants.pad = {0, 0, 0};

        m_device->UpdateBuffer(m_updateConstants.get(), &constants, sizeof(constants));
        cmd->SetConstantBuffer(RHI::RHIShaderStage::Compute, 0, m_updateConstants.get());

        // Dispatch: ceil(probeCount / 64) x 1 x 1
        uint32_t dispatchX = (GetProbeCount() + 63) / 64;
        cmd->Dispatch(dispatchX, 1, 1);

        cmd->EndEvent();
    }

    void ProbeSystem::InterpolateProbes(RHI::IRHICommandList* cmd, RHI::IRHITexture* gbufferNormals,
                                        RHI::IRHITexture* gbufferDepth, const DirectX::XMFLOAT4X4& invViewProj,
                                        float giIntensity, uint32_t screenWidth, uint32_t screenHeight,
                                        RHI::IRHITexture* output)
    {
        if (!m_initialized || !cmd || !m_interpolateCS || !output || !IsFiniteRTMatrix(invViewProj) ||
            !std::isfinite(giIntensity) || giIntensity < 0.0f)
        {
            return;
        }

        if (!gbufferNormals || !gbufferDepth || output == gbufferNormals || output == gbufferDepth ||
            screenWidth == 0 || screenHeight == 0 ||
            screenWidth > std::min({output->GetWidth(), gbufferNormals->GetWidth(), gbufferDepth->GetWidth()}) ||
            screenHeight > std::min({output->GetHeight(), gbufferNormals->GetHeight(), gbufferDepth->GetHeight()}))
        {
            return;
        }
        HybridRTComputeBindings bindings(m_device, cmd);
        if (!bindings.BindShader(m_interpolateCS.get()) || !bindings.BindBufferResource(0, m_probeBuffer.get()) ||
            !bindings.BindTextureOutput(output))
        {
            return;
        }
        cmd->BeginEvent("ProbeInterpolate");

        // Pack constant buffer (matches ProbeInterpolateConstants in HLSL)
        struct
        {
            DirectX::XMFLOAT4X4 invViewProj;
            DirectX::XMFLOAT3 gridOrigin;
            float gridSpacing;
            int32_t gridDimX;
            int32_t gridDimY;
            int32_t gridDimZ;
            float giIntensity;
            float screenWidth;
            float screenHeight;
            float pad[2];
        } constants = {};

        constants.invViewProj = invViewProj;
        constants.gridOrigin = m_config.origin;
        constants.gridSpacing = m_config.spacing;
        constants.gridDimX = m_config.dimensionsX;
        constants.gridDimY = m_config.dimensionsY;
        constants.gridDimZ = m_config.dimensionsZ;
        constants.giIntensity = giIntensity;
        constants.screenWidth = static_cast<float>(screenWidth);
        constants.screenHeight = static_cast<float>(screenHeight);
        constants.pad[0] = constants.pad[1] = 0.0f;

        m_device->UpdateBuffer(m_interpConstants.get(), &constants, sizeof(constants));
        cmd->SetConstantBuffer(RHI::RHIShaderStage::Compute, 0, m_interpConstants.get());
        cmd->SetShaderResource(RHI::RHIShaderStage::Compute, 1, gbufferNormals);
        cmd->SetShaderResource(RHI::RHIShaderStage::Compute, 2, gbufferDepth);

        uint32_t dispatchX = screenWidth / 8 + (screenWidth % 8 != 0);
        uint32_t dispatchY = screenHeight / 8 + (screenHeight % 8 != 0);
        cmd->Dispatch(dispatchX, dispatchY, 1);

        cmd->EndEvent();
    }

} // namespace Spark::Graphics
