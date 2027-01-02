/**
 * @file ProceduralGenerator.h
 * @brief Procedural content generation framework with noise, dungeon, and WFC support
 * @author Spark Engine Team
 * @date 2026
 *
 * Provides procedural generation utilities for terrain heightmaps, cave systems,
 * dungeon layouts, and tile-based generation via Wave Function Collapse. Uses
 * seeded interpolated value or Perlin gradient noise for deterministic heightmaps.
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
#include <array>
#include <cmath>
#include <cstdint>
#include <deque>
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
        int octaves = 6;             ///< Number of noise octaves (detail layers)
        float frequency = 0.005f;    ///< Base frequency (lower = larger features)
        float lacunarity = 2.0f;     ///< Frequency multiplier per octave
        float gain = 0.5f;           ///< Amplitude multiplier per octave (persistence)
        float amplitude = 1.0f;      ///< Overall height scale
        float exponent = 1.0f;       ///< Power curve for redistribution (>1 = sharper peaks)
        bool usePerlinNoise = false; ///< Use gradient noise instead of the original interpolated value noise.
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
            {
                return DungeonTile::Wall;
            }
            const size_t index = static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(x);
            return index < tiles.size() ? tiles[index] : DungeonTile::Wall;
        }

        void SetTile(int x, int y, DungeonTile tile)
        {
            if (x < 0 || x >= width || y < 0 || y >= height)
            {
                return;
            }
            const size_t index = static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(x);
            if (index < tiles.size())
            {
                tiles[index] = tile;
            }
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
            {
                return -1;
            }
            const size_t index = static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(x);
            return index < tiles.size() ? tiles[index] : -1;
        }
    };

    /**
     * @brief Procedural content generation system
     *
     * Singleton providing noise-based heightmaps, dungeon layouts, and
     * Wave Function Collapse tile generation. All generation is deterministic
     * given the same seed. The caller serializes access to this singleton because
     * generation advances its owned random engine. Results own their allocations.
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
            SetSeed(seed);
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
            SeedNoise(seed);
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
            {
                return {};
            }
            std::vector<float> heightmap(cellCount, 0.0f);

            float maxVal = 0.0f;
            float minVal = 1e10f;

            for (int y = 0; y < height; ++y)
            {
                for (int x = 0; x < width; ++x)
                {
                    float value = 0.0f;
                    double freq = params.frequency;
                    float amp = params.amplitude;

                    for (int oct = 0; oct < params.octaves; ++oct)
                    {
                        const double nx = static_cast<double>(x) * freq + m_noisePhaseX;
                        const double ny = static_cast<double>(y) * freq + m_noisePhaseY;
                        const float noise = params.usePerlinNoise ? PerlinNoise2D(nx, ny) : SimplexNoise2D(nx, ny);
                        value += noise * amp;
                        freq *= params.lacunarity;
                        amp *= params.gain;
                    }

                    // Apply power curve
                    if (params.exponent != 1.0f)
                    {
                        value = std::pow(std::max(0.0f, value), params.exponent);
                    }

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
                {
                    h = (h - minVal) / range;
                }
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
            {
                return result;
            }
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
                    {
                        for (int rx = room.x; rx < room.x + room.width; ++rx)
                        {
                            result.SetTile(rx, ry, DungeonTile::Floor);
                        }
                    }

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
                            {
                                result.SetTile(x, cy + w, DungeonTile::Corridor);
                            }
                        }
                        int yStep = (ny > cy) ? 1 : -1;
                        for (int y = cy; y != ny; y += yStep)
                        {
                            for (int w = 0; w < params.corridorWidth; ++w)
                            {
                                result.SetTile(nx + w, y, DungeonTile::Corridor);
                            }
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
            {
                return result;
            }

            result.width = width;
            result.height = height;
            result.tiles.assign(cellCount, -1);
            if (rules.empty())
            {
                return result;
            }

            std::unordered_map<int, const WFCTileRule*> byId;
            std::vector<int> tileIds;
            for (const auto& rule : rules)
            {
                if (rule.tileId == -1 || !std::isfinite(rule.weight) || rule.weight < 0.0f ||
                    !byId.emplace(rule.tileId, &rule).second)
                {
                    return result;
                }
                tileIds.push_back(rule.tileId);
            }
            std::vector<std::vector<int>> possibilities(cellCount, tileIds);
            std::deque<size_t> pending;
            std::vector<uint8_t> inQueue(cellCount, 1);
            for (size_t i = 0; i < cellCount; ++i)
            {
                pending.push_back(i);
            }

            // Establish arc consistency before the first collapse, including domains
            // with several candidates. Every subsequent reduction schedules its cell.
            const auto stride = static_cast<size_t>(width);
            const auto propagate = [&]()
            {
                while (!pending.empty())
                {
                    const size_t index = pending.front();
                    pending.pop_front();
                    inQueue[index] = 0;
                    const size_t x = index % stride;
                    if ((x > 0 && !Propagate(possibilities, index, index - 1, &WFCTileRule::allowedLeft,
                                             &WFCTileRule::allowedRight, byId, pending, inQueue)) ||
                        (x + 1 < stride && !Propagate(possibilities, index, index + 1, &WFCTileRule::allowedRight,
                                                      &WFCTileRule::allowedLeft, byId, pending, inQueue)) ||
                        (index >= stride && !Propagate(possibilities, index, index - stride, &WFCTileRule::allowedUp,
                                                       &WFCTileRule::allowedDown, byId, pending, inQueue)) ||
                        (index + stride < cellCount &&
                         !Propagate(possibilities, index, index + stride, &WFCTileRule::allowedDown,
                                    &WFCTileRule::allowedUp, byId, pending, inQueue)))
                    {
                        return false;
                    }
                }
                return true;
            };

            if (!propagate())
            {
                return result;
            }

            for (int iter = 0; iter < maxIterations; ++iter)
            {
                // Stable row-major tie-breaking and candidate order avoid depending
                // on hash-container iteration or platform distribution algorithms.
                size_t best = cellCount;
                for (size_t i = 0; i < cellCount; ++i)
                {
                    if (possibilities[i].size() > 1 &&
                        (best == cellCount || possibilities[i].size() < possibilities[best].size()))
                    {
                        best = i;
                    }
                }
                if (best == cellCount)
                {
                    break;
                }

                auto& options = possibilities[best];
                double totalWeight = 0.0;
                for (int tile : options)
                {
                    totalWeight += byId.at(tile)->weight;
                }

                // A domain containing only zero-weight candidates has a uniform
                // fallback. An integer engine sample makes selection reproducible.
                const bool uniform = totalWeight == 0.0;
                if (uniform)
                {
                    totalWeight = static_cast<double>(options.size());
                }
                const double pick = (static_cast<double>(m_rng()) / 4294967296.0) * totalWeight;
                double cumulative = 0.0;
                int chosen = options.back();
                for (int tile : options)
                {
                    cumulative += uniform ? 1.0 : byId.at(tile)->weight;
                    if (cumulative > pick)
                    {
                        chosen = tile;
                        break;
                    }
                }
                options = {chosen};
                pending.push_back(best);
                inQueue[best] = 1;
                if (!propagate())
                {
                    return result;
                }
            }

            result.success = true;
            for (size_t i = 0; i < cellCount; ++i)
            {
                if (possibilities[i].size() == 1)
                {
                    result.tiles[i] = possibilities[i].front();
                }
                else
                {
                    result.success = false;
                }
            }
            return result;
        }

        /**
         * @brief Get status string for console/debug display
         * @return Formatted status string
         */
        std::string Console_GetStatus() const { return "ProceduralGenerator: seed=" + std::to_string(m_seed); }

      private:
        ProceduralGenerator() { SetSeed(m_seed); }

        static constexpr size_t GridCellCount(int width, int height)
        {
            constexpr int maxDimension = 16384;
            static_assert(SIZE_MAX / maxDimension >= maxDimension);
            if (width <= 0 || height <= 0 || width > maxDimension || height > maxDimension)
            {
                return 0;
            }
            return static_cast<size_t>(width) * static_cast<size_t>(height);
        }

        using AllowedTiles = std::unordered_set<int> WFCTileRule::*;

        // Generation-thread-only. Domains, queue and bitmap are owned by GenerateWFC.
        // Pruning preserves candidate order and queues every changed domain, even
        // when it still has multiple candidates. Queue nodes allocate as needed.
        static bool Propagate(std::vector<std::vector<int>>& possibilities, size_t source, size_t target,
                              AllowedTiles forward, AllowedTiles reverse,
                              const std::unordered_map<int, const WFCTileRule*>& byId, std::deque<size_t>& pending,
                              std::vector<uint8_t>& inQueue)
        {
            auto& domain = possibilities[target];
            const size_t previousSize = domain.size();
            std::erase_if(domain,
                          [&](int candidate)
                          {
                              const auto& reverseAllowed = byId.at(candidate)->*reverse;
                              return std::none_of(possibilities[source].begin(), possibilities[source].end(),
                                                  [&](int tile) {
                                                      return (byId.at(tile)->*forward).contains(candidate) &&
                                                             reverseAllowed.contains(tile);
                                                  });
                          });
            if (domain.empty())
            {
                return false;
            }
            if (domain.size() != previousSize && !inQueue[target])
            {
                pending.push_back(target);
                inQueue[target] = 1;
            }
            return true;
        }

        static uint32_t MixSeed(uint32_t value)
        {
            value = (value ^ (value >> 16)) * 0x7feb352du;
            value = (value ^ (value >> 15)) * 0x846ca68bu;
            return value ^ (value >> 16);
        }

        // Owns its permutation and bounded phases. Uses a separate engine so noise
        // initialization does not consume dungeon/WFC random samples. No allocation.
        void SeedNoise(uint32_t seed)
        {
            std::array<uint8_t, 256> permutation{};
            std::iota(permutation.begin(), permutation.end(), uint8_t{0});
            std::mt19937 noiseRng(seed);
            for (size_t i = permutation.size() - 1; i > 0; --i)
            {
                const size_t selected = static_cast<size_t>(noiseRng()) % (i + 1);
                std::swap(permutation[i], permutation[selected]);
            }
            for (size_t i = 0; i < m_permutation.size(); ++i)
            {
                m_permutation[i] = permutation[i & 255];
            }
            m_noisePhaseX = static_cast<double>(MixSeed(seed) & 0xffffu) / 2048.0;
            m_noisePhaseY = static_cast<double>(MixSeed(seed ^ 0x9e3779b9u) & 0xffffu) / 2048.0;
        }

        float SimplexNoise2D(double x, double y) const { return LatticeNoise(x, y, false); }
        float PerlinNoise2D(double x, double y) const { return LatticeNoise(x, y, true); }

        /** @brief Smooth interpolated lattice noise, read-only and allocation-free.
         * Double coordinates preserve fractional samples at every seed. Wrapping
         * the integer lattice before conversion also handles extreme finite input
         * without floating-to-integer overflow. Non-finite samples return zero.
         */
        float LatticeNoise(double x, double y, bool gradient) const
        {
            if (!std::isfinite(x) || !std::isfinite(y))
            {
                return 0.0f;
            }
            const double floorX = std::floor(x);
            const double floorY = std::floor(y);
            const auto latticeIndex = [](double value)
            {
                const double wrapped = std::fmod(value, 256.0);
                return static_cast<size_t>(wrapped < 0.0 ? wrapped + 256.0 : wrapped);
            };
            const size_t ix = latticeIndex(floorX);
            const size_t iy = latticeIndex(floorY);
            const double fx = x - floorX;
            const double fy = y - floorY;
            const auto fade = [gradient](double t)
            { return gradient ? t * t * t * (t * (t * 6 - 15) + 10) : t * t * (3 - 2 * t); };
            const double sx = fade(fx);
            const double sy = fade(fy);
            const auto sample = [&](size_t dx, size_t dy)
            {
                const auto hash = m_permutation[m_permutation[ix + dx] + iy + dy];
                if (!gradient)
                {
                    return static_cast<double>(hash) / 255.0;
                }
                // Eight unit gradients. Map their signed contributions to a
                // nonnegative range before applying the heightmap power curve.
                constexpr double diagonal = 0.7071067811865475;
                constexpr double directions[8][2] = {{1, 0},
                                                     {0, 1},
                                                     {-1, 0},
                                                     {0, -1},
                                                     {diagonal, diagonal},
                                                     {-diagonal, diagonal},
                                                     {-diagonal, -diagonal},
                                                     {diagonal, -diagonal}};
                const auto& direction = directions[hash & 7];
                return 0.5 + 0.5 * diagonal * (direction[0] * (fx - dx) + direction[1] * (fy - dy));
            };
            const double n00 = sample(0, 0);
            const double n10 = sample(1, 0);
            const double n01 = sample(0, 1);
            const double n11 = sample(1, 1);
            const double nx0 = n00 + sx * (n10 - n00);
            const double nx1 = n01 + sx * (n11 - n01);
            return static_cast<float>(nx0 + sy * (nx1 - nx0));
        }

        bool m_initialized = false;
        uint32_t m_seed = 42;
        std::mt19937 m_rng;
        std::array<uint8_t, 512> m_permutation{};
        double m_noisePhaseX = 0.0;
        double m_noisePhaseY = 0.0;
    };

} // namespace Spark::Procedural
