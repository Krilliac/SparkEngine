/**
 * @file EnvironmentQuery.h
 * @brief Environment Query System (EQS) for tactical AI positioning
 *
 * Provides a generator/test/scorer pipeline for evaluating spatial positions.
 * Agents use EQS to find cover, flanking positions, vantage points, and other
 * tactically advantageous locations.
 *
 * ## Usage
 * @code
 *   EQSQuery query;
 *   query.AddGenerator(std::make_unique<GridGenerator>(center, 15.0f, 2.0f));
 *   query.AddTest(std::make_unique<LineOfSightTest>(threatPos, false));  // prefer NOT visible
 *   query.AddTest(std::make_unique<DistanceTest>(agentPos, 5.0f, 15.0f));
 *   query.AddScorer(std::make_unique<DistanceScorer>(goalPos, 1.0f));
 *
 *   EQSResult result = query.Execute();
 *   if (result.HasValidItem())
 *       agent.MoveTo(result.GetBestItem().position);
 * @endcode
 */

#pragma once

#include "../../Core/Platform.h"
#include "../../Utils/MathUtils.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <functional>
#include <memory>
#include <limits>
#include <string>
#include <vector>

namespace Spark::AI
{

    // ============================================================================
    // EQS Item — a candidate position to evaluate
    // ============================================================================

    struct EQSItem
    {
        XMFLOAT3 position = {0.0f, 0.0f, 0.0f}; ///< Candidate world-space position to evaluate.
        float score = 0.0f;                     ///< Accumulated weighted score from all tests.
        bool filtered = false;                  ///< If true, excluded by a test
        uint32_t sourceEntityId = 0;            ///< Optional entity associated with this point

        bool HasFinitePosition() const
        {
            return std::isfinite(position.x) && std::isfinite(position.y) && std::isfinite(position.z);
        }
        bool IsValid() const { return !filtered && HasFinitePosition() && std::isfinite(score); }
    };

    // ============================================================================
    // Generators — produce candidate positions
    // ============================================================================

    /**
 * @brief Base class for EQS generators that produce candidate positions.
 * Const generation reads immutable configuration and may run on separate threads.
 * Returned vectors are caller-owned and allocate candidate storage.
 */
    class EQSGenerator
    {
      public:
        // Bound candidate work and temporary storage even when a requested
        // iteration count fits in int. A grid counts its entire bounding square.
        static constexpr int kMaxCandidates = 1 << 20;

        virtual ~EQSGenerator() = default;
        virtual std::vector<EQSItem> Generate() const = 0;
        virtual std::string GetName() const = 0;
    };

    /**
 * @brief Generates a grid of points around a center position
 */
    class GridGenerator : public EQSGenerator
    {
      public:
        GridGenerator(XMFLOAT3 center, float radius, float spacing)
            : m_center(center), m_radius(radius), m_spacing(spacing)
        {
        }

        std::vector<EQSItem> Generate() const override
        {
            std::vector<EQSItem> items;
            if (!std::isfinite(m_center.x) || !std::isfinite(m_center.y) || !std::isfinite(m_center.z) ||
                !std::isfinite(m_radius) || m_radius < 0.0f || !std::isfinite(m_spacing) || m_spacing <= 0.0f)
            {
                return items;
            }
            const double radiusSq = static_cast<double>(m_radius) * m_radius;
            const double stepCount = static_cast<double>(m_radius) / std::max(m_spacing, 0.001f);
            // Check the entire square before narrowing to a signed loop index.
            const double side = 2.0 * std::floor(stepCount) + 1.0;
            if (side * side > kMaxCandidates)
            {
                return items;
            }
            const int steps = static_cast<int>(stepCount);
            for (int x = -steps; x <= steps; ++x)
            {
                for (int z = -steps; z <= steps; ++z)
                {
                    const double px = m_center.x + static_cast<double>(x) * m_spacing;
                    const double pz = m_center.z + static_cast<double>(z) * m_spacing;
                    const double maxFloat = (std::numeric_limits<float>::max)();
                    if (std::abs(px) > maxFloat || std::abs(pz) > maxFloat)
                    {
                        continue;
                    }
                    // Rounding to world coordinates can move a boundary sample outside the disk.
                    const XMFLOAT3 position{static_cast<float>(px), m_center.y, static_cast<float>(pz)};
                    const double dx = static_cast<double>(position.x) - m_center.x;
                    const double dz = static_cast<double>(position.z) - m_center.z;
                    if (dx * dx + dz * dz <= radiusSq)
                    {
                        EQSItem item;
                        item.position = position;
                        items.push_back(item);
                    }
                }
            }
            return items;
        }

        std::string GetName() const override { return "Grid"; }

      private:
        XMFLOAT3 m_center;
        float m_radius;
        float m_spacing;
    };

    /**
 * @brief Generates points in a ring (donut) around a center position
 */
    class RingGenerator : public EQSGenerator
    {
      public:
        RingGenerator(XMFLOAT3 center, float innerRadius, float outerRadius, int numPoints)
            : m_center(center), m_innerRadius(innerRadius), m_outerRadius(outerRadius), m_numPoints(numPoints)
        {
        }

        std::vector<EQSItem> Generate() const override
        {
            std::vector<EQSItem> items;
            const float pi2 = 6.28318530718f;
            if (!std::isfinite(m_center.x) || !std::isfinite(m_center.y) || !std::isfinite(m_center.z) ||
                !std::isfinite(m_innerRadius) || !std::isfinite(m_outerRadius) || m_innerRadius < 0.0f ||
                m_outerRadius < m_innerRadius || m_numPoints <= 0 || m_numPoints > kMaxCandidates)
            {
                return items;
            }
            const double width = static_cast<double>(m_outerRadius) - m_innerRadius;
            if (width / 2.0 > static_cast<double>((std::numeric_limits<int>::max)()))
            {
                return items;
            }

            // Generate points at multiple radii within the ring. If integer division
            // gives no points per ring, avoid traversing an arbitrarily large empty loop.
            const int numRings = std::max(1, static_cast<int>(width / 2.0));
            if (numRings > m_numPoints)
            {
                return items;
            }
            int pointsPerRing = m_numPoints / numRings;

            for (int r = 0; r < numRings; ++r)
            {
                float t = numRings > 1 ? static_cast<float>(r) / static_cast<float>(numRings - 1) : 0.5f;
                const double radius = m_innerRadius + static_cast<double>(t) * width;

                for (int i = 0; i < pointsPerRing; ++i)
                {
                    float angle = pi2 * static_cast<float>(i) / static_cast<float>(pointsPerRing);
                    EQSItem item;
                    const double px = m_center.x + radius * std::cos(angle);
                    const double pz = m_center.z + radius * std::sin(angle);
                    const double maxFloat = (std::numeric_limits<float>::max)();
                    if (std::abs(px) <= maxFloat && std::abs(pz) <= maxFloat)
                    {
                        item.position = {static_cast<float>(px), m_center.y, static_cast<float>(pz)};
                        items.push_back(item);
                    }
                }
            }
            return items;
        }

        std::string GetName() const override { return "Ring"; }

      private:
        XMFLOAT3 m_center;
        float m_innerRadius;
        float m_outerRadius;
        int m_numPoints;
    };

    /**
 * @brief Generates points along a cone (arc) from agent toward a direction
 */
    class ConeGenerator : public EQSGenerator
    {
      public:
        ConeGenerator(XMFLOAT3 origin, XMFLOAT3 direction, float distance, float halfAngleDeg, int numPoints)
            : m_origin(origin), m_direction(direction), m_distance(distance),
              m_halfAngleRad(halfAngleDeg * MathUtils::DEG_TO_RAD), m_numPoints(numPoints)
        {
        }

        std::vector<EQSItem> Generate() const override
        {
            std::vector<EQSItem> items;

            if (!std::isfinite(m_origin.x) || !std::isfinite(m_origin.y) || !std::isfinite(m_origin.z) ||
                !std::isfinite(m_direction.x) || !std::isfinite(m_direction.y) || !std::isfinite(m_direction.z) ||
                !std::isfinite(m_distance) || m_distance < 0.0f || !std::isfinite(m_halfAngleRad) ||
                m_halfAngleRad < 0.0f || m_numPoints <= 0 || m_numPoints > kMaxCandidates)
            {
                return items;
            }
            // Double intermediates avoid squaring overflow for finite directions.
            const double len = std::hypot(static_cast<double>(m_direction.x), static_cast<double>(m_direction.z));
            if (len < 0.001)
            {
                return items;
            }

            float baseAngle = std::atan2(m_direction.z, m_direction.x);

            const int numDist = std::min(m_numPoints, std::max(2, m_numPoints / 4));
            const int perRing = m_numPoints / numDist;
            const int remainder = m_numPoints % numDist;
            items.reserve(static_cast<size_t>(m_numPoints));
            for (int d = 1; d <= numDist; ++d)
            {
                // Distribute leftover samples over the longer, outer arcs.
                const int numAngles = perRing + (d > numDist - remainder ? 1 : 0);
                const float dist = m_distance * (static_cast<float>(d) / static_cast<float>(numDist));
                for (int a = 0; a < numAngles; ++a)
                {
                    float t = numAngles > 1 ? static_cast<float>(a) / static_cast<float>(numAngles - 1) : 0.5f;
                    float angle = baseAngle + m_halfAngleRad * (2.0f * t - 1.0f);

                    EQSItem item;
                    const double px = m_origin.x + static_cast<double>(dist) * std::cos(angle);
                    const double pz = m_origin.z + static_cast<double>(dist) * std::sin(angle);
                    const double maxFloat = (std::numeric_limits<float>::max)();
                    if (std::abs(px) <= maxFloat && std::abs(pz) <= maxFloat)
                    {
                        item.position = {static_cast<float>(px), m_origin.y, static_cast<float>(pz)};
                        items.push_back(item);
                    }
                }
            }
            return items;
        }

        std::string GetName() const override { return "Cone"; }

      private:
        XMFLOAT3 m_origin;
        XMFLOAT3 m_direction;
        float m_distance;
        float m_halfAngleRad;
        int m_numPoints;
    };

    // ============================================================================
    // Tests — filter out invalid positions
    // ============================================================================

    /**
 * @brief Base class for EQS tests that filter candidate positions
 */
    class EQSTest
    {
      public:
        virtual ~EQSTest() = default;

        /** @return true if the item passes the test (should be kept) */
        virtual bool Test(const EQSItem& item) const = 0;
        virtual std::string GetName() const = 0;
    };

    /**
 * @brief Filters items by distance to a reference point
 */
    class DistanceTest : public EQSTest
    {
      public:
        DistanceTest(XMFLOAT3 reference, float minDist, float maxDist)
            : m_reference(reference), m_minDist(minDist), m_maxDist(maxDist)
        {
        }

        bool Test(const EQSItem& item) const override
        {
            const double dx = static_cast<double>(item.position.x) - m_reference.x;
            const double dy = static_cast<double>(item.position.y) - m_reference.y;
            const double dz = static_cast<double>(item.position.z) - m_reference.z;
            const double dist = std::sqrt(dx * dx + dy * dy + dz * dz);
            return std::isfinite(dist) && dist >= m_minDist && dist <= m_maxDist;
        }

        std::string GetName() const override { return "Distance"; }

      private:
        XMFLOAT3 m_reference;
        float m_minDist;
        float m_maxDist;
    };

    /**
 * @brief Geometric line-of-sight test (no raycasting — uses distance + direction)
 *
 * Approximates whether a point is "behind cover" relative to a threat.
 * For actual raycasting, use NavMesh::Raycast or physics raycasts.
 */
    class CoverTest : public EQSTest
    {
      public:
        /**
     * @param threatPos    Position of the threat
     * @param coverRadius  Minimum distance between item and threat's line to agent
     * @param wantCover    true = keep points IN cover, false = keep exposed points
     */
        CoverTest(XMFLOAT3 threatPos, XMFLOAT3 agentPos, float coverRadius, bool wantCover = true)
            : m_threatPos(threatPos), m_agentPos(agentPos), m_coverRadius(coverRadius), m_wantCover(wantCover)
        {
        }

        bool Test(const EQSItem& item) const override
        {
            // Check if the item is behind cover: item should be farther from the threat
            // than the agent's current position, and off to the side of the threat-agent line
            const double threatToItemX = static_cast<double>(item.position.x) - m_threatPos.x;
            const double threatToItemZ = static_cast<double>(item.position.z) - m_threatPos.z;
            const double threatToAgentX = static_cast<double>(m_agentPos.x) - m_threatPos.x;
            const double threatToAgentZ = static_cast<double>(m_agentPos.z) - m_threatPos.z;
            const double lineLen = std::sqrt(threatToAgentX * threatToAgentX + threatToAgentZ * threatToAgentZ);
            if (!std::isfinite(lineLen) || !std::isfinite(threatToItemX) || !std::isfinite(threatToItemZ) ||
                !std::isfinite(m_coverRadius) || m_coverRadius < 0.f)
            {
                return false;
            }
            if (lineLen < 0.001f)
            {
                return !m_wantCover;
            }

            const double cross = threatToItemX * threatToAgentZ - threatToItemZ * threatToAgentX;
            const double perpDist = std::abs(cross) / lineLen;

            bool isCovered = perpDist >= m_coverRadius;
            return m_wantCover ? isCovered : !isCovered;
        }

        std::string GetName() const override { return "Cover"; }

      private:
        XMFLOAT3 m_threatPos;
        XMFLOAT3 m_agentPos;
        float m_coverRadius;
        bool m_wantCover;
    };

    /**
 * @brief Custom predicate test
 */
    class PredicateTest : public EQSTest
    {
      public:
        PredicateTest(std::string name, std::function<bool(const EQSItem&)> predicate)
            : m_name(std::move(name)), m_predicate(std::move(predicate))
        {
        }

        bool Test(const EQSItem& item) const override { return m_predicate && m_predicate(item); }
        std::string GetName() const override { return m_name; }

      private:
        std::string m_name;
        std::function<bool(const EQSItem&)> m_predicate;
    };

    // ============================================================================
    // Scorers — assign weighted scores to remaining items
    // ============================================================================

    /**
 * @brief Base class for EQS scorers that assign weighted scores
 */
    class EQSScorer
    {
      public:
        virtual ~EQSScorer() = default;

        /** @return Score in [0, 1] range — higher is better */
        virtual float Score(const EQSItem& item) const = 0;
        virtual std::string GetName() const = 0;

        float GetWeight() const { return m_weight; }
        void SetWeight(float w) { m_weight = w; }

      protected:
        float m_weight = 1.0f;
    };

    /**
 * @brief Scores by distance to a reference point (closer = higher score)
 */
    class DistanceScorer : public EQSScorer
    {
      public:
        DistanceScorer(XMFLOAT3 reference, float maxDistance, bool preferCloser = true)
            : m_reference(reference), m_maxDistance(maxDistance), m_preferCloser(preferCloser)
        {
        }

        float Score(const EQSItem& item) const override
        {
            const double dx = static_cast<double>(item.position.x) - m_reference.x;
            const double dy = static_cast<double>(item.position.y) - m_reference.y;
            const double dz = static_cast<double>(item.position.z) - m_reference.z;
            const double dist = std::sqrt(dx * dx + dy * dy + dz * dz);
            if (!std::isfinite(dist) || !std::isfinite(m_maxDistance))
            {
                return 0.0f;
            }
            const float normalized =
                m_maxDistance > 0.0f ? static_cast<float>(std::min(dist / m_maxDistance, 1.0)) : 0.0f;
            return m_preferCloser ? (1.0f - normalized) : normalized;
        }

        std::string GetName() const override { return "Distance"; }

      private:
        XMFLOAT3 m_reference;
        float m_maxDistance;
        bool m_preferCloser;
    };

    /**
 * @brief Scores by dot product with a preferred direction (alignment)
 */
    class DirectionScorer : public EQSScorer
    {
      public:
        DirectionScorer(XMFLOAT3 origin, XMFLOAT3 preferredDir) : m_origin(origin), m_preferredDir(preferredDir)
        {
            // Normalize preferred direction
            const double len = std::hypot(static_cast<double>(preferredDir.x), static_cast<double>(preferredDir.y),
                                          static_cast<double>(preferredDir.z));
            if (std::isfinite(len) && len > 0.001f)
            {
                m_preferredDir = {static_cast<float>(preferredDir.x / len), static_cast<float>(preferredDir.y / len),
                                  static_cast<float>(preferredDir.z / len)};
            }
            else
            {
                m_preferredDir = {0, 0, 0};
            }
        }

        float Score(const EQSItem& item) const override
        {
            const double dx = static_cast<double>(item.position.x) - m_origin.x;
            const double dy = static_cast<double>(item.position.y) - m_origin.y;
            const double dz = static_cast<double>(item.position.z) - m_origin.z;
            const double len = std::sqrt(dx * dx + dy * dy + dz * dz);
            if (!std::isfinite(len) || len < 0.001f)
            {
                return 0.0f;
            }

            const double dot = (dx * m_preferredDir.x + dy * m_preferredDir.y + dz * m_preferredDir.z) / len;
            return static_cast<float>((std::clamp(dot, -1.0, 1.0) + 1.0) * 0.5);
        }

        std::string GetName() const override { return "Direction"; }

      private:
        XMFLOAT3 m_origin;
        XMFLOAT3 m_preferredDir;
    };

    /**
 * @brief Custom scoring function
 */
    class PredicateScorer : public EQSScorer
    {
      public:
        PredicateScorer(std::string name, float weight, std::function<float(const EQSItem&)> scoreFn)
            : m_name(std::move(name)), m_scoreFn(std::move(scoreFn))
        {
            m_weight = weight;
        }

        float Score(const EQSItem& item) const override
        {
            if (!m_scoreFn)
            {
                return std::numeric_limits<float>::quiet_NaN();
            }
            const float score = m_scoreFn(item);
            return std::isfinite(score) ? std::clamp(score, 0.0f, 1.0f) : score;
        }
        std::string GetName() const override { return m_name; }

      private:
        std::string m_name;
        std::function<float(const EQSItem&)> m_scoreFn;
    };

    // ============================================================================
    // Query Result
    // ============================================================================

    struct EQSResult
    {
        std::vector<EQSItem> items; ///< All items (including filtered)
        int totalGenerated = 0;     ///< Items generated before filtering
        int totalFiltered = 0;      ///< Items that passed all tests
        float queryTimeMs = 0.0f;   ///< Execution time

        bool HasValidItem() const
        {
            return std::any_of(items.begin(), items.end(), [](const EQSItem& i) { return i.IsValid(); });
        }

        EQSItem GetBestItem() const
        {
            EQSItem best;
            best.filtered = true;
            best.score = -1.0f;
            for (const auto& item : items)
            {
                if (item.IsValid() && (best.filtered || item.score > best.score))
                {
                    best = item;
                }
            }
            return best;
        }

        std::vector<EQSItem> GetTopItems(int count) const
        {
            std::vector<EQSItem> valid;
            if (count <= 0)
            {
                return valid;
            }
            for (const auto& item : items)
            {
                if (item.IsValid())
                {
                    valid.push_back(item);
                }
            }
            // Equal scores retain generator order, matching GetBestItem.
            std::stable_sort(valid.begin(), valid.end(),
                             [](const EQSItem& a, const EQSItem& b) { return a.score > b.score; });
            if (valid.size() > static_cast<size_t>(count))
            {
                valid.resize(static_cast<size_t>(count));
            }
            return valid;
        }
    };

    // ============================================================================
    // EQS Query — the main pipeline
    // ============================================================================

    /**
 * @brief Environment Query: generates candidates, filters, scores, and ranks
 */
    class EQSQuery
    {
      public:
        void AddGenerator(std::unique_ptr<EQSGenerator> gen) { m_generators.push_back(std::move(gen)); }

        void AddTest(std::unique_ptr<EQSTest> test) { m_tests.push_back(std::move(test)); }

        void AddScorer(std::unique_ptr<EQSScorer> scorer) { m_scorers.push_back(std::move(scorer)); }

        /**
     * @brief Execute the query pipeline: generate → test → score → sort
     */
        EQSResult Execute() const
        {
            auto startTime = std::chrono::high_resolution_clock::now();

            EQSResult result;

            // 1. Generate candidate positions
            for (const auto& gen : m_generators)
            {
                if (!gen)
                {
                    return {};
                }
                auto items = gen->Generate();
                if (items.size() > EQSGenerator::kMaxCandidates - result.items.size())
                {
                    return {};
                }
                result.items.insert(result.items.end(), items.begin(), items.end());
            }
            result.totalGenerated = static_cast<int>(result.items.size());

            // 2. Run tests — filter out invalid positions
            for (auto& item : result.items)
            {
                if (item.filtered || !item.HasFinitePosition())
                {
                    item.filtered = true;
                    continue;
                }

                for (const auto& test : m_tests)
                {
                    if (!test || !test->Test(item))
                    {
                        item.filtered = true;
                        break; // Early-out on first failed test
                    }
                }
            }

            // 3. Score remaining items
            double totalWeight = 0.0;
            for (const auto& scorer : m_scorers)
            {
                if (!scorer)
                {
                    return {};
                }
                if (std::isfinite(scorer->GetWeight()))
                {
                    totalWeight += scorer->GetWeight();
                }
            }

            for (auto& item : result.items)
            {
                if (item.filtered)
                {
                    continue;
                }

                double weightedScore = 0.0;
                for (const auto& scorer : m_scorers)
                {
                    const double weight = scorer->GetWeight();
                    if (!std::isfinite(weight) || weight == 0.0)
                    {
                        continue;
                    }
                    const float rawScore = scorer->Score(item);
                    if (!std::isfinite(rawScore))
                    {
                        item.filtered = true;
                        break;
                    }
                    weightedScore += rawScore * weight;
                }

                const double score = !item.filtered && totalWeight > 0.0 ? weightedScore / totalWeight : 0.0;
                if (std::abs(score) > (std::numeric_limits<float>::max)())
                {
                    item.filtered = true;
                    item.score = 0.0f;
                    continue;
                }
                item.score = static_cast<float>(score);
            }

            // Count filtered
            result.totalFiltered = 0;
            for (const auto& item : result.items)
            {
                if (!item.filtered)
                {
                    result.totalFiltered++;
                }
            }

            auto endTime = std::chrono::high_resolution_clock::now();
            result.queryTimeMs = std::chrono::duration<float, std::milli>(endTime - startTime).count();

            return result;
        }

      private:
        std::vector<std::unique_ptr<EQSGenerator>> m_generators;
        std::vector<std::unique_ptr<EQSTest>> m_tests;
        std::vector<std::unique_ptr<EQSScorer>> m_scorers;
    };

} // namespace Spark::AI
