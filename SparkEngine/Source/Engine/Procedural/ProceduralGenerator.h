/**
 * @file ProceduralGenerator.h
 * @brief Procedural content generation framework with noise, dungeon, and WFC support
 * @author Spark Engine Team
 * @date 2026
 *
 * Provides procedural generation utilities for terrain heightmaps, cave systems,
 * dungeon layouts, and tile-based generation via Wave Function Collapse. Uses
 * FastNoiseLite (already bundled) for noise generation with seed-based determinism.
 *
 * ## Usage
 * @code
 *   auto& gen = Spark::Procedural::ProceduralGenerator::GetInstance();
 *   gen.Initialize(42); // seed
 *
 *   // Generate a noise-based heightmap
 *   auto heightmap = gen.GenerateHeightmap(256, 256, {
 *       .octaves = 6, .frequency = 0.005f, .lacunarity = 2.0f, .gain = 0.5f
 *   });
 *
 *   // Generate a dungeon layout
 *   auto dungeon = gen.GenerateDungeon(50, 50, {
 *       .roomMinSize = 4, .roomMaxSize = 10, .maxRooms = 12
 *   });
 *
 *   // Generate using WFC
 *   auto tiles = gen.GenerateWFC(20, 20, tileRules);
 * @endcode
 */

#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <numeric>
#include <random>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace Spark::Procedural
{

    /**
     * @brief Parameters for fractal noise heightmap generation
     */
    struct HeightmapParams
    {
        int octaves = 6;          ///< Number of noise octaves (detail layers)
        float frequency = 0.005f; ///< Base frequency (lower = larger features)
        float lacunarity = 2.0f;  ///< Frequency multiplier per octave
        float gain = 0.5f;        ///< Amplitude multiplier per octave (persistence)
        float amplitude = 1.0f;   ///< Overall height scale
        float exponent = 1.0f;    ///< Power curve for redistribution (>1 = sharper peaks)
    };

    /**
     * @brief Parameters for dungeon generation
     */
    struct DungeonParams
    {
        int roomMinSize = 4;   ///< Minimum room dimension
        int roomMaxSize = 10;  ///< Maximum room dimension
        int maxRooms = 12;     ///< Maximum number of rooms to place
        int corridorWidth = 1; ///< Corridor width in tiles
    };

    /**
     * @brief A room in a generated dungeon
     */
    struct DungeonRoom
    {
        int x = 0, y = 0;          ///< Top-left corner
        int width = 0, height = 0; ///< Dimensions
        int centerX() const { return x + width / 2; }
        int centerY() const { return y + height / 2; }

        bool Overlaps(const DungeonRoom& other, int padding = 1) const
        {
            return !(x - padding >= other.x + other.width || x + width + padding <= other.x ||
                     y - padding >= other.y + other.height || y + height + padding <= other.y);
        }
    };

    /**
     * @brief Tile types for dungeon generation
     */
    enum class DungeonTile : uint8_t
    {
        Wall = 0,
        Floor = 1,
        Corridor = 2,
        Door = 3,
    };

    /**
     * @brief Result of a dungeon generation
     */
    struct DungeonResult
    {
        int width = 0;
        int height = 0;
        std::vector<DungeonTile> tiles; ///< Row-major tile grid
        std::vector<DungeonRoom> rooms;

        DungeonTile GetTile(int x, int y) const
        {
            if (x < 0 || x >= width || y < 0 || y >= height)
                return DungeonTile::Wall;
            const size_t index = static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(x);
            return index < tiles.size() ? tiles[index] : DungeonTile::Wall;
        }

        void SetTile(int x, int y, DungeonTile tile)
        {
            if (x < 0 || x >= width || y < 0 || y >= height)
                return;
            const size_t index = static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(x);
            if (index < tiles.size())
                tiles[index] = tile;
        }
    };

    /**
     * @brief Adjacency rules for Wave Function Collapse
     */
    struct WFCTileRule
    {
        int tileId = 0;
        float weight = 1.0f;                  ///< Relative probability
        std::unordered_set<int> allowedRight; ///< Tile IDs allowed to the right
        std::unordered_set<int> allowedDown;  ///< Tile IDs allowed below
        std::unordered_set<int> allowedLeft;  ///< Tile IDs allowed to the left
        std::unordered_set<int> allowedUp;    ///< Tile IDs allowed above
    };

    /**
     * @brief Result of Wave Function Collapse generation
     */
    struct WFCResult
    {
        int width = 0;
        int height = 0;
        std::vector<int> tiles; ///< Row-major tile IDs (-1 = unresolved/contradiction)
        bool success = false;   ///< false if a contradiction occurred

        int GetTile(int x, int y) const
        {
            if (x < 0 || x >= width || y < 0 || y >= height)
                return -1;
            const size_t index = static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(x);
            return index < tiles.size() ? tiles[index] : -1;
        }
    };

    /**
     * @brief Procedural content generation system
     *
     * Singleton providing noise-based heightmaps, dungeon layouts, and
     * Wave Function Collapse tile generation. All generation is deterministic
     * given the same seed.
     */
    class ProceduralGenerator
    {
      public:
        /**
         * @brief Get the singleton instance
         * @return Reference to the ProceduralGenerator
         */
        static ProceduralGenerator& GetInstance()
        {
            static ProceduralGenerator instance;
            return instance;
        }

        /**
         * @brief Initialize with a seed
         * @param seed Random seed for deterministic generation
         */
        void Initialize(uint32_t seed = 42)
        {
            m_seed = seed;
            m_rng.seed(seed);
            m_initialized = true;
        }

        /**
         * @brief Shut down the generator
         */
        void Shutdown() { m_initialized = false; }

        /**
         * @brief Set the random seed
         * @param seed New seed value
         */
        void SetSeed(uint32_t seed)
        {
            m_seed = seed;
            m_rng.seed(seed);
        }

        /**
         * @brief Get the current seed
         * @return Current seed value
         */
        uint32_t GetSeed() const { return m_seed; }

        /**
         * @brief Generate a noise-based heightmap
         * @param width Map width in samples
         * @param height Map height in samples
         * @param params Noise parameters
         * @return Vector of height values in [0, 1] range, row-major
         */
        std::vector<float> GenerateHeightmap(int width, int height, const HeightmapParams& params = {})
        {
            const size_t cellCount = GridCellCount(width, height);
            if (cellCount == 0)
                return {};
            std::vector<float> heightmap(cellCount, 0.0f);

            float maxVal = 0.0f;
            float minVal = 1e10f;

            for (int y = 0; y < height; ++y)
            {
                for (int x = 0; x < width; ++x)
                {
                    float value = 0.0f;
                    float freq = params.frequency;
                    float amp = params.amplitude;

                    for (int oct = 0; oct < params.octaves; ++oct)
                    {
                        float nx = static_cast<float>(x) * freq;
                        float ny = static_cast<float>(y) * freq;
                        float noise = SimplexNoise2D(nx + static_cast<float>(m_seed), ny + static_cast<float>(m_seed));
                        value += noise * amp;
                        freq *= params.lacunarity;
                        amp *= params.gain;
                    }

                    // Apply power curve
                    if (params.exponent != 1.0f)
                        value = std::pow(std::max(0.0f, value), params.exponent);

                    heightmap[static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(x)] = value;
                    maxVal = std::max(maxVal, value);
                    minVal = std::min(minVal, value);
                }
            }

            // Normalize to [0, 1]
            float range = maxVal - minVal;
            if (range > 1e-6f)
            {
                for (auto& h : heightmap)
                    h = (h - minVal) / range;
            }

            return heightmap;
        }

        /**
         * @brief Generate a dungeon layout using BSP-like room placement
         * @param width Grid width
         * @param height Grid height
         * @param params Dungeon parameters
         * @return DungeonResult with tile grid and room list
         */
        DungeonResult GenerateDungeon(int width, int height, const DungeonParams& params = {})
        {
            DungeonResult result;
            const size_t cellCount = GridCellCount(width, height);
            if (cellCount == 0)
                return result;
            result.width = width;
            result.height = height;
            result.tiles.assign(cellCount, DungeonTile::Wall);

            std::uniform_int_distribution<int> sizeDist(params.roomMinSize, params.roomMaxSize);

            for (int attempt = 0;
                 attempt < params.maxRooms * 3 && static_cast<int>(result.rooms.size()) < params.maxRooms; ++attempt)
            {
                DungeonRoom room;
                room.width = sizeDist(m_rng);
                room.height = sizeDist(m_rng);

                std::uniform_int_distribution<int> xDist(1, std::max(1, width - room.width - 1));
                std::uniform_int_distribution<int> yDist(1, std::max(1, height - room.height - 1));
                room.x = xDist(m_rng);
                room.y = yDist(m_rng);

                // Check overlap with existing rooms
                bool overlaps = false;
                for (const auto& existing : result.rooms)
                {
                    if (room.Overlaps(existing, 2))
                    {
                        overlaps = true;
                        break;
                    }
                }

                if (!overlaps)
                {
                    // Carve room
                    for (int ry = room.y; ry < room.y + room.height; ++ry)
                        for (int rx = room.x; rx < room.x + room.width; ++rx)
                            result.SetTile(rx, ry, DungeonTile::Floor);

                    // Connect to previous room with an L-shaped corridor
                    if (!result.rooms.empty())
                    {
                        const auto& prev = result.rooms.back();
                        int cx = prev.centerX();
                        int cy = prev.centerY();
                        int nx = room.centerX();
                        int ny = room.centerY();

                        // Horizontal then vertical
                        int xStep = (nx > cx) ? 1 : -1;
                        for (int x = cx; x != nx; x += xStep)
                        {
                            for (int w = 0; w < params.corridorWidth; ++w)
                                result.SetTile(x, cy + w, DungeonTile::Corridor);
                        }
                        int yStep = (ny > cy) ? 1 : -1;
                        for (int y = cy; y != ny; y += yStep)
                        {
                            for (int w = 0; w < params.corridorWidth; ++w)
                                result.SetTile(nx + w, y, DungeonTile::Corridor);
                        }
                    }

                    result.rooms.push_back(room);
                }
            }

            return result;
        }

        /**
         * @brief Generate tiles using Wave Function Collapse
         * @param width Grid width
         * @param height Grid height
         * @param rules Adjacency rules for each tile type
         * @param maxIterations Maximum collapse iterations before giving up
         * @return WFCResult with resolved tile grid
         */
        WFCResult GenerateWFC(int width, int height, const std::vector<WFCTileRule>& rules, int maxIterations = 10000)
        {
            WFCResult result;
            const size_t cellCount = GridCellCount(width, height);
            if (cellCount == 0)
                return result;

            result.width = width;
            result.height = height;
            result.tiles.assign(cellCount, -1);
            if (rules.empty())
                return result;

            std::unordered_map<int, const WFCTileRule*> byId;
            std::vector<int> tileIds;
            for (const auto& rule : rules)
            {
                if (rule.tileId == -1 || !byId.emplace(rule.tileId, &rule).second)
                    return result;
                tileIds.push_back(rule.tileId);
            }
            std::vector<std::vector<int>> possibilities(cellCount, tileIds);
            std::vector<size_t> pending;
            if (tileIds.size() == 1)
            {
                pending.resize(cellCount);
                std::iota(pending.begin(), pending.end(), size_t{0});
            }

            const size_t stride = static_cast<size_t>(width);
            for (int iter = 0;; ++iter)
            {
                // Each cell becomes a singleton once. Check all four directions, even
                // against resolved neighbors, so both sides of every edge must agree.
                while (!pending.empty())
                {
                    const size_t index = pending.back();
                    pending.pop_back();
                    const int tile = possibilities[index].front();
                    result.tiles[index] = tile;
                    const auto& rule = *byId.at(tile);
                    const size_t x = index % stride;
                    if ((x > 0 && !Propagate(possibilities, index - 1, rule.allowedLeft, pending)) ||
                        (x + 1 < stride && !Propagate(possibilities, index + 1, rule.allowedRight, pending)) ||
                        (index >= stride && !Propagate(possibilities, index - stride, rule.allowedUp, pending)) ||
                        (index + stride < cellCount &&
                         !Propagate(possibilities, index + stride, rule.allowedDown, pending)))
                        return result;
                }

                if (iter >= maxIterations)
                    break;

                // Choose a cell of minimum non-singleton entropy.
                size_t best = cellCount;
                for (size_t i = 0; i < cellCount; ++i)
                {
                    if (possibilities[i].size() > 1 &&
                        (best == cellCount || possibilities[i].size() < possibilities[best].size()))
                        best = i;
                }
                if (best == cellCount)
                    break;

                auto& options = possibilities[best];
                float totalWeight = 0.0f;
                for (int tile : options)
                    totalWeight += byId.at(tile)->weight;

                const float pick = std::uniform_real_distribution<float>(0.0f, totalWeight)(m_rng);
                float cumulative = 0.0f;
                int chosen = options.front();
                for (int tile : options)
                {
                    cumulative += byId.at(tile)->weight;
                    if (cumulative >= pick)
                    {
                        chosen = tile;
                        break;
                    }
                }
                options = {chosen};
                pending.push_back(best);
            }

            // Only fully propagated singletons have a tile ID. Exhausting the
            // iteration budget with any unresolved domain is a failed collapse.
            result.success = std::find(result.tiles.begin(), result.tiles.end(), -1) == result.tiles.end();
            return result;
        }

        /**
         * @brief Get status string for console/debug display
         * @return Formatted status string
         */
        std::string Console_GetStatus() const { return "ProceduralGenerator: seed=" + std::to_string(m_seed); }

      private:
        ProceduralGenerator() = default;

        static constexpr size_t GridCellCount(int width, int height)
        {
            constexpr int maxDimension = 16384;
            static_assert(SIZE_MAX / maxDimension >= maxDimension);
            if (width <= 0 || height <= 0 || width > maxDimension || height > maxDimension)
                return 0;
            return static_cast<size_t>(width) * static_cast<size_t>(height);
        }

        static bool Propagate(std::vector<std::vector<int>>& possibilities, size_t index,
                              const std::unordered_set<int>& allowed, std::vector<size_t>& pending)
        {
            auto& domain = possibilities[index];
            if (domain.size() == 1)
                return allowed.contains(domain.front());

            std::erase_if(domain, [&allowed](int tile) { return !allowed.contains(tile); });
            if (domain.size() == 1)
                pending.push_back(index);
            return !domain.empty();
        }

        /**
         * @brief Simple 2D simplex-like noise using value noise with smoothstep
         *
         * Not a true simplex implementation but sufficient for procedural generation.
         * For production quality, use FastNoiseLite via the bundled header.
         */
        static float SimplexNoise2D(float x, float y)
        {
            // Hash-based value noise with cosine interpolation
            auto hash = [](int ix, int iy) -> float
            {
                uint32_t h = static_cast<uint32_t>(ix) * 374761393u + static_cast<uint32_t>(iy) * 668265263u;
                h = (h ^ (h >> 13)) * 1274126177u;
                h = h ^ (h >> 16);
                return static_cast<float>(h & 0x7FFFFFFF) / static_cast<float>(0x7FFFFFFF);
            };

            int ix = static_cast<int>(std::floor(x));
            int iy = static_cast<int>(std::floor(y));
            float fx = x - static_cast<float>(ix);
            float fy = y - static_cast<float>(iy);

            // Smoothstep interpolation
            float sx = fx * fx * (3.0f - 2.0f * fx);
            float sy = fy * fy * (3.0f - 2.0f * fy);

            float n00 = hash(ix, iy);
            float n10 = hash(ix + 1, iy);
            float n01 = hash(ix, iy + 1);
            float n11 = hash(ix + 1, iy + 1);

            float nx0 = n00 + sx * (n10 - n00);
            float nx1 = n01 + sx * (n11 - n01);

            return nx0 + sy * (nx1 - nx0);
        }

        bool m_initialized = false;
        uint32_t m_seed = 42;
        std::mt19937 m_rng;
    };

} // namespace Spark::Procedural
