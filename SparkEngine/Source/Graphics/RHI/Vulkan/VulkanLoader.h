#pragma once

#include <mutex>
#include <string>

#ifdef SPARK_VULKAN_SUPPORT
#include <vulkan/vulkan_core.h>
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
        };

        GlobalFunctions GetGlobalFunctions() const;
        InstanceProcAddr GetInstanceProcAddr() const;
        bool LoadInstanceFunctions(VkInstance instance, InstanceFunctions& functions);
        bool LoadDeviceFunctions(VkDevice device, DeviceFunctions& functions);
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
