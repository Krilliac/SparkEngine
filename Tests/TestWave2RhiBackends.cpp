// Production RHI regression coverage. The integration owner registers this file in SparkTests.
#include "TestFramework.h"
#include "Graphics/RHI/DeferredDeletionQueue.h"
#include "Graphics/RHI/TransientBufferAllocator.h"
#include "Graphics/RHI/PipelineStateCache.h"
#include "Graphics/RHI/RHIHandlePool.h"
#include "Graphics/RHI/NullRHIDevice.h"
#include "Graphics/RHI/DXRSupport.h"

#ifdef _WIN32
#include "Graphics/RHI/D3D11/D3D11Device.h"
#ifndef SPARK_NO_D3D12
#include "Graphics/RHI/D3D12/D3D12Device.h"
#endif
#endif

#ifdef SPARK_VULKAN_SUPPORT
#include "Graphics/RHI/Vulkan/VulkanDescriptorCache.h"
#include "Graphics/RHI/Vulkan/VulkanDevice.h"
#endif

namespace
{
    using namespace Spark::RHI;
    using Spark::Graphics::PipelineStateCache;
    using Spark::Graphics::PipelineStateDesc;

    struct TransientFrame
    {
        NullRHIDevice device;
        TransientBufferAllocator& arena = device.GetTransientBuffers();

        TransientFrame()
        {
            device.Initialize({});
            device.BeginFrame();
        }

        ~TransientFrame()
        {
            device.EndFrame();
            device.Shutdown();
        }
    };

    struct CacheFixture
    {
        NullRHIDevice device;
        PipelineStateCache& cache = PipelineStateCache::GetInstance();

        CacheFixture()
        {
            device.Initialize({});
            cache.Initialize(&device);
        }

        ~CacheFixture()
        {
            cache.Shutdown();
            device.Shutdown();
        }
    };

    TEST(Wave2Rhi_VertexMultiplicationCannotWrap)
    {
        TransientFrame frame;
        auto& arena = frame.arena;
        ASSERT_TRUE(arena.HasVertexSpace(1, 32));
        EXPECT_FALSE(arena.HasVertexSpace(134217729, 32));
        EXPECT_FALSE(arena.AllocateVertices(134217729, 32).valid);
        EXPECT_EQ(arena.GetVertexBytesUsed(), 0u);
    }

    TEST(Wave2Rhi_IndexMultiplicationAndAlignedEndCannotWrap)
    {
        TransientFrame frame;
        auto& arena = frame.arena;
        ASSERT_TRUE(arena.AllocateIndices(1, 2).valid);
        EXPECT_FALSE(arena.AllocateIndices(1073741825, 4).valid);
        EXPECT_FALSE(arena.HasIndexSpace(1073741823, 4));
        EXPECT_FALSE(arena.AllocateIndices(1073741823, 4).valid);
        EXPECT_EQ(arena.GetIndexBytesUsed(), 2u);
    }

    TEST(Wave2Rhi_EmptyAllocationsAreRejected)
    {
        TransientFrame frame;
        EXPECT_FALSE(frame.arena.AllocateVertices(0, 32).valid);
        EXPECT_FALSE(frame.arena.AllocateVertices(10, 0).valid);
        EXPECT_FALSE(frame.arena.AllocateIndices(0).valid);
        EXPECT_FALSE(frame.arena.HasIndexSpace(1, 0));
    }

    TEST(Wave2Rhi_FinalizePreservesBindingStridesAndClosesWrites)
    {
        TransientFrame frame;
        auto a = frame.arena.AllocateVertices(1, 12);
        auto b = frame.arena.AllocateVertices(1, 32);
        auto i = frame.arena.AllocateIndices(3, 2);
        ASSERT_TRUE(a.valid && b.valid && i.valid);
        a.buffer->FinalizeTransientUploads();
        frame.arena.FinalizeUploads();
        EXPECT_FALSE(frame.arena.HasVertexSpace(1, 12));
        EXPECT_FALSE(frame.arena.HasIndexSpace(1));
        EXPECT_EQ(a.buffer->GetBindingStride(a.offsetBytes), 12u);
        EXPECT_EQ(b.buffer->GetBindingStride(b.offsetBytes), 32u);
        EXPECT_EQ(i.buffer->GetBindingStride(i.offsetBytes), 2u);
    }

    TEST(Wave2Rhi_TransientFramesRotateAndReuseBuffers)
    {
        TransientFrame frame;
        auto first = frame.arena.AllocateVertices(1, 16);
        frame.device.EndFrame();
        frame.device.BeginFrame();
        auto second = frame.arena.AllocateVertices(1, 16);
        ASSERT_TRUE(first.valid && second.valid);
        EXPECT_NE(first.buffer, second.buffer);
        frame.device.EndFrame();
        frame.device.BeginFrame();
        EXPECT_EQ(frame.arena.AllocateVertices(1, 16).buffer, first.buffer);
    }

    TEST(Wave2Rhi_DeletionCallbackCanEnqueue)
    {
        DeferredDeletionQueue queue(1);
        uint64_t nestedFrame = 0;
        queue.Enqueue([&] { queue.Enqueue([&] { nestedFrame = queue.GetCurrentFrame(); }); });
        queue.ProcessQueue();
        EXPECT_EQ(queue.GetPendingCount(), 1u);
        EXPECT_EQ(nestedFrame, 0u);
        queue.ProcessQueue();
        EXPECT_EQ(nestedFrame, 2u);
        EXPECT_EQ(queue.GetPendingCount(), 0u);
    }

    TEST(Wave2Rhi_FlushDrainsNestedDestructionInOrder)
    {
        DeferredDeletionQueue queue;
        std::string result;
        queue.Enqueue(
            [&]
            {
                result += 'a';
                queue.Enqueue([&] { result += 'c'; });
            });
        queue.Enqueue([&] { result += 'b'; });
        queue.FlushAll();
        EXPECT_EQ(result, std::string("abc"));
        EXPECT_EQ(queue.GetPendingCount(), 0u);
    }

    TEST(Wave2Rhi_HandleGenerationWrapSkipsZero)
    {
        using Pool = HandlePool<int, BufferTag, 1>;
        const auto last = Pool::NextGeneration(0x00FFFFFEu);
        EXPECT_EQ(last, 0x00FFFFFFu);
        Pool pool;
        int value = 7;
        auto live = pool.Allocate(&value);
        auto wrapped = BufferHandle::Make(live.GetIndex(), Pool::NextGeneration(last), live.GetTag());
        EXPECT_EQ(wrapped.GetGeneration(), 1u);
        EXPECT_EQ(pool.Get(wrapped), &value);
        EXPECT_TRUE(pool.Free(wrapped));
        EXPECT_EQ(pool.Get(live), nullptr);
    }

    TEST(Wave2Rhi_ClearDoesNotReviveStaleHandles)
    {
        HandlePool<int, BufferTag, 1> pool;
        int value = 0;
        auto old = pool.Allocate(&value);
        pool.Clear();
        auto current = pool.Allocate(&value);
        EXPECT_TRUE(pool.IsValid(current));
        EXPECT_FALSE(pool.IsValid(old));
    }

    TEST(Wave2Rhi_DeviceCacheRetainsAndInvalidatesRealPipeline)
    {
        CacheFixture fx;
        PipelineStateDesc key{42};
        RHIPipelineStateDesc desc;
        auto first = fx.cache.GetOrCreate(key, desc, nullptr, nullptr);
        ASSERT_TRUE(first && first->IsValid());
        std::weak_ptr<IRHIPipelineState> retained = first;
        first.reset();
        ASSERT_FALSE(retained.expired());
        auto hit = fx.cache.GetOrCreate(key, desc, nullptr, nullptr);
        EXPECT_TRUE(hit == retained.lock());
        EXPECT_EQ(fx.device.GetNullStats().pipelinesCreated, 1u);
        hit.reset();
        fx.cache.Invalidate(key.shaderHash);
        EXPECT_TRUE(retained.expired());
        EXPECT_EQ(fx.cache.GetCachedStateCount(), 0u);
        EXPECT_TRUE(fx.cache.GetOrCreate(key, desc, nullptr, nullptr) != nullptr);
        EXPECT_EQ(fx.device.GetNullStats().pipelinesCreated, 2u);
    }

    TEST(Wave2Rhi_PipelineAttachmentChangesMissCache)
    {
        CacheFixture fx;
        RHIPipelineStateDesc desc;
        auto a = fx.cache.GetOrCreate({}, desc, nullptr, nullptr);
        desc.sampleCount = 4;
        auto b = fx.cache.GetOrCreate({}, desc, nullptr, nullptr);
        ASSERT_TRUE(a && b);
        EXPECT_NE(a.get(), b.get());
        EXPECT_EQ(fx.cache.GetCachedStateCount(), 2u);
        fx.cache.Clear();
        EXPECT_EQ(fx.cache.GetCachedStateCount(), 0u);
    }

    TEST(Wave2Rhi_NullDeviceKeepsMetadataFlyweights)
    {
        CacheFixture fx;
        fx.cache.Initialize();
        PipelineStateDesc key{3};
        auto a = fx.cache.GetOrCreate(key);
        EXPECT_TRUE(a && a == fx.cache.GetOrCreate(key));
        EXPECT_TRUE(fx.cache.GetOrCreate(key, {}, nullptr, nullptr) == nullptr);
        EXPECT_EQ(fx.cache.GetCachedStateCount(), 1u);
    }

    TEST(Wave2Rhi_DxrSampleCountIsSeparateFromLighting)
    {
        using Spark::Graphics::DXRFrameConstants;
        EXPECT_EQ(offsetof(DXRFrameConstants, samplesPerPixel), 84u);
        EXPECT_EQ(offsetof(DXRFrameConstants, lightDirection), 96u);
        EXPECT_EQ(sizeof(DXRFrameConstants), 128u);
    }

#if defined(_WIN32) && !defined(SPARK_NO_D3D12)
    TEST(Wave2Rhi_D3D12ZeroStateRequiresTransition)
    {
        using D3D12::RequiresResourceStateTransition;
        EXPECT_TRUE(RequiresResourceStateTransition(D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT));
        EXPECT_TRUE(RequiresResourceStateTransition(D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COMMON));
        EXPECT_FALSE(RequiresResourceStateTransition(D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_COMMON));
        EXPECT_FALSE(
            RequiresResourceStateTransition(D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_RESOURCE_STATE_COPY_SOURCE));
    }

    TEST(Wave2Rhi_D3D12MidFrameUploadsKeepRecording)
    {
        D3D12::D3D12Device device;
        RHIDeviceDesc desc{};
        desc.enableDebugLayer = false;
        ASSERT_TRUE(device.Initialize(desc));
        auto* commands = static_cast<D3D12::D3D12CommandList*>(device.GetImmediateCommandList());
        RHITextureDesc volume;
        volume.type = RHITextureType::Texture3D;
        volume.depth = 3;
        auto texture = device.CreateTexture(volume);
        ASSERT_TRUE(texture != nullptr);
        const uint32_t pixels[] = {1, 2, 3, 4};
        static_cast<IRHIDevice&>(device).UpdateTexture(texture.get(), pixels);
        ID3D12CommandAllocator* previous = nullptr;
        for (int i = 0; i < 6; ++i)
        {
            device.BeginFrame();
            commands->Begin();
            ASSERT_TRUE(commands->IsRecording());
            EXPECT_NE(commands->GetAllocator(), previous);
            previous = commands->GetAllocator();
            RHIBufferDesc bufferDesc;
            bufferDesc.size = sizeof(pixels);
            bufferDesc.stride = sizeof(uint32_t);
            bufferDesc.initialData = pixels;
            auto buffer = device.CreateBuffer(bufferDesc);
            ASSERT_TRUE(buffer != nullptr);
            device.UpdateTexture(texture.get(), pixels, 0, 1);
            EXPECT_TRUE(commands->IsRecording());
            commands->End();
            device.ExecuteCommandList(commands);
            device.EndFrame();
        }
        device.WaitForIdle();
    }

    TEST(Wave2Rhi_D3D12ClampRenderTargetCount)
    {
        EXPECT_EQ(D3D12::ClampRenderTargetCount(0), 0u);
        EXPECT_EQ(D3D12::ClampRenderTargetCount(8), 8u);
        EXPECT_EQ(D3D12::ClampRenderTargetCount(UINT32_MAX), 8u);
    }
#endif

#ifdef _WIN32
    TEST(Wave2Rhi_D3D11FullscreenAndDepthOnlyPipeline)
    {
        D3D11::D3D11Device device;
        RHIDeviceDesc deviceDesc;
        deviceDesc.enableDebugLayer = false;
        ASSERT_TRUE(device.Initialize(deviceDesc));
        RHIShaderDesc shader;
        shader.stage = RHIShaderStage::Vertex;
        shader.sourceCode = "float4 main(uint id : SV_VertexID) : SV_Position { "
                            "return float4((id << 1) & 2, id & 2, 0, 1); }";
        auto vs = device.CreateShader(shader);
        shader.stage = RHIShaderStage::Pixel;
        shader.sourceCode = "float4 main() : SV_Target { return float4(1,0,0,1); }";
        auto ps = device.CreateShader(shader);
        ASSERT_TRUE(vs && ps);
        auto color = device.CreatePipelineState({}, vs.get(), ps.get());
        auto depth = device.CreatePipelineState({}, vs.get(), nullptr);
        vs.reset();
        ps.reset();
        ASSERT_TRUE(color && color->IsValid() && depth && depth->IsValid());
        auto* commands = device.GetImmediateCommandList();
        commands->SetPipelineState(color.get());
        Microsoft::WRL::ComPtr<ID3D11PixelShader> bound;
        device.GetD3D11Context()->PSGetShader(&bound, nullptr, nullptr);
        EXPECT_TRUE(bound.Get() != nullptr);
        bound.Reset();
        commands->SetPipelineState(depth.get());
        device.GetD3D11Context()->PSGetShader(&bound, nullptr, nullptr);
        EXPECT_TRUE(bound.Get() == nullptr);
    }

    TEST(Wave2Rhi_D3D11VolumeUploadAndSinglePlaneReadback)
    {
        D3D11::D3D11Device device;
        RHIDeviceDesc deviceDesc;
        deviceDesc.enableDebugLayer = false;
        ASSERT_TRUE(device.Initialize(deviceDesc));
        RHITextureDesc desc;
        desc.type = RHITextureType::Texture3D;
        desc.depth = 3;
        desc.format = PixelFormat::R8_UNORM;
        auto texture = device.CreateTexture(desc);
        ASSERT_TRUE(texture && texture->IsValid());
        IRHIDevice& rhi = device;
        const uint8_t volume[] = {1, 2, 3};
        const uint8_t first = 7;
        const uint8_t last = 9;
        rhi.UpdateTexture(texture.get(), volume);
        rhi.UpdateTexture(texture.get(), &first, 0, 0);
        rhi.UpdateTexture(texture.get(), &last, 0, 2);

        D3D11_TEXTURE3D_DESC staging{};
        staging.Width = staging.Height = staging.MipLevels = 1;
        staging.Depth = 3;
        staging.Format = DXGI_FORMAT_R8_UNORM;
        staging.Usage = D3D11_USAGE_STAGING;
        staging.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        Microsoft::WRL::ComPtr<ID3D11Texture3D> copy;
        ASSERT_TRUE(SUCCEEDED(device.GetD3D11Device()->CreateTexture3D(&staging, nullptr, &copy)));
        auto* context = device.GetD3D11Context();
        context->CopyResource(copy.Get(), static_cast<D3D11::D3D11Texture*>(texture.get())->GetD3D11Resource());
        D3D11_MAPPED_SUBRESOURCE mapped{};
        ASSERT_TRUE(SUCCEEDED(context->Map(copy.Get(), 0, D3D11_MAP_READ, 0, &mapped)));
        const auto* bytes = static_cast<const uint8_t*>(mapped.pData);
        EXPECT_EQ(bytes[0], first);
        EXPECT_EQ(bytes[mapped.DepthPitch], volume[1]);
        EXPECT_EQ(bytes[mapped.DepthPitch * 2], last);
        context->Unmap(copy.Get(), 0);
    }

    TEST(Wave2Rhi_D3D11OversizedBufferRejectedBeforeNarrowing)
    {
        D3D11::D3D11Device device;
        RHIBufferDesc desc;
        desc.size = (uint64_t{1} << 32) + 16;
        EXPECT_TRUE(device.CreateBuffer(desc) == nullptr);
    }
#endif

#ifdef SPARK_VULKAN_SUPPORT
    TEST(Wave2Rhi_VulkanShaderTracksRequiredDescriptorSlots)
    {
        // SPIR-V header and OpDecorate Binding instructions, followed by a truncated instruction.
        const uint32_t words[] = {0x07230203, 0x00010000, 0,  4,  0,       0x40047, 1,  33, 0,
                                  0x40047,    2,          33, 29, 0x40047, 3,       33, 32, 0x40047};
        const auto* data = reinterpret_cast<const uint8_t*>(words);
        Vulkan::VulkanShader shader({}, VK_NULL_HANDLE, VK_NULL_HANDLE,
                                    std::vector<uint8_t>(data, data + sizeof(words)));
        EXPECT_EQ(shader.GetBindingMask(), (1u << 29) | 1u);
    }

    TEST(Wave2Rhi_VulkanBufferDefersTwoCompletedFrames)
    {
        auto queue = std::make_shared<DeferredDeletionQueue>(2);
        {
            Vulkan::VulkanBuffer buffer({}, VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE, queue);
        }
        EXPECT_EQ(queue->GetPendingCount(), 1u);
        queue->ProcessQueue();
        EXPECT_EQ(queue->GetPendingCount(), 1u);
        queue->ProcessQueue();
        EXPECT_EQ(queue->GetPendingCount(), 0u);
    }
#endif
} // namespace
