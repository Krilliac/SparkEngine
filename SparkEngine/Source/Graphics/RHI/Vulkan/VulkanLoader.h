#pragma once

#include <mutex>
#include <string>

#ifdef SPARK_VULKAN_SUPPORT
#ifndef VK_NO_PROTOTYPES
#define VK_NO_PROTOTYPES
#endif
#include <vulkan/vulkan_core.h>
#ifdef _WIN32
#include <windows.h>
#include <vulkan/vulkan_win32.h>
#elif defined(__linux__) && __has_include(<X11/Xlib.h>)
#include <X11/Xlib.h>
#include <vulkan/vulkan_xlib.h>
// Xlib macros collide with engine enums and standard headers.
#undef None
#undef Status
#undef Success
#undef Bool
#undef True
#undef False
#undef Always
#endif
#else
struct VkInstance_T;
#endif

namespace Spark::RHI::Vulkan
{
    /// Thread-safe probe with a process-wide native module. Each device keeps
    /// its own dispatch tables. Injected entry points never affect other probes.
    class VulkanLoader
    {
      public:
#ifdef SPARK_VULKAN_SUPPORT
        using InstanceProcAddr = PFN_vkGetInstanceProcAddr;
#else
        // Probe the ABI without depending on SDK headers or calling any ICD.
#ifdef _WIN32
        using Proc = void(__stdcall*)();
        using InstanceProcAddr = Proc(__stdcall*)(VkInstance_T*, const char*);
#else
        using Proc = void (*)();
        using InstanceProcAddr = Proc (*)(VkInstance_T*, const char*);
#endif
#endif
        VulkanLoader() = default;
        /// A null injected resolver simulates an unavailable native library.
        explicit VulkanLoader(InstanceProcAddr resolver) : m_injected(true), m_resolver(resolver) {}

        bool EnsureLoaded();
        bool IsAvailable() const;
        std::string GetDiagnostics() const;
        void Shutdown();

#ifdef SPARK_VULKAN_SUPPORT
        struct GlobalFunctions
        {
            PFN_vkEnumerateInstanceVersion EnumerateInstanceVersion = nullptr;
            PFN_vkEnumerateInstanceExtensionProperties EnumerateInstanceExtensionProperties = nullptr;
            PFN_vkEnumerateInstanceLayerProperties EnumerateInstanceLayerProperties = nullptr;
            PFN_vkCreateInstance CreateInstance = nullptr;
        };

        struct InstanceFunctions
        {
            PFN_vkDestroyInstance DestroyInstance = nullptr;
            PFN_vkGetDeviceProcAddr GetDeviceProcAddr = nullptr;
            PFN_vkEnumeratePhysicalDevices EnumeratePhysicalDevices = nullptr;
            PFN_vkGetPhysicalDeviceProperties GetPhysicalDeviceProperties = nullptr;
            PFN_vkGetPhysicalDeviceProperties2 GetPhysicalDeviceProperties2 = nullptr;
            PFN_vkGetPhysicalDeviceMemoryProperties GetPhysicalDeviceMemoryProperties = nullptr;
            PFN_vkGetPhysicalDeviceFeatures GetPhysicalDeviceFeatures = nullptr;
            PFN_vkGetPhysicalDeviceFeatures2 GetPhysicalDeviceFeatures2 = nullptr;
            PFN_vkGetPhysicalDeviceQueueFamilyProperties GetPhysicalDeviceQueueFamilyProperties = nullptr;
            PFN_vkEnumerateDeviceExtensionProperties EnumerateDeviceExtensionProperties = nullptr;
            PFN_vkCreateDevice CreateDevice = nullptr;
#ifdef _WIN32
            PFN_vkCreateWin32SurfaceKHR CreateWin32SurfaceKHR = nullptr;
#elif defined(__linux__) && __has_include(<X11/Xlib.h>)
            PFN_vkCreateXlibSurfaceKHR CreateXlibSurfaceKHR = nullptr;
#endif
            PFN_vkDestroySurfaceKHR DestroySurfaceKHR = nullptr;
            PFN_vkGetPhysicalDeviceSurfaceSupportKHR GetPhysicalDeviceSurfaceSupportKHR = nullptr;
            PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR GetPhysicalDeviceSurfaceCapabilitiesKHR = nullptr;
            PFN_vkGetPhysicalDeviceSurfaceFormatsKHR GetPhysicalDeviceSurfaceFormatsKHR = nullptr;
            PFN_vkGetPhysicalDeviceSurfacePresentModesKHR GetPhysicalDeviceSurfacePresentModesKHR = nullptr;
            PFN_vkCreateHeadlessSurfaceEXT CreateHeadlessSurfaceEXT = nullptr;
            PFN_vkCreateDebugUtilsMessengerEXT CreateDebugUtilsMessengerEXT = nullptr;
            PFN_vkDestroyDebugUtilsMessengerEXT DestroyDebugUtilsMessengerEXT = nullptr;
            PFN_vkCmdBeginDebugUtilsLabelEXT CmdBeginDebugUtilsLabelEXT = nullptr;
            PFN_vkCmdEndDebugUtilsLabelEXT CmdEndDebugUtilsLabelEXT = nullptr;
            PFN_vkCmdInsertDebugUtilsLabelEXT CmdInsertDebugUtilsLabelEXT = nullptr;

            bool HasSurfaceFunctions() const
            {
                return DestroySurfaceKHR && GetPhysicalDeviceSurfaceSupportKHR &&
                       GetPhysicalDeviceSurfaceCapabilitiesKHR && GetPhysicalDeviceSurfaceFormatsKHR &&
                       GetPhysicalDeviceSurfacePresentModesKHR;
            }
        };

        struct DeviceFunctions
        {
            PFN_vkDestroyDevice DestroyDevice = nullptr;
            PFN_vkGetDeviceQueue GetDeviceQueue = nullptr;
            PFN_vkDeviceWaitIdle DeviceWaitIdle = nullptr;
            PFN_vkQueueSubmit QueueSubmit = nullptr;
            PFN_vkQueueWaitIdle QueueWaitIdle = nullptr;
            PFN_vkCreateCommandPool CreateCommandPool = nullptr;
            PFN_vkDestroyCommandPool DestroyCommandPool = nullptr;
            PFN_vkCreatePipelineCache CreatePipelineCache = nullptr;
            PFN_vkDestroyPipelineCache DestroyPipelineCache = nullptr;
            PFN_vkCreateDescriptorPool CreateDescriptorPool = nullptr;
            PFN_vkDestroyDescriptorPool DestroyDescriptorPool = nullptr;
            PFN_vkCreateDescriptorSetLayout CreateDescriptorSetLayout = nullptr;
            PFN_vkDestroyDescriptorSetLayout DestroyDescriptorSetLayout = nullptr;
            PFN_vkCreatePipelineLayout CreatePipelineLayout = nullptr;
            PFN_vkDestroyPipelineLayout DestroyPipelineLayout = nullptr;
            PFN_vkCreateFence CreateFence = nullptr;
            PFN_vkDestroyFence DestroyFence = nullptr;
            PFN_vkCreateSemaphore CreateSemaphoreFn = nullptr;
            PFN_vkDestroySemaphore DestroySemaphore = nullptr;
            PFN_vkResetFences ResetFences = nullptr;
            PFN_vkWaitForFences WaitForFences = nullptr;
            PFN_vkAllocateCommandBuffers AllocateCommandBuffers = nullptr;
            PFN_vkAllocateDescriptorSets AllocateDescriptorSets = nullptr;
            PFN_vkAllocateMemory AllocateMemory = nullptr;
            PFN_vkBeginCommandBuffer BeginCommandBuffer = nullptr;
            PFN_vkBindBufferMemory BindBufferMemory = nullptr;
            PFN_vkBindImageMemory BindImageMemory = nullptr;
            PFN_vkCmdCopyBuffer CmdCopyBuffer = nullptr;
            PFN_vkCmdCopyBufferToImage CmdCopyBufferToImage = nullptr;
            PFN_vkCmdCopyImageToBuffer CmdCopyImageToBuffer = nullptr;
            PFN_vkCmdPipelineBarrier CmdPipelineBarrier = nullptr;
            PFN_vkCreateBuffer CreateBuffer = nullptr;
            PFN_vkCreateGraphicsPipelines CreateGraphicsPipelines = nullptr;
            PFN_vkCreateImage CreateImage = nullptr;
            PFN_vkCreateImageView CreateImageView = nullptr;
            PFN_vkCreateSampler CreateSampler = nullptr;
            PFN_vkCreateShaderModule CreateShaderModule = nullptr;
            PFN_vkDestroyBuffer DestroyBuffer = nullptr;
            PFN_vkDestroyImage DestroyImage = nullptr;
            PFN_vkEndCommandBuffer EndCommandBuffer = nullptr;
            PFN_vkFreeCommandBuffers FreeCommandBuffers = nullptr;
            PFN_vkFreeMemory FreeMemory = nullptr;
            PFN_vkGetBufferMemoryRequirements GetBufferMemoryRequirements = nullptr;
            PFN_vkGetImageMemoryRequirements GetImageMemoryRequirements = nullptr;
            PFN_vkMapMemory MapMemory = nullptr;
            PFN_vkUnmapMemory UnmapMemory = nullptr;
            PFN_vkDestroyPipeline DestroyPipeline = nullptr;
            PFN_vkDestroyImageView DestroyImageView = nullptr;
            PFN_vkDestroySampler DestroySampler = nullptr;
            PFN_vkDestroyShaderModule DestroyShaderModule = nullptr;
            PFN_vkFreeDescriptorSets FreeDescriptorSets = nullptr;
            PFN_vkUpdateDescriptorSets UpdateDescriptorSets = nullptr;
            PFN_vkResetCommandBuffer ResetCommandBuffer = nullptr;
            PFN_vkCmdBeginRendering CmdBeginRendering = nullptr;
            PFN_vkCmdEndRendering CmdEndRendering = nullptr;
            PFN_vkCmdClearColorImage CmdClearColorImage = nullptr;
            PFN_vkCmdClearDepthStencilImage CmdClearDepthStencilImage = nullptr;
            PFN_vkCmdSetViewport CmdSetViewport = nullptr;
            PFN_vkCmdSetScissor CmdSetScissor = nullptr;
            PFN_vkCmdBindPipeline CmdBindPipeline = nullptr;
            PFN_vkCmdBindVertexBuffers CmdBindVertexBuffers = nullptr;
            PFN_vkCmdBindIndexBuffer CmdBindIndexBuffer = nullptr;
            PFN_vkCmdBindDescriptorSets CmdBindDescriptorSets = nullptr;
            PFN_vkCmdDraw CmdDraw = nullptr;
            PFN_vkCmdDrawIndexed CmdDrawIndexed = nullptr;
            PFN_vkCmdDispatch CmdDispatch = nullptr;
            PFN_vkCmdDrawIndirect CmdDrawIndirect = nullptr;
            PFN_vkCmdDrawIndexedIndirect CmdDrawIndexedIndirect = nullptr;
            PFN_vkCmdDispatchIndirect CmdDispatchIndirect = nullptr;
            PFN_vkCmdCopyImage CmdCopyImage = nullptr;
            PFN_vkCreateComputePipelines CreateComputePipelines = nullptr;
            PFN_vkResetDescriptorPool ResetDescriptorPool = nullptr;
            PFN_vkResetCommandPool ResetCommandPool = nullptr;
            PFN_vkCmdPushDescriptorSetKHR CmdPushDescriptorSetKHR = nullptr;
            PFN_vkCreateSwapchainKHR CreateSwapchainKHR = nullptr;
            PFN_vkDestroySwapchainKHR DestroySwapchainKHR = nullptr;
            PFN_vkGetSwapchainImagesKHR GetSwapchainImagesKHR = nullptr;
            PFN_vkAcquireNextImageKHR AcquireNextImageKHR = nullptr;
            PFN_vkQueuePresentKHR QueuePresentKHR = nullptr;

            bool HasRenderingFunctions() const
            {
                return DestroyPipeline && DestroyImageView && DestroySampler && DestroyShaderModule &&
                       FreeDescriptorSets && UpdateDescriptorSets && ResetCommandBuffer && CmdBeginRendering &&
                       CmdEndRendering && CmdClearColorImage && CmdClearDepthStencilImage && CmdSetViewport &&
                       CmdSetScissor && CmdBindPipeline && CmdBindVertexBuffers && CmdBindIndexBuffer &&
                       CmdBindDescriptorSets && CmdDraw && CmdDrawIndexed && CmdDispatch && CmdDrawIndirect &&
                       CmdDrawIndexedIndirect && CmdDispatchIndirect && CmdCopyImage;
            }

            bool HasSwapChainFunctions() const
            {
                return CreateSwapchainKHR && DestroySwapchainKHR && GetSwapchainImagesKHR && AcquireNextImageKHR &&
                       QueuePresentKHR;
            }
        };

        GlobalFunctions GetGlobalFunctions() const;
        InstanceProcAddr GetInstanceProcAddr() const;
        /// Loader trampoline for native callers that have a physical handle but no parent instance.
        static PFN_vkGetPhysicalDeviceProperties GetPhysicalDevicePropertiesProc();
        // A probe borrows its handle. Initialization owns a newly created handle and must roll it back
        // through the partial table before discarding it on resolution failure.
        enum class OnFailure
        {
            KeepHandle,
            DestroyHandle
        };
        bool LoadInstanceFunctions(VkInstance instance, InstanceFunctions& functions,
                                   OnFailure failure = OnFailure::KeepHandle);
        bool LoadDeviceFunctions(VkDevice device, DeviceFunctions& functions,
                                 OnFailure failure = OnFailure::KeepHandle);
#endif

      private:
        mutable std::mutex m_mutex;
        bool m_injected = false;
        InstanceProcAddr m_resolver = nullptr;
        bool m_available = false;
        std::string m_diagnostics = "Vulkan loader not probed";
#ifdef SPARK_VULKAN_SUPPORT
        GlobalFunctions m_globals;
        PFN_vkGetDeviceProcAddr m_deviceResolver = nullptr;
#endif
    };
} // namespace Spark::RHI::Vulkan
