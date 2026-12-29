/**
 * @file NavMeshValidation.h
 * @brief Shared, allocation-free validation for navigation geometry and build settings.
 * @threadsafety Pure checks, safe on any thread while the input mesh is immutable.
 */
#pragma once

#include "NavMeshTypes.h"
#include <cmath>
#include <limits>

namespace Spark::AI::NavMeshValidation
{
    inline bool IsFinite(const XMFLOAT3& value)
    {
        return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
    }

    // Double intermediates avoid overflow when finite float coordinates are far apart.
    inline double TriangleArea(const XMFLOAT3& a, const XMFLOAT3& b, const XMFLOAT3& c)
    {
        const double abX = static_cast<double>(b.x) - a.x;
        const double abY = static_cast<double>(b.y) - a.y;
        const double abZ = static_cast<double>(b.z) - a.z;
        const double acX = static_cast<double>(c.x) - a.x;
        const double acY = static_cast<double>(c.y) - a.y;
        const double acZ = static_cast<double>(c.z) - a.z;
        const double x = abY * acZ - abZ * acY;
        const double y = abZ * acX - abX * acZ;
        const double z = abX * acY - abY * acX;
        return 0.5 * std::sqrt(x * x + y * y + z * z);
    }

    inline bool IsValidTriangle(const NavMeshData& mesh, const NavTriangle& triangle)
    {
        if (!IsFinite(triangle.centroid) || !IsFinite(triangle.normal) || !std::isfinite(triangle.area))
        {
            return false;
        }
        for (uint32_t index : triangle.indices)
        {
            if (index >= mesh.vertices.size() || !IsFinite(mesh.vertices[index].position))
            {
                return false;
            }
        }
        const double area =
            TriangleArea(mesh.vertices[triangle.indices[0]].position, mesh.vertices[triangle.indices[1]].position,
                         mesh.vertices[triangle.indices[2]].position);
        return area > 1e-10 && area <= (std::numeric_limits<float>::max)();
    }

    inline bool AreValidBuildSettings(const NavMeshBuildSettings& settings)
    {
        const auto nonnegative = [](float value) { return std::isfinite(value) && value >= 0.0f; };
        return std::isfinite(settings.cellSize) && settings.cellSize > 0.0f && std::isfinite(settings.cellHeight) &&
               settings.cellHeight > 0.0f && std::isfinite(settings.agentHeight) && settings.agentHeight > 0.0f &&
               nonnegative(settings.agentRadius) && nonnegative(settings.agentMaxClimb) &&
               nonnegative(settings.agentMaxSlope) && settings.agentMaxSlope <= 90.0f &&
               nonnegative(settings.regionMinSize) && nonnegative(settings.regionMergeSize) &&
               nonnegative(settings.edgeMaxLen) && nonnegative(settings.edgeMaxError) && settings.vertsPerPoly >= 3 &&
               settings.vertsPerPoly <= 6 && nonnegative(settings.detailSampleDist) &&
               nonnegative(settings.detailSampleMaxError);
    }

    inline bool AreValidBuildInputs(const std::vector<XMFLOAT3>& vertices, const std::vector<uint32_t>& indices)
    {
        // Recast uses signed int offsets including vertexIndex * 3.
        if (vertices.empty() || indices.size() < 3 || indices.size() % 3 != 0 ||
            vertices.size() > static_cast<size_t>((std::numeric_limits<int>::max)()) / 3 ||
            indices.size() > static_cast<size_t>((std::numeric_limits<int>::max)()))
        {
            return false;
        }
        for (const auto& position : vertices)
        {
            if (!IsFinite(position))
            {
                return false;
            }
        }
        for (uint32_t index : indices)
        {
            if (index >= vertices.size())
            {
                return false;
            }
        }
        return true;
    }
} // namespace Spark::AI::NavMeshValidation
