/**
 * @file TransientResourcePool.cpp
 * @brief Implementation of age-based transient GPU resource pooling
 * @author Spark Engine Team
 * @date 2026
 */

#include "TransientResourcePool.h"
#include "../RHI/RHIDevice.h"
#include "../../Utils/Validate.h"

#include <algorithm>
#include <format>
#include <iterator>

namespace Spark::Graphics
{

    bool TransientResourcePool::Initialize(uint32_t maxIdleFrames, RHI::IRHIDevice* device)
    {
        if (m_initialized)
        {
            Shutdown();
        }

        m_maxIdleFrames = maxIdleFrames;
        m_currentFrame = 0;
        m_nextHandle = 1;
        m_device = device;
        m_initialized = true;

        SPARK_LOG_INFO(Spark::LogCategory::Graphics, "TransientResourcePool initialized (maxIdleFrames=%u)",
                       maxIdleFrames);
        return true;
    }

    uint64_t TransientResourcePool::AcquireResource(const TransientResourceDesc& desc)
    {
        if (!m_initialized)
        {
            return 0;
        }

        // Try to find an available resource with a matching descriptor
        for (auto& resource : m_resources)
        {
            if (!resource.inUse && resource.kind == PooledResource::Kind::Metadata && resource.desc == desc)
            {
                resource.inUse = true;
                resource.lastUsedFrame = m_currentFrame;
                return resource.handle;
            }
        }

        // No match found — create a new pooled resource
        PooledResource newResource;
        newResource.desc = desc;
        newResource.handle = m_nextHandle++;
        newResource.lastUsedFrame = m_currentFrame;
        newResource.inUse = true;

        m_resources.push_back(std::move(newResource));

        return m_resources.back().handle;
    }

    uint64_t TransientResourcePool::AcquireTexture(const RHI::RHITextureDesc& desc)
    {
        if (!m_initialized || desc.width == 0 || desc.height == 0 || desc.depth == 0 || desc.mipLevels == 0 ||
            desc.arraySize == 0 || desc.sampleCount == 0)
        {
            return 0;
        }
        for (auto& entry : m_resources)
        {
            const auto& candidate = entry.textureDesc;
            if (!entry.inUse && entry.kind == PooledResource::Kind::Texture && candidate.width == desc.width &&
                candidate.height == desc.height && candidate.depth == desc.depth &&
                candidate.mipLevels == desc.mipLevels && candidate.arraySize == desc.arraySize &&
                candidate.sampleCount == desc.sampleCount && candidate.format == desc.format &&
                candidate.type == desc.type && candidate.usage == desc.usage &&
                std::equal(std::begin(candidate.clearColor), std::end(candidate.clearColor),
                           std::begin(desc.clearColor)) &&
                candidate.clearDepth == desc.clearDepth && candidate.clearStencil == desc.clearStencil)
            {
                entry.inUse = true;
                entry.lastUsedFrame = m_currentFrame;
                return entry.handle;
            }
        }
        PooledResource entry;
        entry.kind = PooledResource::Kind::Texture;
        entry.textureDesc = desc;
        entry.desc.width = desc.width;
        entry.desc.height = desc.height;
        if (m_device)
        {
            entry.texture = m_device->CreateTexture(desc);
            if (!entry.texture)
            {
                return 0;
            }
        }
        entry.handle = m_nextHandle++;
        entry.inUse = true;
        entry.lastUsedFrame = m_currentFrame;
        m_resources.push_back(std::move(entry));
        return m_resources.back().handle;
    }

    uint64_t TransientResourcePool::AcquireBuffer(const RHI::RHIBufferDesc& desc)
    {
        // Pooled storage is uninitialized on acquire. Initial uploads belong to the consuming pass.
        if (!m_initialized || desc.size == 0 || desc.initialData != nullptr)
        {
            return 0;
        }
        for (auto& entry : m_resources)
        {
            const auto& candidate = entry.bufferDesc;
            if (!entry.inUse && entry.kind == PooledResource::Kind::Buffer && candidate.size == desc.size &&
                candidate.stride == desc.stride && candidate.usage == desc.usage && candidate.access == desc.access)
            {
                entry.inUse = true;
                entry.lastUsedFrame = m_currentFrame;
                return entry.handle;
            }
        }
        PooledResource entry;
        entry.kind = PooledResource::Kind::Buffer;
        entry.bufferDesc = desc;
        if (m_device)
        {
            entry.buffer = m_device->CreateBuffer(desc);
            if (!entry.buffer)
            {
                return 0;
            }
        }
        entry.handle = m_nextHandle++;
        entry.inUse = true;
        entry.lastUsedFrame = m_currentFrame;
        m_resources.push_back(std::move(entry));
        return m_resources.back().handle;
    }

    RHI::IRHITexture* TransientResourcePool::GetTexture(uint64_t handle) const
    {
        for (const auto& entry : m_resources)
        {
            if (entry.handle == handle)
            {
                return entry.texture.get();
            }
        }
        return nullptr;
    }

    RHI::IRHIBuffer* TransientResourcePool::GetBuffer(uint64_t handle) const
    {
        for (const auto& entry : m_resources)
        {
            if (entry.handle == handle)
            {
                return entry.buffer.get();
            }
        }
        return nullptr;
    }

    void TransientResourcePool::ReleaseResource(uint64_t handle)
    {
        if (!m_initialized)
        {
            return;
        }

        for (auto& resource : m_resources)
        {
            if (resource.handle == handle)
            {
                resource.inUse = false;
                resource.lastUsedFrame = m_currentFrame;
                return;
            }
        }
    }

    void TransientResourcePool::BeginFrame(uint32_t frameIndex)
    {
        m_currentFrame = frameIndex;
    }

    void TransientResourcePool::GarbageCollect()
    {
        if (!m_initialized)
        {
            return;
        }

        // Remove resources that have been idle for more than maxIdleFrames
        std::erase_if(m_resources,
                      [this](const PooledResource& resource)
                      {
                          if (resource.inUse)
                          {
                              return false;
                          }
                          // Guard against a decreased frame index (scene reset / replay seek):
                          // unsigned subtraction would otherwise underflow and evict everything.
                          return resource.lastUsedFrame <= m_currentFrame &&
                                 (m_currentFrame - resource.lastUsedFrame) > m_maxIdleFrames;
                      });
    }

    uint32_t TransientResourcePool::GetPooledResourceCount() const
    {
        return static_cast<uint32_t>(m_resources.size());
    }

    uint32_t TransientResourcePool::GetActiveResourceCount() const
    {
        uint32_t count = 0;
        for (const auto& resource : m_resources)
        {
            if (resource.inUse)
            {
                ++count;
            }
        }
        return count;
    }

    size_t TransientResourcePool::GetEstimatedMemoryUsage() const
    {
        size_t totalBytes = 0;
        for (const auto& resource : m_resources)
        {
            totalBytes += resource.kind == PooledResource::Kind::Buffer ? static_cast<size_t>(resource.bufferDesc.size)
                                                                        : EstimateResourceSize(resource.desc);
        }
        return totalBytes;
    }

    std::string TransientResourcePool::Console_GetStatus() const
    {
        if (!m_initialized)
        {
            return "TransientResourcePool: Not initialized\n";
        }

        size_t memoryMB = GetEstimatedMemoryUsage() / (1024 * 1024);

        std::string status = "TransientResourcePool:\n";
        status += std::format("  Current frame: {}\n", m_currentFrame);
        status += std::format("  Max idle frames: {}\n", m_maxIdleFrames);
        status += std::format("  Total pooled: {}\n", GetPooledResourceCount());
        status += std::format("  Active (in use): {}\n", GetActiveResourceCount());
        status += std::format("  Idle: {}\n", GetPooledResourceCount() - GetActiveResourceCount());
        status += std::format("  Estimated memory: {} MB\n", memoryMB);

        return status;
    }

    void TransientResourcePool::Shutdown()
    {
        SPARK_LOG_INFO(Spark::LogCategory::Graphics, "TransientResourcePool shutting down (%u resources)",
                       GetPooledResourceCount());
        m_resources.clear();
        m_nextHandle = 1;
        m_currentFrame = 0;
        m_initialized = false;
        m_device = nullptr;
    }

    size_t TransientResourcePool::EstimateResourceSize(const TransientResourceDesc& desc)
    {
        // Rough estimate: width * height * bytes-per-pixel
        // Assume 4 bytes per pixel as a default; format-specific sizes could be added later
        uint32_t bytesPerPixel = 4;

        // Common DXGI format sizes (simplified)
        switch (desc.format)
        {
        case 2: // DXGI_FORMAT_R32G32B32A32_FLOAT
            bytesPerPixel = 16;
            break;
        case 10: // DXGI_FORMAT_R16G16B16A16_FLOAT
            bytesPerPixel = 8;
            break;
        case 28: // DXGI_FORMAT_R8G8B8A8_UNORM
            bytesPerPixel = 4;
            break;
        case 24: // DXGI_FORMAT_R10G10B10A2_UNORM
            bytesPerPixel = 4;
            break;
        case 41: // DXGI_FORMAT_R32_FLOAT (depth)
            bytesPerPixel = 4;
            break;
        default:
            bytesPerPixel = 4;
            break;
        }

        return static_cast<size_t>(desc.width) * desc.height * bytesPerPixel;
    }

} // namespace Spark::Graphics
