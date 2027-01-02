/**
 * @file BlendSpace.cpp
 * @brief Implementation of 2D parametric blend space with Delaunay triangulation
 * @author Spark Engine Team
 * @date 2026
 *
 * Uses an incremental Bowyer-Watson algorithm for Delaunay triangulation of
 * the sample points. Evaluation finds the containing triangle and computes
 * barycentric weights for smooth parametric animation blending.
 */

#include "BlendSpace.h"
#include "AnimationEvaluator.h"
#include "../../Utils/Validate.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace Spark::Animation
{

    namespace
    {
        constexpr float kMinBlendSpaceWeightSum = 1.0e-6f;

        float SanitizePlaybackSpeed(float speed) noexcept
        {
            return std::isfinite(speed) ? speed : 1.0f;
        }
    } // namespace

    // =========================================================================
    // BlendSpace2D
    // =========================================================================

    BlendSpace2D::BlendSpace2D(const std::string& name) : m_name(name) {}

    void BlendSpace2D::AddSample(const XMFLOAT2& position, const std::string& animName, float playbackSpeed)
    {
        if (!std::isfinite(position.x) || !std::isfinite(position.y))
        {
            SPARK_LOG_WARN(LogCategory::Animation, "BlendSpace '%s': rejected sample '%s' with non-finite coordinates",
                           m_name.c_str(), animName.c_str());
            return;
        }

        BlendSpaceSample sample;
        sample.position = position;
        sample.animationName = animName;
        sample.playbackSpeed = SanitizePlaybackSpeed(playbackSpeed);
        m_samples.push_back(std::move(sample));
        m_dirty = true;
        SPARK_LOG_INFO(LogCategory::Animation, "BlendSpace '%s': added sample '%s' at (%.2f, %.2f)", m_name.c_str(),
                       animName.c_str(), position.x, position.y);
    }

    float BlendSpace2D::NormalizeWeights(std::vector<WeightedAnimation>& animations)
    {
        double totalPositive = 0.0;
        for (auto& entry : animations)
        {
            entry.playbackSpeed = SanitizePlaybackSpeed(entry.playbackSpeed);
            if (!std::isfinite(entry.weight) || entry.weight <= 0.0f)
            {
                entry.weight = 0.0f;
                continue;
            }
            totalPositive += static_cast<double>(entry.weight);
        }

        if (!std::isfinite(totalPositive) || totalPositive <= static_cast<double>(kMinBlendSpaceWeightSum))
        {
            animations.clear();
            return 0.0f;
        }

        std::erase_if(animations,
                      [totalPositive](WeightedAnimation& entry)
                      {
                          entry.weight = static_cast<float>(static_cast<double>(entry.weight) / totalPositive);
                          return !std::isfinite(entry.weight) || entry.weight <= kMinBlendSpaceWeightSum;
                      });

        // Re-normalize if any sub-threshold entry was pruned.
        double postSum = 0.0;
        for (const auto& entry : animations)
        {
            postSum += static_cast<double>(entry.weight);
        }
        if (postSum > static_cast<double>(kMinBlendSpaceWeightSum) && std::isfinite(postSum))
        {
            const float invPost = static_cast<float>(1.0 / postSum);
            for (auto& entry : animations)
            {
                entry.weight *= invPost;
            }
        }
        else
        {
            animations.clear();
            return 0.0f;
        }

        constexpr double maxWeight = (std::numeric_limits<float>::max)();
        return static_cast<float>((std::min)(totalPositive, maxWeight));
    }

    void BlendSpace2D::BlendPoses(const std::vector<XMFLOAT4X4>& basePose,
                                  const std::vector<std::vector<XMFLOAT4X4>>& samplePoses,
                                  const std::vector<float>& weights, std::vector<XMFLOAT4X4>& outLocalTransforms)
    {
        AnimationEvaluator::BlendWeightedTransforms(basePose, samplePoses, weights, outLocalTransforms);
    }

    bool BlendSpace2D::RemoveSample(const std::string& animName)
    {
        auto it = std::remove_if(m_samples.begin(), m_samples.end(),
                                 [&animName](const BlendSpaceSample& s) { return s.animationName == animName; });

        if (it != m_samples.end())
        {
            m_samples.erase(it, m_samples.end());
            m_dirty = true;
            SPARK_LOG_INFO(LogCategory::Animation, "BlendSpace '%s': removed sample '%s'", m_name.c_str(),
                           animName.c_str());
            return true;
        }
        SPARK_LOG_WARN(LogCategory::Animation, "BlendSpace '%s': sample '%s' not found for removal", m_name.c_str(),
                       animName.c_str());
        return false;
    }

    // =========================================================================
    // Evaluation
    // =========================================================================

    BlendSpaceResult BlendSpace2D::Evaluate(float paramX, float paramY) const
    {
        BlendSpaceResult result;

        if (m_samples.empty())
        {
            return result;
        }

        auto makeFallbackResult = [this]()
        {
            BlendSpaceResult fallback;
            WeightedAnimation wa;
            wa.animationName = m_samples[0].animationName;
            wa.weight = 1.0f;
            wa.playbackSpeed = SanitizePlaybackSpeed(m_samples[0].playbackSpeed);
            fallback.animations.push_back(std::move(wa));
            return fallback;
        };

        if (!std::isfinite(paramX) || !std::isfinite(paramY))
        {
            return makeFallbackResult();
        }

        // Single sample: return it with weight 1.0
        if (m_samples.size() == 1)
        {
            return makeFallbackResult();
        }

        // Two samples: interpolate along the line between them
        if (m_samples.size() == 2)
        {
            const auto& a = m_samples[0];
            const auto& b = m_samples[1];

            // Float inputs can span more than float's range after subtraction.
            const double dx = static_cast<double>(b.position.x) - a.position.x;
            const double dy = static_cast<double>(b.position.y) - a.position.y;
            const double lenSq = dx * dx + dy * dy;

            float t = 0.5f;
            if (lenSq > 0.0001f)
            {
                const double projection = ((static_cast<double>(paramX) - a.position.x) * dx +
                                           (static_cast<double>(paramY) - a.position.y) * dy) /
                                          lenSq;
                t = static_cast<float>(std::clamp(projection, 0.0, 1.0));
            }

            if (t > 0.001f)
            {
                WeightedAnimation wb;
                wb.animationName = b.animationName;
                wb.weight = t;
                wb.playbackSpeed = b.playbackSpeed;
                result.animations.push_back(std::move(wb));
            }

            if ((1.0f - t) > 0.001f)
            {
                WeightedAnimation wa;
                wa.animationName = a.animationName;
                wa.weight = 1.0f - t;
                wa.playbackSpeed = a.playbackSpeed;
                result.animations.push_back(std::move(wa));
            }

            if (NormalizeWeights(result.animations) <= kMinBlendSpaceWeightSum)
            {
                return makeFallbackResult();
            }
            return result;
        }

        // Ensure triangulation is current
        if (m_dirty)
        {
            Retriangulate();
        }

        // Collinear / 1D fallback when no non-degenerate 2D triangles exist
        if (m_triangles.empty())
        {
            // Find the farthest pair of samples to define the 1D line axis
            size_t endA = 0;
            size_t endB = 0;
            double maxDistSq = -1.0;
            for (size_t i = 0; i < m_samples.size(); ++i)
            {
                for (size_t j = i + 1; j < m_samples.size(); ++j)
                {
                    const double dx = static_cast<double>(m_samples[j].position.x) - m_samples[i].position.x;
                    const double dy = static_cast<double>(m_samples[j].position.y) - m_samples[i].position.y;
                    const double d2 = dx * dx + dy * dy;
                    if (d2 > maxDistSq)
                    {
                        maxDistSq = d2;
                        endA = i;
                        endB = j;
                    }
                }
            }

            if (maxDistSq <= 1e-8f)
            {
                WeightedAnimation wa;
                wa.animationName = m_samples[0].animationName;
                wa.weight = 1.0f;
                wa.playbackSpeed = m_samples[0].playbackSpeed;
                result.animations.push_back(std::move(wa));
                return result;
            }

            const XMFLOAT2 origin = m_samples[endA].position;
            const double axisX = static_cast<double>(m_samples[endB].position.x) - origin.x;
            const double axisY = static_cast<double>(m_samples[endB].position.y) - origin.y;
            const double invLen = 1.0 / std::sqrt(maxDistSq);
            const double dirX = axisX * invLen;
            const double dirY = axisY * invLen;

            struct ProjSample
            {
                size_t idx;
                double proj;
            };
            std::vector<ProjSample> sorted;
            sorted.reserve(m_samples.size());
            for (size_t i = 0; i < m_samples.size(); ++i)
            {
                const double p = (static_cast<double>(m_samples[i].position.x) - origin.x) * dirX +
                                 (static_cast<double>(m_samples[i].position.y) - origin.y) * dirY;
                sorted.push_back({i, p});
            }
            std::sort(sorted.begin(), sorted.end(),
                      [](const ProjSample& lhs, const ProjSample& rhs) { return lhs.proj < rhs.proj; });

            const double qProj =
                (static_cast<double>(paramX) - origin.x) * dirX + (static_cast<double>(paramY) - origin.y) * dirY;
            if (qProj <= sorted.front().proj)
            {
                const auto& s = m_samples[sorted.front().idx];
                result.animations.push_back({s.animationName, 1.0f, s.playbackSpeed});
                return result;
            }
            if (qProj >= sorted.back().proj)
            {
                const auto& s = m_samples[sorted.back().idx];
                result.animations.push_back({s.animationName, 1.0f, s.playbackSpeed});
                return result;
            }

            for (size_t i = 0; i + 1 < sorted.size(); ++i)
            {
                if (qProj >= sorted[i].proj && qProj <= sorted[i + 1].proj)
                {
                    const double span = sorted[i + 1].proj - sorted[i].proj;
                    const float t = (span > 1e-6)
                                        ? static_cast<float>(std::clamp((qProj - sorted[i].proj) / span, 0.0, 1.0))
                                        : 0.0f;
                    const auto& sA = m_samples[sorted[i].idx];
                    const auto& sB = m_samples[sorted[i + 1].idx];
                    if ((1.0f - t) > 0.001f)
                    {
                        result.animations.push_back({sA.animationName, 1.0f - t, sA.playbackSpeed});
                    }
                    if (t > 0.001f)
                    {
                        result.animations.push_back({sB.animationName, t, sB.playbackSpeed});
                    }
                    if (NormalizeWeights(result.animations) <= kMinBlendSpaceWeightSum)
                    {
                        return makeFallbackResult();
                    }
                    return result;
                }
            }
        }

        // Find containing triangle
        float weights[3] = {0.0f, 0.0f, 0.0f};
        int triIdx = FindContainingTriangle(paramX, paramY, weights);

        if (triIdx >= 0)
        {
            if (static_cast<size_t>(triIdx) >= m_triangles.size())
            {
                return result;
            }

            const auto& tri = m_triangles[triIdx];
            float clampedWeights[3] = {std::max(0.0f, weights[0]), std::max(0.0f, weights[1]),
                                       std::max(0.0f, weights[2])};
            float weightSum = clampedWeights[0] + clampedWeights[1] + clampedWeights[2];
            if (weightSum > 1e-6f)
            {
                clampedWeights[0] /= weightSum;
                clampedWeights[1] /= weightSum;
                clampedWeights[2] /= weightSum;
            }

            for (int i = 0; i < 3; ++i)
            {
                if (tri.indices[i] >= m_samples.size())
                {
                    continue;
                }
                if (clampedWeights[i] > 0.001f)
                {
                    const auto& sample = m_samples[tri.indices[i]];
                    WeightedAnimation wa;
                    wa.animationName = sample.animationName;
                    wa.weight = clampedWeights[i];
                    wa.playbackSpeed = sample.playbackSpeed;
                    result.animations.push_back(std::move(wa));
                }
            }
        }
        else
        {
            // Out-of-hull query: project smoothly onto the closest convex hull boundary edge
            struct EdgeKey
            {
                uint32_t lo;
                uint32_t hi;
                bool operator==(const EdgeKey&) const = default;
            };
            std::vector<std::pair<EdgeKey, int>> edgeCounts;
            edgeCounts.reserve(m_triangles.size() * 3);

            auto addEdge = [&edgeCounts](uint32_t u, uint32_t v)
            {
                EdgeKey key{std::min(u, v), std::max(u, v)};
                for (auto& [ek, count] : edgeCounts)
                {
                    if (ek == key)
                    {
                        ++count;
                        return;
                    }
                }
                edgeCounts.push_back({key, 1});
            };

            for (const auto& tri : m_triangles)
            {
                addEdge(tri.indices[0], tri.indices[1]);
                addEdge(tri.indices[1], tri.indices[2]);
                addEdge(tri.indices[2], tri.indices[0]);
            }

            bool foundEdge = false;
            uint32_t bestA = 0;
            uint32_t bestB = 0;
            float bestT = 0.0f;
            double bestDistSq = (std::numeric_limits<double>::max)();

            for (const auto& [ek, count] : edgeCounts)
            {
                if (count != 1)
                {
                    continue;
                }
                if (ek.lo >= m_samples.size() || ek.hi >= m_samples.size())
                {
                    continue;
                }

                const auto& pA = m_samples[ek.lo].position;
                const auto& pB = m_samples[ek.hi].position;
                const double abx = static_cast<double>(pB.x) - pA.x;
                const double aby = static_cast<double>(pB.y) - pA.y;
                const double abLenSq = abx * abx + aby * aby;
                double t = 0.0;
                if (abLenSq > 1e-8f)
                {
                    t = ((static_cast<double>(paramX) - pA.x) * abx + (static_cast<double>(paramY) - pA.y) * aby) /
                        abLenSq;
                    t = std::clamp(t, 0.0, 1.0);
                }
                const double cx = pA.x + t * abx;
                const double cy = pA.y + t * aby;
                const double dx = paramX - cx;
                const double dy = paramY - cy;
                const double distSq = dx * dx + dy * dy;
                if (distSq < bestDistSq)
                {
                    bestDistSq = distSq;
                    bestA = ek.lo;
                    bestB = ek.hi;
                    bestT = static_cast<float>(t);
                    foundEdge = true;
                }
            }

            if (foundEdge)
            {
                float wA = 1.0f - bestT;
                float wB = bestT;
                if (wA > 0.001f)
                {
                    const auto& sA = m_samples[bestA];
                    result.animations.push_back({sA.animationName, wA, sA.playbackSpeed});
                }
                if (wB > 0.001f)
                {
                    const auto& sB = m_samples[bestB];
                    result.animations.push_back({sB.animationName, wB, sB.playbackSpeed});
                }
            }
            else
            {
                size_t nearest = FindNearestSample(paramX, paramY);
                WeightedAnimation wa;
                wa.animationName = m_samples[nearest].animationName;
                wa.weight = 1.0f;
                wa.playbackSpeed = m_samples[nearest].playbackSpeed;
                result.animations.push_back(std::move(wa));
            }
        }

        if (NormalizeWeights(result.animations) <= kMinBlendSpaceWeightSum)
        {
            return makeFallbackResult();
        }
        return result;
    }

    // =========================================================================
    // Triangulation (Bowyer-Watson with enforced CCW orientation)
    // =========================================================================

    void BlendSpace2D::Retriangulate() const
    {
        m_triangles.clear();
        m_dirty = false;

        size_t n = m_samples.size();
        if (n < 3)
        {
            return;
        }

        // Find bounding box of all samples
        float minX = std::numeric_limits<float>::max();
        float maxX = std::numeric_limits<float>::lowest();
        float minY = std::numeric_limits<float>::max();
        float maxY = std::numeric_limits<float>::lowest();

        for (const auto& s : m_samples)
        {
            minX = std::min(minX, s.position.x);
            maxX = std::max(maxX, s.position.x);
            minY = std::min(minY, s.position.y);
            maxY = std::max(maxY, s.position.y);
        }

        const double dx = static_cast<double>(maxX) - minX;
        const double dy = static_cast<double>(maxY) - minY;
        const double dMax = std::max({dx, dy, 1.0});
        const double midX = (static_cast<double>(minX) + maxX) * 0.5;
        const double midY = (static_cast<double>(minY) + maxY) * 0.5;

        // Detect 1D collinear / degenerate sample layouts before Bowyer-Watson
        // (Evaluate() handles empty m_triangles via exact 1D projection).
        bool hasNonCollinear = false;
        const double x0 = static_cast<double>(m_samples[0].position.x);
        const double y0 = static_cast<double>(m_samples[0].position.y);
        for (size_t i = 1; i < n && !hasNonCollinear; ++i)
        {
            double ux = static_cast<double>(m_samples[i].position.x) - x0;
            double uy = static_cast<double>(m_samples[i].position.y) - y0;
            if (ux * ux + uy * uy <= 1e-12)
            {
                continue;
            }
            for (size_t j = i + 1; j < n; ++j)
            {
                double vx = static_cast<double>(m_samples[j].position.x) - x0;
                double vy = static_cast<double>(m_samples[j].position.y) - y0;
                if (std::fabs(ux * vy - uy * vx) > 1e-6 * static_cast<double>(dMax) * static_cast<double>(dMax))
                {
                    hasNonCollinear = true;
                    break;
                }
            }
        }
        if (!hasNonCollinear)
        {
            return;
        }

        struct Point
        {
            double x, y;
        };
        std::vector<Point> points;
        points.reserve(n + 3);

        for (const auto& s : m_samples)
        {
            points.push_back({static_cast<double>(s.position.x), static_cast<double>(s.position.y)});
        }

        // Generous CCW super-triangle vertices at indices n, n+1, n+2
        const double superSpan = static_cast<double>(dMax) * 10.0;
        points.push_back({static_cast<double>(midX) - 2.0 * superSpan, static_cast<double>(midY) - superSpan});
        points.push_back({static_cast<double>(midX) + 2.0 * superSpan, static_cast<double>(midY) - superSpan});
        points.push_back({static_cast<double>(midX), static_cast<double>(midY) + 2.0 * superSpan});

        auto Orient2D = [&points](uint32_t ai, uint32_t bi, uint32_t ci) -> double
        {
            return (points[bi].x - points[ai].x) * (points[ci].y - points[ai].y) -
                   (points[bi].y - points[ai].y) * (points[ci].x - points[ai].x);
        };

        struct Tri
        {
            uint32_t a, b, c;
        };
        auto MakeCCWTri = [&Orient2D](uint32_t a, uint32_t b, uint32_t c) -> Tri
        {
            if (Orient2D(a, b, c) < 0.0)
            {
                std::swap(b, c);
            }
            return Tri{a, b, c};
        };

        std::vector<Tri> tris;
        tris.push_back(
            MakeCCWTri(static_cast<uint32_t>(n), static_cast<uint32_t>(n + 1), static_cast<uint32_t>(n + 2)));

        // Circumcircle test for strictly CCW triangles (det > 0 => inside)
        auto InCircumcircle = [&points](uint32_t ai, uint32_t bi, uint32_t ci, uint32_t pi) -> bool
        {
            const double ax = points[ai].x - points[pi].x;
            const double ay = points[ai].y - points[pi].y;
            const double bx = points[bi].x - points[pi].x;
            const double by = points[bi].y - points[pi].y;
            const double cx = points[ci].x - points[pi].x;
            const double cy = points[ci].y - points[pi].y;

            const double det = ax * (by * (cx * cx + cy * cy) - cy * (bx * bx + by * by)) -
                               ay * (bx * (cx * cx + cy * cy) - cx * (bx * bx + by * by)) +
                               (ax * ax + ay * ay) * (bx * cy - by * cx);
            return det > 1e-12;
        };

        // Insert unique sample points one at a time
        for (uint32_t i = 0; i < static_cast<uint32_t>(n); ++i)
        {
            // Skip duplicate sample coordinates to keep triangulation well-conditioned
            bool duplicate = false;
            for (uint32_t prev = 0; prev < i; ++prev)
            {
                const double ex = points[i].x - points[prev].x;
                const double ey = points[i].y - points[prev].y;
                if (ex * ex + ey * ey <= 1e-10)
                {
                    duplicate = true;
                    break;
                }
            }
            if (duplicate)
            {
                continue;
            }

            std::vector<Tri> badTriangles;
            std::vector<Tri> goodTriangles;

            for (const auto& tri : tris)
            {
                if (InCircumcircle(tri.a, tri.b, tri.c, i))
                {
                    badTriangles.push_back(tri);
                }
                else
                {
                    goodTriangles.push_back(tri);
                }
            }

            if (badTriangles.empty())
            {
                continue;
            }

            struct Edge
            {
                uint32_t a, b;
            };
            std::vector<Edge> polygon;

            for (const auto& tri : badTriangles)
            {
                Edge edges[3] = {{tri.a, tri.b}, {tri.b, tri.c}, {tri.c, tri.a}};

                for (const auto& edge : edges)
                {
                    bool shared = false;
                    for (const auto& other : badTriangles)
                    {
                        if (&other == &tri)
                        {
                            continue;
                        }

                        uint32_t ov[3] = {other.a, other.b, other.c};
                        for (int j = 0; j < 3; ++j)
                        {
                            uint32_t ea = ov[j];
                            uint32_t eb = ov[(j + 1) % 3];
                            if ((ea == edge.a && eb == edge.b) || (ea == edge.b && eb == edge.a))
                            {
                                shared = true;
                                break;
                            }
                        }
                        if (shared)
                        {
                            break;
                        }
                    }

                    if (!shared)
                    {
                        polygon.push_back(edge);
                    }
                }
            }

            // Create new strictly CCW triangles from boundary edges to the new point
            tris = std::move(goodTriangles);
            for (const auto& edge : polygon)
            {
                if (std::fabs(Orient2D(edge.a, edge.b, i)) <= 1e-12)
                {
                    continue;
                }
                tris.push_back(MakeCCWTri(edge.a, edge.b, i));
            }
        }

        // Remove triangles referencing super-triangle vertices or having zero area
        for (const auto& tri : tris)
        {
            if (tri.a >= static_cast<uint32_t>(n) || tri.b >= static_cast<uint32_t>(n) ||
                tri.c >= static_cast<uint32_t>(n))
            {
                continue;
            }
            if (Orient2D(tri.a, tri.b, tri.c) <= 1e-8)
            {
                continue;
            }

            BlendTriangle bt;
            bt.indices[0] = tri.a;
            bt.indices[1] = tri.b;
            bt.indices[2] = tri.c;
            m_triangles.push_back(bt);
        }

        SPARK_LOG_DEBUG(LogCategory::Animation, "BlendSpace '%s': triangulation complete (%zu samples, %zu triangles)",
                        m_name.c_str(), n, m_triangles.size());
    }

    // =========================================================================
    // Triangle Lookup
    // =========================================================================

    int BlendSpace2D::FindContainingTriangle(float px, float py, float outWeights[3]) const
    {
        for (size_t i = 0; i < m_triangles.size(); ++i)
        {
            const auto& tri = m_triangles[i];
            if (tri.indices[0] >= m_samples.size() || tri.indices[1] >= m_samples.size() ||
                tri.indices[2] >= m_samples.size())
            {
                continue;
            }

            const auto& a = m_samples[tri.indices[0]].position;
            const auto& b = m_samples[tri.indices[1]].position;
            const auto& c = m_samples[tri.indices[2]].position;

            float u = 0.0f;
            float v = 0.0f;
            float w = 0.0f;

            if (ComputeBarycentric(px, py, a.x, a.y, b.x, b.y, c.x, c.y, u, v, w))
            {
                outWeights[0] = u;
                outWeights[1] = v;
                outWeights[2] = w;
                return static_cast<int>(i);
            }
        }

        return -1;
    }

    size_t BlendSpace2D::FindNearestSample(float px, float py) const
    {
        size_t nearest = 0;
        double bestDist = (std::numeric_limits<double>::max)();

        for (size_t i = 0; i < m_samples.size(); ++i)
        {
            const double dx = static_cast<double>(m_samples[i].position.x) - px;
            const double dy = static_cast<double>(m_samples[i].position.y) - py;
            const double dist = dx * dx + dy * dy;
            if (dist < bestDist)
            {
                bestDist = dist;
                nearest = i;
            }
        }

        return nearest;
    }

    bool BlendSpace2D::ComputeBarycentric(float px, float py, float ax, float ay, float bx, float by, float cx,
                                          float cy, float& u, float& v, float& w)
    {
        const double v0x = static_cast<double>(bx) - ax;
        const double v0y = static_cast<double>(by) - ay;
        const double v1x = static_cast<double>(cx) - ax;
        const double v1y = static_cast<double>(cy) - ay;
        const double v2x = static_cast<double>(px) - ax;
        const double v2y = static_cast<double>(py) - ay;

        const double determinant = v0x * v1y - v0y * v1x;
        if (std::abs(determinant) < 1e-3)
        {
            return false; // Same area threshold as the previous squared determinant.
        }

        const double weightB = (v2x * v1y - v2y * v1x) / determinant;
        const double weightC = (v0x * v2y - v0y * v2x) / determinant;
        const double weightA = 1.0 - weightB - weightC;
        // Check containment in double before narrowing potentially enormous outside weights.
        constexpr double kEpsilon = -0.001f;
        if (!std::isfinite(weightA) || !std::isfinite(weightB) || !std::isfinite(weightC) || weightA < kEpsilon ||
            weightB < kEpsilon || weightC < kEpsilon)
        {
            return false;
        }
        v = static_cast<float>(weightB);
        w = static_cast<float>(weightC);
        u = static_cast<float>(weightA);
        return true;
    }

    // =========================================================================
    // BlendSpaceManager
    // =========================================================================

    BlendSpace2D& BlendSpaceManager::CreateBlendSpace(const std::string& name)
    {
        auto [it, inserted] = m_blendSpaces.emplace(name, BlendSpace2D(name));
        return it->second;
    }

    BlendSpace2D* BlendSpaceManager::GetBlendSpace(const std::string& name)
    {
        auto it = m_blendSpaces.find(name);
        if (it != m_blendSpaces.end())
        {
            return &it->second;
        }
        return nullptr;
    }

    bool BlendSpaceManager::RemoveBlendSpace(const std::string& name)
    {
        return m_blendSpaces.erase(name) > 0;
    }

} // namespace Spark::Animation
