// Shared parameter contracts and linear-light CPU references for post-processing.
#pragma once

#include <numbers>
#include "PostProcessingTypes.h"

#include <algorithm>
#include <cmath>

namespace Spark::Graphics::PostProcessColor
{
    inline bool InRange(float x, float low, float high) noexcept
    {
        return std::isfinite(x) && x >= low && x <= high;
    }

    inline bool InRange(const XMFLOAT3& v, float low, float high) noexcept
    {
        return InRange(v.x, low, high) && InRange(v.y, low, high) && InRange(v.z, low, high);
    }

    template <typename T> inline bool Valid(const T& tone) noexcept
    {
        return tone.op >= TonemapOperator::None && tone.op < TonemapOperator::Count &&
               InRange(tone.exposure, 0.0f, 65504.0f);
    }

    inline bool Valid(const TonemappingSettings& s) noexcept
    {
        return Valid<TonemappingSettings>(s) && InRange(s.whitePoint, 0.001f, 65504.0f) &&
               InRange(s.contrast, 0.5f, 2.0f) && InRange(s.saturation, 0.0f, 2.0f);
    }

    inline bool Valid(const ColorGradingSettings& s) noexcept
    {
        return InRange(s.lift, -1, 1) && InRange(s.gamma, 0.01f, 5) && InRange(s.gain, 0, 5) &&
               InRange(s.saturation, 0, 2) && InRange(s.contrast, 0.5f, 2) && InRange(s.temperature, -1, 1) &&
               InRange(s.tint, -1, 1) && InRange(s.hueShift, -180, 180) && InRange(s.brightness, -1, 1) &&
               InRange(s.lutWeight, 0, 1);
    }

    inline bool Valid(const AutoExposureSettings& s) noexcept
    {
        return s.mode < ExposureMode::Count && InRange(s.minExposure, 0, 65504) &&
               InRange(s.maxExposure, s.minExposure, 65504) && InRange(s.targetLuminance, 0.001f, 65504) &&
               InRange(s.adaptSpeedUp, 0, 1000) && InRange(s.adaptSpeedDown, 0, 1000) &&
               InRange(s.compensationEV, -16, 16) && InRange(s.histogramMin, -32, 32) &&
               InRange(s.histogramMax, -32, 32) && s.histogramMin < s.histogramMax && InRange(s.minEV, -32, 32) &&
               InRange(s.maxEV, s.minEV, 32) && InRange(s.adaptationSpeedUp, 0, 1000) &&
               InRange(s.adaptationSpeedDown, 0, 1000) && InRange(s.targetMidGray, 0.001f, 1);
    }

    inline bool Valid(const VignetteSettings& s) noexcept
    {
        return InRange(s.radius, 0.001f, 4) && InRange(s.intensity, 0, 1) && InRange(s.smoothness, 0, 1) &&
               InRange(s.roundness, 0, 1) && InRange(s.color, 0, 1) && InRange(s.center.x, 0, 1) &&
               InRange(s.center.y, 0, 1);
    }

    inline bool Valid(const ChromaticAberrationSettings& s) noexcept
    {
        return InRange(s.intensity, 0, 3) && InRange(s.radialFalloff, 0, 2) && InRange(s.channelOffsets, -16, 16);
    }

    inline bool Valid(const FilmGrainSettings& s) noexcept
    {
        return InRange(s.intensity, 0, 1) && InRange(s.size, 0.001f, 256) && InRange(s.speed, 0, 1000) &&
               InRange(s.luminanceContribution, 0, 1);
    }

    inline bool Valid(const LightShaftSettings& s) noexcept
    {
        return InRange(s.exposure, 0, 65504) && InRange(s.density, 0, 1) && InRange(s.decay, 0, 1) &&
               InRange(s.weight, 0, 1000) && InRange(s.color, 0, 65504) && InRange(s.lightScreenPos.x, -16, 16) &&
               InRange(s.lightScreenPos.y, -16, 16) && s.sampleCount > 0 && s.sampleCount <= 64;
    }

    inline bool Valid(const BloomSettings& s) noexcept
    {
        return InRange(s.threshold, 0, 65504) && InRange(s.softThreshold, 0, 1) && InRange(s.intensity, 0, 65504) &&
               InRange(s.scatter, 0, 1) && InRange(s.radius, 0, 256) && s.iterations >= 1 && s.iterations <= 8;
    }

    template <typename T> inline bool Commit(T& edited, T& accepted) noexcept
    {
        if (!Valid(edited))
        {
            edited = accepted;
            return false;
        }
        accepted = edited;
        return true;
    }

    /// Convert an illuminant in kelvin to a signed shift in reciprocal megakelvin.
    /// One unit of the existing temperature control represents 100 mired relative to D65.
    inline float TemperatureShift(float kelvin) noexcept
    {
        if (!std::isfinite(kelvin) || kelvin <= 0.0f)
        {
            return 0.0f;
        }
        return std::clamp((1.0e6f / std::max(kelvin, 1000.0f) - 1.0e6f / 6500.0f) * 0.01f, -1.0f, 1.0f);
    }

    inline float Hdr(float x) noexcept
    {
        return std::isfinite(x) ? std::clamp(x, 0.0f, 65504.0f) : 0.0f;
    }

    inline XMFLOAT3 Saturate(const XMFLOAT3& v, float saturation) noexcept
    {
        const float luma = 0.2126f * v.x + 0.7152f * v.y + 0.0722f * v.z;
        auto channel = [=](float c) { return std::clamp(luma + saturation * (c - luma), 0.0f, 1.0f); };
        return {channel(v.x), channel(v.y), channel(v.z)};
    }

    /// Matches the pipeline's operator order. Exposure is a multiplier (1 = 0 EV).
    inline XMFLOAT3 EvaluateTonemap(XMFLOAT3 hdr, TonemappingSettings s = {}) noexcept
    {
        if (!Valid(s))
        {
            s = {};
        }
        auto expose = [&](float x) { return Hdr(Hdr(x) * s.exposure); };
        XMFLOAT3 c{expose(hdr.x), expose(hdr.y), expose(hdr.z)};
        if (s.op == TonemapOperator::AgX)
        {
            EvaluateAgXTonemap(c.x, c.y, c.z, c.x, c.y, c.z);
        }
        else if (s.op == TonemapOperator::Reinhard)
        {
            const float y = 0.2126f * c.x + 0.7152f * c.y + 0.0722f * c.z;
            const float scale = (1.0f + y / (s.whitePoint * s.whitePoint)) / (1.0f + y);
            c = {c.x * scale, c.y * scale, c.z * scale};
        }
        else
        {
            auto filmic = [](float x)
            { return (x * (0.15f * x + 0.05f) + 0.004f) / (x * (0.15f * x + 0.5f) + 0.06f) - 0.02f / 0.3f; };
            auto curve = [&](float x)
            {
                switch (s.op)
                {
                case TonemapOperator::ACES:
                    return std::clamp(x * (2.51f * x + 0.03f) / (x * (2.43f * x + 0.59f) + 0.14f), 0.0f, 1.0f);
                case TonemapOperator::Filmic:
                    return filmic(x) / std::max(filmic(s.whitePoint), 1.0e-6f);
                case TonemapOperator::Neutral:
                    return std::pow(x / (x + 1.0f), 1.0f / 1.1f);
                default:
                    return x;
                }
            };
            c = {curve(c.x), curve(c.y), curve(c.z)};
        }
        auto contrast = [&](float x) { return std::pow(std::max(x, 0.0f), s.contrast); };
        return Saturate({contrast(c.x), contrast(c.y), contrast(c.z)}, s.saturation);
    }

    /// Evaluate an SDR grade. An optional, already sampled LUT is mixed last.
    inline XMFLOAT3 EvaluateGrade(XMFLOAT3 color, ColorGradingSettings s = {}, float exposureEV = 0.0f,
                                  const XMFLOAT3* lutSample = nullptr) noexcept
    {
        if (!Valid(s))
        {
            s = {};
        }
        const float exposure = std::exp2(InRange(exposureEV, -16, 16) ? exposureEV : 0.0f);
        XMFLOAT3 c{Hdr(color.x) * exposure * (1.0f + s.temperature * 0.1f),
                   Hdr(color.y) * exposure * (1.0f - s.tint * 0.05f),
                   Hdr(color.z) * exposure * (1.0f - s.temperature * 0.1f)};
        if (std::abs(s.hueShift) > 1.0e-4f)
        {
            const float angle = s.hueShift * 0.01745329252f;
            const float a = std::cos(angle);
            const float b = std::sin(angle) * std::numbers::inv_sqrt3_v<float>;
            const float d = (1.0f - a) * (c.x + c.y + c.z) / 3.0f;
            c = {c.x * a + (c.z - c.y) * b + d, c.y * a + (c.x - c.z) * b + d, c.z * a + (c.y - c.x) * b + d};
        }
        auto grade = [&](float x, float lift, float gamma, float gain)
        {
            const float base = std::clamp((x * (1.0f - lift) + lift) * gain, 0.0f, 1.0f);
            return (std::pow(base, 1.0f / gamma) + s.brightness - 0.5f) * s.contrast + 0.5f;
        };
        c = Saturate({grade(c.x, s.lift.x, s.gamma.x, s.gain.x), grade(c.y, s.lift.y, s.gamma.y, s.gain.y),
                      grade(c.z, s.lift.z, s.gamma.z, s.gain.z)},
                     s.saturation);
        if (lutSample && InRange(*lutSample, 0, 1))
        {
            c = {std::lerp(c.x, lutSample->x, s.lutWeight), std::lerp(c.y, lutSample->y, s.lutWeight),
                 std::lerp(c.z, lutSample->z, s.lutWeight)};
        }
        return c;
    }
} // namespace Spark::Graphics::PostProcessColor
