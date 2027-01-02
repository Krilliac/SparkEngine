/**
 * @file SubTickInput.cpp
 * @brief Implementation of sub-tick input recording and processing
 */

#include "SubTickInput.h"
#include "NetworkSequence.h"

#include "../../Utils/LogMacros.h"
#include <algorithm>
#include <cmath>

namespace Spark::Net
{

    // ========================================================================
    // RecordInput
    // ========================================================================

    void SubTickInputBuffer::RecordInput(const SubTickInputSample& sample)
    {
        // Reject invalid sort keys and payloads before consuming a sequence number.
        const auto& aim = sample.aimDirection;
        if (!std::isfinite(sample.tickFraction) || !std::isfinite(sample.timestamp) || !std::isfinite(aim.x) ||
            !std::isfinite(aim.y) || !std::isfinite(aim.z))
        {
            return;
        }
        SubTickInputSample recorded = sample;

        // Assign sequence number if not already set
        if (recorded.sequenceNumber == 0)
        {
            recorded.sequenceNumber = NextReliableSequence(m_nextSequence);
            m_nextSequence = recorded.sequenceNumber;
        }
        else if (m_nextSequence == 0 || SeqGreaterThan32(recorded.sequenceNumber, m_nextSequence))
        {
            m_nextSequence = recorded.sequenceNumber;
        }
        SPARK_LOG_TRACE(Spark::LogCategory::Network, "RecordInput: seq=%u tickFraction=%.4f bufferSize=%zu",
                        recorded.sequenceNumber, recorded.tickFraction, m_samples.size() + 1);

        // Clamp tickFraction to valid range [0, 1)
        recorded.tickFraction = std::clamp(recorded.tickFraction, 0.0f, 0.9999f);

        // Insert sorted by tickFraction to maintain temporal order within the tick.
        // Most inputs arrive in order, so search from the back for efficiency.
        auto insertPos = m_samples.begin();
        for (auto it = m_samples.rbegin(); it != m_samples.rend(); ++it)
        {
            if (it->tickFraction < recorded.tickFraction ||
                (it->tickFraction == recorded.tickFraction &&
                 !SeqGreaterThan32(it->sequenceNumber, recorded.sequenceNumber)))
            {
                insertPos = it.base();
                break;
            }
        }

        m_samples.insert(insertPos, std::move(recorded));
    }

    // ========================================================================
    // Clear
    // ========================================================================

    void SubTickInputBuffer::Clear()
    {
        if (!m_samples.empty())
        {
            SPARK_LOG_TRACE(Spark::LogCategory::Network, "SubTickInputBuffer cleared (%zu samples)", m_samples.size());
        }
        m_samples.clear();
    }

    // ========================================================================
    // GetSamples
    // ========================================================================

    const std::vector<SubTickInputSample>& SubTickInputBuffer::GetSamples() const
    {
        return m_samples;
    }

    // ========================================================================
    // ProcessInputsForTick
    // ========================================================================

    void SubTickInputBuffer::ProcessInputsForTick(
        uint32_t /*tickNumber*/, float tickDuration,
        std::function<void(const SubTickInputSample&, float exactTime)> handler) const
    {
        if (!handler || m_samples.empty() || !std::isfinite(tickDuration))
        {
            return;
        }

        SPARK_LOG_TRACE(Spark::LogCategory::Network, "ProcessInputsForTick: %zu samples, tickDuration=%.4f",
                        m_samples.size(), tickDuration);

        // Ensure tick duration is valid
        float safeDuration = std::max(tickDuration, 0.001f);

        // Process each sample in temporal order (already sorted by tickFraction).
        // Compute the exact time within the tick for each sample.
        for (const auto& sample : m_samples)
        {
            float exactTime = sample.tickFraction * safeDuration;
            handler(sample, exactTime);
        }
    }

    // ========================================================================
    // GetSampleCount
    // ========================================================================

    size_t SubTickInputBuffer::GetSampleCount() const
    {
        return m_samples.size();
    }

} // namespace Spark::Net
