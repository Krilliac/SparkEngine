/**
 * @file HLODMesh.h
 * @brief Owned CPU geometry and deterministic grid vertex clustering for HLOD builds.
 * Build-thread only. Meshes own their vectors and use standard noexcept vector moves.
 * Building allocates temporary maps and vectors. Runtime visibility does not use this code.
 */
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <set>
#include <tuple>
#include <vector>

namespace Spark::HLOD
{
    /// @brief Minimal 3D vector used within the HLOD/WorldPartition system
    struct Vec3
    {
        float x = 0.0f;
        float y = 0.0f;
        float z = 0.0f;

        Vec3 operator+(const Vec3& o) const { return {x + o.x, y + o.y, z + o.z}; }
        Vec3 operator-(const Vec3& o) const { return {x - o.x, y - o.y, z - o.z}; }
        Vec3 operator*(float s) const { return {x * s, y * s, z * s}; }
        float LengthSquared() const { return x * x + y * y + z * z; }
        float Length() const { return std::sqrt(LengthSquared()); }
    };


    struct Vec2
    {
        float x = 0.0f;
        float y = 0.0f;
    };

    /// @brief A proxy vertex. Source normals and UVs are retained when vertices merge.
    struct HLODVertex
    {
        Vec3 position;
        Vec3 normal{0.0f, 1.0f, 0.0f};
        Vec2 uv;
    };

    /// @brief Owned world-space geometry. Bounds conservatively enclose all source geometry.
    struct HLODProxyMesh
    {
        std::vector<HLODVertex> vertices;
        std::vector<uint32_t> indices;
        Vec3 boundsMin;
        Vec3 boundsMax;
        Vec3 center;
        float radius = 0.0f;
        uint32_t sourceTriangleCount = 0;
        uint32_t triangleCount = 0;
    };

    namespace Detail
    {
        inline bool IsFinite(const Vec3& p)
        {
            return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z);
        }

        inline bool IsTriangleValid(const Vec3& a, const Vec3& b, const Vec3& c)
        {
            const double ux = static_cast<double>(b.x) - a.x;
            const double uy = static_cast<double>(b.y) - a.y;
            const double uz = static_cast<double>(b.z) - a.z;
            const double vx = static_cast<double>(c.x) - a.x;
            const double vy = static_cast<double>(c.y) - a.y;
            const double vz = static_cast<double>(c.z) - a.z;
            const double nx = uy * vz - uz * vy;
            const double ny = uz * vx - ux * vz;
            const double nz = ux * vy - uy * vx;
            return nx * nx + ny * ny + nz * nz > 1.0e-20;
        }

        inline void SetBounds(HLODProxyMesh& mesh)
        {
            if (mesh.vertices.empty())
            {
                return;
            }
            mesh.boundsMin = mesh.vertices.front().position;
            mesh.boundsMax = mesh.boundsMin;
            for (const auto& v : mesh.vertices)
            {
                mesh.boundsMin.x = std::min(mesh.boundsMin.x, v.position.x);
                mesh.boundsMin.y = std::min(mesh.boundsMin.y, v.position.y);
                mesh.boundsMin.z = std::min(mesh.boundsMin.z, v.position.z);
                mesh.boundsMax.x = std::max(mesh.boundsMax.x, v.position.x);
                mesh.boundsMax.y = std::max(mesh.boundsMax.y, v.position.y);
                mesh.boundsMax.z = std::max(mesh.boundsMax.z, v.position.z);
            }
            mesh.center = mesh.boundsMin * 0.5f + mesh.boundsMax * 0.5f;
            mesh.radius = (mesh.boundsMax * 0.5f - mesh.boundsMin * 0.5f).Length();
        }

        /// @brief Build-only simplification, deterministic for identical ordered input.
        inline HLODProxyMesh ClusterVertices(const HLODProxyMesh& source, uint32_t resolution)
        {
            struct Accumulator
            {
                std::array<double, 8> sum{};
                uint32_t count = 0;
                uint32_t index = 0;
                std::array<bool, 3> atMin{};
                std::array<bool, 3> atMax{};
            };
            std::map<std::tuple<int, int, int>, Accumulator> cells;
            std::vector<std::tuple<int, int, int>> keys;
            keys.reserve(source.vertices.size());
            const auto coordinate = [resolution](float v, float lo, float hi)
            {
                const double extent = static_cast<double>(hi) - lo;
                return extent > 0.0 ? static_cast<int>(std::floor(
                                          std::clamp((static_cast<double>(v) - lo) / extent, 0.0, 1.0) * resolution))
                                    : 0;
            };
            for (const auto& vertex : source.vertices)
            {
                const auto& p = vertex.position;
                auto key = std::make_tuple(coordinate(p.x, source.boundsMin.x, source.boundsMax.x),
                                           coordinate(p.y, source.boundsMin.y, source.boundsMax.y),
                                           coordinate(p.z, source.boundsMin.z, source.boundsMax.z));
                keys.push_back(key);
                auto& cell = cells[key];
                const double values[] = {
                    p.x, p.y, p.z, vertex.normal.x, vertex.normal.y, vertex.normal.z, vertex.uv.x, vertex.uv.y};
                for (size_t i = 0; i < cell.sum.size(); ++i)
                {
                    cell.sum[i] += values[i];
                }
                cell.atMin[0] = cell.atMin[0] || p.x == source.boundsMin.x;
                cell.atMin[1] = cell.atMin[1] || p.y == source.boundsMin.y;
                cell.atMin[2] = cell.atMin[2] || p.z == source.boundsMin.z;
                cell.atMax[0] = cell.atMax[0] || p.x == source.boundsMax.x;
                cell.atMax[1] = cell.atMax[1] || p.y == source.boundsMax.y;
                cell.atMax[2] = cell.atMax[2] || p.z == source.boundsMax.z;
                ++cell.count;
            }
            HLODProxyMesh result;
            for (auto& [key, cell] : cells)
            {
                cell.index = static_cast<uint32_t>(result.vertices.size());
                HLODVertex v;
                const auto value = [&cell](size_t index) { return static_cast<float>(cell.sum[index] / cell.count); };
                v.position = {cell.atMin[0]   ? source.boundsMin.x
                              : cell.atMax[0] ? source.boundsMax.x
                                              : value(0),
                              cell.atMin[1]   ? source.boundsMin.y
                              : cell.atMax[1] ? source.boundsMax.y
                                              : value(1),
                              cell.atMin[2]   ? source.boundsMin.z
                              : cell.atMax[2] ? source.boundsMax.z
                                              : value(2)};
                v.normal = {value(3), value(4), value(5)};
                const float length = v.normal.Length();
                if (length > 1.0e-10f)
                {
                    v.normal = v.normal * (1.0f / length);
                }
                v.uv = {value(6), value(7)};
                result.vertices.push_back(v);
            }
            std::set<std::array<uint32_t, 3>> seen;
            for (size_t i = 0; i + 2 < source.indices.size(); i += 3)
            {
                std::array<uint32_t, 3> face{cells.at(keys[source.indices[i]]).index,
                                             cells.at(keys[source.indices[i + 1]]).index,
                                             cells.at(keys[source.indices[i + 2]]).index};
                if (face[0] == face[1] || face[1] == face[2] || face[0] == face[2] ||
                    !IsTriangleValid(result.vertices[face[0]].position, result.vertices[face[1]].position,
                                     result.vertices[face[2]].position))
                {
                    continue;
                }
                auto canonical = face;
                std::sort(canonical.begin(), canonical.end());
                if (seen.insert(canonical).second)
                {
                    result.indices.insert(result.indices.end(), face.begin(), face.end());
                }
            }
            result.boundsMin = source.boundsMin;
            result.boundsMax = source.boundsMax;
            result.center = source.center;
            result.radius = source.radius;
            result.sourceTriangleCount = source.sourceTriangleCount;
            result.triangleCount = static_cast<uint32_t>(result.indices.size() / 3);
            return result;
        }

        inline HLODProxyMesh Simplify(const HLODProxyMesh& source, uint32_t target)
        {
            if (target == 0)
                return {};
            if (source.triangleCount <= target)
                return source;

            // Seek the most detailed nonempty grid under budget. If even the
            // coarsest grid exceeds it, retain the smallest surviving surface.
            HLODProxyMesh best;
            uint32_t low = 1;
            const auto axisBudget = std::sqrt(static_cast<double>(source.vertices.size())) * 2.0;
            uint32_t high = static_cast<uint32_t>(std::clamp(axisBudget, 128.0, 65536.0));
            while (low <= high)
            {
                const uint32_t resolution = low + (high - low) / 2;
                auto candidate = ClusterVertices(source, resolution);
                const auto count = candidate.triangleCount;
                if (count <= target)
                    low = resolution + 1;
                else
                    high = resolution - 1;

                if (count != 0 &&
                    (best.triangleCount == 0 || (best.triangleCount > target && count < best.triangleCount) ||
                     (count <= target && count > best.triangleCount)))
                    best = std::move(candidate);
                if (count == target)
                    break;
            }
            if (best.indices.empty())
                return source;
            return best;
        }

        inline int32_t CellCoordinate(double coordinate, double cellSize)
        {
            if (!std::isfinite(coordinate) || !std::isfinite(cellSize) || cellSize <= 0.0)
            {
                return 0;
            }
            return static_cast<int32_t>(std::clamp(std::floor(coordinate / cellSize),
                                                   static_cast<double>(std::numeric_limits<int32_t>::min()) + 1.0,
                                                   static_cast<double>(std::numeric_limits<int32_t>::max()) - 1.0));
        }
    } // namespace Detail
} // namespace Spark::HLOD
