/**
 * @file MeshTypes.h
 * @brief Native mesh value types and engine-side geometry construction data.
 */

#pragma once

#include "../Core/Platform.h"
#include <Spark/MeshTypes.h>
#include "Utils/Assert.h"

#include <vector>

/**
 * @brief Container for mesh vertex and index data
 * 
 * Simple data structure that holds the raw vertex and index arrays
 * for mesh construction and manipulation.
 */
struct MeshData
{
    std::vector<Vertex> vertices;      ///< Array of mesh vertices
    std::vector<unsigned int> indices; ///< Array of vertex indices for triangles
};

namespace Spark::Graphics
{
    /**
     * @brief Build a smooth analytical UV sphere with pole-cap triangle fans.
     *
     * Unlike Mesh::CreateSphere (whose output is locked to the RHI-210
     * World_OpaqueAndSprites golden digest and runs flat per-face
     * CalculateNormals over degenerate pole quads), this generator emits
     * dedicated north/south pole fan triangles (zero degenerate zero-area
     * triangles), outward clockwise D3D11 winding, and exact analytical unit
     * normals ({0, +1, 0} at the north pole, {0, -1, 0} at the south pole).
     *
     * @param radius Sphere radius in local units (must be finite and > 0).
     * @param slices Longitude subdivisions (clamped to >= 3).
     * @param stacks Latitude subdivisions (clamped to >= 2).
     * @return Populated MeshData, or empty MeshData if radius is invalid.
     */
    MeshData BuildSmoothSphereMeshData(float radius = 0.5f, int slices = 48, int stacks = 32);
} // namespace Spark::Graphics
