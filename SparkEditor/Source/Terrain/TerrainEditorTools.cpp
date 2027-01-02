/**
 * @file TerrainEditorTools.cpp
 * @brief Tool application, coordinate conversion, noise, and erosion for the terrain editor
 *
 * Contains the "doing" side of the terrain editor — sculpting brushes, texture painting,
 * procedural generation, and the math helpers they depend on.
 */

#include "TerrainEditor.h"
#include "TerrainValidation.h"
#include "Utils/LogMacros.h"
#include "Utils/MathUtils.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

using namespace DirectX;
namespace SparkEditor
{

    // =========================================================================
    // Procedural generation tools
    // =========================================================================

    void TerrainEditor::GenerateNoiseHeightmap(int octaves, float frequency, float amplitude, float lacunarity,
                                               float persistence)
    {
        if (!m_currentTerrain)
        {
            return;
        }
        SPARK_LOG_INFO(Spark::LogCategory::Editor, "Generating noise heightmap: octaves=%d, freq=%.2f, amp=%.2f",
                       octaves, frequency, amplitude);

        auto& hm = m_currentTerrain->heightmap;
        size_t count = 0;
        if (!CheckedHeightmapSampleCount(hm.width, hm.height, count) || !std::isfinite(frequency) ||
            !std::isfinite(amplitude) || !std::isfinite(lacunarity) || !std::isfinite(persistence))
        {
            return;
        }
        hm.heights.resize(count);

        for (int y = 0; y < hm.height; ++y)
        {
            for (int x = 0; x < hm.width; ++x)
            {
                float h = 0.0f;
                float freq = frequency;
                float amp = amplitude;
                for (int o = 0; o < octaves; ++o)
                {
                    h += GeneratePerlinNoise(static_cast<float>(x), static_cast<float>(y), freq) * amp;
                    freq *= lacunarity;
                    amp *= persistence;
                }
                hm.SetHeight(x, y, h);
            }
        }

        UpdateTerrainMesh();
        UpdateTerrainCollision();
        SetModified(true);
    }

    void TerrainEditor::SmoothTerrain(int iterations, float strength)
    {
        if (!m_currentTerrain)
        {
            return;
        }

        auto& hm = m_currentTerrain->heightmap;
        size_t count = 0;
        if (!CheckedHeightmapSampleCount(hm.width, hm.height, count) || count != hm.heights.size() ||
            !std::isfinite(strength))
        {
            return;
        }
        for (int iter = 0; iter < iterations; ++iter)
        {
            // Work on a copy so reads don't see partially-smoothed data
            std::vector<float> smoothed = hm.heights;
            for (int y = 1; y < hm.height - 1; ++y)
            {
                for (int x = 1; x < hm.width - 1; ++x)
                {
                    float avg = (hm.GetHeight(x - 1, y) + hm.GetHeight(x + 1, y) + hm.GetHeight(x, y - 1) +
                                 hm.GetHeight(x, y + 1)) *
                                0.25f;
                    float current = hm.GetHeight(x, y);
                    const float result = current + (avg - current) * strength;
                    if (std::isfinite(result))
                    {
                        smoothed[static_cast<size_t>(y) * static_cast<size_t>(hm.width) + static_cast<size_t>(x)] =
                            result;
                    }
                }
            }
            hm.heights = std::move(smoothed);
        }

        UpdateTerrainMesh();
        UpdateTerrainCollision();
        SetModified(true);
    }

    void TerrainEditor::ApplyErosion(int iterations, float strength, float evaporationRate, float depositionRate)
    {
        if (!m_currentTerrain)
        {
            return;
        }

        // Simple thermal erosion: pick random points and erode toward lowest neighbor
        auto& hm = m_currentTerrain->heightmap;
        size_t count = 0;
        if (!CheckedHeightmapSampleCount(hm.width, hm.height, count) || count != hm.heights.size() ||
            !std::isfinite(strength))
        {
            return;
        }
        for (int i = 0; i < iterations; ++i)
        {
            int x = std::rand() % hm.width;
            int y = std::rand() % hm.height;
            ApplyHydraulicErosion(x, y, strength);
        }
        (void)evaporationRate;
        (void)depositionRate;

        UpdateTerrainMesh();
        UpdateTerrainCollision();
        SetModified(true);
    }

    void TerrainEditor::AutoGenerateTexturePlacement(int layerIndex)
    {
        PaintLayer(layerIndex, nullptr, 1.f);
    }

    // --- Tool application ---

    void TerrainEditor::ApplySculptingTool(const XMFLOAT3& worldPosition, float strength)
    {
        if (!m_currentTerrain)
        {
            return;
        }

        int hx = 0, hy = 0;
        if (!WorldToHeightmapCoords(worldPosition, hx, hy))
        {
            return;
        }

        const auto& heightmap = m_currentTerrain->heightmap;
        const float brushRadius = static_cast<float>(
            std::min(static_cast<double>(m_brushSettings.radius) / m_currentTerrain->size * (heightmap.width - 1),
                     static_cast<double>(std::max(heightmap.width, heightmap.height))));
        if (!std::isfinite(brushRadius) || brushRadius <= 0.0f || brushRadius >= 1073741824.0f)
        {
            return;
        }
        const float delta = m_brushSettings.strength * std::min(strength, 1.f);

        switch (m_currentTool)
        {
        case TerrainTool::SCULPT_RAISE:
            ModifyTerrainHeight(hx, hy, brushRadius, delta);
            break;
        case TerrainTool::SCULPT_LOWER:
            ModifyTerrainHeight(hx, hy, brushRadius, -delta);
            break;
        case TerrainTool::SCULPT_SMOOTH:
        {
            int r = static_cast<int>(brushRadius);
            for (int dy = -r; dy <= r; ++dy)
            {
                for (int dx = -r; dx <= r; ++dx)
                {
                    float dist = std::hypot(static_cast<float>(dx), static_cast<float>(dy)) / brushRadius;
                    if (dist > 1.0f)
                    {
                        continue;
                    }

                    int px = hx + dx, py = hy + dy;
                    if (px < 0 || px >= heightmap.width || py < 0 || py >= heightmap.height)
                    {
                        continue;
                    }
                    const float avg = heightmap.GetHeight(std::max(px - 1, 0), py) * .25f +
                                      heightmap.GetHeight(std::min(px + 1, heightmap.width - 1), py) * .25f +
                                      heightmap.GetHeight(px, std::max(py - 1, 0)) * .25f +
                                      heightmap.GetHeight(px, std::min(py + 1, heightmap.height - 1)) * .25f;
                    float current = m_currentTerrain->heightmap.GetHeight(px, py);
                    float falloff = m_brushSettings.EvaluateFalloff(dist);
                    float newH = std::lerp(current, avg, std::clamp(delta * falloff, 0.f, 1.f));
                    m_currentTerrain->heightmap.SetHeight(px, py, newH);
                }
            }
            break;
        }
        case TerrainTool::SCULPT_FLATTEN:
        {
            float targetHeight = m_currentTerrain->heightmap.GetHeight(hx, hy);
            int r = static_cast<int>(brushRadius);
            for (int dy = -r; dy <= r; ++dy)
            {
                for (int dx = -r; dx <= r; ++dx)
                {
                    float dist = std::hypot(static_cast<float>(dx), static_cast<float>(dy)) / brushRadius;
                    if (dist > 1.0f)
                    {
                        continue;
                    }
                    float falloff = m_brushSettings.EvaluateFalloff(dist);
                    float current = m_currentTerrain->heightmap.GetHeight(hx + dx, hy + dy);
                    float newH = std::lerp(current, targetHeight, std::clamp(delta * falloff, 0.f, 1.f));
                    m_currentTerrain->heightmap.SetHeight(hx + dx, hy + dy, newH);
                }
            }
            break;
        }
        default:
            break;
        }
        m_meshDirty = true;
        m_collisionDirty = true;
        SetModified(true);
    }

    void TerrainEditor::ApplyTexturePaintingTool(const XMFLOAT3& worldPosition, float strength)
    {
        PaintLayer(m_selectedTextureLayer, &worldPosition, strength);
    }

    void TerrainEditor::ApplyDetailPlacementTool(const XMFLOAT3& worldPosition, float /*strength*/)
    {
        if (!m_currentTerrain || m_selectedDetailMesh < 0 ||
            m_selectedDetailMesh >= static_cast<int>(m_currentTerrain->detailMeshes.size()) ||
            !m_currentTerrain->detailMeshes[static_cast<size_t>(m_selectedDetailMesh)])
        {
            return;
        }

        XMFLOAT4 region = {worldPosition.x - m_brushSettings.radius, worldPosition.z - m_brushSettings.radius,
                           worldPosition.x + m_brushSettings.radius, worldPosition.z + m_brushSettings.radius};
        float density = m_currentTerrain->detailMeshes[static_cast<size_t>(m_selectedDetailMesh)]->density;
        PlaceDetailMeshes(m_selectedDetailMesh, region, density);
    }

    void TerrainEditor::ModifyTerrainHeight(int centerX, int centerY, float radius, float heightDelta)
    {
        if (!m_currentTerrain)
        {
            return;
        }

        auto& hm = m_currentTerrain->heightmap;
        int r = static_cast<int>(radius);

        for (int dy = -r; dy <= r; ++dy)
        {
            for (int dx = -r; dx <= r; ++dx)
            {
                int px = centerX + dx;
                int py = centerY + dy;
                if (px < 0 || px >= hm.width || py < 0 || py >= hm.height)
                {
                    continue;
                }

                float dist = std::hypot(static_cast<float>(dx), static_cast<float>(dy)) / radius;
                if (dist > 1.0f)
                {
                    continue;
                }

                const float falloff = m_brushSettings.EvaluateFalloff(dist);

                float current = hm.GetHeight(px, py);
                hm.SetHeight(px, py, current + heightDelta * falloff);
            }
        }
    }

    void TerrainEditor::PaintLayer(int layerIndex, const XMFLOAT3* center, float strength)
    {
        auto* layer = m_currentTerrain ? m_currentTerrain->GetTextureLayer(layerIndex) : nullptr;
        if (!layer || layerIndex >= 4 || layer->isLocked || !layer->isVisible || !IsValidTerrainData(*m_currentTerrain))
        {
            m_paintMessage = "Choose a visible, unlocked layer in the first four channels of a valid terrain.";
            return;
        }
        const auto& terrain = *m_currentTerrain;
        const int res = terrain.splatmapResolution;
        if (res <= 0 ||
            (!center &&
             (!layer->useAutoPlacement || layer->placementStrength <= 0.f || layer->placementStrength > 1.f)) ||
            (layer->useAutoPlacement && (layer->minHeight > layer->maxHeight || layer->minSlope < 0.f ||
                                         layer->minSlope > layer->maxSlope || layer->maxSlope > 90.f)))
        {
            m_paintMessage = "Check splatmap size, strength and the height and slope limits.";
            return;
        }
        int sx = 0, sy = 0;
        if (center && !WorldToSplatmapCoords(*center, sx, sy))
        {
            m_paintMessage = "The brush center is outside this terrain.";
            return;
        }
        const double radius = static_cast<double>(m_brushSettings.radius) / terrain.size * std::max(res - 1, 1);
        const int span = center ? static_cast<int>(std::min(radius, static_cast<double>(res))) : res;
        const int left = std::max(sx - span, 0), top = std::max(sy - span, 0);
        const int right = std::min(sx + span + 1, res), bottom = std::min(sy + span + 1, res);
        const auto& hm = terrain.heightmap;
        // Both grids cover the entire terrain, including the far edge.
        const auto heightIndex = [res](int i, int n) {
            return res == 1 ? (n - 1) / 2 : static_cast<int>(std::lround(static_cast<double>(i) * (n - 1) / (res - 1)));
        };

        std::vector<uint8_t> weights;
        const size_t area = static_cast<size_t>(right - left) * (bottom - top);
        weights.reserve(area);
        std::vector<uint8_t> mask((area + 7) / 8, 0);
        size_t changed = 0;
        for (int y = top; y < bottom; ++y)
        {
            for (int x = left; x < right; ++x)
            {
                const uint8_t current = terrain.GetSplatmapWeight(x, y, layerIndex);
                weights.push_back(current);
                double amount = layer->placementStrength;
                if (center)
                {
                    const double distance = std::hypot(x - sx, y - sy) / radius;
                    if (distance >= 1.0)
                    {
                        continue;
                    }
                    // Keep the brush product in float before quantizing the final weight.
                    const float brushAmount = std::min(strength, 1.f) * m_brushSettings.strength *
                                              m_brushSettings.EvaluateFalloff(static_cast<float>(distance));
                    amount = static_cast<double>(brushAmount);
                }
                if (layer->useAutoPlacement)
                {
                    const int hx = heightIndex(x, hm.width), hy = heightIndex(y, hm.height);
                    const float height = hm.GetHeight(hx, hy) * hm.scale + terrain.position.y;
                    const float slope = CalculateTerrainSlope(hx, hy);
                    if (height < layer->minHeight || height > layer->maxHeight || slope < layer->minSlope ||
                        slope > layer->maxSlope)
                    {
                        continue;
                    }
                }
                const double desired = (center ? current : 0.0) + 255.0 * amount;
                const auto weight = static_cast<uint8_t>(std::lround(std::clamp(desired, 0.0, 255.0)));
                weights.back() = weight;
                if (weight != current)
                {
                    const auto bit = weights.size() - 1;
                    mask[bit / 8] |= static_cast<uint8_t>(1u << (bit % 8));
                    ++changed;
                }
            }
        }
        if (!changed)
        {
            m_paintMessage = "No texture weights changed. Check the mask and current coverage.";
            return;
        }
        BeginTerrainOperation(TerrainOperation::TEXTURE_PAINTING, center ? "texture stamp" : "automatic placement");
        auto& op = *m_currentOperation;
        op.channel = layerIndex;
        op.layer = layer->lifetime.token;
        op.changedMask = std::move(mask);
        op.resolution = res;
        op.affectedRegion = {static_cast<float>(left), static_cast<float>(top), static_cast<float>(right),
                             static_cast<float>(bottom)};
        op.undoData = std::move(weights);
        if (!ExchangePaint(op))
        {
            m_currentOperation.reset();
            return;
        }
        EndTerrainOperation();
        m_paintMessage = std::to_string(changed) + " texels changed on " + layer->name;
    }

    // --- Math helpers ---

    XMFLOAT3 TerrainEditor::CalculateTerrainNormal(int x, int y) const
    {
        if (!m_currentTerrain)
        {
            return {0.0f, 1.0f, 0.0f};
        }

        const auto& hm = m_currentTerrain->heightmap;
        size_t count = 0;
        if (!CheckedHeightmapSampleCount(hm.width, hm.height, count) || hm.heights.size() != count || hm.width < 2 ||
            hm.height < 2 || !std::isfinite(m_currentTerrain->size) || m_currentTerrain->size <= 0.0f || x < 0 ||
            x >= hm.width || y < 0 || y >= hm.height)
        {
            return {0.0f, 1.0f, 0.0f};
        }
        // One-sided differences at the edge avoid an artificial cliff down to zero.
        const int left = std::max(x - 1, 0), right = std::min(x + 1, hm.width - 1);
        const int top = std::max(y - 1, 0), bottom = std::min(y + 1, hm.height - 1);
        const double hL = hm.GetHeight(left, y), hR = hm.GetHeight(right, y);
        const double hD = hm.GetHeight(x, top), hU = hm.GetHeight(x, bottom);
        if (!std::isfinite(hL) || !std::isfinite(hR) || !std::isfinite(hD) || !std::isfinite(hU) ||
            !std::isfinite(hm.GetHeight(x, y)) || !std::isfinite(hm.scale))
        {
            return {0.0f, 1.0f, 0.0f};
        }

        const double scale = static_cast<double>(hm.scale) / m_currentTerrain->size;
        const double normalX = (hL - hR) * scale * (hm.width - 1) / (right - left);
        const double normalZ = (hD - hU) * scale * (hm.height - 1) / (bottom - top);
        const double length = std::hypot(normalX, 1.0, normalZ);
        return {static_cast<float>(normalX / length), static_cast<float>(1.0 / length),
                static_cast<float>(normalZ / length)};
    }

    float TerrainEditor::CalculateTerrainSlope(int x, int y) const
    {
        XMFLOAT3 normal = CalculateTerrainNormal(x, y);
        float dot = normal.y;
        return std::acos(std::clamp(dot, -1.0f, 1.0f)) * MathUtils::RAD_TO_DEG;
    }

    bool TerrainEditor::WorldToHeightmapCoords(const XMFLOAT3& worldPosition, int& outX, int& outY) const
    {
        if (!m_currentTerrain)
        {
            return false;
        }
        return TryTerrainCoordinate(worldPosition.x, m_currentTerrain->position.x, m_currentTerrain->size,
                                    m_currentTerrain->heightmap.width, outX) &&
               TryTerrainCoordinate(worldPosition.z, m_currentTerrain->position.z, m_currentTerrain->size,
                                    m_currentTerrain->heightmap.height, outY);
    }

    bool TerrainEditor::WorldToSplatmapCoords(const XMFLOAT3& worldPosition, int& outX, int& outY) const
    {
        if (!m_currentTerrain)
        {
            return false;
        }
        return TryTerrainCoordinate(worldPosition.x, m_currentTerrain->position.x, m_currentTerrain->size,
                                    m_currentTerrain->splatmapResolution, outX) &&
               TryTerrainCoordinate(worldPosition.z, m_currentTerrain->position.z, m_currentTerrain->size,
                                    m_currentTerrain->splatmapResolution, outY);
    }

    float TerrainEditor::GeneratePerlinNoise(float x, float y, float frequency) const
    {
        float fx = x * frequency;
        float fy = y * frequency;

        // Leave room for the neighboring cell before narrowing to int.
        if (!std::isfinite(fx) || !std::isfinite(fy) ||
            std::abs(static_cast<double>(fx)) >= (std::numeric_limits<int>::max)() ||
            std::abs(static_cast<double>(fy)) >= (std::numeric_limits<int>::max)())
        {
            return 0.0f;
        }
        int ix = static_cast<int>(std::floor(fx));
        int iy = static_cast<int>(std::floor(fy));
        float tx = fx - std::floor(fx);
        float ty = fy - std::floor(fy);

        tx = tx * tx * (3.0f - 2.0f * tx);
        ty = ty * ty * (3.0f - 2.0f * ty);

        auto hash = [](int xi, int yi) -> float
        {
            uint32_t n = static_cast<uint32_t>(xi) * 73856093u ^ static_cast<uint32_t>(yi) * 19349663u;
            n = (n << 13) ^ n;
            return 1.0f - static_cast<float>((n * (n * n * 15731 + 789221) + 1376312589) & 0x7fffffff) / 1073741824.0f;
        };

        float c00 = hash(ix, iy);
        float c10 = hash(ix + 1, iy);
        float c01 = hash(ix, iy + 1);
        float c11 = hash(ix + 1, iy + 1);

        float top = c00 + (c10 - c00) * tx;
        float bot = c01 + (c11 - c01) * tx;
        return top + (bot - top) * ty;
    }

    void TerrainEditor::ApplyHydraulicErosion(int x, int y, float strength)
    {
        if (!m_currentTerrain)
        {
            return;
        }

        auto& hm = m_currentTerrain->heightmap;
        if (x <= 0 || x >= hm.width - 1 || y <= 0 || y >= hm.height - 1)
        {
            return;
        }

        float center = hm.GetHeight(x, y);

        float minH = center;
        int minDx = 0, minDy = 0;
        for (int dy = -1; dy <= 1; ++dy)
        {
            for (int dx = -1; dx <= 1; ++dx)
            {
                if (dx == 0 && dy == 0)
                {
                    continue;
                }
                float h = hm.GetHeight(x + dx, y + dy);
                if (h < minH)
                {
                    minH = h;
                    minDx = dx;
                    minDy = dy;
                }
            }
        }

        float diff = center - minH;
        if (diff > 0.001f)
        {
            float transfer = diff * strength * 0.5f;
            hm.SetHeight(x, y, center - transfer);
            hm.SetHeight(x + minDx, y + minDy, minH + transfer);
        }
    }

} // namespace SparkEditor
