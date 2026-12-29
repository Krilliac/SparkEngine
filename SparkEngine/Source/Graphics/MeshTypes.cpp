/**
 * @file MeshTypes.cpp
 * @brief Preserve engine assertion behavior for the public native Vertex constructor.
 */

#include "MeshTypes.h"
#include "Utils/Assert.h"

#include <algorithm>
#include <cmath>

Vertex::Vertex(const XMFLOAT3& p, const XMFLOAT3& n, const XMFLOAT2& t) : Position(p), Normal(n), TexCoord(t)
{
    ASSERT(std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z));
    ASSERT(std::isfinite(n.x) && std::isfinite(n.y) && std::isfinite(n.z));
    ASSERT(std::isfinite(t.x) && std::isfinite(t.y));
}

namespace Spark::Graphics
{
    MeshData BuildSmoothSphereMeshData(float radius, int slices, int stacks)
    {
        MeshData data;
        if (!std::isfinite(radius) || radius <= 0.0f)
        {
            return data;
        }

        slices = std::max(slices, 3);
        stacks = std::max(stacks, 2);

        constexpr float kPi = 3.14159265358979323846f;
        constexpr float kTwoPi = 6.28318530717958647692f;

        const size_t interiorRings = static_cast<size_t>(stacks - 1);
        const size_t ringStride = static_cast<size_t>(slices + 1);
        const size_t totalVertices = static_cast<size_t>(slices) * 2 + interiorRings * ringStride;
        const size_t totalIndices =
            static_cast<size_t>(slices) * 6 + static_cast<size_t>(stacks - 2) * static_cast<size_t>(slices) * 6;

        data.vertices.reserve(totalVertices);
        data.indices.reserve(totalIndices);

        // North-pole fan vertices: one per slice for continuous UVs, exact +Y analytical normal.
        const unsigned int northPoleBase = 0;
        for (int j = 0; j < slices; ++j)
        {
            const float u = (static_cast<float>(j) + 0.5f) / static_cast<float>(slices);
            data.vertices.emplace_back(XMFLOAT3{0.0f, radius, 0.0f}, XMFLOAT3{0.0f, 1.0f, 0.0f}, XMFLOAT2{u, 0.0f});
        }

        // Interior latitude rings (1 .. stacks - 1).
        const unsigned int firstRingBase = static_cast<unsigned int>(data.vertices.size());
        for (int i = 1; i < stacks; ++i)
        {
            const float v = static_cast<float>(i) / static_cast<float>(stacks);
            const float phi = v * kPi;
            const float sinPhi = std::sin(phi);
            const float cosPhi = std::cos(phi);

            for (int j = 0; j <= slices; ++j)
            {
                const float u = static_cast<float>(j) / static_cast<float>(slices);
                // Keep seam j == slices bit-identical in position/normal to j == 0.
                const float theta = (j == slices) ? 0.0f : (u * kTwoPi);
                const float cosTheta = (j == slices) ? 1.0f : std::cos(theta);
                const float sinTheta = (j == slices) ? 0.0f : std::sin(theta);

                XMFLOAT3 normal{sinPhi * cosTheta, cosPhi, sinPhi * sinTheta};
                const float len = std::sqrt(normal.x * normal.x + normal.y * normal.y + normal.z * normal.z);
                if (len > 1.0e-8f)
                {
                    normal.x /= len;
                    normal.y /= len;
                    normal.z /= len;
                }
                else
                {
                    normal = {0.0f, 1.0f, 0.0f};
                }

                const XMFLOAT3 pos{radius * normal.x, radius * normal.y, radius * normal.z};
                data.vertices.emplace_back(pos, normal, XMFLOAT2{u, v});
            }
        }

        // South-pole fan vertices: exact -Y analytical normal.
        const unsigned int southPoleBase = static_cast<unsigned int>(data.vertices.size());
        for (int j = 0; j < slices; ++j)
        {
            const float u = (static_cast<float>(j) + 0.5f) / static_cast<float>(slices);
            data.vertices.emplace_back(XMFLOAT3{0.0f, -radius, 0.0f}, XMFLOAT3{0.0f, -1.0f, 0.0f}, XMFLOAT2{u, 1.0f});
        }

        const unsigned int stride = static_cast<unsigned int>(slices + 1);

        // North-pole cap fan (outward clockwise winding in left-handed D3D11 coordinates).
        for (int j = 0; j < slices; ++j)
        {
            const unsigned int pole = northPoleBase + static_cast<unsigned int>(j);
            const unsigned int r0 = firstRingBase + static_cast<unsigned int>(j);
            const unsigned int r1 = r0 + 1;
            data.indices.push_back(pole);
            data.indices.push_back(r1);
            data.indices.push_back(r0);
        }

        // Interior quad strips (rings 1 .. stacks - 2).
        for (int ring = 0; ring < stacks - 2; ++ring)
        {
            const unsigned int upperRing = firstRingBase + static_cast<unsigned int>(ring) * stride;
            const unsigned int lowerRing = upperRing + stride;
            for (int j = 0; j < slices; ++j)
            {
                const unsigned int u0 = upperRing + static_cast<unsigned int>(j);
                const unsigned int u1 = u0 + 1;
                const unsigned int l0 = lowerRing + static_cast<unsigned int>(j);
                const unsigned int l1 = l0 + 1;

                data.indices.push_back(u0);
                data.indices.push_back(u1);
                data.indices.push_back(l0);

                data.indices.push_back(u1);
                data.indices.push_back(l1);
                data.indices.push_back(l0);
            }
        }

        // South-pole cap fan.
        const unsigned int lastRingBase = firstRingBase + static_cast<unsigned int>(stacks - 2) * stride;
        for (int j = 0; j < slices; ++j)
        {
            const unsigned int r0 = lastRingBase + static_cast<unsigned int>(j);
            const unsigned int r1 = r0 + 1;
            const unsigned int pole = southPoleBase + static_cast<unsigned int>(j);
            data.indices.push_back(r0);
            data.indices.push_back(r1);
            data.indices.push_back(pole);
        }

        return data;
    }
} // namespace Spark::Graphics
