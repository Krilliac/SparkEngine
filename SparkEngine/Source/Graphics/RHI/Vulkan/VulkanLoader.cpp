#include "VulkanLoader.h"

#include <type_traits>
#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace Spark::RHI::Vulkan
{
    namespace
    {
        // Keep the loader resident while other devices, command lists or deferred
        // deletion callbacks can still hold function pointers. No ICD is opened here.
        struct RuntimeLibrary
        {
#ifdef _WIN32
            HMODULE module = LoadLibraryExW(L"vulkan-1.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
#else
#ifdef __APPLE__
            static constexpr auto primary = "libvulkan.1.dylib";
            static constexpr auto fallback = "libMoltenVK.dylib";
#else
            static constexpr auto primary = "libvulkan.so.1";
            static constexpr auto fallback = "libvulkan.so";
#endif
            void* module = dlopen(primary, RTLD_NOW | RTLD_LOCAL);
#endif
            VulkanLoader::InstanceProcAddr resolver = nullptr;

            RuntimeLibrary()
            {
#ifdef _WIN32
                if (module)
                {
                    resolver = reinterpret_cast<VulkanLoader::InstanceProcAddr>(
                        GetProcAddress(module, "vkGetInstanceProcAddr"));
                }
#else
                if (!module)
                {
                    module = dlopen(fallback, RTLD_NOW | RTLD_LOCAL);
                }
                if (module)
                {
                    resolver = reinterpret_cast<VulkanLoader::InstanceProcAddr>(dlsym(module, "vkGetInstanceProcAddr"));
                }
#endif
            }

            ~RuntimeLibrary()
            {
                if (module)
                {
#ifdef _WIN32
                    FreeLibrary(module);
#else
                    dlclose(module);
#endif
                }
            }
        };

        const RuntimeLibrary& Runtime()
        {
            static const RuntimeLibrary runtime;
            return runtime;
        }

#ifdef SPARK_VULKAN_SUPPORT
        template <typename Resolver, typename Handle> auto OptionalProc(Resolver resolver, Handle handle)
        {
            return [resolver, handle](auto& field, const char* name)
            { field = reinterpret_cast<std::remove_reference_t<decltype(field)>>(resolver(handle, name)); };
        }

        template <typename Resolver, typename Handle>
        auto RequiredProc(Resolver resolver, Handle handle, std::string& diagnostics)
        {
            return [resolver, handle, &diagnostics](auto& field, const char* name)
            {
                field = reinterpret_cast<std::remove_reference_t<decltype(field)>>(resolver(handle, name));
                if (!field)
                {
                    diagnostics = std::string("Missing Vulkan entry point: ") + name;
                }
                return field != nullptr;
            };
        }
#endif
    } // namespace

    bool VulkanLoader::EnsureLoaded()
    {
        std::lock_guard lock(m_mutex);
        if (m_available)
        {
            return true;
        }
        if (!m_injected)
        {
            m_resolver = Runtime().resolver;
        }
        if (!m_resolver)
        {
            m_diagnostics = "Vulkan runtime library or vkGetInstanceProcAddr unavailable";
            return false;
        }
#ifdef SPARK_VULKAN_SUPPORT
        GlobalFunctions globals;
        const auto resolve = RequiredProc(m_resolver, VkInstance{}, m_diagnostics);
        if (!resolve(globals.EnumerateInstanceExtensionProperties, "vkEnumerateInstanceExtensionProperties") ||
            !resolve(globals.EnumerateInstanceLayerProperties, "vkEnumerateInstanceLayerProperties") ||
            !resolve(globals.CreateInstance, "vkCreateInstance"))
        {
            return false;
        }
        // Vulkan 1.0 loaders do not export version enumeration.
        globals.EnumerateInstanceVersion =
            reinterpret_cast<PFN_vkEnumerateInstanceVersion>(m_resolver(nullptr, "vkEnumerateInstanceVersion"));
        m_globals = globals;
#else
        for (const char* name :
             {"vkEnumerateInstanceExtensionProperties", "vkEnumerateInstanceLayerProperties", "vkCreateInstance"})
        {
            if (!m_resolver(nullptr, name))
            {
                m_diagnostics = std::string("Missing Vulkan entry point: ") + name;
                return false;
            }
        }
#endif
        m_available = true;
        m_diagnostics = "Vulkan runtime loader available";
        return true;
    }

    bool VulkanLoader::IsAvailable() const
    {
        std::lock_guard lock(m_mutex);
        return m_available;
    }

    std::string VulkanLoader::GetDiagnostics() const
    {
        std::lock_guard lock(m_mutex);
        return m_diagnostics;
    }

    void VulkanLoader::Shutdown()
    {
        std::lock_guard lock(m_mutex);
        m_available = false;
#ifdef SPARK_VULKAN_SUPPORT
        m_globals = {};
        m_deviceResolver = nullptr;
#endif
        m_diagnostics = "Vulkan loader shut down";
    }

#ifdef SPARK_VULKAN_SUPPORT
    PFN_vkGetPhysicalDeviceProperties VulkanLoader::GetPhysicalDevicePropertiesProc()
    {
        const auto module = Runtime().module;
        if (!module)
        {
            return nullptr;
        }
#ifdef _WIN32
        return reinterpret_cast<PFN_vkGetPhysicalDeviceProperties>(
            GetProcAddress(module, "vkGetPhysicalDeviceProperties"));
#else
        return reinterpret_cast<PFN_vkGetPhysicalDeviceProperties>(dlsym(module, "vkGetPhysicalDeviceProperties"));
#endif
    }

    VulkanLoader::GlobalFunctions VulkanLoader::GetGlobalFunctions() const
    {
        std::lock_guard lock(m_mutex);
        return m_globals;
    }

    VulkanLoader::InstanceProcAddr VulkanLoader::GetInstanceProcAddr() const
    {
        std::lock_guard lock(m_mutex);
        return m_available ? m_resolver : nullptr;
    }

    bool VulkanLoader::LoadInstanceFunctions(VkInstance instance, InstanceFunctions& functions, OnFailure failure)
    {
        std::lock_guard lock(m_mutex);
        functions = {};
        m_deviceResolver = nullptr;
        if (!m_available || !instance)
        {
            m_diagnostics = "Vulkan instance dispatch requires a loaded runtime and valid instance";
            return false;
        }
        InstanceFunctions table;
        const auto resolve = RequiredProc(m_resolver, instance, m_diagnostics);
        if (!resolve(table.DestroyInstance, "vkDestroyInstance") ||
            !resolve(table.GetDeviceProcAddr, "vkGetDeviceProcAddr") ||
            !resolve(table.EnumeratePhysicalDevices, "vkEnumeratePhysicalDevices") ||
            !resolve(table.GetPhysicalDeviceProperties, "vkGetPhysicalDeviceProperties") ||
            !resolve(table.GetPhysicalDeviceProperties2, "vkGetPhysicalDeviceProperties2") ||
            !resolve(table.GetPhysicalDeviceMemoryProperties, "vkGetPhysicalDeviceMemoryProperties") ||
            !resolve(table.GetPhysicalDeviceFeatures, "vkGetPhysicalDeviceFeatures") ||
            !resolve(table.GetPhysicalDeviceFeatures2, "vkGetPhysicalDeviceFeatures2") ||
            !resolve(table.GetPhysicalDeviceQueueFamilyProperties, "vkGetPhysicalDeviceQueueFamilyProperties") ||
            !resolve(table.EnumerateDeviceExtensionProperties, "vkEnumerateDeviceExtensionProperties") ||
            !resolve(table.CreateDevice, "vkCreateDevice"))
        {
            if (failure == OnFailure::DestroyHandle && table.DestroyInstance)
            {
                table.DestroyInstance(instance, nullptr);
            }
            return false;
        }
        const auto optional = OptionalProc(m_resolver, instance);
#ifdef _WIN32
        optional(table.CreateWin32SurfaceKHR, "vkCreateWin32SurfaceKHR");
#elif defined(__linux__) && __has_include(<X11/Xlib.h>)
        optional(table.CreateXlibSurfaceKHR, "vkCreateXlibSurfaceKHR");
#endif
        optional(table.DestroySurfaceKHR, "vkDestroySurfaceKHR");
        optional(table.GetPhysicalDeviceSurfaceSupportKHR, "vkGetPhysicalDeviceSurfaceSupportKHR");
        optional(table.GetPhysicalDeviceSurfaceCapabilitiesKHR, "vkGetPhysicalDeviceSurfaceCapabilitiesKHR");
        optional(table.GetPhysicalDeviceSurfaceFormatsKHR, "vkGetPhysicalDeviceSurfaceFormatsKHR");
        optional(table.GetPhysicalDeviceSurfacePresentModesKHR, "vkGetPhysicalDeviceSurfacePresentModesKHR");
        optional(table.CreateHeadlessSurfaceEXT, "vkCreateHeadlessSurfaceEXT");
        optional(table.CreateDebugUtilsMessengerEXT, "vkCreateDebugUtilsMessengerEXT");
        optional(table.DestroyDebugUtilsMessengerEXT, "vkDestroyDebugUtilsMessengerEXT");
        optional(table.CmdBeginDebugUtilsLabelEXT, "vkCmdBeginDebugUtilsLabelEXT");
        optional(table.CmdEndDebugUtilsLabelEXT, "vkCmdEndDebugUtilsLabelEXT");
        optional(table.CmdInsertDebugUtilsLabelEXT, "vkCmdInsertDebugUtilsLabelEXT");
        functions = table;
        m_deviceResolver = table.GetDeviceProcAddr;
        m_diagnostics = "Vulkan instance dispatch available";
        return true;
    }

    bool VulkanLoader::LoadDeviceFunctions(VkDevice device, DeviceFunctions& functions, OnFailure failure)
    {
        std::lock_guard lock(m_mutex);
        functions = {};
        if (!m_deviceResolver || !device)
        {
            m_diagnostics = "Vulkan device dispatch requires instance dispatch and a valid device";
            return false;
        }
        DeviceFunctions table;
        const auto resolve = RequiredProc(m_deviceResolver, device, m_diagnostics);
        if (!resolve(table.DestroyDevice, "vkDestroyDevice") || !resolve(table.GetDeviceQueue, "vkGetDeviceQueue") ||
            !resolve(table.DeviceWaitIdle, "vkDeviceWaitIdle") || !resolve(table.QueueSubmit, "vkQueueSubmit") ||
            !resolve(table.QueueWaitIdle, "vkQueueWaitIdle") ||
            !resolve(table.CreateCommandPool, "vkCreateCommandPool") ||
            !resolve(table.DestroyCommandPool, "vkDestroyCommandPool") ||
            !resolve(table.CreatePipelineCache, "vkCreatePipelineCache") ||
            !resolve(table.DestroyPipelineCache, "vkDestroyPipelineCache") ||
            !resolve(table.CreateDescriptorPool, "vkCreateDescriptorPool") ||
            !resolve(table.DestroyDescriptorPool, "vkDestroyDescriptorPool") ||
            !resolve(table.CreateDescriptorSetLayout, "vkCreateDescriptorSetLayout") ||
            !resolve(table.DestroyDescriptorSetLayout, "vkDestroyDescriptorSetLayout") ||
            !resolve(table.CreatePipelineLayout, "vkCreatePipelineLayout") ||
            !resolve(table.DestroyPipelineLayout, "vkDestroyPipelineLayout") ||
            !resolve(table.CreateFence, "vkCreateFence") || !resolve(table.DestroyFence, "vkDestroyFence") ||
            !resolve(table.CreateSemaphoreFn, "vkCreateSemaphore") ||
            !resolve(table.DestroySemaphore, "vkDestroySemaphore") || !resolve(table.ResetFences, "vkResetFences") ||
            !resolve(table.WaitForFences, "vkWaitForFences") ||
            !resolve(table.AllocateCommandBuffers, "vkAllocateCommandBuffers") ||
            !resolve(table.AllocateDescriptorSets, "vkAllocateDescriptorSets") ||
            !resolve(table.AllocateMemory, "vkAllocateMemory") ||
            !resolve(table.BeginCommandBuffer, "vkBeginCommandBuffer") ||
            !resolve(table.BindBufferMemory, "vkBindBufferMemory") ||
            !resolve(table.BindImageMemory, "vkBindImageMemory") || !resolve(table.CmdCopyBuffer, "vkCmdCopyBuffer") ||
            !resolve(table.CmdCopyBufferToImage, "vkCmdCopyBufferToImage") ||
            !resolve(table.CmdCopyImageToBuffer, "vkCmdCopyImageToBuffer") ||
            !resolve(table.CmdPipelineBarrier, "vkCmdPipelineBarrier") ||
            !resolve(table.CreateBuffer, "vkCreateBuffer") ||
            !resolve(table.CreateGraphicsPipelines, "vkCreateGraphicsPipelines") ||
            !resolve(table.CreateImage, "vkCreateImage") || !resolve(table.CreateImageView, "vkCreateImageView") ||
            !resolve(table.CreateSampler, "vkCreateSampler") ||
            !resolve(table.CreateShaderModule, "vkCreateShaderModule") ||
            !resolve(table.DestroyBuffer, "vkDestroyBuffer") || !resolve(table.DestroyImage, "vkDestroyImage") ||
            !resolve(table.EndCommandBuffer, "vkEndCommandBuffer") ||
            !resolve(table.FreeCommandBuffers, "vkFreeCommandBuffers") || !resolve(table.FreeMemory, "vkFreeMemory") ||
            !resolve(table.GetBufferMemoryRequirements, "vkGetBufferMemoryRequirements") ||
            !resolve(table.GetImageMemoryRequirements, "vkGetImageMemoryRequirements") ||
            !resolve(table.MapMemory, "vkMapMemory") || !resolve(table.UnmapMemory, "vkUnmapMemory"))
        {
            if (failure == OnFailure::DestroyHandle && table.DestroyDevice)
            {
                table.DestroyDevice(device, nullptr);
            }
            return false;
        }
        // Probing core dispatch is independent of the features selected by the device.
        const auto optional = OptionalProc(m_deviceResolver, device);
        optional(table.DestroyPipeline, "vkDestroyPipeline");
        optional(table.DestroyImageView, "vkDestroyImageView");
        optional(table.DestroySampler, "vkDestroySampler");
        optional(table.DestroyShaderModule, "vkDestroyShaderModule");
        optional(table.FreeDescriptorSets, "vkFreeDescriptorSets");
        optional(table.UpdateDescriptorSets, "vkUpdateDescriptorSets");
        optional(table.ResetCommandBuffer, "vkResetCommandBuffer");
        optional(table.CmdBeginRendering, "vkCmdBeginRendering");
        optional(table.CmdEndRendering, "vkCmdEndRendering");
        optional(table.CmdClearColorImage, "vkCmdClearColorImage");
        optional(table.CmdClearDepthStencilImage, "vkCmdClearDepthStencilImage");
        optional(table.CmdSetViewport, "vkCmdSetViewport");
        optional(table.CmdSetScissor, "vkCmdSetScissor");
        optional(table.CmdBindPipeline, "vkCmdBindPipeline");
        optional(table.CmdBindVertexBuffers, "vkCmdBindVertexBuffers");
        optional(table.CmdBindIndexBuffer, "vkCmdBindIndexBuffer");
        optional(table.CmdBindDescriptorSets, "vkCmdBindDescriptorSets");
        optional(table.CmdDraw, "vkCmdDraw");
        optional(table.CmdDrawIndexed, "vkCmdDrawIndexed");
        optional(table.CmdDispatch, "vkCmdDispatch");
        optional(table.CmdDrawIndirect, "vkCmdDrawIndirect");
        optional(table.CmdDrawIndexedIndirect, "vkCmdDrawIndexedIndirect");
        optional(table.CmdDispatchIndirect, "vkCmdDispatchIndirect");
        optional(table.CmdCopyImage, "vkCmdCopyImage");
        optional(table.CreateComputePipelines, "vkCreateComputePipelines");
        optional(table.ResetDescriptorPool, "vkResetDescriptorPool");
        optional(table.ResetCommandPool, "vkResetCommandPool");
        optional(table.CmdPushDescriptorSetKHR, "vkCmdPushDescriptorSetKHR");
        optional(table.CreateSwapchainKHR, "vkCreateSwapchainKHR");
        optional(table.DestroySwapchainKHR, "vkDestroySwapchainKHR");
        optional(table.GetSwapchainImagesKHR, "vkGetSwapchainImagesKHR");
        optional(table.AcquireNextImageKHR, "vkAcquireNextImageKHR");
        optional(table.QueuePresentKHR, "vkQueuePresentKHR");
        if (!table.CmdBeginRendering)
        {
            optional(table.CmdBeginRendering, "vkCmdBeginRenderingKHR");
        }
        if (!table.CmdEndRendering)
        {
            optional(table.CmdEndRendering, "vkCmdEndRenderingKHR");
        }
        if (!table.CmdPushDescriptorSetKHR)
        {
            optional(table.CmdPushDescriptorSetKHR, "vkCmdPushDescriptorSet");
        }
        functions = table;
        m_diagnostics = "Vulkan device dispatch available";
        return true;
    }
#endif
} // namespace Spark::RHI::Vulkan
