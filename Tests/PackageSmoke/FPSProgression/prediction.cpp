/**
 * @file prediction.cpp
 * @brief Public-SDK movement, replay and the production FPS snapshot codec.
 */
#include <Spark/ClientPrediction.h>
#include <Spark/NetworkMessageTypes.h>
#include "Game/MultiplayerSystem.h"

#include <cmath>
#include <iostream>
#include <optional>
#include <type_traits>
#include <utility>

namespace
{
    int failures = 0;

    void Check(bool condition, const char* message)
    {
        if (!condition)
        {
            std::cerr << message << '\n';
            ++failures;
        }
    }

    bool Near(float actual, float expected)
    {
        return std::fabs(actual - expected) < 0.00001f;
    }

    void PredictionAndReplay()
    {
        Spark::ClientPrediction prediction;
        Spark::PredictedState state;
        Spark::PredictedInput input;
        input.moveDirection = {1, 0, 0};
        const auto first = prediction.RecordInput(input);
        prediction.ApplyPrediction(state, input, 0.01f);
        const auto second = prediction.RecordInput(input);
        prediction.ApplyPrediction(state, input, 0.03f);
        Check(first == 1 && second == 2 && Near(state.position.x, 0.2f), "Default movement differs");

        Spark::PredictedState authority;
        authority.lastProcessedInput = first;
        authority.position.x = 0.025f;
        prediction.Reconcile(authority, 1.0f);
        Check(prediction.GetPendingInputCount() == 1 && prediction.GetState().lastProcessedInput == second &&
                  Near(prediction.GetState().position.x, 0.175f) &&
                  Near(prediction.GetLastCorrectionMagnitude(), 0.025f),
              "Replay did not retain the pending input's original duration");
        authority.lastProcessedInput = 0;
        authority.position.x = 100;
        prediction.Reconcile(authority, 1.0f);
        Check(Near(prediction.GetState().position.x, 0.175f), "Stale acknowledgement changed state");
        authority.lastProcessedInput = second;
        authority.position.x = 0.175f;
        prediction.Reconcile(authority, 0.03f);
        Check(prediction.GetPendingInputCount() == 0 && Near(prediction.GetLastCorrectionMagnitude(), 0),
              "Acknowledged inputs were replayed");

        prediction.SetMaxPendingInputs(2);
        for (int i = 0; i < 3; ++i)
            prediction.RecordInput(input);
        Check(prediction.GetPendingInputCount() == 2, "Pending input limit changed");
    }

    void IndependentDefaultSimulator()
    {
        std::optional<Spark::ClientPrediction> copied;
        std::optional<Spark::ClientPrediction> moved;
        {
            Spark::ClientPrediction source;
            copied.emplace(source);
            moved.emplace(std::move(source));
        }
        for (auto* prediction : {&*copied, &*moved})
        {
            Spark::PredictedState state;
            Spark::PredictedInput input;
            input.moveDirection = {0, 0, 1};
            input.sprint = true;
            input.lookYaw = 0.3f;
            input.lookPitch = -0.2f;
            prediction->RecordInput(input);
            prediction->ApplyPrediction(state, input, 0.1f);
            Check(Near(state.position.z, 0.8f) && Near(state.yaw, 0.3f) && Near(state.pitch, -0.2f) &&
                      state.isSprinting,
                  "A copied or moved predictor lost its simulator");
        }

        Spark::ClientPrediction custom;
        custom.SetMovementSimulator([](Spark::PredictedState& state, const Spark::PredictedInput& input, float dt)
                                    { state.position.x += input.moveDirection.x * dt * 3; });
        Spark::PredictedState state;
        Spark::PredictedInput input;
        input.moveDirection = {2, 0, 0};
        custom.RecordInput(input);
        custom.ApplyPrediction(state, input, 0.25f);
        Check(Near(state.position.x, 1.5f), "Custom simulator was not applied");
    }

    void ProductionSnapshotCodec()
    {
        static_assert(static_cast<uint16_t>(Spark::Net::MessageType::UserDefined) == 1000);
        static_assert(static_cast<uint16_t>(SparkFPS::FPSMessageType::PlayerInput) == 1053);
        static_assert(static_cast<uint16_t>(SparkFPS::FPSMessageType::StateSnapshot) == 1058);
        SparkFPS::NetworkPlayerState original;
        original.clientId = 7;
        original.posX = 1.5f;
        original.posY = 2.0f;
        original.posZ = -3.0f;
        original.health = 85;
        original.actionFlags = SparkFPS::ActionJump | SparkFPS::ActionFire;
        original.acknowledgedInputSequence = 2;
        original.currentWeapon = 3;
        original.sequenceNumber = 9;
        const auto bytes = original.Serialize();
        const auto restored = SparkFPS::NetworkPlayerState::Deserialize(bytes.data(), bytes.size());
        Check(bytes.size() == 55 && restored.Serialize() == bytes && restored.posX == 1.5f &&
                  restored.acknowledgedInputSequence == 2,
              "FPS player snapshot layout changed");

        std::vector<uint8_t> batch;
        SparkFPS::Detail::WriteU32(batch, original.sequenceNumber);
        batch.push_back(1);
        batch.push_back(0);
        batch.insert(batch.end(), bytes.begin(), bytes.end());
        for (uint32_t score : {2u, 1u, 3u, 17u})
            SparkFPS::Detail::WriteU32(batch, score);
        uint32_t sequence = 0;
        std::vector<SparkFPS::NetworkPlayerState> states;
        std::vector<SparkFPS::PlayerScore> scores;
        Check(SparkFPS::DecodeSnapshotBatch(batch.data(), batch.size(), sequence, states, scores) && sequence == 9 &&
                  states.size() == 1 && scores.size() == 1 && scores.front().kills == 2 && scores.front().score == 17,
              "Production snapshot batch did not decode");
    }
} // namespace

int main()
{
    static_assert(std::is_nothrow_move_constructible_v<Spark::ClientPrediction>);
    static_assert(std::is_nothrow_move_assignable_v<Spark::ClientPrediction>);
    PredictionAndReplay();
    IndependentDefaultSimulator();
    ProductionSnapshotCodec();
    return failures == 0 ? 0 : 1;
}
