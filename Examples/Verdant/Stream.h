/**
 * @file Stream.h
 * @brief Verdant's rolling forest. Render thread owns Update, Report and the upload snapshot.
 * One worker builds immutable 20 m tiles. The cache and request queue are bounded at construction.
 * Only a cold start, teleport or an outrun prefetch needs to wait for generation.
 */
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <iostream>
#include <limits>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <vector>

namespace Verdant
{
    struct Plant
    {
        float x, z, seed, scale;
        bool operator==(const Plant&) const = default;
    };
    static_assert(sizeof(Plant) == 16);

    class WorldStream
    {
        struct Key
        {
            int x, z;
            bool operator==(const Key&) const = default;
        };

        // A smaller window for ground cover keeps fine detail dense near the camera. Both windows
        // use the same tile boundaries. The last three columns feather out the authored grove.
        struct Layer
        {
            int perTile, columns, width;
            float halfX, halfZ, centerZ;
        };
        static constexpr Layer Layers[] = {{8, 3, 8, 67, 62, 25}, {1, 1, 8, 13, 50, 24},
                                           {64, 8, 4, 16, 46, 17}, {96, 12, 4, 11, 46, 17},
                                           {256, 16, 4, 8, 46, 17}, {16, 4, 4, 7, 46, 17}};
        static constexpr int CacheWidth = 10;
        static constexpr int Capacity = CacheWidth * CacheWidth;
        static constexpr float Metres = 20;
        struct Tile
        {
            Key key{};
            bool loaded = false, prefetched = false;
            std::array<Plant, 8 + 1 + 64 + 96 + 256 + 16> plants{};
        };

        static int Center(float value)
        {
            const double tile = std::floor(double(value) / Metres + .5);
            if (!std::isfinite(tile) || std::abs(tile) > std::numeric_limits<int>::max() - CacheWidth)
                throw std::out_of_range("Invalid Verdant camera position");
            return static_cast<int>(tile);
        }

        // World coordinates determine both slots. Crossing an edge only replaces the leaving strip.
        static int Slot(Key key, int width)
        {
            const auto wrap = [width](int i) { return (i % width + width) % width; };
            return wrap(key.z) * width + wrap(key.x);
        }

        static bool Inside(Key key, Key center, int width)
        {
            return key.x >= center.x - width / 2 && key.x < center.x + width / 2 &&
                   key.z >= center.z - width / 2 && key.z < center.z + width / 2;
        }

        static uint32_t Mix(uint32_t n)
        {
            n = (n ^ (n >> 16)) * 0x7feb352du;
            n = (n ^ (n >> 15)) * 0x846ca68bu;
            return n ^ (n >> 16);
        }

        static Tile Generate(Key key)
        {
            Tile tile{key, true};
            uint32_t state = Mix(Mix(uint32_t(key.x)) ^ (uint32_t(key.z) * 0x9e3779b9u));
            const auto random = [&state]() { return float(Mix(++state) >> 8) * 0x1p-24f; };
            auto out = tile.plants.begin();
            for (const auto& layer : Layers)
            {
                const int rows = (layer.perTile + layer.columns - 1) / layer.columns;
                // Eight hardwoods in nine cells, with a different opening in each tile.
                const int skip = layer.perTile == 8 ? int(random() * 9) : layer.perTile;
                for (int i = 0; i < layer.perTile; ++i)
                {
                    const int cell = i + (i >= skip);
                    const float u = (cell % layer.columns + .12f + .76f * random()) / layer.columns;
                    const float v = (cell / layer.columns + .12f + .76f * random()) / rows;
                    const float x = key.x * Metres + u * Metres;
                    const float z = key.z * Metres + v * Metres;
                    const float edge = std::max(std::abs(x) - layer.halfX, std::abs(z - layer.centerZ) - layer.halfZ);
                    const float scale = .83f + .34f * random();
                    *out++ = {x, z, 65536 * random(), edge > 8 * random() - 4 ? scale : 0.f};
                }
            }
            return tile;
        }

        void Produce()
        {
            std::unique_lock lock(m_mutex);
            while (true)
            {
                m_cv.wait(lock, [this] { return m_stop || m_finished < m_queued; });
                if (m_stop)
                    return;
                const auto epoch = m_epoch;
                const Key key = m_queue[m_finished];
                lock.unlock();
                auto tile = Generate(key);
                lock.lock();
                if (epoch != m_epoch)
                    continue; // An old prefetch must never replace a tile at a new destination.
                tile.prefetched = m_finished >= m_required;
                m_cache[Slot(key, CacheWidth)] = tile;
                ++m_generated;
                ++m_finished;
                if (m_finished == m_required || m_finished == m_queued)
                    m_cv.notify_all();
            }
        }

        void Request(int width)
        {
            for (int z = m_center.z - width / 2; z < m_center.z + width / 2; ++z)
            {
                for (int x = m_center.x - width / 2; x < m_center.x + width / 2; ++x)
                {
                    const Key key{x, z};
                    if (width == CacheWidth && Inside(key, m_center, 8))
                        continue;
                    auto& tile = m_cache[Slot(key, CacheWidth)];
                    if (!tile.loaded)
                        m_queue[m_queued++] = key;
                    else if (width == 8 && tile.prefetched)
                    {
                        tile.prefetched = false;
                        ++m_prefetchHits;
                    }
                }
            }
        }

        void Publish()
        {
            for (const auto& tile : m_cache)
            {
                if (!tile.loaded || !Inside(tile.key, m_center, 8))
                    continue;
                auto source = tile.plants.begin();
                auto target = m_plants.begin();
                for (const auto& layer : Layers)
                {
                    if (Inside(tile.key, m_center, layer.width))
                        std::copy_n(source, layer.perTile, target + Slot(tile.key, layer.width) * layer.perTile);
                    source += layer.perTile;
                    target += layer.perTile * layer.width * layer.width;
                }
            }
        }

        friend void CheckStream();
        std::mutex m_mutex;
        std::condition_variable m_cv;
        bool m_stop = false;
        Key m_center{};
        std::vector<Tile> m_cache = std::vector<Tile>(Capacity);
        std::array<Key, Capacity> m_queue{};
        int m_queued = 0, m_required = 0, m_finished = 0;
        uint64_t m_epoch = 0, m_generated = 0, m_evicted = 0, m_prefetchHits = 0, m_waits = 0;
        std::vector<Plant> m_plants = std::vector<Plant>(512 + 64 + 1024 + 1536 + 4096 + 256);
        std::thread m_worker;

      public:
        WorldStream() : m_worker([this] { Produce(); }) {}
        ~WorldStream()
        {
            {
                std::lock_guard lock(m_mutex);
                m_stop = true;
            }
            m_cv.notify_all();
            m_worker.join();
        }

        /// Copy this snapshot to a fenced frame slot before the next Update.
        const std::vector<Plant>& Update(float x, float z)
        {
            const Key center{Center(x), Center(z)};
            if (m_epoch && center == m_center)
                return m_plants;
            std::unique_lock lock(m_mutex);
            ++m_epoch;
            m_center = center;
            for (auto& tile : m_cache)
            {
                if (tile.loaded && !Inside(tile.key, center, CacheWidth))
                {
                    tile.loaded = false;
                    ++m_evicted;
                }
            }
            m_finished = m_queued = 0;
            Request(8);
            m_required = m_queued;
            Request(CacheWidth);
            m_cv.notify_all();
            if (m_required)
            {
                ++m_waits;
                m_cv.wait(lock, [this] { return m_finished >= m_required; });
            }
            Publish();
            return m_plants;
        }

        void Report()
        {
            std::unique_lock lock(m_mutex);
            m_cv.wait(lock, [this] { return m_finished == m_queued; });
            const auto resident = std::count_if(m_cache.begin(), m_cache.end(), [](const Tile& t) { return t.loaded; });
            std::cout << "stream tile_m=" << Metres << " center=" << m_center.x << ',' << m_center.z
                      << " windows=" << m_epoch << " generated=" << m_generated << " evicted=" << m_evicted
                      << " resident=" << resident << '/' << Capacity << " prefetch_hits=" << m_prefetchHits
                      << " demand_waits=" << m_waits << '\n';
        }
    };

    /// Release-mode acceptance check. Exercise the production worker, queue and actual upload records.
    inline void CheckStream()
    {
        WorldStream world;
        const auto settle = [&]
        {
            std::unique_lock lock(world.m_mutex);
            world.m_cv.wait(lock, [&] { return world.m_finished == world.m_queued; });
            const auto count = std::count_if(world.m_cache.begin(), world.m_cache.end(),
                                             [](const auto& tile) { return tile.loaded; });
            if (count != 100 || world.m_generated != world.m_evicted + 100)
                throw std::runtime_error("Verdant lost or leaked resident tiles");
        };
        const auto visit = [&](float x, float z, int cx, int cz)
        {
            const auto& plants = world.Update(x, z);
            if (world.m_center != WorldStream::Key{cx, cz} || plants.size() != 7488)
                throw std::runtime_error("Wrong Verdant stream window or record count");
            for (size_t i = 0; i < plants.size(); ++i)
            {
                const auto& p = plants[i];
                const int radius = i < 576 ? 4 : 2;
                if (!(p.x >= (cx - radius) * 20 && p.x < (cx + radius) * 20 && p.z >= (cz - radius) * 20 &&
                      p.z < (cz + radius) * 20 && p.seed >= 0 && p.seed < 65536 && p.scale >= 0 && p.scale <= 1.17f))
                    throw std::runtime_error("Stale or invalid plant in Verdant upload");
                if (std::abs(p.x) > 72 && !(p.scale > 0))
                    throw std::runtime_error("Missing Verdant vegetation outside the authored grove");
            }
        };
        visit(-10.f, 9.999f, 0, 0);
        const auto origin = world.m_plants;
        settle();
        visit(-10.001f, 10.f, -1, 1);
        if (world.m_prefetchHits != 15 || world.m_waits != 1)
            throw std::runtime_error("Diagonal step missed prefetched Verdant tiles");
        for (size_t i = 0; i < origin.size(); ++i)
        {
            const float limit = i < 576 ? 80.f : 40.f;
            const auto& p = origin[i];
            if (p.x < limit - 20 && p.z >= 20 - limit && world.m_plants[i] != p)
                throw std::runtime_error("Verdant changed a retained plant at a tile boundary");
        }
        for (int i = -128; i <= 128; ++i)
            visit(i * 20.f, -i * 20.f, i, -i);
        for (int i = 127; i >= 0; --i)
            visit(i * 20.f, -i * 20.f, i, -i);
        if (origin != world.m_plants || !world.m_evicted)
            throw std::runtime_error("Verdant reversal changed regenerated plants");
        visit(-4000, -6000, -200, -300);
        const auto remote = world.m_plants;
        visit(4000, 6000, 200, 300);
        if (remote.front().seed == world.m_plants.front().seed)
            throw std::runtime_error("Verdant remote tiles repeated a seed pattern");
        visit(-4000, -6000, -200, -300);
        if (remote != world.m_plants)
            throw std::runtime_error("Verdant teleport restored a different forest");
        settle();
        world.Report();
        std::cout << "Verdant stream check passed (boundaries, prefetch, travel, reversal and teleport)\n";
    }
} // namespace Verdant
