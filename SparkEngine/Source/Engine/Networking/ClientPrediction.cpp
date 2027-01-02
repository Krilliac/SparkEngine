#include "ClientPrediction.h"
#include "NetworkSequence.h"

#include <cmath>

namespace Spark::Net
{
    bool PredictionAckWindow::TryReconcile(const PredictedState& state, float deltaTime)
    {
        const auto& p = state.position;
        const auto& v = state.velocity;
        const uint32_t ack = state.lastProcessedInput;
        const uint32_t sent = m_prediction.GetCurrentSequence();
        if (!std::isfinite(deltaTime) || deltaTime <= 0.0f || !std::isfinite(p.x) || !std::isfinite(p.y) ||
            !std::isfinite(p.z) || !std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z) ||
            !std::isfinite(state.yaw) || !std::isfinite(state.pitch))
        {
            return false;
        }

        // Zero is a valid first correction. The SDK ring uses ordinary unsigned
        // comparisons, so do not pass a correction across an ambiguous epoch.
        // Every unacknowledged input must still be present, even on the first
        // correction after the ring filled. Otherwise replay would silently skip ticks.
        if (ack > sent || sent - ack > m_prediction.GetPendingInputCount() ||
            (ack != sent && !SeqGreaterThan32(sent, ack)) ||
            (m_lastAck && (ack < *m_lastAck || !SeqGreaterThan32(ack, *m_lastAck))))
        {
            return false;
        }

        m_prediction.Reconcile(state, deltaTime);
        m_lastAck = ack;
        return true;
    }
} // namespace Spark::Net
