/**
 * @file TerrainData.cpp
 * @brief Implementation of terrain data structures (brush, heightmap, splatmap)
 */

#include "TerrainData.h"
#include "TerrainValidation.h"
#include "Graphics/TerrainRenderer.h"
#include "Utils/LogMacros.h"

#include <algorithm>
#include <cmath>
#include <fstream>

using namespace DirectX;
namespace SparkEditor
{

    // --- TerrainBrush ---

    float TerrainBrush::EvaluateFalloff(float distance) const
    {
        if (!std::isfinite(distance) || !std::isfinite(falloff) || falloff < 0.f || falloff > 1.f || distance >= 1.f)
        {
            return 0.f;
        }
        if (falloff == 0.f)
        {
            return 1.f;
        }
        const float d = std::clamp(1.f - (1.f - std::max(distance, 0.f)) / falloff, 0.f, 1.f);
        switch (falloffType)
        {
        case LINEAR:
            return 1.0f - d;
        case SMOOTH:
            return (1.f - d) * (1.f - d) * (1.f + 2.f * d);
        case SPHERE:
            return std::sqrt(std::max(0.0f, 1.0f - d * d));
        case SHARP:
            return (1.0f - d) * (1.0f - d);
        case CUSTOM:
        {
            const float t = 1.f - d;
            return std::clamp(t * t * t * (10.f + t * (6.f * t - 15.f)), 0.f, 1.f);
        }
        default:
            return 0.f;
        }
    }

    // --- TerrainHeightmap ---

    float TerrainHeightmap::GetHeight(int x, int y) const
    {
        size_t count = 0;
        if (!CheckedHeightmapSampleCount(width, height, count) || heights.size() != count || x < 0 || x >= width ||
            y < 0 || y >= height)
        {
            return 0.0f;
        }
        return heights[static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(x)];
    }

    void TerrainHeightmap::SetHeight(int x, int y, float h)
    {
        size_t count = 0;
        if (!CheckedHeightmapSampleCount(width, height, count) || heights.size() != count || !std::isfinite(h) ||
            x < 0 || x >= width || y < 0 || y >= height)
        {
            return;
        }
        heights[static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(x)] = h;
    }

    float TerrainHeightmap::GetHeightInterpolated(float worldX, float worldZ, float terrainSize) const
    {
        size_t count = 0;
        if (!CheckedHeightmapSampleCount(width, height, count) || heights.size() != count || !std::isfinite(worldX) ||
            !std::isfinite(worldZ) || !std::isfinite(terrainSize) || !std::isfinite(scale) || terrainSize <= 0.0f)
        {
            return 0.0f;
        }

        const double u = std::clamp(static_cast<double>(worldX) / terrainSize + 0.5, 0.0, 1.0) * (width - 1);
        const double v = std::clamp(static_cast<double>(worldZ) / terrainSize + 0.5, 0.0, 1.0) * (height - 1);

        int x0 = static_cast<int>(std::floor(u));
        int y0 = static_cast<int>(std::floor(v));
        int x1 = std::min(x0 + 1, width - 1);
        int y1 = std::min(y0 + 1, height - 1);
        x0 = std::clamp(x0, 0, width - 1);
        y0 = std::clamp(y0, 0, height - 1);

        float fx = static_cast<float>(u - std::floor(u));
        float fy = static_cast<float>(v - std::floor(v));

        float h00 = GetHeight(x0, y0);
        float h10 = GetHeight(x1, y0);
        float h01 = GetHeight(x0, y1);
        float h11 = GetHeight(x1, y1);

        const double top = h00 + (static_cast<double>(h10) - h00) * fx;
        const double bot = h01 + (static_cast<double>(h11) - h01) * fx;
        const double result = (top + (bot - top) * fy) * scale;
        if (!std::isfinite(result) || std::abs(result) > (std::numeric_limits<float>::max)())
        {
            return 0.0f;
        }
        return static_cast<float>(result);
    }

    void TerrainHeightmap::Resize(int newWidth, int newHeight, bool preserveData)
    {
        size_t count = 0;
        if (!CheckedHeightmapSampleCount(newWidth, newHeight, count))
        {
            return;
        }
        SPARK_LOG_INFO(Spark::LogCategory::Editor, "Resizing heightmap to %dx%d (preserve=%s)", newWidth, newHeight,
                       preserveData ? "true" : "false");

        std::vector<float> newHeights(count, 0.0f);

        size_t previousCount = 0;
        if (preserveData && CheckedHeightmapSampleCount(width, height, previousCount) &&
            heights.size() == previousCount)
        {
            int copyW = std::min(width, newWidth);
            int copyH = std::min(height, newHeight);
            for (int y = 0; y < copyH; ++y)
            {
                for (int x = 0; x < copyW; ++x)
                {
                    newHeights[static_cast<size_t>(y) * static_cast<size_t>(newWidth) + static_cast<size_t>(x)] =
                        heights[static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(x)];
                }
            }
        }

        width = newWidth;
        height = newHeight;
        heights = std::move(newHeights);
    }

    void TerrainHeightmap::Generate(std::function<float(int, int)> generator)
    {
        size_t count = 0;
        if (!generator || !CheckedHeightmapSampleCount(width, height, count))
        {
            return;
        }
        heights.resize(count);
        for (int y = 0; y < height; ++y)
        {
            for (int x = 0; x < width; ++x)
            {
                const float value = generator(x, y);
                heights[static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(x)] =
                    std::isfinite(value) ? value : 0.0f;
            }
        }
    }

    bool TerrainHeightmap::LoadFromImage(const std::string& filePath)
    {
        std::ifstream file(filePath, std::ios::binary | std::ios::ate);
        if (!file.is_open())
            return false;

        const std::streamoff length = file.tellg();
        if (length <= 0 || width <= 0 || height <= 0 || !file.seekg(0))
            return false;
        const auto fileSize = static_cast<size_t>(length);

        size_t pixelCount = 0;
        if (!CheckedHeightmapSampleCount(width, height, pixelCount) || !std::isfinite(minHeight) ||
            !std::isfinite(maxHeight) || !std::isfinite(maxHeight - minHeight) || minHeight > maxHeight)
        {
            return false;
        }

        bool is16Bit = (fileSize >= pixelCount * 2);
        bool is8Bit = (fileSize >= pixelCount);
        if (!is16Bit && !is8Bit)
            return false;

        if (is16Bit)
        {
            std::vector<uint16_t> raw(pixelCount);
            if (!file.read(reinterpret_cast<char*>(raw.data()), static_cast<std::streamsize>(pixelCount * 2)))
                return false;
            heights.resize(pixelCount);
            for (size_t i = 0; i < pixelCount; ++i)
                heights[i] = minHeight + (static_cast<float>(raw[i]) / 65535.0f) * (maxHeight - minHeight);
        }
        else
        {
            std::vector<uint8_t> raw(pixelCount);
            if (!file.read(reinterpret_cast<char*>(raw.data()), static_cast<std::streamsize>(pixelCount)))
                return false;
            heights.resize(pixelCount);
            for (size_t i = 0; i < pixelCount; ++i)
                heights[i] = minHeight + (static_cast<float>(raw[i]) / 255.0f) * (maxHeight - minHeight);
        }
        return file.good();
    }

    bool TerrainHeightmap::SaveToImage(const std::string& filePath) const
    {
        size_t count = 0;
        if (!CheckedHeightmapSampleCount(width, height, count) || heights.size() != count ||
            !std::isfinite(minHeight) || !std::isfinite(maxHeight) || !std::isfinite(maxHeight - minHeight) ||
            minHeight > maxHeight ||
            std::any_of(heights.begin(), heights.end(), [](float value) { return !std::isfinite(value); }))
        {
            return false;
        }

        std::ofstream file(filePath, std::ios::binary);
        if (!file.is_open())
            return false;

        float range = maxHeight - minHeight;
        if (range < 1e-6f)
            range = 1.0f;

        std::vector<uint16_t> raw(heights.size());
        for (size_t i = 0; i < heights.size(); ++i)
        {
            float normalized = std::clamp((heights[i] - minHeight) / range, 0.0f, 1.0f);
            raw[i] = static_cast<uint16_t>(normalized * 65535.0f);
        }
        file.write(reinterpret_cast<const char*>(raw.data()),
                   static_cast<std::streamsize>(raw.size() * sizeof(uint16_t)));
        return file.good();
    }

    // --- TerrainData ---

    TerrainTextureLayer* TerrainData::GetTextureLayer(int index)
    {
        if (index < 0 || index >= static_cast<int>(textureLayers.size()))
            return nullptr;
        return textureLayers[static_cast<size_t>(index)].get();
    }

    TerrainTextureLayer* TerrainData::AddTextureLayer(const std::string& name)
    {
        // The .sparkterrain readers reject a file declaring more than kMaxTextureLayers, so a terrain
        // that exceeds the cap in memory would save and then never load again. Refuse the layer here.
        if (textureLayers.size() >= Spark::Graphics::SparkTerrain::kMaxTextureLayers)
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Editor,
                            "Terrain already has the maximum of %u texture layers; '%s' was not added",
                            Spark::Graphics::SparkTerrain::kMaxTextureLayers, name.c_str());
            return nullptr;
        }

        auto layer = std::make_unique<TerrainTextureLayer>();
        layer->name = name;
        auto* ptr = layer.get();
        textureLayers.push_back(std::move(layer));
        return ptr;
    }

    void TerrainData::RemoveTextureLayer(int index)
    {
        if (index < 0 || index >= static_cast<int>(textureLayers.size()) ||
            (textureLayers[static_cast<size_t>(index)] && textureLayers[static_cast<size_t>(index)]->isLocked))
        {
            return;
        }

        // A layer's paint is indexed by channel. Compact the matching channels with the list,
        // preserving the remaining paint even when a locked layer changes ordinal.
        if (index < 4)
        {
            const size_t end = std::min(size_t{4}, textureLayers.size());
            for (size_t start = 0; start + 3 < splatmaps.size(); start += 4)
            {
                for (size_t channel = static_cast<size_t>(index); channel < end - 1; ++channel)
                {
                    splatmaps[start + channel] = splatmaps[start + channel + 1];
                }
                splatmaps[start + end - 1] = 0;
            }
        }
        textureLayers.erase(textureLayers.begin() + index);
    }

    uint8_t TerrainData::GetSplatmapWeight(int x, int y, int layer) const
    {
        if (x < 0 || x >= splatmapResolution || y < 0 || y >= splatmapResolution || layer < 0 || layer >= 4)
            return 0;
        const size_t idx = (static_cast<size_t>(y) * splatmapResolution + x) * 4 + layer;
        if (idx >= splatmaps.size())
            return 0;
        return splatmaps[idx];
    }

    void TerrainData::SetSplatmapWeight(int x, int y, int layer, uint8_t weight)
    {
        if (x < 0 || x >= splatmapResolution || y < 0 || y >= splatmapResolution || layer < 0 || layer >= 4)
            return;
        const size_t idx = (static_cast<size_t>(y) * splatmapResolution + x) * 4 + layer;
        if (idx >= splatmaps.size())
            return;
        splatmaps[idx] = weight;
    }

} // namespace SparkEditor
