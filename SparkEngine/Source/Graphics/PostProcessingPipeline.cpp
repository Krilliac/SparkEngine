#include "PostProcessingPipeline.h"
#include "PostProcessingColor.h"
#include "../Utils/LogMacros.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace Spark::Graphics
{

    // =============================================================================
    // Lifecycle
    // =============================================================================

    bool PostProcessingPipeline::Initialize(uint32_t width, uint32_t height)
    {
        if (!width || !height)
        {
            return false;
        }
        width = std::min(width, 16384u);
        height = std::min(height, 16384u);
        m_width = width;
        m_height = height;
        m_activePassCount = 0;
        m_currentExposure = 1.0f;
        m_totalTime = 0.0f;
        ValidateSettings();

        if (m_device)
        {
            if (!CreatePingPongTargets())
            {
                SPARK_LOG_ERROR(Spark::LogCategory::Graphics,
                                "PostProcessingPipeline: failed to create ping-pong targets");
                return false;
            }
            if (!CreatePostProcessShaders())
            {
                SPARK_LOG_ERROR(Spark::LogCategory::Graphics, "PostProcessingPipeline: failed to create shaders");
                return false;
            }
        }

        // Phase J: activate the CPU-side temporal filter unconditionally —
        // it runs even when there is no D3D11 device (headless / NullRHI).
        // The history buffer grows with viewport size and is reset to match
        // the pipeline resolution.
        m_ssaoTemporalFilter.Initialize(width, height);

        // Phase K: activate the volume manager. It has no viewport dependency
        // so the call is a fixed clear + mark-initialised; from this point
        // forward Process() will call Update() and (if m_volumeBlendEnabled)
        // push the blended stack into the effect settings.
        m_volumeManager.Initialize();

        // Phase N: activate RTHandleSystem with the pipeline's reference
        // viewport. Pure CPU — runs on every platform.
        m_rtHandleSystem.Initialize(width, height);

#ifdef SPARK_PLATFORM_WINDOWS
        // Phase J: activate the D3D11-backed orphans when a device is available.
        // All three have no-op Initialize methods when the pipeline is
        // running headless (no m_device), so the non-device path is already
        // correct for tests and the NullRHI backend.
        if (m_device)
        {
            m_rtPool.Initialize(m_device, /*reclaimAfterFrames*/ 60);
            m_gpuTimer.Initialize(m_device, /*maxTimers*/ static_cast<uint32_t>(PostProcessPass::Count));
            // Phase N: a 2 MB ring is plenty for the PostProcessCB traffic
            // the pipeline generates today. Allocations above the capacity
            // fail gracefully (Allocate returns an invalid allocation) and
            // the existing Map/Unmap path continues to work for oversize
            // updates.
            m_cbRing.Initialize(m_device, /*capacityBytes*/ 2 * 1024 * 1024);
        }
        if (m_context)
        {
            m_gpuMarkers.Initialize(m_context);
        }
#endif

        m_initialized = true;
        SPARK_LOG_INFO(Spark::LogCategory::Graphics, "PostProcessingPipeline initialized (%ux%u)", width, height);
        return true;
    }

    void PostProcessingPipeline::Resize(uint32_t width, uint32_t height)
    {
        width = std::min(width, 16384u);
        height = std::min(height, 16384u);
        if (width == 0 || height == 0)
        {
            return;
        }
        if (m_width == width && m_height == height)
        {
            return;
        }

        // Per-frame views are borrowed and may already have been destroyed by
        // the owner that initiated this resize. Drop them even if allocating
        // the replacement ping-pong set later fails.
        m_depthSRV = nullptr;
        m_inputSRV = nullptr;
        m_outputRTV = nullptr;
        m_implicitOutputRTV.Reset();

        const uint32_t oldWidth = m_width;
        const uint32_t oldHeight = m_height;
        m_width = width;
        m_height = height;

        if (m_initialized && m_device && !CreatePingPongTargets())
        {
            // CreatePingPongTargets is transactional, so restoring the logical
            // size keeps the still-valid old targets and constants coherent.
            m_width = oldWidth;
            m_height = oldHeight;
            SPARK_LOG_ERROR(Spark::LogCategory::Graphics,
                            "PostProcessingPipeline: failed to resize ping-pong targets to %ux%u", width, height);
            return;
        }

        m_activePassCount = 0;
        if (m_ssaoTemporalFilter.IsInitialized())
        {
            m_ssaoTemporalFilter.Resize(width, height);
        }

        if (m_rtHandleSystem.IsInitialized())
        {
            m_rtHandleSystem.SetReferenceSize(width, height);
        }
    }

    void PostProcessingPipeline::SetDevice(ID3D11Device* device, ID3D11DeviceContext* context)
    {
        m_device = device;
        m_context = context;
    }

    void PostProcessingPipeline::Shutdown()
    {
        SPARK_LOG_INFO(Spark::LogCategory::Graphics, "PostProcessingPipeline shutting down");
        for (int i = 0; i < 2; ++i)
        {
            // Views own references to their texture, so release them first.
            m_pingPongSRVs[i].Reset();
            m_pingPongRTVs[i].Reset();
            m_pingPongTextures[i].Reset();
        }
        m_implicitOutputRTV.Reset();
        m_depthSRV = nullptr;
        m_inputSRV = nullptr;
        m_outputRTV = nullptr;
        m_fullscreenVS.Reset();
        m_bloomPS.Reset();
        m_gtaoPS.Reset();
        m_ssaoTemporalPS.Reset();
        m_autoExposurePS.Reset();
        m_tonemapPS.Reset();
        m_colorGradingPS.Reset();
        m_colorLUT.Reset();
        m_fxaaPS.Reset();
        m_dofPS.Reset();
        m_motionBlurPS.Reset();
        m_vignettePS.Reset();
        m_chromAbPS.Reset();
        m_filmGrainPS.Reset();
        m_lensDistPS.Reset();
        m_lightShaftsPS.Reset();
        m_lensFlarePS.Reset();
        m_sharpenPS.Reset();
        m_constantBuffer.Reset();
        m_linearSampler.Reset();
        m_pointSampler.Reset();
        m_currentExposure = 1.0f;
        m_activePassCount = 0;

        // Phase J: release orphan-owned resources alongside the rest of the
        // D3D11 state. Calling Shutdown on an uninitialised instance is safe —
        // each orphan guards its teardown on its own `m_initialized` flag.
        m_ssaoTemporalFilter.Shutdown();
        // Phase K: drop any volumes the caller registered; they will not
        // survive a pipeline restart.
        m_volumeManager.Shutdown();
        // Phase N: tear down the portable RTHandleSystem alongside the
        // other CPU-side orphans.
        m_rtHandleSystem.Shutdown();
#ifdef SPARK_PLATFORM_WINDOWS
        m_rtPool.Shutdown();
        m_gpuTimer.Shutdown();
        m_gpuMarkers.Shutdown();
        // Phase N: ConstantBufferRing follows the same teardown contract —
        // safe to call on an uninitialised ring.
        m_cbRing.Shutdown();
#endif

        m_initialized = false;
    }

    bool PostProcessingPipeline::ValidateSettings() noexcept
    {
        using PostProcessColor::Commit;
        bool valid = Commit(m_tonemappingSettings, m_validTone);
        valid &= Commit(m_autoExposureSettings, m_validExposure);
        valid &= Commit(m_colorGradingSettings, m_validGrade);
        valid &= Commit(m_vignetteSettings, m_validVignette);
        valid &= Commit(m_chromAbSettings, m_validChromAb);
        valid &= Commit(m_filmGrainSettings, m_validGrain);
        valid &= Commit(m_lightShaftSettings, m_validShafts);
        valid &= Commit(m_bloomSettings, m_validBloom);
        m_gtaoSettings.Sanitize();
        m_ssaoTemporalFilter.GetSettings().Sanitize();
        return valid;
    }

    void PostProcessingPipeline::Process(float deltaTime)
    {
        if (!m_initialized)
        {
            return;
        }
        deltaTime = std::isfinite(deltaTime) ? std::clamp(deltaTime, 0.0f, 1.0f) : 0.0f;
        m_totalTime = std::fmod(m_totalTime + deltaTime, 4096.0f);
        ValidateSettings();
        m_activePassCount = 0;
        m_vsAlreadyBound = false; // Reset per-frame — VS/sampler/CB binding will be set on first pass

        // Phase K: evaluate all registered volumes against the live camera
        // position and push the blended stack into the pipeline settings
        // before any pass reads from them.
        m_volumeManager.Update(m_cameraPosition);
        if (m_volumeBlendEnabled)
        {
            ApplyVolumeStack();
        }

#ifdef SPARK_PLATFORM_WINDOWS
        // Phase J: age pooled transient RTs and begin a new timestamp frame
        // before the first pass runs. The RT pool's Tick() is cheap (one
        // pass over its entry vector) and the timestamp BeginFrame is a
        // no-op if Initialize() was never called.
        if (m_context)
        {
            // Backward-compatible fallback for callers that still rely on the
            // old "currently bound target" Render() contract. New callers set
            // an explicit output via SetOutputRTV().
            m_implicitOutputRTV.Reset();
            if (!m_outputRTV)
            {
                m_context->OMGetRenderTargets(1, m_implicitOutputRTV.GetAddressOf(), nullptr);
            }

            m_gpuTimer.BeginFrame(m_context);
            // Phase N: open the constant-buffer ring for this frame. The
            // map is a WRITE_DISCARD so the driver renames the buffer
            // under the hood — no GPU stall. If the ring was never
            // initialised (headless pipeline) BeginFrame returns false
            // and the pipeline continues to use the per-pass Map/Unmap
            // path on m_constantBuffer.
            m_cbRing.BeginFrame(m_context);
        }
        m_rtPool.Tick();

        // Bracket the entire post-process chain in a single named event so
        // PIX / RenderDoc captures group the per-pass inner events.
        if (m_gpuMarkers.IsInitialized())
        {
            m_gpuMarkers.BeginEvent(L"PostProcessingPipeline");
        }
#endif

        for (int i = 0; i < static_cast<int>(PostProcessPass::Count); ++i)
        {
            auto pass = static_cast<PostProcessPass>(i);
            if (IsEffectEnabled(pass))
            {
                if (pass == PostProcessPass::AutoExposure)
                {
                    const auto& settings = m_autoExposureSettings;
                    const float target = std::clamp(std::exp2(settings.compensationEV) / settings.targetLuminance,
                                                    settings.minExposure, settings.maxExposure);
                    const float speed = target > m_currentExposure ? settings.adaptSpeedUp : settings.adaptSpeedDown;
                    m_currentExposure = std::lerp(m_currentExposure, target, 1.0f - std::exp(-deltaTime * speed));
                }
                if (ProcessPass(pass, deltaTime))
                {
                    m_activePassCount++;
                }
            }
        }

#ifdef SPARK_PLATFORM_WINDOWS
        if (m_gpuMarkers.IsInitialized())
        {
            m_gpuMarkers.EndEvent();
        }
        if (m_context)
        {
            m_gpuTimer.EndFrame(m_context);
            // Phase N: unmap the ring so the driver can rename on the
            // next BeginFrame. Safe to call when BeginFrame was never
            // issued — the ring guards on m_frameMapped internally.
            m_cbRing.EndFrame();
        }
#endif
    }

    void PostProcessingPipeline::Render()
    {
#ifdef SPARK_PLATFORM_WINDOWS
        if (!m_initialized || !m_context || !m_fullscreenVS || !m_sharpenPS || !m_constantBuffer)
        {
            return;
        }

        ID3D11ShaderResourceView* sourceSRV = GetOutputSRV();
        ID3D11RenderTargetView* outputRTV = m_outputRTV ? m_outputRTV : m_implicitOutputRTV.Get();
        if (!sourceSRV || !outputRTV)
        {
            m_implicitOutputRTV.Reset();
            return;
        }

        // Clear both post-process inputs before selecting the final output.
        // The last ping-pong RTV is still bound after Process(), so this order
        // is required before the same texture can become sourceSRV.
        ID3D11ShaderResourceView* nullSRVs[2] = {};
        m_context->PSSetShaderResources(0, 2, nullSRVs);

        ComPtr<ID3D11Resource> sourceResource;
        ComPtr<ID3D11Resource> outputResource;
        sourceSRV->GetResource(sourceResource.GetAddressOf());
        outputRTV->GetResource(outputResource.GetAddressOf());
        if (sourceResource.Get() == outputResource.Get())
        {
            // Zero enabled passes with an in-place scene input/output needs no
            // copy and, crucially, must never bind that resource as SRV+RTV.
            m_context->OMSetRenderTargets(1, &outputRTV, nullptr);
            m_implicitOutputRTV.Reset();
            return;
        }

        m_context->OMSetRenderTargets(1, &outputRTV, nullptr);
        m_context->VSSetShader(m_fullscreenVS.Get(), nullptr, 0);
        m_context->PSSetShader(m_sharpenPS.Get(), nullptr, 0);

        PostProcessCB cb = {};
        cb.params1 = {static_cast<float>(m_width), static_cast<float>(m_height), 0.0f, 0.0f};
        D3D11_MAPPED_SUBRESOURCE mapped = {};
        if (SUCCEEDED(m_context->Map(m_constantBuffer.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)) && mapped.pData)
        {
            memcpy(mapped.pData, &cb, sizeof(PostProcessCB));
            m_context->Unmap(m_constantBuffer.Get(), 0);
        }
        else
        {
            m_implicitOutputRTV.Reset();
            return;
        }
        m_context->PSSetConstantBuffers(0, 1, m_constantBuffer.GetAddressOf());
        m_context->PSSetShaderResources(0, 1, &sourceSRV);
        ID3D11SamplerState* samplers[] = {m_linearSampler.Get(), m_pointSampler.Get()};
        m_context->PSSetSamplers(0, 2, samplers);
        m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        m_context->IASetInputLayout(nullptr);
        m_context->Draw(3, 0);

        // Do not leak scene/depth SRVs into the following frame, where the
        // same resources become writable backbuffer/depth targets again.
        m_context->PSSetShaderResources(0, 2, nullSRVs);
        m_implicitOutputRTV.Reset();
#endif
    }

    // =============================================================================
    // Metrics & Console
    // =============================================================================

    std::vector<PassMetrics> PostProcessingPipeline::GetPassMetrics() const
    {
        std::vector<PassMetrics> metrics;
        static const char* passNames[] = {
            "GTAO",           "SSAOTemporal", "Bloom",      "AutoExposure", "Tonemapping",         "ColorGrading",
            "FXAA",           "DepthOfField", "MotionBlur", "Vignette",     "ChromaticAberration", "FilmGrain",
            "LensDistortion", "LightShafts",  "LensFlare",  "Sharpen"};
        static_assert(sizeof(passNames) / sizeof(passNames[0]) == static_cast<size_t>(PostProcessPass::Count),
                      "passNames must stay aligned with PostProcessPass enum");
        for (int i = 0; i < static_cast<int>(PostProcessPass::Count); ++i)
        {
            PassMetrics pm;
            pm.name = passNames[i];
            pm.isEnabled = m_passEnabled[i];
            pm.timeMs = m_passTimings[i];
#ifdef SPARK_PLATFORM_WINDOWS
            // Phase J: prefer the GPU-side reading when one has been
            // collected this frame. GPU timestamps are at least two frames
            // behind (kFrameLatency = 2) so during warm-up the CPU value
            // remains authoritative.
            float gpuMs = m_gpuTimer.GetPassTimeMs(passNames[i]);
            if (gpuMs > 0.0f)
            {
                pm.timeMs = gpuMs;
            }
#endif
            metrics.push_back(pm);
        }
        return metrics;
    }

    std::string PostProcessingPipeline::Console_ListEffects() const
    {
        std::string result = "Post-Processing Pipeline:\n";
        auto metrics = GetPassMetrics();
        for (const auto& pm : metrics)
        {
            result += "  " + pm.name + ": " + (pm.isEnabled ? "ON" : "OFF") + "\n";
        }
        result += "Active: " + std::to_string(m_activePassCount) + "\n";
        return result;
    }

    // -----------------------------------------------------------------------------
    // Phase J: Tier 2 orphan accessors
    // -----------------------------------------------------------------------------

    uint32_t PostProcessingPipeline::GetRenderTargetPoolSize() const
    {
#ifdef SPARK_PLATFORM_WINDOWS
        return m_rtPool.GetMetrics().totalTargets;
#else
        return 0;
#endif
    }

    std::string PostProcessingPipeline::Console_RenderTargetPoolStatus() const
    {
#ifdef SPARK_PLATFORM_WINDOWS
        return m_rtPool.Console_GetStatus();
#else
        return "Render Target Pool:\n  (not compiled on this platform)\n";
#endif
    }

    uint32_t PostProcessingPipeline::GetGPUMarkerDepth() const
    {
#ifdef SPARK_PLATFORM_WINDOWS
        return m_gpuMarkers.GetEventDepth();
#else
        return 0;
#endif
    }

    // -----------------------------------------------------------------------------
    // Phase K: Volume manager → effect settings binding
    // -----------------------------------------------------------------------------

    void PostProcessingPipeline::ApplyVolumeStack()
    {
        // Pull the most recently evaluated blended stack and map each
        // component onto the pipeline's existing effect settings. Only
        // fields whose `overrideState` flag was set by a real volume
        // land on the pipeline settings — every other field keeps its
        // prior value so the caller can still tweak settings by hand
        // without a volume-less frame clobbering them back to defaults.
        const auto& stack = m_volumeManager.GetStack();

        // Exposure → auto-exposure compensation EV. The volume system
        // models exposure as a fractional EV shift on top of the
        // pipeline's own auto-exposure math, not as a replacement for it.
        if (stack.exposure.compensationEV.overrideState)
        {
            m_autoExposureSettings.compensationEV = stack.exposure.compensationEV.value;
        }

        // Bloom: intensity, threshold, soft-knee, scatter.
        if (stack.bloom.intensity.overrideState)
        {
            m_bloomSettings.intensity = stack.bloom.intensity.value;
        }
        if (stack.bloom.threshold.overrideState)
        {
            m_bloomSettings.threshold = stack.bloom.threshold.value;
        }
        if (stack.bloom.softKnee.overrideState)
        {
            m_bloomSettings.softThreshold = stack.bloom.softKnee.value;
        }
        if (stack.bloom.scatter.overrideState)
        {
            m_bloomSettings.scatter = stack.bloom.scatter.value;
        }

        // Color grading: lift / gamma / gain triplets + saturation / contrast /
        // temperature / tint.
        if (stack.colorGrading.liftR.overrideState)
        {
            m_colorGradingSettings.lift.x = stack.colorGrading.liftR.value;
        }
        if (stack.colorGrading.liftG.overrideState)
        {
            m_colorGradingSettings.lift.y = stack.colorGrading.liftG.value;
        }
        if (stack.colorGrading.liftB.overrideState)
        {
            m_colorGradingSettings.lift.z = stack.colorGrading.liftB.value;
        }
        if (stack.colorGrading.gammaR.overrideState)
        {
            m_colorGradingSettings.gamma.x = stack.colorGrading.gammaR.value;
        }
        if (stack.colorGrading.gammaG.overrideState)
        {
            m_colorGradingSettings.gamma.y = stack.colorGrading.gammaG.value;
        }
        if (stack.colorGrading.gammaB.overrideState)
        {
            m_colorGradingSettings.gamma.z = stack.colorGrading.gammaB.value;
        }
        if (stack.colorGrading.gainR.overrideState)
        {
            m_colorGradingSettings.gain.x = stack.colorGrading.gainR.value;
        }
        if (stack.colorGrading.gainG.overrideState)
        {
            m_colorGradingSettings.gain.y = stack.colorGrading.gainG.value;
        }
        if (stack.colorGrading.gainB.overrideState)
        {
            m_colorGradingSettings.gain.z = stack.colorGrading.gainB.value;
        }
        if (stack.colorGrading.saturation.overrideState)
        {
            m_colorGradingSettings.saturation = stack.colorGrading.saturation.value;
        }
        if (stack.colorGrading.contrast.overrideState)
        {
            m_colorGradingSettings.contrast = stack.colorGrading.contrast.value;
        }
        if (stack.colorGrading.temperature.overrideState)
        {
            m_colorGradingSettings.temperature = stack.colorGrading.temperature.value;
        }
        if (stack.colorGrading.tint.overrideState)
        {
            m_colorGradingSettings.tint = stack.colorGrading.tint.value;
        }
        ValidateSettings();

        // Fog: no fog pass lives in PostProcessingPipeline yet. The stack's
        // fog component is still evaluated so GetVolumeManager().GetStack()
        // returns a meaningful value — a future fog pass can read it
        // without changing the binding here.
    }

    uint32_t PostProcessingPipeline::GetConstantBufferRingCapacity() const
    {
#ifdef SPARK_PLATFORM_WINDOWS
        return m_cbRing.GetMetrics().capacityBytes;
#else
        return 0;
#endif
    }

    uint32_t PostProcessingPipeline::GetConstantBufferRingPeakUsage() const
    {
#ifdef SPARK_PLATFORM_WINDOWS
        return m_cbRing.GetMetrics().peakUsageBytes;
#else
        return 0;
#endif
    }

    float PostProcessingPipeline::GetPassTimeMs(PostProcessPass pass) const
    {
        const int idx = static_cast<int>(pass);
        if (idx < 0 || idx >= static_cast<int>(PostProcessPass::Count))
        {
            return 0.0f;
        }
#ifdef SPARK_PLATFORM_WINDOWS
        // Pull the live reading from GetPassMetrics so we share the same
        // GPU-vs-CPU precedence rule with every other caller.
        auto metrics = GetPassMetrics();
        return metrics[idx].timeMs;
#else
        return m_passTimings[idx];
#endif
    }

    // =============================================================================
    // GPU Resource Creation
    // =============================================================================

#ifndef SPARK_PLATFORM_WINDOWS
    // The Linux RHI records supported passes separately in GraphicsRenderPipelinesLinux.
    // Never report a D3D11 draw or synthesize GPU metrics on a headless device.
    bool PostProcessingPipeline::CreatePingPongTargets()
    {
        return false;
    }

    bool PostProcessingPipeline::CreatePostProcessShaders()
    {
        return false;
    }

    bool PostProcessingPipeline::ProcessPass(PostProcessPass, float)
    {
        return false;
    }
#endif
} // namespace Spark::Graphics
