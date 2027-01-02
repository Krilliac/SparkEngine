/**
 * @file ClientPrediction.h
 * @brief Compatibility include for the canonical public prediction implementation.
 */
#pragma once

#include <Spark/ClientPrediction.h>

#include <cstdint>
#include <optional>

namespace Spark::Net
{
    /// Game-thread ingress for one prediction stream. The caller owns the SDK
    /// predictor and must retain it for the lifetime of this window. Start a
    /// new window on reconnect. Validation adds no allocations.
    class PredictionAckWindow
    {
      public:
        explicit PredictionAckWindow(ClientPrediction& prediction) noexcept : m_prediction(prediction) {}

        /// Only accepted corrections may retire inputs or invoke the movement simulator.
        [[nodiscard]] bool TryReconcile(const PredictedState& state, float deltaTime);

      private:
        ClientPrediction& m_prediction;
        std::optional<uint32_t> m_lastAck;
    };
} // namespace Spark::Net
