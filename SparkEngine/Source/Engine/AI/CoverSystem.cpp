/**
 * @file CoverSystem.cpp
 * @brief Cover analysis and querying implementation
 */

#include "CoverSystem.h"
#include "../../Utils/Validate.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace Spark::AI
{

    namespace
    {
        bool FiniteCoverVector(const XMFLOAT3& v)
        {
            return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
        }
    } // namespace

    // ============================================================================
    // Initialization / Shutdown
    // ============================================================================

    void CoverSystem::Initialize()
    {
        m_points.clear();
        m_buckets.clear();
        m_nextID = 1;
    }

    void CoverSystem::Shutdown()
    {
        m_points.clear();
        m_buckets.clear();
        m_nextID = 1;
    }

    // ============================================================================
    // Geometry Analysis
    // ============================================================================

    void CoverSystem::AnalyzeStaticGeometry(const std::vector<XMFLOAT3>& positions,
                                            const std::vector<XMFLOAT3>& normals)
    {
        if (positions.size() != normals.size())
        {
            SPARK_LOG_ERROR(Spark::LogCategory::AI,
                            "CoverSystem: geometry analysis failed — position count (%zu) != normal count (%zu)",
                            positions.size(), normals.size());
            return;
        }

        // Wall-face threshold: normals with a strong horizontal component
        // and weak vertical component indicate vertical surfaces (walls).
        constexpr float WALL_NORMAL_Y_THRESHOLD = 0.3f;
        constexpr float MIN_HORIZONTAL_COMPONENT = 0.7f;

        // Default cover properties for auto-generated points
        constexpr float DEFAULT_COVER_WIDTH = 1.5f;
        constexpr float LOW_COVER_HEIGHT_THRESHOLD = 1.2f;
        constexpr float HIGH_COVER_HEIGHT_THRESHOLD = 1.8f;

        for (size_t i = 0; i < positions.size(); ++i)
        {
            const XMFLOAT3& pos = positions[i];
            const XMFLOAT3& nrm = normals[i];

            // Check if this surface is roughly vertical (a wall)
            float absY = std::abs(nrm.y);
            if (absY > WALL_NORMAL_Y_THRESHOLD)
            {
                continue;
            }

            const double horizontalLen = std::hypot(static_cast<double>(nrm.x), static_cast<double>(nrm.z));
            if (horizontalLen < MIN_HORIZONTAL_COMPONENT)
            {
                continue;
            }

            // Create a cover point offset slightly from the wall surface
            CoverPoint cover;
            cover.position.x = pos.x + nrm.x * 0.3f;
            cover.position.y = pos.y;
            cover.position.z = pos.z + nrm.z * 0.3f;
            cover.normal = nrm;
            cover.width = DEFAULT_COVER_WIDTH;

            // Determine cover height from Y position heuristic
            // Low cover: below standing eye height; High cover: above it
            if (pos.y < LOW_COVER_HEIGHT_THRESHOLD)
            {
                cover.height = CoverHeight::Low;
                cover.canFireOver = true;
                cover.canLeanLeft = true;
                cover.canLeanRight = true;
            }
            else if (pos.y < HIGH_COVER_HEIGHT_THRESHOLD)
            {
                cover.height = CoverHeight::High;
                cover.canFireOver = false;
                cover.canLeanLeft = true;
                cover.canLeanRight = true;
            }
            else
            {
                // Very tall wall — high cover, limited lean
                cover.height = CoverHeight::High;
                cover.canFireOver = false;
                cover.canLeanLeft = false;
                cover.canLeanRight = false;
            }

            RegisterCoverPoint(cover);
        }

        SPARK_LOG_INFO(Spark::LogCategory::AI,
                       "CoverSystem: geometry analysis complete — %zu surfaces analyzed, %zu total cover points",
                       positions.size(), m_points.size());
    }

    // ============================================================================
    // Point Management
    // ============================================================================

    uint32_t CoverSystem::RegisterCoverPoint(const CoverPoint& point)
    {
        if (!FiniteCoverVector(point.position) || !FiniteCoverVector(point.normal) ||
            (point.normal.x == 0.0f && point.normal.z == 0.0f) || !std::isfinite(point.width) || point.width <= 0.0f ||
            m_nextID == 0)
        {
            return 0;
        }
        uint32_t id = m_nextID++;
        CoverPoint stored = point;
        stored.id = id;

        BucketKey key = ToBucket(stored.position.x, stored.position.z);
        m_buckets[key].push_back(id);
        m_points.emplace(id, std::move(stored));

        SPARK_LOG_DEBUG(Spark::LogCategory::AI, "CoverSystem: registered cover point %u at (%.1f, %.1f, %.1f)", id,
                        point.position.x, point.position.y, point.position.z);
        return id;
    }

    // ============================================================================
    // Queries
    // ============================================================================


    template <class Visitor>
    void CoverSystem::VisitCover(const XMFLOAT3& position, const XMFLOAT3& threatDir, float radius, Visitor visit) const
    {
        if (!FiniteCoverVector(position) || !FiniteCoverVector(threatDir) || !std::isfinite(radius) || radius < 0.f ||
            m_points.empty())
        {
            return;
        }

        const double radiusSq = static_cast<double>(radius) * radius;
        const auto consider = [&](const CoverPoint& point)
        {
            if (point.occupied || !ProvidesCoverFrom(point, threatDir))
            {
                return;
            }
            const double dx = static_cast<double>(position.x) - point.position.x;
            const double dy = static_cast<double>(position.y) - point.position.y;
            const double dz = static_cast<double>(position.z) - point.position.z;
            const double distanceSq = dx * dx + dy * dy + dz * dz;
            if (distanceSq <= radiusSq)
            {
                visit(point, distanceSq);
            }
        };

        const double x = position.x, z = position.z;
        const auto lo = ToBucket(x - radius, z - radius);
        const auto hi = ToBucket(x + radius, z + radius);
        // A sparse search should cost at most one scan of the registered points. Avoid
        // multiplying two inclusive spans that can each contain 2^32 buckets.
        const auto width = static_cast<uint64_t>(static_cast<int64_t>(hi.x) - lo.x + 1);
        const auto depth = static_cast<uint64_t>(static_cast<int64_t>(hi.z) - lo.z + 1);
        if (width > m_points.size() / depth)
        {
            for (const auto& entry : m_points)
            {
                consider(entry.second);
            }
            return;
        }

        for (int64_t bx = lo.x; bx <= hi.x; ++bx)
        {
            for (int64_t bz = lo.z; bz <= hi.z; ++bz)
            {
                const auto bucket = m_buckets.find({static_cast<int32_t>(bx), static_cast<int32_t>(bz)});
                if (bucket == m_buckets.end())
                {
                    continue;
                }
                for (const auto id : bucket->second)
                {
                    if (const auto entry = m_points.find(id); entry != m_points.end())
                    {
                        consider(entry->second);
                    }
                }
            }
        }
    }

    const CoverPoint* CoverSystem::FindNearestCover(const XMFLOAT3& position, const XMFLOAT3& threatDir,
                                                    float radius) const
    {
        const CoverPoint* best = nullptr;
        double distance = 0;
        VisitCover(position, threatDir, radius,
                   [&](const CoverPoint& point, double d)
                   {
                       if (!best || d < distance || (d == distance && point.id < best->id))
                       {
                           best = &point;
                           distance = d;
                       }
                   });
        return best;
    }

    std::vector<const CoverPoint*> CoverSystem::FindCoverFromThreat(const XMFLOAT3& agentPos, const XMFLOAT3& threatPos,
                                                                    float radius, uint32_t maxResults) const
    {
        if (maxResults == 0 || !FiniteCoverVector(threatPos))
        {
            return {};
        }
        const double dx = static_cast<double>(threatPos.x) - agentPos.x;
        const double dz = static_cast<double>(threatPos.z) - agentPos.z;
        const double length = std::hypot(dx, dz);
        XMFLOAT3 threatDir{0.f, 0.f, 1.f};
        if (length > .001)
        {
            threatDir = {static_cast<float>(dx / length), 0.f, static_cast<float>(dz / length)};
        }

        struct ScoredCover
        {
            const CoverPoint* point;
            double distance;
        };
        std::vector<ScoredCover> candidates;
        VisitCover(agentPos, threatDir, radius,
                   [&](const CoverPoint& point, double d) { candidates.push_back({&point, d}); });
        std::sort(candidates.begin(), candidates.end(), [](const auto& a, const auto& b)
                  { return a.distance != b.distance ? a.distance < b.distance : a.point->id < b.point->id; });
        const size_t count = std::min<size_t>(maxResults, candidates.size());
        std::vector<const CoverPoint*> results;
        results.reserve(count);
        for (size_t i = 0; i < count; ++i)
        {
            results.push_back(candidates[i].point);
        }
        return results;
    }

    // ============================================================================
    // Occupancy
    // ============================================================================

    void CoverSystem::MarkOccupied(uint32_t coverID, uint32_t entityID)
    {
        auto it = m_points.find(coverID);
        if (it != m_points.end())
        {
            it->second.occupied = true;
            it->second.occupantEntity = entityID;
        }
    }

    void CoverSystem::MarkFree(uint32_t coverID)
    {
        auto it = m_points.find(coverID);
        if (it != m_points.end())
        {
            it->second.occupied = false;
            it->second.occupantEntity = 0;
        }
    }

    // ============================================================================
    // Utilities
    // ============================================================================

    bool CoverSystem::ProvidesCoverFrom(const CoverPoint& cover, const XMFLOAT3& threatDir)
    {
        // The cover's normal points away from the wall. For the cover to protect
        // against a threat, the threat direction should be roughly opposite to the
        // cover normal (i.e., the wall is between the agent and the threat).
        // Negative dot product means the wall faces the threat.
        const double dot =
            static_cast<double>(cover.normal.x) * threatDir.x + static_cast<double>(cover.normal.z) * threatDir.z;
        return dot < 0.0;
    }

    CoverSystem::BucketKey CoverSystem::ToBucket(double x, double z)
    {
        // Outside the grid, keep separate world positions in the boundary bucket.
        const auto index = [](double coordinate)
        {
            return static_cast<int32_t>(std::clamp(std::floor(coordinate / BUCKET_SIZE),
                                                   static_cast<double>((std::numeric_limits<int32_t>::min)()),
                                                   static_cast<double>((std::numeric_limits<int32_t>::max)())));
        };
        return {index(x), index(z)};
    }

} // namespace Spark::AI
