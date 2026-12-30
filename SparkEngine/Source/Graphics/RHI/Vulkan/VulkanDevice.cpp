/**
 * @file VulkanDevice.cpp
 * @brief Vulkan RHI backend implementation
 * @author Spark Engine Team
 * @date 2025
 *
 * Vulkan 1.4 device implementation (1.3 fallback) with instance creation,
 * physical device selection, logical device, command pools, and
 * all resource creation/management functionality.
 *
 * RHI Ownership Model: Create*() methods return raw pointers. The RHI device
 * owns the underlying GPU resource. Callers must call the corresponding
 * Destroy*() method to release. This pattern is intentional — it matches
 * the D3D11/D3D12/Vulkan/OpenGL resource lifecycle and avoids forcing
 * std::unique_ptr across the backend-agnostic RHI boundary.
 */

#ifdef SPARK_VULKAN_SUPPORT

#include "VulkanDevice.h"
#include "../RHIFormatUtils.h"
#include "../OpenGL/RHIValidation.h"
#include "../../../Utils/Validate.h"
#include <algorithm>
#include <cassert>
#include <cstring>
#include <limits>
#include <set>

#if defined(SPARK_SDL2_AVAILABLE) && !defined(_WIN32)
// SDL2 owns the native window on Linux/macOS, so we go through
// SDL_Vulkan_CreateSurface to get a VkSurfaceKHR without pulling in
// xlib/xcb/wayland-client ourselves. This avoids the null-surface
// segfault that hits vkGetPhysicalDeviceSurfaceCapabilitiesKHR inside
// VulkanSwapChain::CreateSwapChain when the platform-specific surface
// creation branch is missing.
#include <SDL.h>
#include <SDL_vulkan.h>
#endif

namespace Spark
{
    namespace RHI
    {
        namespace Vulkan
        {

            // ============================================================================
            // VALIDATION LAYER CALLBACK
            // ============================================================================

            static VKAPI_ATTR VkBool32 VKAPI_CALL
            VulkanDebugCallback(VkDebugUtilsMessageSeverityFlagBitsEXT severity, VkDebugUtilsMessageTypeFlagsEXT type,
                                const VkDebugUtilsMessengerCallbackDataEXT* callbackData, void* userData)
            {
                // Validation errors are API misuse (undefined behavior on real drivers), not advisories.
                if (severity >= VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT)
                {
                    SPARK_LOG_ERROR(Spark::LogCategory::Graphics, "Vulkan Validation: %s", callbackData->pMessage);
                }
                else if (severity >= VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT)
                {
                    SPARK_LOG_WARN(Spark::LogCategory::Graphics, "Vulkan Validation: %s", callbackData->pMessage);
                }
                return VK_FALSE;
            }

            // ============================================================================
            // VULKAN BUFFER
            // ============================================================================

            static constexpr VulkanLoader::DeviceFunctions kNoDeviceFunctions{};

            VulkanBuffer::VulkanBuffer(const RHIBufferDesc& desc, std::nullptr_t, std::nullptr_t, std::nullptr_t,
                                       std::shared_ptr<DeferredDeletionQueue> deletionQueue)
                : VulkanBuffer(desc, VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE, kNoDeviceFunctions,
                               std::move(deletionQueue))
            {
            }

            VulkanShader::VulkanShader(const RHIShaderDesc& desc, std::nullptr_t, std::nullptr_t,
                                       std::vector<uint8_t> spirvCode)
                : VulkanShader(desc, VK_NULL_HANDLE, VK_NULL_HANDLE, kNoDeviceFunctions, std::move(spirvCode))
            {
            }

            VulkanBuffer::VulkanBuffer(const RHIBufferDesc& desc, VkBuffer buffer, VkDeviceMemory memory,
                                       VkDevice device, const VulkanLoader::DeviceFunctions& functions,
                                       std::shared_ptr<DeferredDeletionQueue> deletionQueue)
                : m_desc(desc), m_buffer(buffer), m_memory(memory), m_deviceRef(device), m_deviceFns(functions),
                  m_deletionQueue(std::move(deletionQueue))
            {
            }

            VulkanBuffer::~VulkanBuffer()
            {
                auto destroy = [device = m_deviceRef, unmapMemory = m_deviceFns.UnmapMemory,
                                destroyBuffer = m_deviceFns.DestroyBuffer, freeMemory = m_deviceFns.FreeMemory,
                                buffer = m_buffer, memory = m_memory, mapped = m_mappedPtr != nullptr]()
                {
                    if (device == VK_NULL_HANDLE)
                    {
                        return;
                    }
                    if (mapped && memory != VK_NULL_HANDLE && unmapMemory)
                    {
                        unmapMemory(device, memory);
                    }
                    if (buffer != VK_NULL_HANDLE && destroyBuffer)
                    {
                        destroyBuffer(device, buffer, nullptr);
                    }
                    if (memory != VK_NULL_HANDLE && freeMemory)
                    {
                        freeMemory(device, memory, nullptr);
                    }
                };
                if (m_deletionQueue)
                {
                    m_deletionQueue->Enqueue(std::move(destroy));
                }
                else
                {
                    destroy();
                }
            }

            // ============================================================================
            // VULKAN TEXTURE
            // ============================================================================

            VulkanTexture::VulkanTexture(const RHITextureDesc& desc, VkImage image, VkDeviceMemory memory,
                                         VkImageView imageView, VkDevice device,
                                         const VulkanLoader::DeviceFunctions& functions, bool ownsImage,
                                         std::shared_ptr<DeferredDeletionQueue> deletionQueue)
                : m_desc(desc), m_image(image), m_memory(memory), m_imageView(imageView), m_deviceRef(device),
                  m_deviceFns(functions), m_ownsImage(ownsImage), m_deletionQueue(std::move(deletionQueue))
            {
            }

            VulkanTexture::~VulkanTexture()
            {
                auto destroy = [device = m_deviceRef, destroyImageView = m_deviceFns.DestroyImageView,
                                destroyImage = m_deviceFns.DestroyImage, freeMemory = m_deviceFns.FreeMemory,
                                view = m_imageView, image = m_image, memory = m_memory, ownsImage = m_ownsImage]()
                {
                    if (device == VK_NULL_HANDLE)
                    {
                        return;
                    }
                    if (view != VK_NULL_HANDLE && destroyImageView)
                    {
                        destroyImageView(device, view, nullptr);
                    }
                    if (ownsImage)
                    {
                        if (image != VK_NULL_HANDLE && destroyImage)
                        {
                            destroyImage(device, image, nullptr);
                        }
                        if (memory != VK_NULL_HANDLE && freeMemory)
                        {
                            freeMemory(device, memory, nullptr);
                        }
                    }
                };
                if (m_deletionQueue)
                {
                    m_deletionQueue->Enqueue(std::move(destroy));
                }
                else
                {
                    destroy();
                }
            }

            // ============================================================================
            // VULKAN SHADER
            // ============================================================================

            VulkanShader::VulkanShader(const RHIShaderDesc& desc, VkShaderModule module, VkDevice device,
                                       const VulkanLoader::DeviceFunctions& functions, std::vector<uint8_t> spirvCode)
                : m_desc(desc), m_module(module), m_deviceRef(device), m_deviceFns(functions),
                  m_spirvCode(std::move(spirvCode))
            {
                // This backend exposes one set, bindings 0..29. Conservatively require every
                // declared Binding decoration so a cleared slot cannot reuse a pushed descriptor.
                constexpr uint32_t opDecorate = 71;
                constexpr uint32_t bindingDecoration = 33;
                auto word = [this](size_t index)
                {
                    uint32_t value;
                    std::memcpy(&value, m_spirvCode.data() + sizeof(value) * index, sizeof(value));
                    return value;
                };
                const size_t words = m_spirvCode.size() / sizeof(uint32_t);
                for (size_t i = 5; i < words;)
                {
                    const uint32_t instruction = word(i);
                    const uint32_t length = instruction >> 16;
                    if (!length || length > words - i)
                    {
                        break;
                    }
                    if ((instruction & 0xffff) == opDecorate && length == 4 && word(i + 2) == bindingDecoration &&
                        word(i + 3) < 30)
                    {
                        m_bindingMask |= 1u << word(i + 3);
                    }
                    i += length;
                }
            }

            VulkanShader::~VulkanShader()
            {
                if (m_module != VK_NULL_HANDLE && m_deviceRef != VK_NULL_HANDLE && m_deviceFns.DestroyShaderModule)
                {
                    m_deviceFns.DestroyShaderModule(m_deviceRef, m_module, nullptr);
                }
            }

            // ============================================================================
            // VULKAN SAMPLER
            // ============================================================================

            VulkanSampler::VulkanSampler(const RHISamplerDesc& desc, VkSampler sampler, VkDevice device,
                                         const VulkanLoader::DeviceFunctions& functions,
                                         std::shared_ptr<DeferredDeletionQueue> deletionQueue)
                : m_desc(desc), m_sampler(sampler), m_deviceRef(device), m_deviceFns(functions),
                  m_deletionQueue(std::move(deletionQueue))
            {
            }

            VulkanSampler::~VulkanSampler()
            {
                auto destroy =
                    [device = m_deviceRef, destroySampler = m_deviceFns.DestroySampler, sampler = m_sampler]()
                {
                    if (device != VK_NULL_HANDLE && sampler != VK_NULL_HANDLE && destroySampler)
                    {
                        destroySampler(device, sampler, nullptr);
                    }
                };
                if (m_deletionQueue)
                {
                    m_deletionQueue->Enqueue(std::move(destroy));
                }
                else
                {
                    destroy();
                }
            }

            // ============================================================================
            // VULKAN PIPELINE STATE
            // ============================================================================

            VulkanPipelineState::VulkanPipelineState(const RHIPipelineStateDesc& desc, VkPipeline pipeline,
                                                     VkPipelineLayout layout, VkDevice device,
                                                     const VulkanLoader::DeviceFunctions& functions,
                                                     std::shared_ptr<DeferredDeletionQueue> deletionQueue,
                                                     uint32_t bindingMask)
                : m_desc(desc), m_bindingMask(bindingMask), m_pipeline(pipeline), m_layout(layout), m_deviceRef(device),
                  m_deviceFns(functions), m_deletionQueue(std::move(deletionQueue))
            {
            }

            VulkanPipelineState::~VulkanPipelineState()
            {
                auto destroy = [device = m_deviceRef, destroyPipeline = m_deviceFns.DestroyPipeline,
                                destroyLayout = m_deviceFns.DestroyPipelineLayout, pipeline = m_pipeline,
                                layout = m_layout]()
                {
                    if (device == VK_NULL_HANDLE)
                    {
                        return;
                    }
                    if (pipeline != VK_NULL_HANDLE && destroyPipeline)
                    {
                        destroyPipeline(device, pipeline, nullptr);
                    }
                    if (layout != VK_NULL_HANDLE && destroyLayout)
                    {
                        destroyLayout(device, layout, nullptr);
                    }
                };
                if (m_deletionQueue)
                {
                    m_deletionQueue->Enqueue(std::move(destroy));
                }
                else
                {
                    destroy();
                }
            }

            // ============================================================================
            // VULKAN DEVICE
            // ============================================================================

            VulkanDevice::VulkanDevice()
            {
                m_capabilities.backend = GraphicsBackend::Vulkan;
            }

            VulkanDevice::~VulkanDevice()
            {
                Shutdown();
            }

            bool VulkanDevice::Initialize(const RHIDeviceDesc& desc)
            {
                SPARK_TRACE_ENTER(Spark::LogCategory::Graphics);
                SPARK_LOG_INFO(Spark::LogCategory::Graphics, "VulkanDevice::Initialize starting");
                if (m_initialized)
                {
                    return true;
                }
                if (m_instance)
                {
                    // A previous initialization stopped before all resources were ready.
                    Shutdown();
                }
                if (!m_loader.EnsureLoaded())
                {
                    SPARK_LOG_WARN(Spark::LogCategory::Graphics, "Vulkan disabled: %s",
                                   m_loader.GetDiagnostics().c_str());
                    return false;
                }
                m_validationEnabled = desc.enableDebugLayer;

                if (!CreateInstance(desc))
                {
                    return false;
                }
                if (!SelectPhysicalDevice())
                {
                    return false;
                }
                if (!CreateLogicalDevice())
                {
                    return false;
                }
                if (!CreateCommandPool())
                {
                    return false;
                }

                m_pushDescriptorSupported = m_pushDescriptorSupported && m_deviceFns.CmdPushDescriptorSetKHR;
                QueryCapabilities();
                FinalizeDeviceCapabilities(m_capabilities);

                // Create pipeline cache
                VkPipelineCacheCreateInfo cacheInfo = {};
                cacheInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO;
                if (m_deviceFns.CreatePipelineCache(m_device, &cacheInfo, nullptr, &m_pipelineCache) != VK_SUCCESS)
                {
                    return false;
                }

                // Create descriptor pool
                VkDescriptorPoolSize poolSizes[] = {{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1000},
                                                    {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1000},
                                                    {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 100},
                                                    {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 100}};

                VkDescriptorPoolCreateInfo poolInfo = {};
                poolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
                poolInfo.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
                poolInfo.poolSizeCount = 4;
                poolInfo.pPoolSizes = poolSizes;
                poolInfo.maxSets = 2000;

                if (m_deviceFns.CreateDescriptorPool(m_device, &poolInfo, nullptr, &m_descriptorPool) != VK_SUCCESS)
                {
                    return false;
                }

                // Create descriptor set layout and default pipeline layout
                if (!CreateDescriptorSetLayout())
                {
                    return false;
                }

                // Create immediate command list with statistics tracking. It is created after the push
                // function is loaded; it used to capture a null pointer and never bind any descriptor.
                m_immediateCommandList =
                    std::make_unique<VulkanCommandList>(m_device, m_deviceFns, m_commandPool, true, &m_statistics,
                                                        m_pushDescriptorSupported ? VK_NULL_HANDLE : m_descriptorPool,
                                                        m_bindingLayout, m_maxViewportWidth, m_maxViewportHeight);

                // Create per-frame synchronization primitives
                m_frameFences.resize(MAX_FRAMES_IN_FLIGHT);
                m_renderFinishedSemaphores.resize(MAX_FRAMES_IN_FLIGHT);

                VkFenceCreateInfo fenceInfo = {};
                fenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
                fenceInfo.flags = VK_FENCE_CREATE_SIGNALED_BIT;

                VkSemaphoreCreateInfo semaphoreInfo = {};
                semaphoreInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;

                for (uint32_t i = 0; i < MAX_FRAMES_IN_FLIGHT; ++i)
                {
                    if (m_deviceFns.CreateFence(m_device, &fenceInfo, nullptr, &m_frameFences[i]) != VK_SUCCESS)
                    {
                        return false;
                    }
                    if (m_deviceFns.CreateSemaphoreFn(m_device, &semaphoreInfo, nullptr,
                                                      &m_renderFinishedSemaphores[i]) != VK_SUCCESS)
                    {
                        return false;
                    }
                }

                // Upload fence for async staging copies (avoids vkQueueWaitIdle stalls)
                VkFenceCreateInfo uploadFenceInfo = {};
                uploadFenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
                if (m_deviceFns.CreateFence(m_device, &uploadFenceInfo, nullptr, &m_uploadFence) != VK_SUCCESS)
                {
                    return false;
                }

                if (m_vulkan14Available)
                {
                    SPARK_LOG_INFO(Spark::LogCategory::Graphics, "Vulkan 1.4: push_desc=%s host_image_copy=%s",
                                   m_pushDescriptorSupported ? "yes" : "no", m_hostImageCopySupported ? "yes" : "no");
                }

                // Phase Z Theme 3B: wire the transient vertex/index allocator
                // into the lifecycle after the vk device is ready.
                m_transientBuffers.Initialize(this);
                m_initialized = true;
                return true;
            }

            bool VulkanDevice::CreateInstance(const RHIDeviceDesc& desc)
            {
                const auto globals = m_loader.GetGlobalFunctions();
                VkApplicationInfo appInfo = {};
                appInfo.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
                appInfo.pApplicationName = desc.applicationName.c_str();
                appInfo.applicationVersion = VK_MAKE_VERSION(1, 0, 0);
                appInfo.pEngineName = "SparkEngine";
                appInfo.engineVersion = VK_MAKE_VERSION(1, 0, 0);

                // Try Vulkan 1.4 first, fall back to 1.3 if unavailable
#ifdef VK_API_VERSION_1_4
                appInfo.apiVersion = VK_API_VERSION_1_4;
#else
                appInfo.apiVersion = VK_API_VERSION_1_3;
#endif

                uint32_t version = VK_API_VERSION_1_0;
                if (!globals.EnumerateInstanceVersion || globals.EnumerateInstanceVersion(&version) != VK_SUCCESS ||
                    version < VK_API_VERSION_1_3)
                {
                    SPARK_LOG_WARN(Spark::LogCategory::Graphics, "Vulkan runtime does not support Vulkan 1.3");
                    return false;
                }
                if (version < appInfo.apiVersion)
                {
                    appInfo.apiVersion = VK_API_VERSION_1_3;
                }

                // Surface extensions are needed for windowed rendering but not for
                // headless/software devices (e.g. Lavapipe in CI). We enumerate
                // available instance extensions and only request surface extensions
                // if the runtime actually supports them.
                uint32_t availableExtCount = 0;
                if (globals.EnumerateInstanceExtensionProperties(nullptr, &availableExtCount, nullptr) != VK_SUCCESS)
                {
                    return false;
                }
                std::vector<VkExtensionProperties> availableExts(availableExtCount);
                if (availableExtCount && globals.EnumerateInstanceExtensionProperties(
                                             nullptr, &availableExtCount, availableExts.data()) != VK_SUCCESS)
                {
                    return false;
                }
                availableExts.resize(availableExtCount);

                auto hasInstanceExt = [&](const char* name)
                {
                    for (const auto& e : availableExts)
                    {
                        if (std::strcmp(e.extensionName, name) == 0)
                        {
                            return true;
                        }
                    }
                    return false;
                };

                std::vector<const char*> extensions;
                if (hasInstanceExt(VK_KHR_SURFACE_EXTENSION_NAME))
                {
                    extensions.push_back(VK_KHR_SURFACE_EXTENSION_NAME);
#ifdef _WIN32
                    if (hasInstanceExt(VK_KHR_WIN32_SURFACE_EXTENSION_NAME))
                    {
                        extensions.push_back(VK_KHR_WIN32_SURFACE_EXTENSION_NAME);
                    }
#elif defined(__linux__)
                    // Enable every Linux windowing-system surface extension
                    // the ICD advertises. SDL2 picks whichever matches its
                    // video driver (xlib by default, xcb/wayland if the env
                    // has been configured that way), and we don't know which
                    // until SDL_Vulkan_CreateSurface runs — so enable the
                    // superset now so surface creation can't fail later for
                    // a trivial missing-extension reason.
                    if (hasInstanceExt(VK_KHR_XCB_SURFACE_EXTENSION_NAME))
                    {
                        extensions.push_back(VK_KHR_XCB_SURFACE_EXTENSION_NAME);
                    }
#ifdef VK_USE_PLATFORM_XLIB_KHR
                    if (hasInstanceExt(VK_KHR_XLIB_SURFACE_EXTENSION_NAME))
                    {
                        extensions.push_back(VK_KHR_XLIB_SURFACE_EXTENSION_NAME);
                    }
#endif
#ifdef VK_USE_PLATFORM_WAYLAND_KHR
                    if (hasInstanceExt(VK_KHR_WAYLAND_SURFACE_EXTENSION_NAME))
                    {
                        extensions.push_back(VK_KHR_WAYLAND_SURFACE_EXTENSION_NAME);
                    }
#endif
#endif
                }

                // VK_EXT_headless_surface lets a swap chain exist without a window (CI, Lavapipe), so the
                // present/resize path can run under validation on machines with no display.
                m_headlessSurfaceEnabled = false;
                if (hasInstanceExt(VK_KHR_SURFACE_EXTENSION_NAME) &&
                    hasInstanceExt(VK_EXT_HEADLESS_SURFACE_EXTENSION_NAME))
                {
                    extensions.push_back(VK_EXT_HEADLESS_SURFACE_EXTENSION_NAME);
                    m_headlessSurfaceEnabled = true;
                }

                // Requesting a layer that is not installed makes vkCreateInstance fail with
                // VK_ERROR_LAYER_NOT_PRESENT, which used to take the whole backend down on any machine without
                // the SDK. Validation is a debugging aid: fall back to running without it.
                if (m_validationEnabled)
                {
                    uint32_t layerCount = 0;
                    globals.EnumerateInstanceLayerProperties(&layerCount, nullptr);
                    std::vector<VkLayerProperties> availableLayers(layerCount);
                    globals.EnumerateInstanceLayerProperties(&layerCount, availableLayers.data());
                    const bool layerPresent =
                        std::any_of(availableLayers.begin(), availableLayers.end(), [](const VkLayerProperties& layer)
                                    { return std::strcmp(layer.layerName, "VK_LAYER_KHRONOS_validation") == 0; });
                    if (!layerPresent || !hasInstanceExt(VK_EXT_DEBUG_UTILS_EXTENSION_NAME))
                    {
                        SPARK_LOG_WARN(Spark::LogCategory::Graphics,
                                       "VulkanDevice: VK_LAYER_KHRONOS_validation or VK_EXT_debug_utils not available "
                                       "— continuing without validation");
                        m_validationEnabled = false;
                    }
                }

                std::vector<const char*> layers;
                if (m_validationEnabled)
                {
                    layers.push_back("VK_LAYER_KHRONOS_validation");
                    extensions.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
                }

                VkInstanceCreateInfo createInfo = {};
                createInfo.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
                createInfo.pApplicationInfo = &appInfo;
                createInfo.enabledExtensionCount = static_cast<uint32_t>(extensions.size());
                createInfo.ppEnabledExtensionNames = extensions.data();
                createInfo.enabledLayerCount = static_cast<uint32_t>(layers.size());
                createInfo.ppEnabledLayerNames = layers.data();

                VkInstance instance = VK_NULL_HANDLE;
                VkResult result = globals.CreateInstance(&createInfo, nullptr, &instance);
#ifdef VK_API_VERSION_1_4
                if (result == VK_ERROR_INCOMPATIBLE_DRIVER && appInfo.apiVersion == VK_API_VERSION_1_4)
                {
                    // Vulkan 1.4 not supported by driver — fall back to 1.3
                    appInfo.apiVersion = VK_API_VERSION_1_3;
                    result = globals.CreateInstance(&createInfo, nullptr, &instance);
                }
                else if (result == VK_SUCCESS)
                {
                    m_vulkan14Available = appInfo.apiVersion == VK_API_VERSION_1_4;
                }
#endif
                if (result != VK_SUCCESS)
                {
                    return false;
                }

                if (!m_loader.LoadInstanceFunctions(instance, m_instanceFns, VulkanLoader::OnFailure::DestroyHandle))
                {
                    SPARK_LOG_WARN(Spark::LogCategory::Graphics, "%s", m_loader.GetDiagnostics().c_str());
                    return false;
                }
                m_instance = instance;

                // Set up debug messenger
                if (m_validationEnabled)
                {
                    VkDebugUtilsMessengerCreateInfoEXT debugInfo = {};
                    debugInfo.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT;
                    debugInfo.messageSeverity =
                        VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
                    debugInfo.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT |
                                            VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
                                            VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
                    debugInfo.pfnUserCallback = VulkanDebugCallback;

                    auto createDebugFn = m_instanceFns.CreateDebugUtilsMessengerEXT;
                    if (createDebugFn && m_instanceFns.DestroyDebugUtilsMessengerEXT)
                    {
                        createDebugFn(m_instance, &debugInfo, nullptr, &m_debugMessenger);
                    }
                }

                return true;
            }

            bool VulkanDevice::SelectPhysicalDevice()
            {
                uint32_t deviceCount = 0;
                if (m_instanceFns.EnumeratePhysicalDevices(m_instance, &deviceCount, nullptr) != VK_SUCCESS ||
                    !deviceCount)
                {
                    return false;
                }

                std::vector<VkPhysicalDevice> devices(deviceCount);
                if (m_instanceFns.EnumeratePhysicalDevices(m_instance, &deviceCount, devices.data()) != VK_SUCCESS)
                {
                    return false;
                }
                devices.resize(deviceCount);

                // Score each device: discrete > integrated > virtual > CPU (Lavapipe)
                // CPU devices are accepted as a last resort for software rendering
                int bestScore = -1;
                for (const auto& device : devices)
                {
                    VkPhysicalDeviceProperties properties;
                    m_instanceFns.GetPhysicalDeviceProperties(device, &properties);

                    auto queueFamilies = FindQueueFamilies(device);
                    if (!queueFamilies.graphicsFamily.has_value())
                    {
                        continue;
                    }

                    // The backend records with core Vulkan 1.3 dynamic rendering; an older device would pass
                    // selection and then fail at the first vkCmdBeginRendering.
                    if (properties.apiVersion < VK_API_VERSION_1_3)
                    {
                        continue;
                    }

                    // CPU devices (Lavapipe) don't support VK_KHR_swapchain — skip that check for them
                    bool isCpuDevice = (properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU);
                    if (!isCpuDevice && !CheckDeviceExtensionSupport(device))
                    {
                        continue;
                    }

                    int score = 0;
                    switch (properties.deviceType)
                    {
                    case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU:
                        score = 4;
                        break;
                    case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU:
                        score = 3;
                        break;
                    case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU:
                        score = 2;
                        break;
                    case VK_PHYSICAL_DEVICE_TYPE_CPU:
                        score = 1;
                        break;
                    default:
                        score = 0;
                        break;
                    }

                    if (score > bestScore)
                    {
                        bestScore = score;
                        m_physicalDevice = device;
                        m_queueFamilies = queueFamilies;
                        m_isSoftwareDevice = isCpuDevice;
                    }
                }

                if (m_physicalDevice != VK_NULL_HANDLE)
                {
                    VkPhysicalDeviceProperties props;
                    m_instanceFns.GetPhysicalDeviceProperties(m_physicalDevice, &props);
                    // A 1.4 instance says nothing about the device: chaining VkPhysicalDeviceVulkan14Features
                    // for a 1.3 device is invalid, so 1.4 paths also require the device version.
#ifdef VK_API_VERSION_1_4
                    if (props.apiVersion < VK_API_VERSION_1_4)
                    {
                        m_vulkan14Available = false;
                    }
#endif
                    if (m_isSoftwareDevice)
                    {
                        SPARK_LOG_INFO(Spark::LogCategory::Graphics,
                                       "Vulkan: selected software device '%s' (Lavapipe/CPU)", props.deviceName);
                    }
                    else
                    {
                        SPARK_LOG_INFO(Spark::LogCategory::Graphics, "Vulkan: selected hardware device '%s'",
                                       props.deviceName);
                    }
                }

                return m_physicalDevice != VK_NULL_HANDLE;
            }

            bool VulkanDevice::CreateLogicalDevice()
            {
                if (!m_queueFamilies.graphicsFamily.has_value())
                {
                    SPARK_LOG_ERROR(Spark::LogCategory::Graphics, "Graphics queue family not found");
                    return false;
                }

                std::set<uint32_t> uniqueQueueFamilies = {m_queueFamilies.graphicsFamily.value()};
                if (m_queueFamilies.presentFamily.has_value())
                {
                    uniqueQueueFamilies.insert(m_queueFamilies.presentFamily.value());
                }

                std::vector<VkDeviceQueueCreateInfo> queueCreateInfos;
                float queuePriority = 1.0f;

                for (uint32_t queueFamily : uniqueQueueFamilies)
                {
                    VkDeviceQueueCreateInfo queueInfo = {};
                    queueInfo.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
                    queueInfo.queueFamilyIndex = queueFamily;
                    queueInfo.queueCount = 1;
                    queueInfo.pQueuePriorities = &queuePriority;
                    queueCreateInfos.push_back(queueInfo);
                }

                // Query what the physical device actually supports before enabling features.
                // Software devices (Lavapipe) lack geometry shaders, tessellation, and some
                // Vulkan 1.2/1.3/1.4 features that hardware GPUs provide.
                VkPhysicalDeviceFeatures supportedFeatures = {};
                m_instanceFns.GetPhysicalDeviceFeatures(m_physicalDevice, &supportedFeatures);

                VkPhysicalDeviceVulkan12Features supported12 = {};
                supported12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
                VkPhysicalDeviceVulkan13Features supported13 = {};
                supported13.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;
                supported12.pNext = &supported13;

#ifdef VK_API_VERSION_1_4
                VkPhysicalDeviceVulkan14Features supported14 = {};
                supported14.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_4_FEATURES;
                supported13.pNext = &supported14;
#endif

                VkPhysicalDeviceFeatures2 features2 = {};
                features2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
                features2.pNext = &supported12;
                m_instanceFns.GetPhysicalDeviceFeatures2(m_physicalDevice, &features2);

                // Enable only features the device supports
                VkPhysicalDeviceFeatures deviceFeatures = {};
                deviceFeatures.samplerAnisotropy = supportedFeatures.samplerAnisotropy;
                deviceFeatures.fillModeNonSolid = supportedFeatures.fillModeNonSolid;
                deviceFeatures.multiViewport = supportedFeatures.multiViewport;
                deviceFeatures.geometryShader = supportedFeatures.geometryShader;
                deviceFeatures.tessellationShader = supportedFeatures.tessellationShader;
                deviceFeatures.multiDrawIndirect = supportedFeatures.multiDrawIndirect;

                // Vulkan 1.3 features — only enable if supported
                VkPhysicalDeviceVulkan13Features vulkan13Features = {};
                vulkan13Features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;
                if (!supported13.dynamicRendering)
                {
                    return false;
                }
                vulkan13Features.dynamicRendering = VK_TRUE;
                vulkan13Features.synchronization2 = supported13.synchronization2;

                VkPhysicalDeviceVulkan12Features vulkan12Features = {};
                vulkan12Features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
                vulkan12Features.pNext = &vulkan13Features;
                vulkan12Features.descriptorIndexing = supported12.descriptorIndexing;
                vulkan12Features.timelineSemaphore = supported12.timelineSemaphore;
                vulkan12Features.bufferDeviceAddress = supported12.bufferDeviceAddress;

#ifdef VK_API_VERSION_1_4
                // Vulkan 1.4 features — push descriptors, dynamic rendering local read,
                // maintenance5/6, pipeline robustness, host image copy, index type uint8
                VkPhysicalDeviceVulkan14Features vulkan14Features = {};
                vulkan14Features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_4_FEATURES;
                if (m_vulkan14Available)
                {
                    vulkan14Features.pushDescriptor = supported14.pushDescriptor;
                    vulkan14Features.dynamicRenderingLocalRead = supported14.dynamicRenderingLocalRead;
                    vulkan14Features.maintenance5 = supported14.maintenance5;
                    vulkan14Features.maintenance6 = supported14.maintenance6;
                    vulkan14Features.pipelineRobustness = supported14.pipelineRobustness;
                    vulkan14Features.hostImageCopy = supported14.hostImageCopy;
                    vulkan14Features.indexTypeUint8 = supported14.indexTypeUint8;
                    vulkan14Features.shaderExpectAssume = supported14.shaderExpectAssume;

                    m_pushDescriptorSupported = (supported14.pushDescriptor == VK_TRUE);
                    m_hostImageCopySupported = (supported14.hostImageCopy == VK_TRUE);

                    vulkan13Features.pNext = &vulkan14Features;
                }
#endif

                // Enumerate device extensions once so we can conditionally
                // request everything the ICD actually advertises.
                uint32_t extCount = 0;
                m_instanceFns.EnumerateDeviceExtensionProperties(m_physicalDevice, nullptr, &extCount, nullptr);
                std::vector<VkExtensionProperties> availableExts(extCount);
                m_instanceFns.EnumerateDeviceExtensionProperties(m_physicalDevice, nullptr, &extCount,
                                                                 availableExts.data());

                auto hasExt = [&](const char* name)
                {
                    for (const auto& e : availableExts)
                    {
                        if (std::strcmp(e.extensionName, name) == 0)
                        {
                            return true;
                        }
                    }
                    return false;
                };

                // Build extension list. VK_KHR_swapchain is required for
                // windowed rendering — including on software devices like
                // Mesa Lavapipe, which advertises VK_KHR_swapchain when
                // the matching host libs are present. The old "software
                // devices don't need VK_KHR_swapchain" shortcut was wrong
                // for SDL_WINDOW_VULKAN runs over llvmpipe: vkCreateDevice
                // would succeed without swapchain support, then
                // vkCreateSwapchainKHR's function pointer would be NULL
                // and VulkanSwapChain::CreateSwapChain would SIGABRT.
                // Request swapchain whenever the extension is advertised.
                std::vector<const char*> enabledExtensions;
                if (hasExt(VK_KHR_SWAPCHAIN_EXTENSION_NAME))
                {
                    enabledExtensions.push_back(VK_KHR_SWAPCHAIN_EXTENSION_NAME);
                }

                const char* rtExts[] = {
                    VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME,
                    VK_KHR_RAY_TRACING_PIPELINE_EXTENSION_NAME,
                    VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME,
                    VK_KHR_RAY_QUERY_EXTENSION_NAME,
                };
                for (const char* ext : rtExts)
                {
                    if (hasExt(ext))
                    {
                        enabledExtensions.push_back(ext);
                    }
                }

                // VRS for adaptive ray tracing resolution
                if (hasExt(VK_KHR_FRAGMENT_SHADING_RATE_EXTENSION_NAME))
                {
                    enabledExtensions.push_back(VK_KHR_FRAGMENT_SHADING_RATE_EXTENSION_NAME);
                }

                // Push descriptors as extension fallback for pre-1.4 devices
                if (!m_vulkan14Available && hasExt(VK_KHR_PUSH_DESCRIPTOR_EXTENSION_NAME))
                {
                    enabledExtensions.push_back(VK_KHR_PUSH_DESCRIPTOR_EXTENSION_NAME);
                    m_pushDescriptorSupported = true;
                }

                VkDeviceCreateInfo createInfo = {};
                createInfo.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
                createInfo.pNext = &vulkan12Features;
                createInfo.queueCreateInfoCount = static_cast<uint32_t>(queueCreateInfos.size());
                createInfo.pQueueCreateInfos = queueCreateInfos.data();
                createInfo.pEnabledFeatures = &deviceFeatures;
                createInfo.enabledExtensionCount = static_cast<uint32_t>(enabledExtensions.size());
                createInfo.ppEnabledExtensionNames = enabledExtensions.data();

                VkDevice device = VK_NULL_HANDLE;
                VkResult result = m_instanceFns.CreateDevice(m_physicalDevice, &createInfo, nullptr, &device);
                if (result != VK_SUCCESS)
                {
                    return false;
                }

                if (!m_loader.LoadDeviceFunctions(device, m_deviceFns, VulkanLoader::OnFailure::DestroyHandle))
                {
                    SPARK_LOG_WARN(Spark::LogCategory::Graphics, "%s", m_loader.GetDiagnostics().c_str());
                    return false;
                }
                // Every command list uses dynamic rendering. Reject incomplete dispatch before creating resources.
                if (!m_deviceFns.HasRenderingFunctions())
                {
                    SPARK_LOG_WARN(Spark::LogCategory::Graphics, "Incomplete Vulkan rendering dispatch");
                    m_deviceFns.DestroyDevice(device, nullptr);
                    m_deviceFns = {};
                    return false;
                }
                m_device = device;
                m_deviceFns.GetDeviceQueue(m_device, m_queueFamilies.graphicsFamily.value(), 0, &m_graphicsQueue);
                if (m_queueFamilies.presentFamily.has_value())
                {
                    m_deviceFns.GetDeviceQueue(m_device, m_queueFamilies.presentFamily.value(), 0, &m_presentQueue);
                }

                return true;
            }

            bool VulkanDevice::CreateCommandPool()
            {
                if (!m_queueFamilies.graphicsFamily.has_value())
                {
                    SPARK_LOG_ERROR(Spark::LogCategory::Graphics, "Graphics queue family not found");
                    return false;
                }

                VkCommandPoolCreateInfo poolInfo = {};
                poolInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
                poolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
                poolInfo.queueFamilyIndex = m_queueFamilies.graphicsFamily.value();

                return m_deviceFns.CreateCommandPool(m_device, &poolInfo, nullptr, &m_commandPool) == VK_SUCCESS;
            }

            QueueFamilyIndices VulkanDevice::FindQueueFamilies(VkPhysicalDevice device) const
            {
                QueueFamilyIndices indices;

                uint32_t queueFamilyCount = 0;
                m_instanceFns.GetPhysicalDeviceQueueFamilyProperties(device, &queueFamilyCount, nullptr);

                std::vector<VkQueueFamilyProperties> queueFamilies(queueFamilyCount);
                m_instanceFns.GetPhysicalDeviceQueueFamilyProperties(device, &queueFamilyCount, queueFamilies.data());

                for (uint32_t i = 0; i < queueFamilyCount; ++i)
                {
                    if (queueFamilies[i].queueFlags & VK_QUEUE_GRAPHICS_BIT)
                    {
                        indices.graphicsFamily = i;
                        indices.presentFamily = i; // Assume same for now
                    }
                    if (queueFamilies[i].queueFlags & VK_QUEUE_COMPUTE_BIT)
                    {
                        indices.computeFamily = i;
                    }
                    if (queueFamilies[i].queueFlags & VK_QUEUE_TRANSFER_BIT)
                    {
                        indices.transferFamily = i;
                    }
                }

                return indices;
            }

            bool VulkanDevice::CheckDeviceExtensionSupport(VkPhysicalDevice device) const
            {
                uint32_t extensionCount;
                m_instanceFns.EnumerateDeviceExtensionProperties(device, nullptr, &extensionCount, nullptr);

                std::vector<VkExtensionProperties> available(extensionCount);
                m_instanceFns.EnumerateDeviceExtensionProperties(device, nullptr, &extensionCount, available.data());

                std::set<std::string> required(m_deviceExtensions.begin(), m_deviceExtensions.end());
                for (const auto& ext : available)
                {
                    required.erase(ext.extensionName);
                }

                return required.empty();
            }

            void VulkanDevice::QueryCapabilities()
            {
                VkPhysicalDeviceProperties properties{};
                m_instanceFns.GetPhysicalDeviceProperties(m_physicalDevice, &properties);

                // Keep both the dimensions and their positive endpoints inside the device's limits.
                m_maxViewportWidth = std::min(static_cast<float>(properties.limits.maxViewportDimensions[0]),
                                              properties.limits.viewportBoundsRange[1]);
                m_maxViewportHeight = std::min(static_cast<float>(properties.limits.maxViewportDimensions[1]),
                                               properties.limits.viewportBoundsRange[1]);

                m_capabilities.deviceName = properties.deviceName;
                // Report the effective API version (what we requested, not device max)
                std::string apiStr = "Vulkan " + std::to_string(VK_VERSION_MAJOR(properties.apiVersion)) + "." +
                                     std::to_string(VK_VERSION_MINOR(properties.apiVersion)) + "." +
                                     std::to_string(VK_VERSION_PATCH(properties.apiVersion));
                if (m_vulkan14Available)
                {
                    apiStr += " (1.4 features active)";
                }
                m_capabilities.apiVersion = apiStr;
                m_capabilities.isSoftwareDevice = m_isSoftwareDevice;

                // Map Vulkan vendor ID to name
                switch (properties.vendorID)
                {
                case 0x10DE:
                    m_capabilities.vendorName = "NVIDIA";
                    break;
                case 0x1002:
                    m_capabilities.vendorName = "AMD";
                    break;
                case 0x8086:
                    m_capabilities.vendorName = "Intel";
                    break;
                case 0x13B5:
                    m_capabilities.vendorName = "ARM";
                    break;
                case 0x5143:
                    m_capabilities.vendorName = "Qualcomm";
                    break;
                case 0x10005:
                    m_capabilities.vendorName = "Mesa";
                    break;
                default:
                    m_capabilities.vendorName = "Unknown";
                    break;
                }

                m_capabilities.maxTextureSize = properties.limits.maxImageDimension2D;
                m_capabilities.maxVertexAttributes = properties.limits.maxVertexInputAttributes;
                m_maxVertexBindings = properties.limits.maxVertexInputBindings;
                m_maxVertexStride = properties.limits.maxVertexInputBindingStride;
                m_maxAttributeOffset = properties.limits.maxVertexInputAttributeOffset;
                m_capabilities.maxRenderTargets = properties.limits.maxColorAttachments;
                m_capabilities.maxSamplers = properties.limits.maxPerStageDescriptorSamplers;
                m_capabilities.maxAnisotropy = properties.limits.maxSamplerAnisotropy;

                // Query max MSAA sample count from device limits
                VkSampleCountFlags msaaCounts =
                    properties.limits.framebufferColorSampleCounts & properties.limits.framebufferDepthSampleCounts;
                if (msaaCounts & VK_SAMPLE_COUNT_8_BIT)
                {
                    m_capabilities.maxMSAASamples = 8;
                }
                else if (msaaCounts & VK_SAMPLE_COUNT_4_BIT)
                {
                    m_capabilities.maxMSAASamples = 4;
                }
                else if (msaaCounts & VK_SAMPLE_COUNT_2_BIT)
                {
                    m_capabilities.maxMSAASamples = 2;
                }
                else
                {
                    m_capabilities.maxMSAASamples = 1;
                }

                VkPhysicalDeviceMemoryProperties memProperties;
                m_instanceFns.GetPhysicalDeviceMemoryProperties(m_physicalDevice, &memProperties);

                m_capabilities.dedicatedVideoMemory = 0;
                for (uint32_t i = 0; i < memProperties.memoryHeapCount; ++i)
                {
                    if (memProperties.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT)
                    {
                        m_capabilities.dedicatedVideoMemory += memProperties.memoryHeaps[i].size;
                    }
                }

                VkPhysicalDeviceFeatures features;
                m_instanceFns.GetPhysicalDeviceFeatures(m_physicalDevice, &features);

                m_capabilities.tessellationSupport = features.tessellationShader;
                m_capabilities.geometryShaderSupport = features.geometryShader;
                m_capabilities.computeShaderSupport = true;
                m_capabilities.multiDrawIndirectSupport = features.multiDrawIndirect;
                m_capabilities.pushDescriptorSupport = m_pushDescriptorSupported;
                m_capabilities.hostImageCopySupport = m_hostImageCopySupported;
                m_capabilities.enhancedBarrierSupport = true; // synchronization2 is Vulkan 1.3 core

                // Probe Vulkan RT extensions per Vulkan-Hpp / KHR spec patterns.
                // Full hardware RT requires these four extensions (Vulkan 1.1+):
                //   VK_KHR_acceleration_structure
                //   VK_KHR_ray_tracing_pipeline
                //   VK_KHR_deferred_host_operations (required by acceleration_structure)
                //   VK_KHR_buffer_device_address     (required by acceleration_structure)
                // Inline RT (ray query in compute/fragment) additionally needs:
                //   VK_KHR_ray_query
                // VRS (variable rate shading) for adaptive RT resolution:
                //   VK_KHR_fragment_shading_rate
                {
                    uint32_t extCount = 0;
                    m_instanceFns.EnumerateDeviceExtensionProperties(m_physicalDevice, nullptr, &extCount, nullptr);
                    std::vector<VkExtensionProperties> exts(extCount);
                    m_instanceFns.EnumerateDeviceExtensionProperties(m_physicalDevice, nullptr, &extCount, exts.data());

                    bool hasAccelStruct = false;
                    bool hasRTPipeline = false;
                    bool hasDeferredOps = false;
                    bool hasBufferAddr = false;
                    bool hasRayQuery = false;
                    bool hasVRS = false;
                    bool hasConservativeRaster = false;
                    bool hasMeshShader = false;

                    for (const auto& ext : exts)
                    {
                        if (std::strcmp(ext.extensionName, "VK_KHR_acceleration_structure") == 0)
                        {
                            hasAccelStruct = true;
                        }
                        else if (std::strcmp(ext.extensionName, "VK_KHR_ray_tracing_pipeline") == 0)
                        {
                            hasRTPipeline = true;
                        }
                        else if (std::strcmp(ext.extensionName, "VK_KHR_deferred_host_operations") == 0)
                        {
                            hasDeferredOps = true;
                        }
                        else if (std::strcmp(ext.extensionName, "VK_KHR_buffer_device_address") == 0)
                        {
                            hasBufferAddr = true;
                        }
                        else if (std::strcmp(ext.extensionName, "VK_KHR_ray_query") == 0)
                        {
                            hasRayQuery = true;
                        }
                        else if (std::strcmp(ext.extensionName, "VK_KHR_fragment_shading_rate") == 0)
                        {
                            hasVRS = true;
                        }
                        else if (std::strcmp(ext.extensionName, "VK_EXT_conservative_rasterization") == 0)
                        {
                            hasConservativeRaster = true;
                        }
                        else if (std::strcmp(ext.extensionName, "VK_EXT_mesh_shader") == 0)
                        {
                            hasMeshShader = true;
                        }
                    }

                    m_capabilities.conservativeRasterSupport = hasConservativeRaster;
                    m_capabilities.meshShaderSupport = hasMeshShader;
                    m_capabilities.variableRateShadingSupport = hasVRS;
                    // descriptorIndexing is Vulkan 1.2 core — bindless is available
                    m_capabilities.bindlessResourceSupport = true;

                    bool fullHWRT = hasAccelStruct && hasRTPipeline && hasDeferredOps && hasBufferAddr;

                    if (fullHWRT)
                    {
                        // Query actual max recursion depth via pNext chain
                        VkPhysicalDeviceRayTracingPipelinePropertiesKHR rtPipelineProps = {};
                        rtPipelineProps.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_PROPERTIES_KHR;
                        VkPhysicalDeviceProperties2 props2 = {};
                        props2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
                        props2.pNext = &rtPipelineProps;
                        m_instanceFns.GetPhysicalDeviceProperties2(m_physicalDevice, &props2);

                        m_capabilities.rayTracing.bestBackend = RayTracingBackend::HardwareVKRT;
                        m_capabilities.rayTracing.supportsHardwareRT = true;
                        m_capabilities.rayTracing.supportsInlineRT = hasRayQuery;
                        m_capabilities.rayTracing.maxRecursionDepth = rtPipelineProps.maxRayRecursionDepth > 0
                                                                          ? rtPipelineProps.maxRayRecursionDepth
                                                                          : 1; // Spec minimum
                        m_capabilities.rayTracing.supportsVRS = hasVRS;
                        m_capabilities.rayTracing.raytracingTier = hasRayQuery ? 2 : 1;
                    }
                    else
                    {
                        // Software SDFGI fallback — compute shaders always available in Vulkan
                        m_capabilities.rayTracing.bestBackend = RayTracingBackend::Software_SDFGI;
                        m_capabilities.rayTracing.supportsHardwareRT = false;
                        m_capabilities.rayTracing.supportsInlineRT = false;
                        m_capabilities.rayTracing.maxRecursionDepth = 0;
                        m_capabilities.rayTracing.supportsVRS = false;
                        m_capabilities.rayTracing.raytracingTier = 0;
                    }
                }
            }

            bool VulkanDevice::CreateDescriptorSetLayout()
            {
                // Create a binding layout matching D3D11's resource model:
                // binding 0-13: uniform buffers (14 constant buffer slots)
                // binding 14-29: combined image samplers (16 texture slots)
                std::vector<VkDescriptorSetLayoutBinding> bindings;

                // Constant buffer bindings (0-13)
                for (uint32_t i = 0; i < 14; ++i)
                {
                    VkDescriptorSetLayoutBinding uboBinding = {};
                    uboBinding.binding = i;
                    uboBinding.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
                    uboBinding.descriptorCount = 1;
                    uboBinding.stageFlags = VK_SHADER_STAGE_ALL_GRAPHICS | VK_SHADER_STAGE_COMPUTE_BIT;
                    bindings.push_back(uboBinding);
                }

                // Combined image sampler bindings (14-29)
                for (uint32_t i = 0; i < 16; ++i)
                {
                    VkDescriptorSetLayoutBinding texBinding = {};
                    texBinding.binding = 14 + i;
                    texBinding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
                    texBinding.descriptorCount = 1;
                    texBinding.stageFlags = VK_SHADER_STAGE_ALL_GRAPHICS | VK_SHADER_STAGE_COMPUTE_BIT;
                    bindings.push_back(texBinding);
                }

                VkDescriptorSetLayoutCreateInfo layoutInfo = {};
                layoutInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
                // vkCmdPushDescriptorSet is only valid on a layout created with this flag.
                if (m_pushDescriptorSupported)
                {
                    layoutInfo.flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR;
                }
                layoutInfo.bindingCount = static_cast<uint32_t>(bindings.size());
                layoutInfo.pBindings = bindings.data();

                if (m_deviceFns.CreateDescriptorSetLayout(m_device, &layoutInfo, nullptr, &m_bindingLayout) !=
                    VK_SUCCESS)
                {
                    return false;
                }

                // Create default pipeline layout using this descriptor set layout
                VkPipelineLayoutCreateInfo pipelineLayoutInfo = {};
                pipelineLayoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
                pipelineLayoutInfo.setLayoutCount = 1;
                pipelineLayoutInfo.pSetLayouts = &m_bindingLayout;

                if (m_deviceFns.CreatePipelineLayout(m_device, &pipelineLayoutInfo, nullptr,
                                                     &m_defaultPipelineLayout) != VK_SUCCESS)
                {
                    return false;
                }

                return true;
            }

            VkDescriptorSet VulkanDevice::AllocateDescriptorSet()
            {
                if (m_pushDescriptorSupported)
                {
                    return VK_NULL_HANDLE; // push-descriptor layouts cannot back pool-allocated sets
                }
                VkDescriptorSetAllocateInfo allocInfo = {};
                allocInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
                allocInfo.descriptorPool = m_descriptorPool;
                allocInfo.descriptorSetCount = 1;
                allocInfo.pSetLayouts = &m_bindingLayout;

                VkDescriptorSet descriptorSet = VK_NULL_HANDLE;
                if (m_deviceFns.AllocateDescriptorSets(m_device, &allocInfo, &descriptorSet) != VK_SUCCESS)
                {
                    return VK_NULL_HANDLE;
                }

                return descriptorSet;
            }

            void VulkanDevice::Shutdown()
            {
                SPARK_TRACE_ENTER(Spark::LogCategory::Graphics);
                SPARK_LOG_INFO(Spark::LogCategory::Graphics, "VulkanDevice::Shutdown");

                // Finish submissions before retiring command lists and draining deferred resources.
                if (m_device != VK_NULL_HANDLE)
                {
                    m_deviceFns.DeviceWaitIdle(m_device);
                }

                m_transientBuffers.Shutdown(this);

                m_immediateCommandList.reset();
                m_deletionQueue->FlushAll();

                // Destroy upload fence
                if (m_uploadFence != VK_NULL_HANDLE)
                {
                    m_deviceFns.DestroyFence(m_device, m_uploadFence, nullptr);
                }
                m_uploadFence = VK_NULL_HANDLE;

                // Destroy per-frame synchronization
                for (auto fence : m_frameFences)
                {
                    if (fence != VK_NULL_HANDLE)
                    {
                        m_deviceFns.DestroyFence(m_device, fence, nullptr);
                    }
                }
                m_frameFences.clear();

                for (auto sem : m_renderFinishedSemaphores)
                {
                    if (sem != VK_NULL_HANDLE)
                    {
                        m_deviceFns.DestroySemaphore(m_device, sem, nullptr);
                    }
                }
                m_renderFinishedSemaphores.clear();

                // Destroy descriptor set layout and default pipeline layout
                if (m_defaultPipelineLayout != VK_NULL_HANDLE)
                {
                    m_deviceFns.DestroyPipelineLayout(m_device, m_defaultPipelineLayout, nullptr);
                }
                if (m_bindingLayout != VK_NULL_HANDLE)
                {
                    m_deviceFns.DestroyDescriptorSetLayout(m_device, m_bindingLayout, nullptr);
                }

                if (m_pipelineCache != VK_NULL_HANDLE)
                {
                    m_deviceFns.DestroyPipelineCache(m_device, m_pipelineCache, nullptr);
                }
                if (m_descriptorPool != VK_NULL_HANDLE)
                {
                    m_deviceFns.DestroyDescriptorPool(m_device, m_descriptorPool, nullptr);
                }
                if (m_commandPool != VK_NULL_HANDLE)
                {
                    m_deviceFns.DestroyCommandPool(m_device, m_commandPool, nullptr);
                }
                if (m_device != VK_NULL_HANDLE)
                {
                    m_deviceFns.DestroyDevice(m_device, nullptr);
                }
                if (m_debugMessenger != VK_NULL_HANDLE)
                {
                    m_instanceFns.DestroyDebugUtilsMessengerEXT(m_instance, m_debugMessenger, nullptr);
                }
                if (m_instance != VK_NULL_HANDLE)
                {
                    m_instanceFns.DestroyInstance(m_instance, nullptr);
                }

                m_defaultPipelineLayout = VK_NULL_HANDLE;
                m_bindingLayout = VK_NULL_HANDLE;
                m_pipelineCache = VK_NULL_HANDLE;
                m_descriptorPool = VK_NULL_HANDLE;
                m_commandPool = VK_NULL_HANDLE;
                m_device = VK_NULL_HANDLE;
                m_debugMessenger = VK_NULL_HANDLE;
                m_instance = VK_NULL_HANDLE;
                m_physicalDevice = VK_NULL_HANDLE;
                m_graphicsQueue = VK_NULL_HANDLE;
                m_presentQueue = VK_NULL_HANDLE;
                m_queueFamilies = {};
                m_deviceFns = {};
                m_instanceFns = {};
                m_loader.Shutdown();
                m_initialized = false;
                m_vulkan14Available = false;
                m_pushDescriptorSupported = false;
                m_hostImageCopySupported = false;
            }

            std::unique_ptr<IRHISwapChain> VulkanDevice::CreateSwapChain(const RHISwapChainDesc& desc)
            {
                if (m_device == VK_NULL_HANDLE || m_instance == VK_NULL_HANDLE ||
                    !IsValidTextureExtent(desc.width, desc.height, m_capabilities.maxTextureSize))
                {
                    return nullptr;
                }

                // A null window handle means the caller is running headless.
                // We can't build a presentable swap chain without a window,
                // and the downstream vkGetPhysicalDeviceSurfaceCapabilitiesKHR
                // call will segfault if we pass it VK_NULL_HANDLE, so bail
                // early and let RHIBridge fall back to the next backend.
                if (desc.windowHandle == nullptr)
                {
                    SPARK_LOG_WARN(Spark::LogCategory::Graphics,
                                   "VulkanDevice::CreateSwapChain: null windowHandle — cannot create surface");
                    return nullptr;
                }

                if (!m_instanceFns.HasSurfaceFunctions() || !m_deviceFns.HasSwapChainFunctions())
                {
                    return nullptr;
                }
                VkSurfaceKHR surface = VK_NULL_HANDLE;

#ifdef _WIN32
                VkWin32SurfaceCreateInfoKHR surfaceInfo = {};
                surfaceInfo.sType = VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR;
                surfaceInfo.hwnd = static_cast<HWND>(desc.windowHandle);
                surfaceInfo.hinstance = GetModuleHandle(nullptr);
                const auto createSurface = m_instanceFns.CreateWin32SurfaceKHR;
                if (!createSurface || createSurface(m_instance, &surfaceInfo, nullptr, &surface) != VK_SUCCESS)
                {
                    return nullptr;
                }
#elif defined(SPARK_SDL2_AVAILABLE)
                // On Linux/macOS the RHISwapChainDesc::windowHandle is the
                // SDL_Window* owned by SparkEngine's SDL2 runtime. Let SDL2
                // build the platform-specific surface (xlib/xcb/wayland/metal)
                // for us — this is the only supported path on these platforms.
                SDL_Window* sdlWindow = static_cast<SDL_Window*>(desc.windowHandle);
                if (!SDL_Vulkan_CreateSurface(sdlWindow, m_instance, &surface))
                {
                    SPARK_LOG_ERROR(Spark::LogCategory::Graphics,
                                    "VulkanDevice::CreateSwapChain: SDL_Vulkan_CreateSurface failed: %s",
                                    SDL_GetError());
                    return nullptr;
                }
#else
                // No surface-creation path compiled in for this platform.
                // Returning null lets RHIBridge fall through to the next
                // available backend (e.g. OpenGL) rather than crashing.
                (void)desc;
                SPARK_LOG_WARN(Spark::LogCategory::Graphics,
                               "VulkanDevice::CreateSwapChain: no platform surface support compiled in");
                return nullptr;
#endif

                auto swapChain =
                    std::make_unique<VulkanSwapChain>(m_instance, m_device, m_physicalDevice, surface, desc,
                                                      m_queueFamilies, m_presentQueue, &m_instanceFns, &m_deviceFns);
                if (!swapChain->IsValid())
                {
                    return nullptr;
                }
                return swapChain;
            }

            std::unique_ptr<IRHIBuffer> VulkanDevice::CreateBuffer(const RHIBufferDesc& desc)
            {
                if (m_device == VK_NULL_HANDLE || desc.size == 0 ||
                    (desc.initialData != nullptr && desc.size > std::numeric_limits<size_t>::max()))
                {
                    return nullptr;
                }

                VkBufferCreateInfo bufferInfo = {};
                bufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
                bufferInfo.size = desc.size;
                bufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

                bufferInfo.usage =
                    static_cast<VkBufferUsageFlags>(TranslateVulkanBufferUsageBits(desc.usage, desc.access));

                VkBuffer buffer;
                if (m_deviceFns.CreateBuffer(m_device, &bufferInfo, nullptr, &buffer) != VK_SUCCESS)
                {
                    return nullptr;
                }

                VkMemoryRequirements memRequirements;
                m_deviceFns.GetBufferMemoryRequirements(m_device, buffer, &memRequirements);

                // ReadBack buffers are read by the CPU, so they need host-visible memory too (they used to be
                // device-local, which made MapBuffer on them invalid).
                VkMemoryPropertyFlags memProperties = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
                if (desc.access != RHIBufferAccess::Static)
                {
                    memProperties = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
                }

                VkMemoryAllocateInfo allocInfo = {};
                allocInfo.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
                allocInfo.allocationSize = memRequirements.size;
                allocInfo.memoryTypeIndex = FindMemoryType(memRequirements.memoryTypeBits, memProperties);
                if (allocInfo.memoryTypeIndex == UINT32_MAX)
                {
                    m_deviceFns.DestroyBuffer(m_device, buffer, nullptr);
                    return nullptr;
                }

                VkDeviceMemory memory;
                if (m_deviceFns.AllocateMemory(m_device, &allocInfo, nullptr, &memory) != VK_SUCCESS)
                {
                    m_deviceFns.DestroyBuffer(m_device, buffer, nullptr);
                    return nullptr;
                }

                m_deviceFns.BindBufferMemory(m_device, buffer, memory, 0);

                // Upload initial data
                if (desc.initialData)
                {
                    if (memProperties & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT)
                    {
                        // Direct map for host-visible memory
                        void* mapped = nullptr;
                        if (m_deviceFns.MapMemory(m_device, memory, 0, desc.size, 0, &mapped) != VK_SUCCESS || !mapped)
                        {
                            SPARK_LOG_ERROR(Spark::LogCategory::Graphics,
                                            "VulkanDevice::CreateBuffer: vkMapMemory failed for initial data upload");
                            m_deviceFns.FreeMemory(m_device, memory, nullptr);
                            m_deviceFns.DestroyBuffer(m_device, buffer, nullptr);
                            return nullptr;
                        }
                        memcpy(mapped, desc.initialData, desc.size);
                        m_deviceFns.UnmapMemory(m_device, memory);
                    }
                    else if (!UploadViaStaging(buffer, desc.initialData, desc.size, 0))
                    {
                        m_deviceFns.FreeMemory(m_device, memory, nullptr);
                        m_deviceFns.DestroyBuffer(m_device, buffer, nullptr);
                        return nullptr;
                    }
                }

                return std::make_unique<VulkanBuffer>(desc, buffer, memory, m_device, m_deviceFns, m_deletionQueue);
            }

            std::unique_ptr<IRHITexture> VulkanDevice::CreateTexture(const RHITextureDesc& desc)
            {
                if (m_device == VK_NULL_HANDLE)
                {
                    return nullptr;
                }

                VkImageCreateInfo imageInfo = {};
                imageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
                const bool is3D = desc.type == RHITextureType::Texture3D;
                if (is3D && desc.arraySize != 1)
                {
                    return nullptr;
                }
                imageInfo.imageType = is3D ? VK_IMAGE_TYPE_3D : VK_IMAGE_TYPE_2D;
                imageInfo.format = ConvertFormat(desc.format);
                imageInfo.extent = {desc.width, desc.height, desc.depth};
                imageInfo.mipLevels = desc.mipLevels;
                imageInfo.arrayLayers = is3D ? 1u : desc.arraySize;
                imageInfo.samples = static_cast<VkSampleCountFlagBits>(std::max(1u, desc.sampleCount));
                imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
                imageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
                imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

                if (desc.usage & RHITextureUsage::ShaderResource)
                {
                    imageInfo.usage |= VK_IMAGE_USAGE_SAMPLED_BIT;
                }
                if (desc.usage & RHITextureUsage::RenderTarget)
                {
                    imageInfo.usage |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
                }
                if (desc.usage & RHITextureUsage::DepthStencil)
                {
                    imageInfo.usage |= VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
                }
                if (desc.usage & RHITextureUsage::UnorderedAccess)
                {
                    imageInfo.usage |= VK_IMAGE_USAGE_STORAGE_BIT;
                }
                // Every texture can be cleared/uploaded (TRANSFER_DST). Render targets and TransferSrc textures
                // can also be copy/readback sources; TransferSrc used to be ignored, so CopyTexture and readback
                // from any texture violated the image's usage.
                imageInfo.usage |= VK_IMAGE_USAGE_TRANSFER_DST_BIT;
                if ((desc.usage & RHITextureUsage::TransferSrc) || (desc.usage & RHITextureUsage::RenderTarget) ||
                    (desc.usage & RHITextureUsage::DepthStencil))
                {
                    imageInfo.usage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
                }

                VkImage image;
                if (m_deviceFns.CreateImage(m_device, &imageInfo, nullptr, &image) != VK_SUCCESS)
                {
                    return nullptr;
                }

                VkMemoryRequirements memReqs;
                m_deviceFns.GetImageMemoryRequirements(m_device, image, &memReqs);

                VkMemoryAllocateInfo allocInfo = {};
                allocInfo.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
                allocInfo.allocationSize = memReqs.size;
                allocInfo.memoryTypeIndex = FindMemoryType(memReqs.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
                if (allocInfo.memoryTypeIndex == UINT32_MAX)
                {
                    m_deviceFns.DestroyImage(m_device, image, nullptr);
                    return nullptr;
                }

                VkDeviceMemory memory;
                if (m_deviceFns.AllocateMemory(m_device, &allocInfo, nullptr, &memory) != VK_SUCCESS)
                {
                    m_deviceFns.DestroyImage(m_device, image, nullptr);
                    return nullptr;
                }

                m_deviceFns.BindImageMemory(m_device, image, memory, 0);

                // Create image view
                VkImageViewCreateInfo viewInfo = {};
                viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
                viewInfo.image = image;
                viewInfo.viewType = is3D ? VK_IMAGE_VIEW_TYPE_3D
                                         : (desc.arraySize > 1 ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D);
                viewInfo.format = ConvertFormat(desc.format);
                viewInfo.subresourceRange.baseMipLevel = 0;
                viewInfo.subresourceRange.levelCount = desc.mipLevels;
                viewInfo.subresourceRange.baseArrayLayer = 0;
                viewInfo.subresourceRange.layerCount = imageInfo.arrayLayers;

                if (desc.usage & RHITextureUsage::DepthStencil)
                {
                    viewInfo.subresourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
                }
                else
                {
                    viewInfo.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
                }

                VkImageView imageView;
                if (m_deviceFns.CreateImageView(m_device, &viewInfo, nullptr, &imageView) != VK_SUCCESS)
                {
                    m_deviceFns.DestroyImage(m_device, image, nullptr);
                    m_deviceFns.FreeMemory(m_device, memory, nullptr);
                    return nullptr;
                }

                return std::make_unique<VulkanTexture>(desc, image, memory, imageView, m_device, m_deviceFns, true,
                                                       m_deletionQueue);
            }

            std::unique_ptr<IRHITexture> VulkanDevice::WrapNativeTexture(void* nativeHandle, const RHITextureDesc& desc)
            {
                if (!nativeHandle)
                {
                    return nullptr;
                }
                // Wrap an externally-owned VkImage — caller manages lifetime
                auto image = static_cast<VkImage>(nativeHandle);
                return std::make_unique<VulkanTexture>(desc, image, VK_NULL_HANDLE, VK_NULL_HANDLE, m_device,
                                                       m_deviceFns, false);
            }

            std::unique_ptr<IRHIShader> VulkanDevice::CreateShader(const RHIShaderDesc& desc)
            {
                std::vector<uint8_t> spirvCode;

                if (m_device == VK_NULL_HANDLE)
                {
                    return nullptr;
                }

                if (desc.language == ShaderLanguage::SPIRV && desc.bytecode && desc.bytecodeSize > 0)
                {
                    // vkCreateShaderModule requires a word-aligned module that starts with the SPIR-V magic
                    // number; anything else is undefined behavior in the driver. Reject it here instead —
                    // mislabeled DXBC/DXIL or a truncated file are the usual culprits.
                    constexpr uint32_t kSpirvMagic = 0x07230203u;
                    constexpr size_t kSpirvHeaderBytes = 5 * sizeof(uint32_t);
                    uint32_t magic = 0;
                    if (desc.bytecodeSize >= sizeof(magic))
                    {
                        memcpy(&magic, desc.bytecode, sizeof(magic));
                    }
                    if (desc.bytecodeSize % sizeof(uint32_t) != 0 || desc.bytecodeSize <= kSpirvHeaderBytes ||
                        magic != kSpirvMagic)
                    {
                        SPARK_LOG_ERROR(Spark::LogCategory::Graphics,
                                        "VulkanDevice::CreateShader: '%s' is not a SPIR-V module (%zu bytes, magic "
                                        "0x%08x)",
                                        desc.debugName.c_str(), desc.bytecodeSize, magic);
                        return nullptr;
                    }
                    spirvCode.resize(desc.bytecodeSize);
                    memcpy(spirvCode.data(), desc.bytecode, desc.bytecodeSize);
                }
                else
                {
                    // No runtime GLSL/HLSL -> SPIR-V compiler is linked; callers must supply SPIR-V.
                    SPARK_LOG_ERROR(Spark::LogCategory::Graphics,
                                    "VulkanDevice::CreateShader: '%s' is not precompiled SPIR-V; no runtime "
                                    "compiler is integrated",
                                    desc.debugName.c_str());
                    return nullptr;
                }

                VkShaderModuleCreateInfo createInfo = {};
                createInfo.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
                createInfo.codeSize = spirvCode.size();
                createInfo.pCode = reinterpret_cast<const uint32_t*>(spirvCode.data());

                VkShaderModule module;
                if (m_deviceFns.CreateShaderModule(m_device, &createInfo, nullptr, &module) != VK_SUCCESS)
                {
                    return nullptr;
                }

                return std::make_unique<VulkanShader>(desc, module, m_device, m_deviceFns, std::move(spirvCode));
            }

            std::unique_ptr<IRHISampler> VulkanDevice::CreateSampler(const RHISamplerDesc& desc)
            {
                VkSamplerCreateInfo samplerInfo = {};
                samplerInfo.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
                samplerInfo.magFilter = ConvertFilter(desc.magFilter);
                samplerInfo.minFilter = ConvertFilter(desc.minFilter);
                samplerInfo.mipmapMode = (desc.mipFilter == RHIFilterMode::Linear) ? VK_SAMPLER_MIPMAP_MODE_LINEAR
                                                                                   : VK_SAMPLER_MIPMAP_MODE_NEAREST;
                samplerInfo.addressModeU = ConvertAddressMode(desc.addressU);
                samplerInfo.addressModeV = ConvertAddressMode(desc.addressV);
                samplerInfo.addressModeW = ConvertAddressMode(desc.addressW);
                samplerInfo.mipLodBias = desc.mipLodBias;
                samplerInfo.anisotropyEnable = (desc.maxAnisotropy > 1) ? VK_TRUE : VK_FALSE;
                samplerInfo.maxAnisotropy = static_cast<float>(desc.maxAnisotropy);
                samplerInfo.compareEnable = (desc.compareOp != RHICompareOp::Never) ? VK_TRUE : VK_FALSE;
                samplerInfo.compareOp = ConvertCompareOp(desc.compareOp);
                samplerInfo.minLod = desc.minLod;
                samplerInfo.maxLod = desc.maxLod;
                samplerInfo.borderColor = ConvertBorderColor(desc.borderColor);

                VkSampler sampler;
                if (m_deviceFns.CreateSampler(m_device, &samplerInfo, nullptr, &sampler) != VK_SUCCESS)
                {
                    return nullptr;
                }

                return std::make_unique<VulkanSampler>(desc, sampler, m_device, m_deviceFns, m_deletionQueue);
            }

            std::unique_ptr<IRHIPipelineState> VulkanDevice::CreatePipelineState(const RHIPipelineStateDesc& desc,
                                                                                 IRHIShader* vertexShader,
                                                                                 IRHIShader* pixelShader)
            {
                auto* vkVS = static_cast<VulkanShader*>(vertexShader);
                auto* vkPS = static_cast<VulkanShader*>(pixelShader);
                if (m_device == VK_NULL_HANDLE || !vkVS || !vkPS ||
                    !IsValidVertexInput(desc, m_capabilities.maxVertexAttributes, m_maxVertexBindings,
                                        m_maxAttributeOffset, m_maxVertexStride))
                {
                    return nullptr;
                }

                // Shader stages
                VkPipelineShaderStageCreateInfo shaderStages[2] = {};
                shaderStages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
                shaderStages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
                shaderStages[0].module = vkVS->GetVkModule();
                shaderStages[0].pName = vkVS->GetEntryPoint().c_str();

                shaderStages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
                shaderStages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
                shaderStages[1].module = vkPS->GetVkModule();
                shaderStages[1].pName = vkPS->GetEntryPoint().c_str();

                // Vertex input
                std::vector<VkVertexInputBindingDescription> bindings;
                std::vector<VkVertexInputAttributeDescription> attributes;

                for (size_t i = 0; i < desc.inputLayout.elements.size(); ++i)
                {
                    const auto& elem = desc.inputLayout.elements[i];
                    VkVertexInputAttributeDescription attr = {};
                    attr.location = static_cast<uint32_t>(i);
                    attr.binding = elem.inputSlot;
                    attr.format = ConvertVertexFormat(elem.format);
                    attr.offset = elem.byteOffset;
                    attributes.push_back(attr);
                }

                // Compute per-binding strides from actual element offsets and sizes
                std::unordered_map<uint32_t, uint32_t> bindingStrides;
                for (const auto& elem : desc.inputLayout.elements)
                {
                    uint32_t elemSize = Spark::RHI::GetVertexFormatSize(elem.format);
                    uint32_t elemEnd = elem.byteOffset + elemSize;
                    auto it = bindingStrides.find(elem.inputSlot);
                    if (it == bindingStrides.end() || elemEnd > it->second)
                    {
                        bindingStrides[elem.inputSlot] = elemEnd;
                    }
                }

                for (const auto& [slot, stride] : bindingStrides)
                {
                    VkVertexInputBindingDescription binding = {};
                    binding.binding = slot;
                    binding.stride = stride;
                    // Check if any element in this slot is per-instance
                    bool perInstance = false;
                    for (const auto& elem : desc.inputLayout.elements)
                    {
                        if (elem.inputSlot == slot && elem.perInstance)
                        {
                            perInstance = true;
                            break;
                        }
                    }
                    binding.inputRate = perInstance ? VK_VERTEX_INPUT_RATE_INSTANCE : VK_VERTEX_INPUT_RATE_VERTEX;
                    bindings.push_back(binding);
                }

                VkPipelineVertexInputStateCreateInfo vertexInputInfo = {};
                vertexInputInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
                vertexInputInfo.vertexBindingDescriptionCount = static_cast<uint32_t>(bindings.size());
                vertexInputInfo.pVertexBindingDescriptions = bindings.data();
                vertexInputInfo.vertexAttributeDescriptionCount = static_cast<uint32_t>(attributes.size());
                vertexInputInfo.pVertexAttributeDescriptions = attributes.data();

                // Input assembly
                VkPipelineInputAssemblyStateCreateInfo inputAssembly = {};
                inputAssembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
                inputAssembly.topology = ConvertTopology(desc.topology);
                inputAssembly.primitiveRestartEnable = VK_FALSE;

                // Dynamic state
                VkDynamicState dynamicStates[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};

                VkPipelineDynamicStateCreateInfo dynamicState = {};
                dynamicState.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
                dynamicState.dynamicStateCount = 2;
                dynamicState.pDynamicStates = dynamicStates;

                VkPipelineViewportStateCreateInfo viewportState = {};
                viewportState.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
                viewportState.viewportCount = 1;
                viewportState.scissorCount = 1;

                // Rasterizer
                VkPipelineRasterizationStateCreateInfo rasterizer = {};
                rasterizer.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
                rasterizer.depthClampEnable = VK_FALSE;
                rasterizer.rasterizerDiscardEnable = VK_FALSE;
                rasterizer.polygonMode =
                    (desc.rasterizer.fillMode == RHIFillMode::Wireframe) ? VK_POLYGON_MODE_LINE : VK_POLYGON_MODE_FILL;
                rasterizer.cullMode = (desc.rasterizer.cullMode == RHICullMode::None)    ? VK_CULL_MODE_NONE
                                      : (desc.rasterizer.cullMode == RHICullMode::Front) ? VK_CULL_MODE_FRONT_BIT
                                                                                         : VK_CULL_MODE_BACK_BIT;
                rasterizer.frontFace =
                    desc.rasterizer.frontCounterClockwise ? VK_FRONT_FACE_COUNTER_CLOCKWISE : VK_FRONT_FACE_CLOCKWISE;
                rasterizer.depthBiasEnable = (desc.rasterizer.depthBias != 0) ? VK_TRUE : VK_FALSE;
                rasterizer.lineWidth = 1.0f;

                // Multisampling
                VkPipelineMultisampleStateCreateInfo multisampling = {};
                multisampling.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
                multisampling.sampleShadingEnable = VK_FALSE;
                multisampling.rasterizationSamples = static_cast<VkSampleCountFlagBits>(std::max(1u, desc.sampleCount));

                // Depth stencil
                VkPipelineDepthStencilStateCreateInfo depthStencil = {};
                depthStencil.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
                depthStencil.depthTestEnable = desc.depthStencil.depthEnable ? VK_TRUE : VK_FALSE;
                depthStencil.depthWriteEnable = desc.depthStencil.depthWrite ? VK_TRUE : VK_FALSE;
                depthStencil.depthCompareOp = ConvertCompareOp(desc.depthStencil.depthFunc);
                depthStencil.stencilTestEnable = desc.depthStencil.stencilEnable ? VK_TRUE : VK_FALSE;

                // Color blending
                const uint32_t renderTargetCount = std::min(desc.numRenderTargets, 8u);
                std::vector<VkPipelineColorBlendAttachmentState> colorBlendAttachments(renderTargetCount);
                for (uint32_t i = 0; i < renderTargetCount; ++i)
                {
                    colorBlendAttachments[i].blendEnable = desc.blend.renderTargets[i].blendEnable ? VK_TRUE : VK_FALSE;
                    colorBlendAttachments[i].srcColorBlendFactor =
                        ConvertBlendFactor(desc.blend.renderTargets[i].srcBlend);
                    colorBlendAttachments[i].dstColorBlendFactor =
                        ConvertBlendFactor(desc.blend.renderTargets[i].dstBlend);
                    colorBlendAttachments[i].colorBlendOp = ConvertBlendOp(desc.blend.renderTargets[i].blendOp);
                    colorBlendAttachments[i].srcAlphaBlendFactor =
                        ConvertBlendFactor(desc.blend.renderTargets[i].srcBlendAlpha);
                    colorBlendAttachments[i].dstAlphaBlendFactor =
                        ConvertBlendFactor(desc.blend.renderTargets[i].dstBlendAlpha);
                    colorBlendAttachments[i].alphaBlendOp = ConvertBlendOp(desc.blend.renderTargets[i].blendOpAlpha);
                    colorBlendAttachments[i].colorWriteMask = desc.blend.renderTargets[i].writeMask;
                }

                VkPipelineColorBlendStateCreateInfo colorBlending = {};
                colorBlending.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
                colorBlending.attachmentCount = static_cast<uint32_t>(colorBlendAttachments.size());
                colorBlending.pAttachments = colorBlendAttachments.data();

                // Use the default pipeline layout with descriptor set bindings
                VkPipelineLayout pipelineLayout = m_defaultPipelineLayout;
                // We share the default layout - pipelines using it must not destroy it.
                // Create a per-pipeline copy for safety.
                VkPipelineLayoutCreateInfo pipelineLayoutInfo = {};
                pipelineLayoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
                pipelineLayoutInfo.setLayoutCount = 1;
                pipelineLayoutInfo.pSetLayouts = &m_bindingLayout;

                if (m_deviceFns.CreatePipelineLayout(m_device, &pipelineLayoutInfo, nullptr, &pipelineLayout) !=
                    VK_SUCCESS)
                {
                    return nullptr;
                }

                // Dynamic rendering format info (Vulkan 1.3)
                std::vector<VkFormat> colorFormats;
                for (uint32_t i = 0; i < renderTargetCount; ++i)
                {
                    colorFormats.push_back(ConvertFormat(desc.renderTargetFormats[i]));
                }

                VkPipelineRenderingCreateInfo renderingInfo = {};
                renderingInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
                renderingInfo.colorAttachmentCount = static_cast<uint32_t>(colorFormats.size());
                renderingInfo.pColorAttachmentFormats = colorFormats.data();
                renderingInfo.depthAttachmentFormat = ConvertFormat(desc.depthStencilFormat);
                // Combined depth/stencil formats must be declared for the stencil attachment as well, matching
                // what VulkanCommandList binds at vkCmdBeginRendering.
                if (HasStencilComponent(desc.depthStencilFormat))
                {
                    renderingInfo.stencilAttachmentFormat = renderingInfo.depthAttachmentFormat;
                }

                // Create pipeline
                VkGraphicsPipelineCreateInfo pipelineInfo = {};
                pipelineInfo.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
                pipelineInfo.pNext = &renderingInfo;
                pipelineInfo.stageCount = 2;
                pipelineInfo.pStages = shaderStages;
                pipelineInfo.pVertexInputState = &vertexInputInfo;
                pipelineInfo.pInputAssemblyState = &inputAssembly;
                pipelineInfo.pViewportState = &viewportState;
                pipelineInfo.pRasterizationState = &rasterizer;
                pipelineInfo.pMultisampleState = &multisampling;
                pipelineInfo.pDepthStencilState = &depthStencil;
                pipelineInfo.pColorBlendState = &colorBlending;
                pipelineInfo.pDynamicState = &dynamicState;
                pipelineInfo.layout = pipelineLayout;
                pipelineInfo.renderPass = VK_NULL_HANDLE; // Using dynamic rendering

                VkPipeline pipeline;
                if (m_deviceFns.CreateGraphicsPipelines(m_device, m_pipelineCache, 1, &pipelineInfo, nullptr,
                                                        &pipeline) != VK_SUCCESS)
                {
                    m_deviceFns.DestroyPipelineLayout(m_device, pipelineLayout, nullptr);
                    return nullptr;
                }

                auto normalizedDesc = desc;
                normalizedDesc.numRenderTargets = renderTargetCount;
                return std::make_unique<VulkanPipelineState>(normalizedDesc, pipeline, pipelineLayout, m_device,
                                                             m_deviceFns, m_deletionQueue,
                                                             vkVS->GetBindingMask() | vkPS->GetBindingMask());
            }


            void* VulkanDevice::MapBuffer(IRHIBuffer* buffer)
            {
                auto* vkBuf = dynamic_cast<VulkanBuffer*>(buffer);
                if (m_device == VK_NULL_HANDLE || !vkBuf || !vkBuf->IsValid() ||
                    vkBuf->GetVkMemory() == VK_NULL_HANDLE || !vkBuf->IsHostVisible() || vkBuf->GetSize() == 0 ||
                    vkBuf->GetSize() > std::numeric_limits<size_t>::max())
                {
                    // Mapping device-local memory is invalid; Static buffers are written with UpdateBuffer.
                    SPARK_LOG_ERROR(Spark::LogCategory::Graphics,
                                    "VulkanDevice::MapBuffer: buffer is not host-visible (Static access)");
                    return nullptr;
                }
                if (vkBuf->GetMappedPtr())
                {
                    return vkBuf->GetMappedPtr();
                }
                void* mapped = nullptr;
                if (m_deviceFns.MapMemory(m_device, vkBuf->GetVkMemory(), 0, vkBuf->GetSize(), 0, &mapped) !=
                        VK_SUCCESS ||
                    !mapped)
                {
                    SPARK_LOG_ERROR(Spark::LogCategory::Graphics, "VulkanDevice::MapBuffer: vkMapMemory failed");
                    vkBuf->SetMappedPtr(nullptr);
                    return nullptr;
                }
                vkBuf->SetMappedPtr(mapped);
                return mapped;
            }

            void VulkanDevice::UnmapBuffer(IRHIBuffer* buffer)
            {
                auto* vkBuf = dynamic_cast<VulkanBuffer*>(buffer);
                if (!vkBuf || !vkBuf->GetMappedPtr())
                {
                    return;
                }
                m_deviceFns.UnmapMemory(m_device, vkBuf->GetVkMemory());
                vkBuf->SetMappedPtr(nullptr);
            }

            void VulkanDevice::UpdateBuffer(IRHIBuffer* buffer, const void* data, size_t size, size_t offset)
            {
                auto* vkBuf = dynamic_cast<VulkanBuffer*>(buffer);
                if (m_device == VK_NULL_HANDLE || !vkBuf || !vkBuf->IsValid() ||
                    !Validation::ValidUpdate(vkBuf->GetSize(), offset, size, data))
                {
                    return;
                }
                if (!vkBuf->IsHostVisible())
                {
                    UploadViaStaging(vkBuf->GetVkBuffer(), data, size, offset);
                    return;
                }
                const bool alreadyMapped = vkBuf->GetMappedPtr() != nullptr;
                void* mapped = MapBuffer(buffer);
                if (mapped)
                {
                    memcpy(static_cast<uint8_t*>(mapped) + offset, data, size);
                    if (!alreadyMapped)
                    {
                        UnmapBuffer(buffer);
                    }
                }
            }

            void VulkanDevice::UpdateTexture(IRHITexture* texture, const void* data, uint32_t mipLevel,
                                             uint32_t arraySlice)
            {
                if (!texture || !data)
                {
                    return;
                }

                auto* vkTex = static_cast<VulkanTexture*>(texture);
                const bool is3D = vkTex->GetDesc().type == RHITextureType::Texture3D;
                const bool fullVolume = is3D && arraySlice == ALL_DEPTH_SLICES;
                if (fullVolume)
                {
                    arraySlice = 0;
                }
                const auto layout = GetTextureUploadLayout(vkTex->GetDesc(), mipLevel);
                if (!layout.rows || vkTex->GetDesc().sampleCount != 1 ||
                    arraySlice >= (is3D ? std::max(1u, vkTex->GetDepth() >> mipLevel) : vkTex->GetDesc().arraySize))
                {
                    return;
                }
                // Calculate size based on format (simplified - only common formats are supported here)
                uint32_t bytesPerPixel = 0;
                VkFormat fmt = ConvertFormat(vkTex->GetFormat());
                if (fmt == VK_FORMAT_R8_UNORM)
                {
                    bytesPerPixel = 1;
                }
                else if (fmt == VK_FORMAT_R8G8_UNORM)
                {
                    bytesPerPixel = 2;
                }
                else if (fmt == VK_FORMAT_R8G8B8A8_UNORM || fmt == VK_FORMAT_R8G8B8A8_SRGB ||
                         fmt == VK_FORMAT_B8G8R8A8_UNORM || fmt == VK_FORMAT_B8G8R8A8_SRGB)
                {
                    bytesPerPixel = 4;
                }
                else if (fmt == VK_FORMAT_R16G16B16A16_SFLOAT)
                {
                    bytesPerPixel = 8;
                }
                else if (fmt == VK_FORMAT_R32G32B32A32_SFLOAT)
                {
                    bytesPerPixel = 16;
                }
                else if (fmt == VK_FORMAT_R32_SFLOAT || fmt == VK_FORMAT_R32_UINT || fmt == VK_FORMAT_R32_SINT)
                {
                    bytesPerPixel = 4;
                }
                else if (fmt == VK_FORMAT_R16_SFLOAT)
                {
                    bytesPerPixel = 2;
                }
                else
                {
                    SPARK_LOG_ERROR(Spark::LogCategory::Graphics,
                                    "VulkanDevice::UpdateTexture: unsupported format (VkFormat=%d) — cannot compute "
                                    "upload size safely",
                                    static_cast<int>(fmt));
                    return;
                }

                const uint32_t planes = fullVolume ? std::max(1u, vkTex->GetDepth() >> mipLevel) : 1u;
                const VkDeviceSize imageSize = layout.ByteSize(planes);
                if (!imageSize || imageSize > SIZE_MAX || layout.rowBytes != uint64_t{layout.width} * bytesPerPixel)
                {
                    return;
                }

                VkBuffer stagingBuffer = VK_NULL_HANDLE;
                VkDeviceMemory stagingMemory = VK_NULL_HANDLE;
                if (!CreateHostBuffer(imageSize, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, stagingBuffer, stagingMemory))
                {
                    return;
                }

                void* mapped = nullptr;
                if (m_deviceFns.MapMemory(m_device, stagingMemory, 0, imageSize, 0, &mapped) == VK_SUCCESS && mapped)
                {
                    memcpy(mapped, data, static_cast<size_t>(imageSize));
                    m_deviceFns.UnmapMemory(m_device, stagingMemory);

                    // Barriers come from the tracked layout with matching access masks; the old hand-written
                    // barrier assumed nothing was writing the image (srcAccess 0) and covered a single mip
                    // while marking the whole texture SHADER_READ_ONLY.
                    SubmitOneShot(
                        [&](VkCommandBuffer cmd)
                        {
                            VulkanCommandList::RecordTextureTransition(m_deviceFns, cmd, vkTex,
                                                                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
                            VkBufferImageCopy region = {};
                            region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
                            region.imageSubresource.mipLevel = mipLevel;
                            region.imageSubresource.baseArrayLayer = is3D ? 0u : arraySlice;
                            region.imageSubresource.layerCount = 1;
                            region.imageOffset.z = is3D ? static_cast<int32_t>(arraySlice) : 0;
                            region.imageExtent = {layout.width, layout.height, planes};
                            m_deviceFns.CmdCopyBufferToImage(cmd, stagingBuffer, vkTex->GetVkImage(),
                                                             VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
                            VulkanCommandList::RecordTextureTransition(m_deviceFns, cmd, vkTex,
                                                                       VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
                        });
                }
                else
                {
                    SPARK_LOG_ERROR(Spark::LogCategory::Graphics,
                                    "VulkanDevice::UpdateTexture: vkMapMemory failed on staging buffer");
                }

                m_deviceFns.DestroyBuffer(m_device, stagingBuffer, nullptr);
                m_deviceFns.FreeMemory(m_device, stagingMemory, nullptr);
            }

            bool VulkanDevice::CreateHostBuffer(VkDeviceSize size, VkBufferUsageFlags usage, VkBuffer& buffer,
                                                VkDeviceMemory& memory)
            {
                VkBufferCreateInfo bufInfo = {};
                bufInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
                bufInfo.size = size;
                bufInfo.usage = usage;
                bufInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
                if (m_deviceFns.CreateBuffer(m_device, &bufInfo, nullptr, &buffer) != VK_SUCCESS)
                {
                    return false;
                }

                VkMemoryRequirements memReqs;
                m_deviceFns.GetBufferMemoryRequirements(m_device, buffer, &memReqs);
                VkMemoryAllocateInfo allocInfo = {};
                allocInfo.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
                allocInfo.allocationSize = memReqs.size;
                allocInfo.memoryTypeIndex = FindMemoryType(
                    memReqs.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
                if (allocInfo.memoryTypeIndex == UINT32_MAX)
                {
                    m_deviceFns.DestroyBuffer(m_device, buffer, nullptr);
                    buffer = VK_NULL_HANDLE;
                    return false;
                }
                if (m_deviceFns.AllocateMemory(m_device, &allocInfo, nullptr, &memory) != VK_SUCCESS)
                {
                    m_deviceFns.DestroyBuffer(m_device, buffer, nullptr);
                    buffer = VK_NULL_HANDLE;
                    return false;
                }
                m_deviceFns.BindBufferMemory(m_device, buffer, memory, 0);
                return true;
            }

            bool VulkanDevice::SubmitOneShot(const std::function<void(VkCommandBuffer)>& record)
            {
                VkCommandBufferAllocateInfo cmdAllocInfo = {};
                cmdAllocInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
                cmdAllocInfo.commandPool = m_commandPool;
                cmdAllocInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
                cmdAllocInfo.commandBufferCount = 1;

                VkCommandBuffer cmd = VK_NULL_HANDLE;
                if (m_deviceFns.AllocateCommandBuffers(m_device, &cmdAllocInfo, &cmd) != VK_SUCCESS)
                {
                    SPARK_LOG_ERROR(Spark::LogCategory::Graphics,
                                    "VulkanDevice::SubmitOneShot: vkAllocateCommandBuffers failed");
                    return false;
                }

                VkCommandBufferBeginInfo beginInfo = {};
                beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
                beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
                m_deviceFns.BeginCommandBuffer(cmd, &beginInfo);
                record(cmd);
                m_deviceFns.EndCommandBuffer(cmd);

                VkSubmitInfo submitInfo = {};
                submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
                submitInfo.commandBufferCount = 1;
                submitInfo.pCommandBuffers = &cmd;

                m_deviceFns.ResetFences(m_device, 1, &m_uploadFence);
                m_deviceFns.QueueSubmit(m_graphicsQueue, 1, &submitInfo, m_uploadFence);
                // Bounded wait (10s) — avoid indefinite block on a hung/lost GPU
                constexpr uint64_t kOneShotTimeoutNs = 10ull * 1000ull * 1000ull * 1000ull;
                const bool completed =
                    m_deviceFns.WaitForFences(m_device, 1, &m_uploadFence, VK_TRUE, kOneShotTimeoutNs) == VK_SUCCESS;
                if (!completed)
                {
                    // Freeing a still-pending buffer is invalid; wait the queue out before releasing it.
                    SPARK_LOG_ERROR(Spark::LogCategory::Graphics, "VulkanDevice::SubmitOneShot: timed out (10s)");
                    m_deviceFns.QueueWaitIdle(m_graphicsQueue);
                }
                m_deviceFns.FreeCommandBuffers(m_device, m_commandPool, 1, &cmd);
                return completed;
            }

            bool VulkanDevice::UploadViaStaging(VkBuffer destination, const void* data, VkDeviceSize size,
                                                VkDeviceSize offset)
            {
                if (destination == VK_NULL_HANDLE || data == nullptr || size == 0 ||
                    size > std::numeric_limits<size_t>::max() || offset > UINT64_MAX - size)
                {
                    return false;
                }
                VkBuffer stagingBuffer = VK_NULL_HANDLE;
                VkDeviceMemory stagingMemory = VK_NULL_HANDLE;
                if (!CreateHostBuffer(size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, stagingBuffer, stagingMemory))
                {
                    return false;
                }

                bool uploaded = false;
                void* mapped = nullptr;
                if (m_deviceFns.MapMemory(m_device, stagingMemory, 0, size, 0, &mapped) == VK_SUCCESS && mapped)
                {
                    memcpy(mapped, data, static_cast<size_t>(size));
                    m_deviceFns.UnmapMemory(m_device, stagingMemory);
                    uploaded = SubmitOneShot(
                        [&](VkCommandBuffer cmd)
                        {
                            VkBufferCopy copyRegion = {};
                            copyRegion.dstOffset = offset;
                            copyRegion.size = size;
                            m_deviceFns.CmdCopyBuffer(cmd, stagingBuffer, destination, 1, &copyRegion);
                        });
                }
                else
                {
                    SPARK_LOG_ERROR(Spark::LogCategory::Graphics,
                                    "VulkanDevice::UploadViaStaging: vkMapMemory failed on staging buffer");
                }

                m_deviceFns.DestroyBuffer(m_device, stagingBuffer, nullptr);
                m_deviceFns.FreeMemory(m_device, stagingMemory, nullptr);
                return uploaded;
            }

            std::vector<uint8_t> VulkanDevice::ReadbackTexture(IRHITexture* texture)
            {
                auto* vkTex = static_cast<VulkanTexture*>(texture);
                if (m_device == VK_NULL_HANDLE || !vkTex || !vkTex->GetVkImage())
                {
                    return {};
                }

                const PixelFormat format = vkTex->GetFormat();
                const uint32_t bytesPerPixel = GetFormatSize(format);
                if (bytesPerPixel == 0 || IsDepthStencilFormat(format) || IsCompressedFormat(format))
                {
                    return {};
                }

                const VkDeviceSize byteSize =
                    static_cast<VkDeviceSize>(vkTex->GetWidth()) * vkTex->GetHeight() * bytesPerPixel;
                VkBuffer readbackBuffer = VK_NULL_HANDLE;
                VkDeviceMemory readbackMemory = VK_NULL_HANDLE;
                if (!CreateHostBuffer(byteSize, VK_BUFFER_USAGE_TRANSFER_DST_BIT, readbackBuffer, readbackMemory))
                {
                    return {};
                }

                // Pending immediate-list work may still be writing the texture.
                m_deviceFns.QueueWaitIdle(m_graphicsQueue);

                std::vector<uint8_t> pixels;
                const bool copied = SubmitOneShot(
                    [&](VkCommandBuffer cmd)
                    {
                        const VkImageLayout restoreLayout = vkTex->GetCurrentLayout();
                        VulkanCommandList::RecordTextureTransition(m_deviceFns, cmd, vkTex,
                                                                   VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
                        VkBufferImageCopy region = {};
                        region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
                        region.imageSubresource.layerCount = 1;
                        region.imageExtent = {vkTex->GetWidth(), vkTex->GetHeight(), 1};
                        m_deviceFns.CmdCopyImageToBuffer(cmd, vkTex->GetVkImage(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                                         readbackBuffer, 1, &region);
                        if (restoreLayout != VK_IMAGE_LAYOUT_UNDEFINED)
                        {
                            VulkanCommandList::RecordTextureTransition(m_deviceFns, cmd, vkTex, restoreLayout);
                        }

                        VkBufferMemoryBarrier hostBarrier = {};
                        hostBarrier.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
                        hostBarrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                        hostBarrier.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
                        hostBarrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                        hostBarrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                        hostBarrier.buffer = readbackBuffer;
                        hostBarrier.size = VK_WHOLE_SIZE;
                        m_deviceFns.CmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                                                       0, 0, nullptr, 1, &hostBarrier, 0, nullptr);
                    });

                void* mapped = nullptr;
                if (copied && m_deviceFns.MapMemory(m_device, readbackMemory, 0, byteSize, 0, &mapped) == VK_SUCCESS &&
                    mapped)
                {
                    pixels.resize(static_cast<size_t>(byteSize));
                    memcpy(pixels.data(), mapped, pixels.size());
                    m_deviceFns.UnmapMemory(m_device, readbackMemory);
                }

                m_deviceFns.DestroyBuffer(m_device, readbackBuffer, nullptr);
                m_deviceFns.FreeMemory(m_device, readbackMemory, nullptr);
                return pixels;
            }

            IRHICommandList* VulkanDevice::GetImmediateCommandList()
            {
                return m_immediateCommandList.get();
            }

            std::unique_ptr<IRHICommandList> VulkanDevice::CreateDeferredCommandList()
            {
                return std::make_unique<VulkanCommandList>(m_device, m_deviceFns, m_commandPool, false, nullptr,
                                                           m_pushDescriptorSupported ? VK_NULL_HANDLE
                                                                                     : m_descriptorPool,
                                                           m_bindingLayout, m_maxViewportWidth, m_maxViewportHeight);
            }

            void VulkanDevice::ExecuteCommandList(IRHICommandList* commandList)
            {
                auto* vkCmd = static_cast<VulkanCommandList*>(commandList);
                if (!vkCmd || !vkCmd->IsExecutable())
                {
                    // Submitting a command buffer in the initial or recording state is invalid.
                    SPARK_LOG_WARN(Spark::LogCategory::Graphics,
                                   "VulkanDevice::ExecuteCommandList: list was not closed with End(); not submitted");
                    return;
                }

                VkSubmitInfo submitInfo = {};
                submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
                submitInfo.commandBufferCount = 1;
                VkCommandBuffer cmd = vkCmd->GetVkCommandBuffer();
                submitInfo.pCommandBuffers = &cmd;

                // The list's own fence lets it block before re-recording or freeing a pending buffer.
                m_deviceFns.QueueSubmit(m_graphicsQueue, 1, &submitInfo, vkCmd->PrepareSubmit());
            }

            void VulkanDevice::BeginFrame()
            {
                ResetStatistics();

                // Wait for this frame's fence before starting new work
                if (!m_frameFences.empty())
                {
                    if (m_deviceFns.WaitForFences(m_device, 1, &m_frameFences[m_currentFrame], VK_TRUE, UINT64_MAX) !=
                        VK_SUCCESS)
                    {
                        return;
                    }
                    m_deletionQueue->ProcessQueue();
                    m_deviceFns.ResetFences(m_device, 1, &m_frameFences[m_currentFrame]);
                }

                // Phase Z Theme 3B: pump the transient allocator each frame.
                m_transientBuffers.BeginFrame(this);
            }

            void VulkanDevice::EndFrame()
            {
                // Phase Z Theme 3B: release the frame's transient mapping
                // before submitting the frame's command list.
                m_transientBuffers.EndFrame(this);

                // Submit the immediate command list only if something was recorded this frame; submitting a
                // never-begun or still-recording buffer is invalid (it used to happen every idle frame).
                auto* cmdList = static_cast<VulkanCommandList*>(GetImmediateCommandList());
                cmdList->End();
                if (cmdList->IsExecutable())
                {
                    ExecuteCommandList(cmdList);
                }

                // The frame fence must be signaled every frame or the next BeginFrame on this slot blocks
                // forever. An empty batch signals it once all earlier submissions on the queue complete.
                if (!m_frameFences.empty())
                {
                    if (m_deviceFns.QueueSubmit(m_graphicsQueue, 0, nullptr, m_frameFences[m_currentFrame]) ==
                        VK_SUCCESS)
                    {
                        m_currentFrame = (m_currentFrame + 1) % MAX_FRAMES_IN_FLIGHT;
                    }
                }
            }

            void VulkanDevice::WaitForIdle()
            {
                if (m_device != VK_NULL_HANDLE)
                {
                    m_deviceFns.DeviceWaitIdle(m_device);
                }
            }

            std::string VulkanDevice::GetDeviceInfo() const
            {
                std::string info = "=== Vulkan Device Info ===\n";
                info += "Device: " + m_capabilities.deviceName + "\n";
                info += "API: " + m_capabilities.apiVersion + "\n";
                if (m_isSoftwareDevice)
                {
                    info += "Type: Software (CPU/Lavapipe)\n";
                }
                info += "VRAM: " + std::to_string(m_capabilities.dedicatedVideoMemory / (1024 * 1024)) + " MB\n";
                info += "Max Texture Size: " + std::to_string(m_capabilities.maxTextureSize) + "\n";
                info += "Max Color Attachments: " + std::to_string(m_capabilities.maxRenderTargets) + "\n";
                info += "Tessellation: " + std::string(m_capabilities.tessellationSupport ? "Yes" : "No") + "\n";
                info += "Geometry Shaders: " + std::string(m_capabilities.geometryShaderSupport ? "Yes" : "No") + "\n";
                info += "Vulkan 1.4: " + std::string(m_vulkan14Available ? "Yes" : "No") + "\n";
                info += "Push Descriptors: " + std::string(m_pushDescriptorSupported ? "Yes" : "No") + "\n";
                info += "Host Image Copy: " + std::string(m_hostImageCopySupported ? "Yes" : "No") + "\n";
                return info;
            }

            uint32_t VulkanDevice::FindMemoryType(uint32_t typeFilter, VkMemoryPropertyFlags properties) const
            {
                VkPhysicalDeviceMemoryProperties memProperties;
                m_instanceFns.GetPhysicalDeviceMemoryProperties(m_physicalDevice, &memProperties);

                for (uint32_t i = 0; i < memProperties.memoryTypeCount && i < 32; ++i)
                {
                    if ((typeFilter & (1u << i)) &&
                        (memProperties.memoryTypes[i].propertyFlags & properties) == properties)
                    {
                        return i;
                    }
                }
                return UINT32_MAX;
            }


        } // namespace Vulkan
    } // namespace RHI
} // namespace Spark

#endif // SPARK_VULKAN_SUPPORT
