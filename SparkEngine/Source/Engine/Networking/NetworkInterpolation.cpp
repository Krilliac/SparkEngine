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

using namespace DirectX;

namespace Spark::Net
{

    void NetworkInterpolationBuffer::AddSnapshot(const InterpolationSnapshot& snapshot)
    {
        SPARK_TRACE_ENTER(Spark::LogCategory::Network);
        if (!std::isfinite(snapshot.timestamp))
        {
            return;
        }

        // Preserve chronological order: reject stale/out-of-order UDP snapshots older than
        // the latest snapshot (or overwrite in-place when timestamps match).
        if (m_count > 0)
        {
            const size_t newestLogical = m_count - 1;
            const size_t startIndex = (m_count == MAX_SNAPSHOTS) ? m_writeIndex : 0;
            const size_t newestActual = (startIndex + newestLogical) % MAX_SNAPSHOTS;
            if (snapshot.timestamp == m_snapshots[newestActual].timestamp)
            {
                m_snapshots[newestActual] = snapshot;
                return;
            }
            if (snapshot.timestamp < m_snapshots[newestActual].timestamp)
            {
                return;
            }
        }

        m_snapshots[m_writeIndex] = snapshot;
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

        float renderTime = currentTime - m_interpolationDelay;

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
                float range = b.timestamp - a.timestamp;
                float t = (range > 0.0001f) ? (renderTime - a.timestamp) / range : 0.0f;

                InterpolationSnapshot result;
                result.timestamp = renderTime;

                // Lerp position
                XMVECTOR posA = XMLoadFloat3(&a.position);
                XMVECTOR posB = XMLoadFloat3(&b.position);
                XMStoreFloat3(&result.position, XMVectorLerp(posA, posB, t));

                // Slerp rotation (normalize endpoints against network quantization drift)
                XMVECTOR rotA = XMQuaternionNormalize(XMLoadFloat4(&a.rotation));
                XMVECTOR rotB = XMQuaternionNormalize(XMLoadFloat4(&b.rotation));
                XMStoreFloat4(&result.rotation, XMQuaternionNormalize(XMQuaternionSlerp(rotA, rotB, t)));

                return result;
            }
        }

        // Fallback (should not reach here)
        return newest;
    }

    void NetworkInterpolationBuffer::SetInterpolationDelay(float seconds)
    {
        m_interpolationDelay = std::clamp(seconds, 0.0f, 1.0f);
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
