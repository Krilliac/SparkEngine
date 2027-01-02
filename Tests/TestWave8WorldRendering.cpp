#include "TestFramework.h"
#include "TestWarnings.h"

#include "Graphics/RenderPipeline.h"
#include "Graphics/WeatherSystem.h"
#include "Graphics/WorldBasicRenderer.h"

#include <cmath>
#include <cstring>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#ifdef SPARK_PLATFORM_WINDOWS
#include "Engine/ECS/Components.h"
#include "Graphics/GraphicsEngine.h"
#include "Graphics/LightingSystem.h"
#include "Graphics/Shader.h"
#include <d3d11.h>
#include <wrl/client.h>
#endif

namespace
{
    using Spark::WeatherSystem;
    using Spark::WeatherType;
    using Spark::Graphics::RenderGraph;
    using Spark::Graphics::RenderPipeline;
    using Phase = RenderPipeline::PassPhase;
    using Mode = RenderPipeline::ExecutionMode;

    constexpr float kNan = std::numeric_limits<float>::quiet_NaN();
    constexpr float kInf = std::numeric_limits<float>::infinity();
    constexpr float kMax = std::numeric_limits<float>::max();

    void CheckWeather(const WeatherSystem& weather)
    {
        const auto& s = weather.GetCurrentState();
        EXPECT_TRUE(s.type >= WeatherType::Clear && s.type < WeatherType::Count);
        for (float v : {s.intensity, s.windGustiness, s.fogDensity, s.wetness, s.snowCoverage,
                        weather.GetTransitionProgress(), weather.GetLightningFlash()})
        {
            EXPECT_TRUE(v >= 0.0f && v <= 1.0f);
        }
        for (float v : {s.windSpeed, weather.GetEffectiveWindSpeed(), s.precipitationRate, s.precipitationSize,
                        s.fogStartDistance, s.fogEndDistance, s.ambientMultiplier, s.directionalMultiplier,
                        s.lightningFrequency, s.thunderDelay, s.skyTint.x, s.skyTint.y, s.skyTint.z, s.skyTint.w,
                        s.fogColor.x, s.fogColor.y, s.fogColor.z, s.fogColor.w})
        {
            EXPECT_TRUE(std::isfinite(v) && v >= 0.0f);
        }
        const auto& d = s.windDirection;
        EXPECT_NEAR(d.x * d.x + d.y * d.y + d.z * d.z, 1.0f, 1.0e-5f);
    }

    TEST(Wave8WorldRendering_WeatherInvalidStepsDoNotAdvance)
    {
        WeatherSystem weather;
        weather.SetWeather(WeatherType::Storm, 1.0f, 4.0f);
        weather.Update(1.0f);
        const float speed = weather.GetEffectiveWindSpeed();
        for (float dt : {kNan, kInf, -kInf, -1.0f, 0.0f})
        {
            weather.Update(dt);
            EXPECT_EQ(weather.GetTransitionProgress(), 0.25f);
            EXPECT_EQ(weather.GetEffectiveWindSpeed(), speed);
            CheckWeather(weather);
        }
        weather.Update(3.0f);
        EXPECT_FALSE(weather.IsTransitioning());
    }

    TEST(Wave8WorldRendering_WeatherImmediateCompletionNotifiesOnce)
    {
        for (float duration : {0.0f, kNan, kInf, -kInf})
        {
            WeatherSystem weather;
            int calls = 0;
            weather.SetOnWeatherChanged(
                [&](WeatherType before, WeatherType after)
                {
                    EXPECT_TRUE(before == WeatherType::Clear);
                    EXPECT_TRUE(after == WeatherType::Rain);
                    ++calls;
                });
            weather.SetWeather(WeatherType::Rain, 0.5f, duration);
            EXPECT_EQ(calls, 1);
            EXPECT_FALSE(weather.IsTransitioning());
            EXPECT_EQ(weather.GetTransitionProgress(), 1.0f);
            EXPECT_EQ(weather.GetCurrentState().precipitationRate, 250.0f);
            EXPECT_NEAR(weather.GetCurrentState().wetness, 0.4f, 1.0e-6f);
            weather.Update(0.5f);
            EXPECT_EQ(calls, 1);
            CheckWeather(weather);
        }

        WeatherSystem clampedNegative;
        int clampedCalls = 0;
        clampedNegative.SetOnWeatherChanged([&](WeatherType, WeatherType) { ++clampedCalls; });
        clampedNegative.SetWeather(WeatherType::Rain, 0.5f, -1.0f);
        EXPECT_TRUE(clampedNegative.IsTransitioning());
        clampedNegative.Update(0.005f);
        EXPECT_TRUE(clampedNegative.IsTransitioning());
        clampedNegative.Update(0.005f);
        EXPECT_FALSE(clampedNegative.IsTransitioning());
        EXPECT_EQ(clampedCalls, 1);
        CheckWeather(clampedNegative);
    }

    TEST(Wave8WorldRendering_WeatherAllPresetPairs)
    {
        for (int from = 0; from < static_cast<int>(WeatherType::Count); ++from)
        {
            for (int to = 0; to < static_cast<int>(WeatherType::Count); ++to)
            {
                WeatherSystem weather;
                weather.SetWeather(static_cast<WeatherType>(from), -1.0f, 0.0f);
                const auto type = static_cast<WeatherType>(to);
                weather.SetWeather(type, -1.0f, 2.0f);
                weather.Update(1.0f);
                EXPECT_TRUE(weather.IsTransitioning());
                CheckWeather(weather);
                weather.Update(1.0f);
                EXPECT_FALSE(weather.IsTransitioning());
                EXPECT_TRUE(weather.GetCurrentState().type == type);
                EXPECT_EQ(weather.GetCurrentState().intensity, Spark::GetWeatherPreset(type).intensity);
                CheckWeather(weather);
            }
        }
    }

    TEST(Wave8WorldRendering_CloudyAndInvalidPresets)
    {
        WeatherSystem weather;
        weather.SetWeather(WeatherType::Cloudy, kNan, 0.0f);
        EXPECT_EQ(weather.GetCurrentState().intensity, 0.3f);
        EXPECT_EQ(weather.GetCurrentState().fogDensity, 0.05f);
        EXPECT_EQ(weather.GetCurrentState().precipitationRate, 0.0f);
        for (auto type : {static_cast<WeatherType>(-1), WeatherType::Count, static_cast<WeatherType>(999)})
        {
            weather.SetWeather(type, -1.0f, 0.0f);
            EXPECT_TRUE(weather.GetCurrentState().type == WeatherType::Clear);
            EXPECT_TRUE(weather.GetTargetState().type == WeatherType::Clear);
            CheckWeather(weather);
        }
    }

    TEST(Wave8WorldRendering_IntensityClampingAndInvalidOverrides)
    {
        WeatherSystem weather;
        for (float invalid : {kNan, kInf, -kInf})
        {
            weather.SetWeather(WeatherType::Snow, invalid, 0.0f);
            weather.SetIntensity(invalid);
            EXPECT_EQ(weather.GetCurrentState().intensity, 0.6f);
            EXPECT_EQ(weather.GetTargetState().intensity, 0.6f);
            CheckWeather(weather);
        }
        weather.SetIntensity(4.0f);
        EXPECT_EQ(weather.GetCurrentState().intensity, 1.0f);
        weather.SetIntensity(-1.0f);
        EXPECT_EQ(weather.GetCurrentState().intensity, 0.0f);
    }

    TEST(Wave8WorldRendering_WindFallbackAndSpeed)
    {
        WeatherSystem weather;
        for (float bad : {0.0f, kInf, -kInf, kNan})
        {
            weather.SetWind(0.0f, bad, 0.0f, bad);
            EXPECT_EQ(weather.GetCurrentState().windDirection.x, 1.0f);
            EXPECT_EQ(weather.GetTargetState().windDirection.y, 0.0f);
            EXPECT_EQ(weather.GetEffectiveWindSpeed(), 0.0f);
            CheckWeather(weather);
        }
        weather.SetWind(0.0f, 3.0f, 4.0f, -1.0f);
        EXPECT_NEAR(weather.GetCurrentState().windDirection.y, 0.6f, 1.0e-6f);
        EXPECT_NEAR(weather.GetCurrentState().windDirection.z, 0.8f, 1.0e-6f);
        EXPECT_EQ(weather.GetEffectiveWindSpeed(), 0.0f);
    }

    TEST(Wave8WorldRendering_OpposingWindMidpointAndHugeStep)
    {
        WeatherSystem weather;
        weather.SetWind(-1.0f, 0.0f, 0.0f, 10.0f);
        weather.SetWeather(WeatherType::Storm, 1.0f, 1.0f);
        weather.Update(0.5f);
        EXPECT_EQ(weather.GetCurrentState().windDirection.x, 1.0f);
        CheckWeather(weather);
        weather.Update(kMax);
        weather.SetWind(kMax, kMax, kMax, kMax);
        weather.Update(kMax);
        CheckWeather(weather);
        weather.SetWeather(WeatherType::Clear, -1.0f, 0.0f);
        EXPECT_EQ(weather.GetLightningFlash(), 0.0f);
        EXPECT_EQ(weather.GetEffectiveWindSpeed(), 0.0f);
    }

    TEST(Wave8WorldRendering_SnapSynchronizesFog)
    {
        Spark::Graphics::FogSystem fog;
        WeatherSystem weather;
        weather.SetFogSystem(&fog);
        weather.SetWeather(WeatherType::Fog, -1.0f, 0.0f);
        EXPECT_TRUE(fog.IsEnabled());
        EXPECT_EQ(fog.GetDensity(), weather.GetCurrentState().fogDensity);
        weather.SetWeather(WeatherType::Clear, -1.0f, -1.0f);
        weather.Update(0.01f);
        EXPECT_FALSE(fog.IsEnabled());
    }

    TEST(Wave8WorldRendering_TargetDimensionsAreAtomic)
    {
        RenderPipeline pipeline;
        EXPECT_FALSE(pipeline.Resize(100, 200));
        ASSERT_TRUE(pipeline.InitializeForAnalysis());
        ASSERT_TRUE(pipeline.Resize(640, 480));
        for (double invalid : {0.0, -1.0, 0.5, 100.5, 16385.0, 4294967296.0, double(kInf), double(kNan)})
        {
            EXPECT_FALSE(pipeline.Resize(invalid, 720));
            EXPECT_FALSE(pipeline.Resize(1280, invalid));
            EXPECT_EQ(pipeline.GetWidth(), 640u);
            EXPECT_EQ(pipeline.GetHeight(), 480u);
        }
        EXPECT_TRUE(pipeline.Resize(16384, 16384));
        EXPECT_TRUE(pipeline.Resize(1, 1));
    }

    TEST(Wave8WorldRendering_LightParameters)
    {
        for (float bad : {kInf, -kInf, kNan, -1.0f, 0.0f})
        {
            EXPECT_EQ(RenderPipeline::LightIntensity(bad), 0.0f);
            EXPECT_EQ(RenderPipeline::LightRange(bad), 1.0f);
        }
        EXPECT_EQ(RenderPipeline::LightIntensity(2.0f), 2.0f);
        EXPECT_EQ(RenderPipeline::LightRange(15.0f), 15.0f);
    }

    TEST(Wave8WorldRendering_LightDirectionNormalizesSafely)
    {
        for (float bad : {kInf, -kInf, kNan, 0.0f})
        {
            const auto light = RenderPipeline::NormalizeLightDirection({bad, 0.0f, 0.0f});
            EXPECT_EQ(light.x, 0.0f);
            EXPECT_EQ(light.y, -1.0f);
            EXPECT_EQ(light.z, 0.0f);
        }
        const auto light = RenderPipeline::NormalizeLightDirection({kMax, 0.0f, kMax});
        EXPECT_NEAR(light.x, 0.70710678f, 1.0e-6f);
        EXPECT_EQ(light.x, light.z);
    }

    DirectX::XMMATRIX Perspective(float x, float y, float depth, float offset)
    {
        DirectX::XMFLOAT4X4 p{};
        p.m[0][0] = x;
        p.m[1][1] = y;
        p.m[2][2] = depth;
        p.m[2][3] = 1.0f;
        p.m[3][2] = offset;
        p.m[3][3] = 0.0f;
        return DirectX::XMLoadFloat4x4(&p);
    }

    TEST(Wave8WorldRendering_PerspectiveRejectsBadAspectFovAndPlanes)
    {
        EXPECT_TRUE(RenderPipeline::IsValidProjection(Perspective(1, 2, 1.001f, -0.1f)));
        EXPECT_FALSE(RenderPipeline::IsValidProjection(Perspective(0.0001f, 2, 1.001f, -0.1f)));
        EXPECT_FALSE(RenderPipeline::IsValidProjection(Perspective(1, kInf, 1.001f, -0.1f)));
        EXPECT_FALSE(RenderPipeline::IsValidProjection(Perspective(1.0e6f, 1.0e6f, 1.001f, -0.1f)));
        EXPECT_FALSE(RenderPipeline::IsValidProjection(Perspective(1, 2, 1.001f, 0.1f)));
        EXPECT_FALSE(RenderPipeline::IsValidProjection(Perspective(1, 2, -0.5f, 1.0f)));
        EXPECT_FALSE(RenderPipeline::IsValidProjection(Perspective(1, 2, kNan, -0.1f)));
    }

    void AddTrace(RenderPipeline& pipeline, std::vector<int>& calls, const std::string& name, Phase phase, int id,
                  int priority = 0)
    {
        pipeline.RegisterPass(
            name, phase,
            [name, id, &calls](RenderGraph& graph)
            {
                graph.AddPass(
                    name, Spark::Graphics::RenderGraphPassType::Graphics, [](Spark::Graphics::RenderGraphBuilder&) {},
                    [id, &calls](const Spark::Graphics::RenderGraphResourceRegistry&) { calls.push_back(id); });
            },
            priority);
    }

    TEST(Wave8WorldRendering_PassOrderAcrossModesAndResize)
    {
        RenderPipeline pipeline;
        ASSERT_TRUE(pipeline.InitializeForAnalysis());
        std::vector<int> calls;
        AddTrace(pipeline, calls, "last", Phase::UI, 4);
        AddTrace(pipeline, calls, "tie1", Phase::Geometry, 2);
        AddTrace(pipeline, calls, "tie2", Phase::Geometry, 3);
        AddTrace(pipeline, calls, "first", Phase::Geometry, 1, -1);
        AddTrace(pipeline, calls, "disabled", Phase::Shadow, 5);
        pipeline.SetPassEnabled("disabled", false);
        pipeline.RegisterPass("empty", Phase::Lighting, {});
        AddTrace(pipeline, calls, "invalid", Phase::Count, 6);
        const std::vector<int> expected{1, 2, 3, 4};
        for (Mode mode : {Mode::Sequential, Mode::RenderGraphBased, Mode::Sequential})
        {
            calls.clear();
            pipeline.SetExecutionMode(mode);
            ASSERT_TRUE(pipeline.Resize(800, 600));
            pipeline.ExecuteFrame(DirectX::XMMatrixIdentity(), DirectX::XMMatrixIdentity(), {});
            EXPECT_TRUE(calls == expected);
            EXPECT_EQ(pipeline.GetRenderGraph()->GetPasses().size(), expected.size());
        }
    }

    TEST(Wave8WorldRendering_PipelineRejectsBadFramesAndRecovers)
    {
        RenderPipeline pipeline;
        ASSERT_TRUE(pipeline.InitializeForAnalysis());
        std::vector<int> calls;
        AddTrace(pipeline, calls, "trace", Phase::Debug, 1);
        const auto identity = DirectX::XMMatrixIdentity();
        for (auto mode : {Mode::RenderGraphBased, Mode::Sequential})
        {
            pipeline.SetExecutionMode(mode);
            calls.clear();
            pipeline.ExecuteFrame(identity, identity, {kNan, 0, 0});
            pipeline.ExecuteFrame(DirectX::XMMatrixScaling(0, 1, 1), identity, {});
            pipeline.ExecuteFrame(identity, DirectX::XMMatrixScaling(1, 1, kInf), {});
            EXPECT_TRUE(calls.empty());
            EXPECT_TRUE(pipeline.GetRenderGraph()->GetPasses().empty());
            pipeline.ExecuteFrame(identity, identity, {});
            EXPECT_EQ(calls.size(), 1u);
        }
    }

    TEST(Wave8WorldRendering_ReinitializeClearsCallbacksAndResources)
    {
        RenderPipeline pipeline;
        std::vector<int> calls;
        const auto identity = DirectX::XMMatrixIdentity();
        for (int i = 0; i < 3; ++i)
        {
            ASSERT_TRUE(pipeline.InitializeForAnalysis());
            AddTrace(pipeline, calls, "old", Phase::UI, 1);
            ASSERT_TRUE(pipeline.InitializeForAnalysis());
            pipeline.ExecuteFrame(identity, identity, {});
            EXPECT_TRUE(calls.empty());
            pipeline.Shutdown();
            pipeline.Shutdown();
            EXPECT_TRUE(pipeline.GetRenderGraph() == nullptr);
            pipeline.ExecuteFrame(identity, identity, {});
            EXPECT_FALSE(pipeline.Resize(1, 1));
        }
    }

    TEST(Wave8WorldRendering_PassFailureAllowsNextFrame)
    {
        RenderPipeline pipeline;
        ASSERT_TRUE(pipeline.InitializeForAnalysis());
        const auto identity = DirectX::XMMatrixIdentity();
        pipeline.RegisterPass("throws", Phase::Geometry, [](RenderGraph&) { throw std::runtime_error("setup"); });
        EXPECT_THROW(pipeline.ExecuteFrame(identity, identity, {}), std::runtime_error);
        pipeline.RemovePass("throws");
        std::vector<int> calls;
        AddTrace(pipeline, calls, "ok", Phase::Geometry, 1);
        pipeline.ExecuteFrame(identity, identity, {});
        EXPECT_EQ(calls.size(), 1u);
    }

#ifdef SPARK_PLATFORM_WINDOWS
    TEST(Wave8WorldRendering_DevicePipelineResizeAndReinitialize)
    {
        Spark::Graphics::RenderDevice device;
        RenderPipeline pipeline;
        EXPECT_FALSE(pipeline.Initialize(nullptr));
        EXPECT_FALSE(pipeline.InitializeForGraphicsEngine(nullptr));
        const auto identity = DirectX::XMMatrixIdentity();
        for (auto mode : {Mode::Sequential, Mode::RenderGraphBased})
        {
            ASSERT_TRUE(pipeline.Initialize(&device));
            ASSERT_TRUE(pipeline.Resize(960, 540));
            pipeline.SetExecutionMode(mode);
            pipeline.ExecuteFrame(identity, identity, {});
            const auto& graph = *pipeline.GetRenderGraph();
            EXPECT_EQ(graph.GetPasses().size(), 5u);
            bool found = false;
            for (const auto& resource : graph.GetResources())
            {
                if (resource.name == "GBuffer_Albedo")
                {
                    found = true;
                    EXPECT_EQ(resource.textureDesc.width, 960u);
                    EXPECT_EQ(resource.textureDesc.height, 540u);
                }
            }
            EXPECT_TRUE(found);
        }
        pipeline.Shutdown();
    }

    TEST(Wave8WorldRendering_AssetCacheKeepsBorrowedKeysAcrossRehash)
    {
        Spark::WorldMeshCache cache;
        const std::string path = "Assets/Models/long_original_mesh_name.obj";
        const auto& first = cache.ResolveAsset(".", path);
        ASSERT_TRUE(first.has_value());
        const auto originalKey = first->cacheKey;
        for (int i = 0; i < 64; ++i)
        {
            const std::string other = "Assets/Models/other_mesh_" + std::to_string(i) + ".obj";
            const auto& entry = cache.ResolveAsset(".", other);
            ASSERT_TRUE(entry.has_value());
            EXPECT_NE(entry->cacheKey, originalKey);
            EXPECT_FALSE(cache.ResolveAsset("", path).has_value());
            const auto& again = cache.ResolveAsset(".", path);
            ASSERT_TRUE(again.has_value());
            EXPECT_TRUE(&first == &again);
            EXPECT_EQ(again->cacheKey, originalKey);
        }
    }

    struct WorldFrame
    {
        Microsoft::WRL::ComPtr<ID3D11Device> device;
        Microsoft::WRL::ComPtr<ID3D11DeviceContext> context;
        GraphicsEngine graphics;
        Spark::WorldMeshCache cache;
        ::World world;

        WorldFrame()
        {
            const D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
            ASSERT_TRUE(SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, &level, 1,
                                                    D3D11_SDK_VERSION, &device, nullptr, &context)));
            ASSERT_TRUE(SUCCEEDED(graphics.InitializeFromDevice(device.Get(), context.Get())));
            D3D11_TEXTURE2D_DESC desc{};
            desc.Width = desc.Height = 16;
            desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
            desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            desc.BindFlags = D3D11_BIND_RENDER_TARGET;
            Microsoft::WRL::ComPtr<ID3D11Texture2D> color;
            Microsoft::WRL::ComPtr<ID3D11RenderTargetView> target;
            ASSERT_TRUE(SUCCEEDED(device->CreateTexture2D(&desc, nullptr, &color)));
            ASSERT_TRUE(SUCCEEDED(device->CreateRenderTargetView(color.Get(), nullptr, &target)));
            context->OMSetRenderTargets(1, target.GetAddressOf(), nullptr);
            const D3D11_VIEWPORT viewport{0.0f, 0.0f, 16.0f, 16.0f, 0.0f, 1.0f};
            context->RSSetViewports(1, &viewport);
        }

        EntityID MeshEntity(const char* path = "__spark_primitive_Cube.obj")
        {
            const EntityID id = world.CreateEntity("mesh");
            world.AddComponent<Transform>(id);
            world.AddComponent<MeshRenderer>(id).meshPath = path;
            return id;
        }

        EntityID SpriteEntity()
        {
            const EntityID id = world.CreateEntity("sprite");
            world.AddComponent<Transform>(id);
            world.AddComponent<SpriteRenderer>(id);
            return id;
        }

        Spark::WorldBasicRenderStats Draw(const DirectX::XMMATRIX& view = DirectX::XMMatrixIdentity(),
                                          const DirectX::XMMATRIX& projection = DirectX::XMMatrixIdentity())
        {
            return Spark::RenderWorldBasic(world, graphics, cache, view, projection, {});
        }

        PerObjectConstants ReadConstants()
        {
            Microsoft::WRL::ComPtr<ID3D11Buffer> source;
            context->VSGetConstantBuffers(0, 1, &source);
            ASSERT_TRUE(source.Get() != nullptr);
            D3D11_BUFFER_DESC desc{};
            source->GetDesc(&desc);
            ASSERT_TRUE(desc.ByteWidth >= sizeof(PerObjectConstants));
            desc.Usage = D3D11_USAGE_STAGING;
            desc.BindFlags = 0;
            desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            Microsoft::WRL::ComPtr<ID3D11Buffer> staging;
            ASSERT_TRUE(SUCCEEDED(device->CreateBuffer(&desc, nullptr, &staging)));
            context->CopyResource(staging.Get(), source.Get());
            D3D11_MAPPED_SUBRESOURCE mapped{};
            ASSERT_TRUE(SUCCEEDED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped)));
            PerObjectConstants constants{};
            std::memcpy(&constants, mapped.pData, sizeof(constants));
            context->Unmap(staging.Get(), 0);
            return constants;
        }
    };

    TEST(Wave8WorldRendering_EngineLightsSanitizedBeforeCustomPass)
    {
        WorldFrame frame;
        RenderPipeline pipeline;
        ASSERT_TRUE(pipeline.InitializeForGraphicsEngine(&frame.graphics));
        pipeline.SetPassEnabled("ShadowPass", false);
        pipeline.SetPassEnabled("GeometryPass", false);
        auto* lighting = frame.graphics.GetLightingSystem();
        ASSERT_TRUE(lighting != nullptr);
        for (auto type : {LightType::Directional, LightType::Point, LightType::Spot})
        {
            auto light = std::make_shared<Light>(type);
            light->SetCastShadows(false);
            light->SetIntensity(kNan);
            light->SetRange(-kInf);
            light->SetDirection({0, 0, 0});
            light->SetSpotAngle(kInf);
            lighting->AddLight(light);
            int calls = 0;
            pipeline.RegisterPass("inspect", Phase::Lighting,
                                  [&](RenderGraph&)
                                  {
                                      ++calls;
                                      EXPECT_EQ(light->GetIntensity(), 0.0f);
                                      if (type != LightType::Directional)
                                      {
                                          EXPECT_EQ(light->GetRange(), 1.0f);
                                      }
                                      if (type != LightType::Point)
                                      {
                                          EXPECT_EQ(light->GetDirection().y, -1.0f);
                                      }
                                      if (type == LightType::Spot)
                                      {
                                          EXPECT_EQ(light->GetSpotAngle(), 45.0f);
                                      }
                                  });
            pipeline.ExecuteFrame(DirectX::XMMatrixIdentity(), DirectX::XMMatrixIdentity(), {});
            EXPECT_EQ(calls, 1);
            pipeline.RemovePass("inspect");
        }
    }

    void CheckNoSubmission(const Spark::WorldBasicRenderStats& stats)
    {
        EXPECT_EQ(stats.candidates, 0u);
        EXPECT_EQ(stats.visible, 0u);
        EXPECT_EQ(stats.drawn, 0u);
        EXPECT_EQ(stats.rejected, 0u);
    }

    TEST(Wave8WorldRendering_ViewRejectsNonfiniteAndSingular)
    {
        WorldFrame frame;
        frame.MeshEntity();
        ASSERT_EQ(frame.Draw().drawn, 1u);
        for (float bad : {kNan, kInf, -kInf, 0.0f, 1.0e-9f})
        {
            CheckNoSubmission(frame.Draw(DirectX::XMMatrixScaling(1.0f, bad, 1.0f)));
        }
        CheckNoSubmission(frame.Draw(DirectX::XMMatrixTranslation(0.0f, 0.0f, kNan)));
        EXPECT_EQ(frame.graphics.GetFrameCameraPosition().z, 0.0f);
        EXPECT_EQ(frame.Draw().drawn, 1u);
    }

    TEST(Wave8WorldRendering_ProjectionRejectsNonfiniteAndSingular)
    {
        WorldFrame frame;
        frame.SpriteEntity();
        const auto identity = DirectX::XMMatrixIdentity();
        for (float bad : {kNan, kInf, -kInf, 0.0f, 1.0e-9f})
        {
            CheckNoSubmission(frame.Draw(identity, DirectX::XMMatrixScaling(bad, 1.0f, 1.0f)));
        }
        EXPECT_EQ(frame.Draw().drawn, 1u);
    }

    TEST(Wave8WorldRendering_MixedMeshesKeepPlanesAndRejectCollapsedOrInvalid)
    {
        WorldFrame frame;
        frame.MeshEntity();
        for (float height : {0.0f, 1.0f})
        {
            const auto plane = frame.MeshEntity("__spark_primitive_Plane.obj");
            frame.world.GetComponent<Transform>(plane)->scale = {10, height, 10};
        }
        for (float bad : {kNan, kInf, -kInf})
        {
            frame.world.GetComponent<Transform>(frame.MeshEntity())->position.x = bad;
            frame.world.GetComponent<Transform>(frame.MeshEntity())->rotation.y = bad;
            frame.world.GetComponent<Transform>(frame.MeshEntity())->scale.z = bad;
        }
        frame.world.GetComponent<Transform>(frame.MeshEntity())->scale = {0, 0, 0};
        const auto stats = frame.Draw();
        EXPECT_EQ(stats.candidates, 13u);
        EXPECT_EQ(stats.visible, 13u);
        EXPECT_EQ(stats.rejected, 10u);
        EXPECT_EQ(stats.drawn, 3u);
    }

    TEST(Wave8WorldRendering_ParentAndSpriteTransformsCannotPoisonBatch)
    {
        WorldFrame frame;
        const auto parent = frame.world.CreateEntity("parent");
        frame.world.AddComponent<Transform>(parent).position.y = kNan;
        ASSERT_TRUE(frame.world.SetParent(frame.MeshEntity(), parent));
        ASSERT_TRUE(frame.world.SetParent(frame.SpriteEntity(), parent));
        frame.world.GetComponent<Transform>(frame.SpriteEntity())->position.z = kInf;
        frame.world.GetComponent<Transform>(frame.SpriteEntity())->rotation.x = kNan;
        frame.world.GetComponent<Transform>(frame.SpriteEntity())->scale.y = -kInf;
        frame.SpriteEntity();
        const auto stats = frame.Draw();
        EXPECT_EQ(stats.rejected, 5u);
        EXPECT_EQ(stats.drawn, 1u);
    }

    void CheckWhite(const DirectX::XMFLOAT4& color)
    {
        EXPECT_EQ(color.x, 1.0f);
        EXPECT_EQ(color.y, 1.0f);
        EXPECT_EQ(color.z, 1.0f);
        EXPECT_EQ(color.w, 1.0f);
    }

    TEST(Wave8WorldRendering_MeshConstantsAreSanitizedOnDevice)
    {
        WorldFrame frame;
        auto* mesh = frame.world.GetComponent<MeshRenderer>(frame.MeshEntity());
        mesh->baseColorTint = {0.1f, kInf, 0.2f, 0.3f};
        mesh->emissive = kNan;
        ASSERT_EQ(frame.Draw().drawn, 1u);
        const auto constants = frame.ReadConstants();
        CheckWhite(constants.ObjectColor);
        EXPECT_EQ(constants.MaterialProperties.z, 0.0f);
        EXPECT_EQ(constants.UVTiling.x, 1.0f);
        EXPECT_EQ(constants.UVTiling.y, 1.0f);
    }

    TEST(Wave8WorldRendering_SpriteConstantsAndRectangleValidation)
    {
        WorldFrame frame;
        auto* sprite = frame.world.GetComponent<SpriteRenderer>(frame.SpriteEntity());
        sprite->color = {0.2f, 0.3f, 0.4f, kNan};
        sprite->pixelsPerUnit = kInf;
        sprite->textureHeight = sprite->textureWidth = 100;
        sprite->pivot = {kNan, -kInf};
        ASSERT_EQ(frame.Draw().drawn, 1u);
        const auto constants = frame.ReadConstants();
        CheckWhite(constants.ObjectColor);
        EXPECT_TRUE(Spark::Graphics::IsFiniteMatrix(constants.WorldMatrix));
        DirectX::XMFLOAT4X4 matrix;
        DirectX::XMStoreFloat4x4(&matrix, constants.WorldMatrix);
        EXPECT_EQ(matrix.m[0][0], 1.0f);
        EXPECT_EQ(matrix.m[0][3], 0.0f);
        EXPECT_EQ(matrix.m[1][3], 0.0f);
        sprite->sourceRect.z = kNan;
        const auto invalid = frame.Draw();
        EXPECT_EQ(invalid.drawn, 0u);
        EXPECT_EQ(invalid.rejected, 1u);
    }

    TEST(Wave8WorldRendering_SpriteScratchDoesNotRetainOldDraws)
    {
        WorldFrame frame;
        const auto back = frame.SpriteEntity();
        const auto front = frame.SpriteEntity();
        auto* first = frame.world.GetComponent<SpriteRenderer>(back);
        auto* last = frame.world.GetComponent<SpriteRenderer>(front);
        first->color.x = 0.25f;
        last->color.x = 0.75f;
        last->orderInLayer = 1;
        ASSERT_EQ(frame.Draw().drawn, 2u);
        EXPECT_EQ(frame.ReadConstants().ObjectColor.x, 0.75f);
        last->visible = false;
        ASSERT_EQ(frame.Draw().drawn, 1u);
        EXPECT_EQ(frame.ReadConstants().ObjectColor.x, 0.25f);
        first->visible = false;
        EXPECT_EQ(frame.Draw().drawn, 0u);
        first->visible = last->visible = true;
        first->sortingLayer = 2;
        ASSERT_EQ(frame.Draw().drawn, 2u);
        EXPECT_EQ(frame.ReadConstants().ObjectColor.x, 0.25f);
    }

    TEST(Wave8WorldRendering_LargeWorldOrthographicMatricesAreAcceptedAndDrawn)
    {
        WorldFrame frame;
        frame.MeshEntity();
        const auto view = DirectX::XMMatrixLookAtLH(DirectX::XMVectorSet(0.0f, 500.0f, -500.0f, 1.0f),
                                                    DirectX::XMVectorSet(0.0f, 0.0f, 0.0f, 1.0f),
                                                    DirectX::XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f));
        for (float extent : {1000.0f, 10000.0f, 100000.0f})
        {
            const auto ortho = DirectX::XMMatrixOrthographicLH(extent, extent, 0.1f, extent * 2.0f);
            EXPECT_TRUE(Spark::Graphics::IsUsableCameraMatrix(ortho));
            const auto stats = frame.Draw(view, ortho);
            EXPECT_EQ(stats.drawn, 1u);
            EXPECT_EQ(stats.rejected, 0u);
        }
    }

    TEST(Wave8WorldRendering_OverflowingWorldViewProjProductRejectedBeforeUpload)
    {
        WorldFrame frame;
        const auto normal = frame.MeshEntity();
        frame.world.GetComponent<Transform>(normal)->position = {0.0f, 0.0f, 0.0f};
        const auto extreme = frame.MeshEntity();
        frame.world.GetComponent<Transform>(extreme)->position = {3.0e38f, 0.0f, 0.0f};

        // Both world matrices and the 2x view scale are individually finite & well-conditioned,
        // yet wmat * view overflows 3.0e38f * 2.0f to +Inf and must be rejected before CB upload.
        const auto scaledView = DirectX::XMMatrixScaling(2.0f, 2.0f, 2.0f);
        const auto stats = frame.Draw(scaledView, DirectX::XMMatrixIdentity());
        EXPECT_EQ(stats.candidates, 2u);
        EXPECT_EQ(stats.drawn, 1u);
        EXPECT_EQ(stats.rejected, 1u);
        EXPECT_TRUE(Spark::Graphics::IsFiniteMatrix(frame.ReadConstants().WorldMatrix));
    }
#endif
} // namespace
