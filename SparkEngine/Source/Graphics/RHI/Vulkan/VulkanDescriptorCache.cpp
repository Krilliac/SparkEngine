/**
 * @file VulkanDescriptorCache.cpp
 * @brief Descriptor set layout caching and batched writes implementation
 */

#ifdef SPARK_VULKAN_SUPPORT

#include "VulkanDescriptorCache.h"

#include "../../../Utils/LogMacros.h"
#include <algorithm>
#include <utility>

namespace Spark::RHI::Vulkan
{

    void VulkanDescriptorCache::Initialize(VkDevice device, const VulkanLoader::DeviceFunctions* functions,
                                           uint32_t framesInFlight,
                                           std::shared_ptr<DeferredDeletionQueue> deletionQueue)
    {
        Shutdown();
        if (!device || !functions || !functions->CreateDescriptorPool || !functions->DestroyDescriptorPool ||
            !functions->CreateDescriptorSetLayout || !functions->DestroyDescriptorSetLayout ||
            !functions->ResetDescriptorPool || !functions->AllocateDescriptorSets || !functions->UpdateDescriptorSets)
        {
            return;
        }
        m_deviceFns = functions;
        m_device = device;
        m_deletionQueue = std::move(deletionQueue);
        m_framePools.resize(std::max(1u, framesInFlight));
        m_pendingWrites.reserve(WRITE_FLUSH_THRESHOLD);
        m_initialized = true;

        // Create per-frame pools
        for (auto& pool : m_framePools)
        {
            if (!CreateFramePool(pool, 1024))
            {
                SPARK_LOG_ERROR(Spark::LogCategory::Graphics, "VulkanDescriptorCache: failed to create frame pool");
                Shutdown();
                return;
            }
        }

        SPARK_LOG_INFO(Spark::LogCategory::Graphics, "VulkanDescriptorCache: initialized (%u frame pools)",
                       framesInFlight);
    }

    void VulkanDescriptorCache::Shutdown()
    {
        if (!m_initialized)
        {
            return;
        }

        FlushWrites();

        // Destroy frame pools
        for (auto& pool : m_framePools)
        {
            if (pool.pool != VK_NULL_HANDLE)
            {
                m_deviceFns->DestroyDescriptorPool(m_device, pool.pool, nullptr);
                pool.pool = VK_NULL_HANDLE;
            }
        }

        // Destroy cached layouts
        {
            std::unique_lock lock(m_layoutMutex);
            for (uint32_t i = 0; i < m_layoutCount; ++i)
            {
                if (m_layouts[i].layout != VK_NULL_HANDLE)
                {
                    m_deviceFns->DestroyDescriptorSetLayout(m_device, m_layouts[i].layout, nullptr);
                    m_layouts[i].layout = VK_NULL_HANDLE;
                }
            }
            m_layoutCount = 0;
            for (auto layout : m_retiredLayouts)
            {
                m_deviceFns->DestroyDescriptorSetLayout(m_device, layout, nullptr);
            }
            m_retiredLayouts.clear();
        }

        m_framePools.clear();
        m_currentFrameIndex = 0;
        m_deletionQueue.reset();
        m_deviceFns = nullptr;
        m_device = VK_NULL_HANDLE;
        m_initialized = false;
    }

    VkDescriptorSetLayout VulkanDescriptorCache::GetOrCreateLayout(const VkDescriptorSetLayoutCreateInfo& createInfo)
    {
        if (!m_initialized || (createInfo.bindingCount > 0 && !createInfo.pBindings))
        {
            return VK_NULL_HANDLE;
        }
        // Extension chains can alter layout compatibility. Keep these uncached unless their structure is owned.
        if (createInfo.pNext)
        {
            std::unique_lock lock(m_layoutMutex);
            VkDescriptorSetLayout layout = VK_NULL_HANDLE;
            if (m_deviceFns->CreateDescriptorSetLayout(m_device, &createInfo, nullptr, &layout) == VK_SUCCESS)
            {
                m_retiredLayouts.push_back(layout);
                return layout;
            }
            return VK_NULL_HANDLE;
        }
        uint64_t hash = HashLayoutCreateInfo(createInfo);

        // Fast path: read-only lookup
        {
            std::shared_lock lock(m_layoutMutex);
            for (uint32_t i = 0; i < m_layoutCount; ++i)
            {
                if (m_layouts[i].hash == hash && LayoutMatches(m_layouts[i], createInfo))
                {
                    m_layouts[i].useCount.fetch_add(1, std::memory_order_relaxed);
                    return m_layouts[i].layout;
                }
            }
        }

        // Slow path: create new layout
        std::unique_lock lock(m_layoutMutex);

        // Double-check after acquiring write lock
        for (uint32_t i = 0; i < m_layoutCount; ++i)
        {
            if (m_layouts[i].hash == hash && LayoutMatches(m_layouts[i], createInfo))
            {
                m_layouts[i].useCount.fetch_add(1, std::memory_order_relaxed);
                return m_layouts[i].layout;
            }
        }

        uint32_t targetIndex = m_layoutCount;
        if (m_layoutCount >= MAX_CACHED_LAYOUTS)
        {
            SPARK_LOG_WARN(Spark::LogCategory::Graphics, "VulkanDescriptorCache: layout cache full (%u/%u)",
                           m_layoutCount, MAX_CACHED_LAYOUTS);
            // Evict least-used layout
            uint32_t minIdx = 0;
            uint64_t minUse = m_layouts[0].useCount.load(std::memory_order_relaxed);
            for (uint32_t i = 1; i < m_layoutCount; ++i)
            {
                if (m_layouts[i].useCount.load(std::memory_order_relaxed) < minUse)
                {
                    minIdx = i;
                    minUse = m_layouts[i].useCount.load(std::memory_order_relaxed);
                }
            }
            targetIndex = minIdx;
        }

        VkDescriptorSetLayout newLayout = VK_NULL_HANDLE;
        VkResult result = m_deviceFns->CreateDescriptorSetLayout(m_device, &createInfo, nullptr, &newLayout);
        if (result != VK_SUCCESS)
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Graphics,
                            "VulkanDescriptorCache: vkCreateDescriptorSetLayout failed (%d)", result);
            return VK_NULL_HANDLE;
        }

        auto& cached = m_layouts[targetIndex];
        if (targetIndex < m_layoutCount)
        {
            const auto layout = cached.layout;
            if (m_deletionQueue)
            {
                m_deletionQueue->Enqueue(
                    [device = m_device, layout, destroy = m_deviceFns->DestroyDescriptorSetLayout]()
                    { destroy(device, layout, nullptr); });
            }
            else
            {
                m_retiredLayouts.push_back(layout);
            }
        }
        else
        {
            ++m_layoutCount;
        }
        cached.layout = newLayout;
        cached.hash = hash;
        cached.useCount.store(1, std::memory_order_relaxed);
        cached.flags = createInfo.flags;
        cached.bindings.clear();
        if (createInfo.bindingCount > 0)
        {
            cached.bindings.assign(createInfo.pBindings, createInfo.pBindings + createInfo.bindingCount);
        }
        cached.immutableSamplers.clear();
        cached.immutableSamplers.resize(createInfo.bindingCount);
        for (uint32_t i = 0; i < createInfo.bindingCount; ++i)
        {
            auto& binding = cached.bindings[i];
            if (binding.pImmutableSamplers)
            {
                auto& samplers = cached.immutableSamplers[i];
                samplers.assign(binding.pImmutableSamplers, binding.pImmutableSamplers + binding.descriptorCount);
                binding.pImmutableSamplers = samplers.data();
            }
        }

        return newLayout;
    }

    uint32_t VulkanDescriptorCache::GetCachedLayoutCount() const
    {
        std::shared_lock lock(m_layoutMutex);
        return m_layoutCount;
    }

    void VulkanDescriptorCache::BeginFrame(uint32_t frameIndex)
    {
        if (m_framePools.empty())
        {
            return;
        }
        FlushWrites();
        m_currentFrameIndex = frameIndex % static_cast<uint32_t>(m_framePools.size());
        auto& pool = m_framePools[m_currentFrameIndex];
        if (pool.pool != VK_NULL_HANDLE)
        {
            pool.ready = m_deviceFns->ResetDescriptorPool(m_device, pool.pool, 0) == VK_SUCCESS;
            if (pool.ready)
            {
                pool.allocatedSets = 0;
            }
        }
    }

    VkDescriptorSet VulkanDescriptorCache::AllocateSet(VkDescriptorSetLayout layout)
    {
        if (m_framePools.empty() || layout == VK_NULL_HANDLE)
        {
            return VK_NULL_HANDLE;
        }
        auto& pool = m_framePools[m_currentFrameIndex];
        if (!pool.ready)
        {
            return VK_NULL_HANDLE;
        }
        if (pool.allocatedSets >= pool.maxSets)
        {
            SPARK_LOG_WARN(Spark::LogCategory::Graphics, "VulkanDescriptorCache: frame pool exhausted (%u/%u)",
                           pool.allocatedSets, pool.maxSets);
            return VK_NULL_HANDLE;
        }

        VkDescriptorSetAllocateInfo allocInfo{};
        allocInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        allocInfo.descriptorPool = pool.pool;
        allocInfo.descriptorSetCount = 1;
        allocInfo.pSetLayouts = &layout;

        VkDescriptorSet set = VK_NULL_HANDLE;
        VkResult result = m_deviceFns->AllocateDescriptorSets(m_device, &allocInfo, &set);
        if (result == VK_SUCCESS)
        {
            pool.allocatedSets++;
            return set;
        }
        return VK_NULL_HANDLE;
    }

    void VulkanDescriptorCache::QueueWrite(const VkWriteDescriptorSet& write)
    {
        if (!m_initialized || write.dstSet == VK_NULL_HANDLE || write.descriptorCount == 0)
        {
            return;
        }
        // Validate before retaining caller memory or passing extension-chain writes to the driver.
        PendingWrite pending;
        pending.write = write;
        switch (write.descriptorType)
        {
        case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER:
        case VK_DESCRIPTOR_TYPE_STORAGE_BUFFER:
        case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC:
        case VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC:
            if (!write.pBufferInfo)
            {
                return;
            }
            if (!write.pNext)
            {
                pending.buffers.assign(write.pBufferInfo, write.pBufferInfo + write.descriptorCount);
            }
            break;
        case VK_DESCRIPTOR_TYPE_SAMPLER:
        case VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER:
        case VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE:
        case VK_DESCRIPTOR_TYPE_STORAGE_IMAGE:
        case VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT:
            if (!write.pImageInfo)
            {
                return;
            }
            if (!write.pNext)
            {
                pending.images.assign(write.pImageInfo, write.pImageInfo + write.descriptorCount);
            }
            break;
        case VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER:
        case VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER:
            if (!write.pTexelBufferView)
            {
                return;
            }
            if (!write.pNext)
            {
                pending.texelViews.assign(write.pTexelBufferView, write.pTexelBufferView + write.descriptorCount);
            }
            break;
        default:
            if (!write.pNext)
            {
                return;
            }
            break;
        }
        if (write.pNext)
        {
            // Extension payloads have distinct ownership rules. Consume them while the caller owns them.
            FlushWrites();
            m_deviceFns->UpdateDescriptorSets(m_device, 1, &write, 0, nullptr);
            return;
        }
        m_pendingWrites.push_back(std::move(pending));
        if (m_pendingWrites.size() >= WRITE_FLUSH_THRESHOLD)
        {
            FlushWrites();
        }
    }

    void VulkanDescriptorCache::FlushWrites()
    {
        if (m_pendingWrites.empty())
        {
            return;
        }

        std::vector<VkWriteDescriptorSet> writes;
        writes.reserve(m_pendingWrites.size());
        for (auto& pending : m_pendingWrites)
        {
            auto& write = pending.write;
            write.pBufferInfo = pending.buffers.empty() ? nullptr : pending.buffers.data();
            write.pImageInfo = pending.images.empty() ? nullptr : pending.images.data();
            write.pTexelBufferView = pending.texelViews.empty() ? nullptr : pending.texelViews.data();
            writes.push_back(write);
        }
        m_deviceFns->UpdateDescriptorSets(m_device, static_cast<uint32_t>(writes.size()), writes.data(), 0, nullptr);
        m_pendingWrites.clear();
    }

    std::string VulkanDescriptorCache::Console_GetReport() const
    {
        std::string report = "VulkanDescriptorCache:\n";
        report += "  Cached layouts: " + std::to_string(GetCachedLayoutCount()) + "/" +
                  std::to_string(MAX_CACHED_LAYOUTS) + "\n";
        for (size_t i = 0; i < m_framePools.size(); ++i)
        {
            report += "  Frame pool " + std::to_string(i) + ": " + std::to_string(m_framePools[i].allocatedSets) + "/" +
                      std::to_string(m_framePools[i].maxSets) + " sets\n";
        }
        report += "  Pending writes: " + std::to_string(m_pendingWrites.size()) + "\n";
        return report;
    }

    uint64_t VulkanDescriptorCache::HashLayoutCreateInfo(const VkDescriptorSetLayoutCreateInfo& info)
    {
        uint64_t hash = 14695981039346656037ULL;
        constexpr uint64_t prime = 1099511628211ULL;

        hash ^= info.flags;
        hash *= prime;
        hash ^= info.bindingCount;
        hash *= prime;

        for (uint32_t i = 0; i < info.bindingCount; ++i)
        {
            const auto& b = info.pBindings[i];
            hash ^= b.binding;
            hash *= prime;
            hash ^= static_cast<uint64_t>(b.descriptorType);
            hash *= prime;
            hash ^= b.descriptorCount;
            hash *= prime;
            hash ^= b.stageFlags;
            hash *= prime;
        }

        return hash;
    }

    bool VulkanDescriptorCache::LayoutMatches(const CachedLayout& cached, const VkDescriptorSetLayoutCreateInfo& info)
    {
        if (cached.flags != info.flags || cached.bindings.size() != info.bindingCount)
        {
            return false;
        }
        for (uint32_t i = 0; i < info.bindingCount; ++i)
        {
            const auto& a = cached.bindings[i];
            const auto& b = info.pBindings[i];
            if (a.binding != b.binding || a.descriptorType != b.descriptorType ||
                a.descriptorCount != b.descriptorCount || a.stageFlags != b.stageFlags ||
                (a.pImmutableSamplers == nullptr) != (b.pImmutableSamplers == nullptr))
            {
                return false;
            }
            if (a.pImmutableSamplers &&
                !std::equal(a.pImmutableSamplers, a.pImmutableSamplers + a.descriptorCount, b.pImmutableSamplers))
            {
                return false;
            }
        }
        return true;
    }

    bool VulkanDescriptorCache::CreateFramePool(FrameDescriptorPool& pool, uint32_t maxSets)
    {
        // Pool sizes for common descriptor types
        std::array<VkDescriptorPoolSize, 4> poolSizes = {{
            {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, maxSets * 4},
            {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, maxSets * 8},
            {VK_DESCRIPTOR_TYPE_SAMPLER, maxSets * 4},
            {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, maxSets * 2},
        }};

        VkDescriptorPoolCreateInfo poolInfo{};
        poolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
        poolInfo.maxSets = maxSets;
        poolInfo.poolSizeCount = static_cast<uint32_t>(poolSizes.size());
        poolInfo.pPoolSizes = poolSizes.data();

        VkDescriptorPool newPool = VK_NULL_HANDLE;
        VkResult result = m_deviceFns->CreateDescriptorPool(m_device, &poolInfo, nullptr, &newPool);
        pool.pool = result == VK_SUCCESS ? newPool : VK_NULL_HANDLE;
        pool.maxSets = maxSets;
        pool.allocatedSets = 0;
        pool.ready = result == VK_SUCCESS;
        return pool.ready;
    }

} // namespace Spark::RHI::Vulkan

#endif // SPARK_VULKAN_SUPPORT
