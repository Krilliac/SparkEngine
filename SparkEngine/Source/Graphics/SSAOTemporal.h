/**
 * @file SSAOTemporal.h
 * @brief Temporal denoising for SSAO with history reprojection
 * @author Spark Engine Team
 * @date 2025
 *
 * Adds temporal stability to SSAO by accumulating results across frames.
 * Uses motion vectors to reproject previous frame's AO and blends with
 * current frame using a configurable blend factor. Reduces noise without
 * increasing per-frame sample count.
 *
 * @see ScreenSpaceEffects.h, TemporalEffects.h
 *
 * @note **Intentional reusable graphics utility** — Temporal variant of SSAO with frame-to-frame history reprojection.
 * Same pattern as `GTAOEffect` — one per view, owned by a future post-process stack.
 *
 */

#pragma once

#include "../Core/Platform.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace Spark::Graphics
{

    // =========================================================================
    // SSAO Temporal Settings
    // =========================================================================

    struct SSAOTemporalSettings
    {
        bool enabled = true;
        float blendFactor = 0.9f;           ///< History weight [0, 0.98]
        float motionRejectionScale = 10.0f; ///< Motion-based rejection sensitivity
        float depthRejectionScale = 100.0f; ///< Depth difference rejection sensitivity
        bool useVarianceClipping = true;    ///< Clip history to neighborhood variance
        float varianceGamma = 1.0f;         ///< Variance clip box size (1.0 = standard)

        /// Pure bounded value normalization, suitable for GPU constant uploads.
        void Sanitize() noexcept
        {
            auto bounded = [](float value, float low, float high, float fallback)
            { return std::isfinite(value) ? std::clamp(value, low, high) : fallback; };
            blendFactor = bounded(blendFactor, 0.0f, 0.98f, 0.9f);
            motionRejectionScale = bounded(motionRejectionScale, 0.0f, 1000000.0f, 10.0f);
            depthRejectionScale = bounded(depthRejectionScale, 0.0f, 1000000.0f, 100.0f);
            varianceGamma = bounded(varianceGamma, 0.0f, 100.0f, 1.0f);
        }
    };

    // =========================================================================
    // SSAO Temporal Filter
    // =========================================================================

    /**
 * @brief CPU reference implementation of temporal SSAO denoising
 *
 * GPU implementation uses the same algorithm as a compute shader.
 * Double-buffered AO textures: write to current, read from previous.
 * Render-thread confined; owns its buffers, borrows Apply inputs for the call.
 * Initialize/Resize reset storage; Apply allocates lazily once per resize; ResetHistory allocates nothing. No GPU
 * state.
 */
    class SSAOTemporalFilter
    {
      public:
        SSAOTemporalFilter() = default;
        ~SSAOTemporalFilter() = default;

        void Initialize(uint32_t width, uint32_t height)
        {
            if (width == 0 || height == 0 || width > 16384 || height > 16384)
            {
                Shutdown();
                return;
            }
            m_width = width;
            m_height = height;
            // Defer pixel storage until filtering, so metadata-only large views remain cheap.
            m_historyBuffer.clear();
            m_outputBuffer.clear();
            m_hasFrameId = false;
            m_frameMetadataValid = true;
            ResetHistory();
            m_initialized = true;
        }

        void Shutdown()
        {
            m_historyBuffer.clear();
            m_outputBuffer.clear();
            m_width = 0;
            m_height = 0;
            ResetHistory();
            m_initialized = false;
        }

        void Resize(uint32_t width, uint32_t height) { Initialize(width, height); }

        /// Render-thread only; discard all accumulated samples without allocating.
        void ResetHistory() noexcept
        {
            m_frameCount = 0;
            m_historyValid = false;
            std::fill(m_historyBuffer.begin(), m_historyBuffer.end(), 0.0f);
            std::fill(m_outputBuffer.begin(), m_outputBuffer.end(), 0.0f);
        }

        /// Render-thread frame metadata; borrows a 16-float matrix only to validate reprojection.
        /// Motion vectors still provide pixel reprojection. No allocations or retained pointers.
        bool BeginFrame(uint32_t frameId, const float* reprojectionMatrix = nullptr, bool cameraCut = false) noexcept
        {
            bool valid = true;
            if (reprojectionMatrix)
            {
                for (size_t i = 0; i < 16; ++i)
                {
                    if (!std::isfinite(reprojectionMatrix[i]))
                    {
                        valid = false;
                        break;
                    }
                }
            }
            if (cameraCut || !valid || (m_hasFrameId && frameId < m_lastFrameId))
            {
                ResetHistory();
            }
            m_frameMetadataValid = valid;
            m_lastFrameId = frameId;
            m_hasFrameId = true;
            return valid;
        }

        void NotifyCameraCut() noexcept { ResetHistory(); }
        bool HasValidHistory() const noexcept { return m_historyValid; }

        /**
         * @brief Apply temporal filtering to SSAO output
         *
         * @param currentAO    Current frame's SSAO values (single channel, [0,1])
         * @param motionX      Per-pixel motion vectors X (in pixels)
         * @param motionY      Per-pixel motion vectors Y (in pixels)
         * @param depthCurrent Current frame depth values
         * @param depthPrev    Previous frame depth values (for rejection)
         * @return Temporally filtered AO values
         */
        const float* Apply(const float* currentAO, const float* motionX, const float* motionY,
                           const float* depthCurrent, const float* depthPrev)
        {
            if (!m_initialized || !currentAO)
            {
                return currentAO;
            }
            if (!m_settings.enabled)
            {
                ResetHistory();
                return currentAO;
            }

            const size_t pixelCount = static_cast<size_t>(m_width) * m_height;
            if (m_historyBuffer.size() != pixelCount)
            {
                m_historyBuffer.assign(pixelCount, 0.0f);
                m_outputBuffer.assign(pixelCount, 0.0f);
            }
            m_settings.Sanitize();
            // Mutable settings are validated at consumption; never allow full-history lock-in.
            const float blend = m_settings.blendFactor;
            const float motionScale = m_settings.motionRejectionScale;
            const float depthScale = m_settings.depthRejectionScale;
            const float gamma = m_settings.varianceGamma;
            if (m_frameCount == UINT32_MAX)
            {
                ResetHistory();
            }
            ++m_frameCount;
            bool frameValid = m_frameMetadataValid;

            for (uint32_t y = 0; y < m_height; ++y)
            {
                for (uint32_t x = 0; x < m_width; ++x)
                {
                    uint32_t idx = y * m_width + x;
                    float currentVal = FiniteClamp(currentAO[idx], 0.0f, 1.0f, 1.0f);

                    // Reproject: find where this pixel was in the previous frame
                    float prevX = static_cast<float>(x);
                    float prevY = static_cast<float>(y);
                    if (motionX && motionY)
                    {
                        prevX -= motionX[idx];
                        prevY -= motionY[idx];
                    }

                    // Reject before any float-to-int conversion or history access.
                    const bool validReprojection = m_frameMetadataValid && std::isfinite(prevX) &&
                                                   std::isfinite(prevY) && prevX >= 0.0f && prevY >= 0.0f &&
                                                   prevX <= static_cast<float>(m_width - 1) &&
                                                   prevY <= static_cast<float>(m_height - 1);
                    if (!validReprojection || !std::isfinite(currentAO[idx]))
                    {
                        m_outputBuffer[idx] = currentVal;
                        // Ordinary off-screen disocclusion rejects only this pixel.
                        if (!std::isfinite(prevX) || !std::isfinite(prevY) || !std::isfinite(currentAO[idx]))
                        {
                            frameValid = false;
                        }
                        continue;
                    }
                    float historyVal = SampleBilinear(m_historyBuffer.data(), prevX, prevY);
                    float blendWeight = m_historyValid ? blend : 0.0f;

                    if (motionX && motionY)
                    {
                        const float motionLen = std::hypot(motionX[idx], motionY[idx]);
                        blendWeight *= std::exp(-motionLen * motionScale);
                    }
                    if (depthCurrent && depthPrev)
                    {
                        const auto px = static_cast<uint32_t>(prevX);
                        const auto py = static_cast<uint32_t>(prevY);
                        const float currentDepth = depthCurrent[idx];
                        const float previousDepth = depthPrev[py * m_width + px];
                        if (!std::isfinite(currentDepth) || !std::isfinite(previousDepth) || currentDepth < 0.0f ||
                            previousDepth < 0.0f)
                        {
                            blendWeight = 0.0f;
                            frameValid = false;
                        }
                        else
                        {
                            const double depthDiff = std::abs(static_cast<double>(currentDepth) - previousDepth);
                            blendWeight *= static_cast<float>(std::exp(-depthDiff * depthScale));
                        }
                    }

                    // Variance clipping: clip history to neighborhood statistics
                    if (m_settings.useVarianceClipping)
                    {
                        float mean = 0.0f;
                        float variance = 0.0f;
                        int count = 0;

                        // 3x3 neighborhood statistics
                        for (int dy = -1; dy <= 1; ++dy)
                        {
                            for (int dx = -1; dx <= 1; ++dx)
                            {
                                int nx = static_cast<int>(x) + dx;
                                int ny = static_cast<int>(y) + dy;
                                if (nx >= 0 && nx < static_cast<int>(m_width) && ny >= 0 &&
                                    ny < static_cast<int>(m_height))
                                {
                                    float val = FiniteClamp(currentAO[ny * m_width + nx], 0.0f, 1.0f, 1.0f);
                                    mean += val;
                                    variance += val * val;
                                    count++;
                                }
                            }
                        }

                        if (count > 0)
                        {
                            mean /= count;
                            variance = variance / count - mean * mean;
                            float stddev = std::sqrt(std::max(variance, 0.0f));

                            float clampMin = mean - gamma * stddev;
                            float clampMax = mean + gamma * stddev;
                            historyVal = std::clamp(historyVal, clampMin, clampMax);
                        }
                    }

                    // Blend current with history
                    if (!m_historyValid)
                    {
                        m_outputBuffer[idx] = currentVal; // No history on first frame
                    }
                    else
                    {
                        m_outputBuffer[idx] = std::lerp(currentVal, historyVal, blendWeight);
                    }
                }
            }

            // Swap: current output becomes next frame's history
            std::swap(m_historyBuffer, m_outputBuffer);
            m_historyValid = frameValid;

            return m_historyBuffer.data();
        }

        SSAOTemporalSettings& GetSettings() { return m_settings; }
        const SSAOTemporalSettings& GetSettings() const { return m_settings; }
        bool IsInitialized() const { return m_initialized; }

      private:
        // Pure value validation; no ownership, allocation, or thread-affine state.
        static float FiniteClamp(float value, float low, float high, float fallback) noexcept
        {
            return std::isfinite(value) ? std::clamp(value, low, high) : fallback;
        }

        float SampleBilinear(const float* buffer, float x, float y) const
        {
            x = std::clamp(x, 0.0f, static_cast<float>(m_width - 1));
            y = std::clamp(y, 0.0f, static_cast<float>(m_height - 1));

            int x0 = static_cast<int>(x);
            int y0 = static_cast<int>(y);
            int x1 = std::min(x0 + 1, static_cast<int>(m_width - 1));
            int y1 = std::min(y0 + 1, static_cast<int>(m_height - 1));

            float fx = x - x0;
            float fy = y - y0;

            float v00 = buffer[y0 * m_width + x0];
            float v10 = buffer[y0 * m_width + x1];
            float v01 = buffer[y1 * m_width + x0];
            float v11 = buffer[y1 * m_width + x1];

            return v00 * (1 - fx) * (1 - fy) + v10 * fx * (1 - fy) + v01 * (1 - fx) * fy + v11 * fx * fy;
        }

        SSAOTemporalSettings m_settings;
        std::vector<float> m_historyBuffer;
        std::vector<float> m_outputBuffer;
        uint32_t m_width = 0;
        uint32_t m_height = 0;
        uint32_t m_frameCount = 0;
        bool m_initialized = false;
        bool m_historyValid = false;
        bool m_hasFrameId = false;
        bool m_frameMetadataValid = true;
        uint32_t m_lastFrameId = 0;
    };

} // namespace Spark::Graphics
