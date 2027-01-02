/**
 * @file TransientResourcePool.cpp
 * @brief Implementation of age-based transient GPU resource pooling
 * @author Spark Engine Team
 * @date 2026
 */

#include "TransientResourcePool.h"
#include "../RHI/RHIDevice.h"
#include "../RHI/RHIFormatUtils.h"
#include "../../Utils/Validate.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <format>
#include <iterator>
#include <limits>

namespace Spark::Graphics
{
    namespace
    {
        // Pure descriptor validation. No allocation or device access. Callers retain descriptor ownership.
        bool TextureByteSize(const RHI::RHITextureDesc& desc, size_t& bytes) noexcept
        {
            bytes = 0;
            const uint32_t largestExtent = std::max({desc.width, desc.height, desc.depth});
            const auto finite = [](float value) { return std::isfinite(value); };
            if (desc.width == 0 || desc.height == 0 || desc.depth == 0 || desc.arraySize == 0 ||
                !std::has_single_bit(desc.sampleCount) || desc.sampleCount > 64 || desc.mipLevels == 0 ||
                !finite(desc.clearDepth) || !std::ranges::all_of(desc.clearColor, finite) ||
                desc.mipLevels > static_cast<uint32_t>(std::bit_width(largestExtent)))
            {
                return false;
            }
            constexpr size_t limit = std::numeric_limits<size_t>::max();
            for (uint32_t mip = 0; mip < desc.mipLevels; ++mip)
            {
                const auto layout = RHI::GetTextureUploadLayout(desc, mip);
                if (layout.rows == 0)
                {
                    return false;
                }
                uint64_t levelBytes = layout.rowBytes;
                const uint32_t factors[] = {layout.rows, std::max(1u, desc.depth >> mip), desc.arraySize,
                                            desc.sampleCount};
                for (const uint32_t factor : factors)
                {
                    if (levelBytes > limit / factor)
                    {
                        return false;
                    }
                    levelBytes *= factor;
                }
                if (levelBytes > limit - bytes)
                {
                    return false;
                }
                bytes += static_cast<size_t>(levelBytes);
            }
            return true;
        }
    } // namespace

    bool TransientResourcePool::Initialize(uint32_t maxIdleFrames, RHI::IRHIDevice* device)
    {
        if (m_initialized)
        {
            Shutdown();
        }

        m_maxIdleFrames = maxIdleFrames;
        m_currentFrame = 0;
        m_device = device;
        m_initialized = true;

        SPARK_LOG_INFO(Spark::LogCategory::Graphics, "TransientResourcePool initialized (maxIdleFrames=%u)",
                       maxIdleFrames);
        return true;
    }

    uint64_t TransientResourcePool::AcquireResource(const TransientResourceDesc& desc)
    {
        if (!m_initialized || desc.width == 0 || desc.height == 0 ||
            EstimateResourceSize(desc) == std::numeric_limits<size_t>::max())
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
        if (m_nextHandle == 0)
        {
            return 0;
        }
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
        size_t byteSize = 0;
        if (!m_initialized || !TextureByteSize(desc, byteSize))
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
        if (m_nextHandle == 0)
        {
            return 0;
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
        if (!m_initialized || desc.size == 0 || desc.size > std::numeric_limits<size_t>::max() ||
            desc.initialData != nullptr)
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
        if (m_nextHandle == 0)
        {
            return 0;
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
            if (resource.handle == handle && resource.inUse)
            {
                resource.inUse = false;
                resource.lastUsedFrame = m_currentFrame;
                return;
            }
        }
    }

    void TransientResourcePool::BeginFrame(uint32_t frameIndex)
    {
        if (!m_initialized)
        {
            return;
        }
        // Small modular deltas include UINT32_MAX -> 0. A backward seek starts a new age baseline.
        const uint32_t delta = frameIndex - m_currentFrame;
        if (frameIndex < m_currentFrame && delta > std::numeric_limits<uint32_t>::max() / 2)
        {
            for (auto& resource : m_resources)
            {
                resource.lastUsedFrame = frameIndex;
            }
        }
        m_currentFrame = frameIndex;
    }

    void TransientResourcePool::EndFrame()
    {
        GarbageCollect();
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
                          const uint32_t age = m_currentFrame - resource.lastUsedFrame;
                          return age > m_maxIdleFrames;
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
            size_t resourceBytes = 0;
            if (resource.kind == PooledResource::Kind::Texture)
            {
                if (!TextureByteSize(resource.textureDesc, resourceBytes))
                {
                    return std::numeric_limits<size_t>::max();
                }
            }
            else
            {
                resourceBytes = resource.kind == PooledResource::Kind::Buffer
                                    ? static_cast<size_t>(resource.bufferDesc.size)
                                    : EstimateResourceSize(resource.desc);
            }
            if (resourceBytes > std::numeric_limits<size_t>::max() - totalBytes)
            {
                return std::numeric_limits<size_t>::max();
            }
            totalBytes += resourceBytes;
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

        constexpr size_t limit = std::numeric_limits<size_t>::max();
        if (desc.height != 0 && static_cast<size_t>(desc.width) > limit / desc.height / bytesPerPixel)
        {
            return limit;
        }
        return static_cast<size_t>(desc.width) * desc.height * bytesPerPixel;
    }

} // namespace Spark::Graphics
