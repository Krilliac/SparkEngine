/**
 * @file NeuralRadianceCache.cpp
 * @brief Multi-resolution hash grid + MLP radiance cache implementation
 */

#include "NeuralRadianceCache.h"
#include "CpuNeuralTraining.h"
#include "NeuralInference.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace Spark::Graphics::Neural
{

    bool NeuralRadianceCache::Initialize(const RadianceCacheConfig& config)
    {
        for (size_t axis = 0; axis < 3; ++axis)
        {
            if (!std::isfinite(config.worldMin[axis]) || !std::isfinite(config.worldMax[axis]) ||
                config.worldMin[axis] >= config.worldMax[axis])
            {
                return false;
            }
        }

        // The default grid is 8 MiB. Bound the full allocation even on 64-bit hosts.
        constexpr size_t maxGridBytes = 256u * 1024u * 1024u;
        if (!config.hashTableSize || config.hashTableSize > UINT32_MAX / kFeaturesPerEntry ||
            !std::isfinite(config.minResolution) || config.minResolution <= 0 || !std::isfinite(config.maxResolution) ||
            config.maxResolution < config.minResolution ||
            !std::isfinite(config.maxResolution / config.minResolution) || !config.mlpHiddenLayers ||
            config.mlpHiddenLayers >= kMaxNetworkLayers || !config.mlpHiddenSize ||
            config.mlpHiddenSize > kMaxNeuronsPerLayer || !std::isfinite(config.learningRate) ||
            config.learningRate < 0.0f || !std::isfinite(config.temporalBlend) || config.temporalBlend < 0.0f ||
            config.temporalBlend > 1.0f ||
            static_cast<uint64_t>(config.hashTableSize) * kFeaturesPerEntry * kHashGridLevels >
                maxGridBytes / sizeof(float))
        {
            return false;
        }
        if (m_initialized)
        {
            return true;
        }

        m_stats = {};
        m_mlpDesc.layers.clear();
        m_config = config;
        m_totalFeatureSize = kHashGridLevels * kFeaturesPerEntry;

        // Allocate hash grid storage: kHashGridLevels levels, each with tableSize * features
        uint32_t entriesPerLevel = config.hashTableSize * kFeaturesPerEntry;
        m_hashGrid.resize(kHashGridLevels);
        for (uint32_t level = 0; level < kHashGridLevels; ++level)
        {
            m_hashGrid[level].resize(entriesPerLevel, 0.0f);
        }

        // Build MLP: features + 3 (direction) → hidden → hidden → 3 (RGB)
        uint32_t mlpInputSize = m_totalFeatureSize + 3; // hash features + direction

        m_mlpDesc.name = "radiance_cache_mlp";
        m_mlpDesc.layers.push_back({mlpInputSize, config.mlpHiddenSize, ActivationType::ReLU});
        for (uint32_t i = 1; i < config.mlpHiddenLayers; ++i)
        {
            m_mlpDesc.layers.push_back({config.mlpHiddenSize, config.mlpHiddenSize, ActivationType::ReLU});
        }
        m_mlpDesc.layers.push_back({config.mlpHiddenSize, 3, ActivationType::Sigmoid});

        uint32_t totalParams = m_mlpDesc.GetTotalParameters();
        Trainer::InitializeWeightsXavier(m_mlpDesc, m_mlpWeights, 12345u);

        // Register MLP with inference engine
        auto& engine = NeuralInferenceEngine::GetInstance();
        m_mlpHandle = engine.CreateNetwork(m_mlpDesc);
        if (m_mlpHandle.IsValid() && !engine.UploadWeights(m_mlpHandle, m_mlpWeights))
        {
            engine.DestroyNetwork(m_mlpHandle);
            m_mlpHandle = {};
        }

        // Build the persistent trainer. Adam's first/second moments are kept
        // across frames so the loss curve stays smooth and the finite-diff
        // approximation is retired.
        if (!m_mlpHandle.IsValid())
        {
            m_hashGrid.clear();
            m_mlpWeights.clear();
            m_mlpDesc.layers.clear();
            return false;
        }
        m_trainer = std::make_unique<Trainer>();
        m_trainer->Initialize(m_mlpDesc);
        m_adamConfig.learningRate = config.learningRate;

        m_stats.memoryUsageBytes =
            static_cast<size_t>(kHashGridLevels) * entriesPerLevel * sizeof(float) + totalParams * sizeof(float);

        m_initialized = true;
        return true;
    }

    void NeuralRadianceCache::Shutdown()
    {
        if (!m_initialized)
        {
            return;
        }

        if (m_mlpHandle.IsValid())
        {
            auto& engine = NeuralInferenceEngine::GetInstance();
            engine.DestroyNetwork(m_mlpHandle);
            m_mlpHandle = NetworkHandle{};
        }

        m_hashGrid.clear();
        m_mlpWeights.clear();
        m_trainer.reset();
        m_mlpDesc.layers.clear();
        m_stats = {};
        m_initialized = false;
    }

    float NeuralRadianceCache::GetLevelResolution(uint32_t level) const
    {
        // Geometric progression from minResolution to maxResolution
        float t = static_cast<float>(level) / static_cast<float>(kHashGridLevels - 1);
        return m_config.minResolution * std::pow(m_config.maxResolution / m_config.minResolution, t);
    }

    std::array<NeuralRadianceCache::GridCorner, 8> NeuralRadianceCache::HashPosition(const float* position,
                                                                                     uint32_t level) const
    {
        std::array<GridCorner, 8> corners{};
        const uint32_t tableSize = m_config.hashTableSize;
        if (tableSize == 0)
        {
            return corners;
        }

        const double resolution = GetLevelResolution(level);
        uint32_t base[3];
        float fraction[3];
        for (int axis = 0; axis < 3; ++axis)
        {
            // Limit to exact integers in double, then use unsigned wrapping for the spatial hash.
            const double boundedPosition =
                std::clamp(static_cast<double>(position[axis]), static_cast<double>(m_config.worldMin[axis]),
                           static_cast<double>(m_config.worldMax[axis]));
            const double scaled = boundedPosition / resolution;
            const double coord = std::isfinite(scaled) ? std::clamp(scaled, -0x1p52, 0x1p52) : 0.0;
            const auto cell = static_cast<int64_t>(std::floor(coord));
            base[axis] = static_cast<uint32_t>(cell);
            fraction[axis] = static_cast<float>(coord - static_cast<double>(cell));
        }

        for (uint32_t i = 0; i < corners.size(); ++i)
        {
            const uint32_t x = base[0] + (i & 1);
            const uint32_t y = base[1] + ((i >> 1) & 1);
            const uint32_t z = base[2] + (i >> 2);
            const uint32_t hash = x ^ (y * 2654435761u) ^ (z * 805459861u);
            const float wx = (i & 1) ? fraction[0] : 1.f - fraction[0];
            const float wy = (i & 2) ? fraction[1] : 1.f - fraction[1];
            const float wz = (i & 4) ? fraction[2] : 1.f - fraction[2];
            corners[i] = {static_cast<size_t>(hash % tableSize) * kFeaturesPerEntry, wx * wy * wz};
        }
        return corners;
    }

    void NeuralRadianceCache::LookupFeatures(const float* position, float* features) const
    {
        std::fill_n(features, m_totalFeatureSize, 0.f);
        for (uint32_t level = 0; level < kHashGridLevels; ++level)
        {
            for (const auto& corner : HashPosition(position, level))
            {
                for (uint32_t f = 0; f < kFeaturesPerEntry; ++f)
                {
                    features[level * kFeaturesPerEntry + f] += corner.weight * m_hashGrid[level][corner.offset + f];
                }
            }
        }
    }

    void NeuralRadianceCache::BuildMLPInput(const float* position, const float* direction,
                                            std::vector<float>& mlpInput) const
    {
        mlpInput.resize(m_totalFeatureSize + 3);
        LookupFeatures(position, mlpInput.data());
        mlpInput[m_totalFeatureSize + 0] = direction[0];
        mlpInput[m_totalFeatureSize + 1] = direction[1];
        mlpInput[m_totalFeatureSize + 2] = direction[2];
    }

    void NeuralRadianceCache::QueryCPU(const float* position, const float* direction, float* outRadiance) const
    {
        if (!outRadiance)
        {
            return;
        }
        if (!m_initialized || !m_mlpHandle.IsValid() || !position || !direction ||
            !std::all_of(position, position + 3, [](float value) { return std::isfinite(value); }) ||
            !std::all_of(direction, direction + 3, [](float value) { return std::isfinite(value); }))
        {
            outRadiance[0] = outRadiance[1] = outRadiance[2] = 0.0f;
            return;
        }

        std::vector<float> mlpInput;
        BuildMLPInput(position, direction, mlpInput);

        float output[3] = {0.0f, 0.0f, 0.0f};
        auto& engine = NeuralInferenceEngine::GetInstance();
        engine.EvaluateCPU(m_mlpHandle, mlpInput.data(), output, 1);

        outRadiance[0] = output[0];
        outRadiance[1] = output[1];
        outRadiance[2] = output[2];

        m_stats.totalQueries++;
    }

    void NeuralRadianceCache::QueryBatchCPU(const float* positions, const float* directions, float* outRadiance,
                                            uint32_t batchSize) const
    {
        if (batchSize == 0 || !outRadiance || batchSize > INT32_MAX ||
            static_cast<uint64_t>(batchSize) * (kHashGridLevels * kFeaturesPerEntry + 3) >
                std::numeric_limits<size_t>::max() / sizeof(float))
        {
            return;
        }
        if (!m_initialized || !m_mlpHandle.IsValid() || !positions || !directions)
        {
            std::memset(outRadiance, 0, static_cast<size_t>(batchSize) * 3 * sizeof(float));
            return;
        }

        uint32_t mlpInputSize = m_mlpDesc.GetInputSize();

        // Bound staging memory regardless of the number of requested samples.
        constexpr uint32_t chunkSize = 4096;
        std::vector<float> batchInput(static_cast<size_t>(std::min(batchSize, chunkSize)) * mlpInputSize);
        auto& engine = NeuralInferenceEngine::GetInstance();
        for (uint32_t start = 0; start < batchSize; start += chunkSize)
        {
            const uint32_t count = std::min(batchSize - start, chunkSize);
            for (uint32_t i = 0; i < count; ++i)
            {
                float* dst = &batchInput[static_cast<size_t>(i) * mlpInputSize];
                const size_t offset = static_cast<size_t>(start + i) * 3;
                LookupFeatures(positions + offset, dst);
                for (size_t axis = 0; axis < 3; ++axis)
                {
                    const float direction = directions[offset + axis];
                    dst[m_totalFeatureSize + axis] = std::isfinite(direction) ? direction : 0.0f;
                }
            }
            engine.EvaluateCPU(m_mlpHandle, batchInput.data(), outRadiance + static_cast<size_t>(start) * 3, count);
        }

        for (uint32_t i = 0; i < batchSize; ++i)
        {
            const size_t offset = static_cast<size_t>(i) * 3;
            if (!std::all_of(positions + offset, positions + offset + 3,
                             [](float value) { return std::isfinite(value); }) ||
                !std::all_of(directions + offset, directions + offset + 3,
                             [](float value) { return std::isfinite(value); }))
            {
                std::fill_n(outRadiance + offset, 3, 0.0f);
            }
        }
        m_stats.totalQueries += batchSize;
    }

    void NeuralRadianceCache::Update(const RadianceSample* samples, uint32_t sampleCount, float /*deltaTime*/)
    {
        if (!m_initialized || sampleCount == 0 || !samples || !m_trainer)
        {
            return;
        }

        // Real-backprop update: accumulate exact analytical gradients for the
        // MLP weights + biases, and exact analytical input-gradients for the
        // hash-grid features (since they enter the MLP linearly in the input
        // layer). Replaces the previous O(totalParams * samples) finite-diff
        // path — ~100× faster for the default network size, and strictly more
        // accurate than the per-weight perturbation heuristic.
        const uint32_t mlpInputSize = m_mlpDesc.GetInputSize();
        thread_local std::vector<float> mlpInput;
        thread_local std::vector<float> inputGrad;
        mlpInput.resize(mlpInputSize);
        inputGrad.resize(mlpInputSize);

        m_trainer->ZeroGradients();
        double totalLoss = 0.0;
        uint32_t acceptedSamples = 0;

        for (uint32_t s = 0; s < sampleCount; ++s)
        {
            const auto& sample = samples[s];
            if (!std::all_of(sample.position, sample.position + 3, [](float value) { return std::isfinite(value); }) ||
                !std::all_of(sample.direction, sample.direction + 3,
                             [](float value) { return std::isfinite(value); }) ||
                !std::all_of(sample.radiance, sample.radiance + 3, [](float value) { return std::isfinite(value); }))
            {
                continue;
            }
            BuildMLPInput(sample.position, sample.direction, mlpInput);

            const float sampleLoss = m_trainer->AccumulateGradient(m_mlpWeights.data(), m_mlpDesc, mlpInput.data(),
                                                                   sample.radiance, LossType::MSE, inputGrad.data());
            if (!std::isfinite(sampleLoss))
            {
                continue;
            }
            totalLoss += sampleLoss;
            ++acceptedSamples;

            // Write hash-grid gradients back. The first m_totalFeatureSize
            // entries of inputGrad correspond to concatenated features from
            // kHashGridLevels levels; the last 3 are direction gradients
            // (ignored — direction is an external input, not a learned feature).
            const float lrFeatures = m_adamConfig.learningRate;
            for (uint32_t level = 0; level < kHashGridLevels; ++level)
            {
                for (const auto& corner : HashPosition(sample.position, level))
                {
                    for (uint32_t f = 0; f < kFeaturesPerEntry; ++f)
                    {
                        const float updated = m_hashGrid[level][corner.offset + f] -
                                              lrFeatures * corner.weight * inputGrad[level * kFeaturesPerEntry + f];
                        if (std::isfinite(updated))
                        {
                            m_hashGrid[level][corner.offset + f] = updated;
                        }
                    }
                }
            }
        }

        if (acceptedSamples == 0)
        {
            return;
        }
        // One batched Adam step on the MLP, scaled by 1/batch to keep LR
        // semantics consistent with the reference literature.
        m_trainer->StepAdam(m_mlpWeights, m_adamConfig, 1.0f / static_cast<float>(acceptedSamples));

        // Re-upload once per batch instead of once per weight-perturbation.
        auto& engine = NeuralInferenceEngine::GetInstance();
        engine.UploadWeights(m_mlpHandle, m_mlpWeights);

        m_stats.totalSamplesProcessed += acceptedSamples;
        m_stats.framesUpdated++;
        m_stats.averageTrainingLoss = static_cast<float>(totalLoss / (static_cast<double>(acceptedSamples) * 3.0));
    }

    std::string NeuralRadianceCache::Console_GetStatus() const
    {
        std::string status = "Neural Radiance Cache:\n";
        status += "  Initialized: " + std::string(m_initialized ? "YES" : "NO") + "\n";
        status += "  Hash table size: " + std::to_string(m_config.hashTableSize) + " per level\n";
        status += "  Grid levels: " + std::to_string(kHashGridLevels) + "\n";
        status += "  MLP params: " + std::to_string(m_mlpDesc.GetTotalParameters()) + "\n";
        status += "  Memory: " + std::to_string(m_stats.memoryUsageBytes / 1024) + " KB\n";
        status += "  Samples processed: " + std::to_string(m_stats.totalSamplesProcessed) + "\n";
        status += "  Queries: " + std::to_string(m_stats.totalQueries) + "\n";
        status += "  Avg loss: " + std::to_string(m_stats.averageTrainingLoss) + "\n";
        return status;
    }

} // namespace Spark::Graphics::Neural
