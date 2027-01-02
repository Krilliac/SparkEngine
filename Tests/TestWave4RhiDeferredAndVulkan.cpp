// The coordinator registers this translation unit in SparkTests.
#include "TestFramework.h"
#include "Core/Platform.h"
#include "Graphics/RHI/Vulkan/VulkanLoader.h"

#ifdef SPARK_OPENGL_SUPPORT
#include "Graphics/RHI/NullRHIResources.h"
#include "OpenGLTestSupport.h"
#endif

#ifdef SPARK_PLATFORM_WINDOWS
#include "Graphics/RHI/D3D11/D3D11Device.h"
#include "Graphics/RenderPipeline.h"
#include "RHI210D3D11EngineFixture.h"
#endif

#include <array>
#include <cstdint>
#include <cstring>
#include <string>
#include <future>
#include <vector>

namespace
{
    using Spark::RHI::Vulkan::VulkanLoader;

    TEST(Wave4Rhi_VulkanLiveProbeDoesNotRequireAnICD)
    {
        VulkanLoader loader;
        const bool found = loader.EnsureLoaded();
        EXPECT_EQ(loader.IsAvailable(), found);
        EXPECT_FALSE(loader.GetDiagnostics().empty());
#ifdef SPARK_VULKAN_SUPPORT
        EXPECT_EQ(loader.GetGlobalFunctions().CreateInstance != nullptr, found);
        EXPECT_EQ(loader.GetInstanceProcAddr() != nullptr, found);
#endif
    }

    TEST(Wave4Rhi_VulkanMissingRuntimeFailsCleanly)
    {
        VulkanLoader missing(nullptr);
        EXPECT_FALSE(missing.EnsureLoaded());
        EXPECT_FALSE(missing.IsAvailable());
        EXPECT_TRUE(missing.GetDiagnostics().find("vkGetInstanceProcAddr") != std::string::npos);
        missing.Shutdown();
        EXPECT_FALSE(missing.EnsureLoaded());
    }

    TEST(Wave4Rhi_VulkanConcurrentProbesAgree)
    {
        VulkanLoader loader;
        std::array<std::future<bool>, 4> results;
        for (auto& result : results)
        {
            result = std::async(std::launch::async, [&loader] { return loader.EnsureLoaded(); });
        }
        for (auto& result : results)
        {
            EXPECT_EQ(result.get(), loader.IsAvailable());
        }
    }

#ifdef SPARK_VULKAN_SUPPORT
    // Only the resolvers and DeviceWaitIdle are invoked. All other entries are
    // opaque sentinels, and the mock handles are never passed to a Vulkan driver.
    VkInstance MockInstance()
    {
        static int token;
        return reinterpret_cast<VkInstance>(&token);
    }

    VkDevice MockDevice()
    {
        static int token;
        return reinterpret_cast<VkDevice>(&token);
    }

    VKAPI_ATTR void VKAPI_CALL Sentinel() {}

    VKAPI_ATTR VkResult VKAPI_CALL MockIdle(VkDevice device)
    {
        return device == MockDevice() ? VK_SUCCESS : VK_ERROR_DEVICE_LOST;
    }

    VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL DeviceProc(VkDevice device, const char* name)
    {
        if (device != MockDevice())
        {
            return nullptr;
        }
        return std::strcmp(name, "vkDeviceWaitIdle") == 0 ? reinterpret_cast<PFN_vkVoidFunction>(MockIdle) : Sentinel;
    }

    VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL InstanceProc(VkInstance instance, const char* name)
    {
        if (!instance)
        {
            return std::strcmp(name, "vkEnumerateInstanceVersion") == 0 ? nullptr : Sentinel;
        }
        if (instance != MockInstance())
        {
            return nullptr;
        }
        return std::strcmp(name, "vkGetDeviceProcAddr") == 0 ? reinterpret_cast<PFN_vkVoidFunction>(DeviceProc)
                                                             : Sentinel;
    }

    VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL MissingCreate(VkInstance instance, const char* name)
    {
        return std::strcmp(name, "vkCreateInstance") == 0 ? nullptr : InstanceProc(instance, name);
    }

    TEST(Wave4Rhi_VulkanMissingRequiredGlobalRejectsPartialTable)
    {
        VulkanLoader loader(MissingCreate);
        EXPECT_FALSE(loader.EnsureLoaded());
        EXPECT_TRUE(loader.GetDiagnostics().find("vkCreateInstance") != std::string::npos);
        EXPECT_TRUE(loader.GetGlobalFunctions().EnumerateInstanceLayerProperties == nullptr);
    }

    TEST(Wave4Rhi_VulkanRepeatedLoadAndShutdown)
    {
        VulkanLoader loader(InstanceProc);
        ASSERT_TRUE(loader.EnsureLoaded());
        ASSERT_TRUE(loader.EnsureLoaded());
        EXPECT_TRUE(loader.GetGlobalFunctions().CreateInstance != nullptr);
        EXPECT_TRUE(loader.GetGlobalFunctions().EnumerateInstanceVersion == nullptr);
        loader.Shutdown();
        loader.Shutdown();
        EXPECT_FALSE(loader.IsAvailable());
        EXPECT_TRUE(loader.GetGlobalFunctions().CreateInstance == nullptr);
        EXPECT_TRUE(loader.EnsureLoaded());
    }

    TEST(Wave4Rhi_VulkanDispatchResolvesThroughCorrectHandles)
    {
        VulkanLoader loader(InstanceProc);
        VulkanLoader::InstanceFunctions instance;
        VulkanLoader::DeviceFunctions device;
        ASSERT_TRUE(loader.EnsureLoaded());
        EXPECT_FALSE(loader.LoadDeviceFunctions(MockDevice(), device));
        ASSERT_TRUE(loader.LoadInstanceFunctions(MockInstance(), instance));
        EXPECT_TRUE(instance.CreateDevice && instance.GetDeviceProcAddr == DeviceProc);
        ASSERT_TRUE(loader.LoadDeviceFunctions(MockDevice(), device));
        ASSERT_TRUE(device.DeviceWaitIdle && device.QueueSubmit && device.WaitForFences);
        EXPECT_TRUE(device.DeviceWaitIdle(MockDevice()) == VK_SUCCESS);
        loader.Shutdown();
        EXPECT_FALSE(loader.LoadDeviceFunctions(MockDevice(), device));
        EXPECT_TRUE(device.DeviceWaitIdle == nullptr);
    }

    TEST(Wave4Rhi_VulkanFailedResolutionClearsPreviousDispatch)
    {
        VulkanLoader loader(InstanceProc);
        VulkanLoader::InstanceFunctions instance;
        VulkanLoader::DeviceFunctions device;
        ASSERT_TRUE(loader.EnsureLoaded());
        ASSERT_TRUE(loader.LoadInstanceFunctions(MockInstance(), instance));
        ASSERT_TRUE(loader.LoadDeviceFunctions(MockDevice(), device));
        EXPECT_FALSE(loader.LoadDeviceFunctions(reinterpret_cast<VkDevice>(MockInstance()), device));
        EXPECT_TRUE(device.GetDeviceQueue == nullptr);
        EXPECT_TRUE(loader.GetDiagnostics().find("vkDestroyDevice") != std::string::npos);
        EXPECT_FALSE(loader.LoadInstanceFunctions(nullptr, instance));
        EXPECT_TRUE(instance.GetDeviceProcAddr == nullptr);
        EXPECT_FALSE(loader.LoadDeviceFunctions(MockDevice(), device));
    }
#endif

#ifdef SPARK_OPENGL_SUPPORT
    using namespace Spark::RHI;
    using OpenGL::GLCommandList;

    struct TraceList final : GLCommandList
    {
        TraceList() : GLCommandList(true, nullptr) {}

        std::vector<std::string> events;
        NullTexture color{RHITextureDesc{}};
        NullTexture depth{RHITextureDesc{}};
        NullBuffer buffer{RHIBufferDesc{}};
        NullSampler sampler{RHISamplerDesc{}};
        NullPipelineState pipeline{RHIPipelineStateDesc{}};
        RHIPrimitiveTopology topology = RHIPrimitiveTopology::TriangleList;
        uint32_t indexOffset = 0;

        void SetRenderTargets(IRHITexture* const* targets, uint32_t count, IRHITexture* ds) override
        {
            EXPECT_TRUE(count == 2 && targets[0] == &color && !targets[1] && ds == &depth);
            events.emplace_back("targets");
        }
        void ClearRenderTarget(IRHITexture* target, const float rgba[4]) override
        {
            EXPECT_TRUE(target == &color && rgba[0] == 1 && rgba[1] == 0 && rgba[2] == 0.5f && rgba[3] == 1);
            events.emplace_back("clear");
        }
        void ClearDepthStencil(IRHITexture* target, float value, uint8_t stencil) override
        {
            EXPECT_TRUE(target == &depth && value == 0.25f && stencil == 9);
            events.emplace_back("depth");
        }
        void SetViewport(const RHIViewport& vp) override
        {
            EXPECT_TRUE(vp.x == 2 && vp.width == 320 && vp.height == 240);
            events.emplace_back("viewport");
        }
        void SetScissorRect(const RHIScissorRect& rect) override
        {
            EXPECT_TRUE(rect.left == 3 && rect.bottom == 27);
            events.emplace_back("scissor");
        }
        void SetPipelineState(IRHIPipelineState* value) override
        {
            EXPECT_TRUE(value == &pipeline);
            events.emplace_back("pipeline");
        }
        void SetPrimitiveTopology(RHIPrimitiveTopology value) override
        {
            topology = value;
            events.emplace_back("topology");
        }
        void SetVertexBuffer(IRHIBuffer* value, uint32_t slot, uint32_t offset) override
        {
            EXPECT_TRUE(value == &buffer && slot == 3 && offset == 48);
            events.emplace_back("vertex");
        }
        void SetIndexBuffer(IRHIBuffer* value, uint32_t offset) override
        {
            EXPECT_TRUE(value == &buffer);
            indexOffset = offset;
            events.emplace_back("index");
        }
        void SetConstantBuffer(RHIShaderStage stage, uint32_t slot, IRHIBuffer* value) override
        {
            EXPECT_TRUE(stage == RHIShaderStage::Vertex && slot == 4 && value == &buffer);
            events.emplace_back("constant");
        }
        void SetShaderResource(RHIShaderStage stage, uint32_t slot, IRHITexture* value) override
        {
            EXPECT_TRUE(stage == RHIShaderStage::Compute && slot == 5 && value == &color);
            events.emplace_back("resource");
        }
        void SetSampler(RHIShaderStage stage, uint32_t slot, IRHISampler* value) override
        {
            EXPECT_TRUE(stage == RHIShaderStage::Pixel && slot == 6 && value == &sampler);
            events.emplace_back("sampler");
        }
        void Draw(uint32_t count, uint32_t start) override
        {
            EXPECT_TRUE(count == 6 && start == 1);
            events.emplace_back("draw");
        }
        void DrawIndexed(uint32_t count, uint32_t start, int32_t base) override
        {
            EXPECT_TRUE(count == 12 && start == 4 && base == -3);
            EXPECT_TRUE(topology == RHIPrimitiveTopology::LineList && indexOffset == 16);
            events.emplace_back("indexed");
        }
        void DrawInstanced(uint32_t count, uint32_t instances, uint32_t first, uint32_t id) override
        {
            EXPECT_TRUE(count == 8 && instances == 3 && first == 1 && id == 2);
            events.emplace_back("instanced");
        }
        void DrawIndexedInstanced(uint32_t count, uint32_t instances, uint32_t first, int32_t base,
                                  uint32_t id) override
        {
            EXPECT_TRUE(count == 9 && instances == 5 && first == 3 && base == -4 && id == 7);
            events.emplace_back("indexed-instanced");
        }
        void Dispatch(uint32_t x, uint32_t y, uint32_t z) override
        {
            EXPECT_TRUE(x == 2 && y == 3 && z == 5);
            events.emplace_back("dispatch");
        }
        void DrawInstancedIndirect(IRHIBuffer* args, uint32_t offset) override
        {
            EXPECT_TRUE(args == &buffer && offset == 4);
            events.emplace_back("indirect");
        }
        void DrawIndexedInstancedIndirect(IRHIBuffer* args, uint32_t offset) override
        {
            EXPECT_TRUE(args == &buffer && offset == 8);
            events.emplace_back("indexed-indirect");
        }
        void DispatchIndirect(IRHIBuffer* args, uint32_t offset) override
        {
            EXPECT_TRUE(args == &buffer && offset == 12);
            events.emplace_back("dispatch-indirect");
        }
        void CopyTexture(IRHITexture* dst, IRHITexture* src) override
        {
            EXPECT_TRUE(dst == &color && src == &depth);
            events.emplace_back("copy");
        }
        void BeginEvent(const char* name) override { events.emplace_back(name); }
        void EndEvent() override { events.emplace_back("end"); }
        void SetMarker(const char* name) override { events.emplace_back(name); }
    };

    struct TraceDevice final : OpenGL::GLDevice
    {
        TraceList trace;
        IRHICommandList* GetImmediateCommandList() override { return &trace; }
    };

    TEST(Wave4Rhi_GlDeferredAllOperationsInOrder)
    {
        TraceList target;
        GLCommandList list(false, nullptr);
        IRHITexture* targets[]{&target.color, nullptr};
        float color[]{1, 0, 0.5f, 1};
        list.Begin();
        list.BeginEvent("begin");
        list.SetRenderTargets(targets, 2, &target.depth);
        list.ClearRenderTarget(&target.color, color);
        list.ClearDepthStencil(&target.depth, 0.25f, 9);
        list.SetViewport({2, 0, 320, 240});
        list.SetScissorRect({3, 4, 25, 27});
        list.SetPipelineState(&target.pipeline);
        list.SetPrimitiveTopology(RHIPrimitiveTopology::LineList);
        list.SetVertexBuffer(&target.buffer, 3, 48);
        list.SetIndexBuffer(&target.buffer, 16);
        list.SetConstantBuffer(RHIShaderStage::Vertex, 4, &target.buffer);
        list.SetShaderResource(RHIShaderStage::Compute, 5, &target.color);
        list.SetSampler(RHIShaderStage::Pixel, 6, &target.sampler);
        list.Draw(6, 1);
        list.DrawIndexed(12, 4, -3);
        list.DrawInstanced(8, 3, 1, 2);
        list.DrawIndexedInstanced(9, 5, 3, -4, 7);
        list.Dispatch(2, 3, 5);
        list.DrawInstancedIndirect(&target.buffer, 4);
        list.DrawIndexedInstancedIndirect(&target.buffer, 8);
        list.DispatchIndirect(&target.buffer, 12);
        list.CopyTexture(&target.color, &target.depth);
        list.SetMarker("marker");
        list.EndEvent();
        list.End();
        targets[0] = nullptr;
        color[0] = 0;
        EXPECT_TRUE(target.events.empty());
        EXPECT_EQ(list.GetRecordedCommandCount(), 24u);
        ASSERT_TRUE(list.Replay(target));
        const std::vector<std::string> expected{"begin",
                                                "targets",
                                                "clear",
                                                "depth",
                                                "viewport",
                                                "scissor",
                                                "pipeline",
                                                "topology",
                                                "vertex",
                                                "index",
                                                "constant",
                                                "resource",
                                                "sampler",
                                                "draw",
                                                "indexed",
                                                "instanced",
                                                "indexed-instanced",
                                                "dispatch",
                                                "indirect",
                                                "indexed-indirect",
                                                "dispatch-indirect",
                                                "copy",
                                                "marker",
                                                "end"};
        EXPECT_TRUE(target.events == expected);
    }

    TEST(Wave4Rhi_GlDeferredOwnsLabels)
    {
        GLCommandList list(false, nullptr);
        list.Begin();
        {
            std::string text(200, 'a');
            list.BeginEvent(text.c_str());
            text.assign(200, 'b');
            list.SetMarker(text.c_str());
            text.assign(200, 'c');
        }
        list.EndEvent();
        list.End();
        TraceList target;
        ASSERT_TRUE(list.Replay(target));
        ASSERT_EQ(target.events.size(), 3u);
        EXPECT_EQ(target.events[0], std::string(200, 'a'));
        EXPECT_EQ(target.events[1], std::string(200, 'b'));
    }

    TEST(Wave4Rhi_GlRejectsRecordingOutsideBeginEnd)
    {
        GLCommandList list(false, nullptr);
        TraceList target;
        list.Draw(6, 1);
        list.End();
        EXPECT_FALSE(list.Replay(target));
        list.Begin();
        list.SetMarker("recorded");
        list.End();
        list.SetMarker("discarded");
        EXPECT_EQ(list.GetRecordedCommandCount(), 1u);
        EXPECT_TRUE(list.Replay(target));
        EXPECT_TRUE(target.events == std::vector<std::string>{"recorded"});
    }

    TEST(Wave4Rhi_GlOpenRecordingCannotBeSubmitted)
    {
        TraceDevice device;
        auto list = device.CreateDeferredCommandList();
        list->Begin();
        list->Draw(6, 1);
        device.ExecuteCommandList(list.get());
        EXPECT_TRUE(device.trace.events.empty());
        list->End();
        device.ExecuteCommandList(list.get());
        EXPECT_TRUE(device.trace.events == std::vector<std::string>{"draw"});
    }

    TEST(Wave4Rhi_GlResetDiscardsClosedAndOpenStreams)
    {
        GLCommandList list(false, nullptr);
        TraceList target;
        for (bool close : {false, true})
        {
            list.Begin();
            list.SetMarker("old");
            if (close)
            {
                list.End();
            }
            list.Reset();
            EXPECT_FALSE(list.IsRecording());
            EXPECT_EQ(list.GetRecordedCommandCount(), 0u);
            EXPECT_FALSE(list.Replay(target));
        }
        list.Begin();
        list.SetMarker("new");
        list.End();
        EXPECT_TRUE(list.Replay(target));
        EXPECT_TRUE(target.events == std::vector<std::string>{"new"});
    }

    TEST(Wave4Rhi_GlBeginReplacesPreviousRecording)
    {
        GLCommandList list(false, nullptr);
        TraceList target;
        list.Begin();
        list.SetMarker("first");
        list.End();
        list.Begin();
        EXPECT_TRUE(list.IsRecording());
        list.SetMarker("second");
        list.End();
        ASSERT_TRUE(list.Replay(target));
        EXPECT_TRUE(target.events == std::vector<std::string>{"second"});
    }

    TEST(Wave4Rhi_GlRejectsDeferredReplayTargetAndImmediateSource)
    {
        GLCommandList list(false, nullptr);
        GLCommandList other(false, nullptr);
        TraceList target;
        list.Begin();
        list.SetMarker("ignored");
        list.End();
        other.Begin();
        EXPECT_FALSE(list.Replay(other));
        EXPECT_FALSE(target.Replay(target));
        EXPECT_EQ(other.GetRecordedCommandCount(), 0u);
    }

    TEST(Wave4Rhi_GlDeviceReplaysOnlyClosedListsInSubmissionOrder)
    {
        TraceDevice device;
        auto a = device.CreateDeferredCommandList();
        auto b = device.CreateDeferredCommandList();
        auto open = device.CreateDeferredCommandList();
        a->Begin();
        a->SetMarker("a");
        a->End();
        b->Begin();
        b->SetMarker("b");
        b->End();
        open->Begin();
        open->SetMarker("open");
        IRHICommandList* batch[]{b.get(), nullptr, open.get(), a.get(), &device.trace, b.get()};
        device.ExecuteCommandLists(batch);
        const std::vector<std::string> expected{"b", "a", "b"};
        EXPECT_TRUE(device.trace.events == expected);
    }

    TEST(Wave4Rhi_GlNativeReplayRestoresViewportAndClearsTexture)
    {
        SparkGLTest::GLTestDevice gl;
        SparkGLTest::RequireGL(gl);
        auto texture = SparkGLTest::MakeTexture(gl.device, 4, 4, Spark::RHI::PixelFormat::R8G8B8A8_UNORM,
                                                RHITextureUsage::RenderTarget);
        ASSERT_TRUE(texture);
        glViewport(2, 3, 11, 13);
        auto list = gl.device.CreateDeferredCommandList();
        const float red[]{1, 0, 0, 1};
        list->Begin();
        list->SetViewport({0, 0, 4, 4});
        list->ClearRenderTarget(texture.get(), red);
        list->End();
        gl.device.ExecuteCommandList(list.get());
        GLint viewport[4]{};
        glGetIntegerv(GL_VIEWPORT, viewport);
        EXPECT_TRUE(viewport[0] == 2 && viewport[1] == 3 && viewport[2] == 11 && viewport[3] == 13);
        std::array<uint8_t, 64> pixels{};
        glGetTextureImage(static_cast<OpenGL::GLTexture*>(texture.get())->GetGLTexture(), 0, GL_RGBA, GL_UNSIGNED_BYTE,
                          static_cast<GLsizei>(pixels.size()), pixels.data());
        EXPECT_TRUE(pixels[0] == 255 && pixels[1] == 0 && pixels[2] == 0 && pixels[3] == 255);
        EXPECT_EQ(gl.Errors(), 0);
    }

    TEST(Wave4Rhi_GlDeferredSkipsDestroyedResourcesAndRestoresMutatedPipelineVao)
    {
        SparkGLTest::GLTestDevice gl;
        SparkGLTest::RequireGL(gl);
        auto ephemeral = SparkGLTest::MakeTexture(gl.device, 4, 4, Spark::RHI::PixelFormat::R8G8B8A8_UNORM,
                                                  RHITextureUsage::RenderTarget);
        auto survivor = SparkGLTest::MakeTexture(gl.device, 4, 4, Spark::RHI::PixelFormat::R8G8B8A8_UNORM,
                                                 RHITextureUsage::RenderTarget);
        ASSERT_TRUE(ephemeral && survivor);

        RHIBufferDesc ibDesc{};
        ibDesc.size = 16;
        ibDesc.stride = 4;
        ibDesc.usage = RHIBufferUsage::Index;
        auto preBoundIb = gl.device.CreateBuffer(ibDesc);
        auto deferredIb = gl.device.CreateBuffer(ibDesc);
        ASSERT_TRUE(preBoundIb && deferredIb);

        RHIShaderDesc vsDesc{};
        vsDesc.stage = RHIShaderStage::Vertex;
        vsDesc.language = ShaderLanguage::GLSL;
        vsDesc.sourceCode = "#version 450 core\nvoid main() { gl_Position = vec4(0.0); }\n";
        RHIShaderDesc psDesc{};
        psDesc.stage = RHIShaderStage::Pixel;
        psDesc.language = ShaderLanguage::GLSL;
        psDesc.sourceCode = "#version 450 core\nout vec4 c;\nvoid main() { c = vec4(0.0, 1.0, 0.0, 1.0); }\n";
        auto vs = gl.device.CreateShader(vsDesc);
        auto ps = gl.device.CreateShader(psDesc);
        ASSERT_TRUE(vs && ps);
        auto pso = gl.device.CreatePipelineState(RHIPipelineStateDesc{}, vs.get(), ps.get());
        ASSERT_TRUE(pso != nullptr);
        const GLuint psoVao = static_cast<OpenGL::GLPipelineState*>(pso.get())->GetGLVAO();
        const GLuint origElement = static_cast<OpenGL::GLBuffer*>(preBoundIb.get())->GetGLBuffer();
        glVertexArrayElementBuffer(psoVao, origElement);

        auto list = gl.device.CreateDeferredCommandList();
        const float green[]{0, 1, 0, 1};
        list->Begin();
        list->ClearRenderTarget(ephemeral.get(), green);
        list->SetIndexBuffer(deferredIb.get(), 0);
        list->SetPipelineState(pso.get());
        list->ClearRenderTarget(survivor.get(), green);
        list->End();

        // Destroy ephemeral texture BEFORE submission; replay must not dereference freed memory.
        ephemeral.reset();
        gl.device.ExecuteCommandList(list.get());

        GLint restoredElement = 0;
        glGetVertexArrayiv(psoVao, GL_ELEMENT_ARRAY_BUFFER_BINDING, &restoredElement);
        EXPECT_EQ(static_cast<GLuint>(restoredElement), origElement);

        std::array<uint8_t, 64> pixels{};
        glGetTextureImage(static_cast<OpenGL::GLTexture*>(survivor.get())->GetGLTexture(), 0, GL_RGBA, GL_UNSIGNED_BYTE,
                          static_cast<GLsizei>(pixels.size()), pixels.data());
        EXPECT_TRUE(pixels[0] == 0 && pixels[1] == 255 && pixels[2] == 0 && pixels[3] == 255);
        EXPECT_EQ(gl.Errors(), 0);
    }
#endif

#ifdef SPARK_PLATFORM_WINDOWS
    TEST(Wave4Rhi_D3D11WaitBeforeInitialization)
    {
        Spark::RHI::D3D11::D3D11Device device;
        device.WaitForIdle();
        EXPECT_TRUE(device.GetD3D11Context() == nullptr);
    }

    TEST(Wave4Rhi_WindowsPeDoesNotHardImportVulkan1Dll)
    {
        auto checkModuleImports = [](HMODULE mod)
        {
            ASSERT_TRUE(mod != nullptr);
            const auto* base = reinterpret_cast<const uint8_t*>(mod);
            const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
            ASSERT_EQ(dos->e_magic, IMAGE_DOS_SIGNATURE);
            const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
            ASSERT_EQ(nt->Signature, IMAGE_NT_SIGNATURE);
            const auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
            ASSERT_TRUE(dir.VirtualAddress > 0);
            const auto* desc = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(base + dir.VirtualAddress);
            bool sawKernel32 = false;
            bool sawHardVulkan = false;
            for (; desc->Name != 0; ++desc)
            {
                const char* dllName = reinterpret_cast<const char*>(base + desc->Name);
                if (_stricmp(dllName, "KERNEL32.dll") == 0)
                {
                    sawKernel32 = true;
                }
                if (_stricmp(dllName, "vulkan-1.dll") == 0)
                {
                    sawHardVulkan = true;
                }
            }
            EXPECT_TRUE(sawKernel32);
            EXPECT_FALSE(sawHardVulkan);
        };
        checkModuleImports(GetModuleHandleW(nullptr));
        if (HMODULE runtimeMod = GetModuleHandleW(L"SparkRuntime.dll"))
        {
            checkModuleImports(runtimeMod);
        }
    }

    TEST(Wave4Rhi_D3D11WarpIdleCompletesClearAndCopy)
    {
        if (GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "wine_get_version"))
        {
            SKIP_TEST("WARP is unavailable under Wine");
        }
        RHI210::ScopedEnvironmentVariable warp(L"SPARK_D3D11_DRIVER", L"warp");
        Spark::RHI::D3D11::D3D11Device device;
        Spark::RHI::RHIDeviceDesc options;
        options.enableDebugLayer = false;
        ASSERT_TRUE(device.Initialize(options));
        ASSERT_TRUE(device.IsSoftwareDevice());
        auto* native = device.GetD3D11Device();
        auto* context = device.GetD3D11Context();

        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = desc.Height = 512;
        desc.ArraySize = desc.MipLevels = desc.SampleDesc.Count = 1;
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.BindFlags = D3D11_BIND_RENDER_TARGET;
        ComPtr<ID3D11Texture2D> source, staging;
        ComPtr<ID3D11RenderTargetView> view;
        ASSERT_TRUE(SUCCEEDED(native->CreateTexture2D(&desc, nullptr, source.GetAddressOf())));
        ASSERT_TRUE(SUCCEEDED(native->CreateRenderTargetView(source.Get(), nullptr, view.GetAddressOf())));
        desc.Usage = D3D11_USAGE_STAGING;
        desc.BindFlags = 0;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ASSERT_TRUE(SUCCEEDED(native->CreateTexture2D(&desc, nullptr, staging.GetAddressOf())));
        const D3D11_QUERY_DESC eventDesc{D3D11_QUERY_EVENT, 0};
        ComPtr<ID3D11Query> witness;
        ASSERT_TRUE(SUCCEEDED(native->CreateQuery(&eventDesc, witness.GetAddressOf())));
        const float magenta[]{1, 0, 1, 1};
        context->ClearRenderTargetView(view.Get(), magenta);
        context->CopyResource(staging.Get(), source.Get());
        context->End(witness.Get());
        device.WaitForIdle();

        // Neither check is allowed to flush or wait on behalf of WaitForIdle.
        BOOL complete = FALSE;
        EXPECT_TRUE(context->GetData(witness.Get(), &complete, sizeof(complete), D3D11_ASYNC_GETDATA_DONOTFLUSH) ==
                    S_OK);
        EXPECT_TRUE(complete != FALSE);
        D3D11_MAPPED_SUBRESOURCE mapped{};
        ASSERT_TRUE(context->Map(staging.Get(), 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &mapped) == S_OK);
        const auto* pixel = static_cast<const uint8_t*>(mapped.pData);
        EXPECT_TRUE(pixel[0] == 255 && pixel[1] == 0 && pixel[2] == 255 && pixel[3] == 255);
        context->Unmap(staging.Get(), 0);
    }

    using Spark::Graphics::RenderPipeline;
    using Phase = RenderPipeline::PassPhase;
    using Mode = RenderPipeline::ExecutionMode;

    struct PipelineTrace
    {
        Spark::Graphics::RenderDevice device;
        RenderPipeline pipeline;
        std::vector<std::string> calls;

        PipelineTrace() { ASSERT_TRUE(pipeline.Initialize(&device)); }

        void Add(std::string name, Phase phase, int priority = 0)
        {
            pipeline.RegisterPass(
                name, phase,
                [this, name](Spark::Graphics::RenderGraph& graph)
                {
                    graph.AddPass(
                        name, Spark::Graphics::RenderGraphPassType::Graphics,
                        [](Spark::Graphics::RenderGraphBuilder&) {},
                        [this, name](const Spark::Graphics::RenderGraphResourceRegistry&) { calls.push_back(name); });
                },
                priority);
        }

        void Run(Mode mode)
        {
            calls.clear();
            pipeline.SetExecutionMode(mode);
            pipeline.ExecuteFrame(DirectX::XMMatrixIdentity(), DirectX::XMMatrixIdentity(), {});
        }
    };

    TEST(Wave4Rhi_PipelineAllSevenPhasesSurviveGraphCulling)
    {
        PipelineTrace trace;
        trace.Add("DebugPass", Phase::Debug);
        trace.Add("UIPass", Phase::UI);
        trace.Add("PostProcessPass", Phase::PostProcess);
        trace.Add("TransparentPass", Phase::Transparent);
        trace.Add("LightingPass", Phase::Lighting);
        trace.Add("GeometryPass", Phase::Geometry);
        trace.Add("ShadowPass", Phase::Shadow);
        const std::vector<std::string> expected{"ShadowPass",      "GeometryPass", "LightingPass", "TransparentPass",
                                                "PostProcessPass", "UIPass",       "DebugPass"};
        trace.Run(Mode::Sequential);
        EXPECT_TRUE(trace.calls == expected);
        trace.Run(Mode::RenderGraphBased);
        EXPECT_TRUE(trace.calls == expected);
        const auto& graph = *trace.pipeline.GetRenderGraph();
        EXPECT_EQ(graph.GetStats().executedPasses, 7u);
        EXPECT_EQ(graph.GetStats().culledPasses, 0u);
        ASSERT_EQ(graph.GetPasses().size(), expected.size());
        for (size_t i = 1; i < graph.GetPasses().size(); ++i)
        {
            const auto& reads = graph.GetPasses()[i]->GetReads();
            const auto& writes = graph.GetPasses()[i - 1]->GetWrites();
            ASSERT_TRUE(!reads.empty() && !writes.empty());
            EXPECT_TRUE(reads.back() == writes.back());
        }
    }

    TEST(Wave4Rhi_PipelineStablePriorityAndDisabledPasses)
    {
        PipelineTrace trace;
        trace.Add("last", Phase::UI, 10);
        trace.Add("tie-a", Phase::UI, 1);
        trace.Add("disabled", Phase::PostProcess);
        trace.Add("first", Phase::UI, -1);
        trace.Add("tie-b", Phase::UI, 1);
        trace.Add("transparent", Phase::Transparent, 100);
        trace.pipeline.SetPassEnabled("disabled", false);
        const std::vector<std::string> expected{"transparent", "first", "tie-a", "tie-b", "last"};
        for (Mode mode : {Mode::RenderGraphBased, Mode::Sequential})
        {
            trace.Run(mode);
            EXPECT_TRUE(trace.calls == expected);
        }
        trace.pipeline.SetPassEnabled("disabled", true);
        trace.Run(Mode::RenderGraphBased);
        ASSERT_EQ(trace.calls.size(), 6u);
        EXPECT_EQ(trace.calls[1], std::string("disabled"));
    }

    TEST(Wave4Rhi_PipelineDefaultsAndChangingTerminalPass)
    {
        PipelineTrace trace;
        EXPECT_TRUE(trace.pipeline.GetExecutionMode() == Mode::RenderGraphBased);
        trace.Add("overlay", Phase::Debug);
        trace.Run(Mode::RenderGraphBased);
        const auto& graph = *trace.pipeline.GetRenderGraph();
        EXPECT_EQ(graph.GetStats().executedPasses, 6u);
        EXPECT_EQ(graph.GetStats().culledPasses, 0u);
        trace.pipeline.SetPassEnabled("overlay", false);
        trace.pipeline.SetPassEnabled("UIPass", false);
        trace.Run(Mode::RenderGraphBased);
        EXPECT_TRUE(trace.calls.empty());
        EXPECT_EQ(graph.GetStats().executedPasses, 4u);
        EXPECT_EQ(graph.GetStats().culledPasses, 0u);
        ASSERT_FALSE(graph.GetExecutionOrder().empty());
        EXPECT_EQ(graph.GetPasses()[graph.GetExecutionOrder().back()]->GetName(), std::string("PostProcessPass"));
    }
#endif
} // namespace
