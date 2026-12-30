/**
 * @file ClusteredLightCulling.cpp
 * @brief Implementation of CPU-side clustered light culling
 * @author Spark Engine Team
 * @date 2026
 */

#include "ClusteredLightCulling.h"
#include "../Utils/Validate.h"

#include <algorithm>
#include <cmath>
#include <format>

namespace Spark::Graphics
{

    bool ClusteredLightCulling::Initialize(const ClusterConfig& config)
    {
        if (m_initialized)
        {
            Shutdown();
        }

        if (config.gridX == 0 || config.gridY == 0 || config.gridZ == 0 || config.maxLightsPerCluster == 0)
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Graphics,
                            "ClusteredLightCulling: invalid zero dimension in config (%ux%ux%u, maxPerCluster=%u)",
                            config.gridX, config.gridY, config.gridZ, config.maxLightsPerCluster);
            return false;
        }

        const uint64_t planeCount = static_cast<uint64_t>(config.gridX) * config.gridY;
        if (planeCount > UINT32_MAX / config.gridZ)
        {
            return false;
        }
        const uint64_t clusterCount64 = planeCount * config.gridZ;
        if (clusterCount64 > UINT32_MAX || clusterCount64 > UINT32_MAX / config.maxLightsPerCluster)
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Graphics, "ClusteredLightCulling: cluster*light overflow (%llu * %u)",
                            static_cast<unsigned long long>(clusterCount64), config.maxLightsPerCluster);
            return false;
        }

        // Bound CPU allocation as well as arithmetic for untrusted configurations.
        if (clusterCount64 > 1024u * 1024u || clusterCount64 * config.maxLightsPerCluster > 16u * 1024u * 1024u ||
            config.maxTotalLights > 1024u * 1024u)
        {
            return false;
        }

        m_config = config;
        uint32_t clusterCount = static_cast<uint32_t>(clusterCount64);
        m_clusterAABBs.resize(clusterCount);
        m_clusterLightCounts.resize(clusterCount, 0);
        m_clusterLightIndices.resize(static_cast<size_t>(clusterCount) * m_config.maxLightsPerCluster, 0);

        m_lights.reserve(m_config.maxTotalLights);
        m_initialized = true;

        SPARK_LOG_INFO(Spark::LogCategory::Graphics, "ClusteredLightCulling initialized (grid=%ux%ux%u, %u clusters)",
                       config.gridX, config.gridY, config.gridZ, clusterCount);
        return true;
    }

    void ClusteredLightCulling::Update(const XMFLOAT4X4& viewMatrix, const XMFLOAT4X4& projMatrix, float nearZ,
                                       float farZ)
    {
        Update(viewMatrix, projMatrix, nearZ, farZ, 1, 1);
    }

    void ClusteredLightCulling::Update(const XMFLOAT4X4& viewMatrix, const XMFLOAT4X4& projMatrix, float nearZ,
                                       float farZ, uint32_t viewportWidth, uint32_t viewportHeight)
    {
        if (!m_initialized)
        {
            return;
        }

        if (viewportWidth == 0 || viewportHeight == 0 || !std::isfinite(nearZ) || !std::isfinite(farZ) ||
            nearZ <= 0.0f || farZ <= nearZ)
        {
            std::fill(m_clusterLightCounts.begin(), m_clusterLightCounts.end(), 0);
            return;
        }
        for (int row = 0; row < 4; ++row)
        {
            for (int column = 0; column < 4; ++column)
            {
                if (!std::isfinite(viewMatrix.m[row][column]) || !std::isfinite(projMatrix.m[row][column]))
                {
                    std::fill(m_clusterLightCounts.begin(), m_clusterLightCounts.end(), 0);
                    return;
                }
            }
        }
        RebuildClusterGrid(projMatrix, nearZ, farZ);
        AssignLightsToClusters(viewMatrix);
    }

    void ClusteredLightCulling::AddLight(const LightData& light)
    {
        if (!m_initialized)
        {
            return;
        }

        if (!std::isfinite(light.position.x) || !std::isfinite(light.position.y) || !std::isfinite(light.position.z) ||
            !std::isfinite(light.radius) || light.radius <= 0.0f || !std::isfinite(light.color.x) ||
            !std::isfinite(light.color.y) || !std::isfinite(light.color.z) || !std::isfinite(light.intensity) ||
            light.intensity < 0.0f)
        {
            return;
        }
        if (m_lights.size() < m_config.maxTotalLights)
        {
            m_lights.push_back(light);
        }
        else
        {
            SPARK_LOG_WARN(Spark::LogCategory::Graphics, "ClusteredLightCulling: light overflow, max %u reached",
                           m_config.maxTotalLights);
        }
    }

    void ClusteredLightCulling::ClearLights()
    {
        m_lights.clear();
        std::fill(m_clusterLightCounts.begin(), m_clusterLightCounts.end(), 0);
    }

    uint32_t ClusteredLightCulling::GetClusterCount() const
    {
        return static_cast<uint32_t>(m_clusterAABBs.size());
    }

    uint32_t ClusteredLightCulling::GetActiveLightCount() const
    {
        return static_cast<uint32_t>(m_lights.size());
    }

    const ClusterConfig& ClusteredLightCulling::GetConfig() const
    {
        return m_config;
    }

    uint32_t ClusteredLightCulling::GetClusterLightCount(uint32_t clusterIndex) const
    {
        if (clusterIndex >= GetClusterCount())
        {
            return 0;
        }
        return m_clusterLightCounts[clusterIndex];
    }

    const uint32_t* ClusteredLightCulling::GetClusterLightIndices(uint32_t clusterIndex) const
    {
        if (clusterIndex >= GetClusterCount())
        {
            return nullptr;
        }
        return &m_clusterLightIndices[static_cast<size_t>(clusterIndex) * m_config.maxLightsPerCluster];
    }

    std::string ClusteredLightCulling::Console_GetStatus() const
    {
        if (!m_initialized)
        {
            return "ClusteredLightCulling: Not initialized\n";
        }

        uint32_t totalAssigned = 0;
        uint32_t maxPerCluster = 0;
        uint32_t clustersWithLights = 0;

        for (uint32_t i = 0; i < GetClusterCount(); ++i)
        {
            uint32_t count = m_clusterLightCounts[i];
            totalAssigned += count;
            maxPerCluster = std::max(maxPerCluster, count);
            if (count > 0)
            {
                ++clustersWithLights;
            }
        }

        std::string status = "ClusteredLightCulling:\n";
        status += std::format("  Grid: {}x{}x{} ({} clusters)\n", m_config.gridX, m_config.gridY, m_config.gridZ,
                              GetClusterCount());
        status += std::format("  Active lights: {}/{}\n", m_lights.size(), m_config.maxTotalLights);
        status += std::format("  Clusters with lights: {}\n", clustersWithLights);
        status += std::format("  Max lights in one cluster: {}\n", maxPerCluster);
        status += std::format("  Total light-cluster assignments: {}\n", totalAssigned);

        return status;
    }

    void ClusteredLightCulling::Shutdown()
    {
        SPARK_LOG_INFO(Spark::LogCategory::Graphics, "ClusteredLightCulling shutting down");
        m_gpuClusterBuffer.reset();
        m_gpuLightIndexBuffer.reset();
        m_lights.clear();
        m_clusterAABBs.clear();
        m_clusterLightCounts.clear();
        m_clusterLightIndices.clear();
        m_initialized = false;
    }

    void ClusteredLightCulling::RebuildClusterGrid(const XMFLOAT4X4& projMatrix, float nearZ, float farZ)
    {
        // Use logarithmic depth slicing for better distribution of clusters along Z.
        // Each cluster's near/far are computed in view space, then the X/Y extents
        // are derived from the projection matrix to form an AABB in view space.

        const double logNear = std::log(static_cast<double>(nearZ));
        const double logFar = std::log(static_cast<double>(farZ));
        const double logRange = logFar - logNear;

        // Extract projection parameters for X and Y extent computation.
        // proj._11 = 1 / (aspect * tan(fovY/2)), proj._22 = 1 / tan(fovY/2)
        float invProjX = (std::isfinite(projMatrix.m[0][0]) && std::abs(projMatrix.m[0][0]) > 1.0e-6f)
                             ? (1.0f / projMatrix.m[0][0])
                             : 1.0f;
        float invProjY = (std::isfinite(projMatrix.m[1][1]) && std::abs(projMatrix.m[1][1]) > 1.0e-6f)
                             ? (1.0f / projMatrix.m[1][1])
                             : 1.0f;

        for (uint32_t z = 0; z < m_config.gridZ; ++z)
        {
            // Logarithmic depth slice boundaries
            float sliceNear = static_cast<float>(std::exp(logNear + logRange * z / m_config.gridZ));
            float sliceFar = static_cast<float>(std::exp(logNear + logRange * (z + 1) / m_config.gridZ));

            for (uint32_t y = 0; y < m_config.gridY; ++y)
            {
                for (uint32_t x = 0; x < m_config.gridX; ++x)
                {
                    uint32_t idx = x + y * m_config.gridX + z * m_config.gridX * m_config.gridY;

                    // Normalized tile coordinates [0, 1]
                    float tileMinX = static_cast<float>(x) / static_cast<float>(m_config.gridX);
                    float tileMaxX = static_cast<float>(x + 1) / static_cast<float>(m_config.gridX);
                    float tileMinY = static_cast<float>(y) / static_cast<float>(m_config.gridY);
                    float tileMaxY = static_cast<float>(y + 1) / static_cast<float>(m_config.gridY);

                    // Map [0,1] to NDC [-1,1]
                    float ndcMinX = tileMinX * 2.0f - 1.0f;
                    float ndcMaxX = tileMaxX * 2.0f - 1.0f;
                    float ndcMinY = tileMinY * 2.0f - 1.0f;
                    float ndcMaxY = tileMaxY * 2.0f - 1.0f;

                    // Evaluate all 4 depth-slice corners per axis so off-center
                    // tiles (e.g. negative NDC where ndcMaxX * sliceFar < ndcMaxX * sliceNear)
                    // encompass both near and far frustum faces without false-culling lights.
                    const float xNear0 = ndcMinX * invProjX * sliceNear;
                    const float xNear1 = ndcMaxX * invProjX * sliceNear;
                    const float xFar0 = ndcMinX * invProjX * sliceFar;
                    const float xFar1 = ndcMaxX * invProjX * sliceFar;

                    const float yNear0 = ndcMinY * invProjY * sliceNear;
                    const float yNear1 = ndcMaxY * invProjY * sliceNear;
                    const float yFar0 = ndcMinY * invProjY * sliceFar;
                    const float yFar1 = ndcMaxY * invProjY * sliceFar;

                    auto& aabb = m_clusterAABBs[idx];
                    aabb.minBounds = {std::min({xNear0, xNear1, xFar0, xFar1}),
                                      std::min({yNear0, yNear1, yFar0, yFar1}), sliceNear};
                    aabb.maxBounds = {std::max({xNear0, xNear1, xFar0, xFar1}),
                                      std::max({yNear0, yNear1, yFar0, yFar1}), sliceFar};
                }
            }
        }
    }

    void ClusteredLightCulling::AssignLightsToClusters(const XMFLOAT4X4& viewMatrix)
    {
        // Reset all cluster light counts
        std::fill(m_clusterLightCounts.begin(), m_clusterLightCounts.end(), 0);
        if (m_clusterAABBs.empty())
        {
            return;
        }

        const float gridNearZ = m_clusterAABBs.front().minBounds.z;
        const float gridFarZ = m_clusterAABBs.back().maxBounds.z;

        for (uint32_t lightIdx = 0; lightIdx < static_cast<uint32_t>(m_lights.size()); ++lightIdx)
        {
            const auto& light = m_lights[lightIdx];
            if (!std::isfinite(light.radius) || light.radius <= 0.0f)
            {
                continue;
            }

            // Transform light position into view space
            XMFLOAT3 viewPos = TransformPoint(light.position, viewMatrix);
            if (!std::isfinite(viewPos.x) || !std::isfinite(viewPos.y) || !std::isfinite(viewPos.z))
            {
                continue;
            }

            // --- Z-slice range culling ---
            float lightZMin = viewPos.z - light.radius;
            float lightZMax = viewPos.z + light.radius;
            if (lightZMax < gridNearZ || lightZMin > gridFarZ)
            {
                continue;
            }

            uint32_t zStart = m_config.gridZ;
            uint32_t zEnd = 0;

            // Find the first Z slice whose far bound is >= lightZMin
            for (uint32_t z = 0; z < m_config.gridZ; ++z)
            {
                uint32_t sampleIdx = z * m_config.gridX * m_config.gridY; // First cluster in slice z
                if (m_clusterAABBs[sampleIdx].maxBounds.z >= lightZMin)
                {
                    zStart = z;
                    break;
                }
            }
            // Find the last Z slice whose near bound is <= lightZMax
            for (uint32_t z = m_config.gridZ; z > zStart; --z)
            {
                uint32_t sampleIdx = (z - 1) * m_config.gridX * m_config.gridY;
                if (m_clusterAABBs[sampleIdx].minBounds.z <= lightZMax)
                {
                    zEnd = z;
                    break;
                }
            }

            // Only test clusters in the affected Z-slice range
            for (uint32_t z = zStart; z < zEnd; ++z)
            {
                for (uint32_t y = 0; y < m_config.gridY; ++y)
                {
                    for (uint32_t x = 0; x < m_config.gridX; ++x)
                    {
                        uint32_t c = x + y * m_config.gridX + z * m_config.gridX * m_config.gridY;

                        if (m_clusterLightCounts[c] >= m_config.maxLightsPerCluster)
                        {
                            continue;
                        }

                        if (SphereIntersectsAABB(viewPos, light.radius, m_clusterAABBs[c]))
                        {
                            uint32_t offset = c * m_config.maxLightsPerCluster + m_clusterLightCounts[c];
                            m_clusterLightIndices[offset] = lightIdx;
                            ++m_clusterLightCounts[c];
                        }
                    }
                }
            }
        }
    }

    bool ClusteredLightCulling::SphereIntersectsAABB(const XMFLOAT3& center, float radius, const ClusterAABB& aabb)
    {
        // Squared distance from sphere center to nearest AABB point
        double distSq = 0.0;

        auto clampAxis = [](float val, float minVal, float maxVal, double& outDistSq)
        {
            if (val < minVal)
            {
                double d = static_cast<double>(minVal) - val;
                outDistSq += d * d;
            }
            else if (val > maxVal)
            {
                double d = static_cast<double>(val) - maxVal;
                outDistSq += d * d;
            }
        };

        clampAxis(center.x, aabb.minBounds.x, aabb.maxBounds.x, distSq);
        clampAxis(center.y, aabb.minBounds.y, aabb.maxBounds.y, distSq);
        clampAxis(center.z, aabb.minBounds.z, aabb.maxBounds.z, distSq);

        return distSq <= static_cast<double>(radius) * radius;
    }

    XMFLOAT3 ClusteredLightCulling::TransformPoint(const XMFLOAT3& point, const XMFLOAT4X4& matrix)
    {
        // Row-major 4x4 transform: result = point * matrix (homogeneous, w=1)
        float x = point.x * matrix.m[0][0] + point.y * matrix.m[1][0] + point.z * matrix.m[2][0] + matrix.m[3][0];
        float y = point.x * matrix.m[0][1] + point.y * matrix.m[1][1] + point.z * matrix.m[2][1] + matrix.m[3][1];
        float z = point.x * matrix.m[0][2] + point.y * matrix.m[1][2] + point.z * matrix.m[2][2] + matrix.m[3][2];
        float w = point.x * matrix.m[0][3] + point.y * matrix.m[1][3] + point.z * matrix.m[2][3] + matrix.m[3][3];

        if (w != 0.0f && w != 1.0f)
        {
            x /= w;
            y /= w;
            z /= w;
        }

        return {x, y, z};
    }

    // =========================================================================
    // GPU resource management
    // =========================================================================

    bool ClusteredLightCulling::CreateGPUBuffers(Spark::RHI::IRHIDevice* device)
    {
        if (!device)
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Graphics, "ClusteredLightCulling::CreateGPUBuffers: null device");
            return false;
        }

        if (!m_initialized)
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Graphics,
                            "ClusteredLightCulling::CreateGPUBuffers: system not initialized");
            return false;
        }

        uint32_t clusterCount = GetClusterCount();

        // Cluster light counts buffer (one uint32_t per cluster)
        Spark::RHI::RHIBufferDesc clusterDesc;
        clusterDesc.size = clusterCount * sizeof(uint32_t);
        clusterDesc.stride = sizeof(uint32_t);
        clusterDesc.usage = Spark::RHI::RHIBufferUsage::Structured;
        clusterDesc.access = Spark::RHI::RHIBufferAccess::Dynamic;
        clusterDesc.debugName = "ClusteredCulling_ClusterCounts";

        m_gpuClusterBuffer = device->CreateBuffer(clusterDesc);
        if (!m_gpuClusterBuffer || !m_gpuClusterBuffer->IsValid())
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Graphics,
                            "ClusteredLightCulling::CreateGPUBuffers: failed to create cluster count buffer");
            m_gpuClusterBuffer.reset();
            return false;
        }

        // Light index list buffer (maxLightsPerCluster indices per cluster)
        Spark::RHI::RHIBufferDesc indexDesc;
        indexDesc.size = static_cast<uint64_t>(clusterCount) * m_config.maxLightsPerCluster * sizeof(uint32_t);
        indexDesc.stride = sizeof(uint32_t);
        indexDesc.usage = Spark::RHI::RHIBufferUsage::Structured;
        indexDesc.access = Spark::RHI::RHIBufferAccess::Dynamic;
        indexDesc.debugName = "ClusteredCulling_LightIndices";

        m_gpuLightIndexBuffer = device->CreateBuffer(indexDesc);
        if (!m_gpuLightIndexBuffer || !m_gpuLightIndexBuffer->IsValid())
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Graphics,
                            "ClusteredLightCulling::CreateGPUBuffers: failed to create light index buffer");
            m_gpuClusterBuffer.reset();
            m_gpuLightIndexBuffer.reset();
            return false;
        }

        SPARK_LOG_INFO(Spark::LogCategory::Graphics,
                       "ClusteredLightCulling GPU buffers created (clusters=%u, maxPerCluster=%u)", clusterCount,
                       m_config.maxLightsPerCluster);
        return true;
    }

    void ClusteredLightCulling::UploadToGPU(Spark::RHI::IRHIDevice* device)
    {
        if (!device || !m_gpuClusterBuffer || !m_gpuLightIndexBuffer)
        {
            return;
        }

        if (!m_initialized)
        {
            return;
        }

        // Upload per-cluster light counts
        device->UpdateBuffer(m_gpuClusterBuffer.get(), m_clusterLightCounts.data(),
                             m_clusterLightCounts.size() * sizeof(uint32_t));

        // Upload the flat light index array
        device->UpdateBuffer(m_gpuLightIndexBuffer.get(), m_clusterLightIndices.data(),
                             m_clusterLightIndices.size() * sizeof(uint32_t));
    }

    Spark::RHI::IRHIBuffer* ClusteredLightCulling::GetClusterBuffer() const
    {
        return m_gpuClusterBuffer.get();
    }

    Spark::RHI::IRHIBuffer* ClusteredLightCulling::GetLightIndexBuffer() const
    {
        return m_gpuLightIndexBuffer.get();
    }

} // namespace Spark::Graphics
