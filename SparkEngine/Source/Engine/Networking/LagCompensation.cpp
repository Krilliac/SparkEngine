/**
 * @file LagCompensation.cpp
 * @brief Server-side hit rewind implementation
 */

#include "LagCompensation.h"

#include <algorithm>
#include <cmath>

namespace Spark::Net
{

    namespace
    {

        constexpr float kEpsilon = 1e-12f;

        /// Smallest non-negative t with |o + t*d - center| == radius, or false.
        bool RaySphere(const float o[3], const float d[3], const float cx, const float cy, const float cz, float radius,
                       float& outT)
        {
            float ox = o[0] - cx, oy = o[1] - cy, oz = o[2] - cz;
            float b = 2.0f * (ox * d[0] + oy * d[1] + oz * d[2]);
            float c = ox * ox + oy * oy + oz * oz - radius * radius;
            float disc = b * b - 4.0f * c; // a == 1 for normalized dir
            if (disc < 0.0f)
            {
                return false;
            }
            float sq = std::sqrt(disc);
            float t = (-b - sq) * 0.5f;
            if (t < 0.0f)
            {
                t = (-b + sq) * 0.5f;
            }
            if (t < 0.0f)
            {
                return false;
            }
            outT = t;
            return true;
        }

        /**
         * Ray vs vertical (Y-up) capsule. pose.pos is the capsule's
         * bottom-center; see RewindPose. dir must be normalized.
         */
        bool RayVerticalCapsule(const float o[3], const float d[3], const RewindPose& pose, float& outT)
        {
            const float r = pose.radius;
            if (r <= 0.0f)
            {
                return false;
            }

            const float cx = pose.pos[0];
            const float cz = pose.pos[2];
            float ylo = pose.pos[1] + r;               // bottom cap-sphere center
            float yhi = pose.pos[1] + pose.height - r; // top cap-sphere center
            if (yhi < ylo)                             // height <= 2r: degenerate sphere
            {
                ylo = yhi = pose.pos[1] + pose.height * 0.5f;
            }

            // Origin inside the capsule -> immediate hit at t=0.
            {
                float segY = std::clamp(o[1], ylo, yhi);
                float dx = o[0] - cx, dy = o[1] - segY, dz = o[2] - cz;
                if (dx * dx + dy * dy + dz * dz < r * r)
                {
                    outT = 0.0f;
                    return true;
                }
            }

            float best = -1.0f;

            // Cylinder side (2D quadratic in XZ since the axis is vertical).
            float a = d[0] * d[0] + d[2] * d[2];
            if (a > kEpsilon)
            {
                float ox = o[0] - cx, oz = o[2] - cz;
                float b = 2.0f * (ox * d[0] + oz * d[2]);
                float c = ox * ox + oz * oz - r * r;
                float disc = b * b - 4.0f * a * c;
                if (disc >= 0.0f)
                {
                    float t = (-b - std::sqrt(disc)) / (2.0f * a);
                    if (t >= 0.0f)
                    {
                        float y = o[1] + d[1] * t;
                        if (y >= ylo && y <= yhi)
                        {
                            best = t;
                        }
                    }
                }
            }

            // Cap spheres.
            float t = 0.0f;
            if (RaySphere(o, d, cx, ylo, cz, r, t) && (best < 0.0f || t < best))
            {
                best = t;
            }
            if (RaySphere(o, d, cx, yhi, cz, r, t) && (best < 0.0f || t < best))
            {
                best = t;
            }

            if (best < 0.0f)
            {
                return false;
            }
            outT = best;
            return true;
        }

        bool NormalizeOrientation(float orientation[4])
        {
            double lengthSquared = 0.0;
            for (int i = 0; i < 4; ++i)
            {
                if (!std::isfinite(orientation[i]))
                {
                    return false;
                }
                lengthSquared += static_cast<double>(orientation[i]) * orientation[i];
            }
            if (lengthSquared < kEpsilon)
            {
                return false;
            }
            const double inverseLength = 1.0 / std::sqrt(lengthSquared);
            for (int i = 0; i < 4; ++i)
            {
                orientation[i] = static_cast<float>(orientation[i] * inverseLength);
            }
            return true;
        }

        void LerpPose(const RewindPose& a, const RewindPose& b, float t, RewindPose& out)
        {
            t = std::clamp(t, 0.0f, 1.0f);
            out.entityId = a.entityId;
            for (int i = 0; i < 3; ++i)
            {
                out.pos[i] = std::lerp(a.pos[i], b.pos[i], t);
            }
            out.radius = std::lerp(a.radius, b.radius, t);
            out.height = std::lerp(a.height, b.height, t);

            float dot = 0.0f;
            for (int i = 0; i < 4; ++i)
            {
                dot += a.orientation[i] * b.orientation[i];
            }
            const float sign = dot < 0.0f ? -1.0f : 1.0f;
            dot = std::clamp(std::abs(dot), 0.0f, 1.0f);
            float weightA = 1.0f - t;
            float weightB = t;
            if (dot < 0.9995f)
            {
                const float angle = std::acos(dot);
                const float sine = std::sin(angle);
                weightA = std::sin((1.0f - t) * angle) / sine;
                weightB = std::sin(t * angle) / sine;
            }
            for (int i = 0; i < 4; ++i)
            {
                out.orientation[i] = weightA * a.orientation[i] + weightB * sign * b.orientation[i];
            }
            NormalizeOrientation(out.orientation);
        }

    } // namespace

    // ========================================================================
    // Ring buffer
    // ========================================================================

    void LagCompensation::Configure(float windowSec, float tickHz)
    {
        m_windowSec = std::isfinite(windowSec) ? std::clamp(windowSec, 0.0f, 10.0f) : 0.25f;
        m_tickHz = std::isfinite(tickHz) ? std::clamp(tickHz, 1.0f, 1000.0f) : 60.0f;
        m_capacity = std::max<size_t>(2, static_cast<size_t>(std::ceil(m_windowSec * m_tickHz)) + 1);
        m_ring.assign(m_capacity, {});
        m_head = 0;
        m_count = 0;
    }

    void LagCompensation::Clear()
    {
        for (auto& snap : m_ring)
        {
            snap.poses.clear(); // keep allocations, drop content
        }
        m_head = 0;
        m_count = 0;
    }

    const LagCompensation::Snapshot& LagCompensation::At(size_t logicalIndex) const
    {
        return m_ring[(m_head + logicalIndex) % m_capacity];
    }

    void LagCompensation::RecordSnapshot(double serverTime, const std::vector<RewindPose>& poses)
    {
        if (!std::isfinite(serverTime) || (m_count > 0 && serverTime < At(m_count - 1).time))
        {
            return;
        }

        size_t slot;
        if (m_count > 0 && serverTime == At(m_count - 1).time)
        {
            slot = (m_head + m_count - 1) % m_capacity;
        }
        else if (m_count == m_capacity)
        {
            slot = m_head;
            m_head = (m_head + 1) % m_capacity;
        }
        else
        {
            slot = (m_head + m_count) % m_capacity;
            ++m_count;
        }
        m_ring[slot].time = serverTime;
        auto& validPoses = m_ring[slot].poses;
        validPoses.clear();
        validPoses.reserve(poses.size());
        for (const auto& pose : poses)
        {
            if (pose.entityId == 0 || !std::isfinite(pose.pos[0]) || !std::isfinite(pose.pos[1]) ||
                !std::isfinite(pose.pos[2]) || !std::isfinite(pose.radius) || !std::isfinite(pose.height) ||
                pose.radius <= 0.0f || pose.height <= 0.0f)
            {
                continue;
            }
            RewindPose normalized = pose;
            if (NormalizeOrientation(normalized.orientation))
            {
                validPoses.push_back(normalized);
            }
        }
        // Sort poses by entityId once on record so RewindRaycast merges bracketing snapshots in O(N) instead of O(N^2)
        std::sort(m_ring[slot].poses.begin(), m_ring[slot].poses.end(),
                  [](const RewindPose& lhs, const RewindPose& rhs) { return lhs.entityId < rhs.entityId; });

        // Evict snapshots that fell out of the window. Keep the last snapshot
        // at-or-before (serverTime - windowSec) so that time can still be
        // bracketed for interpolation.
        const double cutoff = serverTime - static_cast<double>(m_windowSec);
        while (m_count >= 2 && At(1).time <= cutoff)
        {
            m_head = (m_head + 1) % m_capacity;
            --m_count;
        }
    }

    bool LagCompensation::FindBracket(double rewindTime, const Snapshot*& before, const Snapshot*& after,
                                      float& alpha) const
    {
        if (m_count == 0 || !std::isfinite(rewindTime))
        {
            return false;
        }
        const double newest = At(m_count - 1).time;
        const double earliestAllowed = std::max(At(0).time, newest - static_cast<double>(m_windowSec));
        const double target = std::clamp(rewindTime, earliestAllowed, newest);
        size_t lo = 0;
        while (lo + 1 < m_count && At(lo + 1).time <= target)
        {
            ++lo;
        }
        before = &At(lo);
        after = &At(std::min(lo + 1, m_count - 1));
        const double span = after->time - before->time;
        alpha = 0.0f;
        if (span > 0.0)
        {
            // Halving finite endpoints avoids overflow for opposite extreme timestamps.
            const double fraction =
                std::isfinite(span) ? (target - before->time) / span
                                    : (target * 0.5 - before->time * 0.5) / (after->time * 0.5 - before->time * 0.5);
            alpha = static_cast<float>(std::clamp(fraction, 0.0, 1.0));
        }
        return true;
    }

    bool LagCompensation::SamplePose(uint32_t entityId, double rewindTime, RewindPose& outPose) const
    {
        const Snapshot* before;
        const Snapshot* after;
        float alpha;
        if (entityId == 0 || !FindBracket(rewindTime, before, after, alpha))
        {
            return false;
        }
        auto find = [entityId](const Snapshot& snapshot) -> const RewindPose*
        {
            auto found = std::lower_bound(snapshot.poses.begin(), snapshot.poses.end(), entityId,
                                          [](const RewindPose& pose, uint32_t id) { return pose.entityId < id; });
            return found != snapshot.poses.end() && found->entityId == entityId ? &*found : nullptr;
        };
        const auto* a = find(*before);
        const auto* b = find(*after);
        if (!a && !b)
        {
            return false;
        }
        if (a && b)
        {
            LerpPose(*a, *b, alpha, outPose);
        }
        else
        {
            outPose = a ? *a : *b;
        }
        return true;
    }

    // ========================================================================
    // Rewound raycast
    // ========================================================================

    uint32_t LagCompensation::RewindRaycast(double rewindTime, const float origin[3], const float dir[3], float maxDist,
                                            uint32_t ignoreEntity, float outHitPoint[3], float* outDist) const
    {
        if (m_count == 0 || !origin || !dir || !std::isfinite(rewindTime) || !std::isfinite(maxDist) ||
            maxDist <= 0.0f || !std::isfinite(origin[0]) || !std::isfinite(origin[1]) || !std::isfinite(origin[2]) ||
            !std::isfinite(dir[0]) || !std::isfinite(dir[1]) || !std::isfinite(dir[2]))
        {
            return 0;
        }

        const float dirLenSq = dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2];
        if (!std::isfinite(dirLenSq) || dirLenSq < kEpsilon)
        {
            return 0;
        }
        const float inverseLength = 1.0f / std::sqrt(dirLenSq);
        const float normalizedDirection[3] = {dir[0] * inverseLength, dir[1] * inverseLength, dir[2] * inverseLength};

        const Snapshot* beforeSnapshot;
        const Snapshot* afterSnapshot;
        float alpha;
        if (!FindBracket(rewindTime, beforeSnapshot, afterSnapshot, alpha))
        {
            return 0;
        }
        const Snapshot& before = *beforeSnapshot;
        const Snapshot& after = *afterSnapshot;

        uint32_t bestId = 0;
        float bestT = maxDist;

        auto testPose = [&](const RewindPose& pose)
        {
            if (pose.entityId == 0 || pose.entityId == ignoreEntity || !std::isfinite(pose.pos[0]) ||
                !std::isfinite(pose.pos[1]) || !std::isfinite(pose.pos[2]) || !std::isfinite(pose.radius) ||
                !std::isfinite(pose.height) || pose.radius <= 0.0f || pose.height <= 0.0f)
            {
                return;
            }
            float hitT = 0.0f;
            if (RayVerticalCapsule(origin, normalizedDirection, pose, hitT) && hitT <= bestT)
            {
                bestT = hitT;
                bestId = pose.entityId;
            }
        };

        if (&before == &after)
        {
            for (const RewindPose& pb : before.poses)
            {
                testPose(pb);
            }
        }
        else
        {
            // Linear O(N) two-pointer merge across entityId-sorted snapshots (zero allocations)
            size_t ib = 0;
            size_t ia = 0;
            const auto& bPoses = before.poses;
            const auto& aPoses = after.poses;
            while (ib < bPoses.size() && ia < aPoses.size())
            {
                if (bPoses[ib].entityId == aPoses[ia].entityId)
                {
                    RewindPose lerped;
                    LerpPose(bPoses[ib], aPoses[ia], alpha, lerped);
                    testPose(lerped);
                    ++ib;
                    ++ia;
                }
                else if (bPoses[ib].entityId < aPoses[ia].entityId)
                {
                    testPose(bPoses[ib]);
                    ++ib;
                }
                else
                {
                    testPose(aPoses[ia]);
                    ++ia;
                }
            }
            while (ib < bPoses.size())
            {
                testPose(bPoses[ib++]);
            }
            while (ia < aPoses.size())
            {
                testPose(aPoses[ia++]);
            }
        }

        if (bestId != 0)
        {
            if (outHitPoint)
            {
                for (int i = 0; i < 3; ++i)
                {
                    outHitPoint[i] = origin[i] + normalizedDirection[i] * bestT;
                }
            }
            if (outDist)
            {
                *outDist = bestT;
            }
        }
        return bestId;
    }

} // namespace Spark::Net
