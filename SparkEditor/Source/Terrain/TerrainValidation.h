/**
 * @file TerrainValidation.h
 * @brief Checks terrain dimensions before allocating heightmap samples.
 */
#pragma once

#include <cmath>
#include <cstddef>
#include <limits>

namespace SparkEditor
{
    struct TerrainData;

    /// Pure, allocation-free guards. Inputs are borrowed values and outputs belong to the caller.
    /// Safe on any thread. The editor's integer index arithmetic limits the supported sample count.
    inline bool CheckedHeightmapSampleCount(int width, int height, size_t& count)
    {
        count = 0;
        if (width <= 0 || height <= 0)
        {
            return false;
        }
        const size_t w = static_cast<size_t>(width);
        const size_t h = static_cast<size_t>(height);
        const size_t maximum = (std::numeric_limits<size_t>::max)() / sizeof(float);
        if (w > maximum / h || w > static_cast<size_t>((std::numeric_limits<int>::max)()) / h)
        {
            return false;
        }
        count = w * h;
        return true;
    }

    /// Validate borrowed data before persistence or publication. Allocation-free and safe on any thread
    /// while the caller keeps the terrain unchanged. Linear in samples and detail instances.
    bool IsValidTerrainData(const TerrainData& terrain);

    inline bool IsValidTerrainBrushStroke(float radius, float brushStrength, float strokeStrength, float x, float y,
                                          float z)
    {
        return std::isfinite(radius) && radius > 0.0f && std::isfinite(brushStrength) &&
               std::isfinite(strokeStrength) && std::isfinite(x) && std::isfinite(y) && std::isfinite(z) &&
               std::isfinite(static_cast<double>(brushStrength) * strokeStrength) &&
               std::abs(static_cast<double>(brushStrength) * strokeStrength) <= (std::numeric_limits<float>::max)();
    }

    /// Reject outside positions before converting to integer, including nonfinite and overflowing inputs.
    inline bool TryTerrainCoordinate(float world, float origin, float size, int resolution, int& coordinate)
    {
        if (!std::isfinite(world) || !std::isfinite(origin) || !std::isfinite(size) || size <= 0.0f || resolution <= 0)
        {
            return false;
        }
        const double normalized = (static_cast<double>(world) - origin) / size + 0.5;
        if (normalized < 0.0 || normalized > 1.0)
        {
            return false;
        }
        coordinate = static_cast<int>(normalized * static_cast<double>(resolution - 1));
        return true;
    }
} // namespace SparkEditor
