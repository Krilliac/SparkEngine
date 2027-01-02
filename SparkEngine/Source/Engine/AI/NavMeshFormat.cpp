/**
 * @file NavMeshFormat.cpp
 * @brief .snav decoder and fixed edge-adjacency rebuild
 *
 * Kept apart from NavMesh.cpp so the decoder has no Recast/Detour or logger dependency: the
 * SparkFuzzNavMesh harness links this file alone.
 */

#include "NavMesh.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <format>
#include <istream>
#include <limits>
#include <utility>

namespace Spark::AI
{

    namespace
    {
        /// On-disk record sizes. Every field is a little-endian 32-bit value.
        constexpr uint64_t kVertexRecordBytes = sizeof(float) * 3;
        /// Smallest triangle record: indices(12) + centroid(12) + normal(12) + area(4) + adjacency count(4).
        constexpr uint64_t kMinTriangleRecordBytes = sizeof(uint32_t) * 3 + sizeof(float) * 7 + sizeof(uint32_t);

        constexpr uint32_t kMaxVertices = 10'000'000;
        constexpr uint32_t kMaxTriangles = 10'000'000;
        constexpr uint32_t kMaxAdjacencyPerTriangle = 10'000;
        constexpr uint32_t kMaxVersion = 1;

        /// The format stores no per-triangle area flags. Both builders mark every triangle walkable, and
        /// NavMeshQuery::FindPath skips a neighbor whose flags miss the request's include mask, so a
        /// loaded mesh gets the same default instead of flags 0 (which made every multi-triangle path fail).
        constexpr uint16_t kDefaultTriangleFlags = 0xFFFF;

        /// Bounded cursor: a read never runs past `size`, and the first failure is sticky.
        class SnavCursor
        {
          public:
            SnavCursor(std::istream& stream, uint64_t size) : m_stream(stream), m_remaining(size) {}

            uint64_t Remaining() const { return m_remaining; }

            bool Read(void* destination, uint64_t count)
            {
                if (m_failed || count > m_remaining)
                {
                    m_failed = true;
                    return false;
                }
                if (count == 0)
                {
                    return true;
                }
                m_stream.read(static_cast<char*>(destination), static_cast<std::streamsize>(count));
                if (!m_stream.good())
                {
                    m_failed = true;
                    return false;
                }
                m_remaining -= count;
                return true;
            }

            bool ReadU32(uint32_t& out) { return Read(&out, sizeof(out)); }

            bool ReadFloat3(XMFLOAT3& out)
            {
                float values[3] = {};
                if (!Read(values, sizeof(values)))
                {
                    return false;
                }
                out = XMFLOAT3{values[0], values[1], values[2]};
                return true;
            }

          private:
            std::istream& m_stream;
            uint64_t m_remaining;
            bool m_failed = false;
        };

        bool IsFinite(const XMFLOAT3& v)
        {
            return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
        }

        std::string CountBeyondFile(const char* what, uint64_t count, uint64_t recordBytes, uint64_t remaining)
        {
            return std::format("declares {} {} ({} bytes each) but only {} bytes remain in the file", count, what,
                               recordBytes, remaining);
        }
    } // namespace

    bool DecodeSnav(std::istream& stream, uint64_t size, NavMeshData& out, std::string& error)
    {
        SnavCursor cursor(stream, size);

        char magic[4] = {};
        if (!cursor.Read(magic, sizeof(magic)) || std::memcmp(magic, "SNAV", sizeof(magic)) != 0)
        {
            error = "is not a SparkEngine navmesh (bad magic)";
            return false;
        }

        uint32_t version = 0;
        if (!cursor.ReadU32(version) || version > kMaxVersion)
        {
            error = std::format("has unsupported version {} (max supported: {})", version, kMaxVersion);
            return false;
        }

        NavMeshData mesh;
        cursor.Read(&mesh.cellSize, sizeof(float));
        cursor.Read(&mesh.agentHeight, sizeof(float));
        cursor.Read(&mesh.agentRadius, sizeof(float));
        cursor.ReadFloat3(mesh.boundsMin);
        if (!cursor.ReadFloat3(mesh.boundsMax))
        {
            error = "is truncated in its settings block";
            return false;
        }
        if (!std::isfinite(mesh.cellSize) || !std::isfinite(mesh.agentHeight) || !std::isfinite(mesh.agentRadius) ||
            !IsFinite(mesh.boundsMin) || !IsFinite(mesh.boundsMax))
        {
            error = "has a non-finite setting or bound";
            return false;
        }

        uint32_t vertexCount = 0;
        if (!cursor.ReadU32(vertexCount) || vertexCount > kMaxVertices)
        {
            error = std::format("declares {} vertices (max {})", vertexCount, kMaxVertices);
            return false;
        }
        if (vertexCount > cursor.Remaining() / kVertexRecordBytes)
        {
            error = CountBeyondFile("vertices", vertexCount, kVertexRecordBytes, cursor.Remaining());
            return false;
        }
        mesh.vertices.resize(vertexCount);
        for (uint32_t v = 0; v < vertexCount; ++v)
        {
            if (!cursor.ReadFloat3(mesh.vertices[v].position))
            {
                error = "is truncated in its vertex block";
                return false;
            }
            if (!IsFinite(mesh.vertices[v].position))
            {
                error = std::format("has a non-finite position on vertex {}", v);
                return false;
            }
        }

        uint32_t triangleCount = 0;
        if (!cursor.ReadU32(triangleCount) || triangleCount > kMaxTriangles)
        {
            error = std::format("declares {} triangles (max {})", triangleCount, kMaxTriangles);
            return false;
        }
        if (triangleCount > cursor.Remaining() / kMinTriangleRecordBytes)
        {
            error = CountBeyondFile("triangles", triangleCount, kMinTriangleRecordBytes, cursor.Remaining());
            return false;
        }
        mesh.triangles.resize(triangleCount);
        for (uint32_t t = 0; t < triangleCount; ++t)
        {
            NavTriangle& tri = mesh.triangles[t];
            cursor.ReadU32(tri.indices[0]);
            cursor.ReadU32(tri.indices[1]);
            cursor.ReadU32(tri.indices[2]);
            cursor.ReadFloat3(tri.centroid);
            cursor.ReadFloat3(tri.normal);
            cursor.Read(&tri.area, sizeof(float));
            uint32_t adjacencyCount = 0;
            if (!cursor.ReadU32(adjacencyCount))
            {
                error = std::format("is truncated in triangle {}", t);
                return false;
            }

            // Every NavMeshQuery indexes vertices[indices[k]]; an index past the vertex array is a
            // corrupt mesh, not a triangle to skip.
            for (const uint32_t index : tri.indices)
            {
                if (index >= vertexCount)
                {
                    error =
                        std::format("triangle {} names vertex {} but the mesh has {} vertices", t, index, vertexCount);
                    return false;
                }
            }
            if (!IsFinite(tri.centroid) || !IsFinite(tri.normal) || !std::isfinite(tri.area))
            {
                error = std::format("has a non-finite centroid, normal or area on triangle {}", t);
                return false;
            }

            // The fixed edge links are not stored; UINT32_MAX (no neighbor) until RebuildTriangleAdjacency.
            tri.neighborTriangles[0] = UINT32_MAX;
            tri.neighborTriangles[1] = UINT32_MAX;
            tri.neighborTriangles[2] = UINT32_MAX;
            tri.flags = kDefaultTriangleFlags;

            if (adjacencyCount > kMaxAdjacencyPerTriangle)
            {
                error = std::format("declares {} adjacency entries on triangle {} (max {})", adjacencyCount, t,
                                    kMaxAdjacencyPerTriangle);
                return false;
            }
            if (adjacencyCount > cursor.Remaining() / sizeof(uint32_t))
            {
                error = CountBeyondFile("adjacency entries", adjacencyCount, sizeof(uint32_t), cursor.Remaining());
                return false;
            }
            tri.adjacency.resize(adjacencyCount);
            if (!cursor.Read(tri.adjacency.data(), uint64_t{adjacencyCount} * sizeof(uint32_t)))
            {
                error = std::format("is truncated in the adjacency of triangle {}", t);
                return false;
            }
            for (const uint32_t neighbor : tri.adjacency)
            {
                if (neighbor >= triangleCount)
                {
                    error = std::format("triangle {} links to triangle {} but the mesh has {} triangles", t, neighbor,
                                        triangleCount);
                    return false;
                }
            }
        }

        out = std::move(mesh);
        return true;
    }

    // Game-thread helper borrowing the mesh. Temporary hashes and edge vectors are owned
    // locally, with O(V + T log T) work for ordinary manifold meshes.
    static void RebuildAdjacency(NavMeshData& navMesh, double weldDistSq, double cellSize,
                                 bool oppositeEdgeSlots = false)
    {
        for (auto& tri : navMesh.triangles)
        {
            tri.neighborTriangles[0] = UINT32_MAX;
            tri.neighborTriangles[1] = UINT32_MAX;
            tri.neighborTriangles[2] = UINT32_MAX;
        }

        const size_t triCount = navMesh.triangles.size();
        const size_t vertexCount = navMesh.vertices.size();
        if (triCount < 2 || vertexCount < 3)
        {
            return;
        }

        // Spatial vertex welding within the requested squared tolerance using a 3D cell hash
        // so shared edges across unwelded triangle soup resolve in O(V + T log T) instead of O(T^2).
        // Quantize in double and saturate before converting to int32_t. Leave one cell of
        // headroom at either end so the neighbor offsets remain representable (S4-MED-04).
        const double kInvCellSize = 1.0 / cellSize;

        struct CellKey
        {
            int32_t x = 0;
            int32_t y = 0;
            int32_t z = 0;
            uint32_t farX = 0;
            uint32_t farY = 0;
            uint32_t farZ = 0;
            bool operator==(const CellKey&) const = default;
        };
        struct CellHash
        {
            size_t operator()(const CellKey& k) const noexcept
            {
                uint64_t h = static_cast<uint64_t>(k.x) * 73856093ULL;
                h ^= static_cast<uint64_t>(k.y) * 19349663ULL;
                h ^= static_cast<uint64_t>(k.z) * 83492791ULL;
                h ^= static_cast<uint64_t>(k.farX) * 2654435761ULL;
                h ^= static_cast<uint64_t>(k.farY) * 2246822519ULL;
                h ^= static_cast<uint64_t>(k.farZ) * 3266489917ULL;
                return static_cast<size_t>(h);
            }
        };

        std::unordered_map<CellKey, std::vector<uint32_t>, CellHash> cellReps;
        cellReps.reserve(vertexCount);
        std::vector<uint32_t> canonicalVertex(vertexCount, UINT32_MAX);
        std::vector<XMFLOAT3> repPositions;
        repPositions.reserve(vertexCount);

        auto quantizeCell = [kInvCellSize](float coord) noexcept -> int32_t
        {
            const double scaled = std::floor(static_cast<double>(coord) * kInvCellSize);
            if (!std::isfinite(scaled))
            {
                return 0;
            }
            constexpr auto kMinCell = static_cast<double>(std::numeric_limits<int32_t>::min() + 1);
            constexpr auto kMaxCell = static_cast<double>(std::numeric_limits<int32_t>::max() - 1);
            return static_cast<int32_t>(std::clamp(scaled, kMinCell, kMaxCell));
        };

        for (size_t v = 0; v < vertexCount; ++v)
        {
            const XMFLOAT3& pos = navMesh.vertices[v].position;
            // Keep the existing soup coordinate limit. Beyond it the source
            // float spacing is already too coarse to establish reliable portals.
            constexpr float kMaxWeldCoord = 1.0e7f;
            if (!IsFinite(pos) || std::abs(pos.x) > kMaxWeldCoord || std::abs(pos.y) > kMaxWeldCoord ||
                std::abs(pos.z) > kMaxWeldCoord)
            {
                continue;
            }
            const int32_t cx = quantizeCell(pos.x);
            const int32_t cy = quantizeCell(pos.y);
            const int32_t cz = quantizeCell(pos.z);
            // Beyond the clamped range, float spacing already exceeds the weld tolerance.
            // Keep those axis values distinct so distant vertices do not form one quadratic bucket.
            const auto farAxis = [](int32_t cell, float coordinate)
            {
                return cell == std::numeric_limits<int32_t>::min() + 1 ||
                               cell == std::numeric_limits<int32_t>::max() - 1
                           ? std::bit_cast<uint32_t>(coordinate)
                           : 0u;
            };
            const uint32_t farX = farAxis(cx, pos.x);
            const uint32_t farY = farAxis(cy, pos.y);
            const uint32_t farZ = farAxis(cz, pos.z);

            uint32_t matchedRep = UINT32_MAX;
            for (int32_t dx = -1; dx <= 1 && matchedRep == UINT32_MAX; ++dx)
            {
                for (int32_t dy = -1; dy <= 1 && matchedRep == UINT32_MAX; ++dy)
                {
                    for (int32_t dz = -1; dz <= 1 && matchedRep == UINT32_MAX; ++dz)
                    {
                        auto it = cellReps.find(CellKey{cx + dx, cy + dy, cz + dz, farX, farY, farZ});
                        if (it == cellReps.end())
                        {
                            continue;
                        }
                        for (uint32_t repId : it->second)
                        {
                            const XMFLOAT3& rp = repPositions[repId];
                            const double px = static_cast<double>(pos.x) - static_cast<double>(rp.x);
                            const double py = static_cast<double>(pos.y) - static_cast<double>(rp.y);
                            const double pz = static_cast<double>(pos.z) - static_cast<double>(rp.z);
                            if (px * px + py * py + pz * pz < weldDistSq)
                            {
                                matchedRep = repId;
                                break;
                            }
                        }
                    }
                }
            }

            if (matchedRep == UINT32_MAX)
            {
                matchedRep = static_cast<uint32_t>(repPositions.size());
                repPositions.push_back(pos);
                cellReps[CellKey{cx, cy, cz, farX, farY, farZ}].push_back(matchedRep);
            }
            canonicalVertex[v] = matchedRep;
        }

        // Emit undirected canonical edges for every triangle
        struct EdgeRecord
        {
            uint64_t edgeKey = 0;
            uint32_t triIdx = 0;
            uint32_t oppositeVertex = 0;
            bool operator<(const EdgeRecord& o) const noexcept
            {
                return edgeKey != o.edgeKey ? edgeKey < o.edgeKey : triIdx < o.triIdx;
            }
        };
        std::vector<EdgeRecord> edges;
        edges.reserve(triCount * 3);

        for (size_t t = 0; t < triCount; ++t)
        {
            const auto& idx = navMesh.triangles[t].indices;
            if (idx[0] >= vertexCount || idx[1] >= vertexCount || idx[2] >= vertexCount)
            {
                continue;
            }
            const uint32_t c[3] = {canonicalVertex[idx[0]], canonicalVertex[idx[1]], canonicalVertex[idx[2]]};
            if (c[0] == UINT32_MAX || c[1] == UINT32_MAX || c[2] == UINT32_MAX)
            {
                continue;
            }

            for (int e = 0; e < 3; ++e)
            {
                const uint32_t a = c[e];
                const uint32_t b = c[(e + 1) % 3];
                if (a == b)
                {
                    continue;
                }
                const uint32_t lo = (a < b) ? a : b;
                const uint32_t hi = (a < b) ? b : a;
                const uint64_t key = (static_cast<uint64_t>(lo) << 32) | static_cast<uint64_t>(hi);
                edges.push_back({key, static_cast<uint32_t>(t), static_cast<uint32_t>((e + 2) % 3)});
            }
        }

        std::sort(edges.begin(), edges.end());

        // Collect unique adjacent triangle pairs (i < j) in deterministic lexicographical order
        std::vector<std::pair<uint32_t, uint32_t>> adjacentPairs;
        adjacentPairs.reserve(triCount * 2);

        size_t runStart = 0;
        while (runStart < edges.size())
        {
            size_t runEnd = runStart + 1;
            while (runEnd < edges.size() && edges[runEnd].edgeKey == edges[runStart].edgeKey)
            {
                ++runEnd;
            }
            for (size_t a = runStart; a < runEnd; ++a)
            {
                for (size_t b = a + 1; b < runEnd; ++b)
                {
                    if (edges[a].triIdx != edges[b].triIdx)
                    {
                        if (oppositeEdgeSlots)
                        {
                            auto& aLink = navMesh.triangles[edges[a].triIdx].neighborTriangles[edges[a].oppositeVertex];
                            auto& bLink = navMesh.triangles[edges[b].triIdx].neighborTriangles[edges[b].oppositeVertex];
                            if (aLink == UINT32_MAX && bLink == UINT32_MAX)
                            {
                                aLink = edges[b].triIdx;
                                bLink = edges[a].triIdx;
                            }
                        }
                        else
                        {
                            adjacentPairs.emplace_back(edges[a].triIdx, edges[b].triIdx);
                        }
                    }
                }
            }
            runStart = runEnd;
        }

        std::sort(adjacentPairs.begin(), adjacentPairs.end());
        adjacentPairs.erase(std::unique(adjacentPairs.begin(), adjacentPairs.end()), adjacentPairs.end());

        for (const auto& [i, j] : adjacentPairs)
        {
            for (uint32_t& link : navMesh.triangles[i].neighborTriangles)
            {
                if (link == UINT32_MAX)
                {
                    link = j;
                    break;
                }
            }
            for (uint32_t& link : navMesh.triangles[j].neighborTriangles)
            {
                if (link == UINT32_MAX)
                {
                    link = i;
                    break;
                }
            }
        }
    }

    void RebuildTriangleAdjacency(NavMeshData& navMesh)
    {
        RebuildAdjacency(navMesh, 0.001, 0.032);
    }

    // Carved polygon edges can be much closer than the legacy soup weld tolerance.
    // Implementation seam for NavMeshObstacles.cpp, intentionally absent from the public API.
    void RebuildCarvedAdjacency(NavMeshData& navMesh)
    {
        RebuildAdjacency(navMesh, 1.0e-10, 0.000011, true);
    }

} // namespace Spark::AI
