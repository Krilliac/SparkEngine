#include "TestFramework.h"
#include "Graphics/RenderGraph.h"
#include "Graphics/RenderGraph/RenderGraphBuilder.h"
#include "Graphics/RenderGraph/RenderGraphExporter.h"
#include "Graphics/RenderGraph/TransientResourcePool.h"
#include "Graphics/RHI/OpenGL/GLCommandStream.h"
#include "Graphics/RHI/OpenGL/RHIValidation.h"
#ifdef SPARK_VULKAN_SUPPORT
#include "Graphics/RHI/Vulkan/VulkanDevice.h"
#endif
#ifdef SPARK_OPENGL_SUPPORT
#include "Graphics/RHI/OpenGL/OpenGLDevice.h"
#endif

#include <cstdint>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace
{
    using namespace Spark::Graphics;
    namespace RHI = Spark::RHI;
    namespace Validation = Spark::RHI::Validation;

    constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();
    constexpr float kInfinity = std::numeric_limits<float>::infinity();

    TEST(Wave9RhiRenderGraph_NonfiniteViewportFields)
    {
        using V = RHI::RHIViewport;
        for (auto member : {&V::x, &V::y, &V::width, &V::height, &V::minDepth, &V::maxDepth})
        {
            for (float value : {kNaN, kInfinity, -kInfinity})
            {
                V vp{-1, -2, 100, 200};
                vp.*member = value;
                EXPECT_FALSE(Validation::SanitizeViewport(vp));
            }
        }
    }

    TEST(Wave9RhiRenderGraph_EmptyViewportPreservesInput)
    {
        for (float value : {0.0f, -1.0f})
        {
            RHI::RHIViewport wide{-2, 0, value, 5};
            RHI::RHIViewport tall{0, -2, 5, value};
            EXPECT_FALSE(Validation::SanitizeViewport(wide));
            EXPECT_FALSE(Validation::SanitizeViewport(tall));
            EXPECT_EQ(wide.x, -2.0f);
            EXPECT_EQ(tall.y, -2.0f);
        }
    }

    TEST(Wave9RhiRenderGraph_ViewportDepth)
    {
        RHI::RHIViewport vp{-3, -5, 20, 20, -1, 3};
        ASSERT_TRUE(Validation::SanitizeViewport(vp));
        EXPECT_EQ(vp.x, 0.0f);
        EXPECT_EQ(vp.y, 0.0f);
        EXPECT_EQ(vp.minDepth, 0.0f);
        EXPECT_EQ(vp.maxDepth, 1.0f);
        vp.minDepth = 0.8f;
        vp.maxDepth = 0.1f;
        ASSERT_TRUE(Validation::SanitizeViewport(vp));
        EXPECT_EQ(vp.maxDepth, vp.minDepth);
    }

    TEST(Wave9RhiRenderGraph_ViewportLimits)
    {
        constexpr float huge = std::numeric_limits<float>::max();
        RHI::RHIViewport vp{12, 7, huge, huge};
        ASSERT_TRUE(Validation::SanitizeViewport(vp, 640, 480));
        EXPECT_EQ(vp.width, 628.0f);
        EXPECT_EQ(vp.height, 473.0f);
        vp.x = huge;
        EXPECT_FALSE(Validation::SanitizeViewport(vp));
        vp.x = 0;
        EXPECT_FALSE(Validation::SanitizeViewport(vp, kNaN, 10));
    }

    TEST(Wave9RhiRenderGraph_ScissorSignedExtremes)
    {
        const auto rect = Validation::SanitizeScissor({-500, INT32_MIN, INT32_MAX, INT32_MAX});
        EXPECT_EQ(rect.left, 0);
        EXPECT_EQ(rect.top, 0);
        EXPECT_EQ(int64_t{rect.right} - rect.left, int64_t{INT32_MAX});
        EXPECT_EQ(int64_t{rect.bottom} - rect.top, int64_t{INT32_MAX});
    }

    TEST(Wave9RhiRenderGraph_InvertedAndClippedScissor)
    {
        const auto rect = Validation::SanitizeScissor({5, 10, -2, 4});
        EXPECT_EQ(rect.left, rect.right);
        EXPECT_EQ(rect.top, rect.bottom);
        const auto clipped = Validation::SanitizeScissor({-5, 2, 99, 77}, 64, 32);
        EXPECT_EQ(clipped.right, 64);
        EXPECT_EQ(clipped.bottom, 32);
    }

    TEST(Wave9RhiRenderGraph_UploadBounds)
    {
        const uint32_t value = 123;
        EXPECT_TRUE(Validation::ValidUpdate(8, 4, 4, &value));
        EXPECT_FALSE(Validation::ValidUpdate(8, 5, 4, &value));
        EXPECT_FALSE(Validation::ValidUpdate(8, 9, 1, &value));
        EXPECT_FALSE(Validation::ValidUpdate(8, 8, 0, &value));
        EXPECT_FALSE(Validation::ValidUpdate(8, 0, 1, nullptr));
    }

    TEST(Wave9RhiRenderGraph_UploadWrap)
    {
        EXPECT_FALSE(RHI::IsBufferRangeValid(UINT64_MAX, UINT64_MAX - 2, 4));
        EXPECT_FALSE(RHI::IsBufferRangeValid(UINT64_MAX, 1, UINT64_MAX));
        EXPECT_TRUE(RHI::IsBufferRangeValid(UINT64_MAX, UINT64_MAX - 1, 1));
    }

    using Payload = std::shared_ptr<std::vector<uint8_t>>;
    using Stream = RHI::OpenGL::GLCommandStream<Payload>;

    TEST(Wave9RhiRenderGraph_OpenAndClosedReset)
    {
        Stream stream;
        auto bytes = std::make_shared<std::vector<uint8_t>>(4096);
        for (bool close : {false, true})
        {
            stream.Begin();
            stream.Record(Payload{bytes});
            if (close)
            {
                stream.Close();
            }
            EXPECT_EQ(bytes.use_count(), 2L);
            stream.Reset();
            EXPECT_EQ(bytes.use_count(), 1L);
            EXPECT_FALSE(stream.IsClosed());
            EXPECT_FALSE(stream.IsRecording());
        }
    }

    TEST(Wave9RhiRenderGraph_ReopenReleasesPayload)
    {
        Stream stream;
        auto bytes = std::make_shared<std::vector<uint8_t>>(4096);
        stream.Begin();
        stream.Record(Payload{bytes});
        stream.Close();
        ASSERT_TRUE(stream.IsClosed());
        stream.Begin();
        EXPECT_TRUE(stream.IsRecording());
        EXPECT_TRUE(stream.Packets().empty());
        EXPECT_EQ(bytes.use_count(), 1L);
    }

    TEST(Wave9RhiRenderGraph_UnexecutedStreamDestruction)
    {
        auto bytes = std::make_shared<std::vector<uint8_t>>(4096);
        {
            Stream stream;
            stream.Begin();
            stream.Record(Payload{bytes});
            EXPECT_EQ(bytes.use_count(), 2L);
        }
        EXPECT_EQ(bytes.use_count(), 1L);
    }

#ifdef SPARK_OPENGL_SUPPORT
    TEST(Wave9RhiRenderGraph_GLRejectsNullAndEmptyNativeHandles)
    {
        RHI::OpenGL::GLDevice device;
        RHI::RHIBufferDesc desc{};
        desc.size = 16;
        RHI::OpenGL::GLBuffer buffer(desc, 0);
        const uint32_t value = 1;
        EXPECT_TRUE(device.MapBuffer(nullptr) == nullptr);
        EXPECT_TRUE(device.MapBuffer(&buffer) == nullptr);
        device.UpdateBuffer(nullptr, &value, sizeof(value), 0);
        device.UpdateBuffer(&buffer, &value, sizeof(value), 0);
        device.UnmapBuffer(nullptr);
        device.UnmapBuffer(&buffer);
        desc.size = 0;
        EXPECT_TRUE(device.CreateBuffer(desc) == nullptr);
    }

    TEST(Wave9RhiRenderGraph_GLTrackedResourceAbandonment)
    {
        // A zero native name permits CPU-only lifetime testing without context creation or deletion.
        RHI::OpenGL::GLBuffer buffer(RHI::RHIBufferDesc{}, 0);
        const auto& token = buffer.GetLifetimeToken();
        {
            RHI::OpenGL::GLCommandList list(false, nullptr);
            for (bool reset : {false, true})
            {
                list.Begin();
                list.SetVertexBuffer(&buffer, 0, 0);
                list.SetMarker(std::string(4096, 'x').c_str());
                list.SetViewport({0, 0, kInfinity, 1});
                list.End();
                EXPECT_EQ(list.GetRecordedCommandCount(), size_t{2});
                EXPECT_EQ(token.use_count(), 1L);
                if (reset)
                {
                    list.Reset();
                }
                else
                {
                    list.Begin();
                }
                EXPECT_EQ(list.GetRecordedCommandCount(), size_t{0});
                EXPECT_EQ(token.use_count(), 1L);
            }
            list.Begin();
            list.SetVertexBuffer(&buffer, 0, 0);
            list.End();
        }
        EXPECT_EQ(token.use_count(), 1L);
    }
#endif

    void ExpectRejected(RenderGraph& graph)
    {
        EXPECT_THROW(graph.Compile(), std::logic_error);
        EXPECT_FALSE(graph.IsCompiled());
        EXPECT_TRUE(graph.GetExecutionOrder().empty());
        EXPECT_THROW(graph.Execute(), std::logic_error);
    }

    TEST(Wave9RhiRenderGraph_DuplicateTransientNames)
    {
        RenderGraph graph("Names");
        graph.AddPass("Create", RenderGraphPassType::Graphics,
                      [](RenderGraphBuilder& b)
                      {
                          b.Create("Albedo", RenderGraphTextureDesc{});
                          b.Create("Albedo", RenderGraphTextureDesc{});
                      },
                      {});
        ExpectRejected(graph);
    }

    TEST(Wave9RhiRenderGraph_DuplicateImportsInvalidateSchedule)
    {
        RenderGraph graph("Names");
        graph.Import("BackBuffer", nullptr);
        graph.Compile();
        graph.Import("BackBuffer", nullptr);
        EXPECT_FALSE(graph.IsCompiled());
        ExpectRejected(graph);
    }

    TEST(Wave9RhiRenderGraph_ImportTransientCollision)
    {
        RenderGraph graph("Names");
        graph.Import("BackBuffer", nullptr);
        graph.AddPass("Create", RenderGraphPassType::Graphics,
                      [](RenderGraphBuilder& b) { b.Create("BackBuffer", RenderGraphTextureDesc{}); }, {});
        ExpectRejected(graph);
    }

    TEST(Wave9RhiRenderGraph_ValidOverwrite)
    {
        RenderGraph graph("Versions");
        const auto target = graph.Import("Target", nullptr);
        graph.AddPass("Draw", RenderGraphPassType::Graphics, [&](RenderGraphBuilder& b) { b.Write(target); }, {});
        graph.Compile();
        EXPECT_EQ(graph.GetResources().size(), size_t{1});
        EXPECT_EQ(graph.GetExecutionOrder().size(), size_t{1});
    }

    TEST(Wave9RhiRenderGraph_UnproducedVersionZero)
    {
        RenderGraph graph("No producer");
        const auto lost = graph.CreateResource("Lost", RenderGraphTextureDesc{}, RenderGraphResource::INVALID_INDEX);
        graph.AddPass("Read", RenderGraphPassType::Graphics, [&](RenderGraphBuilder& b) { b.Read(lost); }, {});
        ExpectRejected(graph);
    }

    TEST(Wave9RhiRenderGraph_BadIndexAndVersion)
    {
        for (bool badIndex : {true, false})
        {
            RenderGraph graph("Bad handle");
            auto handle = graph.Import("A", nullptr);
            if (badIndex)
            {
                handle.index = 17;
            }
            else
            {
                handle.version = 17;
            }
            graph.AddPass("Read", RenderGraphPassType::Graphics, [&](RenderGraphBuilder& b) { b.Read(handle); }, {});
            ExpectRejected(graph);
        }
    }

    TEST(Wave9RhiRenderGraph_HugeVersionDoesNotGrowTable)
    {
        RenderGraph graph("Bad write");
        auto handle = graph.Import("A", nullptr);
        handle.version = UINT32_MAX - 1;
        graph.AddPass("Write", RenderGraphPassType::Graphics, [&](RenderGraphBuilder& b) { b.Write(handle); }, {});
        EXPECT_EQ(graph.GetResources().front().versionProducers.size(), size_t{1});
        ExpectRejected(graph);
    }

    TEST(Wave9RhiRenderGraph_ForeignAndStaleHandles)
    {
        RenderGraph other("Other");
        RenderGraph graph("Local");
        const auto stale = graph.Import("A", nullptr);
        const auto foreign = other.Import("A", nullptr);
        for (auto handle : {foreign, stale})
        {
            graph.Clear();
            const auto local = graph.Import("A", nullptr);
            ASSERT_EQ(local.index, handle.index);
            EXPECT_TRUE(local != handle);
            graph.AddPass("Read", RenderGraphPassType::Graphics, [&](RenderGraphBuilder& b) { b.Read(handle); }, {});
            ExpectRejected(graph);
        }
    }

    TEST(Wave9RhiRenderGraph_RegistryRejectsStaleAndOutOfRange)
    {
        RenderGraph graph("Registry");
        const auto stale = graph.Import("A", nullptr);
        graph.Clear();
        auto current = graph.Import("A", nullptr);
        RenderGraphResourceRegistry registry(graph.GetResources());
        EXPECT_THROW(registry.GetTextureDesc(stale), std::logic_error);
        EXPECT_NO_THROW(registry.GetTextureDesc(current));
        EXPECT_THROW(registry.GetBufferDesc(current), std::logic_error);
        current.index = UINT32_MAX;
        EXPECT_THROW(registry.GetTextureDesc(current), std::logic_error);
    }

    TEST(Wave9RhiRenderGraph_ZeroTextureDimensions)
    {
        using D = RenderGraphTextureDesc;
        for (auto field : {&D::width, &D::height, &D::arraySize, &D::mipLevels, &D::depth, &D::sampleCount})
        {
            RenderGraph graph("Extent");
            D desc{};
            desc.width = 1920;
            desc.height = 1080;
            desc.*field = 0;
            graph.AddPass("Create", RenderGraphPassType::Graphics,
                          [&](RenderGraphBuilder& b) { b.Create("Texture", desc); }, {});
            ExpectRejected(graph);
        }
    }

    TEST(Wave9RhiRenderGraph_ZeroBuffer)
    {
        RenderGraph graph("Buffer");
        graph.AddPass("Create", RenderGraphPassType::Compute,
                      [](RenderGraphBuilder& b) { b.Create("Buffer", RenderGraphBufferDesc{}); }, {});
        ExpectRejected(graph);
    }

    TEST(Wave9RhiRenderGraph_InvalidPipelineScale)
    {
        RenderGraph graph("Scale");
        StandardPipelineBuilder builder;
        for (float scale : {0.0f, -1.0f, kNaN, kInfinity, 0.00001f})
        {
            graph.Clear();
            graph.Compile();
            PipelineConfig config{};
            config.renderScale = scale;
            builder.Configure(config);
            builder.Build(graph);
            EXPECT_FALSE(graph.IsCompiled());
            EXPECT_TRUE(graph.GetPasses().empty());
            ExpectRejected(graph);
        }
    }

    TEST(Wave9RhiRenderGraph_InvalidPipelineDimensions)
    {
        for (auto extent : {&PipelineConfig::renderWidth, &PipelineConfig::renderHeight})
        {
            RenderGraph graph("Resolution");
            StandardPipelineBuilder builder;
            PipelineConfig config{};
            config.*extent = 0;
            builder.Configure(config);
            builder.Build(graph);
            ExpectRejected(graph);
            config.*extent = UINT32_MAX;
            config.renderScale = 2;
            EXPECT_EQ(config.GetScaledWidth() * uint64_t{config.GetScaledHeight()}, uint64_t{0});
        }
    }

    TEST(Wave9RhiRenderGraph_ExplicitTwoPassCycle)
    {
        RenderGraph graph("Cycle");
        int calls = 0;
        auto run = [&](const RenderGraphResourceRegistry&) { ++calls; };
        auto setup = [](RenderGraphBuilder& b) { b.SideEffect(); };
        auto& a = graph.AddPass("A", RenderGraphPassType::Graphics, setup, run);
        auto& b = graph.AddPass("B", RenderGraphPassType::Graphics, setup, run);
        graph.AddDependency(a, b);
        graph.Compile();
        graph.AddDependency(b, a);
        EXPECT_FALSE(graph.IsCompiled());
        ExpectRejected(graph);
        EXPECT_EQ(calls, 0);
    }

    TEST(Wave9RhiRenderGraph_DeadThreePassCycle)
    {
        RenderGraph graph("Cycle");
        int calls = 0;
        auto run = [&](const RenderGraphResourceRegistry&) { ++calls; };
        auto setup = [](RenderGraphBuilder&) {};
        auto& a = graph.AddPass("A", RenderGraphPassType::Graphics, setup, run);
        auto& b = graph.AddPass("B", RenderGraphPassType::Graphics, setup, run);
        auto& c = graph.AddPass("C", RenderGraphPassType::Graphics, setup, run);
        graph.AddDependency(a, b);
        graph.AddDependency(b, c);
        graph.AddDependency(c, a);
        ExpectRejected(graph);
        EXPECT_EQ(calls, 0);
    }

    TEST(Wave9RhiRenderGraph_VersionCycle)
    {
        RenderGraph graph("Version cycle");
        const auto a = graph.Import("A", nullptr);
        const auto b = graph.Import("B", nullptr);
        auto futureB = b;
        ++futureB.version;
        RenderGraphResource a1{};
        int calls = 0;
        auto run = [&](const RenderGraphResourceRegistry&) { ++calls; };
        graph.AddPass(
            "First", RenderGraphPassType::Graphics,
            [&](RenderGraphBuilder& pass)
            {
                pass.Read(futureB);
                a1 = pass.Write(a);
            },
            run);
        graph.AddPass(
            "Second", RenderGraphPassType::Graphics,
            [&](RenderGraphBuilder& pass)
            {
                pass.Read(a1);
                pass.Write(b);
            },
            run);
        ExpectRejected(graph);
        EXPECT_EQ(calls, 0);
    }

    TEST(Wave9RhiRenderGraph_ExplicitProducerKeptAlive)
    {
        RenderGraph graph("Order");
        auto& consumer =
            graph.AddPass("Consumer", RenderGraphPassType::Graphics, [](RenderGraphBuilder& b) { b.SideEffect(); }, {});
        auto& producer = graph.AddPass("Producer", RenderGraphPassType::Compute, [](RenderGraphBuilder&) {}, {});
        graph.AddDependency(producer, consumer);
        graph.Compile();
        ASSERT_EQ(graph.GetExecutionOrder().size(), size_t{2});
        EXPECT_EQ(graph.GetExecutionOrder().front(), producer.GetIndex());
    }

    TEST(Wave9RhiRenderGraph_ClearDropsCallbacksAndBlackboard)
    {
        RenderGraph graph("Captures");
        auto state = std::make_shared<int>(0);
        graph.AddPass(
            "Pass", RenderGraphPassType::Graphics,
            [state](RenderGraphBuilder& b)
            {
                ++*state;
                b.SideEffect();
            },
            [state](const RenderGraphResourceRegistry&) { ++*state; });
        graph.GetBlackboard().Add<std::shared_ptr<int>>(state);
        EXPECT_EQ(state.use_count(), 3L);
        graph.Clear();
        EXPECT_EQ(state.use_count(), 1L);
        EXPECT_FALSE(graph.GetBlackboard().Has<std::shared_ptr<int>>());
        graph.GetBlackboard().Add<int>(42);
        graph.Reset();
        EXPECT_FALSE(graph.GetBlackboard().Has<int>());
    }

    TEST(Wave9RhiRenderGraph_Rebuild32Frames)
    {
        RenderGraph graph("Frames");
        StandardPipelineBuilder builder;
        PipelineCallbacks callbacks{};
        int calls = 0;
        callbacks.uiExecute = [&](const RenderGraphResourceRegistry&, const PipelineFrameData&) { ++calls; };
        builder.SetCallbacks(callbacks);
        for (int frame = 0; frame < 32; ++frame)
        {
            builder.Build(graph);
            graph.Compile();
            ASSERT_TRUE(graph.IsCompiled());
            graph.Execute();
            EXPECT_EQ(calls, frame + 1);
            const auto capacity = graph.GetResources().capacity();
            EXPECT_GT(capacity, size_t{0});
            graph.Clear();
            EXPECT_FALSE(graph.IsCompiled());
            EXPECT_FALSE(graph.GetBlackboard().Has<UIPassData>());
            EXPECT_EQ(graph.GetResources().capacity(), capacity);
            EXPECT_TRUE(graph.GetExecutionOrder().empty());
        }
    }

    TEST(Wave9RhiRenderGraph_PoolInvalidDescriptors)
    {
        auto& pool = TransientResourcePool::GetInstance();
        ASSERT_TRUE(pool.Initialize());
        EXPECT_EQ(pool.AcquireResource({0, 1080}), uint64_t{0});
        EXPECT_EQ(pool.AcquireResource({UINT32_MAX, UINT32_MAX}), uint64_t{0});
        RHI::RHITextureDesc texture{};
        texture.width = 0;
        EXPECT_EQ(pool.AcquireTexture(texture), uint64_t{0});
        texture.width = 64;
        texture.height = 64;
        texture.mipLevels = 0;
        EXPECT_EQ(pool.AcquireTexture(texture), uint64_t{0});
        RHI::RHIBufferDesc buffer{};
        buffer.size = 0;
        EXPECT_EQ(pool.AcquireBuffer(buffer), uint64_t{0});
        EXPECT_EQ(pool.GetPooledResourceCount(), 0u);
        pool.Shutdown();
    }

    TEST(Wave9RhiRenderGraph_PoolTypedAcquisitionAndTrim)
    {
        auto& pool = TransientResourcePool::GetInstance();
        ASSERT_TRUE(pool.Initialize(2));
        pool.BeginFrame(40);
        RHI::RHITextureDesc texture{};
        texture.width = 32;
        texture.height = 32;
        RHI::RHIBufferDesc buffer{};
        buffer.size = 256;
        const auto tex = pool.AcquireTexture(texture);
        const auto buf = pool.AcquireBuffer(buffer);
        EXPECT_NE(tex, uint64_t{0});
        EXPECT_NE(buf, uint64_t{0});
        EXPECT_NE(tex, buf);
        pool.ReleaseResource(tex);
        pool.BeginFrame(41);
        EXPECT_EQ(pool.AcquireTexture(texture), tex);
        pool.ReleaseResource(tex);
        pool.BeginFrame(2);
        pool.EndFrame();
        EXPECT_EQ(pool.GetPooledResourceCount(), 2u);
        pool.BeginFrame(5);
        pool.EndFrame();
        EXPECT_EQ(pool.GetPooledResourceCount(), 1u);
        EXPECT_EQ(pool.GetEstimatedMemoryUsage(), size_t{256});
        pool.ReleaseResource(buf);
        pool.BeginFrame(8);
        pool.EndFrame();
        EXPECT_EQ(pool.GetPooledResourceCount(), 0u);
        pool.Shutdown();
    }

    TEST(Wave9RhiRenderGraph_PoolWrapAndDuplicateRelease)
    {
        auto& pool = TransientResourcePool::GetInstance();
        ASSERT_TRUE(pool.Initialize(2));
        pool.BeginFrame(UINT32_MAX - 1);
        const auto active = pool.AcquireResource({64, 64});
        const auto idle = pool.AcquireResource({64, 64});
        EXPECT_NE(active, idle);
        pool.ReleaseResource(idle);
        pool.BeginFrame(0);
        pool.ReleaseResource(idle);
        pool.ReleaseResource(0);
        pool.EndFrame();
        EXPECT_EQ(pool.GetPooledResourceCount(), 2u);
        pool.BeginFrame(1);
        pool.EndFrame();
        EXPECT_EQ(pool.GetPooledResourceCount(), 1u);
        EXPECT_EQ(pool.GetActiveResourceCount(), 1u);
        pool.ReleaseResource(active);
        EXPECT_EQ(pool.AcquireResource({64, 64}), active);
        pool.Shutdown();
    }

    TEST(Wave9RhiRenderGraph_PoolShutdownRetiresHandles)
    {
        auto& pool = TransientResourcePool::GetInstance();
        ASSERT_TRUE(pool.Initialize());
        const auto old = pool.AcquireResource({8, 8});
        pool.Shutdown();
        EXPECT_EQ(pool.AcquireResource({8, 8}), uint64_t{0});
        ASSERT_TRUE(pool.Initialize());
        const auto current = pool.AcquireResource({8, 8});
        EXPECT_NE(current, old);
        pool.ReleaseResource(old);
        EXPECT_EQ(pool.GetActiveResourceCount(), 1u);
        pool.ReleaseResource(current);
        pool.Shutdown();
    }
} // namespace
