/**
 * @file NavMeshObstacles.cpp
 * @brief Implementation of dynamic NavMesh obstacle carving
 * @author Spark Engine Team
 * @date 2026
 */

#include "NavMeshObstacles.h"
#include "NavMeshValidation.h"
#include <algorithm>
#include <cmath>
#include <numbers>
#include <sstream>

namespace Spark::AI
{
    // The offline triangle-soup welder's 3 cm tolerance would swallow small portals.
    void RebuildCarvedAdjacency(NavMeshData& mesh);

    NavMeshObstacleManager& NavMeshObstacleManager::GetInstance()
    {
        static NavMeshObstacleManager instance;
        return instance;
    }

    void NavMeshObstacleManager::SetNavMesh(NavMeshData* navMesh)
    {
        if (m_navMesh != nullptr)
        {
            Clear();
        }
        m_query.reset();
        m_navMesh = navMesh;
        if (navMesh != nullptr)
        {
            m_query.emplace(navMesh);
        }
        ++m_revision;
        if (m_navMesh != nullptr && !m_obstacles.empty())
        {
            RebuildOverlay();
        }
    }

    NavMeshData* NavMeshObstacleManager::GetNavMesh() const
    {
        return m_navMesh;
    }

    static bool ValidObstacle(const ObstacleDesc& desc)
    {
        const auto& pos = desc.position;
        const auto dimension = [](float v) { return std::isfinite(v) && v >= 0.0f; };
        if (!std::isfinite(pos.x) || !std::isfinite(pos.y) || !std::isfinite(pos.z) || !dimension(desc.margin))
        {
            return false;
        }
        if (desc.shape == ObstacleShape::Box)
        {
            if (!std::isfinite(desc.yawRadians) || !dimension(desc.halfExtents.x) || !dimension(desc.halfExtents.y) ||
                !dimension(desc.halfExtents.z))
            {
                return false;
            }
        }
        else if (desc.shape != ObstacleShape::Cylinder || !dimension(desc.radius) || !dimension(desc.height))
        {
            return false;
        }
        const bool box = desc.shape == ObstacleShape::Box;
        const double horizontalExtent =
            box ? static_cast<double>(desc.halfExtents.x) + desc.halfExtents.z : static_cast<double>(desc.radius);
        const double verticalExtent = box ? static_cast<double>(desc.halfExtents.y) : desc.height * 0.5;
        const double limit = (std::numeric_limits<float>::max)();
        return std::abs(static_cast<double>(pos.x)) + horizontalExtent + desc.margin <= limit &&
               std::abs(static_cast<double>(pos.z)) + horizontalExtent + desc.margin <= limit &&
               std::abs(static_cast<double>(pos.y)) + verticalExtent + desc.margin <= limit;
    }

    ObstacleHandle NavMeshObstacleManager::AddObstacle(const ObstacleDesc& desc)
    {
        if (!ValidObstacle(desc))
        {
            return InvalidObstacleHandle;
        }
        while (m_nextHandle == InvalidObstacleHandle || m_obstacles.contains(m_nextHandle))
        {
            ++m_nextHandle;
        }
        const auto handle = m_nextHandle++;
        m_obstacles[handle].desc = desc;
        RebuildOverlay();
        return handle;
    }

    bool NavMeshObstacleManager::UpdateObstacle(ObstacleHandle handle, const ObstacleDesc& desc)
    {
        auto it = m_obstacles.find(handle);
        if (it == m_obstacles.end() || !ValidObstacle(desc))
        {
            return false;
        }
        it->second.desc = desc;
        it->second.pending.reset();
        RebuildOverlay();
        return true;
    }

    bool NavMeshObstacleManager::RemoveObstacle(ObstacleHandle handle)
    {
        if (m_obstacles.erase(handle) == 0)
        {
            return false;
        }
        RebuildOverlay();
        return true;
    }

    bool NavMeshObstacleManager::MarkObstacleDirty(ObstacleHandle handle, const ObstacleDesc& desc)
    {
        auto it = m_obstacles.find(handle);
        if (it == m_obstacles.end() || !ValidObstacle(desc))
        {
            return false;
        }
        it->second.pending = desc;
        return true;
    }

    void NavMeshObstacleManager::ApplyDirtyObstacles()
    {
        bool changed = false;
        for (auto& [handle, record] : m_obstacles)
        {
            if (record.pending)
            {
                record.desc = *record.pending;
                record.pending.reset();
                changed = true;
            }
        }
        if (changed)
        {
            RebuildOverlay();
        }
    }

    bool NavMeshObstacleManager::IsTriangleCarved(uint32_t triangleIndex) const
    {
        for (const auto& [handle, record] : m_obstacles)
        {
            if (record.affectedTriangles.contains(triangleIndex))
            {
                return true;
            }
        }
        return false;
    }

    size_t NavMeshObstacleManager::GetObstacleCount() const
    {
        return m_obstacles.size();
    }

    bool NavMeshObstacleManager::GetObstacleDesc(ObstacleHandle handle, ObstacleDesc& outDesc) const
    {
        auto it = m_obstacles.find(handle);
        if (it == m_obstacles.end())
        {
            return false;
        }
        outDesc = it->second.pending.value_or(it->second.desc);
        return true;
    }

    void NavMeshObstacleManager::Clear()
    {
        m_obstacles.clear();
        RebuildOverlay();
    }

    std::string NavMeshObstacleManager::Console_ListObstacles() const
    {
        if (m_obstacles.empty())
        {
            return "No active obstacles.\n";
        }

        std::ostringstream oss;
        oss << "Active obstacles: " << m_obstacles.size() << "\n";

        for (const auto& [handle, record] : m_obstacles)
        {
            const auto& desc = record.desc;
            oss << "  Handle " << handle << ": ";

            if (desc.shape == ObstacleShape::Box)
            {
                oss << "Box at (" << desc.position.x << ", " << desc.position.y << ", " << desc.position.z << ")"
                    << " halfExtents=(" << desc.halfExtents.x << ", " << desc.halfExtents.y << ", "
                    << desc.halfExtents.z << ")";
            }
            else
            {
                oss << "Cylinder at (" << desc.position.x << ", " << desc.position.y << ", " << desc.position.z << ")"
                    << " r=" << desc.radius << " h=" << desc.height;
            }

            oss << " affected=" << record.affectedTriangles.size() << " tris";
            if (record.pending)
            {
                oss << " [DIRTY]";
            }
            oss << "\n";
        }

        return oss.str();
    }

    namespace
    {
        constexpr uint16_t WalkableFlag = 0x0001;
        constexpr double kMinSubTriangleArea = 1.0e-7;
        constexpr double kEpsilon = 1.0e-7;

        struct Point
        {
            double x;
            double y;
            double z;

            Point operator+(Point b) const { return {x + b.x, y + b.y, z + b.z}; }
            Point operator-(Point b) const { return {x - b.x, y - b.y, z - b.z}; }
            Point operator*(double scale) const { return {x * scale, y * scale, z * scale}; }
            double Dot(Point b) const { return x * b.x + y * b.y + z * b.z; }
            XMFLOAT3 Float3() const { return {static_cast<float>(x), static_cast<float>(y), static_cast<float>(z)}; }
        };

        Point Position(const XMFLOAT3& p)
        {
            return {p.x, p.y, p.z};
        }

        using Polygon = std::vector<Point>;
        using Pieces = std::vector<Polygon>;

        struct Plane
        {
            Point normal;
            double distance;
        };

        struct Footprint
        {
            Point center;
            std::vector<Plane> planes;
            ObstacleRecord* record;
        };

        Footprint Expand(ObstacleRecord& record, const NavMeshData& mesh)
        {
            const auto& desc = record.desc;
            Footprint footprint{Position(desc.position), {}, &record};
            const bool box = desc.shape == ObstacleShape::Box;
            const double margin = std::max(0.0f, desc.margin);
            const double height = (box ? desc.halfExtents.y : desc.height * 0.5) + margin;
            // The agent occupies [surface - stepHeight, surface + agentHeight].
            // Clipping the two Y planes as well handles ramps that cross the volume.
            footprint.planes.push_back({{0, 1, 0}, height + mesh.agentMaxClimb});
            footprint.planes.push_back({{0, -1, 0}, height + mesh.agentHeight});

            // Tangent planes of the Minkowski sum. Start with the four box faces,
            // then refine the round corners (or the cylinder) with conservative chords.
            const double radius = std::max(0.0f, mesh.agentRadius) + margin + (box ? 0.0 : desc.radius);
            const double yaw = box ? desc.yawRadians : 0.0;
            const double c = std::cos(yaw);
            const double s = std::sin(yaw);
            constexpr int order[] = {0, 8, 4, 12, 2, 6, 10, 14, 1, 3, 5, 7, 9, 11, 13, 15};
            for (int i : order)
            {
                const double angle = i * std::numbers::pi / 8.0;
                const double x = std::cos(angle);
                const double z = std::sin(angle);
                const double support = box ? std::abs(x) * desc.halfExtents.x + std::abs(z) * desc.halfExtents.z : 0.0;
                footprint.planes.push_back({{c * x - s * z, 0, s * x + c * z}, radius + support});
                if (i == 12 && box && radius == 0.0)
                {
                    break;
                }
            }
            return footprint;
        }

        double AreaXZ(const Polygon& polygon)
        {
            double twiceArea = 0.0;
            for (size_t i = 2; i < polygon.size(); ++i)
            {
                const Point a = polygon[i - 1] - polygon[0];
                const Point b = polygon[i] - polygon[0];
                twiceArea += a.x * b.z - a.z * b.x;
            }
            return 0.5 * std::abs(twiceArea);
        }

        // Keep each outside slice and pass only the convex inside remainder to
        // the next plane. If no positive-area intersection survives, discard all
        // provisional splits so distant or tangent obstacles leave faces intact.
        bool Subtract(const Polygon& polygon, const Footprint& footprint, Pieces& output)
        {
            const size_t start = output.size();
            Polygon remainder = polygon;
            for (const auto& plane : footprint.planes)
            {
                auto distance = [&](Point p)
                {
                    const double d = plane.normal.Dot(p - footprint.center) - plane.distance;
                    return std::abs(d) < kEpsilon ? 0.0 : d;
                };
                if (std::none_of(remainder.begin(), remainder.end(), [&](Point p) { return distance(p) > 0.0; }))
                {
                    continue;
                }

                Polygon inside;
                Polygon outside;
                Point prev = remainder.back();
                double before = distance(prev);
                for (Point p : remainder)
                {
                    const double now = distance(p);
                    if ((before < 0.0 && now > 0.0) || (before > 0.0 && now < 0.0))
                    {
                        const Point cut = prev + (p - prev) * (before / (before - now));
                        inside.push_back(cut);
                        outside.push_back(cut);
                    }
                    if (now <= 0.0)
                    {
                        inside.push_back(p);
                    }
                    if (now >= 0.0)
                    {
                        outside.push_back(p);
                    }
                    prev = p;
                    before = now;
                }
                if (AreaXZ(inside) < kMinSubTriangleArea)
                {
                    output.resize(start);
                    output.push_back(polygon);
                    return false;
                }
                if (AreaXZ(outside) >= kMinSubTriangleArea)
                {
                    output.push_back(std::move(outside));
                }
                remainder = std::move(inside);
            }
            return true;
        }

        // Later slices can terminate partway along an earlier slice or a shared
        // source edge. Insert those vertices before triangulation to avoid T-junctions.
        Polygon Conform(const Polygon& polygon, const Polygon& cuts)
        {
            Polygon result;
            std::vector<double> splits;
            Point a = polygon.back();
            for (Point b : polygon)
            {
                result.push_back(a);
                const Point edge = b - a;
                const double lengthSq = edge.Dot(edge);
                splits.clear();
                if (lengthSq > kEpsilon * kEpsilon)
                {
                    for (Point p : cuts)
                    {
                        const double t = (p - a).Dot(edge) / lengthSq;
                        if (t <= 0.0 || t >= 1.0)
                        {
                            continue;
                        }
                        const Point delta = p - (a + edge * t);
                        if (delta.Dot(delta) < kEpsilon * kEpsilon)
                        {
                            splits.push_back(t);
                        }
                    }
                    std::sort(splits.begin(), splits.end());
                    for (double t : splits)
                    {
                        const Point p = a + edge * t;
                        if ((p - result.back()).Dot(p - result.back()) > kEpsilon * kEpsilon &&
                            (p - b).Dot(p - b) > kEpsilon * kEpsilon)
                        {
                            result.push_back(p);
                        }
                    }
                }
                a = b;
            }
            return result;
        }

        void EmitTriangle(NavMeshData& mesh, const NavTriangle& source, uint32_t i, uint32_t j, uint32_t k)
        {
            const Point a = Position(mesh.vertices[i].position);
            const Point b = Position(mesh.vertices[j].position);
            const Point c = Position(mesh.vertices[k].position);
            const Point u = b - a;
            const Point v = c - a;
            const Point cross{u.y * v.z - u.z * v.y, u.z * v.x - u.x * v.z, u.x * v.y - u.y * v.x};
            if (std::abs(cross.y) < 2.0 * kMinSubTriangleArea)
            {
                return;
            }
            const double length = std::sqrt(cross.Dot(cross));
            if (!std::isfinite(length) || length * 0.5 > (std::numeric_limits<float>::max)())
            {
                return;
            }
            NavTriangle triangle{};
            triangle.indices[0] = i;
            triangle.indices[1] = j;
            triangle.indices[2] = k;
            triangle.flags = source.flags;
            triangle.centroid = ((a + b + c) * (1.0 / 3.0)).Float3();
            triangle.normal = (cross * (1.0 / length)).Float3();
            triangle.area = static_cast<float>(length * 0.5);
            mesh.triangles.push_back(std::move(triangle));
        }

        // FindPath joins centroids directly. At a portal an obtuse triangle can
        // let that segment cut across a re-entrant corner. Split at the XZ
        // incenter, whose perpendicular foot lies on each of the three edges.
        // This makes the two faces across a slice boundary a convex pair.
        void EmitPortalFace(NavMeshData& mesh, const NavTriangle& source, uint32_t i, uint32_t j, uint32_t k,
                            bool allEdges)
        {
            const Point a = Position(mesh.vertices[i].position);
            const Point b = Position(mesh.vertices[j].position);
            const Point c = Position(mesh.vertices[k].position);
            const auto obtuse = [](Point u, Point v) { return u.x * v.x + u.z * v.z < 0.0; };
            if (!obtuse(a - b, c - b) && !obtuse(a - c, b - c) && (!allEdges || !obtuse(b - a, c - a)))
            {
                EmitTriangle(mesh, source, i, j, k);
                return;
            }
            const auto length = [](Point edge) { return std::hypot(edge.x, edge.z); };
            const double ab = length(a - b);
            const double ac = length(a - c);
            const double bc = length(b - c);
            if (ab + ac + bc <= kEpsilon)
            {
                return;
            }
            const Point center = (a * bc + b * ac + c * ab) * (1.0 / (ab + ac + bc));
            const auto pivot = static_cast<uint32_t>(mesh.vertices.size());
            mesh.vertices.push_back({center.Float3()});
            EmitTriangle(mesh, source, pivot, i, j);
            EmitTriangle(mesh, source, pivot, j, k);
            EmitTriangle(mesh, source, pivot, k, i);
        }

        void Triangulate(NavMeshData& mesh, const NavTriangle& source, const Polygon& polygon)
        {
            const auto first = static_cast<uint32_t>(mesh.vertices.size());
            Point center{};
            for (Point p : polygon)
            {
                mesh.vertices.push_back({p.Float3()});
                center = center + p;
            }
            if (polygon.size() == 3)
            {
                EmitPortalFace(mesh, source, first, first + 1, first + 2, true);
                return;
            }
            // A center fan retains every collinear portal on the boundary.
            const auto pivot = static_cast<uint32_t>(mesh.vertices.size());
            mesh.vertices.push_back({(center * (1.0 / static_cast<double>(polygon.size()))).Float3()});
            for (uint32_t i = first; i < pivot; ++i)
            {
                EmitPortalFace(mesh, source, pivot, i, i + 1 == pivot ? first : i + 1, false);
            }
        }

        Polygon Face(const NavMeshData& mesh, const NavTriangle& tri)
        {
            if (!NavMeshValidation::IsValidTriangle(mesh, tri))
            {
                return {};
            }
            Polygon face;
            face.reserve(3);
            for (uint32_t i : tri.indices)
            {
                if (i >= mesh.vertices.size())
                {
                    return {};
                }
                face.push_back(Position(mesh.vertices[i].position));
            }
            return face;
        }

        using Patches = std::map<uint32_t, Pieces>;

        Patches ClipFaces(const NavMeshData& mesh, const std::vector<Footprint>& obstacles)
        {
            Patches patches;
            for (uint32_t index = 0; index < mesh.triangles.size(); ++index)
            {
                const auto& source = mesh.triangles[index];
                if ((source.flags & WalkableFlag) == 0)
                {
                    continue;
                }
                const Polygon face = Face(mesh, source);
                if (AreaXZ(face) < kMinSubTriangleArea)
                {
                    continue;
                }
                Pieces pieces;
                bool changed = false;
                for (const auto& obstacle : obstacles)
                {
                    // Reject separated faces before allocating a list of fragments.
                    if (std::any_of(obstacle.planes.begin(), obstacle.planes.end(),
                                    [&](const Plane& plane)
                                    {
                                        return std::all_of(face.begin(), face.end(),
                                                           [&](Point p) {
                                                               return plane.normal.Dot(p - obstacle.center) >
                                                                      plane.distance + kEpsilon;
                                                           });
                                    }))
                    {
                        continue;
                    }
                    if (!changed)
                    {
                        pieces = {face};
                    }
                    Pieces next;
                    bool overlaps = false;
                    for (const auto& polygon : pieces)
                    {
                        overlaps |= Subtract(polygon, obstacle, next);
                    }
                    if (overlaps)
                    {
                        obstacle.record->affectedTriangles.insert(index);
                        changed = true;
                        pieces = std::move(next);
                        if (pieces.empty())
                        {
                            break;
                        }
                    }
                }
                if (changed)
                {
                    patches.emplace(index, std::move(pieces));
                }
            }
            return patches;
        }

        void BuildGeometry(const NavMeshData& base, const Patches& patches, NavMeshData& mesh)
        {
            mesh.triangles.clear();
            // FindContainingTriangle otherwise snaps an endpoint in the hole to
            // any centroid within four cells, including those on another floor.
            mesh.cellSize = 0.0f;
            std::vector<uint32_t> remap(base.triangles.size(), UINT32_MAX);
            std::vector<uint32_t> intact;
            for (uint32_t i = 0; i < base.triangles.size(); ++i)
            {
                const auto& source = base.triangles[i];
                Polygon cuts;
                const auto gather = [&](uint32_t id)
                {
                    if (auto it = patches.find(id); it != patches.end())
                    {
                        for (const auto& piece : it->second)
                        {
                            cuts.insert(cuts.end(), piece.begin(), piece.end());
                        }
                    }
                };
                gather(i);
                for (uint32_t neighbor : source.neighborTriangles)
                {
                    gather(neighbor);
                }
                if (auto patch = patches.find(i); patch != patches.end())
                {
                    for (const Polygon& piece : patch->second)
                    {
                        Triangulate(mesh, source, Conform(piece, cuts));
                    }
                    continue;
                }
                if (!cuts.empty())
                {
                    const auto face = Face(base, source);
                    if (!face.empty())
                    {
                        const auto boundary = Conform(face, cuts);
                        if (boundary.size() > 3)
                        {
                            Triangulate(mesh, source, boundary);
                            continue;
                        }
                    }
                }
                intact.push_back(i);
            }
            // FindContainingTriangle takes the first coplanar match within a
            // relative barycentric tolerance. Prefer fine faces at cut corners
            // over coarse faces whose tolerance can extend across a portal.
            std::stable_sort(mesh.triangles.begin(), mesh.triangles.end(),
                             [](const auto& left, const auto& right) { return left.area < right.area; });
            for (uint32_t i : intact)
            {
                remap[i] = static_cast<uint32_t>(mesh.triangles.size());
                mesh.triangles.push_back(base.triangles[i]);
            }
            // Preserve custom links between intact faces. Links incident on
            // replaced faces have no attachment point and must not bypass a hole.
            bool first = true;
            for (auto& tri : mesh.triangles)
            {
                for (auto& id : tri.adjacency)
                {
                    id = id < remap.size() ? remap[id] : UINT32_MAX;
                }
                std::erase(tri.adjacency, UINT32_MAX);
                for (uint32_t id : tri.indices)
                {
                    if (id >= mesh.vertices.size())
                    {
                        continue;
                    }
                    const auto& p = mesh.vertices[id].position;
                    auto& min = mesh.boundsMin;
                    auto& max = mesh.boundsMax;
                    if (first)
                    {
                        min = max = p;
                        first = false;
                    }
                    min = {std::min(min.x, p.x), std::min(min.y, p.y), std::min(min.z, p.z)};
                    max = {std::max(max.x, p.x), std::max(max.y, p.y), std::max(max.z, p.z)};
                }
            }
            if (first)
            {
                mesh.boundsMin = mesh.boundsMax = {};
            }
            RebuildCarvedAdjacency(mesh);
        }
    } // namespace

    void NavMeshObstacleManager::RebuildOverlay()
    {
        if (m_navMesh == nullptr || !m_query)
        {
            return;
        }
        auto& query = *m_query;
        const auto& base = m_original ? *m_original : *m_navMesh;
        if (!std::isfinite(base.agentRadius) || base.agentRadius < 0.0f || !std::isfinite(base.agentHeight) ||
            base.agentHeight <= 0.0f || !std::isfinite(base.agentMaxClimb) || base.agentMaxClimb < 0.0f)
        {
            return;
        }
        std::vector<Footprint> obstacles;
        for (auto& [handle, record] : m_obstacles)
        {
            record.affectedTriangles.clear();
            if (record.desc.enabled)
            {
                obstacles.push_back(Expand(record, base));
            }
        }
        const auto patches = obstacles.empty() ? Patches{} : ClipFaces(base, obstacles);
        if (patches.empty())
        {
            if (m_original)
            {
                *m_navMesh = std::move(*m_original);
                m_original.reset();
                query.ClearPathCache();
                ++m_revision;
            }
            return;
        }

        NavMeshData overlay = base;
        BuildGeometry(base, patches, overlay);
        if (!m_original)
        {
            m_original.emplace(std::move(*m_navMesh));
        }
        *m_navMesh = std::move(overlay);
        query.ClearPathCache();
        ++m_revision;
    }
} // namespace Spark::AI
