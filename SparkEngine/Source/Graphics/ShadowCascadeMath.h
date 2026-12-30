#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>

namespace Spark::Graphics
{
    // Value-only CPU math: no ownership, allocation or thread affinity. All helpers
    // are reentrant and noexcept; returned vectors/bounds have ordinary value semantics.
    struct LightBasis
    {
        std::array<float, 3> right;
        std::array<float, 3> up;
        std::array<float, 3> forward;
    };

    inline std::array<float, 3> NormalizeDirection(const std::array<float, 3>& direction) noexcept
    {
        const float scale = std::max({std::abs(direction[0]), std::abs(direction[1]), std::abs(direction[2])});
        if (!std::isfinite(direction[0]) || !std::isfinite(direction[1]) || !std::isfinite(direction[2]) ||
            scale == 0.0f)
        {
            return {0.0f, -1.0f, 0.0f};
        }
        const std::array<float, 3> scaled = {direction[0] / scale, direction[1] / scale, direction[2] / scale};
        const float length = std::sqrt(scaled[0] * scaled[0] + scaled[1] * scaled[1] + scaled[2] * scaled[2]);
        return {scaled[0] / length, scaled[1] / length, scaled[2] / length};
    }

    inline LightBasis BuildLightBasis(const std::array<float, 3>& direction) noexcept
    {
        const auto forward = NormalizeDirection(direction);
        const std::array<float, 3> reference = std::abs(forward[1]) > 0.99f ? std::array<float, 3>{1.0f, 0.0f, 0.0f}
                                                                            : std::array<float, 3>{0.0f, 1.0f, 0.0f};
        const auto right = NormalizeDirection({reference[1] * forward[2] - reference[2] * forward[1],
                                               reference[2] * forward[0] - reference[0] * forward[2],
                                               reference[0] * forward[1] - reference[1] * forward[0]});
        const std::array<float, 3> up = {forward[1] * right[2] - forward[2] * right[1],
                                         forward[2] * right[0] - forward[0] * right[2],
                                         forward[0] * right[1] - forward[1] * right[0]};
        return {right, up, forward};
    }

    inline void SanitizeDepthRange(float& nearPlane, float& farPlane) noexcept
    {
        nearPlane = std::isfinite(nearPlane) && nearPlane > 0.0f ? std::clamp(nearPlane, 0.001f, 1.0e6f) : 0.1f;
        farPlane = std::isfinite(farPlane) && farPlane > nearPlane ? std::clamp(farPlane, nearPlane + 0.001f, 1.0e7f)
                                                                   : std::max(1000.0f, nearPlane + 1.0f);
        // At large distances the minimum separation must also exceed one float ULP.
        if (farPlane <= nearPlane)
        {
            farPlane = nearPlane + 1.0f;
        }
    }

    /// Recover positive view depths at the two D3D clip endpoints (also handles reversed Z).
    inline std::array<float, 2> ProjectionDepthRange(float scale, float offset) noexcept
    {
        float nearPlane = 0.1f;
        float farPlane = 1000.0f;
        if (std::isfinite(scale) && std::isfinite(offset))
        {
            // An infinite-far projection has scale 1 (standard) or 0 (reversed).
            const bool reversed = scale <= 0.0f;
            const double nearDenominator = reversed ? 1.0 - scale : -static_cast<double>(scale);
            const double farDenominator = reversed ? -static_cast<double>(scale) : 1.0 - scale;
            const double nearZ = offset / nearDenominator;
            if (nearZ > 0.0)
            {
                nearPlane = static_cast<float>(std::min(nearZ, 1.0e6));
                if (farDenominator != 0.0)
                {
                    farPlane = static_cast<float>(std::clamp(offset / farDenominator, 0.0, 1.0e7));
                }
            }
        }
        SanitizeDepthRange(nearPlane, farPlane);
        return {nearPlane, farPlane};
    }

    inline float CascadeSplit(float nearPlane, float farPlane, float fraction, float lambda) noexcept
    {
        SanitizeDepthRange(nearPlane, farPlane);
        fraction = std::isfinite(fraction) ? std::clamp(fraction, 0.0f, 1.0f) : 0.0f;
        lambda = std::isfinite(lambda) ? std::clamp(lambda, 0.0f, 1.0f) : 0.5f;
        const float logarithmic = nearPlane * std::pow(farPlane / nearPlane, fraction);
        const float uniform = nearPlane + (farPlane - nearPlane) * fraction;
        return std::clamp(lambda * (logarithmic - uniform) + uniform, nearPlane, farPlane);
    }

    struct OrthographicBounds
    {
        float minX;
        float maxX;
        float minY;
        float maxY;
    };

    // Bounds must use a fixed light-space origin: snapping in a camera-following
    // frame merely moves the unsnapped translation into the view matrix.
    inline OrthographicBounds SnapOrthographicBounds(float minX, float maxX, float minY, float maxY,
                                                     uint32_t resolution, float originX = 0.0f,
                                                     float originY = 0.0f) noexcept
    {
        if (!std::isfinite(minX) || !std::isfinite(maxX) || !std::isfinite(minY) || !std::isfinite(maxY) ||
            !std::isfinite(originX) || !std::isfinite(originY) || maxX <= minX || maxY <= minY)
        {
            return {-1.0f, 1.0f, -1.0f, 1.0f};
        }
        resolution = std::clamp(resolution, 1u, 16384u);
        if (resolution == 1)
        {
            return {-1.0f, 1.0f, -1.0f, 1.0f};
        }
        // Expand first so the snapping interval is the final projection extent
        // divided by resolution. The expansion reserves half that interval per edge.
        const double paddingScale = static_cast<double>(resolution) / (resolution - 1u);
        // Quantize extent at eight float ULPs so endpoint roundoff during camera
        // translation does not continuously rescale the projection. One extra
        // quantum keeps the quantized extent conservative after rounding.
        const auto stableExtent = [](double extent) noexcept
        {
            const double quantum = std::ldexp(1.0, std::ilogb(extent) - 20);
            return (std::round(extent / quantum) + 1.0) * quantum;
        };
        const double width = stableExtent(static_cast<double>(maxX) - minX) * paddingScale;
        const double height = stableExtent(static_cast<double>(maxY) - minY) * paddingScale;
        const double texelX = width / resolution;
        const double texelY = height / resolution;
        const double centerX =
            std::round((originX + static_cast<double>(minX) * 0.5 + static_cast<double>(maxX) * 0.5) / texelX) * texelX;
        const double centerY =
            std::round((originY + static_cast<double>(minY) * 0.5 + static_cast<double>(maxY) * 0.5) / texelY) * texelY;
        const double limit = std::numeric_limits<float>::max();
        if (centerX - width * 0.5 < -limit || centerX + width * 0.5 > limit || centerY - height * 0.5 < -limit ||
            centerY + height * 0.5 > limit)
        {
            return {-1.0f, 1.0f, -1.0f, 1.0f};
        }
        const OrthographicBounds bounds = {
            static_cast<float>(centerX - width * 0.5), static_cast<float>(centerX + width * 0.5),
            static_cast<float>(centerY - height * 0.5), static_cast<float>(centerY + height * 0.5)};
        if (bounds.maxX <= bounds.minX || bounds.maxY <= bounds.minY)
        {
            return {-1.0f, 1.0f, -1.0f, 1.0f};
        }
        return bounds;
    }
} // namespace Spark::Graphics
