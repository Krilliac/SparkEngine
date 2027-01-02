// Production CPU paths and shipped shader contracts. Windows shader readback uses WARP.
#include "TestFramework.h"

#include "Graphics/FogSystem.h"
#include "Graphics/FroxelVolumetricFog.h"
#include "Graphics/PCSSshadows.h"
#include "Graphics/PostProcessingPipeline.h"
#include "Graphics/ScreenSpaceEffects.h"
#include "Graphics/ShadowAtlas.h"
#include "Graphics/ShadowCascadeMath.h"
#include "Graphics/TonemapColorGrading.h"

#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <string>
#include <string_view>

#ifdef SPARK_PLATFORM_WINDOWS
#include <d3dcompiler.h>
#endif

namespace
{
    namespace G = Spark::Graphics;
    namespace Color = G::PostProcessColor;

    constexpr float kNan = std::numeric_limits<float>::quiet_NaN();
    constexpr float kInf = std::numeric_limits<float>::infinity();
    constexpr float kMax = std::numeric_limits<float>::max();

    bool Unit(float x)
    {
        return std::isfinite(x) && x >= 0.0f && x <= 1.0f;
    }

    bool SDR(const XMFLOAT3& v)
    {
        return Unit(v.x) && Unit(v.y) && Unit(v.z);
    }

    void CheckGreyRamp(G::TonemapOperator op)
    {
        G::TonemappingSettings settings;
        settings.op = op;
        float previous = 0.0f;
        for (int i = -160; i <= 160; ++i)
        {
            const float x = std::exp2(static_cast<float>(i) / 8.0f);
            const auto c = Color::EvaluateTonemap({x, x, x}, settings);
            EXPECT_TRUE(SDR(c));
            const float y = 0.2126f * c.x + 0.7152f * c.y + 0.0722f * c.z;
            EXPECT_GE(y + 1.0e-5f, previous);
            previous = y;
        }
        EXPECT_GT(previous, 0.95f);
    }

    float ApplyPixel(G::SSAOTemporalFilter& filter, float value)
    {
        return *filter.Apply(&value, nullptr, nullptr, nullptr, nullptr);
    }

    G::FroxelFogSettings SmallGrid()
    {
        G::FroxelFogSettings settings;
        settings.gridWidth = 2;
        settings.gridHeight = 2;
        settings.gridDepth = 8;
        return settings;
    }

    std::string Source(const char* path)
    {
#ifdef SPARK_TEST_SOURCE_DIR
        const auto root = std::filesystem::path(SPARK_TEST_SOURCE_DIR);
#else
        const auto root = std::filesystem::path(__FILE__).parent_path().parent_path();
#endif
        std::ifstream in(root / path, std::ios::binary);
        EXPECT_TRUE(in.good());
        return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    }
} // namespace

TEST(Wave11PostProcessShaders_RejectEmptyInitialization)
{
    G::PostProcessingPipeline pipeline;
    EXPECT_FALSE(pipeline.Initialize(0, 1));
    EXPECT_FALSE(pipeline.Initialize(1, 0));
    EXPECT_FALSE(pipeline.IsInitialized());
}

TEST(Wave11PostProcessShaders_ZeroResizeKeepsValidViewport)
{
    G::PostProcessingPipeline pipeline;
    ASSERT_TRUE(pipeline.Initialize(64, 32));
    pipeline.Resize(0, 0);
    pipeline.Resize(0, 1);
    EXPECT_EQ(pipeline.GetWidth(), 64u);
    EXPECT_EQ(pipeline.GetHeight(), 32u);
    EXPECT_TRUE(pipeline.GetSSAOTemporalFilter().IsInitialized());
}

TEST(Wave11PostProcessShaders_ExtremeViewportIsBounded)
{
    G::PostProcessingPipeline pipeline;
    ASSERT_TRUE(pipeline.Initialize(2, 2));
    pipeline.Resize(UINT32_MAX, UINT32_MAX);
    EXPECT_EQ(pipeline.GetWidth(), 16384u);
    EXPECT_EQ(pipeline.GetHeight(), 16384u);
    pipeline.Resize(1, 1);
    EXPECT_NEAR(ApplyPixel(pipeline.GetSSAOTemporalFilter(), 0.8f), 0.8f, 1e-6f);
}

TEST(Wave11PostProcessShaders_PassSentinelsAreNeverIndexed)
{
    G::PostProcessingPipeline pipeline;
    for (auto bad : {G::PostProcessPass::Count, static_cast<G::PostProcessPass>(-1)})
    {
        pipeline.SetEffectEnabled(bad, true);
        EXPECT_FALSE(pipeline.IsEffectEnabled(bad));
    }
    EXPECT_FALSE(pipeline.IsEffectEnabled(G::PostProcessPass::GTAO));
}

TEST(Wave11PostProcessShaders_OrderedPassMetrics)
{
    G::PostProcessingPipeline pipeline;
    ASSERT_TRUE(pipeline.Initialize(1, 1));
    pipeline.SetEffectEnabled(G::PostProcessPass::Tonemapping, true);
    const auto passes = pipeline.GetPassMetrics();
    ASSERT_EQ(passes.size(), static_cast<size_t>(G::PostProcessPass::Count));
    EXPECT_EQ(passes[0].name, "GTAO");
    EXPECT_EQ(passes[1].name, "SSAOTemporal");
    EXPECT_EQ(passes[3].name, "AutoExposure");
    EXPECT_EQ(passes[4].name, "Tonemapping");
    EXPECT_EQ(passes[5].name, "ColorGrading");
    EXPECT_TRUE(passes[4].isEnabled);
}

TEST(Wave11PostProcessShaders_ToneBlockRollsBackTogether)
{
    G::PostProcessingPipeline pipeline;
    auto& s = pipeline.GetTonemappingSettings();
    s.exposure = 1.75f;
    ASSERT_TRUE(pipeline.ValidateSettings());
    for (float invalid : {-1.0f, kNan, kInf, -kInf})
    {
        s.exposure = invalid;
        s.saturation = 0.25f;
        EXPECT_FALSE(pipeline.ValidateSettings());
        EXPECT_EQ(s.exposure, 1.75f);
        EXPECT_EQ(s.saturation, 1.0f);
    }
}

TEST(Wave11PostProcessShaders_WhitePointAndOperator)
{
    G::PostProcessingPipeline pipeline;
    auto& s = pipeline.GetTonemappingSettings();
    s.whitePoint = 0;
    EXPECT_FALSE(pipeline.ValidateSettings());
    EXPECT_GT(s.whitePoint, 0.0f);
    s.whitePoint = kInf;
    EXPECT_FALSE(pipeline.ValidateSettings());
    s.op = G::TonemapOperator::Count;
    EXPECT_FALSE(pipeline.ValidateSettings());
    EXPECT_TRUE(s.op == G::TonemapOperator::ACES);
}

TEST(Wave11PostProcessShaders_AutoExposureRejectsInvertedRange)
{
    G::PostProcessingPipeline pipeline;
    ASSERT_TRUE(pipeline.Initialize(1, 1));
    auto& s = pipeline.GetAutoExposureSettings();
    s.minExposure = 10;
    s.maxExposure = 0;
    pipeline.SetEffectEnabled(G::PostProcessPass::AutoExposure, true);
    pipeline.Process(kNan);
    EXPECT_EQ(pipeline.GetCurrentExposure(), 1.0f);
    EXPECT_LT(s.minExposure, s.maxExposure);
    pipeline.Process(0.5f);
    EXPECT_GT(pipeline.GetCurrentExposure(), 1.0f);
    EXPECT_LE(pipeline.GetCurrentExposure(), s.maxExposure);
}

TEST(Wave11PostProcessShaders_AutoExposureBadSpeedAndEV)
{
    G::PostProcessingPipeline pipeline;
    auto& s = pipeline.GetAutoExposureSettings();
    s.adaptSpeedUp = -1;
    EXPECT_FALSE(pipeline.ValidateSettings());
    s.compensationEV = kInf;
    EXPECT_FALSE(pipeline.ValidateSettings());
    EXPECT_EQ(s.compensationEV, 0.0f);
}

TEST(Wave11PostProcessShaders_ConsoleExposure)
{
    G::PostProcessingPipeline pipeline;
    pipeline.Console_SetExposure(2.0f);
    pipeline.Console_SetExposure(kNan);
    pipeline.Console_SetExposure(-1);
    EXPECT_EQ(pipeline.GetLightShaftSettings().exposure, 2.0f);
}

TEST(Wave11PostProcessShaders_GradingGammaIsPositive)
{
    G::PostProcessingPipeline pipeline;
    auto& grade = pipeline.GetColorGradingSettings();
    for (float bad : {0.0f, -0.1f, kNan, kInf})
    {
        grade.gamma = {2.0f, bad, 3.0f};
        EXPECT_FALSE(pipeline.ValidateSettings());
        EXPECT_EQ(grade.gamma.x, 1.0f);
        EXPECT_EQ(grade.gamma.y, 1.0f);
    }
}

TEST(Wave11PostProcessShaders_GradeRejectsSaturationAndContrast)
{
    G::TonemapColorGrading grading;
    auto& s = grading.GetColorGradingSettings();
    s.saturation = -0.01f;
    EXPECT_FALSE(grading.ValidateSettings());
    s.contrast = kNan;
    EXPECT_FALSE(grading.ValidateSettings());
    s.gain.z = kInf;
    EXPECT_FALSE(grading.ValidateSettings());
    EXPECT_EQ(s.gain.z, 1.0f);
}

TEST(Wave11PostProcessShaders_StandaloneExposureAndResize)
{
    G::TonemapColorGrading grading;
    grading.Resize(12, UINT32_MAX);
    grading.Resize(0, 0);
    EXPECT_EQ(grading.GetWidth(), 12u);
    EXPECT_EQ(grading.GetHeight(), 16384u);
    grading.GetTonemapSettings().exposure = kInf;
    grading.GetAutoExposureSettings().maxEV = -8;
    EXPECT_FALSE(grading.ValidateSettings());
    EXPECT_EQ(grading.GetTonemapSettings().exposure, 1.0f);
    EXPECT_GT(grading.GetAutoExposureSettings().maxEV, 0.0f);
}

TEST(Wave11PostProcessShaders_VignetteRejectsInvalidEdges)
{
    G::PostProcessingPipeline pipeline;
    auto& s = pipeline.GetVignetteSettings();
    s.radius = -1;
    EXPECT_FALSE(pipeline.ValidateSettings());
    s.smoothness = kInf;
    EXPECT_FALSE(pipeline.ValidateSettings());
    s.center.y = kNan;
    EXPECT_FALSE(pipeline.ValidateSettings());
    EXPECT_TRUE(Unit(s.center.y));
}

TEST(Wave11PostProcessShaders_ChromaticOffsetsAreSigned)
{
    G::PostProcessingPipeline pipeline;
    auto& s = pipeline.GetChromaticAberrationSettings();
    s.channelOffsets.x = -2;
    ASSERT_TRUE(pipeline.ValidateSettings());
    s.channelOffsets.y = kInf;
    EXPECT_FALSE(pipeline.ValidateSettings());
    s.intensity = -1.0f;
    EXPECT_FALSE(pipeline.ValidateSettings());
    EXPECT_EQ(s.channelOffsets.x, -2.0f);
}

TEST(Wave11PostProcessShaders_GrainSizeAndSpeed)
{
    G::PostProcessingPipeline pipeline;
    auto& s = pipeline.GetFilmGrainSettings();
    s.size = 0;
    EXPECT_FALSE(pipeline.ValidateSettings());
    s.speed = kInf;
    EXPECT_FALSE(pipeline.ValidateSettings());
    s.intensity = kNan;
    EXPECT_FALSE(pipeline.ValidateSettings());
    EXPECT_GT(s.size, 0.0f);
}

TEST(Wave11PostProcessShaders_LutWeightAndInvalidSample)
{
    G::TonemapColorGrading grading;
    auto& s = grading.GetColorGradingSettings();
    for (float invalid : {-1.0f, 1.01f, kNan, kInf})
    {
        s.lutWeight = invalid;
        EXPECT_FALSE(grading.ValidateSettings());
        EXPECT_EQ(s.lutWeight, 0.0f);
    }
    const XMFLOAT3 sample{1, 0, 0};
    const XMFLOAT3 invalidSample{kNan, 1, 1};
    s.lutWeight = 0.5f;
    EXPECT_NEAR(Color::EvaluateGrade({}, s, 0, &sample).x, 0.5f, 1e-6f);
    EXPECT_EQ(Color::EvaluateGrade({}, s, 0, &invalidSample).x, 0.0f);
}

TEST(Wave11PostProcessShaders_AcesGreyRamp)
{
    CheckGreyRamp(G::TonemapOperator::ACES);
    EXPECT_NEAR(Color::EvaluateTonemap({0.18f, 0.18f, 0.18f}).x, 0.266899f, 1e-5f);
}

TEST(Wave11PostProcessShaders_AgXGreyRamp)
{
    CheckGreyRamp(G::TonemapOperator::AgX);
}

TEST(Wave11PostProcessShaders_ReinhardGreyRamp)
{
    CheckGreyRamp(G::TonemapOperator::Reinhard);
}

TEST(Wave11PostProcessShaders_FilmicAndNeutralGreyRamps)
{
    CheckGreyRamp(G::TonemapOperator::Filmic);
    CheckGreyRamp(G::TonemapOperator::Neutral);
}

TEST(Wave11PostProcessShaders_ExtremeHdrComponents)
{
    for (auto op : {G::TonemapOperator::ACES, G::TonemapOperator::AgX, G::TonemapOperator::Filmic,
                    G::TonemapOperator::Reinhard, G::TonemapOperator::Neutral})
    {
        G::TonemappingSettings settings;
        settings.op = op;
        EXPECT_TRUE(SDR(Color::EvaluateTonemap({kInf, kNan, -kMax}, settings)));
        EXPECT_TRUE(SDR(Color::EvaluateTonemap({1e6f, kMax, 1e6f}, settings)));
    }
}

TEST(Wave11PostProcessShaders_IdentityPreservesGrey)
{
    G::TonemappingSettings s;
    s.op = G::TonemapOperator::None;
    const auto grey = Color::EvaluateGrade(Color::EvaluateTonemap({0.18f, 0.18f, 0.18f}, s), {}, 0);
    EXPECT_NEAR(grey.x, 0.18f, 1e-6f);
    EXPECT_NEAR(grey.y, 0.18f, 1e-6f);
    EXPECT_NEAR(grey.z, 0.18f, 1e-6f);
}

TEST(Wave11PostProcessShaders_LiftGammaGain)
{
    G::ColorGradingSettings grade;
    grade.gamma.x = 2;
    grade.gain.y = 2;
    grade.lift.z = 0.2f;
    const auto c = Color::EvaluateGrade({0.25f, 0.25f, 0.25f}, grade);
    EXPECT_NEAR(c.x, 0.5f, 1e-6f);
    EXPECT_NEAR(c.y, 0.5f, 1e-6f);
    EXPECT_NEAR(c.z, 0.4f, 1e-6f);
}

TEST(Wave11PostProcessShaders_SaturationZeroIsAchromatic)
{
    G::ColorGradingSettings grade;
    grade.saturation = 0;
    const auto c = Color::EvaluateGrade({1, 0, 0}, grade);
    EXPECT_NEAR(c.x, 0.2126f, 1e-6f);
    EXPECT_EQ(c.x, c.y);
    EXPECT_EQ(c.y, c.z);
}

TEST(Wave11PostProcessShaders_ReciprocalTemperatureAndTint)
{
    EXPECT_EQ(Color::TemperatureShift(6500), 0.0f);
    EXPECT_EQ(Color::TemperatureShift(kNan), 0.0f);
    EXPECT_LT(Color::TemperatureShift(9000), 0.0f);
    G::ColorGradingSettings grade;
    grade.temperature = Color::TemperatureShift(3200);
    grade.tint = 0.5f;
    const auto c = Color::EvaluateGrade({0.25f, 0.25f, 0.25f}, grade, 1.0f);
    EXPECT_GT(c.x, 0.5f);
    EXPECT_LT(c.z, 0.5f);
    EXPECT_LT(c.y, 0.5f);
}

TEST(Wave11PostProcessShaders_GTAORejectsInvalidRadiusAndPower)
{
    G::GTAOEffect effect;
    G::GTAOSettings s;
    ASSERT_TRUE(effect.Initialize(2, 2, s));
    s.radius = kInf;
    EXPECT_FALSE(effect.Initialize(4, 4, s));
    s = {};
    s.power = kNan;
    EXPECT_FALSE(effect.Initialize(1, 1, s));
    EXPECT_EQ(effect.GetAOBuffer().size(), size_t{4});
    EXPECT_TRUE(effect.GetSettings().IsValid());
}

TEST(Wave11PostProcessShaders_GTAOFalloffAndDepth)
{
    G::GTAOSettings s;
    s.falloffEnd = s.falloffStart;
    EXPECT_FALSE(s.IsValid());
    s.falloffStart = kNan;
    s.falloffEnd = -kInf;
    s.depthThreshold = kInf;
    s.Sanitize();
    EXPECT_TRUE(s.IsValid());
    EXPECT_GT(s.falloffEnd, s.falloffStart);
}

TEST(Wave11PostProcessShaders_GTAOIterationBudget)
{
    G::PostProcessingPipeline pipeline;
    auto& s = pipeline.GetGTAOSettings();
    s.directions = INT32_MAX;
    s.stepsPerDirection = -1;
    pipeline.ValidateSettings();
    EXPECT_TRUE(s.IsValid());
    EXPECT_LE(s.directions * s.stepsPerDirection, 64);
}

TEST(Wave11PostProcessShaders_GTAOBadPixelsStayFinite)
{
    G::GTAOEffect effect;
    ASSERT_TRUE(effect.Initialize(2, 2, {}));
    const float depth[] = {kNan, kInf, 1.0f, -1.0f};
    const float normals[] = {0, 0, 1, 0, 0, 1, kNan, 0, 0, 0, 1, 0};
    effect.ComputeGTAO(depth, normals, 1.7f);
    effect.SpatialDenoise(depth);
    for (float x : effect.GetDenoisedBuffer())
    {
        EXPECT_TRUE(Unit(x));
    }
}

TEST(Wave11PostProcessShaders_TemporalCannotLockHistory)
{
    G::SSAOTemporalFilter filter;
    filter.Initialize(1, 1);
    filter.GetSettings().useVarianceClipping = false;
    filter.GetSettings().blendFactor = 1.0f;
    EXPECT_EQ(ApplyPixel(filter, 1.0f), 1.0f);
    EXPECT_NEAR(ApplyPixel(filter, 0.0f), 0.98f, 1e-6f);
    EXPECT_LT(ApplyPixel(filter, 0.0f), 0.98f);
    filter.GetSettings().blendFactor = -1.0f;
    EXPECT_EQ(ApplyPixel(filter, 0.2f), 0.2f);
}

TEST(Wave11PostProcessShaders_TemporalBadWeights)
{
    G::SSAOTemporalSettings s;
    s.blendFactor = kNan;
    s.varianceGamma = kInf;
    s.depthRejectionScale = -kInf;
    s.motionRejectionScale = kNan;
    s.Sanitize();
    EXPECT_TRUE(Unit(s.blendFactor) && s.blendFactor <= 0.98f);
    EXPECT_TRUE(std::isfinite(s.varianceGamma) && s.varianceGamma > 0);
    EXPECT_TRUE(std::isfinite(s.motionRejectionScale) && std::isfinite(s.depthRejectionScale));
}

TEST(Wave11PostProcessShaders_HistoryOnPipelineResize)
{
    G::PostProcessingPipeline pipeline;
    ASSERT_TRUE(pipeline.Initialize(1, 1));
    auto& filter = pipeline.GetSSAOTemporalFilter();
    ApplyPixel(filter, 1.0f);
    EXPECT_TRUE(filter.HasValidHistory());
    pipeline.Resize(2, 1);
    EXPECT_FALSE(filter.HasValidHistory());
    const float pixels[] = {0.2f, 0.6f};
    const auto* result = filter.Apply(pixels, nullptr, nullptr, nullptr, nullptr);
    EXPECT_EQ(result[1], pixels[1]);
}

TEST(Wave11PostProcessShaders_CameraCutStartsFresh)
{
    G::SSAOTemporalFilter filter;
    filter.Initialize(1, 1);
    filter.GetSettings().useVarianceClipping = false;
    ApplyPixel(filter, 1.0f);
    filter.NotifyCameraCut();
    EXPECT_FALSE(filter.HasValidHistory());
    EXPECT_EQ(ApplyPixel(filter, 0.0f), 0.0f);
}

TEST(Wave11PostProcessShaders_WrappedFrameIdDropsHistory)
{
    G::SSAOTemporalFilter filter;
    filter.Initialize(1, 1);
    filter.GetSettings().useVarianceClipping = false;
    filter.BeginFrame(UINT32_MAX);
    ApplyPixel(filter, 0.95f);
    filter.BeginFrame(0);
    EXPECT_FALSE(filter.HasValidHistory());
    EXPECT_EQ(ApplyPixel(filter, 0.125f), 0.125f);
}

TEST(Wave11PostProcessShaders_BadMatrixNeverSeedsHistory)
{
    G::SSAOTemporalFilter filter;
    filter.Initialize(1, 1);
    ApplyPixel(filter, 1.0f);
    std::array<float, 16> matrix{};
    matrix[0] = matrix[5] = matrix[10] = matrix[15] = 1;
    matrix[14] = kInf;
    EXPECT_FALSE(filter.BeginFrame(1, matrix.data()));
    EXPECT_EQ(ApplyPixel(filter, 0.3f), 0.3f);
    EXPECT_FALSE(filter.HasValidHistory());
    matrix[14] = 0;
    EXPECT_TRUE(filter.BeginFrame(2, matrix.data()));
    EXPECT_EQ(ApplyPixel(filter, 0.7f), 0.7f);
}

TEST(Wave11PostProcessShaders_NonfiniteMotion)
{
    G::SSAOTemporalFilter filter;
    filter.Initialize(1, 1);
    ApplyPixel(filter, 0.0f);
    const float current = 0.85f;
    EXPECT_EQ(*filter.Apply(&current, &kNan, &kInf, nullptr, nullptr), current);
    EXPECT_FALSE(filter.HasValidHistory());
}

TEST(Wave11PostProcessShaders_TemporalDepthDiscontinuity)
{
    G::SSAOTemporalFilter filter;
    filter.Initialize(1, 1);
    filter.GetSettings().useVarianceClipping = false;
    ApplyPixel(filter, 0.0f);
    const float current = 0.9f;
    const float previous = 0.0f;
    EXPECT_NEAR(*filter.Apply(&current, nullptr, nullptr, &current, &previous), current, 1e-6f);
    EXPECT_EQ(*filter.Apply(&current, nullptr, nullptr, &kNan, &previous), current);
    EXPECT_FALSE(filter.HasValidHistory());
}

TEST(Wave11PostProcessShaders_SSAORejectsBadInputs)
{
    G::ScreenSpaceEffects effects;
    effects.GetSSAOSettings().power = kInf;
    EXPECT_FALSE(effects.Initialize(16, 16));
    effects.GetSSAOSettings().power = 2.0f;
    effects.SetSSAORadius(kNan);
    effects.SetSSAOIntensity(-kInf);
    EXPECT_TRUE(effects.Initialize(16, 16));
    EXPECT_TRUE(effects.GetSSAOSettings().IsValid());
}

TEST(Wave11PostProcessShaders_SSRStepBudget)
{
    G::ScreenSpaceEffects effects;
    auto& s = effects.GetSSRSettings();
    for (int n : {0, -1, INT32_MAX})
    {
        s.maxSteps = n;
        EXPECT_FALSE(effects.Initialize(4, 4));
    }
    s.maxSteps = 128;
    s.binarySearchSteps = INT32_MAX;
    EXPECT_FALSE(effects.ValidateSettings());
}

TEST(Wave11PostProcessShaders_SSRGeometryAndHistory)
{
    G::ScreenSpaceEffects effects;
    auto& s = effects.GetSSRSettings();
    s.thickness = kInf;
    EXPECT_FALSE(effects.ValidateSettings());
    s = {};
    s.roughnessThreshold = kNan;
    EXPECT_FALSE(effects.ValidateSettings());
    s = {};
    s.temporalBlend = 1.0f;
    EXPECT_FALSE(effects.ValidateSettings());
    s.temporalBlend = 0.98f;
    EXPECT_TRUE(effects.ValidateSettings());
}

TEST(Wave11PostProcessShaders_ContactShadowSettings)
{
    G::ScreenSpaceEffects effects;
    auto& s = effects.GetContactShadowSettings();
    s.stepCount = 0;
    EXPECT_FALSE(effects.ValidateSettings());
    s.stepCount = 16;
    s.thickness = -1;
    EXPECT_FALSE(effects.ValidateSettings());
    s.thickness = kNan;
    EXPECT_FALSE(effects.ValidateSettings());
}

TEST(Wave11PostProcessShaders_LinearDepthBothDirections)
{
    using Effects = G::ScreenSpaceEffects;
    EXPECT_EQ(Effects::LinearizeDepth(0, 1, 100), 1.0f);
    EXPECT_EQ(Effects::LinearizeDepth(1, 1, 100), 100.0f);
    EXPECT_EQ(Effects::LinearizeDepth(0, 1, 100, true), 100.0f);
    EXPECT_EQ(Effects::LinearizeDepth(1, 1, 100, true), 1.0f);
    EXPECT_NEAR(Effects::LinearizeDepth(0.75f, 1, 100), Effects::LinearizeDepth(0.25f, 1, 100, true), 1e-6f);
}

TEST(Wave11PostProcessShaders_LinearDepthInvalidPlanes)
{
    using Effects = G::ScreenSpaceEffects;
    EXPECT_EQ(Effects::LinearizeDepth(1, 0, 10), 0.0f);
    EXPECT_EQ(Effects::LinearizeDepth(0, 5, 2), 5.0f);
    EXPECT_EQ(Effects::LinearizeDepth(kNan, 1, 100), 100.0f);
    EXPECT_TRUE(std::isfinite(Effects::LinearizeDepth(0.5f, 1e20f, kMax)));
}

TEST(Wave11PostProcessShaders_PhaseFunctionExtremes)
{
    for (float g : {-1.0f, 1.0f, kNan, kInf, -kInf})
    {
        for (float cosine : {-1.0f, 1.0f, kNan})
        {
            const float phase = G::FogMath::HenyeyGreenstein(cosine, g);
            EXPECT_TRUE(std::isfinite(phase));
            EXPECT_GT(phase, 0.0f);
        }
    }
}

TEST(Wave11PostProcessShaders_IsotropicPhase)
{
    EXPECT_NEAR(G::FogMath::HenyeyGreenstein(1.0f, 0.0f), 0.07957747f, 1e-6f);
    EXPECT_GT(G::FogMath::HenyeyGreenstein(1.0f, 0.8f), G::FogMath::HenyeyGreenstein(-1.0f, 0.8f));
}

TEST(Wave11PostProcessShaders_BeerLambertMultiplicative)
{
    EXPECT_EQ(G::FogMath::BeerLambert(0), 1.0f);
    EXPECT_NEAR(G::FogMath::BeerLambert(0.4f) * G::FogMath::BeerLambert(0.6f), std::exp(-1.0f), 1e-6f);
    for (float depth : {-kInf, -1.0f, kMax, kInf, kNan})
    {
        EXPECT_TRUE(Unit(G::FogMath::BeerLambert(depth)));
    }
}

TEST(Wave11PostProcessShaders_VolumetricCoefficients)
{
    G::FogSystem fog;
    G::VolumetricFogSettings s;
    s.phaseG = -1.0f;
    s.temporalBlend = 1;
    s.rayMarchSteps = INT32_MAX;
    s.absorptionCoefficient = kInf;
    s.scatteringCoefficient = -1;
    fog.SetVolumetricSettings(s);
    const auto& actual = fog.GetVolumetricSettings();
    EXPECT_LT(std::abs(actual.phaseG), 0.99f);
    EXPECT_EQ(actual.scatteringCoefficient, 0.0f);
    EXPECT_EQ(actual.absorptionCoefficient, 0.0f);
    EXPECT_LE(actual.temporalBlend, 0.98f);
    EXPECT_LE(actual.rayMarchSteps, 256);
}

TEST(Wave11PostProcessShaders_FogDistanceGuards)
{
    G::FogSystem fog;
    ASSERT_TRUE(fog.Initialize());
    fog.SetMode(G::FogMode::Linear);
    fog.SetLinearRange(25, 2);
    EXPECT_GT(fog.GetLinearSettings().end, fog.GetLinearSettings().start);
    EXPECT_TRUE(Unit(fog.ComputeFogFactor(kNan)));
    fog.SetMode(G::FogMode::Exponential);
    fog.SetDensity(kInf);
    EXPECT_TRUE(Unit(fog.ComputeFogFactor(kMax)));
    fog.SetDensity(0.02f);
    EXPECT_NEAR(fog.ComputeFogFactor(50), 1.0f - std::exp(-1.0f), 1e-6f);
}

TEST(Wave11PostProcessShaders_FogHeightAndColor)
{
    G::FogSystem fog;
    fog.SetBaseHeight(kNan);
    fog.SetHeightFalloff(-kInf);
    fog.SetMaxHeight(kInf);
    EXPECT_TRUE(Unit(fog.ComputeHeightFogFactor(kMax, -kMax, kMax)));
    const auto color = fog.ApplyFog({kNan, 0.5f, kInf, 1}, 0.5f);
    EXPECT_TRUE(std::isfinite(color.r) && std::isfinite(color.b));
}

TEST(Wave11PostProcessShaders_FroxelZeroSlicesPreserveLiveGrid)
{
    G::FroxelVolumetricFog fog;
    auto s = SmallGrid();
    ASSERT_TRUE(fog.Initialize(s));
    s.gridDepth = 0;
    EXPECT_FALSE(fog.Initialize(s));
    EXPECT_EQ(fog.GetFroxelCount(), 32u);
    EXPECT_EQ(fog.QueryFog(0.5f, 0.5f, 5).transmittance, 1.0f);
}

TEST(Wave11PostProcessShaders_FroxelPlanesAndInterpolation)
{
    G::FroxelVolumetricFog fog;
    auto s = SmallGrid();
    s.nearPlane = 0;
    s.farPlane = -1;
    s.logDistribution = kNan;
    ASSERT_TRUE(fog.Initialize(s));
    EXPECT_GT(fog.GetSettings().nearPlane, 0.0f);
    EXPECT_GT(fog.GetSettings().farPlane, fog.GetSettings().nearPlane);
    EXPECT_TRUE(std::isfinite(fog.SliceToDepth(UINT32_MAX)));
    EXPECT_TRUE(std::isfinite(fog.DepthToSlice(kNan)));
}

TEST(Wave11PostProcessShaders_FroxelSliceRoundTrip)
{
    G::FroxelVolumetricFog fog;
    auto s = SmallGrid();
    for (float blend : {0.0f, 0.5f, 1.0f})
    {
        s.logDistribution = blend;
        ASSERT_TRUE(fog.Initialize(s));
        float previous = 0;
        for (uint32_t i = 0; i < s.gridDepth; ++i)
        {
            const float depth = fog.SliceToDepth(i);
            EXPECT_GT(depth, previous);
            EXPECT_NEAR(fog.DepthToSlice(depth), static_cast<float>(i) + 0.5f, 0.01f);
            previous = depth;
        }
    }
}

TEST(Wave11PostProcessShaders_FroxelInvalidMedia)
{
    G::FroxelVolumetricFog fog;
    auto s = SmallGrid();
    s.phaseG = 1;
    s.globalDensity = kInf;
    s.globalAbsorption = -1;
    s.globalScattering = kNan;
    ASSERT_TRUE(fog.Initialize(s));
    EXPECT_LT(fog.GetSettings().phaseG, 0.99f);
    EXPECT_EQ(fog.GetSettings().globalAbsorption, 0.0f);
    G::FogVolume volume;
    volume.density = kNan;
    volume.scattering = kInf;
    fog.InjectMedia(&volume, 1);
    fog.Integrate();
    const auto result = fog.QueryFog(kNan, -kInf, kMax);
    EXPECT_EQ(result.transmittance, 1.0f);
    EXPECT_TRUE(std::isfinite(result.fogR));
}

TEST(Wave11PostProcessShaders_FroxelHomogeneousSlab)
{
    G::FroxelVolumetricFog fog;
    const auto s = SmallGrid();
    ASSERT_TRUE(fog.Initialize(s));
    fog.InjectMedia(nullptr, 0);
    fog.Integrate();
    float previous = 1;
    for (uint32_t i = 0; i < s.gridDepth; ++i)
    {
        const float depth = fog.SliceToDepth(i);
        const float transmission = fog.QueryFog(0.5f, 0.5f, depth).transmittance;
        EXPECT_TRUE(Unit(transmission));
        EXPECT_LE(transmission, previous);
        EXPECT_NEAR(transmission, std::exp(-s.globalDensity * (depth - s.nearPlane)), 0.001f);
        previous = transmission;
    }
}

TEST(Wave11PostProcessShaders_FroxelNonfiniteLight)
{
    G::FroxelVolumetricFog fog;
    ASSERT_TRUE(fog.Initialize(SmallGrid()));
    G::FroxelLight light;
    light.radius = kInf;
    light.intensity = kNan;
    fog.InjectMedia(nullptr, 0);
    fog.ScatterLight(&light, 1, kInf, 0, 0);
    fog.TemporalFilter(kNan);
    fog.Integrate();
    const auto result = fog.QueryFog(0.1f, 0.2f, 40);
    EXPECT_TRUE(Unit(result.transmittance));
    EXPECT_TRUE(std::isfinite(result.fogR) && std::isfinite(result.fogG) && std::isfinite(result.fogB));
}

TEST(Wave11PostProcessShaders_OrthogonalBasisAtPoles)
{
    using Vec = std::array<float, 3>;
    auto dot = [](const Vec& a, const Vec& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; };
    for (Vec direction : {Vec{0, 1, 0}, Vec{0, -1, 0}, Vec{}, Vec{kInf, kNan, 0}, Vec{kMax, kMax, 1}})
    {
        const auto b = G::BuildLightBasis(direction);
        EXPECT_NEAR(dot(b.forward, b.forward), 1.0f, 1e-5f);
        EXPECT_NEAR(dot(b.right, b.right), 1.0f, 1e-5f);
        EXPECT_NEAR(dot(b.up, b.up), 1.0f, 1e-5f);
        EXPECT_NEAR(dot(b.right, b.up), 0.0f, 1e-5f);
        EXPECT_NEAR(dot(b.forward, b.up), 0.0f, 1e-5f);
        EXPECT_NEAR(dot(b.forward, b.right), 0.0f, 1e-5f);
    }
}

TEST(Wave11PostProcessShaders_CascadeSplits)
{
    EXPECT_NEAR(G::CascadeSplit(1, 100, 0.5f, -1), 50.5f, 1e-5f);
    EXPECT_NEAR(G::CascadeSplit(1, 100, 0.5f, 2), 10.0f, 1e-5f);
    EXPECT_NEAR(G::CascadeSplit(1, 100, 0.5f, kNan), 30.25f, 1e-5f);
    EXPECT_TRUE(std::isfinite(G::CascadeSplit(kInf, kNan, kInf, kNan)));
    EXPECT_GT(G::CascadeSplit(6, 5, 1, 0), 6.0f);
}

TEST(Wave11PostProcessShaders_SubTexelPanKeepsProjection)
{
    const auto a = G::SnapOrthographicBounds(-8, 8, -4, 4, 1024);
    const float dx = 0.25f * 16 / 1024;
    const float dy = -0.25f * 8 / 1024;
    const auto b = G::SnapOrthographicBounds(-8 + dx, 8 + dx, -4 + dy, 4 + dy, 1024);
    EXPECT_EQ(a.minX, b.minX);
    EXPECT_EQ(a.maxX, b.maxX);
    EXPECT_EQ(a.minY, b.minY);
    EXPECT_EQ(a.maxY, b.maxY);
}

TEST(Wave11PostProcessShaders_SnapsToFinalTexelPitch)
{
    const auto a = G::SnapOrthographicBounds(-7, 9, -9, 7, 1024);
    const float pitch = (a.maxX - a.minX) / 1024;
    const float x = (a.maxX + a.minX) * 0.5f / pitch;
    const float y = (a.maxY + a.minY) * 0.5f / pitch;
    EXPECT_NEAR(x, std::round(x), 1e-4f);
    EXPECT_NEAR(y, std::round(y), 1e-4f);
    EXPECT_LE(a.minX, -7.0f);
    EXPECT_GE(a.maxY, 7.0f);
}

TEST(Wave11PostProcessShaders_BadCascadeBounds)
{
    const auto zero = G::SnapOrthographicBounds(-1, 1, -2, 2, 0);
    EXPECT_TRUE(std::isfinite(zero.minX) && zero.maxX > zero.minX);
    const auto bad = G::SnapOrthographicBounds(kInf, kNan, 1, 1, 2048);
    EXPECT_TRUE(std::isfinite(bad.maxY) && bad.maxY > bad.minY);
}

TEST(Wave11PostProcessShaders_AtlasSizeRejection)
{
    G::ShadowAtlas atlas;
    EXPECT_FALSE(atlas.Initialize(UINT32_MAX, 128));
    EXPECT_FALSE(atlas.Initialize(512, 0));
    ASSERT_TRUE(atlas.Initialize(512, 128));
    EXPECT_FALSE(atlas.RequestTile(7, 1, 0));
    EXPECT_FALSE(atlas.RequestTile(7, 1, UINT32_MAX));
    EXPECT_EQ(atlas.GetMetrics().totalTiles, 0u);
}

TEST(Wave11PostProcessShaders_PowerOfTwoAndDuplicateLight)
{
    G::ShadowAtlas atlas;
    ASSERT_TRUE(atlas.Initialize(1024, 128));
    ASSERT_TRUE(atlas.RequestTile(0, 1, 513));
    ASSERT_TRUE(atlas.RequestTile(0, 2, 256));
    ASSERT_TRUE(atlas.GetTile(0) != nullptr);
    EXPECT_EQ(atlas.GetTile(0)->size, 1024u);
    EXPECT_EQ(atlas.GetTile(0)->priority, 2.0f);
    EXPECT_EQ(atlas.GetMetrics().activeTiles, 1u);
}

TEST(Wave11PostProcessShaders_NonPowerOfTwoAtlasAcceptsLargeTiles)
{
    for (const uint32_t desiredSize : {900u, 1000u})
    {
        G::ShadowAtlas atlas;
        ASSERT_TRUE(atlas.Initialize(1000, 100));
        ASSERT_TRUE(atlas.RequestTile(7, 1, desiredSize));
        ASSERT_TRUE(atlas.GetTile(7) != nullptr);
        EXPECT_EQ(atlas.GetTile(7)->x, 0u);
        EXPECT_EQ(atlas.GetTile(7)->y, 0u);
        EXPECT_EQ(atlas.GetTile(7)->size, 1000u);
        EXPECT_EQ(atlas.GetMetrics().totalTiles, 1u);
        EXPECT_EQ(atlas.GetMetrics().utilization, 1.0f);
        EXPECT_FALSE(atlas.RequestTile(8, 2, 1001));
        EXPECT_EQ(atlas.GetMetrics().totalTiles, 1u);
        atlas.ReleaseTile(7);
        EXPECT_EQ(atlas.GetMetrics().totalTiles, 0u);
        ASSERT_TRUE(atlas.RequestTile(8, 2, desiredSize));
        EXPECT_EQ(atlas.GetMetrics().utilization, 1.0f);
    }

    G::ShadowAtlas partialGrid;
    ASSERT_TRUE(partialGrid.Initialize(1024, 300));
    EXPECT_FALSE(partialGrid.RequestTile(7, 1, 901));
    ASSERT_TRUE(partialGrid.RequestTile(7, 1, 900));
    ASSERT_TRUE(partialGrid.GetTile(7) != nullptr);
    EXPECT_EQ(partialGrid.GetTile(7)->size, 900u);
}

TEST(Wave11PostProcessShaders_InvalidPriorityPreservesAllocation)
{
    G::ShadowAtlas atlas;
    ASSERT_TRUE(atlas.Initialize(512, 128));
    ASSERT_TRUE(atlas.RequestTile(UINT32_MAX, 1, 128));
    EXPECT_FALSE(atlas.RequestTile(UINT32_MAX, kNan, 256));
    EXPECT_FALSE(atlas.RequestTile(7, kInf, 128));
    ASSERT_TRUE(atlas.GetTile(UINT32_MAX) != nullptr);
    EXPECT_EQ(atlas.GetTile(UINT32_MAX)->priority, 1.0f);
    EXPECT_EQ(atlas.GetMetrics().totalTiles, 1u);
}

TEST(Wave11PostProcessShaders_ExhaustionIsAtomic)
{
    G::ShadowAtlas atlas;
    ASSERT_TRUE(atlas.Initialize(512, 256));
    for (uint32_t i = 0; i < 4; ++i)
    {
        ASSERT_TRUE(atlas.RequestTile(i, 0.5f, 256));
    }
    atlas.BeginFrame();
    ASSERT_TRUE(atlas.RequestTile(1, 0.5f, 256));
    EXPECT_FALSE(atlas.RequestTile(5, 2, 512));
    EXPECT_EQ(atlas.GetMetrics().totalTiles, 4u);
    EXPECT_TRUE(atlas.GetTile(0) != nullptr && atlas.GetTile(3) != nullptr);
}

TEST(Wave11PostProcessShaders_InactiveTileEviction)
{
    G::ShadowAtlas atlas;
    ASSERT_TRUE(atlas.Initialize(512, 256));
    for (uint32_t i = 0; i < 4; ++i)
    {
        ASSERT_TRUE(atlas.RequestTile(i, 0.5f, 256));
    }
    atlas.BeginFrame();
    ASSERT_TRUE(atlas.RequestTile(9, 2, 512));
    EXPECT_TRUE(atlas.GetTile(0) == nullptr && atlas.GetTile(3) == nullptr);
    EXPECT_EQ(atlas.GetMetrics().totalTiles, 1u);
    EXPECT_EQ(atlas.GetMetrics().utilization, 1.0f);
}

TEST(Wave11PostProcessShaders_StaleReleaseDoesNotFreeReplacement)
{
    G::ShadowAtlas atlas;
    ASSERT_TRUE(atlas.Initialize(256, 256));
    ASSERT_TRUE(atlas.RequestTile(0, 1, 256));
    for (int i = 0; i < 11; ++i)
    {
        atlas.BeginFrame();
        atlas.EndFrame();
    }
    EXPECT_TRUE(atlas.GetTile(0) == nullptr);
    ASSERT_TRUE(atlas.RequestTile(2, 1, 256));
    atlas.ReleaseTile(0);
    EXPECT_FALSE(atlas.RequestTile(3, 2, 256));
    EXPECT_TRUE(atlas.GetTile(2) != nullptr);
}

TEST(Wave11PostProcessShaders_ShippedGTAOLoopBounds)
{
    const auto source = Source("Shaders/HLSL/GTAOPS.hlsl");
    EXPECT_TRUE(source.contains("clamp(params0.w, 1.0, 16.0)"));
    EXPECT_TRUE(source.contains("clamp(params1.z, 1.0, 16.0)"));
    EXPECT_TRUE(source.contains("max(params1.xy, 1.0)"));
}

TEST(Wave11PostProcessShaders_SSAOPerspectiveDivide)
{
    for (const auto* path : {"Shaders/HLSL/SSAO.hlsl", "Shaders/GLSL/SSAO.glsl"})
    {
        const auto source = Source(path);
        const auto guard = source.find("abs(v.w) < 1e-6");
        const auto divide = source.find("viewZ = v.z / v.w");
        EXPECT_TRUE(guard < divide && divide != std::string::npos);
        EXPECT_TRUE(source.contains("ViewDepth("));
    }
}

TEST(Wave11PostProcessShaders_GlslFiniteSdrContract)
{
    const auto source = Source("Shaders/GLSL/PostProcess.glsl");
    EXPECT_TRUE(source.contains("isnan(value) || isinf(value)"));
    EXPECT_TRUE(source.contains("pow(clamp(color, 0.0, 1.0)"));
    EXPECT_TRUE(source.contains("1.0 - smoothstep(radius - max(strength"));
}

TEST(Wave11PostProcessShaders_EvictionKeepsNonPowerOfTwoCellPitch)
{
    G::ShadowAtlas atlas;
    ASSERT_TRUE(atlas.Initialize(1024, 300));
    for (uint32_t i = 0; i < 9; ++i)
    {
        ASSERT_TRUE(atlas.RequestTile(i, 1, 1));
    }
    atlas.BeginFrame();
    ASSERT_TRUE(atlas.RequestTile(10, 2, 512));
    ASSERT_TRUE(atlas.GetTile(10) != nullptr);
    EXPECT_EQ(atlas.GetTile(10)->size, 600u);
    EXPECT_EQ(atlas.GetMetrics().totalTiles, 6u);
}

TEST(Wave11PostProcessShaders_ShadowDepthRangeFromProjection)
{
    const auto standard = G::ProjectionDepthRange(100.0f / 99.0f, -100.0f / 99.0f);
    const auto reversed = G::ProjectionDepthRange(-1.0f / 99.0f, 100.0f / 99.0f);
    EXPECT_NEAR(standard[0], 1.0f, 1e-5f);
    EXPECT_NEAR(standard[1], 100.0f, 0.001f);
    EXPECT_NEAR(reversed[0], standard[0], 1e-5f);
    EXPECT_NEAR(reversed[1], standard[1], 0.001f);
    for (const auto& planes :
         {G::ProjectionDepthRange(1, -1), G::ProjectionDepthRange(0, 1), G::ProjectionDepthRange(kNan, kInf)})
    {
        EXPECT_TRUE(std::isfinite(planes[0]) && std::isfinite(planes[1]));
        EXPECT_GT(planes[1], planes[0]);
    }
}

TEST(Wave11PostProcessShaders_PCSSRejectsInvalidFrustum)
{
    G::PCSSShadowEvaluator evaluator;
    G::PCSSSettings settings;
    settings.nearPlane = 0;
    settings.lightSize = kInf;
    evaluator.SetSettings(settings);
    EXPECT_GT(evaluator.GetSettings().nearPlane, 0.0f);
    EXPECT_TRUE(std::isfinite(evaluator.GetSettings().lightSize));
    EXPECT_EQ(evaluator.Evaluate(nullptr, 0, 0, 0, 0, 1), 1.0f);
    EXPECT_TRUE(std::isfinite(evaluator.EstimatePenumbra(1, kNan)));
}

TEST(Wave11PostProcessShaders_PCSSZeroDepthAndSampleCount)
{
    G::PCSSShadowEvaluator evaluator;
    G::PCSSSettings settings;
    settings.pcfSamples = 0;
    settings.blockerSearchSamples = INT32_MAX;
    evaluator.SetSettings(settings);
    EXPECT_GT(evaluator.GetSettings().pcfSamples, 0);
    EXPECT_LE(evaluator.GetSettings().blockerSearchSamples, G::PCSSSamplePattern::kMaxSamples);
    const float depth = 0.0f;
    EXPECT_EQ(evaluator.Evaluate(&depth, 1, 1, 0.5f, 0.5f, 0.75f), 0.0f);
    EXPECT_EQ(evaluator.Evaluate(&depth, 1, 1, kInf, 0.5f, 0.75f), 1.0f);
}

TEST(Wave11PostProcessShaders_TemporalCompositeSource)
{
    const auto shader = Source("Shaders/HLSL/RayTracing/RTComposite.hlsl");
    EXPECT_TRUE(shader.contains("clamp(TemporalBlend, 0.0, 0.98)"));
    EXPECT_TRUE(shader.find("!all(isfinite(history.rgb))") < shader.find("lerp(result, history.rgb"));
}

TEST(Wave11PostProcessShaders_RayReprojectionGuard)
{
    for (const auto* path : {"Shaders/HLSL/RayTracing/DXRAO.hlsl", "Shaders/HLSL/RayTracing/DXRShadows.hlsl"})
    {
        const auto shader = Source(path);
        const auto guard = shader.find("abs(worldPos.w) < 1e-6");
        const auto divide = shader.find("worldPos /= worldPos.w");
        EXPECT_TRUE(guard < divide && divide != std::string::npos);
        EXPECT_TRUE(shader.contains("clamp(SamplesPerPixel, 1, 64)"));
    }
}

TEST(Wave11PostProcessShaders_TiledNoiseHasSeparateAllocationLimit)
{
    G::ScreenSpaceEffects effects;
    effects.GetSSAOSettings().noiseSize = 16384;
    EXPECT_FALSE(effects.Initialize(1, 1));
    EXPECT_TRUE(effects.GenerateNoiseTexture(16384).empty());
    effects.GetSSAOSettings().noiseSize = 4;
    effects.SetSSAORadius(0);
    EXPECT_TRUE(effects.Initialize(1, 1));
}

TEST(Wave11PostProcessShaders_TranslatedLightSpaceOrigin)
{
    const auto a = G::SnapOrthographicBounds(-8, 8, -4, 4, 1024, 1024.0f, -512.0f);
    const auto b = G::SnapOrthographicBounds(-8, 8, -4, 4, 1024, 1024.001f, -512.001f);
    EXPECT_EQ(a.minX, b.minX);
    EXPECT_EQ(a.maxX, b.maxX);
    EXPECT_EQ(a.minY, b.minY);
    EXPECT_EQ(a.maxY, b.maxY);
    EXPECT_GT(a.minX, 1000.0f);
}

#ifdef SPARK_PLATFORM_WINDOWS
TEST(Wave11PostProcessShaders_WarpInvalidReprojection)
{
    // Supply the homogeneous coordinates directly after the matrix multiply. Both SSAO
    // implementations use the same scalar/vector intrinsics here. Execute their original
    // statements as HLSL, along with the DXR early returns, without requiring a DXR GPU.
    const XMFLOAT4 positions[] = {{0, 0, 6, 2},         {0, 0, 6, -2},     {0, 0, 1, 0},
                                  {0, 0, 1, 5e-7f},     {0, 0, 1, -5e-7f}, {0, 0, 1e34f, 2e-6f},
                                  {1e34f, 0, 0, 2e-6f}, {0, 0, kNan, 1},   {kInf, 0, 0, 1}};
    constexpr UINT count = static_cast<UINT>(std::size(positions));
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ASSERT_TRUE(SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION,
                                            device.GetAddressOf(), nullptr, context.GetAddressOf())));
    ComPtr<ID3D11Buffer> inputs, output, staging;
    D3D11_BUFFER_DESC desc{};
    desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    desc.ByteWidth = sizeof(positions);
    D3D11_SUBRESOURCE_DATA data{positions, 0, 0};
    ASSERT_TRUE(SUCCEEDED(device->CreateBuffer(&desc, &data, inputs.GetAddressOf())));
    desc.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
    desc.ByteWidth = count * sizeof(float);
    desc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
    desc.StructureByteStride = sizeof(float);
    ASSERT_TRUE(SUCCEEDED(device->CreateBuffer(&desc, nullptr, output.GetAddressOf())));
    ComPtr<ID3D11UnorderedAccessView> view;
    ASSERT_TRUE(SUCCEEDED(device->CreateUnorderedAccessView(output.Get(), nullptr, view.GetAddressOf())));
    desc = {};
    desc.ByteWidth = count * sizeof(float);
    desc.Usage = D3D11_USAGE_STAGING;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ASSERT_TRUE(SUCCEEDED(device->CreateBuffer(&desc, nullptr, staging.GetAddressOf())));

    for (const char* path : {"Shaders/HLSL/SSAO.hlsl", "Shaders/GLSL/SSAO.glsl", "Shaders/HLSL/RayTracing/DXRAO.hlsl",
                             "Shaders/HLSL/RayTracing/DXRShadows.hlsl"})
    {
        const auto shader = Source(path);
        const bool ray = std::string_view(path).contains("/RayTracing/");
        const auto assignment = shader.find(ray ? "float4 worldPos =" : " v =");
        ASSERT_NE(assignment, std::string::npos);
        const auto start = shader.find(';', assignment);
        ASSERT_NE(start, std::string::npos);
        const auto end = shader.find(ray ? "int samples =" : "\n}", start);
        ASSERT_NE(end, std::string::npos);
        const auto body = shader.substr(start + 1, end - start - 1);
        std::string probe = "cbuffer Inputs : register(b0) { float4 positions[" + std::to_string(count) +
                            "]; };\nRWStructuredBuffer<float> result : register(u0);\n";
        // A rejected projection writes full visibility. Return the divided z as a
        // distinguishable marker when execution would continue to sampling/tracing.
        if (ray)
        {
            probe += R"(
                #define OutputAO result
                #define OutputShadows result
                [numthreads(1,1,1)] void Probe(uint launchIndex : SV_DispatchThreadID) {
                    float4 worldPos = positions[launchIndex];
                    float3 normal = float3(0, 0, 1);
            )" + body +
                     "result[launchIndex] = worldPos.z; }";
        }
        else
        {
            probe += "bool Project(float4 v, out float viewZ) {" + body + R"(
                }
                [numthreads(1,1,1)] void Probe(uint i : SV_DispatchThreadID) {
                    float z;
                    result[i] = Project(positions[i], z) ? z : 1.0;
                }
            )";
        }
        ComPtr<ID3DBlob> code, errors;
        const HRESULT hr = D3DCompile(probe.data(), probe.size(), path, nullptr, nullptr, "Probe", "cs_5_0",
                                      D3DCOMPILE_IEEE_STRICTNESS, 0, code.GetAddressOf(), errors.GetAddressOf());
        if (FAILED(hr) && errors)
        {
            std::cerr << static_cast<const char*>(errors->GetBufferPointer());
        }
        ASSERT_TRUE(SUCCEEDED(hr));
        ComPtr<ID3D11ComputeShader> compute;
        ASSERT_TRUE(SUCCEEDED(device->CreateComputeShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr,
                                                          compute.GetAddressOf())));
        const UINT sentinel[] = {0xffffffffu, 0xffffffffu, 0xffffffffu, 0xffffffffu};
        context->ClearUnorderedAccessViewUint(view.Get(), sentinel);
        context->CSSetShader(compute.Get(), nullptr, 0);
        context->CSSetConstantBuffers(0, 1, inputs.GetAddressOf());
        context->CSSetUnorderedAccessViews(0, 1, view.GetAddressOf(), nullptr);
        context->Dispatch(count, 1, 1);
        context->ClearState();
        context->CopyResource(staging.Get(), output.Get());
        D3D11_MAPPED_SUBRESOURCE mapped{};
        ASSERT_TRUE(SUCCEEDED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped)));
        const auto* values = static_cast<const float*>(mapped.pData);
        // SSAO only divides z. An overflowing x invalidates the ray origin alone.
        const float expected[] = {3, -3, 1, 1, 1, 1, ray ? 1.0f : 0.0f, 1, 1};
        static_assert(std::size(expected) == count);
        for (UINT i = 0; i < count; ++i)
        {
            EXPECT_EQ(values[i], expected[i]);
        }
        context->Unmap(staging.Get(), 0);
    }
}

TEST(Wave11PostProcessShaders_WarpLutReadback)
{
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ASSERT_TRUE(SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION,
                                            device.GetAddressOf(), nullptr, context.GetAddressOf())));

    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = desc.Height = desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    const uint32_t blue = 0xffff0000u;
    D3D11_SUBRESOURCE_DATA data{&blue, 4, 4};
    ComPtr<ID3D11Texture2D> input, output, readback;
    ComPtr<ID3D11ShaderResourceView> scene, lut;
    ComPtr<ID3D11RenderTargetView> target;
    ASSERT_TRUE(SUCCEEDED(device->CreateTexture2D(&desc, &data, input.GetAddressOf())));
    ASSERT_TRUE(SUCCEEDED(device->CreateShaderResourceView(input.Get(), nullptr, scene.GetAddressOf())));
    desc.BindFlags = D3D11_BIND_RENDER_TARGET;
    ASSERT_TRUE(SUCCEEDED(device->CreateTexture2D(&desc, nullptr, output.GetAddressOf())));
    ASSERT_TRUE(SUCCEEDED(device->CreateRenderTargetView(output.Get(), nullptr, target.GetAddressOf())));
    desc.BindFlags = 0;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ASSERT_TRUE(SUCCEEDED(device->CreateTexture2D(&desc, nullptr, readback.GetAddressOf())));

    D3D11_TEXTURE3D_DESC cube{};
    cube.Width = cube.Height = cube.Depth = 2;
    cube.MipLevels = 1;
    cube.Format = desc.Format;
    cube.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    std::array<uint32_t, 8> red{};
    red.fill(0xff0000ffu);
    data = {red.data(), 8, 16};
    ComPtr<ID3D11Texture3D> texture;
    ASSERT_TRUE(SUCCEEDED(device->CreateTexture3D(&cube, &data, texture.GetAddressOf())));
    ASSERT_TRUE(SUCCEEDED(device->CreateShaderResourceView(texture.Get(), nullptr, lut.GetAddressOf())));

    // Both production passes should mix the blue scene and red LUT equally.
    const auto checkPurple = [&]()
    {
        context->CopyResource(readback.Get(), output.Get());
        D3D11_MAPPED_SUBRESOURCE mapped{};
        ASSERT_TRUE(SUCCEEDED(context->Map(readback.Get(), 0, D3D11_MAP_READ, 0, &mapped)));
        const auto* pixel = static_cast<const uint8_t*>(mapped.pData);
        EXPECT_NEAR(static_cast<float>(pixel[0]), 127.5f, 1.0f);
        EXPECT_EQ(static_cast<int>(pixel[1]), 0);
        EXPECT_NEAR(static_cast<float>(pixel[2]), 127.5f, 1.0f);
        context->Unmap(readback.Get(), 0);
    };

    G::PostProcessingPipeline pipeline;
    pipeline.SetDevice(device.Get(), context.Get());
    ASSERT_TRUE(pipeline.Initialize(1, 1));
    pipeline.SetInputSRV(scene.Get());
    pipeline.SetOutputRTV(target.Get());
    pipeline.SetEffectEnabled(G::PostProcessPass::ColorGrading, true);
    pipeline.GetColorGradingSettings().lutWeight = 0.5f;
    ASSERT_TRUE(pipeline.SetColorGradingLUT(lut.Get()));
    EXPECT_FALSE(pipeline.SetColorGradingLUT(scene.Get()));
    const D3D11_VIEWPORT viewport{0, 0, 1, 1, 0, 1};
    context->RSSetViewports(1, &viewport);
    pipeline.Process();
    pipeline.Render();
    EXPECT_EQ(pipeline.GetActivePassCount(), 1);
    checkPurple();
    pipeline.Shutdown();

    const float black[4]{};
    context->ClearRenderTargetView(target.Get(), black);
    G::TonemapColorGrading grading;
    ASSERT_TRUE(grading.Initialize(device.Get(), context.Get(), 1, 1));
    grading.GetTonemapSettings().enabled = false;
    grading.GetColorGradingSettings().enabled = true;
    grading.GetColorGradingSettings().lutWeight = 0.5f;
    ASSERT_TRUE(grading.SetColorGradingLUT(lut.Get()));
    grading.Execute(scene.Get(), nullptr, target.Get(), 0);
    checkPurple();
    grading.Shutdown();
}
#endif
