/**
 * @file NeuralTypes.h
 * @brief Shared types for the neural rendering subsystem
 * @author Spark Engine Team
 * @date 2026
 *
 * Defines network architecture descriptors, activation functions, handles,
 * and GPU-compatible data layouts used by NeuralInference, NeuralTexture-
 * Compressor, NeuralRadianceCache, and NeuralPostProcessing.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

namespace Spark::Graphics::Neural
{

    // =========================================================================
    // Activation functions
    // =========================================================================

    enum class ActivationType : uint8_t
    {
        ReLU,      ///< max(0, x)
        LeakyReLU, ///< x > 0 ? x : 0.01*x
        Sigmoid,   ///< 1 / (1 + exp(-x))
        Tanh,      ///< tanh(x)
        None       ///< Identity (linear output)
    };

    // =========================================================================
    // Layer descriptor
    // =========================================================================

    /** @brief Describes a single fully-connected layer in an MLP. */
    struct LayerDesc
    {
        uint32_t inputSize = 0;                           ///< Number of input neurons
        uint32_t outputSize = 0;                          ///< Number of output neurons
        ActivationType activation = ActivationType::ReLU; ///< Activation after this layer
    };

    /** @brief Maximum layers supported by a single dispatch (shader constant). */
    static constexpr uint32_t kMaxNetworkLayers = 8;

    /** @brief Maximum neurons per layer (shader shared memory constraint). */
    static constexpr uint32_t kMaxNeuronsPerLayer = 256;

    // =========================================================================
    // Network descriptor
    // =========================================================================

    /** @brief Describes a complete MLP architecture (layers + metadata). */
    struct NetworkDesc
    {
        std::string name;               ///< Debug name
        std::vector<LayerDesc> layers;  ///< Ordered list of layers
        bool useFloat16Weights = false; ///< Pack weights as float16 on GPU

        /** @brief Total number of trainable parameters (weights + biases). */
        uint32_t GetTotalParameters() const
        {
            uint64_t total = 0;
            for (const auto& layer : layers)
            {
                const uint64_t count = static_cast<uint64_t>(layer.inputSize) * layer.outputSize + layer.outputSize;
                if (count > std::numeric_limits<uint32_t>::max() - total)
                {
                    return 0;
                }
                total += count;
            }
            return static_cast<uint32_t>(total);
        }

        /** @brief Validate shader-sized, connected layers without allocating or reading weights. */
        bool IsValid() const
        {
            if (layers.empty() || layers.size() > kMaxNetworkLayers)
            {
                return false;
            }
            uint32_t previousOutput = 0;
            for (size_t i = 0; i < layers.size(); ++i)
            {
                const auto& layer = layers[i];
                if (layer.inputSize > kMaxNeuronsPerLayer || layer.outputSize == 0 ||
                    layer.outputSize > kMaxNeuronsPerLayer ||
                    static_cast<uint32_t>(layer.activation) > static_cast<uint32_t>(ActivationType::None) ||
                    (i != 0 && layer.inputSize != previousOutput))
                {
                    return false;
                }
                previousOutput = layer.outputSize;
            }
            return GetTotalParameters() != 0;
        }

        /** @brief Total weight data size in bytes (float32). */
        size_t GetWeightDataSize() const
        {
            const uint32_t count = GetTotalParameters();
            return count <= std::numeric_limits<size_t>::max() / sizeof(float)
                       ? static_cast<size_t>(count) * sizeof(float)
                       : 0;
        }

        /** @brief Input size of the first layer. */
        uint32_t GetInputSize() const { return layers.empty() ? 0 : layers.front().inputSize; }

        /** @brief Output size of the last layer. */
        uint32_t GetOutputSize() const { return layers.empty() ? 0 : layers.back().outputSize; }
    };

    // =========================================================================
    // Network handle
    // =========================================================================

    /** @brief Opaque handle to a GPU-resident neural network. */
    struct NetworkHandle
    {
        static constexpr uint32_t INVALID = ~0u;

        uint32_t id = INVALID;

        constexpr bool IsValid() const { return id != INVALID; }
        constexpr bool operator==(const NetworkHandle& other) const { return id == other.id; }
        constexpr bool operator!=(const NetworkHandle& other) const { return id != other.id; }
    };

    // =========================================================================
    // GPU constant buffer layout for neural inference shader
    // =========================================================================

    /** @brief Thread group size for neural inference compute shader. */
    static constexpr uint32_t kNeuralThreadGroupSize = 64;

    /**
     * @brief GPU constant buffer matching the HLSL cbuffer layout.
     *
     * Packed as 16-byte aligned for D3D11 constant buffer rules.
     */
    struct alignas(16) NeuralInferenceCB
    {
        uint32_t layerCount; ///< Number of layers
        uint32_t batchSize;  ///< Number of input samples
        uint32_t inputSize;  ///< First layer input dimension
        uint32_t outputSize; ///< Last layer output dimension

        uint32_t layerInputSizes[kMaxNetworkLayers];    ///< Per-layer input sizes
        uint32_t layerOutputSizes[kMaxNetworkLayers];   ///< Per-layer output sizes
        uint32_t layerActivations[kMaxNetworkLayers];   ///< Per-layer activation type
        uint32_t layerWeightOffsets[kMaxNetworkLayers]; ///< Float index into weight buffer
    };

    // HLSL uses two uint4 registers per array. Scalar arrays there would pad each element to 16 bytes.
    static_assert(offsetof(NeuralInferenceCB, layerInputSizes) == 16);
    static_assert(offsetof(NeuralInferenceCB, layerOutputSizes) == 48);
    static_assert(offsetof(NeuralInferenceCB, layerActivations) == 80);
    static_assert(offsetof(NeuralInferenceCB, layerWeightOffsets) == 112);
    static_assert(sizeof(NeuralInferenceCB) == 144);
} // namespace Spark::Graphics::Neural
