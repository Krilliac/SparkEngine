#include "TestFramework.h"

#include "Graphics/DynamicQualityScaler.h"
#include "Graphics/RTHandleSystem.h"
#include "Graphics/RHI/NullRHIDevice.h"
#include "Graphics/RHI/PipelineStateCache.h"
#include "Graphics/RHI/RHIBridge.h"
#include "Graphics/RHI/RHIFormatUtils.h"
#include "Graphics/RenderGraph/TransientResourcePool.h"
#include "Graphics/RenderTargetPool.h"
#include "Graphics/UpscalingTypes.h"

#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <type_traits>

namespace Spark::RHI
{
    // Single-render-thread fixture. The bridge owns both injected resources and outlives
    // their borrowed pointers. All allocations remain in the CPU-only NullRHI backend.
    struct Wave12RHIBridgeFixture
    {
        struct Device : NullRHIDevice
        {
            uint32_t depthAllocations = 0;
            uint32_t failDepthAllocation = 0;
            uint32_t beginCalls = 0;
            uint32_t endCalls = 0;

            std::unique_ptr<IRHITexture> CreateTexture(const RHITextureDesc& desc) override
            {
                if (desc.usage == RHITextureUsage::DepthStencil && ++depthAllocations == failDepthAllocation)
                {
                    return nullptr;
                }
                return NullRHIDevice::CreateTexture(desc);
            }
            void BeginFrame() override
            {
                ++beginCalls;
                NullRHIDevice::BeginFrame();
            }
            void EndFrame() override
            {
                ++endCalls;
                NullRHIDevice::EndFrame();
            }
        };

        struct SwapChain : NullSwapChain
        {
            bool failResize = false;
            bool failAfterReplacement = false;
            uint32_t replacements = 0;
            uint32_t resizeCalls = 0;
            uint32_t presentCalls = 0;

            SwapChain() : NullSwapChain(RHISwapChainDesc{}) {}
            bool Resize(uint32_t width, uint32_t height) override
            {
                ++resizeCalls;
                if (failAfterReplacement)
                {
                    // Replace the actual NullRHI wrapper, then fail as if native view creation failed.
                    MarkDestructiveResize();
                    if (NullSwapChain::Resize(width, height))
                    {
                        ++replacements;
                    }
                    return false;
                }
                return !failResize && NullSwapChain::Resize(width - 1, height - 1);
            }
            bool Present(bool vsync) override
            {
                ++presentCalls;
                return NullSwapChain::Present(vsync);
            }
        };

        RHIBridge bridge;
        Device* device = nullptr;
        SwapChain* swapChain = nullptr;

        Wave12RHIBridgeFixture()
        {
            auto ownedDevice = std::make_unique<Device>();
            device = ownedDevice.get();
            device->Initialize({});
            bridge.m_device = std::move(ownedDevice);
            auto ownedSwapChain = std::make_unique<SwapChain>();
            swapChain = ownedSwapChain.get();
            bridge.m_swapChain = std::move(ownedSwapChain);
            bridge.m_width = swapChain->GetWidth();
            bridge.m_height = swapChain->GetHeight();
            bridge.m_depthBuffer = bridge.CreateDepthBuffer(bridge.m_width, bridge.m_height);
            bridge.m_initialized = true;
            bridge.m_surfaceValid = true;
            device->depthAllocations = 0;
            bridge.RegisterRenderTarget(RHIBridge::RenderTargetSlot::DepthStencil, bridge.m_depthBuffer.get());
        }

        IRHITexture* RetainedDepth() const { return bridge.m_depthBuffer.get(); }
    };
} // namespace Spark::RHI

namespace
{
    namespace Gfx = Spark::Graphics;
    namespace Rhi = Spark::RHI;
    constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();
    constexpr float kInf = std::numeric_limits<float>::infinity();

    // Reset the singleton even when a fatal assertion interrupts a test.
    struct QualityFixture
    {
        Gfx::DynamicQualityScaler& scaler = Gfx::DynamicQualityScaler::GetInstance();
        Gfx::DynamicQualityThresholds previous = scaler.GetThresholds();

        explicit QualityFixture(const Gfx::DynamicQualityThresholds& settings = {}) { scaler.Initialize(settings); }
        ~QualityFixture() { scaler.Initialize(previous); }

        void Feed(float seconds, int frames)
        {
            for (int i = 0; i < frames; ++i)
            {
                scaler.RecordFrameTime(seconds);
            }
        }
    };

    TEST(Wave12GraphicsHardening_NonfiniteTimesDoNotFillWindow)
    {
        QualityFixture fx;
        fx.Feed(kNaN, 10);
        fx.Feed(kInf, 10);
        fx.Feed(-kInf, 10);
        EXPECT_FALSE(fx.scaler.HasValidData());
        EXPECT_EQ(fx.scaler.GetAverageFrameTime(), 0.0f);
        EXPECT_EQ(fx.scaler.GetAverageFPS(), 0.0f);
    }

    TEST(Wave12GraphicsHardening_BadSampleDoesNotAdvanceCooldown)
    {
        QualityFixture fx;
        fx.Feed(0.05f, 7);
        fx.Feed(kInf, 1);
        EXPECT_FALSE(fx.scaler.HasValidData());
        fx.Feed(0.05f, 1);
        EXPECT_TRUE(fx.scaler.HasValidData());
        EXPECT_NEAR(fx.scaler.GetAverageFPS(), 20.0f, 0.001f);
        EXPECT_EQ(fx.scaler.GetCurrentResolutionScale(), 1.0f);
        fx.Feed(0.05f, 3);
        EXPECT_NEAR(fx.scaler.GetCurrentResolutionScale(), 0.95f, 0.0001f);
    }

    TEST(Wave12GraphicsHardening_FiniteHistorySurvivesInvalidSamplesAfterWrap)
    {
        QualityFixture fx;
        fx.Feed(0.01f, Gfx::DQS_WINDOW_SIZE + 4);
        fx.Feed(kNaN, Gfx::DQS_WINDOW_SIZE);
        EXPECT_NEAR(fx.scaler.GetAverageFPS(), 100.0f, 0.001f);
        EXPECT_EQ(fx.scaler.GetCurrentResolutionScale(), 1.0f);
    }

    TEST(Wave12GraphicsHardening_NonfiniteScaleBoundsUseDefaults)
    {
        Gfx::DynamicQualityThresholds settings;
        settings.minScale = kNaN;
        settings.maxScale = kInf;
        settings.targetFPS = -kInf;
        QualityFixture fx(settings);
        const auto& actual = fx.scaler.GetThresholds();
        EXPECT_EQ(actual.minScale, 0.33f);
        EXPECT_EQ(actual.maxScale, 1.0f);
        EXPECT_EQ(actual.targetFPS, 60.0f);
        EXPECT_EQ(fx.scaler.GetCurrentResolutionScale(), 1.0f);
    }

    TEST(Wave12GraphicsHardening_ScaleBoundsStayOrderedOutsideBothLimits)
    {
        QualityFixture fx;
        for (const float value : {-10.0f, 3.0f})
        {
            Gfx::DynamicQualityThresholds settings;
            settings.minScale = value;
            settings.maxScale = value + 1.0f;
            fx.scaler.Initialize(settings);
            const auto& actual = fx.scaler.GetThresholds();
            EXPECT_EQ(actual.minScale, actual.maxScale);
            EXPECT_EQ(actual.maxScale, value < 0.0f ? 0.1f : 2.0f);
        }
    }

    TEST(Wave12GraphicsHardening_InvertedRangeClampsAfterOrdering)
    {
        Gfx::DynamicQualityThresholds settings;
        settings.minScale = 4.0f;
        settings.maxScale = 0.75f;
        QualityFixture fx(settings);
        EXPECT_EQ(fx.scaler.GetThresholds().minScale, 0.75f);
        EXPECT_EQ(fx.scaler.GetCurrentResolutionScale(), 2.0f);
    }

    TEST(Wave12GraphicsHardening_InvalidAdjustmentStepsCannotReverseFeedback)
    {
        Gfx::DynamicQualityThresholds settings;
        settings.scaleStepDown = -0.5f;
        settings.scaleStepUp = kNaN;
        settings.adjustCooldownSec = 0.0f;
        QualityFixture fx(settings);
        fx.Feed(0.05f, 8);
        EXPECT_NEAR(fx.scaler.GetCurrentResolutionScale(), 0.95f, 0.0001f);
        fx.Feed(0.005f, 2 * Gfx::DQS_WINDOW_SIZE);
        EXPECT_EQ(fx.scaler.GetCurrentResolutionScale(), 1.0f);
    }

    TEST(Wave12GraphicsHardening_ZeroStepAndCooldownAreIntentional)
    {
        Gfx::DynamicQualityThresholds settings;
        settings.adjustCooldownSec = 0.0f;
        settings.scaleStepDown = 0.0f;
        QualityFixture fx(settings);
        fx.Feed(0.1f, 20);
        EXPECT_EQ(fx.scaler.GetCurrentResolutionScale(), 1.0f);
        EXPECT_EQ(fx.scaler.GetThresholds().adjustCooldownSec, 0.0f);
    }

    TEST(Wave12GraphicsHardening_NonfiniteTimingConfigurationRecovers)
    {
        Gfx::DynamicQualityThresholds settings;
        settings.targetFPS = kNaN;
        settings.dropThresholdPercent = kNaN;
        settings.headroomPercent = kInf;
        settings.adjustCooldownSec = -1.0f;
        QualityFixture fx(settings);
        fx.Feed(0.1f, 8);
        EXPECT_NEAR(fx.scaler.GetCurrentResolutionScale(), 0.95f, 0.0001f);
        // Recovery takes three 0.02 steps, each gated by a 0.5 s cooldown.
        fx.Feed(0.005f, 6 * Gfx::DQS_WINDOW_SIZE);
        EXPECT_EQ(fx.scaler.GetCurrentResolutionScale(), 1.0f);
    }

    TEST(Wave12GraphicsHardening_SupersamplingSaturatesInsteadOfWrapping)
    {
        Gfx::DynamicQualityThresholds settings;
        settings.maxScale = 2.0f;
        QualityFixture fx(settings);
        uint32_t w = 0;
        uint32_t h = 0;
        fx.scaler.GetRenderDimensions(UINT32_MAX, 0, w, h);
        EXPECT_EQ(w, UINT32_MAX);
        EXPECT_EQ(h, 1u);
        fx.scaler.GetRenderDimensions(15, 1u << 31, w, h);
        EXPECT_EQ(w, 30u);
        EXPECT_EQ(h, UINT32_MAX);
    }

    TEST(Wave12GraphicsHardening_NativeUpscaleAlignsWithoutWrap)
    {
        UpscalingSettings settings;
        settings.mode = UpscalingMode::SparkSR;
        settings.quality = UpscalingQuality::Native;
        const auto size = settings.CalculateRenderResolution(UINT32_MAX, 1079);
        EXPECT_EQ(size.width, UINT32_MAX - 1u);
        EXPECT_EQ(size.height, 1080u);
    }

    TEST(Wave12GraphicsHardening_UpscalePresetRetainsFloatRounding)
    {
        UpscalingSettings settings;
        settings.mode = UpscalingMode::FSR2;
        settings.quality = UpscalingQuality::Balanced;
        const auto size = settings.CalculateRenderResolution(1920, 1080);
        EXPECT_EQ(size.width, 1114u);
        EXPECT_EQ(size.height, 626u);
        const auto tiny = settings.CalculateRenderResolution(1, 1);
        EXPECT_EQ(tiny.width, 2u);
        EXPECT_EQ(tiny.height, 2u);
    }

    TEST(Wave12GraphicsHardening_OptimalResolutionFitsDisplay)
    {
        DLSSFeatureInfo features;
        const auto native = features.QueryOptimalResolution(UINT32_MAX, 0, UpscalingQuality::Native);
        EXPECT_EQ(native.renderWidth, UINT32_MAX);
        EXPECT_EQ(native.renderHeight, 0u);
        const auto tiny = features.QueryOptimalResolution(1, 2, UpscalingQuality::UltraPerformance);
        EXPECT_EQ(tiny.minRenderWidth, 1u);
        EXPECT_EQ(tiny.minRenderHeight, 1u);
        EXPECT_TRUE(tiny.minRenderWidth <= tiny.maxRenderWidth);
    }
} // namespace

namespace
{
    TEST(Wave12GraphicsHardening_ResizeKeepsDynamicScaleOnBothAxes)
    {
        Gfx::RTHandleSystem system;
        system.Initialize(1920, 1080);
        const auto id = system.Allocate(0.5f, 0.25f);
        system.SetDynamicResolutionScale(0.5f);
        system.SetReferenceSize(1280, 720);
        const auto* target = system.GetHandle(id);
        ASSERT_TRUE(target != nullptr);
        EXPECT_EQ(target->currentWidth, 320u);
        EXPECT_EQ(target->currentHeight, 90u);
        EXPECT_EQ(target->allocatedWidth, 960u);
        EXPECT_EQ(target->allocatedHeight, 270u);
        EXPECT_NEAR(target->GetUVScaleX(), 1.0f / 3.0f, 0.0001f);
    }

    TEST(Wave12GraphicsHardening_ViewportGrowthTracksIndependentHighWaterMarks)
    {
        Gfx::RTHandleSystem system;
        system.Initialize(800, 600);
        system.SetDynamicResolutionScale(0.25f);
        const auto id = system.Allocate(1.0f, 0.5f);
        system.SetReferenceSize(1600, 400);
        system.SetReferenceSize(400, 1200);
        const auto* target = system.GetHandle(id);
        ASSERT_TRUE(target != nullptr);
        EXPECT_EQ(target->allocatedWidth, 1600u);
        EXPECT_EQ(target->allocatedHeight, 600u);
        EXPECT_EQ(target->currentWidth, 100u);
        EXPECT_EQ(target->currentHeight, 150u);
    }

    TEST(Wave12GraphicsHardening_AllocationOrderDoesNotChangeViewport)
    {
        Gfx::RTHandleSystem system;
        system.Initialize(320, 199);
        const auto first = system.Allocate(0.33f, 0.67f);
        system.SetDynamicResolutionScale(0.65f);
        system.SetReferenceSize(217, 731);
        const auto second = system.Allocate(0.33f, 0.67f);
        const auto* a = system.GetHandle(first);
        const auto* b = system.GetHandle(second);
        ASSERT_TRUE(a && b);
        EXPECT_EQ(a->currentWidth, b->currentWidth);
        EXPECT_EQ(a->currentHeight, b->currentHeight);
        EXPECT_EQ(a->allocatedWidth, b->allocatedWidth);
        EXPECT_EQ(a->allocatedHeight, b->allocatedHeight);
    }

    TEST(Wave12GraphicsHardening_NonfiniteDynamicScaleLeavesViewportAlone)
    {
        Gfx::RTHandleSystem system;
        system.Initialize(640, 480);
        const auto id = system.Allocate(1.0f, 1.0f);
        system.SetDynamicResolutionScale(0.75f);
        for (const float bad : {kNaN, kInf, -kInf})
        {
            system.SetDynamicResolutionScale(bad);
            EXPECT_EQ(system.GetDynamicScale(), 0.75f);
            const auto* target = system.GetHandle(id);
            ASSERT_TRUE(target != nullptr);
            EXPECT_EQ(target->currentWidth, 480u);
            EXPECT_EQ(target->currentHeight, 360u);
        }
    }

    TEST(Wave12GraphicsHardening_InvalidTargetScalesDoNotConsumeHandles)
    {
        Gfx::RTHandleSystem system;
        system.Initialize(20, 30);
        for (const float bad : {kNaN, kInf, -kInf, -1.0f, 1.1f})
        {
            EXPECT_EQ(system.Allocate(bad, 0.5f), 0u);
            EXPECT_EQ(system.Allocate(0.5f, bad), 0u);
        }
        EXPECT_EQ(system.GetHandleCount(), size_t{0});
        EXPECT_EQ(system.Allocate(1.0f, 1.0f), 1u);
    }

    TEST(Wave12GraphicsHardening_MaximumReferenceDoesNotWrap)
    {
        Gfx::RTHandleSystem system;
        system.Initialize(UINT32_MAX, UINT32_MAX);
        const auto id = system.Allocate(1.0f, 0.5f);
        const auto* target = system.GetHandle(id);
        ASSERT_TRUE(target != nullptr);
        EXPECT_EQ(target->allocatedWidth, UINT32_MAX);
        EXPECT_EQ(target->allocatedHeight, UINT32_MAX / 2u);
        system.SetDynamicResolutionScale(0.5f);
        EXPECT_EQ(target->currentWidth, UINT32_MAX / 2u);
        EXPECT_EQ(target->currentHeight, UINT32_MAX / 4u);
    }

    TEST(Wave12GraphicsHardening_MinimizedTargetStaysInsideAllocation)
    {
        Gfx::RTHandleSystem system;
        system.Initialize(0, 0);
        const auto* target = system.GetHandle(system.Allocate(0.0f, 0.5f));
        ASSERT_TRUE(target != nullptr);
        EXPECT_EQ(target->currentWidth, 1u);
        EXPECT_EQ(target->currentHeight, 1u);
        system.SetReferenceSize(100, 300);
        EXPECT_EQ(target->allocatedWidth, 1u);
        EXPECT_EQ(target->allocatedHeight, 150u);
        system.SetReferenceSize(0, 0);
        EXPECT_NEAR(target->GetUVScaleY(), 1.0f / 150.0f, 0.0001f);
    }

    TEST(Wave12GraphicsHardening_ReinitializeDoesNotReviveStaleHandle)
    {
        Gfx::RTHandleSystem system;
        system.Initialize(64, 64);
        const auto stale = system.Allocate(1.0f, 1.0f);
        system.SetDynamicResolutionScale(0.25f);
        system.Initialize(128, 128);
        const auto live = system.Allocate(1.0f, 1.0f);
        EXPECT_EQ(system.GetDynamicScale(), 1.0f);
        EXPECT_TRUE(system.GetHandle(stale) == nullptr);
        system.Release(stale);
        EXPECT_TRUE(system.GetHandle(live) != nullptr);
    }

    TEST(Wave12GraphicsHardening_BufferedHistoryCannotAliasNextSession)
    {
        Gfx::RTHandleSystem system;
        system.Initialize(100, 100);
        Gfx::BufferedRTHandle history;
        history.Initialize(system, 0.5f, 0.5f);
        system.Shutdown();
        system.Initialize(200, 200);
        ASSERT_TRUE(system.Allocate(1.0f, 1.0f) != 0);
        ASSERT_TRUE(system.Allocate(1.0f, 1.0f) != 0);
        EXPECT_TRUE(history.Current() == nullptr);
        EXPECT_TRUE(history.Previous() == nullptr);
    }

    TEST(Wave12GraphicsHardening_ShutdownIgnoresResizeNotifications)
    {
        Gfx::RTHandleSystem system;
        system.Initialize(80, 50);
        system.Shutdown();
        system.SetReferenceSize(200, 100);
        system.SetDynamicResolutionScale(0.5f);
        EXPECT_EQ(system.GetReferenceWidth(), 0u);
        EXPECT_EQ(system.GetReferenceHeight(), 0u);
        EXPECT_EQ(system.GetDynamicScale(), 1.0f);
        EXPECT_EQ(system.Allocate(1.0f, 1.0f), 0u);
    }
} // namespace

namespace
{
    using VertexFormat = Rhi::RHIVertexFormat;
    using Format = Rhi::PixelFormat;

    TEST(Wave12GraphicsHardening_PackedColorsOccupyFourBytes)
    {
        EXPECT_EQ(Rhi::GetVertexFormatSize(VertexFormat::UNorm8x4), 4u);
        EXPECT_EQ(Rhi::GetVertexFormatSize(VertexFormat::SNorm8x4), 4u);
        EXPECT_EQ(Rhi::GetVertexFormatSize(VertexFormat::UInt4), 16u);
        EXPECT_EQ(Rhi::GetVertexFormatSize(VertexFormat::Int3), 12u);
    }

    TEST(Wave12GraphicsHardening_InvalidVertexFormatDoesNotAssumeFloat3)
    {
        Rhi::RHIPipelineStateDesc desc;
        auto& element = desc.inputLayout.elements.emplace_back();
        element.format = static_cast<VertexFormat>(-1);
        EXPECT_EQ(Rhi::GetVertexFormatSize(element.format), 0u);
        EXPECT_FALSE(Rhi::IsValidPipelineInput(desc, 32, 32));
    }

    TEST(Wave12GraphicsHardening_OffsetPlusPackedSizeCannotWrap)
    {
        Rhi::RHIPipelineStateDesc desc;
        auto& element = desc.inputLayout.elements.emplace_back();
        element.format = VertexFormat::UNorm8x4;
        element.byteOffset = UINT32_MAX - 4u;
        EXPECT_TRUE(Rhi::IsValidPipelineInput(desc, 1, 1));
        ++element.byteOffset;
        EXPECT_FALSE(Rhi::IsValidPipelineInput(desc, 1, 1));
        EXPECT_FALSE(Rhi::IsValidPipelineInput(desc, 1, 1, true));
    }

    TEST(Wave12GraphicsHardening_AppendAlignedOffsetRequiresBackendSupport)
    {
        Rhi::RHIPipelineStateDesc desc;
        desc.inputLayout.elements.emplace_back().byteOffset = UINT32_MAX;
        EXPECT_FALSE(Rhi::IsValidPipelineInput(desc, 32, 32));
        EXPECT_TRUE(Rhi::IsValidPipelineInput(desc, 32, 32, true));
    }

    TEST(Wave12GraphicsHardening_AttributeAndBindingLimitsAreIndependent)
    {
        Rhi::RHIPipelineStateDesc desc;
        desc.inputLayout.elements.resize(2);
        desc.inputLayout.elements[1].byteOffset = 12;
        EXPECT_TRUE(Rhi::IsValidPipelineInput(desc, 2, 1));
        EXPECT_FALSE(Rhi::IsValidPipelineInput(desc, 1, 2));
        desc.inputLayout.elements[1].inputSlot = 1;
        EXPECT_FALSE(Rhi::IsValidPipelineInput(desc, 2, 1));
        EXPECT_TRUE(Rhi::IsValidPipelineInput(desc, 2, 2));
    }

    TEST(Wave12GraphicsHardening_PipelineRejectsNonfiniteDepthBias)
    {
        for (const float bad : {kNaN, kInf, -kInf})
        {
            Rhi::RHIPipelineStateDesc desc;
            desc.rasterizer.depthBiasClamp = bad;
            EXPECT_FALSE(Rhi::IsValidPipelineInput(desc, 32, 32));
            desc.rasterizer.depthBiasClamp = -1.0f;
            desc.rasterizer.slopeScaledDepthBias = bad;
            EXPECT_FALSE(Rhi::IsValidPipelineInput(desc, 32, 32));
        }
    }

    TEST(Wave12GraphicsHardening_SampleCountMustRepresentOneMode)
    {
        Rhi::RHIPipelineStateDesc desc;
        for (const uint32_t count : {0u, 3u, 6u, 128u, UINT32_MAX})
        {
            desc.sampleCount = count;
            EXPECT_FALSE(Rhi::IsValidPipelineInput(desc, 0, 0));
        }
        desc.sampleCount = 4;
        EXPECT_TRUE(Rhi::IsValidPipelineInput(desc, 0, 0));
    }

    TEST(Wave12GraphicsHardening_NullPipelineFailuresLeaveCountersUntouched)
    {
        Rhi::NullRHIDevice device;
        ASSERT_TRUE(device.Initialize({}));
        Rhi::RHIPipelineStateDesc desc;
        desc.inputLayout.elements.emplace_back().inputSlot = UINT32_MAX;
        EXPECT_TRUE(device.CreatePipelineState(desc, nullptr, nullptr) == nullptr);
        EXPECT_EQ(device.GetNullStats().pipelinesCreated, 0u);
        EXPECT_EQ(device.GetPipelinePool().Count(), 0u);
        device.Shutdown();
    }

    struct StateFixture
    {
        Rhi::NullRHIDevice device;
        Gfx::PipelineStateCache& cache = Gfx::PipelineStateCache::GetInstance();
        Gfx::PipelineStateDesc key{42};
        Rhi::RHIPipelineStateDesc desc;

        StateFixture()
        {
            device.Initialize({});
            cache.Initialize(&device);
        }

        ~StateFixture()
        {
            cache.Shutdown();
            device.Shutdown();
        }

        auto Get() { return cache.GetOrCreate(key, desc, nullptr, nullptr); }

        // Use one deliberately colliding key and prove both descriptions remain retrievable.
        void CheckDistinct(const Rhi::RHIPipelineStateDesc& other)
        {
            auto a = Get();
            auto b = cache.GetOrCreate(key, other, nullptr, nullptr);
            ASSERT_TRUE(a && b);
            EXPECT_TRUE(a != b);
            EXPECT_TRUE(a == Get());
            EXPECT_TRUE(b == cache.GetOrCreate(key, other, nullptr, nullptr));
            EXPECT_EQ(device.GetNullStats().pipelinesCreated, 2u);
        }
    };

    TEST(Wave12GraphicsHardening_RasterizerHashCollision)
    {
        StateFixture fx;
        auto other = fx.desc;
        other.rasterizer.frontCounterClockwise = true;
        fx.CheckDistinct(other);
    }

    TEST(Wave12GraphicsHardening_IndependentBlendHashCollision)
    {
        StateFixture fx;
        fx.desc.numRenderTargets = 2;
        fx.desc.blend.independentBlendEnable = true;
        auto other = fx.desc;
        other.blend.renderTargets[1].writeMask = 0x07;
        fx.CheckDistinct(other);
    }

    TEST(Wave12GraphicsHardening_BackFaceStencilHashCollision)
    {
        StateFixture fx;
        fx.desc.depthStencil.stencilEnable = true;
        auto other = fx.desc;
        other.depthStencil.backFace.stencilPass = Rhi::RHIStencilOp::Replace;
        fx.CheckDistinct(other);
    }

    TEST(Wave12GraphicsHardening_VertexLayoutHashCollision)
    {
        StateFixture fx;
        fx.desc.inputLayout.elements.emplace_back().semanticName = "POSITION";
        auto other = fx.desc;
        other.inputLayout.elements.front().byteOffset = 12;
        fx.CheckDistinct(other);
    }

    TEST(Wave12GraphicsHardening_InstanceStepRateSeparatesPipelines)
    {
        StateFixture fx;
        auto& element = fx.desc.inputLayout.elements.emplace_back();
        element.perInstance = true;
        element.instanceStepRate = 1;
        auto other = fx.desc;
        other.inputLayout.elements.front().instanceStepRate = 2;
        fx.CheckDistinct(other);
    }

    TEST(Wave12GraphicsHardening_DebugLabelsAndUnusedFormatsDoNotSplitCache)
    {
        StateFixture fx;
        auto first = fx.Get();
        ASSERT_TRUE(first != nullptr);
        fx.desc.debugName = "alternate label";
        fx.desc.renderTargetFormats[7] = Format::R16G16B16A16_FLOAT;
        EXPECT_TRUE(first == fx.Get());
        EXPECT_EQ(fx.cache.GetCachedStateCount(), 1u);
    }

    TEST(Wave12GraphicsHardening_RejectedStateDoesNotPolluteCache)
    {
        StateFixture fx;
        fx.desc.numRenderTargets = 9;
        EXPECT_TRUE(fx.Get() == nullptr);
        fx.desc.numRenderTargets = 1;
        fx.desc.rasterizer.depthBiasClamp = kNaN;
        EXPECT_TRUE(fx.Get() == nullptr);
        EXPECT_EQ(fx.cache.GetCachedStateCount(), 0u);
        EXPECT_EQ(fx.device.GetNullStats().pipelinesCreated, 0u);
    }

    TEST(Wave12GraphicsHardening_InvalidateReleasesAllVariantsButHonorsBorrowers)
    {
        StateFixture fx;
        auto first = fx.Get();
        fx.desc.depthStencil.depthWrite = false;
        std::weak_ptr<Rhi::IRHIPipelineState> second = fx.Get();
        ASSERT_TRUE(first && !second.expired());
        fx.cache.Invalidate(fx.key.shaderHash);
        EXPECT_TRUE(first->IsValid());
        EXPECT_TRUE(second.expired());
        EXPECT_EQ(fx.cache.GetCachedStateCount(), 0u);
    }

    TEST(Wave12GraphicsHardening_MetadataIsImmutableAndSurvivesInvalidation)
    {
        StateFixture fx;
        auto first = fx.cache.GetOrCreate(fx.key);
        static_assert(std::is_const_v<typename decltype(first)::element_type>);
        ASSERT_TRUE(first != nullptr);
        fx.cache.Clear();
        EXPECT_TRUE(*first == fx.key);
        EXPECT_TRUE(first != fx.cache.GetOrCreate(fx.key));
    }
} // namespace

namespace
{
    TEST(Wave12GraphicsHardening_UnknownFormatHasNoUploadLayout)
    {
        Rhi::RHITextureDesc desc;
        for (const auto format : {Format::Unknown, Format::Count, static_cast<Format>(-1)})
        {
            desc.format = format;
            const auto layout = Rhi::GetTextureUploadLayout(desc, 0);
            EXPECT_EQ(layout.rows, 0u);
            EXPECT_EQ(layout.rowBytes, uint64_t{0});
        }
    }

    TEST(Wave12GraphicsHardening_ZeroBaseExtentDoesNotBecomeOneTexel)
    {
        Rhi::RHITextureDesc desc;
        desc.width = 0;
        desc.height = 8;
        desc.mipLevels = 4;
        EXPECT_EQ(Rhi::GetTextureUploadLayout(desc, 3).rows, 0u);
        desc.width = 1;
        EXPECT_EQ(Rhi::GetTextureUploadLayout(desc, 3).rows, 1u);
        desc.height = 0;
        EXPECT_EQ(Rhi::GetTextureUploadLayout(desc, 0).rows, 0u);
    }

    TEST(Wave12GraphicsHardening_BCPlaneSizeIncludesPartialBlocks)
    {
        Rhi::RHITextureDesc desc;
        desc.width = 9;
        desc.height = 5;
        desc.mipLevels = 4;
        desc.format = Format::BC7_UNORM;
        const auto base = Rhi::GetTextureUploadLayout(desc, 0);
        EXPECT_EQ(base.ByteSize(), uint64_t{96});
        EXPECT_EQ(base.ByteSize(3), uint64_t{288});
        EXPECT_EQ(Rhi::GetTextureUploadLayout(desc, 3).ByteSize(), uint64_t{16});
    }

    TEST(Wave12GraphicsHardening_UploadRejectsOverflowWithinSinglePlane)
    {
        Rhi::RHITextureDesc desc;
        desc.width = UINT32_MAX;
        desc.height = UINT32_MAX;
        desc.format = Format::R32G32B32A32_FLOAT;
        EXPECT_EQ(Rhi::GetTextureUploadLayout(desc, 0).ByteSize(), uint64_t{0});
        desc.format = Format::R8_UNORM;
        EXPECT_EQ(Rhi::GetTextureUploadLayout(desc, 0).ByteSize(), uint64_t{UINT32_MAX} * UINT32_MAX);
    }

    TEST(Wave12GraphicsHardening_UploadRejectsOverflowAcrossVolumeSlices)
    {
        Rhi::RHITextureDesc desc;
        desc.width = 1u << 30;
        desc.height = 1u << 30;
        const auto layout = Rhi::GetTextureUploadLayout(desc, 0);
        EXPECT_EQ(layout.ByteSize(0), uint64_t{0});
        EXPECT_EQ(layout.ByteSize(3), uint64_t{3} << 62);
        EXPECT_EQ(layout.ByteSize(4), uint64_t{0});
    }

    struct PoolFixture
    {
        Rhi::NullRHIDevice device;
        Gfx::TransientResourcePool& pool = Gfx::TransientResourcePool::GetInstance();
        Rhi::RHITextureDesc desc;

        PoolFixture()
        {
            device.Initialize({});
            pool.Initialize(2, &device);
        }

        ~PoolFixture()
        {
            pool.Shutdown();
            device.Shutdown();
        }
    };

    TEST(Wave12GraphicsHardening_PoolRejectsNonfiniteClearColorBeforeAllocation)
    {
        PoolFixture fx;
        for (float& channel : fx.desc.clearColor)
        {
            const float saved = channel;
            channel = kNaN;
            EXPECT_EQ(fx.pool.AcquireTexture(fx.desc), uint64_t{0});
            channel = saved;
        }
        EXPECT_EQ(fx.pool.GetPooledResourceCount(), 0u);
        EXPECT_EQ(fx.device.GetNullStats().texturesCreated, 0u);
    }

    TEST(Wave12GraphicsHardening_PoolDoesNotRetainInvalidDepthOrSampleCount)
    {
        PoolFixture fx;
        fx.desc.clearDepth = kInf;
        EXPECT_EQ(fx.pool.AcquireTexture(fx.desc), uint64_t{0});
        fx.desc.clearDepth = 0.0f;
        fx.desc.sampleCount = 3;
        EXPECT_EQ(fx.pool.AcquireTexture(fx.desc), uint64_t{0});
        fx.desc.sampleCount = 1;
        ASSERT_TRUE(fx.pool.AcquireTexture(fx.desc) != 0);
        EXPECT_EQ(fx.device.GetNullStats().texturesCreated, 1u);
    }

    TEST(Wave12GraphicsHardening_PoolRejectsInvalidLayoutWithoutLosingIdleTarget)
    {
        PoolFixture fx;
        const auto valid = fx.pool.AcquireTexture(fx.desc);
        ASSERT_TRUE(valid != 0);
        fx.pool.ReleaseResource(valid);
        fx.desc.format = Format::Unknown;
        EXPECT_EQ(fx.pool.AcquireTexture(fx.desc), uint64_t{0});
        fx.desc.format = Format::R8G8B8A8_UNORM;
        fx.desc.debugName = "second pass";
        EXPECT_EQ(fx.pool.AcquireTexture(fx.desc), valid);
        EXPECT_EQ(fx.device.GetNullStats().texturesCreated, 1u);
    }

    TEST(Wave12GraphicsHardening_NullBufferTakesInitialSnapshot)
    {
        std::array<uint8_t, 4> bytes{1, 2, 3, 4};
        Rhi::RHIBufferDesc desc;
        desc.initialData = bytes.data();
        desc.size = bytes.size();
        Rhi::NullBuffer buffer(desc);
        bytes.fill(0);
        const auto* copy = static_cast<const uint8_t*>(buffer.GetCpuPointer());
        ASSERT_TRUE(copy != nullptr);
        EXPECT_EQ(copy[0], uint8_t{1});
        EXPECT_EQ(copy[3], uint8_t{4});
        EXPECT_TRUE(buffer.GetDesc().initialData == nullptr);
    }

    TEST(Wave12GraphicsHardening_OverlappingNullUpdatePreservesSourceBytes)
    {
        const std::array<uint8_t, 4> bytes{1, 2, 3, 4};
        Rhi::RHIBufferDesc desc;
        desc.size = bytes.size();
        desc.initialData = bytes.data();
        Rhi::NullBuffer buffer(desc);
        auto* cpu = static_cast<uint8_t*>(buffer.GetCpuPointer());
        ASSERT_TRUE(cpu != nullptr);
        ASSERT_TRUE(buffer.Write(cpu, 3, 1));
        EXPECT_EQ(cpu[1], uint8_t{1});
        EXPECT_EQ(cpu[3], uint8_t{3});
        EXPECT_FALSE(buffer.Write(cpu, 0, 0));
        EXPECT_FALSE(buffer.Write(cpu, 2, SIZE_MAX));
        EXPECT_EQ(cpu[3], uint8_t{3});
    }

    TEST(Wave12GraphicsHardening_NullShaderRetainsBytecodeAfterCallerMutation)
    {
        std::array<uint8_t, 3> code{4, 7, 9};
        Rhi::RHIShaderDesc desc;
        desc.bytecode = code.data();
        desc.bytecodeSize = code.size();
        Rhi::NullShader shader(desc);
        code.fill(0);
        EXPECT_EQ(shader.GetBytecodeSize(), code.size());
        const auto* copy = static_cast<const uint8_t*>(shader.GetBytecode());
        ASSERT_TRUE(copy != nullptr);
        EXPECT_EQ(copy[1], uint8_t{7});
    }

    TEST(Wave12GraphicsHardening_UndefinedBytecodeCannotEnterShaderPool)
    {
        Rhi::NullRHIDevice device;
        Rhi::RHIShaderDesc shader;
        shader.bytecodeSize = 32;
        EXPECT_TRUE(device.CreateShader(shader) == nullptr);
        EXPECT_EQ(device.GetNullStats().shadersCreated, 0u);
        EXPECT_EQ(device.GetShaderPool().Count(), 0u);
    }

    TEST(Wave12GraphicsHardening_ImpossibleBufferSizeDoesNotReachAllocator)
    {
        Rhi::NullRHIDevice device;
        Rhi::RHIBufferDesc desc;
        desc.size = UINT64_MAX;
        EXPECT_TRUE(device.CreateBuffer(desc) == nullptr);
        EXPECT_EQ(device.GetNullStats().buffersCreated, 0u);
        EXPECT_EQ(device.GetBufferPool().Count(), 0u);
    }

    TEST(Wave12GraphicsHardening_CommandListResetDropsBorrowedBinding)
    {
        Rhi::NullCommandList list;
        Rhi::NullTexture texture(Rhi::RHITextureDesc{});
        list.SetShaderResource(Rhi::RHIShaderStage::Compute, 4, &texture);
        list.Reset();
        EXPECT_TRUE(list.GetLastShaderResource() == nullptr);
        EXPECT_EQ(list.GetShaderResourceBindCount(), 0u);
        list.SetShaderResource(Rhi::RHIShaderStage::Vertex, 5, &texture);
        list.Begin();
        EXPECT_EQ(list.GetLastShaderResourceSlot(), 0u);
        EXPECT_TRUE(list.GetLastShaderResource() == nullptr);
    }

    TEST(Wave12GraphicsHardening_NullSwapChainRejectsOversizedInitialExtent)
    {
        Rhi::NullRHIDevice device;
        Rhi::RHISwapChainDesc desc;
        desc.height = device.GetCapabilities().maxTextureSize + 1u;
        EXPECT_TRUE(device.CreateSwapChain(desc) == nullptr);
        desc.height = 1;
        desc.width = UINT32_MAX;
        EXPECT_TRUE(device.CreateSwapChain(desc) == nullptr);
    }

    TEST(Wave12GraphicsHardening_InvalidResizePreservesBufferAndFrameIndex)
    {
        Rhi::NullSwapChain chain(Rhi::RHISwapChainDesc{});
        ASSERT_TRUE(chain.Present(false));
        const auto* before = chain.GetBackBuffer();
        const auto width = chain.GetWidth();
        EXPECT_FALSE(chain.Resize(0, 1));
        EXPECT_FALSE(chain.Resize(UINT32_MAX, 2));
        EXPECT_FALSE(chain.Resize(1, 16385));
        EXPECT_EQ(chain.GetCurrentBufferIndex(), 1u);
        EXPECT_EQ(chain.GetWidth(), width);
        EXPECT_TRUE(chain.GetBackBuffer() == before);
    }

    TEST(Wave12GraphicsHardening_ValidResizeRebuildsBackBufferAtLimit)
    {
        Rhi::NullSwapChain chain(Rhi::RHISwapChainDesc{});
        ASSERT_TRUE(chain.Present(false));
        ASSERT_TRUE(chain.Resize(16384, 1));
        ASSERT_TRUE(chain.GetBackBuffer() != nullptr);
        EXPECT_EQ(chain.GetBackBuffer()->GetWidth(), 16384u);
        EXPECT_EQ(chain.GetBackBuffer()->GetHeight(), 1u);
        EXPECT_EQ(chain.GetCurrentBufferIndex(), 0u);
    }

    using Slot = Rhi::RHIBridge::RenderTargetSlot;

    TEST(Wave12GraphicsHardening_ConstrainedDepthFailureSuspendsRenderingUntilResizeRecovery)
    {
        Rhi::Wave12RHIBridgeFixture fx;
        auto* oldDepth = fx.bridge.GetDepthBuffer();
        ASSERT_TRUE(oldDepth != nullptr);
        fx.device->failDepthAllocation = 2;
        EXPECT_FALSE(fx.bridge.Resize(80, 60));
        EXPECT_EQ(fx.device->depthAllocations, 2u);
        EXPECT_EQ(fx.swapChain->GetWidth(), 79u);
        EXPECT_TRUE(fx.RetainedDepth() == oldDepth);
        EXPECT_TRUE(fx.bridge.GetDevice() == fx.device);
        EXPECT_TRUE(fx.bridge.GetSwapChain() == nullptr);
        EXPECT_TRUE(fx.bridge.GetBackBuffer() == nullptr);
        EXPECT_TRUE(fx.bridge.GetDepthBuffer() == nullptr);
        EXPECT_TRUE(fx.bridge.GetCommandList() == nullptr);
        EXPECT_TRUE(fx.bridge.GetRenderTarget(Slot::DepthStencil) == nullptr);
        fx.bridge.RegisterRenderTarget(Slot::DepthStencil, oldDepth);
        EXPECT_TRUE(fx.bridge.GetRenderTarget(Slot::DepthStencil) == nullptr);
        fx.bridge.BeginFrame();
        fx.bridge.EndFrame();
        EXPECT_FALSE(fx.bridge.Present(false));
        EXPECT_EQ(fx.device->beginCalls, 0u);
        EXPECT_EQ(fx.device->endCalls, 0u);
        EXPECT_EQ(fx.swapChain->presentCalls, 0u);
        // A failed retry must keep the suspended state and retained depth intact.
        fx.device->failDepthAllocation = 3;
        EXPECT_FALSE(fx.bridge.Resize(80, 60));
        EXPECT_TRUE(fx.bridge.GetBackBuffer() == nullptr);
        EXPECT_TRUE(fx.RetainedDepth() == oldDepth);
        fx.device->failDepthAllocation = 0;
        ASSERT_TRUE(fx.bridge.Resize(80, 60));
        ASSERT_TRUE(fx.bridge.GetDepthBuffer() != nullptr);
        EXPECT_EQ(fx.bridge.GetDepthBuffer()->GetWidth(), 79u);
        EXPECT_EQ(fx.bridge.GetDepthBuffer()->GetHeight(), 59u);
        EXPECT_TRUE(fx.bridge.GetSwapChain() == fx.swapChain);
        EXPECT_TRUE(fx.bridge.GetBackBuffer() != nullptr);
        EXPECT_TRUE(fx.bridge.GetCommandList() != nullptr);
        EXPECT_TRUE(fx.bridge.GetRenderTarget(Slot::DepthStencil) == nullptr);
        fx.bridge.BeginFrame();
        fx.bridge.EndFrame();
        EXPECT_TRUE(fx.bridge.Present(false));
        EXPECT_EQ(fx.device->beginCalls, 1u);
        EXPECT_EQ(fx.device->endCalls, 1u);
        EXPECT_EQ(fx.swapChain->presentCalls, 1u);
    }

    TEST(Wave12GraphicsHardening_PretransitionResizeFailuresPreserveRenderingState)
    {
        Rhi::Wave12RHIBridgeFixture fx;
        auto* depth = fx.bridge.GetDepthBuffer();
        auto* backBuffer = fx.bridge.GetBackBuffer();
        ASSERT_TRUE(depth != nullptr && backBuffer != nullptr);
        fx.device->failDepthAllocation = 1;
        EXPECT_FALSE(fx.bridge.Resize(80, 60));
        EXPECT_EQ(fx.swapChain->resizeCalls, 0u);
        EXPECT_TRUE(fx.bridge.GetDepthBuffer() == depth);
        EXPECT_TRUE(fx.bridge.GetBackBuffer() == backBuffer);
        EXPECT_TRUE(fx.bridge.GetRenderTarget(Slot::DepthStencil) == depth);
        fx.device->failDepthAllocation = 0;
        fx.swapChain->failResize = true;
        EXPECT_FALSE(fx.bridge.Resize(80, 60));
        EXPECT_EQ(fx.swapChain->resizeCalls, 1u);
        EXPECT_TRUE(fx.bridge.GetDepthBuffer() == depth);
        EXPECT_TRUE(fx.bridge.GetBackBuffer() == backBuffer);
        EXPECT_TRUE(fx.bridge.GetRenderTarget(Slot::DepthStencil) == depth);
        EXPECT_TRUE(fx.bridge.GetCommandList() != nullptr);
        EXPECT_TRUE(fx.bridge.Present(false));
    }

    TEST(Wave12GraphicsHardening_DestructiveResizeFailureSuspendsEvenAtTheSameExtent)
    {
        for (const bool sameExtent : {true, false})
        {
            Rhi::Wave12RHIBridgeFixture fx;
            auto* oldDepth = fx.bridge.GetDepthBuffer();
            ASSERT_TRUE(oldDepth != nullptr);
            const uint32_t width = sameExtent ? fx.swapChain->GetWidth() : 80u;
            const uint32_t height = sameExtent ? fx.swapChain->GetHeight() : 60u;
            fx.bridge.RegisterRenderTarget(Slot::HDRLighting, fx.bridge.GetBackBuffer());
            ASSERT_TRUE(fx.bridge.GetRenderTarget(Slot::HDRLighting) != nullptr);

            fx.swapChain->failAfterReplacement = true;
            EXPECT_FALSE(fx.bridge.Resize(width, height));
            ASSERT_EQ(fx.swapChain->replacements, 1u);
            EXPECT_EQ(fx.swapChain->GetWidth(), width);
            EXPECT_EQ(fx.swapChain->GetHeight(), height);
            EXPECT_TRUE(fx.RetainedDepth() == oldDepth);
            EXPECT_TRUE(fx.bridge.GetRenderTarget(Slot::HDRLighting) == nullptr);
            EXPECT_TRUE(fx.bridge.GetRenderTarget(Slot::DepthStencil) == nullptr);
            EXPECT_TRUE(fx.bridge.GetDepthBuffer() == nullptr);
            EXPECT_TRUE(fx.bridge.GetBackBuffer() == nullptr);
            EXPECT_TRUE(fx.bridge.GetSwapChain() == nullptr);
            EXPECT_TRUE(fx.bridge.GetCommandList() == nullptr);
            fx.bridge.BeginFrame();
            fx.bridge.EndFrame();
            EXPECT_FALSE(fx.bridge.Present(false));
            EXPECT_EQ(fx.device->beginCalls, 0u);
            EXPECT_EQ(fx.device->endCalls, 0u);
            EXPECT_EQ(fx.swapChain->presentCalls, 0u);

            // A validation failure during retry cannot revive the retired surface.
            fx.swapChain->failAfterReplacement = false;
            fx.swapChain->failResize = true;
            EXPECT_FALSE(fx.bridge.Resize(80, 60));
            EXPECT_TRUE(fx.bridge.GetBackBuffer() == nullptr);
            EXPECT_TRUE(fx.RetainedDepth() == oldDepth);

            fx.swapChain->failResize = false;
            ASSERT_TRUE(fx.bridge.Resize(80, 60));
            ASSERT_TRUE(fx.bridge.GetDepthBuffer() != nullptr);
            EXPECT_EQ(fx.bridge.GetDepthBuffer()->GetWidth(), 79u);
            EXPECT_EQ(fx.bridge.GetDepthBuffer()->GetHeight(), 59u);
            EXPECT_TRUE(fx.bridge.GetBackBuffer() != nullptr);
            EXPECT_TRUE(fx.bridge.GetCommandList() != nullptr);
            EXPECT_TRUE(fx.bridge.GetRenderTarget(Slot::HDRLighting) == nullptr);
            EXPECT_TRUE(fx.bridge.Present(false));
            EXPECT_EQ(fx.swapChain->presentCalls, 1u);
        }
    }

    TEST(Wave12GraphicsHardening_ConstrainedDepthFailureAllowsReinitializeRecovery)
    {
        Rhi::Wave12RHIBridgeFixture fx;
        fx.device->failDepthAllocation = 2;
        EXPECT_FALSE(fx.bridge.Resize(80, 60));
        ASSERT_TRUE(fx.bridge.Initialize(nullptr, 40, 30, Rhi::GraphicsBackend::None));
        EXPECT_TRUE(fx.bridge.IsHeadless());
        EXPECT_TRUE(fx.bridge.GetCommandList() != nullptr);
        EXPECT_TRUE(fx.bridge.GetRenderTarget(Slot::DepthStencil) == nullptr);
        ASSERT_TRUE(fx.bridge.GetNullResourcesLiveAtShutdown() == std::nullopt);
        fx.bridge.BeginFrame();
        fx.bridge.EndFrame();
        EXPECT_TRUE(fx.bridge.Resize(20, 15));
    }

    TEST(Wave12GraphicsHardening_HeadlessResizeInvalidatesOnlyAfterValidation)
    {
        Rhi::RHIBridge bridge;
        ASSERT_TRUE(bridge.Initialize(nullptr, 40, 30, Rhi::GraphicsBackend::None));
        auto target = bridge.CreateRenderTarget(40, 30);
        ASSERT_TRUE(target != nullptr);
        bridge.RegisterRenderTarget(Slot::HDRLighting, target.get());
        EXPECT_FALSE(bridge.Resize(40, UINT32_MAX));
        EXPECT_TRUE(bridge.GetRenderTarget(Slot::HDRLighting) == target.get());
        ASSERT_TRUE(bridge.Resize(80, 60));
        EXPECT_TRUE(bridge.GetRenderTarget(Slot::HDRLighting) == nullptr);
    }

    TEST(Wave12GraphicsHardening_InvalidHeadlessReinitializeKeepsLiveDevice)
    {
        Rhi::RHIBridge bridge;
        ASSERT_TRUE(bridge.Initialize(nullptr, 64, 32, Rhi::GraphicsBackend::None));
        auto* original = bridge.GetDevice();
        EXPECT_FALSE(bridge.Initialize(nullptr, 16385, 32, Rhi::GraphicsBackend::None));
        EXPECT_TRUE(bridge.GetDevice() == original);
        EXPECT_TRUE(bridge.IsHeadless());
        EXPECT_TRUE(bridge.Resize(32, 32));
    }

    TEST(Wave12GraphicsHardening_ShutdownClearsRegistryAndHeadlessState)
    {
        Rhi::RHIBridge bridge;
        ASSERT_TRUE(bridge.Initialize(nullptr, 20, 10, Rhi::GraphicsBackend::None));
        auto target = bridge.CreateDepthBuffer(20, 10);
        ASSERT_TRUE(target != nullptr);
        bridge.RegisterRenderTarget(Slot::DepthStencil, target.get());
        bridge.Shutdown();
        EXPECT_TRUE(bridge.GetRenderTarget(Slot::DepthStencil) == nullptr);
        EXPECT_FALSE(bridge.IsHeadless());
        ASSERT_TRUE(bridge.GetNullResourcesLiveAtShutdown().has_value());
        EXPECT_EQ(*bridge.GetNullResourcesLiveAtShutdown(), 1u);
        target.reset();
        ASSERT_TRUE(bridge.Initialize(nullptr, 10, 20, Rhi::GraphicsBackend::None));
        EXPECT_TRUE(bridge.GetRenderTarget(Slot::DepthStencil) == nullptr);
    }

    TEST(Wave12GraphicsHardening_BridgeRejectsIncompatibleAttachments)
    {
        Rhi::RHIBridge bridge;
        ASSERT_TRUE(bridge.Initialize(nullptr, 1, 1, Rhi::GraphicsBackend::None));
        EXPECT_TRUE(bridge.CreateDepthBuffer(1, 1, Format::R8G8B8A8_UNORM) == nullptr);
        EXPECT_TRUE(bridge.CreateRenderTarget(1, 1, Format::D32_FLOAT) == nullptr);
        EXPECT_TRUE(bridge.CreateRenderTarget(1, 1, Format::BC7_UNORM) == nullptr);
        EXPECT_TRUE(bridge.CreateRenderTarget(1, 1, Format::Unknown) == nullptr);
        EXPECT_TRUE(bridge.CreateDepthBuffer(1, 1, Format::D32_FLOAT) != nullptr);
        EXPECT_TRUE(bridge.CreateRenderTarget(1, 1, Format::R16G16B16A16_FLOAT) != nullptr);
    }

    TEST(Wave12GraphicsHardening_BridgeTextureLimitsApplyToAllConveniencePaths)
    {
        Rhi::RHIBridge bridge;
        ASSERT_TRUE(bridge.Initialize(nullptr, 1, 1, Rhi::GraphicsBackend::None));
        const auto limit = bridge.GetCapabilities().maxTextureSize;
        EXPECT_TRUE(bridge.CreateRenderTarget(0, 1) == nullptr);
        EXPECT_TRUE(bridge.CreateDepthBuffer(1, limit + 1u) == nullptr);
        EXPECT_TRUE(bridge.CreateTexture2D(limit + 1u, 1, Format::R8_UNORM, Rhi::RHITextureUsage::ShaderResource) ==
                    nullptr);
        EXPECT_TRUE(bridge.CreateRenderTarget(limit, limit) != nullptr);
    }
} // namespace

#ifdef SPARK_PLATFORM_WINDOWS
namespace
{
    TEST(Wave12GraphicsHardening_UninitializedPoolHasNoAccessibleViews)
    {
        Gfx::RenderTargetPool pool;
        Gfx::RenderTargetDesc desc;
        desc.width = desc.height = 16;
        EXPECT_FALSE(pool.Acquire(desc).IsValid());
        EXPECT_TRUE(pool.GetRTV({}) == nullptr);
        EXPECT_TRUE(pool.GetDSV({}) == nullptr);
        EXPECT_TRUE(pool.GetSRV({}) == nullptr);
        EXPECT_EQ(pool.GetDesc({}).width, 0u);
    }

    struct TargetFixture
    {
        Microsoft::WRL::ComPtr<ID3D11Device> device;
        Gfx::RenderTargetPool pool;
        Gfx::RenderTargetDesc desc;

        bool Initialize(uint32_t idleFrames)
        {
            desc.width = 16;
            desc.height = 8;
            const auto hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION,
                                              device.GetAddressOf(), nullptr, nullptr);
            return SUCCEEDED(hr) && pool.Initialize(device.Get(), idleFrames);
        }
    };

    TEST(Wave12GraphicsHardening_PoolReclamationDoesNotMoveLiveHandles)
    {
        TargetFixture fx;
        ASSERT_TRUE(fx.Initialize(1));
        const auto first = fx.pool.Acquire(fx.desc);
        const auto second = fx.pool.Acquire(fx.desc);
        ASSERT_TRUE(first.IsValid() && second.IsValid());
        auto* live = fx.pool.GetTexture(second);
        ASSERT_TRUE(live != nullptr);
        fx.pool.Release(first);
        fx.pool.Tick();
        EXPECT_TRUE(fx.pool.GetTexture(second) == live);
        EXPECT_EQ(fx.pool.GetMetrics().totalTargets, 1u);
        EXPECT_EQ(fx.pool.GetMetrics().reclaimedTargets, 1u);
        const auto replacement = fx.pool.Acquire(fx.desc);
        EXPECT_EQ(replacement.index, first.index);
        EXPECT_TRUE(fx.pool.GetTexture(first) == nullptr);
        EXPECT_TRUE(fx.pool.GetTexture(replacement) != nullptr);
    }

    TEST(Wave12GraphicsHardening_PoolReuseRejectsStaleRelease)
    {
        TargetFixture fx;
        ASSERT_TRUE(fx.Initialize(2));
        const auto old = fx.pool.Acquire(fx.desc);
        auto* texture = fx.pool.GetTexture(old);
        ASSERT_TRUE(texture != nullptr);
        fx.pool.Release(old);
        EXPECT_TRUE(fx.pool.GetSRV(old) == nullptr);
        const auto current = fx.pool.Acquire(fx.desc);
        ASSERT_TRUE(fx.pool.GetTexture(current) == texture);
        EXPECT_NE(current.generation, old.generation);
        fx.pool.Release(old);
        EXPECT_EQ(fx.pool.GetMetrics().activeTargets, 1u);
        fx.pool.Release(current);
        fx.pool.Tick();
        fx.pool.Release(current);
        fx.pool.Tick();
        EXPECT_EQ(fx.pool.GetMetrics().totalTargets, 0u);
    }

    TEST(Wave12GraphicsHardening_PoolReinitializeInvalidatesOldDeviceViews)
    {
        TargetFixture fx;
        ASSERT_TRUE(fx.Initialize(2));
        const auto old = fx.pool.Acquire(fx.desc);
        ASSERT_TRUE(fx.pool.GetRTV(old) != nullptr);
        ASSERT_TRUE(fx.pool.Initialize(fx.device.Get()));
        const auto current = fx.pool.Acquire(fx.desc);
        ASSERT_TRUE(fx.pool.IsActive(current));
        EXPECT_FALSE(fx.pool.IsActive(old));
        EXPECT_EQ(fx.pool.GetDesc(old).width, 0u);
        EXPECT_TRUE(fx.pool.GetRTV(old) == nullptr);
    }
} // namespace
#endif

#include "Graphics/RHI/Vulkan/VulkanDevice.h"

namespace
{
    TEST(Wave12GraphicsHardening_VulkanVertexInputHonorsQueriedLimitsIndependently)
    {
        using Spark::RHI::Vulkan::IsValidVertexInput;
        Rhi::RHIPipelineStateDesc desc;
        desc.inputLayout.elements.resize(2);
        desc.inputLayout.elements[0].format = VertexFormat::Float1;
        auto& last = desc.inputLayout.elements[1];
        last.format = VertexFormat::Float3;
        last.inputSlot = 1;
        last.byteOffset = 12;

        // Two attributes, two bindings, maximum offset 12, stride 24. Tighten one at a time.
        EXPECT_TRUE(IsValidVertexInput(desc, 2, 2, 12, 24));
        EXPECT_FALSE(IsValidVertexInput(desc, 1, 2, 12, 24));
        EXPECT_FALSE(IsValidVertexInput(desc, 2, 1, 12, 24));
        EXPECT_FALSE(IsValidVertexInput(desc, 2, 2, 11, 24));
        EXPECT_FALSE(IsValidVertexInput(desc, 2, 2, 12, 23));

        last.byteOffset = UINT32_MAX - 8u;
        EXPECT_FALSE(IsValidVertexInput(desc, 2, 2, UINT32_MAX, UINT32_MAX));
    }
} // namespace

#ifdef SPARK_VULKAN_SUPPORT
#include "Graphics/RHI/Vulkan/VulkanDescriptorCache.h"

namespace
{
    TEST(Wave12GraphicsHardening_VulkanPipelineBeforeDeviceLimitsAreQueriedIsRejected)
    {
        Spark::RHI::Vulkan::VulkanDevice device;
        Rhi::RHIPipelineStateDesc desc;
        desc.inputLayout.elements.emplace_back().inputSlot = UINT32_MAX;
        EXPECT_TRUE(device.CreatePipelineState(desc, nullptr, nullptr) == nullptr);
        EXPECT_TRUE(device.GetCapabilities().backend == Rhi::GraphicsBackend::Vulkan);
    }

    template <typename Handle> Handle Wave12DescriptorHandle(uintptr_t value)
    {
        if constexpr (std::is_pointer_v<Handle>)
        {
            return reinterpret_cast<Handle>(value);
        }
        else
        {
            return static_cast<Handle>(value);
        }
    }

    // Single-threaded typed dispatch. The borrowed VkDevice points to this fixture, so callbacks own no globals.
    struct Wave12DescriptorFixture
    {
        Spark::RHI::Vulkan::VulkanLoader::DeviceFunctions functions{};
        Spark::RHI::Vulkan::VulkanDescriptorCache cache;
        VkResult poolResult = VK_SUCCESS;
        VkResult layoutResult = VK_SUCCESS;
        VkResult allocationResult = VK_SUCCESS;
        VkResult resetResult = VK_SUCCESS;
        uint32_t poolCreates = 0;
        uint32_t poolDestroys = 0;
        uint32_t layoutCreates = 0;
        uint32_t layoutDestroys = 0;
        uint32_t allocations = 0;
        uint32_t resets = 0;
        uint32_t updates = 0;
        uint32_t writtenDescriptors = 0;
        VkDeviceSize observedOffset = 0;
        VkImageLayout observedImageLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        VkBufferView observedTexelView = VK_NULL_HANDLE;

        Wave12DescriptorFixture()
        {
            functions.CreateDescriptorPool = CreatePool;
            functions.DestroyDescriptorPool = DestroyPool;
            functions.CreateDescriptorSetLayout = CreateLayout;
            functions.DestroyDescriptorSetLayout = DestroyLayout;
            functions.ResetDescriptorPool = ResetPool;
            functions.AllocateDescriptorSets = Allocate;
            functions.UpdateDescriptorSets = Update;
            cache.Initialize(Device(), &functions, 1);
        }

        ~Wave12DescriptorFixture() { cache.Shutdown(); }

        VkDevice Device() { return reinterpret_cast<VkDevice>(this); }
        static Wave12DescriptorFixture& From(VkDevice device)
        {
            return *reinterpret_cast<Wave12DescriptorFixture*>(device);
        }

        static VKAPI_ATTR VkResult VKAPI_CALL CreatePool(VkDevice device, const VkDescriptorPoolCreateInfo*,
                                                          const VkAllocationCallbacks*, VkDescriptorPool* pool)
        {
            auto& fixture = From(device);
            ++fixture.poolCreates;
            *pool = Wave12DescriptorHandle<VkDescriptorPool>(1);
            return fixture.poolResult;
        }

        static VKAPI_ATTR void VKAPI_CALL DestroyPool(VkDevice device, VkDescriptorPool,
                                                       const VkAllocationCallbacks*)
        {
            ++From(device).poolDestroys;
        }

        static VKAPI_ATTR VkResult VKAPI_CALL CreateLayout(VkDevice device, const VkDescriptorSetLayoutCreateInfo*,
                                                            const VkAllocationCallbacks*, VkDescriptorSetLayout* layout)
        {
            auto& fixture = From(device);
            ++fixture.layoutCreates;
            *layout = Wave12DescriptorHandle<VkDescriptorSetLayout>(2);
            return fixture.layoutResult;
        }

        static VKAPI_ATTR void VKAPI_CALL DestroyLayout(VkDevice device, VkDescriptorSetLayout,
                                                         const VkAllocationCallbacks*)
        {
            ++From(device).layoutDestroys;
        }

        static VKAPI_ATTR VkResult VKAPI_CALL ResetPool(VkDevice device, VkDescriptorPool, VkDescriptorPoolResetFlags)
        {
            auto& fixture = From(device);
            ++fixture.resets;
            return fixture.resetResult;
        }

        static VKAPI_ATTR VkResult VKAPI_CALL Allocate(VkDevice device, const VkDescriptorSetAllocateInfo*,
                                                        VkDescriptorSet* set)
        {
            auto& fixture = From(device);
            ++fixture.allocations;
            *set = Wave12DescriptorHandle<VkDescriptorSet>(3);
            return fixture.allocationResult;
        }

        static VKAPI_ATTR void VKAPI_CALL Update(VkDevice device, uint32_t count, const VkWriteDescriptorSet* writes,
                                                  uint32_t, const VkCopyDescriptorSet*)
        {
            auto& fixture = From(device);
            ++fixture.updates;
            for (uint32_t i = 0; i < count; ++i)
            {
                fixture.writtenDescriptors += writes[i].descriptorCount;
                if (writes[i].pBufferInfo)
                {
                    fixture.observedOffset = writes[i].pBufferInfo[0].offset;
                }
                if (writes[i].pImageInfo)
                {
                    fixture.observedImageLayout = writes[i].pImageInfo[0].imageLayout;
                }
                if (writes[i].pTexelBufferView)
                {
                    fixture.observedTexelView = writes[i].pTexelBufferView[0];
                }
            }
        }

        static VkWriteDescriptorSet Write(VkDescriptorType type)
        {
            VkWriteDescriptorSet write{};
            write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            write.dstSet = Wave12DescriptorHandle<VkDescriptorSet>(3);
            write.descriptorCount = 1;
            write.descriptorType = type;
            return write;
        }
    };

    void Wave12CheckMissingDescriptorPayload(VkDescriptorType type)
    {
        Wave12DescriptorFixture fixture;
        fixture.cache.QueueWrite(Wave12DescriptorFixture::Write(type));
        EXPECT_EQ(fixture.cache.GetPendingWriteCount(), 0u);
        fixture.cache.FlushWrites();
        EXPECT_EQ(fixture.updates, 0u);
    }

    TEST(Wave12GraphicsHardening_VulkanFailedExtensionLayoutReturnsNull)
    {
        Wave12DescriptorFixture fixture;
        VkDescriptorSetLayoutBindingFlagsCreateInfo extension{};
        extension.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO;
        VkDescriptorSetLayoutCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        info.pNext = &extension;
        fixture.layoutResult = VK_ERROR_OUT_OF_HOST_MEMORY;
        EXPECT_TRUE(fixture.cache.GetOrCreateLayout(info) == VK_NULL_HANDLE);
        EXPECT_EQ(fixture.layoutCreates, 1u);
        EXPECT_EQ(fixture.cache.GetCachedLayoutCount(), 0u);
        fixture.cache.Shutdown();
        EXPECT_EQ(fixture.layoutDestroys, 0u);
    }

    TEST(Wave12GraphicsHardening_VulkanExtensionLayoutRetiredUntilShutdown)
    {
        Wave12DescriptorFixture fixture;
        VkDescriptorSetLayoutBindingFlagsCreateInfo extension{};
        extension.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO;
        VkDescriptorSetLayoutCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        info.pNext = &extension;
        EXPECT_TRUE(fixture.cache.GetOrCreateLayout(info) != VK_NULL_HANDLE);
        EXPECT_EQ(fixture.cache.GetCachedLayoutCount(), 0u);
        EXPECT_EQ(fixture.layoutDestroys, 0u);
        fixture.cache.Shutdown();
        EXPECT_EQ(fixture.layoutDestroys, 1u);
    }

    TEST(Wave12GraphicsHardening_VulkanFailedAllocationReturnsNull)
    {
        Wave12DescriptorFixture fixture;
        fixture.allocationResult = VK_ERROR_OUT_OF_POOL_MEMORY;
        EXPECT_TRUE(fixture.cache.AllocateSet(Wave12DescriptorHandle<VkDescriptorSetLayout>(2)) == VK_NULL_HANDLE);
        EXPECT_EQ(fixture.allocations, 1u);
        EXPECT_TRUE(fixture.cache.Console_GetReport().find("0/1024 sets") != std::string::npos);
    }

    TEST(Wave12GraphicsHardening_VulkanFailedResetBlocksAllocation)
    {
        Wave12DescriptorFixture fixture;
        EXPECT_TRUE(fixture.cache.AllocateSet(Wave12DescriptorHandle<VkDescriptorSetLayout>(2)) != VK_NULL_HANDLE);
        fixture.resetResult = VK_ERROR_DEVICE_LOST;
        fixture.cache.BeginFrame(0);
        EXPECT_TRUE(fixture.cache.AllocateSet(Wave12DescriptorHandle<VkDescriptorSetLayout>(2)) == VK_NULL_HANDLE);
        EXPECT_EQ(fixture.allocations, 1u);
        EXPECT_TRUE(fixture.cache.Console_GetReport().find("1/1024 sets") != std::string::npos);
    }

    TEST(Wave12GraphicsHardening_VulkanSuccessfulResetRestoresAllocation)
    {
        Wave12DescriptorFixture fixture;
        fixture.resetResult = VK_ERROR_DEVICE_LOST;
        fixture.cache.BeginFrame(0);
        fixture.resetResult = VK_SUCCESS;
        fixture.cache.BeginFrame(UINT32_MAX);
        EXPECT_TRUE(fixture.cache.AllocateSet(Wave12DescriptorHandle<VkDescriptorSetLayout>(2)) != VK_NULL_HANDLE);
        EXPECT_EQ(fixture.allocations, 1u);
        EXPECT_EQ(fixture.resets, 2u);
    }

    TEST(Wave12GraphicsHardening_VulkanFailedPoolOutputIsNeverDestroyed)
    {
        Wave12DescriptorFixture fixture;
        fixture.cache.Shutdown();
        fixture.poolDestroys = 0;
        fixture.poolResult = VK_ERROR_OUT_OF_HOST_MEMORY;
        fixture.cache.Initialize(fixture.Device(), &fixture.functions, 1);
        EXPECT_EQ(fixture.poolDestroys, 0u);
        EXPECT_TRUE(fixture.cache.AllocateSet(Wave12DescriptorHandle<VkDescriptorSetLayout>(2)) == VK_NULL_HANDLE);
    }

    TEST(Wave12GraphicsHardening_VulkanMissingBufferPayload)
    {
        for (const auto type : {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                                VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC})
        {
            Wave12CheckMissingDescriptorPayload(type);
        }
    }

    TEST(Wave12GraphicsHardening_VulkanMissingImagePayload)
    {
        for (const auto type : {VK_DESCRIPTOR_TYPE_SAMPLER, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                                VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT})
        {
            Wave12CheckMissingDescriptorPayload(type);
        }
    }

    TEST(Wave12GraphicsHardening_VulkanMissingTexelPayload)
    {
        Wave12CheckMissingDescriptorPayload(VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER);
        Wave12CheckMissingDescriptorPayload(VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER);
    }

    TEST(Wave12GraphicsHardening_VulkanZeroCountWriteDiscarded)
    {
        Wave12DescriptorFixture fixture;
        VkDescriptorBufferInfo info{};
        auto write = Wave12DescriptorFixture::Write(VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER);
        write.pBufferInfo = &info;
        write.descriptorCount = 0;
        fixture.cache.QueueWrite(write);
        EXPECT_EQ(fixture.cache.GetPendingWriteCount(), 0u);
        EXPECT_EQ(fixture.updates, 0u);
    }

    TEST(Wave12GraphicsHardening_VulkanNullDestinationWriteDiscarded)
    {
        Wave12DescriptorFixture fixture;
        VkDescriptorBufferInfo info{};
        auto write = Wave12DescriptorFixture::Write(VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER);
        write.pBufferInfo = &info;
        write.dstSet = VK_NULL_HANDLE;
        fixture.cache.QueueWrite(write);
        EXPECT_EQ(fixture.cache.GetPendingWriteCount(), 0u);
        EXPECT_EQ(fixture.updates, 0u);
    }

    TEST(Wave12GraphicsHardening_VulkanQueuedBufferOwnsPayload)
    {
        Wave12DescriptorFixture fixture;
        VkDescriptorBufferInfo info{};
        info.offset = 48;
        auto write = Wave12DescriptorFixture::Write(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
        write.pBufferInfo = &info;
        fixture.cache.QueueWrite(write);
        info.offset = 999;
        fixture.cache.FlushWrites();
        EXPECT_EQ(fixture.observedOffset, 48u);
        EXPECT_EQ(fixture.writtenDescriptors, 1u);
        EXPECT_EQ(fixture.cache.GetPendingWriteCount(), 0u);
    }

    TEST(Wave12GraphicsHardening_VulkanQueuedImageOwnsPayload)
    {
        Wave12DescriptorFixture fixture;
        VkDescriptorImageInfo info{};
        info.imageLayout = VK_IMAGE_LAYOUT_GENERAL;
        auto write = Wave12DescriptorFixture::Write(VK_DESCRIPTOR_TYPE_STORAGE_IMAGE);
        write.pImageInfo = &info;
        fixture.cache.QueueWrite(write);
        info.imageLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        fixture.cache.FlushWrites();
        EXPECT_TRUE(fixture.observedImageLayout == VK_IMAGE_LAYOUT_GENERAL);
        EXPECT_EQ(fixture.writtenDescriptors, 1u);
    }

    TEST(Wave12GraphicsHardening_VulkanQueuedTexelOwnsPayload)
    {
        Wave12DescriptorFixture fixture;
        VkBufferView view = Wave12DescriptorHandle<VkBufferView>(17);
        auto write = Wave12DescriptorFixture::Write(VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER);
        write.pTexelBufferView = &view;
        fixture.cache.QueueWrite(write);
        view = VK_NULL_HANDLE;
        fixture.cache.FlushWrites();
        EXPECT_TRUE(fixture.observedTexelView == Wave12DescriptorHandle<VkBufferView>(17));
        EXPECT_EQ(fixture.writtenDescriptors, 1u);
    }
}
#endif
