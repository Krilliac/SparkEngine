#pragma once
#include "Habitat.h"
#include <chrono>
#include <compare>
#include <condition_variable>
#include <cstring>
#include <exception>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <thread>

namespace Genesis::Alpine
{
    // Pages own local float coordinates. Only the origin is subtracted in double before drawing.
    struct Tile
    {
        int x, z, lod;
        unsigned stitch;
        int Width() const { return 8 << lod; }
        auto operator<=>(const Tile&) const = default;
    };

    struct View
    {
        double x, z, clearance;
        static View FromEye(double x, double y, double z)
        {
            return {x, z, .61 * std::abs(y - std::max(0., Ground(x, z)))};
        }
        double Distance(int a, int b, int size) const
        {
            const double u = x - std::clamp(x, double(a), double(a + size));
            const double v = z - std::clamp(z, double(b), double(b + size));
            return u * u + v * v + clearance * clearance;
        }
        bool Split(int a, int b, int size) const { return Distance(a, b, size) < double(size) * size; }
        void Select(int a, int b, int lod, std::vector<Tile>& leaves) const
        {
            const int size = 8 << lod;
            if (lod && Split(a, b, size))
            {
                for (int dz : {0, size / 2})
                    for (int dx : {0, size / 2})
                        Select(a + dx, b + dz, lod - 1, leaves);
                return;
            }
            // A radius of one tile guarantees a 2:1 balanced quadtree. Test the neighbouring
            // parent's split decision to identify edges sharing a coarser sample grid.
            auto coarse = [&](int i, int j)
            {
                const int span = 2 * size;
                return lod < 11 &&
                       !Split(int(std::floor(double(i) / span)) * span, int(std::floor(double(j) / span)) * span, span);
            };
            unsigned edges = (coarse(a - 1, b) ? 1u : 0u) | (coarse(a + size, b) ? 2u : 0u) |
                             (coarse(a, b - 1) ? 4u : 0u) | (coarse(a, b + size) ? 8u : 0u);
            if (lod < 11 && Habitat::Segments(lod + 1) == 2 * Habitat::Segments(lod))
                edges = 0; // Equal sample spacing across this transition.
            leaves.push_back({a, b, lod, edges});
        }
        void Collect(std::vector<Tile>& leaves) const
        {
            for (int b : {-16384, 0})
                for (int a : {-16384, 0})
                    Select(a, b, 11, leaves);
        }
    };

    struct Page
    {
        Mesh land, city, forest, flora;
        Habitat counts;
        float minX = 0, minZ = 0, maxX = 0, maxZ = 0;

        bool InWindRange(float dx, float dz) const
        {
            // Include overhanging crowns. Test in the same float space as the vertex shader input.
            return minX + dx < 120 && maxX + dx > -120 && minZ + dz < 120 && maxZ + dz > -120;
        }

        size_t Storage() const
        {
            return sizeof(Page) +
                   (land.capacity() + city.capacity() + forest.capacity() + flora.capacity()) * sizeof(Vertex);
        }

        // Cover the missing interior with one fan. Retain exactly the same boundary samples
        // and stitch as a resident page, including on partially streamed mixed-LOD frames.
        static void Cover(Mesh& mesh, Tile key)
        {
            const int n = Habitat::Segments(key.lod);
            const float step = float(key.Width()) / n;
            auto sample = [&](int i, int j)
            {
                const float u = i * step, v = j * step;
                const float y = Elevation(key.x + u, key.z + v);
                return Vertex{{u, y, v}, 0, Y, Earth(key.x + u, y, key.z + v, 1)};
            };
            const Vertex center = sample(n / 2, n / 2);
            mesh.clear();
            mesh.reserve(12 * n);
            for (unsigned edge = 0; edge < 4; ++edge)
            {
                const int fixed = (edge & 1) ? n : 0;
                auto at = [&](int i) { return edge < 2 ? sample(fixed, i) : sample(i, fixed); };
                const int stride = (key.stitch & (1u << edge)) ? 2 : 1;
                Vertex prev = at(0);
                for (int i = stride; i <= n; i += stride)
                {
                    Vertex next = at(i);
                    Vertex a = prev, b = next, c = center;
                    if (edge == 1 || edge == 2)
                        std::swap(a, b);
                    a.n = b.n = c.n = Unit(Cross(b.p - a.p, c.p - a.p));
                    mesh.insert(mesh.end(), {a, b, c});
                    prev = next;
                }
            }
        }

        template <int N> static void Terrain(Mesh& mesh, Tile key)
        {
            const float step = float(key.Width()) / N;
            float h[N + 3][N + 3];
            Vertex grid[N + 1][N + 1];
            for (int j = 0; j <= N + 2; ++j)
                for (int i = 0; i <= N + 2; ++i)
                    h[j][i] = Elevation(key.x + (i - 1) * step, key.z + (j - 1) * step);
            for (int j = 0; j <= N; ++j)
                for (int i = 0; i <= N; ++i)
                {
                    auto& v = grid[j][i];
                    v.p = {i * step, h[j + 1][i + 1], j * step};
                    float dx = h[j + 1][i] - h[j + 1][i + 2];
                    float dz = h[j][i + 1] - h[j + 2][i + 1];
                    if (key.lod >= 8 && v.p.y > 400)
                    {
                        // A Sobel stencil uses the existing halo on both sides of
                        // a page. Keep the central difference at the waterline.
                        const float weight = .5f * Ramp(400, 960, v.p.y);
                        const float ac = h[j][i] - h[j + 2][i + 2];
                        const float bd = h[j + 2][i] - h[j][i + 2];
                        dx = std::lerp(dx, .5f * (ac + bd), weight);
                        dz = std::lerp(dz, .5f * (ac - bd), weight);
                    }
                    v.n = Unit({dx, 2 * step, dz});
                    v.material = 0;
                    v.tint = Earth(key.x + v.p.x, v.p.y, key.z + v.p.z, v.n.y);
                }
            // Snap only the unmatched odd vertices. Every even vertex already samples the
            // same absolute height on both sides. This closes cracks without vertical walls.
            auto merge = [](Vertex& v, const Vertex& a, const Vertex& b)
            {
                v.p.y = .5f * (a.p.y + b.p.y);
                v.n = Unit(a.n + b.n);
                v.tint = Blend(a.tint, b.tint, .5f);
            };
            for (int i = 1; i < N; i += 2)
            {
                if (key.stitch & 1)
                    merge(grid[i][0], grid[i - 1][0], grid[i + 1][0]);
                if (key.stitch & 2)
                    merge(grid[i][N], grid[i - 1][N], grid[i + 1][N]);
                if (key.stitch & 4)
                    merge(grid[0][i], grid[0][i - 1], grid[0][i + 1]);
                if (key.stitch & 8)
                    merge(grid[N][i], grid[N][i - 1], grid[N][i + 1]);
            }
            mesh.clear();
            mesh.reserve(6 * N * N);
            for (int j = 0; j < N; ++j)
                for (int i = 0; i < N; ++i)
                {
                    const auto& a = grid[j][i];
                    const auto& b = grid[j + 1][i];
                    const auto& c = grid[j + 1][i + 1];
                    const auto& d = grid[j][i + 1];
                    if (std::abs(a.p.y - c.p.y) < std::abs(b.p.y - d.p.y))
                        mesh.insert(mesh.end(), {a, b, c, c, d, a});
                    else
                        mesh.insert(mesh.end(), {a, b, d, b, c, d});
                }
        }

        static void Land(Mesh& mesh, Tile key)
        {
            if (Habitat::Segments(key.lod) == 24)
                Terrain<24>(mesh, key);
            else
                Terrain<12>(mesh, key);
        }

        static bool CheckEdges()
        {
            // Exchange the loaded/unloaded halves across equal- and mixed-resolution edges.
            // Shared samples must coincide, and every unmatched sample must lie on the segment.
            Mesh a, b;
            for (int level : {0, 6, 7})
                for (int delta : {0, 1})
                    for (bool swap : {false, true})
                        for (bool horizontal : {false, true})
                        {
                            const int n = Habitat::Segments(level), m = Habitat::Segments(level + delta);
                            const int span = 8 << level;
                            const int stride = (n << delta) / m;
                            const unsigned stitch = stride == 2 ? (horizontal ? 8u : 2u) : 0u;
                            const Tile left = {horizontal ? 0 : -span, horizontal ? -span : 0, level, stitch};
                            const Tile right = {0, 0, level + delta, 0};
                            if (swap)
                            {
                                Cover(a, left);
                                Land(b, right);
                            }
                            else
                            {
                                Land(a, left);
                                Cover(b, right);
                            }
                            auto findPoint = [horizontal](const Mesh& mesh, float u, float v) -> const Vertex*
                            {
                                if (horizontal)
                                    std::swap(u, v);
                                for (const auto& p : mesh)
                                    if (std::abs(p.p.x - u) < .003f && std::abs(p.p.z - v) < .003f)
                                        return &p;
                                return nullptr;
                            };
                            auto height = [&](const Mesh& mesh, float u, float v)
                            {
                                if (const auto* point = findPoint(mesh, u, v))
                                    return point->p.y;
                                throw std::runtime_error("Missing Genesis terrain edge sample");
                            };
                            for (int i = 0; i <= n; ++i)
                            {
                                const float z = float(span * i) / n;
                                if (i % stride && swap)
                                {
                                    if (findPoint(a, float(span), z))
                                        return false;
                                    continue;
                                }
                                const float y = i % stride ? .5f * (height(b, 0, float(span * (i - 1)) / n) +
                                                                    height(b, 0, float(span * (i + 1)) / n))
                                                           : height(b, 0, z);
                                if (std::abs(height(a, float(span), z) - y) > .001f)
                                    return false;
                            }
                        }
            return true;
        }

        explicit Page(Tile key) : counts{key.x, key.z, key.Width(), key.lod, land}
        {
            Land(land, key);
            counts.Port({city, {}});
            counts.Woods({forest, {}});
            counts.Meadow({flora, {}});
            // Compute conservative vegetation bounds once, on the page worker.
            for (const Mesh* mesh : {&forest, &flora})
                for (const auto& v : *mesh)
                {
                    minX = std::min(minX, v.p.x);
                    minZ = std::min(minZ, v.p.z);
                    maxX = std::max(maxX, v.p.x);
                    maxZ = std::max(maxZ, v.p.z);
                }
        }
    };
} // namespace Genesis::Alpine

namespace Genesis
{
    // One render thread predicts and builds. One CPU worker fills immutable mesh pages.
    // Rebuild the queue each frame, nearest demand first, then forecasts in arrival order.
    // Only one superseded job can be in flight. Spare storage never displaces current leaves.
    class World
    {
      public:
        static constexpr size_t Budget = 1650000;
        static constexpr size_t ForecastSteps = 8;

      private:
        using Page = Alpine::Page;
        using Tile = Alpine::Tile;
        // Crossing the trail origin changes 102 tile and stitch keys at once.
        static constexpr size_t SparePages = 112, SpareBytes = 32 * 1024 * 1024;
        // Four 16 km roots, eleven split levels, at most a 4x4 band of splitting nodes per level.
        static constexpr size_t Capacity = 4 + 11 * 16 * 3;
        struct Entry
        {
            std::unique_ptr<Page> page;
            bool selected = false, demand = false, prefetched = false;
            unsigned age = 0;
            size_t bytes = 0;
        };
        struct Visible
        {
            Tile key;
            const Page* page;
        };
        std::vector<Tile> m_leaves, m_queue, m_future;
        std::vector<Visible> m_draw;
        std::vector<std::unique_ptr<Page>> m_retired;
        std::map<Tile, Entry> m_cache;
        size_t m_spareBytes = 0;
        Mesh m_cover;
        std::optional<Tile> m_active;
        std::mutex m_lock;
        std::condition_variable m_work, m_done;
        bool m_stop = false;
        std::exception_ptr m_error;
        uint32_t m_generated = 0, m_evicted = 0, m_prefetched = 0;
        std::thread m_worker;

        void Generate()
        {
            std::unique_lock guard(m_lock);
            while (true)
            {
                m_work.wait(guard, [this] { return m_stop || !m_queue.empty(); });
                if (m_stop)
                    return;
                const Tile key = m_queue.back();
                m_queue.pop_back();
                // Later reservations and earlier worker fills may have consumed
                // space since this prediction was queued. Demand always wins.
                if (const auto& job = m_cache.at(key); !job.demand && job.bytes > SpareBytes - m_spareBytes)
                {
                    if (m_queue.empty())
                        m_done.notify_all();
                    continue;
                }
                m_active = key;
                guard.unlock();
                std::unique_ptr<Page> page;
                try
                {
                    page = std::make_unique<Page>(key);
                }
                catch (...)
                {
                    guard.lock();
                    m_error = std::current_exception();
                    m_done.notify_all();
                    return;
                }
                guard.lock();
                if (auto it = m_cache.find(key); it != m_cache.end())
                {
                    auto& e = it->second;
                    e.bytes = page->Storage();
                    if (e.demand || e.bytes <= SpareBytes - m_spareBytes)
                    {
                        if (!e.demand)
                        {
                            m_spareBytes += e.bytes;
                            ++m_prefetched;
                            e.prefetched = true;
                        }
                        e.page = std::move(page);
                        ++m_generated;
                    }
                }
                m_active.reset();
                if (m_queue.empty())
                    m_done.notify_all();
                if (page)
                {
                    guard.unlock();
                    page.reset(); // Superseded or over budget.
                    guard.lock();
                }
            }
        }

        // Called under m_lock after demand is marked. First occurrence wins across
        // all horizons. Only the worker publishes a new page after checking its size.
        void QueueForecast()
        {
            size_t spare = 0;
            m_spareBytes = 0;
            for (const auto key : m_future)
            {
                if (spare == SparePages)
                    break;
                auto& e = m_cache[key];
                if (e.selected)
                    continue;
                e.selected = true;
                e.demand = false;
                e.age = 0;
                ++spare;
                // Remember the measured allocation even after a rejected speculative fill.
                // Never retry it every frame while it still cannot fit.
                if (e.bytes > SpareBytes - m_spareBytes)
                {
                    if (e.page)
                        Retire(e);
                    continue;
                }
                if (e.page)
                    m_spareBytes += e.bytes;
                else if (m_active != key)
                    m_queue.push_back(key);
            }
            for (auto i = m_cache.begin(); i != m_cache.end();)
            {
                auto& e = i->second;
                if (!e.selected)
                {
                    // Absorb brief reversals and split-boundary jitter from the same spare pool.
                    if (!m_future.empty() && e.page && ++e.age <= 8 && spare < SparePages &&
                        e.bytes <= SpareBytes - m_spareBytes)
                    {
                        e.demand = false;
                        ++spare;
                        m_spareBytes += e.bytes;
                    }
                    else
                    {
                        if (e.page)
                            Retire(e);
                        i = m_cache.erase(i);
                        continue;
                    }
                }
                e.selected = false;
                ++i;
            }
            m_future.clear();
        }

        void Request(bool wait)
        {
            std::unique_lock guard(m_lock);
            if (m_error)
                std::rethrow_exception(m_error);
            m_queue.clear();
            for (const auto key : m_leaves)
            {
                auto& e = m_cache[key];
                e.demand = e.selected = true;
                e.age = 0;
                if (e.prefetched)
                {
                    ++stats.hits;
                    e.prefetched = false;
                }
                if (!e.page && m_active != key)
                    m_queue.push_back(key);
            }
            QueueForecast();
            std::reverse(m_queue.begin(), m_queue.end());
            m_work.notify_one();
            if (wait)
                m_done.wait(guard, [this] { return m_error || (!m_active && m_queue.empty()); });
            if (m_error)
                std::rethrow_exception(m_error);
            m_draw.clear();
            for (auto key : m_leaves)
            {
                const auto* page = m_cache.at(key).page.get();
                m_draw.push_back({key, page});
                if (page)
                    ++stats.resident;
                stats.minLod = std::min(stats.minLod, unsigned(key.lod));
                stats.maxLod = std::max(stats.maxLod, unsigned(key.lod));
            }
            stats.generated = m_generated;
            stats.evicted = m_evicted;
            stats.prefetched = m_prefetched;
            stats.cache = uint32_t(m_cache.size());
            stats.queued = uint32_t(m_queue.size() + m_active.has_value());
            stats.spareBytes = uint32_t(m_spareBytes);
            stats.pages = uint32_t(m_draw.size());
            stats.pending = stats.pages - stats.resident;
            stats.fallback = stats.pending;
            guard.unlock();
            m_retired.clear(); // Free large mesh allocations without blocking publication.
        }

        void Retire(Entry& e)
        {
            ++m_evicted;
            e.prefetched = false;
            m_retired.push_back(std::move(e.page));
        }

        struct Wind
        {
            DirectX::XMFLOAT3 eye;
            float time, turbulence, fade;

            void Apply(Vertex& v) const
            {
                if (v.material < 3 || v.material > 5)
                    return;
                auto& p = v.p;
                const float distance2 = p.x * p.x + p.z * p.z;
                if (distance2 >= 14400)
                    return;
                // World-space phase is continuous at page boundaries. The same vertex
                // drives the visible cutout and its shadow in the BLAS.
                const float phase = .39f * (p.x + eye.x) + .62f * (p.z + eye.z) + .32f * (p.y + eye.y);
                const float gust = std::sin(phase + 2.4f * time) + .26f * std::sin(3.7f * phase + 4.4f * time);
                const float strength = v.material == 3 ? .039f : .011f;
                p.x += gust * strength * turbulence * Alpine::Ease(1 - distance2 / 14400) * fade;
            }
        };

        template <bool Animate>
        static void Copy(Vertex* dest, const Mesh& src, DirectX::XMFLOAT3 offset, const Wind& wind)
        {
            // Upload heaps can be write-combined. Finish all arithmetic in CPU locals
            // and stream complete vertices to the destination without reading it back.
            for (auto v : src)
            {
                v.p.x += offset.x;
                v.p.y += offset.y;
                v.p.z += offset.z;
                if constexpr (Animate)
                    wind.Apply(v);
                std::memcpy(dest++, &v, sizeof(v));
            }
        }

      public:
        struct Stats
        {
            uint32_t pages = 0, resident = 0, pending = 0, fallback = 0, generated = 0, evicted = 0;
            uint32_t hits = 0, prefetched = 0, cache = 0, queued = 0, spareBytes = 0;
            uint32_t minLod = 11, maxLod = 0, vertices = 0, trees = 0, buildings = 0, flowers = 0, culled = 0;
        } stats;

        World()
        {
            m_leaves.reserve(Capacity);
            m_draw.reserve(Capacity);
            m_queue.reserve(Capacity + SparePages);
            m_retired.reserve(Capacity + SparePages);
            m_future.reserve(Capacity * ForecastSteps);
            m_worker = std::thread(&World::Generate, this);
        }
        ~World()
        {
            {
                std::lock_guard guard(m_lock);
                m_stop = true;
            }
            m_work.notify_one();
            m_worker.join();
        }

        // Submit future camera positions in chronological order for the next nonblocking Build.
        void Predict(double x, double y, double z)
        {
            if (m_future.size() + Capacity <= Capacity * ForecastSteps)
                Alpine::View::FromEye(x, y, z).Collect(m_future);
        }

        // CPU scene checks exercise the same assembler as the mapped upload path.
        void Build(Mesh& out, double x, double y, double z, float time, unsigned flags, bool wait)
        {
            out.resize(Budget);
            Build(std::span<Vertex>(out), x, y, z, time, flags, wait, 0);
            out.resize(stats.vertices);
        }

        void Build(std::span<Vertex> out, double x, double y, double z, float time, unsigned flags, bool wait,
                   float turbulence)
        {
            stats = {};
            if (out.size() != Budget)
                throw std::runtime_error("Genesis vertex buffer size mismatch");
            m_leaves.clear();
            const auto view = Alpine::View::FromEye(x, y, z);
            view.Collect(m_leaves);
            if (wait)
                m_future.clear();
            if (m_leaves.size() > Capacity)
                throw std::runtime_error("Genesis page selection overflow");
            std::sort(m_leaves.begin(), m_leaves.end(),
                      [&](Tile a, Tile b)
                      {
                          const double left = view.Distance(a.x, a.z, a.Width());
                          const double right = view.Distance(b.x, b.z, b.Width());
                          return left == right ? a < b : left < right;
                      });
            Request(wait);

            const Wind wind{{float(x), float(y), float(z)}, time, turbulence, Alpine::Ease((180 - float(y)) / 85)};
            auto append = [&](const Mesh& mesh, Tile key, const Page* vegetation = nullptr)
            {
                if (mesh.size() > out.size() - stats.vertices)
                    return false;
                const DirectX::XMFLOAT3 offset{float(key.x - x), float(-y), float(key.z - z)};
                auto* dest = out.data() + stats.vertices;
                if (vegetation && y < 180 && turbulence > 0 && vegetation->InWindRange(offset.x, offset.z))
                    Copy<true>(dest, mesh, offset, wind);
                else
                    Copy<false>(dest, mesh, offset, wind);
                stats.vertices += uint32_t(mesh.size());
                return true;
            };

            // Snapshot before assembly. The worker only fills empty cache entries while the
            // render thread reads these pages. Never let dense detail displace terrain.
            for (const auto& [key, page] : m_draw)
            {
                if (!page)
                    Page::Cover(m_cover, key);
                if (!append(page ? page->land : m_cover, key))
                    throw std::runtime_error("Genesis terrain budget overflow");
            }
            for (const auto& [key, page] : m_draw)
            {
                if (!page)
                    continue;
                auto draw = [&](unsigned mask, const Mesh& mesh, uint32_t count, uint32_t& total)
                {
                    if (!(flags & mask) && !mesh.empty())
                    {
                        if (append(mesh, key, mask == 1 ? nullptr : page))
                            total += count;
                        else
                            ++stats.culled;
                    }
                };
                draw(1, page->city, page->counts.buildings, stats.buildings);
                draw(2, page->forest, page->counts.trees, stats.trees);
                draw(4, page->flora, page->counts.flowers, stats.flowers);
            }
        }

        bool Check()
        {
            if (!Page::CheckEdges())
                return false;
            Mesh original, other;
            Build(other, 0, 600000, -180000, 0, 0, true);
            if (other.empty() || stats.pages != 4 || stats.resident != 4 || stats.minLod != 11)
                return false;
            const auto orbit = stats;
            const double eye = Ground(0, 0) + 1.72;
            Build(other, 0, eye, 0, 40, 0, false);
            if (!stats.fallback || stats.resident + stats.fallback != stats.pages || other.empty())
                return false;
            Build(original, 0, eye, 0, 40, 0, true);
            const auto walk = stats;
            if (walk.pending || walk.minLod || !walk.trees || !walk.flowers || walk.maxLod <= walk.minLod ||
                walk.generated <= orbit.generated || walk.evicted <= orbit.evicted || walk.pages > Capacity)
                return false;
            Build(other, 0, eye, 0, 40, 7, true);
            if (stats.generated != walk.generated || stats.trees || stats.buildings || stats.flowers ||
                other.size() >= original.size() || other.empty())
                return false;
            Build(other, 0, 270, -2800, 26, 0, false);
            if (!stats.fallback || other.empty())
                return false;
            Build(other, 0, 270, -2800, 26, 0, true);
            if (!stats.buildings || stats.pending || !stats.minLod || stats.evicted <= walk.evicted)
                return false;
            // Hold the harbour view while predicting a jump to the trail. Synchronize only
            // in this fixture so first-use hits are independent of the worker's CPU speed.
            const auto port = stats;
            Predict(0, eye, 0);
            Build(other, 0, 270, -2800, 26, 0, false);
            if (stats.fallback || stats.vertices != port.vertices || !stats.queued ||
                stats.cache > stats.pages + SparePages)
                return false;
            {
                std::unique_lock guard(m_lock);
                if (!m_done.wait_for(guard, std::chrono::seconds(10),
                                     [this] { return m_error || (!m_active && m_queue.empty()); }))
                    return false;
            }
            Predict(0, eye, 0);
            Build(other, 0, 270, -2800, 26, 0, false);
            if (!stats.prefetched || !stats.spareBytes || stats.spareBytes > SpareBytes || stats.hits)
                return false;
            Build(other, 0, eye, 0, 40, 0, false);
            if (!stats.hits || stats.hits > stats.resident || stats.pages != walk.pages ||
                stats.resident + stats.fallback != walk.pages)
                return false;
            Build(other, 0, eye, 0, 40, 0, true);
            return !stats.pending && !stats.hits && stats.cache == stats.pages && original.size() == other.size() &&
                   std::memcmp(original.data(), other.data(), original.size() * sizeof(Vertex)) == 0;
        }
    };
} // namespace Genesis
