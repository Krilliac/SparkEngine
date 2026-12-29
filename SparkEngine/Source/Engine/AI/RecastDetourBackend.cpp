/**
 * @file RecastDetourBackend.cpp
 * @brief Recast/Detour NavMesh generation implementation
 */

#include "RecastDetourBackend.h"
#include "NavMesh.h"
#include "NavMeshValidation.h"
#include "../../Utils/Validate.h"

#ifdef SPARK_RECAST_AVAILABLE

#include <Recast.h>
#include <DetourNavMesh.h>
#include <DetourNavMeshBuilder.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace Spark::AI
{

    bool IsRecastAvailable()
    {
        return true;
    }

    std::unique_ptr<NavMeshData> BuildNavMeshWithRecast(const std::vector<XMFLOAT3>& vertices,
                                                        const std::vector<uint32_t>& indices,
                                                        const NavMeshBuildSettings& settings)
    {
        SPARK_TRACE_ENTER(Spark::LogCategory::AI);

        if (!NavMeshValidation::AreValidBuildInputs(vertices, indices) ||
            !NavMeshValidation::AreValidBuildSettings(settings))
        {
            SPARK_LOG_WARN(Spark::LogCategory::AI, "BuildNavMeshWithRecast: invalid geometry or build settings");
            return std::make_unique<NavMeshData>();
        }

        // Convert vertices to flat float array (Recast expects float[3] per vertex)
        const int nverts = static_cast<int>(vertices.size());
        std::vector<float> verts(nverts * 3);
        for (int i = 0; i < nverts; ++i)
        {
            verts[i * 3 + 0] = vertices[i].x;
            verts[i * 3 + 1] = vertices[i].y;
            verts[i * 3 + 2] = vertices[i].z;
        }

        // Convert indices to int array
        std::vector<int> tris;
        tris.reserve(indices.size());
        for (size_t i = 0; i < indices.size(); i += 3)
        {
            const double area = NavMeshValidation::TriangleArea(vertices[indices[i]], vertices[indices[i + 1]],
                                                                vertices[indices[i + 2]]);
            if (area <= 1e-10 || area > (std::numeric_limits<float>::max)())
            {
                continue;
            }
            tris.push_back(static_cast<int>(indices[i]));
            tris.push_back(static_cast<int>(indices[i + 1]));
            tris.push_back(static_cast<int>(indices[i + 2]));
        }
        if (tris.empty())
        {
            return std::make_unique<NavMeshData>();
        }
        const int walkableTriangleCount = static_cast<int>(tris.size() / 3);

        // Compute bounds
        float bmin[3] = {verts[0], verts[1], verts[2]};
        float bmax[3] = {verts[0], verts[1], verts[2]};
        for (int i = 1; i < nverts; ++i)
        {
            bmin[0] = (std::min)(bmin[0], verts[i * 3 + 0]);
            bmin[1] = (std::min)(bmin[1], verts[i * 3 + 1]);
            bmin[2] = (std::min)(bmin[2], verts[i * 3 + 2]);
            bmax[0] = (std::max)(bmax[0], verts[i * 3 + 0]);
            bmax[1] = (std::max)(bmax[1], verts[i * 3 + 1]);
            bmax[2] = (std::max)(bmax[2], verts[i * 3 + 2]);
        }

        // Configure Recast
        // Check in double before any signed-int conversion or grid multiplication.
        // Recast's rasterization offsets and allocation sizes use signed int.
        const auto fitsInt = [](double value)
        { return std::isfinite(value) && value >= 0.0 && value <= (std::numeric_limits<int>::max)(); };
        const double walkableHeight = std::ceil(static_cast<double>(settings.agentHeight) / settings.cellHeight);
        const double walkableClimb = std::floor(static_cast<double>(settings.agentMaxClimb) / settings.cellHeight);
        const double walkableRadius = std::ceil(static_cast<double>(settings.agentRadius) / settings.cellSize);
        const double maxEdgeLength = static_cast<double>(settings.edgeMaxLen) / settings.cellSize;
        const double minRegionArea = static_cast<double>(settings.regionMinSize) * settings.regionMinSize;
        const double mergeRegionArea = static_cast<double>(settings.regionMergeSize) * settings.regionMergeSize;
        const double gridWidth = (static_cast<double>(bmax[0]) - bmin[0]) / settings.cellSize + 0.5;
        const double gridHeight = (static_cast<double>(bmax[2]) - bmin[2]) / settings.cellSize + 0.5;
        constexpr double kMaxRasterCells = static_cast<double>((std::numeric_limits<int>::max)());
        if (!fitsInt(walkableHeight) || !fitsInt(walkableClimb) || !fitsInt(walkableRadius) ||
            !fitsInt(maxEdgeLength) || !fitsInt(minRegionArea) || !fitsInt(mergeRegionArea) || !fitsInt(gridWidth) ||
            !fitsInt(gridHeight) || gridWidth * gridHeight > kMaxRasterCells ||
            !std::isfinite(settings.cellSize * settings.detailSampleDist) ||
            !std::isfinite(settings.cellHeight * settings.detailSampleMaxError) || !std::isfinite(bmax[0] - bmin[0]) ||
            !std::isfinite(bmax[1] - bmin[1]) || !std::isfinite(bmax[2] - bmin[2]))
        {
            return nullptr;
        }
        rcConfig cfg{};
        cfg.cs = settings.cellSize;
        cfg.ch = settings.cellHeight;
        cfg.walkableSlopeAngle = settings.agentMaxSlope;
        cfg.walkableHeight = static_cast<int>(walkableHeight);
        cfg.walkableClimb = static_cast<int>(walkableClimb);
        cfg.walkableRadius = static_cast<int>(walkableRadius);
        cfg.maxEdgeLen = static_cast<int>(maxEdgeLength);
        cfg.maxSimplificationError = settings.edgeMaxError;
        cfg.minRegionArea = static_cast<int>(minRegionArea);
        cfg.mergeRegionArea = static_cast<int>(mergeRegionArea);
        cfg.maxVertsPerPoly = settings.vertsPerPoly;
        cfg.detailSampleDist = settings.detailSampleDist < 0.9f ? 0.0f : settings.cellSize * settings.detailSampleDist;
        cfg.detailSampleMaxError = settings.cellHeight * settings.detailSampleMaxError;
        rcVcopy(cfg.bmin, bmin);
        rcVcopy(cfg.bmax, bmax);
        cfg.width = static_cast<int>(gridWidth);
        cfg.height = static_cast<int>(gridHeight);

        SPARK_LOG_INFO(Spark::LogCategory::AI, "Recast build: %d verts, %d tris, grid %dx%d, cs=%.2f, ch=%.2f", nverts,
                       walkableTriangleCount, cfg.width, cfg.height, cfg.cs, cfg.ch);

        // Allocate build context
        rcContext ctx;

        // Step 1: Create heightfield
        rcHeightfield* solid = rcAllocHeightfield();
        if (!solid || !rcCreateHeightfield(&ctx, *solid, cfg.width, cfg.height, cfg.bmin, cfg.bmax, cfg.cs, cfg.ch))
        {
            SPARK_LOG_ERROR(Spark::LogCategory::AI, "Recast: failed to create heightfield");
            rcFreeHeightField(solid);
            return nullptr;
        }

        // Mark walkable triangles
        std::vector<unsigned char> triAreas(walkableTriangleCount, 0);
        rcMarkWalkableTriangles(&ctx, cfg.walkableSlopeAngle, verts.data(), nverts, tris.data(), walkableTriangleCount,
                                triAreas.data());

        // Rasterize triangles into heightfield
        if (!rcRasterizeTriangles(&ctx, verts.data(), nverts, tris.data(), triAreas.data(), walkableTriangleCount,
                                  *solid, cfg.walkableClimb))
        {
            SPARK_LOG_ERROR(Spark::LogCategory::AI, "Recast: rasterization failed");
            rcFreeHeightField(solid);
            return nullptr;
        }

        // Step 2: Filter walkable surfaces
        rcFilterLowHangingWalkableObstacles(&ctx, cfg.walkableClimb, *solid);
        rcFilterLedgeSpans(&ctx, cfg.walkableHeight, cfg.walkableClimb, *solid);
        rcFilterWalkableLowHeightSpans(&ctx, cfg.walkableHeight, *solid);

        // Step 3: Build compact heightfield
        rcCompactHeightfield* chf = rcAllocCompactHeightfield();
        if (!chf || !rcBuildCompactHeightfield(&ctx, cfg.walkableHeight, cfg.walkableClimb, *solid, *chf))
        {
            SPARK_LOG_ERROR(Spark::LogCategory::AI, "Recast: compact heightfield failed");
            rcFreeHeightField(solid);
            rcFreeCompactHeightfield(chf);
            return nullptr;
        }
        rcFreeHeightField(solid);

        // Erode walkable area by agent radius
        if (!rcErodeWalkableArea(&ctx, cfg.walkableRadius, *chf))
        {
            SPARK_LOG_ERROR(Spark::LogCategory::AI, "Recast: erosion failed");
            rcFreeCompactHeightfield(chf);
            return nullptr;
        }

        // Step 4: Build regions (watershed partitioning)
        if (!rcBuildDistanceField(&ctx, *chf))
        {
            SPARK_LOG_ERROR(Spark::LogCategory::AI, "Recast: distance field failed");
            rcFreeCompactHeightfield(chf);
            return nullptr;
        }
        if (!rcBuildRegions(&ctx, *chf, 0, cfg.minRegionArea, cfg.mergeRegionArea))
        {
            SPARK_LOG_ERROR(Spark::LogCategory::AI, "Recast: region building failed");
            rcFreeCompactHeightfield(chf);
            return nullptr;
        }

        // Step 5: Trace and simplify contours
        rcContourSet* cset = rcAllocContourSet();
        if (!cset || !rcBuildContours(&ctx, *chf, cfg.maxSimplificationError, cfg.maxEdgeLen, *cset))
        {
            SPARK_LOG_ERROR(Spark::LogCategory::AI, "Recast: contour building failed");
            rcFreeCompactHeightfield(chf);
            rcFreeContourSet(cset);
            return nullptr;
        }

        // Step 6: Build polygon mesh
        rcPolyMesh* pmesh = rcAllocPolyMesh();
        if (!pmesh || !rcBuildPolyMesh(&ctx, *cset, cfg.maxVertsPerPoly, *pmesh))
        {
            SPARK_LOG_ERROR(Spark::LogCategory::AI, "Recast: poly mesh failed");
            rcFreeCompactHeightfield(chf);
            rcFreeContourSet(cset);
            rcFreePolyMesh(pmesh);
            return nullptr;
        }

        // Step 7: Build detail mesh
        rcPolyMeshDetail* dmesh = rcAllocPolyMeshDetail();
        if (!dmesh ||
            !rcBuildPolyMeshDetail(&ctx, *pmesh, *chf, cfg.detailSampleDist, cfg.detailSampleMaxError, *dmesh))
        {
            SPARK_LOG_ERROR(Spark::LogCategory::AI, "Recast: detail mesh failed");
            rcFreeCompactHeightfield(chf);
            rcFreeContourSet(cset);
            rcFreePolyMesh(pmesh);
            rcFreePolyMeshDetail(dmesh);
            return nullptr;
        }

        rcFreeCompactHeightfield(chf);
        rcFreeContourSet(cset);

        SPARK_LOG_INFO(Spark::LogCategory::AI, "Recast build complete: %d polys, %d verts, %d detail tris",
                       pmesh->npolys, pmesh->nverts, dmesh->ntris);

        // Step 8: Convert Recast poly mesh to SparkEngine NavMeshData
        auto navMesh = std::make_unique<NavMeshData>();
        navMesh->cellSize = settings.cellSize;
        navMesh->cellHeight = settings.cellHeight;
        navMesh->agentHeight = settings.agentHeight;
        navMesh->agentRadius = settings.agentRadius;
        navMesh->agentMaxClimb = settings.agentMaxClimb;
        navMesh->agentMaxSlope = settings.agentMaxSlope;
        navMesh->boundsMin = {bmin[0], bmin[1], bmin[2]};
        navMesh->boundsMax = {bmax[0], bmax[1], bmax[2]};

        // Extract triangles from detail mesh (highest quality)
        // Detail mesh has sub-triangle precision for height accuracy
        for (int i = 0; i < dmesh->nmeshes; ++i)
        {
            const unsigned int* meshDef = &dmesh->meshes[i * 4];
            const unsigned int bverts = meshDef[0];
            const unsigned int btris = meshDef[2];
            const unsigned int ntrisMesh = meshDef[3];

            if (static_cast<uint64_t>(bverts) + meshDef[1] > static_cast<uint64_t>(dmesh->nverts) ||
                static_cast<uint64_t>(btris) + ntrisMesh > static_cast<uint64_t>(dmesh->ntris))
            {
                rcFreePolyMesh(pmesh);
                rcFreePolyMeshDetail(dmesh);
                return nullptr;
            }

            for (unsigned int j = 0; j < ntrisMesh; ++j)
            {
                const unsigned char* t = &dmesh->tris[(static_cast<size_t>(btris) + j) * 4];
                if (t[0] >= meshDef[1] || t[1] >= meshDef[1] || t[2] >= meshDef[1] ||
                    navMesh->vertices.size() > UINT32_MAX - 3)
                {
                    rcFreePolyMesh(pmesh);
                    rcFreePolyMeshDetail(dmesh);
                    return nullptr;
                }

                uint32_t baseIdx = static_cast<uint32_t>(navMesh->vertices.size());

                for (int k = 0; k < 3; ++k)
                {
                    // All detail mesh vertices (both poly-sourced and detail-only)
                    // are stored as floats in dmesh->verts
                    const float* v = &dmesh->verts[(static_cast<size_t>(bverts) + t[k]) * 3];
                    NavVertex nv{};
                    nv.position = {v[0], v[1], v[2]};
                    navMesh->vertices.push_back(nv);
                }

                NavTriangle tri{};
                tri.indices[0] = baseIdx;
                tri.indices[1] = baseIdx + 1;
                tri.indices[2] = baseIdx + 2;
                tri.neighborTriangles[0] = UINT32_MAX;
                tri.neighborTriangles[1] = UINT32_MAX;
                tri.neighborTriangles[2] = UINT32_MAX;

                const auto& v0 = navMesh->vertices[baseIdx].position;
                const auto& v1 = navMesh->vertices[baseIdx + 1].position;
                const auto& v2 = navMesh->vertices[baseIdx + 2].position;

                tri.centroid.x = static_cast<float>((static_cast<double>(v0.x) + v1.x + v2.x) / 3.0);
                tri.centroid.y = static_cast<float>((static_cast<double>(v0.y) + v1.y + v2.y) / 3.0);
                tri.centroid.z = static_cast<float>((static_cast<double>(v0.z) + v1.z + v2.z) / 3.0);

                // Compute normal
                float e1x = v1.x - v0.x, e1y = v1.y - v0.y, e1z = v1.z - v0.z;
                float e2x = v2.x - v0.x, e2y = v2.y - v0.y, e2z = v2.z - v0.z;
                float nx = e1y * e2z - e1z * e2y;
                float ny = e1z * e2x - e1x * e2z;
                float nz = e1x * e2y - e1y * e2x;
                float len = std::sqrt(nx * nx + ny * ny + nz * nz);
                if (len > 0.0001f)
                {
                    tri.normal = {nx / len, ny / len, nz / len};
                }
                else
                {
                    tri.normal = {0.0f, 1.0f, 0.0f};
                }

                // Area from cross product
                tri.area = len * 0.5f;
                tri.flags = 0xFFFF; // All walkable

                if (!NavMeshValidation::IsValidTriangle(*navMesh, tri))
                {
                    navMesh->vertices.resize(baseIdx);
                    continue;
                }

                navMesh->triangles.push_back(tri);
            }
        }

        // Build adjacency via shared O(T log T) spatial edge builder
        RebuildTriangleAdjacency(*navMesh);

        rcFreePolyMesh(pmesh);
        rcFreePolyMeshDetail(dmesh);

        SPARK_LOG_INFO(Spark::LogCategory::AI, "NavMesh conversion: %zu triangles, %zu vertices",
                       navMesh->triangles.size(), navMesh->vertices.size());

        return navMesh;
    }

} // namespace Spark::AI

#else // !SPARK_RECAST_AVAILABLE

namespace Spark::AI
{

    bool IsRecastAvailable()
    {
        return false;
    }

    std::unique_ptr<NavMeshData> BuildNavMeshWithRecast(const std::vector<XMFLOAT3>& /*vertices*/,
                                                        const std::vector<uint32_t>& /*indices*/,
                                                        const NavMeshBuildSettings& /*settings*/)
    {
        return nullptr;
    }

} // namespace Spark::AI

#endif // SPARK_RECAST_AVAILABLE
