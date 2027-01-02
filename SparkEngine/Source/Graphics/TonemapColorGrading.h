/**
 * @file TonemapColorGrading.h
 * @brief Tonemapping, auto-exposure, and color grading post-processing
 * @author Spark Engine Team
 * @date 2025
 *
 * Provides three tightly-coupled post-processing stages:
 * 1. Auto-Exposure: Histogram-based luminance → exposure value
 * 2. Tonemapping:   HDR→LDR conversion (ACES, Filmic, Reinhard, Neutral)
 * 3. Color Grading: LGG, saturation, contrast, white balance, color curves
 *
 * These are combined because they share the same constant buffer and execute
 * sequentially in a single fullscreen pass for efficiency.
 *
 * @see PostProcessingPipeline.h, VolumeSystem.h, BloomEffect.h
 */

#pragma once

#include "PostProcessingColor.h"

#ifdef SPARK_PLATFORM_WINDOWS
#include "Core/Platform.h"
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#endif

#include <cstdint>
#include <string>

using Microsoft::WRL::ComPtr;

namespace Spark::Graphics
{
    struct TonemapSettings
    {
        bool enabled = true;
        TonemapOperator op = TonemapOperator::ACES;
        float exposure = 1.0f;
    };

    class TonemapColorGrading
    {
      public:
        TonemapColorGrading() = default;
        ~TonemapColorGrading() = default;

        bool Initialize(ID3D11Device* device, ID3D11DeviceContext* context, uint32_t width, uint32_t height);
        void Shutdown();
        // Luminance targets have fixed sizes (128 down to 1), independent of the viewport.
        void Resize(uint32_t width, uint32_t height) noexcept
        {
            if (width && height)
            {
                m_width = std::min(width, 16384u);
                m_height = std::min(height, 16384u);
            }
        }

        uint32_t GetWidth() const noexcept { return m_width; }
        uint32_t GetHeight() const noexcept { return m_height; }

        /// Commit each edited block as a unit, retaining the last good block on invalid input.
        bool ValidateSettings() noexcept
        {
            const bool tone = PostProcessColor::Commit(m_tonemapSettings, m_validTone);
            const bool grade = PostProcessColor::Commit(m_colorGradingSettings, m_validGrade);
            const bool exposure = PostProcessColor::Commit(m_autoExposureSettings, m_validExposure);
            return tone && grade && exposure;
        }

        /**
         * @brief Execute tonemap + color grading on the input HDR texture
         * @param inputSRV     HDR scene texture (possibly with bloom composited)
         * @param bloomSRV     Bloom texture to add (can be nullptr)
         * @param outputRTV    Render target to write LDR result
         * @param deltaTime    Frame time for exposure adaptation
         */
        void Execute(ID3D11ShaderResourceView* inputSRV, ID3D11ShaderResourceView* bloomSRV,
                     ID3D11RenderTargetView* outputRTV, float deltaTime);


#ifdef SPARK_PLATFORM_WINDOWS
        /// Retain a 3D SDR grading LUT. A null view disables sampling.
        bool SetColorGradingLUT(ID3D11ShaderResourceView* lut) noexcept
        {
            if (lut)
            {
                D3D11_SHADER_RESOURCE_VIEW_DESC desc{};
                lut->GetDesc(&desc);
                if (desc.ViewDimension != D3D11_SRV_DIMENSION_TEXTURE3D)
                {
                    return false;
                }
            }
            m_colorLUT = lut;
            return true;
        }
#endif

        TonemapSettings& GetTonemapSettings() { return m_tonemapSettings; }
        const TonemapSettings& GetTonemapSettings() const { return m_tonemapSettings; }

        AutoExposureSettings& GetAutoExposureSettings() { return m_autoExposureSettings; }
        const AutoExposureSettings& GetAutoExposureSettings() const { return m_autoExposureSettings; }

        ColorGradingSettings& GetColorGradingSettings() { return m_colorGradingSettings; }
        const ColorGradingSettings& GetColorGradingSettings() const { return m_colorGradingSettings; }

        /** @brief Get the current adapted exposure value */
        float GetCurrentExposure() const { return m_currentExposure; }

        float GetLastGpuTimeMs() const { return m_lastGpuTimeMs; }

      private:
        bool CompileShaders();
        bool CreateResources();
        void ComputeAverageLuminance(ID3D11ShaderResourceView* inputSRV);
        void AdaptExposure(float deltaTime);

        // GPU constant buffer layout
        struct TonemapCB
        {
            XMFLOAT4 exposureParams; // x=exposure, y=tonemapOp, z=bloomIntensity, w=unused
            XMFLOAT4 colorLift;      // rgb=lift, w=saturation
            XMFLOAT4 colorGamma;     // rgb=1/gamma, w=contrast
            XMFLOAT4 colorGain;      // rgb=gain, w=unused
            XMFLOAT4 whiteBalance;   // x=temperature, y=tint, z=unused, w=unused
            XMFLOAT4 texelSize;      // x=1/w, y=1/h, z=unused, w=unused
        };

        TonemapSettings m_validTone;
        ColorGradingSettings m_validGrade;
        AutoExposureSettings m_validExposure;
        TonemapSettings m_tonemapSettings;
        AutoExposureSettings m_autoExposureSettings;
        ColorGradingSettings m_colorGradingSettings;

        // Device
        ComPtr<ID3D11ShaderResourceView> m_colorLUT;
        ID3D11Device* m_device = nullptr;
        ID3D11DeviceContext* m_context = nullptr;
        uint32_t m_width = 0;
        uint32_t m_height = 0;

        // Luminance reduction chain (for auto-exposure)
        static constexpr int kLumMips = 8; // 128→64→32→16→8→4→2→1
        ComPtr<ID3D11Texture2D> m_lumTextures[kLumMips];
        ComPtr<ID3D11RenderTargetView> m_lumRTVs[kLumMips];
        ComPtr<ID3D11ShaderResourceView> m_lumSRVs[kLumMips];

        // Adapted luminance (double-buffered for temporal smoothing)
        ComPtr<ID3D11Texture2D> m_adaptedLum[2];
        ComPtr<ID3D11RenderTargetView> m_adaptedLumRTV[2];
        ComPtr<ID3D11ShaderResourceView> m_adaptedLumSRV[2];
        int m_currentLumBuffer = 0;

        // Shaders
        ComPtr<ID3D11VertexShader> m_fullscreenVS;
        ComPtr<ID3D11PixelShader> m_luminancePS;     // Extract log luminance
        ComPtr<ID3D11PixelShader> m_lumDownsamplePS; // Average downsample
        ComPtr<ID3D11PixelShader> m_adaptExposurePS; // Temporal adaptation
        ComPtr<ID3D11PixelShader> m_tonemapPS;       // Final tonemap + color grade

        // Resources
        ComPtr<ID3D11Buffer> m_constantBuffer;
        ComPtr<ID3D11SamplerState> m_linearClampSampler;
        ComPtr<ID3D11SamplerState> m_pointSampler;

        float m_currentExposure = 1.0f;
        float m_lastGpuTimeMs = 0.0f;
        bool m_initialized = false;
    };

} // namespace Spark::Graphics
