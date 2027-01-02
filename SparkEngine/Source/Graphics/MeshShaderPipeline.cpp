/**
 * @file MeshShaderPipeline.cpp
 * @brief Mesh shader rendering pipeline implementation
 * @author Spark Engine Team
 * @date 2026
 */

#include "MeshShaderPipeline.h"
#include "../Utils/LogMacros.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <format>
#include <limits>
#include <unordered_map>

namespace Spark::Graphics
{
    namespace
    {
        float EnclosingRadius(double radius)
        {
            if (radius > std::numeric_limits<float>::max())
            {
                return std::numeric_limits<float>::infinity();
            }
            const auto rounded = static_cast<float>(radius);
            return rounded < radius ? std::nextafter(rounded, std::numeric_limits<float>::infinity()) : rounded;
        }
    } // namespace

    bool MeshShaderPipeline::CheckMeshShaderSupport()
    {
        // Mesh shaders require D3D12 with SM 6.5 or Vulkan with VK_EXT_mesh_shader.
        // D3D11 does not support mesh shaders.
        // This check would query D3D12_FEATURE_DATA_D3D12_OPTIONS7::MeshShaderTier
        // or vkGetPhysicalDeviceFeatures2 for VkPhysicalDeviceMeshShaderFeaturesEXT.
        // For now, return false (D3D11 primary backend).
        return false;
    }

    bool MeshShaderPipeline::Initialize(void* device)
    {
        m_stats.meshShadersAvailable = CheckMeshShaderSupport();

        if (!m_stats.meshShadersAvailable)
        {
            SPARK_LOG_WARN(Spark::LogCategory::Graphics,
                           "Mesh shaders not available; falling back to traditional draw calls");
        }
        else
        {
            SPARK_LOG_INFO(Spark::LogCategory::Graphics, "Mesh shader pipeline initialized with hardware support");
        }

        m_initialized = true;
        return true;
    }

    void MeshShaderPipeline::Shutdown()
    {
        m_stats = {};
        m_initialized = false;
    }

    MeshletMesh MeshShaderPipeline::BuildMeshlets(const float* vertices, uint32_t vertexCount, const uint32_t* indices,
                                                  uint32_t indexCount, uint32_t maxVerticesPerMeshlet,
                                                  uint32_t maxTrianglesPerMeshlet) const
    {
        if (!vertices || !indices || !vertexCount || indexCount < 3 || indexCount % 3 != 0 ||
            maxVerticesPerMeshlet < 3 || maxTrianglesPerMeshlet == 0 ||
            static_cast<uint64_t>(vertexCount) > std::numeric_limits<size_t>::max() / (3 * sizeof(float)))
        {
            return {};
        }

        // Each local index occupies one byte of the packed primitive. A larger budget still splits at 256.
        maxVerticesPerMeshlet = std::min(maxVerticesPerMeshlet, 256u);
        MeshletMesh result;
        result.totalVertices = vertexCount;
        const uint32_t triCount = indexCount / 3;
        result.totalTriangles = triCount;

        uint32_t globalUniqueVertexOffset = 0;
        uint32_t globalPrimitiveOffset = 0;

        for (uint32_t startTri = 0; startTri < triCount;)
        {
            GPUMeshlet meshlet = {};
            meshlet.vertexOffset = globalUniqueVertexOffset;
            meshlet.triangleOffset = globalPrimitiveOffset;

            // Consume the source in order. Never rescan the entire remaining mesh on a full vertex set.
            std::unordered_map<uint32_t, uint32_t> local;
            std::vector<uint32_t> meshletUniqueVerts;
            std::vector<uint32_t> meshletPrimitives;
            while (startTri < triCount && meshletPrimitives.size() < maxTrianglesPerMeshlet)
            {
                const auto* triangle = indices + static_cast<size_t>(startTri) * 3;
                const uint32_t a = triangle[0], b = triangle[1], c = triangle[2];
                if (a >= vertexCount || b >= vertexCount || c >= vertexCount)
                {
                    return {};
                }

                size_t added = local.contains(a) ? 0u : 1u;
                if (b != a && !local.contains(b))
                {
                    ++added;
                }
                if (c != a && c != b && !local.contains(c))
                {
                    ++added;
                }
                if (local.size() + added > maxVerticesPerMeshlet)
                {
                    break;
                }

                uint32_t packed = 0;
                for (uint32_t corner = 0; corner < 3; ++corner)
                {
                    const uint32_t index = triangle[corner];
                    const auto [entry, inserted] = local.try_emplace(index, static_cast<uint32_t>(local.size()));
                    if (inserted)
                    {
                        const auto* position = vertices + static_cast<size_t>(index) * 3;
                        if (!std::isfinite(position[0]) || !std::isfinite(position[1]) || !std::isfinite(position[2]))
                        {
                            return {};
                        }
                        meshletUniqueVerts.push_back(index);
                    }
                    packed |= entry->second << (8 * corner);
                }
                meshletPrimitives.push_back(packed);
                ++startTri;
            }

            meshlet.vertexCount = static_cast<uint32_t>(meshletUniqueVerts.size());
            meshlet.triangleCount = static_cast<uint32_t>(meshletPrimitives.size());

            // Compute bounding sphere
            ComputeBoundingSphere(meshlet.boundCenter, &meshlet.boundRadius, vertices, meshletUniqueVerts.data(),
                                  meshlet.vertexCount);
            if (!std::isfinite(meshlet.boundRadius))
            {
                return {};
            }
            // Compute normal cone for backface culling
            ComputeNormalCone(meshlet, vertices, indices);

            // Append to output
            result.meshlets.push_back(meshlet);
            result.uniqueVertexIndices.insert(result.uniqueVertexIndices.end(), meshletUniqueVerts.begin(),
                                              meshletUniqueVerts.end());
            result.primitiveIndices.insert(result.primitiveIndices.end(), meshletPrimitives.begin(),
                                           meshletPrimitives.end());

            globalUniqueVertexOffset += meshlet.vertexCount;
            globalPrimitiveOffset += meshlet.triangleCount;
        }

        // Build a single LOD group containing all meshlets
        SPARK_LOG_DEBUG(Spark::LogCategory::Graphics, "Built %zu meshlets from %u vertices, %u triangles",
                        result.meshlets.size(), vertexCount, indexCount / 3);

        if (!result.meshlets.empty())
        {
            GPUMeshletGroup group = {};
            group.meshletOffset = 0;
            group.meshletCount = static_cast<uint32_t>(result.meshlets.size());
            group.lodError = 0.0f;
            group.parentLodError = 0.0f;

            // Compute the enclosing radius about the stored (rounded) center.
            for (int axis = 0; axis < 3; ++axis)
            {
                double lo = result.meshlets.front().boundCenter[axis];
                double hi = lo;
                for (const auto& m : result.meshlets)
                {
                    const double value = m.boundCenter[axis];
                    lo = std::min(lo, value);
                    hi = std::max(hi, value);
                }
                group.boundCenter[axis] = static_cast<float>((lo + hi) * 0.5);
            }
            double radius = 0.0;
            for (const auto& m : result.meshlets)
            {
                const double x = static_cast<double>(m.boundCenter[0]) - group.boundCenter[0];
                const double y = static_cast<double>(m.boundCenter[1]) - group.boundCenter[1];
                const double z = static_cast<double>(m.boundCenter[2]) - group.boundCenter[2];
                radius = std::max(radius, std::hypot(x, y, z) + m.boundRadius);
            }
            group.boundRadius = EnclosingRadius(radius);
            if (!std::isfinite(group.boundRadius))
            {
                return {};
            }

            result.groups.push_back(group);
        }

        return result;
    }

    void MeshShaderPipeline::RenderMeshletMesh(const MeshletMesh& mesh, const float* worldViewProjection,
                                               const float* worldMatrix, const float* cameraPosition)
    {
        if (!m_initialized || mesh.meshlets.empty())
            return;

        m_stats.totalMeshlets += static_cast<uint32_t>(mesh.meshlets.size());
        m_stats.totalTriangles += mesh.totalTriangles;
        m_stats.dispatchCount++;

        if (m_stats.meshShadersAvailable)
        {
            // D3D12/Vulkan mesh shader dispatch path.
            // When a D3D12 device is available with SM 6.5 support:
            //   1. Bind the mesh shader PSO (amplification + mesh + pixel shaders)
            //   2. Set meshlet/vertex/index SRVs from GPU buffers
            //   3. ID3D12GraphicsCommandList6::DispatchMesh(meshletCount, 1, 1)
            // For Vulkan: vkCmdDrawMeshTasksEXT with VK_EXT_mesh_shader.
            // Currently unreachable — CheckMeshShaderSupport() returns false
            // on the D3D11 primary backend.
        }
        else
        {
            // Fallback: traditional DrawIndexedInstanced
            // The meshlet data can still be used for CPU-side cluster culling
            // before issuing traditional draw calls per visible cluster.
        }
    }

    void MeshShaderPipeline::ComputeNormalCone(GPUMeshlet& meshlet, const float* vertices,
                                               const uint32_t* indices) const
    {
        // Average all face normals in the meshlet to get the cone axis
        float avgNormal[3] = {0.0f, 0.0f, 0.0f};
        int faceCount = 0;

        // Iterate over meshlet's primitive indices to compute face normals
        // (simplified: use the bounding center as default)
        meshlet.coneAxis[0] = 0.0f;
        meshlet.coneAxis[1] = 1.0f;
        meshlet.coneAxis[2] = 0.0f;
        meshlet.coneCutoff = 1.0f; // disabled (always passes)
    }

    void MeshShaderPipeline::ComputeBoundingSphere(float* outCenter, float* outRadius, const float* vertices,
                                                   const uint32_t* indices, uint32_t indexCount) const
    {
        if (!vertices || !indices || indexCount == 0)
        {
            outCenter[0] = outCenter[1] = outCenter[2] = 0.0f;
            *outRadius = 0.0f;
            return;
        }

        // Compute centroid
        double cx = 0.0, cy = 0.0, cz = 0.0;
        for (uint32_t i = 0; i < indexCount; i++)
        {
            const size_t idx = indices[i];
            cx += vertices[idx * 3 + 0];
            cy += vertices[idx * 3 + 1];
            cz += vertices[idx * 3 + 2];
        }
        outCenter[0] = static_cast<float>(cx / indexCount);
        outCenter[1] = static_cast<float>(cy / indexCount);
        outCenter[2] = static_cast<float>(cz / indexCount);

        // Compute max distance from centroid
        double maxDistSq = 0.0;
        for (uint32_t i = 0; i < indexCount; i++)
        {
            const size_t idx = indices[i];
            const double dx = static_cast<double>(vertices[idx * 3 + 0]) - outCenter[0];
            const double dy = static_cast<double>(vertices[idx * 3 + 1]) - outCenter[1];
            const double dz = static_cast<double>(vertices[idx * 3 + 2]) - outCenter[2];
            maxDistSq = std::max(maxDistSq, dx * dx + dy * dy + dz * dz);
        }
        *outRadius = EnclosingRadius(std::sqrt(maxDistSq));
    }

    std::string MeshShaderPipeline::Console_GetStatus() const
    {
        return std::format("MeshShaderPipeline Status:\n"
                           "  Initialized: {}\n"
                           "  Mesh shaders available: {}\n"
                           "  Total meshlets processed: {}\n"
                           "  Visible meshlets: {}\n"
                           "  Culled (backface): {}\n"
                           "  Culled (frustum): {}\n"
                           "  Total triangles: {}\n"
                           "  Dispatch count: {}",
                           m_initialized, m_stats.meshShadersAvailable, m_stats.totalMeshlets, m_stats.visibleMeshlets,
                           m_stats.culledByBackface, m_stats.culledByFrustum, m_stats.totalTriangles,
                           m_stats.dispatchCount);
    }

} // namespace Spark::Graphics
