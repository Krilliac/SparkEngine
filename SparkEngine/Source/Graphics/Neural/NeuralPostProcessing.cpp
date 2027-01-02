/**
 * @file NeuralPostProcessing.cpp
 * @brief Neural denoiser and super-resolution implementation (CPU paths)
 */

#include "NeuralPostProcessing.h"
#include "NeuralInference.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

namespace Spark::Graphics::Neural
{

    // =========================================================================
    // Neural Denoiser
    // =========================================================================

    bool NeuralDenoiser::Initialize(const DenoiserSettings& settings)
    {
        m_settings = settings;

        // Build denoiser MLP architecture
        // Input: 2 (patch pos) + 3 (color) + optional 3 (albedo) + optional 3 (normal)
        uint32_t inputSize = 5; // pos(2) + color(3)
        if (settings.useAlbedoGuide)
        {
            inputSize += 3;
        }
        if (settings.useNormalGuide)
        {
            inputSize += 3;
        }

        m_networkDesc.name = "neural_denoiser";
        m_networkDesc.layers.push_back({inputSize, 64, ActivationType::ReLU});
        m_networkDesc.layers.push_back({64, 64, ActivationType::ReLU});
        m_networkDesc.layers.push_back({64, 3, ActivationType::Sigmoid});

        m_initialized = true;
        return true;
    }

    void NeuralDenoiser::Shutdown()
    {
        if (m_mlpHandle.IsValid())
        {
            auto& engine = NeuralInferenceEngine::GetInstance();
            engine.DestroyNetwork(m_mlpHandle);
            m_mlpHandle = NetworkHandle{};
        }
        m_output.clear();
        m_initialized = false;
    }

    bool NeuralDenoiser::SetColorInput(const DenoiserBuffer& color)
    {
        m_colorInput = color;
        return true;
    }

    bool NeuralDenoiser::SetAlbedoGuide(const DenoiserBuffer& albedo)
    {
        m_albedoInput = albedo;
        return true;
    }

    bool NeuralDenoiser::SetNormalGuide(const DenoiserBuffer& normal)
    {
        m_normalInput = normal;
        return true;
    }

    bool NeuralDenoiser::LoadWeights(const std::vector<float>& weights)
    {
        if (!m_initialized)
        {
            return false;
        }

        auto& engine = NeuralInferenceEngine::GetInstance();

        if (m_mlpHandle.IsValid())
        {
            engine.DestroyNetwork(m_mlpHandle);
        }

        m_mlpHandle = engine.CreateNetwork(m_networkDesc);
        if (!m_mlpHandle.IsValid())
        {
            return false;
        }

        return engine.UploadWeights(m_mlpHandle, weights);
    }

    void NeuralDenoiser::DenoisePatch(const float* colorPatch, const float* albedoPatch, const float* normalPatch,
                                      float* outputPatch)
    {
        auto& engine = NeuralInferenceEngine::GetInstance();
        uint32_t inputSize = m_networkDesc.GetInputSize();
        constexpr uint32_t patchPixels = kDenoisePatchSize * kDenoisePatchSize;

        // Build all pixel inputs into a single contiguous batch buffer
        std::vector<float> batchInput(static_cast<size_t>(patchPixels) * inputSize);

        for (uint32_t py = 0; py < kDenoisePatchSize; ++py)
        {
            for (uint32_t px = 0; px < kDenoisePatchSize; ++px)
            {
                uint32_t pixelIdx = py * kDenoisePatchSize + px;
                float* dst = &batchInput[static_cast<size_t>(pixelIdx) * inputSize];
                uint32_t offset = 0;

                // Patch position
                dst[offset++] = static_cast<float>(px) / static_cast<float>(kDenoisePatchSize);
                dst[offset++] = static_cast<float>(py) / static_cast<float>(kDenoisePatchSize);

                // Noisy color
                dst[offset++] = colorPatch[pixelIdx * 3 + 0];
                dst[offset++] = colorPatch[pixelIdx * 3 + 1];
                dst[offset++] = colorPatch[pixelIdx * 3 + 2];

                // Optional guides
                if (m_settings.useAlbedoGuide && albedoPatch)
                {
                    dst[offset++] = albedoPatch[pixelIdx * 3 + 0];
                    dst[offset++] = albedoPatch[pixelIdx * 3 + 1];
                    dst[offset++] = albedoPatch[pixelIdx * 3 + 2];
                }
                if (m_settings.useNormalGuide && normalPatch)
                {
                    dst[offset++] = normalPatch[pixelIdx * 3 + 0];
                    dst[offset++] = normalPatch[pixelIdx * 3 + 1];
                    dst[offset++] = normalPatch[pixelIdx * 3 + 2];
                }
            }
        }

        // Single batched inference call for all pixels in the patch
        engine.EvaluateCPU(m_mlpHandle, batchInput.data(), outputPatch, patchPixels);
    }

    bool NeuralDenoiser::Execute()
    {
        if (!m_initialized || !m_colorInput.data)
        {
            return false;
        }

        auto startTime = std::chrono::steady_clock::now();

        uint32_t w = m_colorInput.width;
        uint32_t h = m_colorInput.height;
        const auto validBuffer = [w, h](const DenoiserBuffer& buf)
        {
            const uint64_t rowBytes = static_cast<uint64_t>(w) * buf.channels * sizeof(float);
            const uint64_t stride = buf.rowStride ? buf.rowStride : rowBytes;
            if (buf.width != w || buf.height != h || (buf.channels != 3 && buf.channels != 4) || stride < rowBytes ||
                stride % sizeof(float) != 0 || stride > SIZE_MAX / h)
            {
                return false;
            }
            const uint64_t requiredBytes = stride * (h - 1) + rowBytes;
            return buf.sizeBytes == 0 || requiredBytes <= buf.sizeBytes;
        };
        const bool useAlbedo = m_settings.useAlbedoGuide && m_albedoInput.data;
        const bool useNormal = m_settings.useNormalGuide && m_normalInput.data;
        if (!w || !h || !validBuffer(m_colorInput) || (useAlbedo && !validBuffer(m_albedoInput)) ||
            (useNormal && !validBuffer(m_normalInput)) || static_cast<uint64_t>(w) * h > m_output.max_size() / 3)
        {
            return false;
        }

        const auto pixel = [](const DenoiserBuffer& buf, size_t x, size_t y)
        {
            const size_t stride =
                buf.rowStride ? buf.rowStride / sizeof(float) : static_cast<size_t>(buf.width) * buf.channels;
            return buf.data + y * stride + x * buf.channels;
        };
        m_output.resize(static_cast<size_t>(w) * h * 3);
        if (!m_mlpHandle.IsValid())
        {
            for (size_t y = 0; y < h; ++y)
            {
                for (size_t x = 0; x < w; ++x)
                {
                    std::copy_n(pixel(m_colorInput, x, y), 3, &m_output[(y * w + x) * 3]);
                }
            }
            return true;
        }

        uint32_t patchSize = kDenoisePatchSize;
        uint32_t patchesX = 1 + (w - 1) / patchSize;
        uint32_t patchesY = 1 + (h - 1) / patchSize;

        uint32_t patchPixels = patchSize * patchSize;
        std::vector<float> colorPatch(static_cast<size_t>(patchPixels) * 3);
        std::vector<float> albedoPatch(static_cast<size_t>(patchPixels) * 3);
        std::vector<float> normalPatch(static_cast<size_t>(patchPixels) * 3);
        std::vector<float> outputPatch(static_cast<size_t>(patchPixels) * 3);

        for (uint32_t py = 0; py < patchesY; ++py)
        {
            for (uint32_t px = 0; px < patchesX; ++px)
            {
                // Extract patch data
                for (uint32_t dy = 0; dy < patchSize; ++dy)
                {
                    for (uint32_t dx = 0; dx < patchSize; ++dx)
                    {
                        uint32_t sx = std::min(px * patchSize + dx, w - 1);
                        uint32_t sy = std::min(py * patchSize + dy, h - 1);
                        const size_t dstIdx = (static_cast<size_t>(dy) * patchSize + dx) * 3;
                        std::copy_n(pixel(m_colorInput, sx, sy), 3, &colorPatch[dstIdx]);
                        if (useAlbedo)
                        {
                            std::copy_n(pixel(m_albedoInput, sx, sy), 3, &albedoPatch[dstIdx]);
                        }
                        if (useNormal)
                        {
                            std::copy_n(pixel(m_normalInput, sx, sy), 3, &normalPatch[dstIdx]);
                        }
                    }
                }

                DenoisePatch(colorPatch.data(), albedoPatch.data(), normalPatch.data(), outputPatch.data());

                // Write back to output
                for (uint32_t dy = 0; dy < patchSize; ++dy)
                {
                    for (uint32_t dx = 0; dx < patchSize; ++dx)
                    {
                        uint32_t dstX = px * patchSize + dx;
                        uint32_t dstY = py * patchSize + dy;
                        if (dstX >= w || dstY >= h)
                        {
                            continue;
                        }

                        uint32_t srcIdx = (dy * patchSize + dx) * 3;
                        size_t dstIdx = (static_cast<size_t>(dstY) * w + dstX) * 3;
                        m_output[dstIdx + 0] = outputPatch[srcIdx + 0];
                        m_output[dstIdx + 1] = outputPatch[srcIdx + 1];
                        m_output[dstIdx + 2] = outputPatch[srcIdx + 2];
                    }
                }
            }
        }

        auto endTime = std::chrono::steady_clock::now();
        m_lastTimeMs = std::chrono::duration<float, std::milli>(endTime - startTime).count();

        return true;
    }

    // =========================================================================
    // Neural Super-Resolution
    // =========================================================================

    bool NeuralSuperResolution::Initialize(const NeuralSRConfig& config)
    {
        m_config = config;

        // Input: 2 (sub-pixel pos) + 3 (center color) + optional 1 (depth) + 12 (4 neighbors * 3)
        uint32_t inputSize = 2 + 3 + 12;
        if (config.useDepthInput)
        {
            inputSize += 1;
        }

        m_networkDesc.name = "neural_sr";
        m_networkDesc.layers.push_back({inputSize, config.hiddenSize, ActivationType::ReLU});
        for (uint32_t i = 1; i < config.hiddenLayers; ++i)
        {
            m_networkDesc.layers.push_back({config.hiddenSize, config.hiddenSize, ActivationType::ReLU});
        }
        m_networkDesc.layers.push_back({config.hiddenSize, 3, ActivationType::Sigmoid});

        m_initialized = true;
        return true;
    }

    void NeuralSuperResolution::Shutdown()
    {
        if (m_mlpHandle.IsValid())
        {
            auto& engine = NeuralInferenceEngine::GetInstance();
            engine.DestroyNetwork(m_mlpHandle);
            m_mlpHandle = NetworkHandle{};
        }
        m_initialized = false;
    }

    bool NeuralSuperResolution::LoadWeights(const std::vector<float>& weights)
    {
        if (!m_initialized)
        {
            return false;
        }

        auto& engine = NeuralInferenceEngine::GetInstance();

        if (m_mlpHandle.IsValid())
        {
            engine.DestroyNetwork(m_mlpHandle);
        }

        m_mlpHandle = engine.CreateNetwork(m_networkDesc);
        if (!m_mlpHandle.IsValid())
        {
            return false;
        }

        return engine.UploadWeights(m_mlpHandle, weights);
    }

    void NeuralSuperResolution::UpscalePatch(const float* inputPatch, const float* depthPatch, float* outputPatch)
    {
        if (!m_mlpHandle.IsValid())
        {
            return;
        }

        auto& engine = NeuralInferenceEngine::GetInstance();
        uint32_t inputSize = m_networkDesc.GetInputSize();
        constexpr uint32_t outPixels = kSROutputPatchSize * kSROutputPatchSize;

        // Build all output-pixel inputs into a single contiguous batch buffer
        std::vector<float> batchInput(static_cast<size_t>(outPixels) * inputSize);

        for (uint32_t oy = 0; oy < kSROutputPatchSize; ++oy)
        {
            for (uint32_t ox = 0; ox < kSROutputPatchSize; ++ox)
            {
                uint32_t pixelIdx = oy * kSROutputPatchSize + ox;
                float* dst = &batchInput[static_cast<size_t>(pixelIdx) * inputSize];
                uint32_t offset = 0;

                // Map output pixel to input coordinate
                float u = (static_cast<float>(ox) + 0.5f) / static_cast<float>(kSROutputPatchSize);
                float v = (static_cast<float>(oy) + 0.5f) / static_cast<float>(kSROutputPatchSize);
                float inX = u * kSRInputPatchSize - 0.5f;
                float inY = v * kSRInputPatchSize - 0.5f;

                int32_t cx = std::clamp(static_cast<int32_t>(inX), 0, static_cast<int32_t>(kSRInputPatchSize - 1));
                int32_t cy = std::clamp(static_cast<int32_t>(inY), 0, static_cast<int32_t>(kSRInputPatchSize - 1));

                // Float offset of the clamped (x, y) input texel; the callers index
                // inputPatch with it directly.
                auto sampleOffset = [](int32_t x, int32_t y) -> uint32_t
                {
                    x = std::clamp(x, 0, static_cast<int32_t>(kSRInputPatchSize - 1));
                    y = std::clamp(y, 0, static_cast<int32_t>(kSRInputPatchSize - 1));
                    return (static_cast<uint32_t>(y) * kSRInputPatchSize + static_cast<uint32_t>(x)) * 3;
                };

                const float* center = inputPatch + sampleOffset(cx, cy);
                const float* left = inputPatch + sampleOffset(cx - 1, cy);
                const float* right = inputPatch + sampleOffset(cx + 1, cy);
                const float* up = inputPatch + sampleOffset(cx, cy - 1);
                const float* down = inputPatch + sampleOffset(cx, cy + 1);

                // Sub-pixel position
                dst[offset++] = static_cast<float>(ox) / static_cast<float>(kSROutputPatchSize);
                dst[offset++] = static_cast<float>(oy) / static_cast<float>(kSROutputPatchSize);

                // Center color
                dst[offset++] = center[0];
                dst[offset++] = center[1];
                dst[offset++] = center[2];

                // Optional depth
                if (m_config.useDepthInput && depthPatch)
                {
                    dst[offset++] = depthPatch[cy * kSRInputPatchSize + cx];
                }

                // Neighbor colors
                for (const float* n : {left, right, up, down})
                {
                    dst[offset++] = n[0];
                    dst[offset++] = n[1];
                    dst[offset++] = n[2];
                }
            }
        }

        // Single batched inference call for all output pixels
        engine.EvaluateCPU(m_mlpHandle, batchInput.data(), outputPatch, outPixels);

        m_patchesProcessed++;
    }

    std::vector<float> NeuralSuperResolution::UpscaleCPU(const float* input, const float* depth, uint32_t width,
                                                         uint32_t height)
    {
        if (!m_initialized || !m_mlpHandle.IsValid() || !input)
        {
            return {};
        }

        uint32_t outW = width * kSRScaleFactor;
        uint32_t outH = height * kSRScaleFactor;
        std::vector<float> result(static_cast<size_t>(outW) * outH * 3, 0.0f);

        uint32_t patchesX = (width + kSRInputPatchSize - 1) / kSRInputPatchSize;
        uint32_t patchesY = (height + kSRInputPatchSize - 1) / kSRInputPatchSize;

        uint32_t inPatchPixels = kSRInputPatchSize * kSRInputPatchSize;
        uint32_t outPatchPixels = kSROutputPatchSize * kSROutputPatchSize;

        std::vector<float> inputPatch(static_cast<size_t>(inPatchPixels) * 3);
        std::vector<float> depthPatch(inPatchPixels);
        std::vector<float> outputPatch(static_cast<size_t>(outPatchPixels) * 3);

        for (uint32_t py = 0; py < patchesY; ++py)
        {
            for (uint32_t px = 0; px < patchesX; ++px)
            {
                // Extract input patch
                for (uint32_t dy = 0; dy < kSRInputPatchSize; ++dy)
                {
                    for (uint32_t dx = 0; dx < kSRInputPatchSize; ++dx)
                    {
                        uint32_t sx = std::min(px * kSRInputPatchSize + dx, width - 1);
                        uint32_t sy = std::min(py * kSRInputPatchSize + dy, height - 1);
                        uint32_t srcIdx = (sy * width + sx) * 3;
                        uint32_t dstIdx = (dy * kSRInputPatchSize + dx) * 3;

                        inputPatch[dstIdx + 0] = input[srcIdx + 0];
                        inputPatch[dstIdx + 1] = input[srcIdx + 1];
                        inputPatch[dstIdx + 2] = input[srcIdx + 2];

                        if (depth)
                        {
                            depthPatch[dy * kSRInputPatchSize + dx] = depth[sy * width + sx];
                        }
                    }
                }

                UpscalePatch(inputPatch.data(), depth ? depthPatch.data() : nullptr, outputPatch.data());

                // Write output patch
                for (uint32_t dy = 0; dy < kSROutputPatchSize; ++dy)
                {
                    for (uint32_t dx = 0; dx < kSROutputPatchSize; ++dx)
                    {
                        uint32_t dstX = px * kSROutputPatchSize + dx;
                        uint32_t dstY = py * kSROutputPatchSize + dy;
                        if (dstX >= outW || dstY >= outH)
                        {
                            continue;
                        }

                        uint32_t srcIdx = (dy * kSROutputPatchSize + dx) * 3;
                        uint32_t dstIdx = (dstY * outW + dstX) * 3;
                        result[dstIdx + 0] = outputPatch[srcIdx + 0];
                        result[dstIdx + 1] = outputPatch[srcIdx + 1];
                        result[dstIdx + 2] = outputPatch[srcIdx + 2];
                    }
                }
            }
        }

        return result;
    }

    std::string NeuralSuperResolution::Console_GetStatus() const
    {
        std::string status = "Neural Super-Resolution:\n";
        status += "  Initialized: " + std::string(m_initialized ? "YES" : "NO") + "\n";
        status += "  Weights loaded: " + std::string(m_mlpHandle.IsValid() ? "YES" : "NO") + "\n";
        status += "  Patches processed: " + std::to_string(m_patchesProcessed) + "\n";
        status += "  Scale factor: " + std::to_string(kSRScaleFactor) + "x\n";
        return status;
    }

} // namespace Spark::Graphics::Neural
