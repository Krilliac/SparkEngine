/**
 * @file ShadowAtlas.cpp
 * @brief Implementation of priority-based shadow map atlas tile allocation
 *
 * Uses a grid-based shelf allocator to pack variable-size shadow map tiles
 * into a single atlas texture. Supports priority-based eviction and
 * frame-based staleness tracking.
 */

#include "ShadowAtlas.h"
#include "../Utils/LogMacros.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>

namespace Spark::Graphics
{

    bool ShadowAtlas::Initialize(uint32_t atlasSize, uint32_t minTileSize)
    {
        // The atlas and the pixel counters must fit the D3D11 texture and uint32_t limits.
        if (atlasSize == 0 || atlasSize > 16384 || minTileSize == 0)
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Graphics,
                            "ShadowAtlas::Initialize: invalid size (atlas=%u, minTile=%u)", atlasSize, minTileSize);
            return false;
        }

        if (minTileSize > atlasSize)
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Graphics,
                            "ShadowAtlas::Initialize: minTileSize (%u) exceeds atlasSize (%u)", minTileSize, atlasSize);
            return false;
        }

        // Ensure power-of-2 sizes for correct grid subdivision
        if ((atlasSize & (atlasSize - 1)) != 0)
        {
            SPARK_LOG_WARN(Spark::LogCategory::Graphics,
                           "ShadowAtlas: atlasSize %u is not a power of 2, may cause uneven grid subdivision",
                           atlasSize);
        }

        const uint32_t gridSize = atlasSize / minTileSize;
        if (static_cast<uint64_t>(gridSize) * gridSize > m_gridCells.max_size())
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Graphics, "ShadowAtlas::Initialize: grid size overflow");
            return false;
        }

        // A successful reinitialization invalidates the old texture as well as tile IDs.
        m_gpuAtlasTexture.reset();
        m_atlasSize = atlasSize;
        m_minTileSize = minTileSize;
        m_tiles.clear();
        m_tileMap.clear();
        m_frameIndex = 0;

        // Pre-subdivide atlas into a grid of minimum-size tiles
        m_gridCells.assign(static_cast<size_t>(gridSize) * gridSize, false);
        m_gridSize = gridSize;

        m_initialized = true;
        SPARK_LOG_INFO(Spark::LogCategory::Graphics, "ShadowAtlas initialized (%ux%u, minTile=%u, grid=%ux%u)",
                       atlasSize, atlasSize, minTileSize, gridSize, gridSize);
        return true;
    }

    void ShadowAtlas::Shutdown()
    {
        SPARK_LOG_INFO(Spark::LogCategory::Graphics, "ShadowAtlas shutting down (%zu tiles)", m_tiles.size());
        m_gpuAtlasTexture.reset();
        m_tiles.clear();
        m_tileMap.clear();
        m_gridCells.clear();
        m_gridSize = 0;
        m_frameIndex = 0;
        m_initialized = false;
    }

    void ShadowAtlas::BeginFrame()
    {
        m_frameIndex++;
        // Mark all tiles as inactive; RequestTile re-activates them
        for (auto& tile : m_tiles)
        {
            tile.active = false;
        }
    }

    bool ShadowAtlas::RequestTile(uint32_t lightId, float priority, uint32_t desiredSize)
    {
        if (!m_initialized || !std::isfinite(priority) || desiredSize == 0 || desiredSize > m_atlasSize)
        {
            SPARK_LOG_WARN(Spark::LogCategory::Graphics,
                           "ShadowAtlas::RequestTile: invalid tile request or inactive atlas");
            return false;
        }

        auto it = m_tileMap.find(lightId);
        if (it != m_tileMap.end())
        {
            // Re-activate existing tile
            ShadowTile& tile = m_tiles[it->second];
            tile.active = true;
            tile.priority = priority;
            tile.lastUsedFrame = m_frameIndex;
            return true;
        }

        // Only whole cells can be allocated. Reject oversized requests before
        // rounding, but don't let power-of-two padding push a valid tile off the grid.
        const uint32_t gridExtent = m_gridSize * m_minTileSize;
        if (desiredSize > gridExtent)
        {
            return false;
        }
        desiredSize = std::min(std::bit_ceil(desiredSize), gridExtent);
        const uint32_t cellsNeeded = 1 + (desiredSize - 1) / m_minTileSize;

        // Find a free region in the grid (shelf-based scan: row by row, left to right)
        for (uint32_t gy = 0; gy <= m_gridSize - cellsNeeded; ++gy)
        {
            for (uint32_t gx = 0; gx <= m_gridSize - cellsNeeded; ++gx)
            {
                if (IsRegionFree(gx, gy, cellsNeeded))
                {
                    return AllocateRegion(lightId, priority, gx, gy, cellsNeeded);
                }
            }
        }

        // Evict lowest-priority inactive tile if atlas is full
        return EvictAndAllocate(lightId, priority, cellsNeeded);
    }

    bool ShadowAtlas::AllocateRegion(uint32_t lightId, float priority, uint32_t gx, uint32_t gy, uint32_t cellsNeeded)
    {
        MarkRegion(gx, gy, cellsNeeded, true);

        ShadowTile tile;
        tile.x = gx * m_minTileSize;
        tile.y = gy * m_minTileSize;
        tile.size = cellsNeeded * m_minTileSize;
        tile.lightId = lightId;
        tile.priority = priority;
        tile.lastUsedFrame = m_frameIndex;
        tile.active = true;

        // Reuse an empty tombstone slot from a previously freed tile before growing m_tiles.
        uint32_t slotIndex = static_cast<uint32_t>(m_tiles.size());
        for (uint32_t idx = 0; idx < static_cast<uint32_t>(m_tiles.size()); ++idx)
        {
            if (m_tiles[idx].size == 0)
            {
                slotIndex = idx;
                break;
            }
        }
        if (slotIndex < static_cast<uint32_t>(m_tiles.size()))
        {
            m_tiles[slotIndex] = tile;
        }
        else
        {
            m_tiles.push_back(tile);
        }
        m_tileMap[lightId] = slotIndex;
        return true;
    }

    void ShadowAtlas::ReleaseTile(uint32_t lightId)
    {
        auto it = m_tileMap.find(lightId);
        if (it == m_tileMap.end())
        {
            return;
        }
        FreeTile(it->second);
    }

    const ShadowTile* ShadowAtlas::GetTile(uint32_t lightId) const
    {
        auto it = m_tileMap.find(lightId);
        if (it == m_tileMap.end())
        {
            return nullptr;
        }
        return &m_tiles[it->second];
    }

    void ShadowAtlas::EndFrame()
    {
        // Evict tiles unused for several frames to free space
        constexpr uint32_t kStaleFrames = 10;
        for (size_t i = 0; i < m_tiles.size(); ++i)
        {
            if (m_tiles[i].size != 0 && !m_tiles[i].active && m_frameIndex - m_tiles[i].lastUsedFrame > kStaleFrames)
            {
                FreeTile(static_cast<uint32_t>(i));
            }
        }
    }

    ShadowAtlasMetrics ShadowAtlas::GetMetrics() const
    {
        ShadowAtlasMetrics m;
        m.atlasSize = m_atlasSize;
        uint32_t usedPixels = 0;
        for (const auto& t : m_tiles)
        {
            if (t.size > 0)
            {
                m.totalTiles++;
                if (t.active)
                {
                    m.activeTiles++;
                    usedPixels += t.size * t.size;
                }
            }
        }
        uint32_t totalPixels = m_atlasSize * m_atlasSize;
        m.wastedPixels = (totalPixels > usedPixels) ? (totalPixels - usedPixels) : 0u;
        m.utilization = totalPixels > 0 ? static_cast<float>(usedPixels) / totalPixels : 0.0f;
        return m;
    }

    std::string ShadowAtlas::Console_GetStatus() const
    {
        auto m = GetMetrics();
        return "ShadowAtlas: " + std::to_string(m.atlasSize) + "x" + std::to_string(m.atlasSize) +
               " tiles=" + std::to_string(m.activeTiles) + "/" + std::to_string(m.totalTiles) +
               " util=" + std::to_string(static_cast<int>(m.utilization * 100)) + "%\n";
    }

    // =========================================================================
    // Private helpers
    // =========================================================================

    bool ShadowAtlas::IsRegionFree(uint32_t gx, uint32_t gy, uint32_t cells) const
    {
        if (cells == 0 || gx > m_gridSize || gy > m_gridSize || cells > m_gridSize - gx || cells > m_gridSize - gy)
        {
            return false;
        }
        for (uint32_t dy = 0; dy < cells; ++dy)
        {
            for (uint32_t dx = 0; dx < cells; ++dx)
            {
                if (m_gridCells[static_cast<size_t>(gy + dy) * m_gridSize + (gx + dx)])
                {
                    return false;
                }
            }
        }
        return true;
    }

    void ShadowAtlas::MarkRegion(uint32_t gx, uint32_t gy, uint32_t cells, bool used)
    {
        if (cells == 0 || gx > m_gridSize || gy > m_gridSize || cells > m_gridSize - gx || cells > m_gridSize - gy)
        {
            return;
        }
        for (uint32_t dy = 0; dy < cells; ++dy)
        {
            for (uint32_t dx = 0; dx < cells; ++dx)
            {
                m_gridCells[static_cast<size_t>(gy + dy) * m_gridSize + (gx + dx)] = used;
            }
        }
    }

    void ShadowAtlas::FreeTile(uint32_t index)
    {
        if (index >= static_cast<uint32_t>(m_tiles.size()))
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Graphics, "ShadowAtlas::FreeTile: index %u out of range (size=%zu)",
                            index, m_tiles.size());
            return;
        }

        auto& tile = m_tiles[index];
        if (tile.size == 0 || m_minTileSize == 0)
        {
            return;
        }

        uint32_t gx = tile.x / m_minTileSize;
        uint32_t gy = tile.y / m_minTileSize;
        uint32_t cells = tile.size / m_minTileSize;

        if (gx <= m_gridSize && gy <= m_gridSize && cells <= m_gridSize - gx && cells <= m_gridSize - gy)
        {
            MarkRegion(gx, gy, cells, false);
        }

        m_tileMap.erase(tile.lightId);
        tile = {};
    }

    bool ShadowAtlas::EvictAndAllocate(uint32_t lightId, float priority, uint32_t cellsNeeded)
    {
        // Find a complete reclaimable region before evicting anything. One large
        // request can replace several smaller inactive tiles, but a failed request
        // must leave every existing allocation intact.
        uint32_t bestCount = std::numeric_limits<uint32_t>::max();
        uint32_t bestX = 0;
        uint32_t bestY = 0;
        double bestPriority = std::numeric_limits<double>::max();
        for (uint32_t gy = 0; gy <= m_gridSize - cellsNeeded; ++gy)
        {
            for (uint32_t gx = 0; gx <= m_gridSize - cellsNeeded; ++gx)
            {
                const uint32_t x = gx * m_minTileSize;
                const uint32_t y = gy * m_minTileSize;
                const uint32_t size = cellsNeeded * m_minTileSize;
                uint32_t count = 0;
                double prioritySum = 0.0;
                bool reclaimable = true;
                for (const auto& tile : m_tiles)
                {
                    if (tile.size == 0 || tile.x >= x + size || tile.x + tile.size <= x || tile.y >= y + size ||
                        tile.y + tile.size <= y)
                    {
                        continue;
                    }
                    if (tile.active || tile.priority >= priority)
                    {
                        reclaimable = false;
                        break;
                    }
                    ++count;
                    prioritySum += tile.priority;
                }
                if (reclaimable && (count < bestCount || (count == bestCount && prioritySum < bestPriority)))
                {
                    bestCount = count;
                    bestPriority = prioritySum;
                    bestX = x;
                    bestY = y;
                }
            }
        }
        if (bestCount == std::numeric_limits<uint32_t>::max())
        {
            SPARK_LOG_WARN(Spark::LogCategory::Graphics,
                           "ShadowAtlas tile allocation failed for light %u (no eviction candidate)", lightId);
            return false;
        }

        const uint32_t size = cellsNeeded * m_minTileSize;
        for (size_t index = 0; index < m_tiles.size(); ++index)
        {
            const auto& tile = m_tiles[index];
            if (tile.size != 0 && tile.x < bestX + size && tile.x + tile.size > bestX && tile.y < bestY + size &&
                tile.y + tile.size > bestY)
            {
                FreeTile(static_cast<uint32_t>(index));
            }
        }
        // The scan proved a region is free; this request cannot recurse into eviction.
        // The selected span is already cell-aligned. Rounding that span to a power of two
        // again could enlarge it when the atlas has a non-power-of-two minimum tile size.
        return AllocateRegion(lightId, priority, bestX / m_minTileSize, bestY / m_minTileSize, cellsNeeded);
    }

    // =========================================================================
    // GPU resource management
    // =========================================================================

    bool ShadowAtlas::CreateGPUResources(Spark::RHI::IRHIDevice* device)
    {
        if (!device)
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Graphics, "ShadowAtlas::CreateGPUResources: null device");
            return false;
        }

        if (!m_initialized)
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Graphics, "ShadowAtlas::CreateGPUResources: atlas not initialized");
            return false;
        }

        Spark::RHI::RHITextureDesc desc;
        desc.width = m_atlasSize;
        desc.height = m_atlasSize;
        desc.format = Spark::RHI::PixelFormat::D32_FLOAT;
        desc.type = Spark::RHI::RHITextureType::Texture2D;
        desc.usage = Spark::RHI::RHITextureUsage::DepthStencil | Spark::RHI::RHITextureUsage::ShaderResource;
        desc.clearDepth = 1.0f;
        desc.debugName = "ShadowAtlas_DepthTexture";

        m_gpuAtlasTexture = device->CreateTexture(desc);
        if (!m_gpuAtlasTexture || !m_gpuAtlasTexture->IsValid())
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Graphics,
                            "ShadowAtlas::CreateGPUResources: failed to create %ux%u depth atlas", m_atlasSize,
                            m_atlasSize);
            m_gpuAtlasTexture.reset();
            return false;
        }

        SPARK_LOG_INFO(Spark::LogCategory::Graphics, "ShadowAtlas GPU depth texture created (%ux%u, D32_FLOAT)",
                       m_atlasSize, m_atlasSize);
        return true;
    }

    void ShadowAtlas::BindForShadowPass(Spark::RHI::IRHICommandList* cmdList, uint32_t lightId)
    {
        if (!cmdList || !m_gpuAtlasTexture)
        {
            return;
        }

        const ShadowTile* tile = GetTile(lightId);
        if (!tile)
        {
            SPARK_LOG_WARN(Spark::LogCategory::Graphics, "ShadowAtlas::BindForShadowPass: no tile for light %u",
                           lightId);
            return;
        }

        cmdList->SetRenderTargets(nullptr, 0, m_gpuAtlasTexture.get());

        Spark::RHI::RHIViewport viewport;
        viewport.x = static_cast<float>(tile->x);
        viewport.y = static_cast<float>(tile->y);
        viewport.width = static_cast<float>(tile->size);
        viewport.height = static_cast<float>(tile->size);
        viewport.minDepth = 0.0f;
        viewport.maxDepth = 1.0f;
        cmdList->SetViewport(viewport);

        Spark::RHI::RHIScissorRect scissor;
        scissor.left = static_cast<int32_t>(tile->x);
        scissor.top = static_cast<int32_t>(tile->y);
        scissor.right = static_cast<int32_t>(tile->x + tile->size);
        scissor.bottom = static_cast<int32_t>(tile->y + tile->size);
        cmdList->SetScissorRect(scissor);
    }

    Spark::RHI::IRHITexture* ShadowAtlas::GetAtlasTexture() const
    {
        return m_gpuAtlasTexture.get();
    }

} // namespace Spark::Graphics
