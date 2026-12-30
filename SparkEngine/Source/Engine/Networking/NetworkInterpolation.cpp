/**
 * @file NetworkInterpolation.cpp
 * @brief Implementation of client-side network entity interpolation
 * @author Spark Engine Team
 * @date 2025
 */

#include "NetworkInterpolation.h"
#include "../../Core/Platform.h"
#include "../../Utils/Validate.h"

#ifdef SPARK_PLATFORM_WINDOWS
#include "Core/Platform.h"
#endif // SPARK_PLATFORM_WINDOWS
#include <algorithm>
#include <cmath>

using namespace DirectX;

namespace Spark::Net
{

    void NetworkInterpolationBuffer::AddSnapshot(const InterpolationSnapshot& snapshot)
    {
        SPARK_TRACE_ENTER(Spark::LogCategory::Network);
        const auto& p = snapshot.position;
        const auto& q = snapshot.rotation;
        const double lengthSq = static_cast<double>(q.x) * q.x + static_cast<double>(q.y) * q.y +
                                static_cast<double>(q.z) * q.z + static_cast<double>(q.w) * q.w;
        if (!std::isfinite(snapshot.timestamp) || !std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z) ||
            !std::isfinite(lengthSq) || lengthSq <= 0.0)
        {
            return;
        }

        // Normalize once on ingress, including endpoints returned without interpolation.
        InterpolationSnapshot normalized = snapshot;
        const double scale = 1.0 / std::sqrt(lengthSq);
        normalized.rotation = {static_cast<float>(q.x * scale), static_cast<float>(q.y * scale),
                               static_cast<float>(q.z * scale), static_cast<float>(q.w * scale)};

        // Preserve chronological order: reject stale/out-of-order UDP snapshots older than
        // the latest snapshot (or overwrite in-place when timestamps match).
        if (m_count > 0)
        {
            const size_t newestLogical = m_count - 1;
            const size_t startIndex = (m_count == MAX_SNAPSHOTS) ? m_writeIndex : 0;
            const size_t newestActual = (startIndex + newestLogical) % MAX_SNAPSHOTS;
            if (snapshot.timestamp == m_snapshots[newestActual].timestamp)
            {
                m_snapshots[newestActual] = normalized;
                return;
            }
            if (snapshot.timestamp < m_snapshots[newestActual].timestamp)
            {
                return;
            }
        }

        m_snapshots[m_writeIndex] = normalized;
        m_writeIndex = (m_writeIndex + 1) % MAX_SNAPSHOTS;
        if (m_count < MAX_SNAPSHOTS)
        {
            m_count++;
        }
    }

    InterpolationSnapshot NetworkInterpolationBuffer::Sample(float currentTime) const
    {
        if (m_count == 0)
        {
            return InterpolationSnapshot{};
        }

        if (m_count == 1)
        {
            return GetSnapshot(0);
        }

        if (!std::isfinite(currentTime))
        {
            return GetSnapshot(m_count - 1);
        }
        const float renderTime = currentTime - m_interpolationDelay;

        // Find the two snapshots bracketing renderTime
        // Snapshots are stored chronologically; GetSnapshot(0) is the oldest
        const auto& oldest = GetSnapshot(0);
        const auto& newest = GetSnapshot(m_count - 1);

        if (renderTime <= oldest.timestamp)
        {
            return oldest;
        }

        if (renderTime >= newest.timestamp)
        {
            return newest;
        }

        // Find the pair of snapshots surrounding renderTime
        for (size_t i = 0; i < m_count - 1; ++i)
        {
            const auto& a = GetSnapshot(i);
            const auto& b = GetSnapshot(i + 1);

            if (renderTime >= a.timestamp && renderTime <= b.timestamp)
            {
                // Use a wider difference for opposite finite extremes. Even very short
                // positive intervals have a meaningful midpoint.
                const double range = static_cast<double>(b.timestamp) - a.timestamp;
                if (range <= 0.0)
                {
                    return b;
                }
                const float t = static_cast<float>((static_cast<double>(renderTime) - a.timestamp) / range);
                InterpolationSnapshot result;
                result.timestamp = renderTime;
                result.position = {std::lerp(a.position.x, b.position.x, t), std::lerp(a.position.y, b.position.y, t),
                                   std::lerp(a.position.z, b.position.z, t)};

                const auto& qa = a.rotation;
                auto qb = b.rotation;
                if (qa.x * qb.x + qa.y * qb.y + qa.z * qb.z + qa.w * qb.w < 0.0f)
                {
                    qb = {-qb.x, -qb.y, -qb.z, -qb.w};
                }
                const auto rotation = XMQuaternionSlerp(XMLoadFloat4(&qa), XMLoadFloat4(&qb), t);
                XMStoreFloat4(&result.rotation, XMQuaternionNormalize(rotation));
                return result;
            }
        }

        // Fallback (should not reach here)
        return newest;
    }

    void NetworkInterpolationBuffer::SetInterpolationDelay(float seconds)
    {
        if (std::isfinite(seconds))
        {
            m_interpolationDelay = std::clamp(seconds, 0.0f, 1.0f);
        }
    }

    void NetworkInterpolationBuffer::Clear()
    {
        SPARK_LOG_INFO(Spark::LogCategory::Network, "NetworkInterpolationBuffer::Clear — resetting %zu snapshots.",
                       m_count);
        m_count = 0;
        m_writeIndex = 0;
    }

    const InterpolationSnapshot& NetworkInterpolationBuffer::GetSnapshot(size_t logicalIndex) const
    {
        // logicalIndex 0 = oldest snapshot
        // If buffer is full, oldest is at m_writeIndex; otherwise oldest is at 0
        size_t startIndex = (m_count == MAX_SNAPSHOTS) ? m_writeIndex : 0;
        size_t actualIndex = (startIndex + logicalIndex) % MAX_SNAPSHOTS;
        return m_snapshots[actualIndex];
    }

} // namespace Spark::Net
