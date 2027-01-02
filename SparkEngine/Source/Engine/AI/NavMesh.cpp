/**
 * @file NavMesh.cpp
 * @brief NavMesh implementation — query, builder, and manager
 */

#include "NavMesh.h"
#include "NavMeshLink.h"
#include "NavMeshValidation.h"
#include "RecastDetourBackend.h"
#include "../../Utils/MathUtils.h"
#include "../../Utils/Validate.h"
#include <sstream>
#include <fstream>
#include <cmath>
#include <algorithm>
#include <random>

using namespace DirectX;
namespace Spark::AI
{

    // ============================================================================
    // NavMeshQuery
    // ============================================================================

    NavMeshQuery::NavMeshQuery(const NavMeshData* navMesh) : m_navMesh(std::shared_ptr<const NavMeshData>{}, navMesh)
    {
        SPARK_WARN_IF_NULL(Spark::LogCategory::AI, navMesh);
        // CreateQuery passes the registered raw pointer. Pin its owner when present,
        // leaving external (including stack) meshes as non-owning aliases.
        for (const auto& [name, mesh] : NavMeshManager::GetInstance().m_navMeshes)
        {
            if (mesh.get() == navMesh)
            {
                m_navMesh = mesh;
                break;
            }
        }
    }

    NavMeshHit NavMeshQuery::FindNearestPoint(const XMFLOAT3& position, float searchRadius) const
    {
        NavMeshHit hit{};
        if (!m_navMesh || m_navMesh->triangles.empty() || !NavMeshValidation::IsFinite(position) ||
            !std::isfinite(searchRadius) || searchRadius < 0.0f)
        {
            return hit;
        }

        double bestDistSq = static_cast<double>(searchRadius) * searchRadius;

        for (uint32_t i = 0; i < static_cast<uint32_t>(m_navMesh->triangles.size()); ++i)
        {
            const auto& tri = m_navMesh->triangles[i];
            if (!NavMeshValidation::IsValidTriangle(*m_navMesh, tri))
            {
                continue;
            }
            XMFLOAT3 projected = ProjectPointToTriangle(position, i);

            const double dx = static_cast<double>(projected.x) - position.x;
            const double dy = static_cast<double>(projected.y) - position.y;
            const double dz = static_cast<double>(projected.z) - position.z;
            const double distSq = dx * dx + dy * dy + dz * dz;

            if (distSq <= bestDistSq && NavMeshValidation::IsFinite(projected))
            {
                bestDistSq = distSq;
                hit.position = projected;
                hit.triangleIndex = i;
                hit.distance = static_cast<float>(std::sqrt(distSq));
                hit.normal = tri.normal;
                hit.hit = true;
            }
        }

        return hit;
    }

    PathResult NavMeshQuery::FindPath(const PathRequest& request) const
    {
        PathResult result{};
        if (!m_navMesh || m_navMesh->triangles.empty() || !NavMeshValidation::IsFinite(request.start) ||
            !NavMeshValidation::IsFinite(request.end) || !std::isfinite(request.agentRadius) ||
            request.agentRadius < 0.0f)
        {
            return result;
        }

        uint32_t startTri = FindContainingTriangle(request.start);
        uint32_t endTri = FindContainingTriangle(request.end);

        if (startTri == UINT32_MAX || endTri == UINT32_MAX)
        {
            return result;
        }
        const auto allowed = [&](uint32_t index)
        {
            const auto& triangle = m_navMesh->triangles[index];
            return NavMeshValidation::IsValidTriangle(*m_navMesh, triangle) &&
                   (triangle.flags & request.includeFlags) != 0 && (triangle.flags & request.excludeFlags) == 0;
        };
        if (!allowed(startTri) || !allowed(endTri))
        {
            return result;
        }
        if (startTri == endTri)
        {
            result.found = true;
            result.path.push_back({request.start, startTri});
            if (request.start.x != request.end.x || request.start.y != request.end.y ||
                request.start.z != request.end.z)
            {
                result.path.push_back({request.end, endTri});
            }
            return result;
        }

        // A* pathfinding on triangle graph
        struct AStarNode
        {
            uint32_t triIndex;
            float gCost;
            float fCost;
            uint32_t parent;
            bool operator>(const AStarNode& other) const { return fCost > other.fCost; }
        };

        const size_t triCount = m_navMesh->triangles.size();
        std::vector<float> gCosts(triCount, (std::numeric_limits<float>::infinity)());
        std::vector<uint32_t> parents(triCount, UINT32_MAX);
        std::vector<bool> closed(triCount, false);

        // Index enabled off-mesh links from NavMeshLinkSystem so A* can bridge
        // disconnected NavMesh islands (jumps, ladders, drops, teleporters).
        struct OffMeshEdge
        {
            uint32_t toTri = UINT32_MAX;
            XMFLOAT3 entryPos{};
            XMFLOAT3 exitPos{};
            float cost = 0.0f;
            bool valid = false;
        };
        std::unordered_map<uint32_t, std::vector<OffMeshEdge>> offMeshByTri;
        const auto& linkSystem = NavMeshLinkSystem::GetInstance();
        if (linkSystem.GetLinkCount() > 0)
        {
            for (const auto& [linkId, link] : linkSystem.GetLinks())
            {
                (void)linkId;
                if (!link.enabled || !NavMeshValidation::IsFinite(link.startPos) ||
                    !NavMeshValidation::IsFinite(link.endPos) || !std::isfinite(link.traversalCost) ||
                    link.traversalCost < 0.0f)
                {
                    continue;
                }
                const uint32_t triA = FindContainingTriangle(link.startPos);
                const uint32_t triB = FindContainingTriangle(link.endPos);
                if (triA == UINT32_MAX || triB == UINT32_MAX || triA == triB)
                {
                    continue;
                }
                const float linkCost = HeuristicCost(link.startPos, link.endPos) * std::max(0.01f, link.traversalCost);
                if (!std::isfinite(linkCost))
                {
                    continue;
                }
                offMeshByTri[triA].push_back({triB, link.startPos, link.endPos, linkCost, true});
                if (link.bidirectional)
                {
                    offMeshByTri[triB].push_back({triA, link.endPos, link.startPos, linkCost, true});
                }
            }
        }
        std::vector<OffMeshEdge> chosenOffMesh(triCount);

        std::priority_queue<AStarNode, std::vector<AStarNode>, std::greater<AStarNode>> openSet;

        gCosts[startTri] = 0.0f;
        float h = HeuristicCost(m_navMesh->triangles[startTri].centroid, m_navMesh->triangles[endTri].centroid);
        if (!std::isfinite(h))
        {
            return result;
        }
        openSet.push({startTri, 0.0f, h, UINT32_MAX});

        // Query-local scratch keeps concurrent const calls independent. Bound both
        // queue removals (including duplicates) and insertions for adversarial graphs.
        constexpr size_t kMaxSearchIterations = 65'536;
        constexpr size_t kMaxQueuedNodes = 262'144;
        size_t iterations = 0;
        size_t queuedNodes = 1;
        bool exhausted = false;
        while (!openSet.empty() && iterations++ < kMaxSearchIterations && !exhausted)
        {
            AStarNode current = openSet.top();
            openSet.pop();

            if (current.triIndex == endTri)
            {
                // Reconstruct path
                result.found = true;
                result.totalCost = gCosts[endTri];

                std::vector<uint32_t> triPath;
                uint32_t tri = endTri;
                while (tri != UINT32_MAX && triPath.size() < triCount)
                {
                    if (tri >= triCount)
                    {
                        return {};
                    }
                    triPath.push_back(tri);
                    tri = parents[tri];
                }
                if (tri != UINT32_MAX)
                {
                    return {};
                }
                std::reverse(triPath.begin(), triPath.end());

                result.path.push_back({request.start, startTri});
                for (size_t i = 1; i < triPath.size(); ++i)
                {
                    const uint32_t currTri = triPath[i];
                    const uint32_t prevTri = triPath[i - 1];
                    if (currTri >= m_navMesh->triangles.size())
                    {
                        return {};
                    }
                    if (chosenOffMesh[currTri].valid)
                    {
                        result.path.push_back({chosenOffMesh[currTri].entryPos, prevTri});
                        result.path.push_back({chosenOffMesh[currTri].exitPos, currTri});
                    }
                    else if (i + 1 < triPath.size())
                    {
                        result.path.push_back({m_navMesh->triangles[currTri].centroid, currTri});
                    }
                }
                result.path.push_back({request.end, endTri});
                // Keep off-mesh transitions (different triangle IDs) while removing zero-length steps.
                const auto duplicates = [](const PathPoint& a, const PathPoint& b)
                {
                    return a.triangleIndex == b.triangleIndex && a.position.x == b.position.x &&
                           a.position.y == b.position.y && a.position.z == b.position.z;
                };
                result.path.erase(std::unique(result.path.begin(), result.path.end(), duplicates), result.path.end());
                return result;
            }

            if (closed[current.triIndex])
            {
                continue;
            }
            closed[current.triIndex] = true;

            const auto& tri = m_navMesh->triangles[current.triIndex];

            // Helper lambda to process a neighbor triangle
            auto processNeighbor = [&](uint32_t neighbor, float customEdgeCost, const OffMeshEdge* viaLink)
            {
                if (neighbor == UINT32_MAX || neighbor >= triCount || closed[neighbor])
                {
                    return;
                }

                if (!allowed(neighbor))
                {
                    return;
                }

                float edgeCost = (viaLink != nullptr)
                                     ? customEdgeCost
                                     : HeuristicCost(tri.centroid, m_navMesh->triangles[neighbor].centroid);
                float newG = gCosts[current.triIndex] + edgeCost;
                if (!std::isfinite(edgeCost) || edgeCost < 0.0f || !std::isfinite(newG))
                {
                    return;
                }

                if (newG < gCosts[neighbor])
                {
                    gCosts[neighbor] = newG;
                    parents[neighbor] = current.triIndex;
                    chosenOffMesh[neighbor] = (viaLink != nullptr) ? *viaLink : OffMeshEdge{};
                    float newH =
                        HeuristicCost(m_navMesh->triangles[neighbor].centroid, m_navMesh->triangles[endTri].centroid);
                    if (!std::isfinite(newH) || !std::isfinite(newG + newH))
                    {
                        return;
                    }
                    if (queuedNodes >= kMaxQueuedNodes)
                    {
                        exhausted = true;
                        return;
                    }
                    openSet.push({neighbor, newG, newG + newH, current.triIndex});
                    ++queuedNodes;
                }
            };

            // Traverse fixed adjacency (shared edges)
            for (int e = 0; e < 3; ++e)
            {
                processNeighbor(tri.neighborTriangles[e], 0.0f, nullptr);
            }

            // Traverse dynamic adjacency (off-mesh connections, jump links)
            for (uint32_t dynNeighbor : tri.adjacency)
            {
                processNeighbor(dynNeighbor, 0.0f, nullptr);
            }

            // Traverse registered NavMeshLinkSystem off-mesh links
            if (!offMeshByTri.empty())
            {
                if (auto linkIt = offMeshByTri.find(current.triIndex); linkIt != offMeshByTri.end())
                {
                    for (const auto& linkEdge : linkIt->second)
                    {
                        processNeighbor(linkEdge.toTri, linkEdge.cost, &linkEdge);
                    }
                }
            }
        }

        return result;
    }

    NavMeshHit NavMeshQuery::Raycast(const XMFLOAT3& start, const XMFLOAT3& end) const
    {
        NavMeshHit hit{};
        if (!m_navMesh || m_navMesh->triangles.empty() || !NavMeshValidation::IsFinite(start) ||
            !NavMeshValidation::IsFinite(end))
        {
            return hit;
        }

        uint32_t currentTri = FindContainingTriangle(start);
        if (currentTri == UINT32_MAX)
        {
            return hit;
        }

        // Ray direction on XZ plane
        float rayDirX = end.x - start.x;
        float rayDirZ = end.z - start.z;
        float rayLength = std::sqrt(rayDirX * rayDirX + rayDirZ * rayDirZ);
        if (!std::isfinite(rayLength))
        {
            return hit;
        }

        if (rayLength < 1e-6f)
        {
            // Start and end are the same point; trivially on the navmesh
            hit.position = start;
            hit.normal = m_navMesh->triangles[currentTri].normal;
            hit.triangleIndex = currentTri;
            hit.distance = 0.0f;
            hit.hit = false; // No obstacle hit; entire segment is on navmesh
            return hit;
        }

        // Walk through triangles along the ray using edge crossing detection.
        // We parametrize the ray as P(t) = start + t * (end - start), t in [0, 1].
        // At each triangle, find which edge the ray exits through and step to the neighbor.
        constexpr int kMaxIterations = 512;
        std::vector<bool> visited(m_navMesh->triangles.size(), false);

        const auto findNeighborSharingEdge = [this](const NavTriangle& tri, const XMFLOAT3& ea,
                                                    const XMFLOAT3& eb) -> uint32_t
        {
            const auto matchesVertex = [this](const NavTriangle& other, const XMFLOAT3& target) -> bool
            {
                for (uint32_t vIdx : other.indices)
                {
                    if (vIdx >= m_navMesh->vertices.size())
                    {
                        continue;
                    }
                    const auto& p = m_navMesh->vertices[vIdx].position;
                    const float dx = p.x - target.x;
                    const float dy = p.y - target.y;
                    const float dz = p.z - target.z;
                    if (dx * dx + dy * dy + dz * dz < 0.001f)
                    {
                        return true;
                    }
                }
                return false;
            };

            for (uint32_t candidate : tri.neighborTriangles)
            {
                if (candidate == UINT32_MAX || candidate >= m_navMesh->triangles.size())
                {
                    continue;
                }
                const auto& other = m_navMesh->triangles[candidate];
                if (matchesVertex(other, ea) && matchesVertex(other, eb))
                {
                    return candidate;
                }
            }
            return UINT32_MAX;
        };

        float tProgress = 0.0f;
        uint32_t prevTri = UINT32_MAX;

        for (int iter = 0; iter < kMaxIterations; ++iter)
        {
            if (currentTri == UINT32_MAX || currentTri >= m_navMesh->triangles.size())
            {
                break;
            }

            if (visited[currentTri])
            {
                break;
            }
            visited[currentTri] = true;

            const auto& tri = m_navMesh->triangles[currentTri];

            if (!NavMeshValidation::IsValidTriangle(*m_navMesh, tri))
            {
                return {};
            }

            // Check if end point is within this triangle
            const auto& v0 = m_navMesh->vertices[tri.indices[0]].position;
            const auto& v1 = m_navMesh->vertices[tri.indices[1]].position;
            const auto& v2 = m_navMesh->vertices[tri.indices[2]].position;

            // Test if end point is inside this triangle (XZ plane)
            {
                float dx0 = v1.x - v0.x, dz0 = v1.z - v0.z;
                float dx1 = v2.x - v0.x, dz1 = v2.z - v0.z;
                float dxP = end.x - v0.x, dzP = end.z - v0.z;
                float denom = dx0 * dz1 - dx1 * dz0;
                if (std::abs(denom) > 1e-6f)
                {
                    float invD = 1.0f / denom;
                    float u = (dxP * dz1 - dx1 * dzP) * invD;
                    float v = (dx0 * dzP - dxP * dz0) * invD;
                    constexpr float kEps = -0.01f;
                    if (u >= kEps && v >= kEps && (u + v) <= (1.0f - kEps))
                    {
                        // End point is in this triangle; entire segment is on navmesh
                        hit.position = end;
                        hit.normal = tri.normal;
                        hit.triangleIndex = currentTri;
                        hit.distance = rayLength;
                        hit.hit = false; // No obstacle; ray stays on navmesh
                        return hit;
                    }
                }
            }

            // Find which edge the ray exits through.
            // Edges: (v0,v1), (v1,v2), (v2,v0)
            const XMFLOAT3* edgeVerts[3][2] = {{&v0, &v1}, {&v1, &v2}, {&v2, &v0}};
            float bestT = 2.0f; // parameter along the ray, looking for smallest t >= tProgress
            int bestEdge = -1;
            uint32_t bestNeighbor = UINT32_MAX;

            for (int e = 0; e < 3; ++e)
            {
                const XMFLOAT3& ea = *edgeVerts[e][0];
                const XMFLOAT3& eb = *edgeVerts[e][1];

                // Resolve the true neighbor sharing geometric edge (ea, eb); neighborTriangles
                // is packed rather than edge-slot-indexed. Never re-cross the entry edge from prevTri.
                const uint32_t edgeNeighbor = findNeighborSharingEdge(tri, ea, eb);
                if (prevTri != UINT32_MAX && edgeNeighbor == prevTri)
                {
                    continue;
                }

                // Intersect ray (start -> end) with edge (ea -> eb) in 2D (XZ plane)
                float edgeDirX = eb.x - ea.x;
                float edgeDirZ = eb.z - ea.z;

                float det = rayDirX * edgeDirZ - rayDirZ * edgeDirX;
                if (std::abs(det) < 1e-10f)
                {
                    continue; // Parallel
                }

                float invDet = 1.0f / det;
                float diffX = ea.x - start.x;
                float diffZ = ea.z - start.z;

                float tRay = (diffX * edgeDirZ - diffZ * edgeDirX) * invDet;
                float tEdge = (diffX * rayDirZ - diffZ * rayDirX) * invDet;

                // tRay must be ahead of current progress, tEdge must be within [0,1]
                constexpr float kEdgeEps = -1e-4f;
                if (tRay > (tProgress - 1e-4f) && tEdge >= kEdgeEps && tEdge <= (1.0f - kEdgeEps))
                {
                    if (tRay < bestT)
                    {
                        bestT = tRay;
                        bestEdge = e;
                        bestNeighbor = edgeNeighbor;
                    }
                }
            }

            if (bestEdge < 0)
            {
                break; // Could not find exit edge
            }

            // Check if the ray exits the navmesh at this edge (no neighbor sharing bestEdge)
            uint32_t neighborTri = bestNeighbor;
            if (neighborTri == UINT32_MAX)
            {
                // Ray hit the navmesh boundary
                float hitX = start.x + bestT * rayDirX;
                float hitZ = start.z + bestT * rayDirZ;
                // Interpolate Y from the edge vertices
                const XMFLOAT3& ea = *edgeVerts[bestEdge][0];
                const XMFLOAT3& eb = *edgeVerts[bestEdge][1];
                float edgeDirX = eb.x - ea.x;
                float edgeDirZ = eb.z - ea.z;
                float edgeLen = std::sqrt(edgeDirX * edgeDirX + edgeDirZ * edgeDirZ);
                float projDist = 0.0f;
                if (edgeLen > 1e-6f)
                {
                    projDist = ((hitX - ea.x) * edgeDirX + (hitZ - ea.z) * edgeDirZ) / (edgeLen * edgeLen);
                    projDist = (std::max)(0.0f, (std::min)(1.0f, projDist));
                }
                float hitY = ea.y + projDist * (eb.y - ea.y);

                hit.position = {hitX, hitY, hitZ};
                hit.normal = tri.normal;
                hit.triangleIndex = currentTri;
                float dx = hitX - start.x;
                float dz = hitZ - start.z;
                hit.distance = std::sqrt(dx * dx + dz * dz);
                hit.hit = true; // Ray left the navmesh
                return hit;
            }

            // Move to the neighbor triangle
            tProgress = bestT;
            prevTri = currentTri;
            currentTri = neighborTri;
        }

        // Fallback: could not resolve ray traversal within iteration limit
        // Report the boundary of the last known triangle
        if (currentTri >= m_navMesh->triangles.size())
        {
            return hit;
        }
        hit.position = m_navMesh->triangles[currentTri].centroid;
        hit.normal = m_navMesh->triangles[currentTri].normal;
        hit.triangleIndex = currentTri;
        float dx = hit.position.x - start.x;
        float dz = hit.position.z - start.z;
        hit.distance = std::sqrt(dx * dx + dz * dz);
        hit.hit = true;
        return hit;
    }

    bool NavMeshQuery::IsPointOnNavMesh(const XMFLOAT3& point, float tolerance) const
    {
        if (!NavMeshValidation::IsFinite(point) || !std::isfinite(tolerance) || tolerance < 0.0f)
        {
            return false;
        }
        uint32_t triIndex = FindContainingTriangle(point);
        if (triIndex == UINT32_MAX)
        {
            return false;
        }

        // FindContainingTriangle matches within a fixed 2 m vertical band; honor the
        // caller's (typically tighter) tolerance by re-checking the vertical distance to
        // the containing triangle's surface.
        XMFLOAT3 projected = ProjectPointToTriangle(point, triIndex);
        return std::abs(point.y - projected.y) <= tolerance;
    }

    XMFLOAT3 NavMeshQuery::GetRandomPoint() const
    {
        if (!m_navMesh || m_navMesh->triangles.empty())
        {
            return {0, 0, 0};
        }

        // Build a cumulative area distribution for weighted triangle selection
        const auto& triangles = m_navMesh->triangles;
        double totalArea = 0.0;
        for (const auto& tri : triangles)
        {
            if (NavMeshValidation::IsValidTriangle(*m_navMesh, tri) && tri.area > 0.0f)
            {
                totalArea += tri.area;
            }
        }

        if (totalArea < 1e-10f)
        {
            return {0, 0, 0};
        }

        // Select a triangle weighted by area
        static thread_local std::mt19937 rng{std::random_device{}()};
        std::uniform_real_distribution<double> areaDist(0.0, totalArea);
        const double sample = areaDist(rng);

        uint32_t selectedTri = UINT32_MAX;
        double cumulative = 0.0;
        for (uint32_t i = 0; i < static_cast<uint32_t>(triangles.size()); ++i)
        {
            if (!NavMeshValidation::IsValidTriangle(*m_navMesh, triangles[i]) || triangles[i].area <= 0.0f)
            {
                continue;
            }
            cumulative += triangles[i].area;
            if (sample <= cumulative)
            {
                selectedTri = i;
                break;
            }
        }
        if (selectedTri == UINT32_MAX)
        {
            return {0, 0, 0};
        }

        // Generate a uniformly random point within the selected triangle
        // using the square-root parameterization: P = (1-sqrt(r1))*A + sqrt(r1)*(1-r2)*B + sqrt(r1)*r2*C
        const auto& tri = triangles[selectedTri];
        const auto& a = m_navMesh->vertices[tri.indices[0]].position;
        const auto& b = m_navMesh->vertices[tri.indices[1]].position;
        const auto& c = m_navMesh->vertices[tri.indices[2]].position;

        std::uniform_real_distribution<float> unitDist(0.0f, 1.0f);
        float r1 = unitDist(rng);
        float r2 = unitDist(rng);
        float sqrtR1 = std::sqrt(r1);

        float u = 1.0f - sqrtR1;
        float v = sqrtR1 * (1.0f - r2);
        float w = sqrtR1 * r2;

        const double sum = static_cast<double>(u) + v + w;
        XMFLOAT3 result{};
        result.x = static_cast<float>(
            (static_cast<double>(u) * a.x + static_cast<double>(v) * b.x + static_cast<double>(w) * c.x) / sum);
        result.y = static_cast<float>(
            (static_cast<double>(u) * a.y + static_cast<double>(v) * b.y + static_cast<double>(w) * c.y) / sum);
        result.z = static_cast<float>(
            (static_cast<double>(u) * a.z + static_cast<double>(v) * b.z + static_cast<double>(w) * c.z) / sum);
        return NavMeshValidation::IsFinite(result) ? result : XMFLOAT3{};
    }

    XMFLOAT3 NavMeshQuery::GetRandomPointInCircle(const XMFLOAT3& center, float radius) const
    {
        if (!NavMeshValidation::IsFinite(center) || !std::isfinite(radius) || radius < 0.0f)
        {
            return {0, 0, 0};
        }
        if (!m_navMesh || m_navMesh->triangles.empty())
        {
            return center;
        }

        const double radiusSq = static_cast<double>(radius) * radius;
        // Try random triangles until we find one within radius
        for (int attempt = 0; attempt < 100; ++attempt)
        {
            XMFLOAT3 point = GetRandomPoint();
            const double dx = static_cast<double>(point.x) - center.x;
            const double dz = static_cast<double>(point.z) - center.z;
            if (dx * dx + dz * dz <= radiusSq)
            {
                return point;
            }
        }
        return center;
    }

    uint32_t NavMeshQuery::FindContainingTriangle(const XMFLOAT3& point) const
    {
        if (!m_navMesh || m_navMesh->triangles.empty() || !NavMeshValidation::IsFinite(point))
        {
            return UINT32_MAX;
        }

        // First pass: exact point-in-triangle test using barycentric coordinates
        // projected onto the XZ plane, with a vertical tolerance check.
        constexpr float kVerticalTolerance = 2.0f; // metres
        uint32_t bestTri = UINT32_MAX;
        float bestVerticalDist = kVerticalTolerance;

        for (uint32_t i = 0; i < static_cast<uint32_t>(m_navMesh->triangles.size()); ++i)
        {
            const auto& tri = m_navMesh->triangles[i];
            if (!NavMeshValidation::IsValidTriangle(*m_navMesh, tri))
            {
                continue;
            }

            const auto& v0 = m_navMesh->vertices[tri.indices[0]].position;
            const auto& v1 = m_navMesh->vertices[tri.indices[1]].position;
            const auto& v2 = m_navMesh->vertices[tri.indices[2]].position;

            // 2D barycentric test on XZ plane
            const double dx0 = static_cast<double>(v1.x) - v0.x;
            const double dz0 = static_cast<double>(v1.z) - v0.z;
            const double dx1 = static_cast<double>(v2.x) - v0.x;
            const double dz1 = static_cast<double>(v2.z) - v0.z;
            const double dxP = static_cast<double>(point.x) - v0.x;
            const double dzP = static_cast<double>(point.z) - v0.z;

            const double denom = dx0 * dz1 - dx1 * dz0;
            if (std::abs(denom) < 1e-10f)
            {
                continue;
            }

            const double invDenom = 1.0 / denom;
            const double u = (dxP * dz1 - dx1 * dzP) * invDenom;
            const double v = (dx0 * dzP - dxP * dz0) * invDenom;

            // Point is inside the triangle if u >= 0, v >= 0, u + v <= 1
            constexpr float kEpsilon = -0.01f; // small tolerance for edge cases
            if (u >= kEpsilon && v >= kEpsilon && (u + v) <= (1.0f - kEpsilon))
            {
                // Compute the Y coordinate on the triangle surface at this XZ position
                const double surfaceY =
                    v0.y + u * (static_cast<double>(v1.y) - v0.y) + v * (static_cast<double>(v2.y) - v0.y);
                const double vertDist = std::abs(point.y - surfaceY);

                if (vertDist < bestVerticalDist)
                {
                    bestVerticalDist = static_cast<float>(vertDist);
                    bestTri = i;
                }
            }
        }

        if (bestTri != UINT32_MAX)
        {
            return bestTri;
        }

        // Fallback: find nearest triangle centroid within a reasonable range
        if (!std::isfinite(m_navMesh->cellSize) || m_navMesh->cellSize <= 0.0f)
        {
            return UINT32_MAX;
        }
        double bestDistSq = static_cast<double>(m_navMesh->cellSize) * m_navMesh->cellSize * 16.0;
        for (uint32_t i = 0; i < static_cast<uint32_t>(m_navMesh->triangles.size()); ++i)
        {
            const auto& tri = m_navMesh->triangles[i];
            if (!NavMeshValidation::IsValidTriangle(*m_navMesh, tri))
            {
                continue;
            }
            const double dx = static_cast<double>(tri.centroid.x) - point.x;
            const double dz = static_cast<double>(tri.centroid.z) - point.z;
            const double distSq = dx * dx + dz * dz;

            if (distSq < bestDistSq)
            {
                bestDistSq = distSq;
                bestTri = i;
            }
        }

        return bestTri;
    }

    float NavMeshQuery::HeuristicCost(const XMFLOAT3& a, const XMFLOAT3& b) const
    {
        const double dx = static_cast<double>(b.x) - a.x;
        const double dy = static_cast<double>(b.y) - a.y;
        const double dz = static_cast<double>(b.z) - a.z;
        const double distance = std::sqrt(dx * dx + dy * dy + dz * dz);
        return distance <= (std::numeric_limits<float>::max)() ? static_cast<float>(distance)
                                                               : (std::numeric_limits<float>::infinity)();
    }

    XMFLOAT3 NavMeshQuery::ProjectPointToTriangle(const XMFLOAT3& point, uint32_t triIndex) const
    {
        if (!m_navMesh || triIndex >= static_cast<uint32_t>(m_navMesh->triangles.size()))
        {
            return point;
        }

        const auto& tri = m_navMesh->triangles[triIndex];
        if (tri.indices[0] >= m_navMesh->vertices.size() || tri.indices[1] >= m_navMesh->vertices.size() ||
            tri.indices[2] >= m_navMesh->vertices.size())
        {
            return point;
        }

        const auto& v0 = m_navMesh->vertices[tri.indices[0]].position;
        const auto& v1 = m_navMesh->vertices[tri.indices[1]].position;
        const auto& v2 = m_navMesh->vertices[tri.indices[2]].position;

        const double abX = static_cast<double>(v1.x) - v0.x;
        const double abY = static_cast<double>(v1.y) - v0.y;
        const double abZ = static_cast<double>(v1.z) - v0.z;
        const double acX = static_cast<double>(v2.x) - v0.x;
        const double acY = static_cast<double>(v2.y) - v0.y;
        const double acZ = static_cast<double>(v2.z) - v0.z;
        const double apX = static_cast<double>(point.x) - v0.x;
        const double apY = static_cast<double>(point.y) - v0.y;
        const double apZ = static_cast<double>(point.z) - v0.z;

        const double d00 = abX * abX + abY * abY + abZ * abZ;
        const double d01 = abX * acX + abY * acY + abZ * acZ;
        const double d11 = acX * acX + acY * acY + acZ * acZ;
        const double d20 = apX * abX + apY * abY + apZ * abZ;
        const double d21 = apX * acX + apY * acY + apZ * acZ;

        const double denom = d00 * d11 - d01 * d01;
        if (std::abs(denom) < 1e-10f)
        {
            return tri.centroid;
        }

        const double invDenom = 1.0 / denom;
        double baryV = (d11 * d20 - d01 * d21) * invDenom;
        double baryW = (d00 * d21 - d01 * d20) * invDenom;
        double baryU = 1.0 - baryV - baryW;

        // Clamp barycentric coordinates to triangle bounds
        baryU = std::clamp(baryU, 0.0, 1.0);
        baryV = std::clamp(baryV, 0.0, 1.0);
        baryW = std::clamp(baryW, 0.0, 1.0);

        // Re-normalize after clamping
        const double sum = baryU + baryV + baryW;
        if (sum > 1e-6f)
        {
            const double invSum = 1.0 / sum;
            baryU *= invSum;
            baryV *= invSum;
            baryW *= invSum;
        }

        // Compute projected point on triangle plane
        XMFLOAT3 result{};
        result.x = static_cast<float>(v0.x * baryU + v1.x * baryV + v2.x * baryW);
        result.y = static_cast<float>(v0.y * baryU + v1.y * baryV + v2.y * baryW);
        result.z = static_cast<float>(v0.z * baryU + v1.z * baryV + v2.z * baryW);
        return result;
    }

    // ============================================================================
    // NavMeshBuilder
    // ============================================================================

    std::unique_ptr<NavMeshData> NavMeshBuilder::Build(const std::vector<XMFLOAT3>& vertices,
                                                       const std::vector<uint32_t>& indices,
                                                       const NavMeshBuildSettings& settings)
    {
        SPARK_TRACE_ENTER(Spark::LogCategory::AI);
        SPARK_WARN_IF(Spark::LogCategory::AI, vertices.empty(), "NavMeshBuilder::Build called with empty vertices");

        if (!NavMeshValidation::AreValidBuildSettings(settings) ||
            !NavMeshValidation::AreValidBuildInputs(vertices, indices))
        {
            return std::make_unique<NavMeshData>();
        }

        // Prefer Recast if available — produces higher quality navmeshes via
        // proper voxelization, region building, and contour simplification.
        if (IsRecastAvailable())
        {
            auto result = BuildNavMeshWithRecast(vertices, indices, settings);
            if (result && !result->triangles.empty())
            {
                SPARK_LOG_INFO(Spark::LogCategory::AI, "NavMeshBuilder: used Recast backend (%zu tris)",
                               result->triangles.size());
                return result;
            }
            SPARK_LOG_WARN(Spark::LogCategory::AI,
                           "NavMeshBuilder: Recast build failed, falling back to triangle-soup builder");
        }

        // Fallback: simple triangle-soup builder (slope filtering + O(n^2) adjacency)
        auto navMesh = std::make_unique<NavMeshData>();
        navMesh->cellSize = settings.cellSize;
        navMesh->cellHeight = settings.cellHeight;
        navMesh->agentHeight = settings.agentHeight;
        navMesh->agentRadius = settings.agentRadius;
        navMesh->agentMaxClimb = settings.agentMaxClimb;
        navMesh->agentMaxSlope = settings.agentMaxSlope;

        // Convert input geometry to navmesh triangles
        for (size_t i = 0; i + 2 < indices.size(); i += 3)
        {
            const auto& v0 = vertices[indices[i]];
            const auto& v1 = vertices[indices[i + 1]];
            const auto& v2 = vertices[indices[i + 2]];

            // Validate area before normalizing. Degenerate geometry has no walkable surface.
            const double area = NavMeshValidation::TriangleArea(v0, v1, v2);
            if (area <= 1e-10 || area > (std::numeric_limits<float>::max)())
            {
                continue;
            }
            const double e1x = static_cast<double>(v1.x) - v0.x;
            const double e1y = static_cast<double>(v1.y) - v0.y;
            const double e1z = static_cast<double>(v1.z) - v0.z;
            const double e2x = static_cast<double>(v2.x) - v0.x;
            const double e2y = static_cast<double>(v2.y) - v0.y;
            const double e2z = static_cast<double>(v2.z) - v0.z;
            const double length = 2.0 * area;
            const XMFLOAT3 n{static_cast<float>((e1y * e2z - e1z * e2y) / length),
                             static_cast<float>((e1z * e2x - e1x * e2z) / length),
                             static_cast<float>((e1x * e2y - e1y * e2x) / length)};
            float slopeAngle = std::acos((std::max)(-1.0f, (std::min)(1.0f, std::abs(n.y)))) * MathUtils::RAD_TO_DEG;

            if (slopeAngle > settings.agentMaxSlope)
            {
                continue;
            }
            if (navMesh->vertices.size() > UINT32_MAX - 3)
            {
                return std::make_unique<NavMeshData>();
            }

            NavVertex nv0{v0}, nv1{v1}, nv2{v2};
            uint32_t baseIdx = static_cast<uint32_t>(navMesh->vertices.size());
            navMesh->vertices.push_back(nv0);
            navMesh->vertices.push_back(nv1);
            navMesh->vertices.push_back(nv2);

            NavTriangle tri{};
            tri.indices[0] = baseIdx;
            tri.indices[1] = baseIdx + 1;
            tri.indices[2] = baseIdx + 2;
            tri.neighborTriangles[0] = UINT32_MAX;
            tri.neighborTriangles[1] = UINT32_MAX;
            tri.neighborTriangles[2] = UINT32_MAX;
            tri.centroid.x = static_cast<float>((static_cast<double>(v0.x) + v1.x + v2.x) / 3.0);
            tri.centroid.y = static_cast<float>((static_cast<double>(v0.y) + v1.y + v2.y) / 3.0);
            tri.centroid.z = static_cast<float>((static_cast<double>(v0.z) + v1.z + v2.z) / 3.0);
            tri.normal = n;
            tri.flags = 0xFFFF; // All walkable by default

            tri.area = static_cast<float>(area);

            navMesh->triangles.push_back(tri);
        }

        // Edge adjacency from shared vertex positions (O(n^2) — fine for an offline bake).
        RebuildTriangleAdjacency(*navMesh);

        // Compute bounds
        if (!navMesh->vertices.empty())
        {
            navMesh->boundsMin = navMesh->vertices[0].position;
            navMesh->boundsMax = navMesh->vertices[0].position;
            for (const auto& v : navMesh->vertices)
            {
                navMesh->boundsMin.x = (std::min)(navMesh->boundsMin.x, v.position.x);
                navMesh->boundsMin.y = (std::min)(navMesh->boundsMin.y, v.position.y);
                navMesh->boundsMin.z = (std::min)(navMesh->boundsMin.z, v.position.z);
                navMesh->boundsMax.x = (std::max)(navMesh->boundsMax.x, v.position.x);
                navMesh->boundsMax.y = (std::max)(navMesh->boundsMax.y, v.position.y);
                navMesh->boundsMax.z = (std::max)(navMesh->boundsMax.z, v.position.z);
            }
        }

        return navMesh;
    }

    std::unique_ptr<NavMeshData> NavMeshBuilder::BuildFromHeightfield(const float* heightData, int width, int height,
                                                                      const XMFLOAT3& origin, float cellSize,
                                                                      const NavMeshBuildSettings& settings)
    {
        SPARK_TRACE_ENTER(Spark::LogCategory::AI);
        if (!heightData || width <= 0 || height <= 0 || !NavMeshValidation::IsFinite(origin) ||
            !std::isfinite(cellSize) || cellSize <= 0.0f ||
            static_cast<uint64_t>(width) * static_cast<uint64_t>(height) >
                static_cast<uint64_t>((std::numeric_limits<int>::max)()) / 3)
        {
            return std::make_unique<NavMeshData>();
        }

        // Convert heightfield to triangle soup, then build
        std::vector<XMFLOAT3> vertices;
        std::vector<uint32_t> indices;

        vertices.reserve(static_cast<size_t>(width) * height);
        for (int z = 0; z < height; ++z)
        {
            for (int x = 0; x < width; ++x)
            {
                float h = heightData[z * width + x];
                vertices.push_back({origin.x + x * cellSize, origin.y + h, origin.z + z * cellSize});
            }
        }

        for (int z = 0; z < height - 1; ++z)
        {
            for (int x = 0; x < width - 1; ++x)
            {
                uint32_t tl = static_cast<uint32_t>(z * width + x);
                uint32_t tr = tl + 1;
                uint32_t bl = static_cast<uint32_t>((z + 1) * width + x);
                uint32_t br = bl + 1;

                indices.push_back(tl);
                indices.push_back(bl);
                indices.push_back(tr);
                indices.push_back(tr);
                indices.push_back(bl);
                indices.push_back(br);
            }
        }

        return Build(vertices, indices, settings);
    }

    // ============================================================================
    // NavMeshManager
    // ============================================================================

    NavMeshManager& NavMeshManager::GetInstance()
    {
        static NavMeshManager instance;
        return instance;
    }

    bool NavMeshManager::LoadNavMesh(const std::string& name, const std::string& filepath)
    {
        SPARK_TRACE_ENTER(Spark::LogCategory::AI);
        SPARK_VALIDATE_RET(Spark::LogCategory::AI, !name.empty(), false);
        SPARK_VALIDATE_RET(Spark::LogCategory::AI, !filepath.empty(), false);
        std::ifstream file(filepath, std::ios::binary);
        if (!file.is_open())
        {
            SPARK_LOG_ERROR(Spark::LogCategory::AI, "NavMeshManager::LoadNavMesh: cannot open '%s' (errno=%d)",
                            filepath.c_str(), errno);
            return false;
        }

        file.seekg(0, std::ios::end);
        const std::streamoff fileEnd = file.tellg();
        file.seekg(0, std::ios::beg);
        if (!file.good() || fileEnd < 0)
        {
            SPARK_LOG_WARN(Spark::LogCategory::AI, "NavMeshManager::LoadNavMesh: cannot size '%s'", filepath.c_str());
            return false;
        }

        auto navMesh = std::make_unique<NavMeshData>();
        std::string error;
        if (!DecodeSnav(file, static_cast<uint64_t>(fileEnd), *navMesh, error))
        {
            SPARK_LOG_WARN(Spark::LogCategory::AI, "NavMeshManager::LoadNavMesh: '%s' %s", filepath.c_str(),
                           error.c_str());
            return false;
        }

        // Reconstruct the fixed edge-adjacency the .snav format does not store. Without
        // this every loaded triangle would have no usable A* adjacency (fail-safe links).
        // Bounded to avoid the O(n^2) pass hanging on very large meshes — those keep the
        // UINT32_MAX links and rely on the dynamic `adjacency` list the decoder read.
        const size_t triangleCount = navMesh->triangles.size();
        if (triangleCount <= kMaxSnavAdjacencyRebuild)
        {
            RebuildTriangleAdjacency(*navMesh);
        }
        else
        {
            SPARK_LOG_WARN(Spark::LogCategory::AI,
                           "NavMeshManager::LoadNavMesh: '%s' has %zu triangles (> %u); skipping O(n^2) edge-adjacency "
                           "rebuild — fixed neighbor links left empty, dynamic adjacency still active",
                           filepath.c_str(), triangleCount, kMaxSnavAdjacencyRebuild);
        }

        m_navMeshes[name] = std::move(navMesh);
        return true;
    }

    bool NavMeshManager::BuildNavMesh(const std::string& name, const std::vector<XMFLOAT3>& vertices,
                                      const std::vector<uint32_t>& indices, const NavMeshBuildSettings& settings)
    {
        SPARK_VALIDATE_RET(Spark::LogCategory::AI, !name.empty(), false);
        auto navMesh = NavMeshBuilder::Build(vertices, indices, settings);
        if (!navMesh)
        {
            return false;
        }
        m_navMeshes[name] = std::move(navMesh);
        return true;
    }

    const NavMeshData* NavMeshManager::GetNavMesh(const std::string& name) const
    {
        auto it = m_navMeshes.find(name);
        return (it != m_navMeshes.end()) ? it->second.get() : nullptr;
    }

    std::unique_ptr<NavMeshQuery> NavMeshManager::CreateQuery(const std::string& name) const
    {
        SPARK_VALIDATE_RET(Spark::LogCategory::AI, !name.empty(), nullptr);
        const NavMeshData* nm = GetNavMesh(name);
        if (!nm)
        {
            return nullptr;
        }
        return std::make_unique<NavMeshQuery>(nm);
    }

    void NavMeshManager::RemoveNavMesh(const std::string& name)
    {
        m_navMeshes.erase(name);
    }

    void NavMeshManager::Clear()
    {
        SPARK_LOG_INFO(Spark::LogCategory::AI, "NavMeshManager::Clear — removing all %zu navmeshes.",
                       m_navMeshes.size());
        m_navMeshes.clear();
    }

    std::string NavMeshManager::Console_ListNavMeshes() const
    {
        std::ostringstream ss;
        ss << "=== NavMeshes (" << m_navMeshes.size() << ") ===\n";
        for (const auto& [name, nm] : m_navMeshes)
        {
            ss << "  " << name << " [" << nm->triangles.size() << " triangles, " << nm->vertices.size()
               << " vertices]\n";
        }
        return ss.str();
    }

    std::string NavMeshManager::Console_GetNavMeshInfo(const std::string& name) const
    {
        auto it = m_navMeshes.find(name);
        if (it == m_navMeshes.end())
        {
            return "NavMesh '" + name + "' not found\n";
        }

        const auto& nm = it->second;
        std::ostringstream ss;
        ss << "=== NavMesh: " << name << " ===\n";
        ss << "Triangles: " << nm->triangles.size() << "\n";
        ss << "Vertices: " << nm->vertices.size() << "\n";
        ss << "Cell Size: " << nm->cellSize << "\n";
        ss << "Agent Height: " << nm->agentHeight << "\n";
        ss << "Agent Radius: " << nm->agentRadius << "\n";
        ss << "Bounds: (" << nm->boundsMin.x << "," << nm->boundsMin.y << "," << nm->boundsMin.z << ") to ("
           << nm->boundsMax.x << "," << nm->boundsMax.y << "," << nm->boundsMax.z << ")\n";
        return ss.str();
    }

    // ========================================================================
    // Path Cache (Redot-inspired optimization)
    // ========================================================================

    uint64_t NavMeshQuery::HashPathKey(const XMFLOAT3& start, const XMFLOAT3& goal)
    {
        // Nearby requests share a bucket. Verify exact endpoints before reusing a path.
        constexpr float quantGrid = 0.5f;
        const auto quantize = [](float value) -> int32_t
        {
            const double cell = std::floor(static_cast<double>(value) / quantGrid);
            const double clamped = std::clamp(cell, static_cast<double>((std::numeric_limits<int32_t>::min)()),
                                              static_cast<double>((std::numeric_limits<int32_t>::max)()));
            return static_cast<int32_t>(clamped);
        };

        uint64_t hash = 14695981039346656037ULL; // FNV-1a offset basis
        constexpr uint64_t prime = 1099511628211ULL;

        auto mix = [&](int32_t val)
        {
            hash ^= static_cast<uint64_t>(static_cast<uint32_t>(val));
            hash *= prime;
        };

        mix(quantize(start.x));
        mix(quantize(start.y));
        mix(quantize(start.z));
        mix(quantize(goal.x));
        mix(quantize(goal.y));
        mix(quantize(goal.z));

        return hash;
    }

    PathResult NavMeshQuery::FindPathCached(const PathRequest& request, float currentTime) const
    {
        if (!m_navMesh || m_navMesh->triangles.empty() || !NavMeshValidation::IsFinite(request.start) ||
            !NavMeshValidation::IsFinite(request.end) || !std::isfinite(request.agentRadius) ||
            request.agentRadius < 0.0f || !std::isfinite(currentTime))
        {
            return {};
        }

        const std::lock_guard lock(*m_pathCacheMutex);

        const PathKey key{HashPathKey(request.start, request.end), m_navMesh.get(), m_navMesh->triangles.size(),
                          request.includeFlags, request.excludeFlags};
        const auto allowed = [&](const PathPoint& point)
        {
            if (point.triangleIndex >= m_navMesh->triangles.size())
            {
                return false;
            }
            const auto flags = m_navMesh->triangles[point.triangleIndex].flags;
            return NavMeshValidation::IsFinite(point.position) &&
                   NavMeshValidation::IsValidTriangle(*m_navMesh, m_navMesh->triangles[point.triangleIndex]) &&
                   (flags & request.includeFlags) != 0 && (flags & request.excludeFlags) == 0;
        };

        // Check cache
        auto it = m_pathCache.find(key);
        if (it != m_pathCache.end())
        {
            const auto& cached = it->second;
            const auto& path = cached.result.path;
            if (currentTime >= cached.timestamp && currentTime - cached.timestamp < PATH_CACHE_EXPIRY &&
                cached.result.found && !path.empty() && path.front().position.x == request.start.x &&
                path.front().position.y == request.start.y && path.front().position.z == request.start.z &&
                path.back().position.x == request.end.x && path.back().position.y == request.end.y &&
                path.back().position.z == request.end.z && std::all_of(path.begin(), path.end(), allowed))
            {
                return cached.result;
            }
            m_pathCache.erase(it);
        }

        // Cache miss — compute path while holding this query's cache lock.
        PathResult result = FindPath(request);
        if (result.found && (result.path.empty() || !allowed(result.path.front()) || !allowed(result.path.back())))
        {
            result = {};
        }

        // Evict oldest entry if cache is full
        if (m_pathCache.size() >= MAX_CACHED_PATHS)
        {
            auto oldest = std::min_element(m_pathCache.begin(), m_pathCache.end(), [](const auto& a, const auto& b)
                                           { return a.second.timestamp < b.second.timestamp; });
            m_pathCache.erase(oldest);
        }

        CachedPath entry{};
        entry.result = result;
        entry.timestamp = currentTime;
        m_pathCache[key] = std::move(entry);

        return result;
    }

} // namespace Spark::AI
