#include "TestFramework.h"
#include "Core/Platform.h"
#include "Graphics/RHI/Metal/MetalDevice.h"
#include "Graphics/RHI/Vulkan/VulkanDevice.h"
#include "Graphics/RHI/Vulkan/VulkanDescriptorCache.h"
#include "Graphics/RHI/Vulkan/VulkanLoader.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <regex>
#include <string>
#include <string_view>

namespace
{
    using Spark::RHI::RHIBufferAccess;
    using Spark::RHI::RHIBufferUsage;
    using Spark::RHI::Metal::ComputeCheckedMetalBlasByteSizes;
    using Spark::RHI::Vulkan::TranslateVulkanBufferUsageBits;
    using Spark::RHI::Vulkan::VulkanLoader;

    TEST(Wave5VulkanMetal_IndirectArgs)
    {
        EXPECT_EQ(TranslateVulkanBufferUsageBits(RHIBufferUsage::IndirectArgs, RHIBufferAccess::Dynamic), 0x100u);
    }

    TEST(Wave5VulkanMetal_VertexIndirectArgs)
    {
        const auto usage = RHIBufferUsage::Vertex | RHIBufferUsage::IndirectArgs;
        EXPECT_EQ(TranslateVulkanBufferUsageBits(usage, RHIBufferAccess::Dynamic), 0x180u);
    }

    TEST(Wave5VulkanMetal_StorageIndirectArgs)
    {
        const auto usage = RHIBufferUsage::Storage | RHIBufferUsage::IndirectArgs;
        EXPECT_EQ(TranslateVulkanBufferUsageBits(usage, RHIBufferAccess::Dynamic), 0x120u);
    }

    TEST(Wave5VulkanMetal_StaticIndirectNeedsStagingDestination)
    {
        EXPECT_EQ(TranslateVulkanBufferUsageBits(RHIBufferUsage::IndirectArgs, RHIBufferAccess::Static), 0x102u);
    }

    TEST(Wave5VulkanMetal_StaticIndexCopySource)
    {
        const auto usage = RHIBufferUsage::Index | RHIBufferUsage::CopySrc;
        EXPECT_EQ(TranslateVulkanBufferUsageBits(usage, RHIBufferAccess::Static), 0x43u);
    }

    TEST(Wave5VulkanMetal_ConstantAndExplicitCopyFlags)
    {
        const auto usage = RHIBufferUsage::Constant | RHIBufferUsage::CopySrc | RHIBufferUsage::CopyDst;
        EXPECT_EQ(TranslateVulkanBufferUsageBits(usage, RHIBufferAccess::Staging), 0x13u);
        EXPECT_EQ(TranslateVulkanBufferUsageBits(usage, RHIBufferAccess::Static), 0x13u);
    }

    TEST(Wave5VulkanMetal_ReadBackHasNoImplicitUsage)
    {
        EXPECT_EQ(TranslateVulkanBufferUsageBits(RHIBufferUsage::CopySrc, RHIBufferAccess::ReadBack), 1u);
    }

    TEST(Wave5VulkanMetal_IndexedMesh)
    {
        uint64_t vertices = 0, indices = 0;
        ASSERT_TRUE(ComputeCheckedMetalBlasByteSizes(8, 24, 36, vertices, indices));
        EXPECT_EQ(vertices, 192u);
        EXPECT_EQ(indices, 144u);
    }

    TEST(Wave5VulkanMetal_NonIndexedMesh)
    {
        uint64_t vertices = 0, indices = 99;
        ASSERT_TRUE(ComputeCheckedMetalBlasByteSizes(3, 12, 0, vertices, indices));
        EXPECT_EQ(vertices, 36u);
        EXPECT_EQ(indices, 0u);
    }

    TEST(Wave5VulkanMetal_LargeUploadsPreserveLowBits)
    {
        uint64_t vertices = 0, indices = 0;
        ASSERT_TRUE(ComputeCheckedMetalBlasByteSizes(0x10000001u, 32, 0x40000001u, vertices, indices));
        EXPECT_EQ(vertices, 0x200000020ull);
        EXPECT_EQ(indices, 0x100000004ull);
    }

    TEST(Wave5VulkanMetal_ZeroVertexCountClearsOutputs)
    {
        uint64_t vertices = 1, indices = 1;
        EXPECT_FALSE(ComputeCheckedMetalBlasByteSizes(0, 24, 3, vertices, indices));
        EXPECT_EQ(vertices, 0u);
        EXPECT_EQ(indices, 0u);
    }

    TEST(Wave5VulkanMetal_ZeroStrideRejected)
    {
        uint64_t vertices = 0, indices = 0;
        EXPECT_FALSE(ComputeCheckedMetalBlasByteSizes(3, 0, 3, vertices, indices));
    }

    TEST(Wave5VulkanMetal_MaximumVertexProductIsRepresentable)
    {
        uint64_t vertices = 0, indices = 0;
        ASSERT_TRUE(ComputeCheckedMetalBlasByteSizes(UINT32_MAX, UINT32_MAX, 0, vertices, indices));
        EXPECT_EQ(vertices, 0xfffffffe00000001ull);
    }

    TEST(Wave5VulkanMetal_CombinedByteSizeOverflow)
    {
        uint64_t vertices = 1, indices = 1;
        EXPECT_FALSE(ComputeCheckedMetalBlasByteSizes(UINT32_MAX, UINT32_MAX, UINT32_MAX, vertices, indices));
        EXPECT_EQ(vertices, 0u);
        EXPECT_EQ(indices, 0u);
    }

#ifdef SPARK_VULKAN_SUPPORT
    enum class Profile
    {
        Full,
        NoExtensions,
        KhrRendering,
        NoRendering
    };

    // Only the two resolvers are called. Distinct sentinels detect dispatch through the wrong parent handle.
    int instanceToken, deviceToken;
    VKAPI_ATTR void VKAPI_CALL InstanceEntry() {}
    VKAPI_ATTR void VKAPI_CALL DeviceEntry() {}
    VKAPI_ATTR void VKAPI_CALL RenderingAlias() {}

    template <Profile profile> VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL ResolveDevice(VkDevice device, const char* proc)
    {
        const std::string_view name(proc);
        if (device != reinterpret_cast<VkDevice>(&deviceToken) ||
            (profile == Profile::NoExtensions &&
             (name.ends_with("KHR") || name.ends_with("EXT") || name == "vkCmdPushDescriptorSet")))
        {
            return nullptr;
        }
        if (profile == Profile::KhrRendering || profile == Profile::NoRendering)
        {
            if (name == "vkCmdBeginRendering" || name == "vkCmdEndRendering")
            {
                return nullptr;
            }
            if (name == "vkCmdBeginRenderingKHR" || name == "vkCmdEndRenderingKHR")
            {
                return profile == Profile::KhrRendering ? RenderingAlias : nullptr;
            }
        }
        return DeviceEntry;
    }

    template <Profile profile>
    VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL ResolveInstance(VkInstance instance, const char* proc)
    {
        const std::string_view name(proc);
        if ((instance && instance != reinterpret_cast<VkInstance>(&instanceToken)) ||
            (profile == Profile::NoExtensions && (name.ends_with("KHR") || name.ends_with("EXT"))))
        {
            return nullptr;
        }
        if (instance && name == "vkGetDeviceProcAddr")
        {
            return reinterpret_cast<PFN_vkVoidFunction>(ResolveDevice<profile>);
        }
        return InstanceEntry;
    }

    struct Dispatch
    {
        VulkanLoader::InstanceFunctions instance;
        VulkanLoader::DeviceFunctions device;

        explicit Dispatch(VulkanLoader::InstanceProcAddr resolver = ResolveInstance<Profile::Full>)
        {
            VulkanLoader loader(resolver);
            ASSERT_TRUE(loader.EnsureLoaded());
            ASSERT_TRUE(loader.LoadInstanceFunctions(reinterpret_cast<VkInstance>(&instanceToken), instance));
            ASSERT_TRUE(loader.LoadDeviceFunctions(reinterpret_cast<VkDevice>(&deviceToken), device));
        }
    };

    TEST(Wave5VulkanMetal_CommandRecordingDispatch)
    {
        const Dispatch dispatch;
        const auto& d = dispatch.device;
        EXPECT_TRUE(d.HasRenderingFunctions());
        EXPECT_TRUE(d.AllocateCommandBuffers && d.BeginCommandBuffer && d.EndCommandBuffer && d.FreeCommandBuffers);
        EXPECT_TRUE(d.ResetCommandBuffer && d.ResetCommandPool && d.CmdPipelineBarrier && d.CmdCopyImage);
        EXPECT_TRUE(d.CmdBindPipeline && d.CmdBindVertexBuffers && d.CmdBindIndexBuffer && d.CmdBindDescriptorSets);
        EXPECT_TRUE(d.CmdBeginRendering && d.CmdEndRendering && d.CmdClearColorImage && d.CmdClearDepthStencilImage);
        EXPECT_TRUE(d.CmdSetViewport && d.CmdSetScissor && d.CmdDraw && d.CmdDrawIndexed && d.CmdDispatch);
        EXPECT_TRUE(d.CmdDrawIndirect && d.CmdDrawIndexedIndirect && d.CmdDispatchIndirect);
        EXPECT_TRUE(reinterpret_cast<PFN_vkVoidFunction>(d.CmdDraw) == DeviceEntry);
    }

    TEST(Wave5VulkanMetal_DescriptorAndResourceDispatch)
    {
        const Dispatch dispatch;
        const auto& d = dispatch.device;
        EXPECT_TRUE(d.CreateDescriptorPool && d.DestroyDescriptorPool && d.ResetDescriptorPool);
        EXPECT_TRUE(d.CreateDescriptorSetLayout && d.DestroyDescriptorSetLayout && d.AllocateDescriptorSets);
        EXPECT_TRUE(d.FreeDescriptorSets && d.UpdateDescriptorSets && d.CmdPushDescriptorSetKHR);
        EXPECT_TRUE(d.CreateComputePipelines && d.DestroyPipeline && d.DestroyImageView && d.DestroySampler &&
                    d.DestroyShaderModule);
    }

    TEST(Wave5VulkanMetal_DescriptorCacheRejectsIncompleteDispatch)
    {
        Dispatch dispatch;
        dispatch.device.ResetDescriptorPool = nullptr;
        Spark::RHI::Vulkan::VulkanDescriptorCache cache;
        cache.Initialize(reinterpret_cast<VkDevice>(&deviceToken), &dispatch.device);
        cache.BeginFrame(0);
        VkDescriptorSetLayoutCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        EXPECT_TRUE(cache.GetOrCreateLayout(info) == VK_NULL_HANDLE);
        EXPECT_EQ(cache.GetCachedLayoutCount(), 0u);
        cache.Shutdown();
    }

    TEST(Wave5VulkanMetal_SurfaceAndPresentationDispatch)
    {
        const Dispatch dispatch;
        const auto& i = dispatch.instance;
        EXPECT_TRUE(i.HasSurfaceFunctions() && i.CreateHeadlessSurfaceEXT);
        EXPECT_TRUE(reinterpret_cast<PFN_vkVoidFunction>(i.DestroySurfaceKHR) == InstanceEntry);
#ifdef _WIN32
        EXPECT_TRUE(i.CreateWin32SurfaceKHR != nullptr);
#elif defined(__linux__) && __has_include(<X11/Xlib.h>)
        EXPECT_TRUE(i.CreateXlibSurfaceKHR != nullptr);
#endif
        EXPECT_TRUE(dispatch.device.HasSwapChainFunctions());
        EXPECT_TRUE(reinterpret_cast<PFN_vkVoidFunction>(dispatch.device.QueuePresentKHR) == DeviceEntry);
    }

    TEST(Wave5VulkanMetal_MissingExtensionsLeaveCoreUsable)
    {
        const Dispatch dispatch(ResolveInstance<Profile::NoExtensions>);
        EXPECT_FALSE(dispatch.instance.HasSurfaceFunctions());
        EXPECT_FALSE(dispatch.device.HasSwapChainFunctions());
        EXPECT_FALSE(dispatch.instance.CreateDebugUtilsMessengerEXT ||
                     dispatch.instance.DestroyDebugUtilsMessengerEXT || dispatch.instance.CmdBeginDebugUtilsLabelEXT ||
                     dispatch.instance.CmdEndDebugUtilsLabelEXT || dispatch.instance.CmdInsertDebugUtilsLabelEXT);
        EXPECT_FALSE(dispatch.device.CmdPushDescriptorSetKHR);
        EXPECT_TRUE(dispatch.device.HasRenderingFunctions());

        const Dispatch fullDispatch;
        EXPECT_TRUE(reinterpret_cast<PFN_vkVoidFunction>(fullDispatch.instance.CmdBeginDebugUtilsLabelEXT) ==
                    InstanceEntry);
        EXPECT_TRUE(reinterpret_cast<PFN_vkVoidFunction>(fullDispatch.instance.CmdEndDebugUtilsLabelEXT) ==
                    InstanceEntry);
        EXPECT_TRUE(reinterpret_cast<PFN_vkVoidFunction>(fullDispatch.instance.CmdInsertDebugUtilsLabelEXT) ==
                    InstanceEntry);
    }

    TEST(Wave5VulkanMetal_KhrRenderingFallback)
    {
        const Dispatch dispatch(ResolveInstance<Profile::KhrRendering>);
        EXPECT_TRUE(dispatch.device.HasRenderingFunctions());
        EXPECT_TRUE(reinterpret_cast<PFN_vkVoidFunction>(dispatch.device.CmdBeginRendering) == RenderingAlias);
        EXPECT_TRUE(reinterpret_cast<PFN_vkVoidFunction>(dispatch.device.CmdEndRendering) == RenderingAlias);
    }

    TEST(Wave5VulkanMetal_MissingRenderingDoesNotBreakLoaderProbe)
    {
        const Dispatch dispatch(ResolveInstance<Profile::NoRendering>);
        EXPECT_FALSE(dispatch.device.HasRenderingFunctions());
        EXPECT_TRUE(dispatch.device.DeviceWaitIdle != nullptr);
    }

    // A two-image swap chain fails on the second view. Only typed fakes are invoked.
    void CheckPartialViewFailure(bool failOnResize)
    {
        static thread_local unsigned viewsCreated;
        static thread_local unsigned viewsDestroyed;
        static thread_local unsigned chainsDestroyed;
        static thread_local unsigned failAfter;
        static thread_local bool wrongOwner;
        viewsCreated = viewsDestroyed = chainsDestroyed = 0;
        wrongOwner = false;
        failAfter = failOnResize ? 3 : 1;

        Dispatch dispatch;
        auto& instance = dispatch.instance;
        auto& device = dispatch.device;
        instance.GetPhysicalDeviceSurfaceSupportKHR = [](VkPhysicalDevice, uint32_t, VkSurfaceKHR, VkBool32* supported)
        {
            *supported = VK_TRUE;
            return VK_SUCCESS;
        };
        instance.GetPhysicalDeviceSurfaceCapabilitiesKHR =
            [](VkPhysicalDevice, VkSurfaceKHR, VkSurfaceCapabilitiesKHR* caps)
        {
            caps->currentExtent = {32, 32};
            caps->supportedCompositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
            return VK_SUCCESS;
        };
        instance.GetPhysicalDeviceSurfaceFormatsKHR =
            [](VkPhysicalDevice, VkSurfaceKHR, uint32_t* count, VkSurfaceFormatKHR* formats)
        {
            *count = 1;
            if (formats)
            {
                formats[0] = {VK_FORMAT_B8G8R8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR};
            }
            return VK_SUCCESS;
        };
        device.CreateFence = [](VkDevice, const VkFenceCreateInfo*, const VkAllocationCallbacks*, VkFence* fence)
        {
            *fence = reinterpret_cast<VkFence>(fence);
            return VK_SUCCESS;
        };
        device.DestroyFence = [](VkDevice, VkFence, const VkAllocationCallbacks*) {};
        device.CreateCommandPool =
            [](VkDevice, const VkCommandPoolCreateInfo*, const VkAllocationCallbacks*, VkCommandPool* pool)
        {
            *pool = reinterpret_cast<VkCommandPool>(pool);
            return VK_SUCCESS;
        };
        device.DestroyCommandPool = [](VkDevice, VkCommandPool, const VkAllocationCallbacks*) {};
        device.AllocateCommandBuffers = [](VkDevice, const VkCommandBufferAllocateInfo*, VkCommandBuffer* cmd)
        {
            *cmd = reinterpret_cast<VkCommandBuffer>(cmd);
            return VK_SUCCESS;
        };
        device.CreateSwapchainKHR =
            [](VkDevice, const VkSwapchainCreateInfoKHR*, const VkAllocationCallbacks*, VkSwapchainKHR* chain)
        {
            *chain = reinterpret_cast<VkSwapchainKHR>(chain);
            return VK_SUCCESS;
        };
        device.DestroySwapchainKHR = [](VkDevice, VkSwapchainKHR, const VkAllocationCallbacks*) { ++chainsDestroyed; };
        device.GetSwapchainImagesKHR = [](VkDevice, VkSwapchainKHR, uint32_t* count, VkImage* images)
        {
            *count = 2;
            if (images)
            {
                images[0] = reinterpret_cast<VkImage>(&images[0]);
                images[1] = reinterpret_cast<VkImage>(&images[1]);
            }
            return VK_SUCCESS;
        };
        device.CreateImageView =
            [](VkDevice owner, const VkImageViewCreateInfo* info, const VkAllocationCallbacks*, VkImageView* view)
        {
            if (owner != reinterpret_cast<VkDevice>(&deviceToken))
                wrongOwner = true;
            if (viewsCreated == failAfter)
            {
                return VK_ERROR_OUT_OF_DEVICE_MEMORY;
            }
            ++viewsCreated;
            *view = reinterpret_cast<VkImageView>(info->image);
            return VK_SUCCESS;
        };
        device.DestroyImageView = [](VkDevice owner, VkImageView, const VkAllocationCallbacks*)
        {
            if (owner != reinterpret_cast<VkDevice>(&deviceToken))
                wrongOwner = true;
            ++viewsDestroyed;
        };

        Spark::RHI::RHISwapChainDesc desc{};
        desc.vsync = true;
        Spark::RHI::Vulkan::QueueFamilyIndices families{};
        families.graphicsFamily = families.presentFamily = 0;
        {
            // VulkanTexture skips destruction for a null device. Use the same parent as the mock dispatch.
            const VkDevice fakeDevice = reinterpret_cast<VkDevice>(&deviceToken);
            Spark::RHI::Vulkan::VulkanSwapChain chain(VK_NULL_HANDLE, fakeDevice, VK_NULL_HANDLE, VK_NULL_HANDLE, desc,
                                                      families, VK_NULL_HANDLE, &instance, &device);
            if (failOnResize)
            {
                ASSERT_TRUE(chain.IsValid());
                EXPECT_FALSE(chain.Resize(64, 64));
            }
            EXPECT_FALSE(chain.IsValid());
            EXPECT_TRUE(chain.GetVkSwapChain() == VK_NULL_HANDLE);
            EXPECT_EQ(viewsDestroyed, failAfter);
            EXPECT_EQ(chainsDestroyed, failOnResize ? 2u : 1u);
        }
        EXPECT_FALSE(wrongOwner);
        EXPECT_EQ(viewsCreated, failAfter);
        EXPECT_EQ(viewsDestroyed, viewsCreated);
        EXPECT_EQ(chainsDestroyed, failOnResize ? 2u : 1u);
    }

    TEST(Wave5VulkanMetal_ConstructorRetiresPartialViews)
    {
        CheckPartialViewFailure(false);
    }

    TEST(Wave5VulkanMetal_ResizeRetiresOldAndPartialViews)
    {
        CheckPartialViewFailure(true);
    }
#endif

    // Mask non-code spans without joining tokens on opposite sides of a comment.
    std::string CodeOnly(std::string source)
    {
        for (size_t i = 0; i < source.size();)
        {
            const size_t first = i;
            if (source.compare(i, 2, "//") == 0)
            {
                i = source.find('\n', i + 2);
            }
            else if (source.compare(i, 2, "/*") == 0)
            {
                i = source.find("*/", i + 2);
                if (i != std::string::npos)
                {
                    i += 2;
                }
            }
            else if (source.compare(i, 2, "R\"") == 0)
            {
                const auto open = source.find('(', i + 2);
                if (open == std::string::npos)
                {
                    break;
                }
                const auto close = ")" + source.substr(i + 2, open - i - 2) + "\"";
                i = source.find(close, open + 1);
                if (i != std::string::npos)
                {
                    i += close.size();
                }
            }
            else if (source[i] == '"' || source[i] == '\'')
            {
                const char quote = source[i++];
                while (i < source.size())
                {
                    const char c = source[i++];
                    if (c == quote)
                    {
                        break;
                    }
                    if (c == '\\' && i < source.size())
                    {
                        ++i;
                    }
                }
            }
            else
            {
                ++i;
                continue;
            }
            if (i == std::string::npos)
            {
                i = source.size();
            }
            std::fill(source.begin() + first, source.begin() + i, ' ');
        }
        return source;
    }

    TEST(Wave5VulkanMetal_NoStaticVulkanCalls)
    {
#ifdef SPARK_TEST_SOURCE_DIR
        const std::filesystem::path root = SPARK_TEST_SOURCE_DIR;
#else
        const auto root = std::filesystem::absolute(__FILE__).parent_path().parent_path();
#endif
        const auto directory = root / "SparkEngine/Source/Graphics/RHI/Vulkan";
        ASSERT_TRUE(std::filesystem::is_directory(directory));
        const std::regex direct(R"(\bvk[A-Z][A-Za-z0-9_]*\s*\()");
        const std::regex include(R"(#\s*include\s*<vulkan/)");
        const std::regex define(R"(#\s*define\s+VK_NO_PROTOTYPES\b)");
        size_t guardedHeaders = 0;
        for (const auto& file : std::filesystem::recursive_directory_iterator(directory))
        {
            const auto extension = file.path().extension();
            if (!file.is_regular_file() || (extension != ".h" && extension != ".cpp"))
            {
                continue;
            }
            std::ifstream stream(file.path());
            ASSERT_TRUE(stream.good());
            const auto source = CodeOnly(std::string(std::istreambuf_iterator<char>(stream), {}));
            ASSERT_FALSE(source.empty());
            std::smatch match;
            if (std::regex_search(source, match, include))
            {
                EXPECT_TRUE(std::regex_search(source.cbegin(), match[0].first, define));
                ++guardedHeaders;
            }
            if (std::regex_search(source, match, direct))
            {
                std::cerr << "Direct Vulkan call in " << file.path() << ": " << match.str() << '\n';
                EXPECT_TRUE(false);
            }
        }
        EXPECT_TRUE(guardedHeaders >= 2);
    }

#ifdef SPARK_VULKAN_SUPPORT
    TEST(Wave5VulkanMetal_DeferredWrapperDestructionCopiesPfnsByValue)
    {
        static thread_local unsigned unmapped = 0;
        static thread_local unsigned buffersDestroyed = 0;
        static thread_local unsigned imagesDestroyed = 0;
        static thread_local unsigned viewsDestroyed = 0;
        static thread_local unsigned samplersDestroyed = 0;
        static thread_local unsigned pipelinesDestroyed = 0;
        static thread_local unsigned layoutsDestroyed = 0;
        static thread_local unsigned shadersDestroyed = 0;
        static thread_local unsigned memoryFreed = 0;
        unmapped = buffersDestroyed = imagesDestroyed = viewsDestroyed = samplersDestroyed = pipelinesDestroyed =
            layoutsDestroyed = shadersDestroyed = memoryFreed = 0;

        auto queue = std::make_shared<Spark::RHI::DeferredDeletionQueue>(1);
        VkDevice fakeDevice = reinterpret_cast<VkDevice>(&deviceToken);
        {
            VulkanLoader::DeviceFunctions tempFns{};
            tempFns.UnmapMemory = [](VkDevice, VkDeviceMemory) { ++unmapped; };
            tempFns.DestroyBuffer = [](VkDevice, VkBuffer, const VkAllocationCallbacks*) { ++buffersDestroyed; };
            tempFns.DestroyImage = [](VkDevice, VkImage, const VkAllocationCallbacks*) { ++imagesDestroyed; };
            tempFns.DestroyImageView = [](VkDevice, VkImageView, const VkAllocationCallbacks*) { ++viewsDestroyed; };
            tempFns.DestroySampler = [](VkDevice, VkSampler, const VkAllocationCallbacks*) { ++samplersDestroyed; };
            tempFns.DestroyPipeline = [](VkDevice, VkPipeline, const VkAllocationCallbacks*) { ++pipelinesDestroyed; };
            tempFns.DestroyPipelineLayout = [](VkDevice, VkPipelineLayout, const VkAllocationCallbacks*)
            { ++layoutsDestroyed; };
            tempFns.DestroyShaderModule = [](VkDevice, VkShaderModule, const VkAllocationCallbacks*)
            { ++shadersDestroyed; };
            tempFns.FreeMemory = [](VkDevice, VkDeviceMemory, const VkAllocationCallbacks*) { ++memoryFreed; };

            {
                Spark::RHI::Vulkan::VulkanBuffer buf(Spark::RHI::RHIBufferDesc{}, reinterpret_cast<VkBuffer>(1),
                                                     reinterpret_cast<VkDeviceMemory>(2), fakeDevice, tempFns, queue);
                buf.SetMappedPtr(reinterpret_cast<void*>(0x1000));
                Spark::RHI::Vulkan::VulkanTexture tex(
                    Spark::RHI::RHITextureDesc{}, reinterpret_cast<VkImage>(3), reinterpret_cast<VkDeviceMemory>(4),
                    reinterpret_cast<VkImageView>(5), fakeDevice, tempFns, true, queue);
                Spark::RHI::Vulkan::VulkanSampler smp(Spark::RHI::RHISamplerDesc{}, reinterpret_cast<VkSampler>(6),
                                                      fakeDevice, tempFns, queue);
                Spark::RHI::Vulkan::VulkanPipelineState pso(
                    Spark::RHI::RHIPipelineStateDesc{}, reinterpret_cast<VkPipeline>(7),
                    reinterpret_cast<VkPipelineLayout>(8), fakeDevice, tempFns, queue);
                Spark::RHI::Vulkan::VulkanShader shd(Spark::RHI::RHIShaderDesc{}, reinterpret_cast<VkShaderModule>(9),
                                                     fakeDevice, tempFns, {});
            }
            // Zero the temporary table before deferred callbacks execute (simulating VulkanDevice::Shutdown).
            tempFns = {};
        }

        EXPECT_EQ(shadersDestroyed, 1u);
        EXPECT_EQ(buffersDestroyed, 0u);
        queue->FlushAll();
        EXPECT_EQ(unmapped, 1u);
        EXPECT_EQ(buffersDestroyed, 1u);
        EXPECT_EQ(imagesDestroyed, 1u);
        EXPECT_EQ(viewsDestroyed, 1u);
        EXPECT_EQ(samplersDestroyed, 1u);
        EXPECT_EQ(pipelinesDestroyed, 1u);
        EXPECT_EQ(layoutsDestroyed, 1u);
        EXPECT_EQ(memoryFreed, 2u);
    }
#endif
} // namespace
