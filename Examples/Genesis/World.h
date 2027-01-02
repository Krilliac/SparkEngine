#pragma once
#include "Habitat.h"
#include <compare>
#include <condition_variable>
#include <cstring>
#include <exception>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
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
    };

    struct Page
    {
        Mesh land, city, forest, flora;
        Habitat counts;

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
                    v.n = Unit({h[j + 1][i] - h[j + 1][i + 2], 2 * step, h[j][i + 1] - h[j + 2][i + 1]});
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
        }
    };
} // namespace Genesis::Alpine

namespace Genesis
{
    // One caller owns Build and Check. One background CPU worker generates immutable mesh pages.
    // Only the current quadtree leaves and at most one superseded job are held. Selecting a new
    // view cancels queued work for the previous view, including on an orbital/ground teleport.
    class World
    {
        using Page = Alpine::Page;
        using Tile = Alpine::Tile;
        static constexpr size_t Budget = 1650000;
        // Four 16 km roots, eleven split levels, at most a 4x4 band of splitting nodes per level.
        static constexpr size_t Capacity = 4 + 11 * 16 * 3;
        struct Entry
        {
            std::unique_ptr<Page> page;
            bool selected = false;
        };
        struct Visible
        {
            Tile key;
            const Page* page;
        };
        std::vector<Tile> m_leaves, m_queue;
        std::vector<Visible> m_draw;
        std::map<Tile, Entry> m_cache;
        Mesh m_cover;
        std::optional<Tile> m_active;
        std::mutex m_lock;
        std::condition_variable m_work, m_done;
        bool m_stop = false;
        std::exception_ptr m_error;
        uint32_t m_generated = 0, m_evicted = 0;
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
                    it->second.page = std::move(page);
                    ++m_generated;
                }
                m_active.reset();
                if (m_queue.empty())
                    m_done.notify_all();
            }
        }

        void Request(bool wait)
        {
            std::unique_lock guard(m_lock);
            if (m_error)
                std::rethrow_exception(m_error);
            m_queue.clear();
            for (auto i = m_leaves.rbegin(); i != m_leaves.rend(); ++i)
            {
                auto& e = m_cache[*i];
                e.selected = true;
                if (!e.page && m_active != *i)
                    m_queue.push_back(*i);
            }
            for (auto i = m_cache.begin(); i != m_cache.end();)
            {
                if (!i->second.selected)
                {
                    if (i->second.page)
                        ++m_evicted;
                    i = m_cache.erase(i);
                }
                else
                {
                    i->second.selected = false;
                    ++i;
                }
            }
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
            stats.pages = uint32_t(m_draw.size());
            stats.pending = stats.pages - stats.resident;
            stats.fallback = stats.pending;
        }

        static bool Append(Mesh& out, const Mesh& src, Tile key, double x, double y, double z)
        {
            if (out.size() + src.size() > Budget)
                return false;
            const DirectX::XMFLOAT3 offset{float(key.x - x), float(-y), float(key.z - z)};
            for (auto v : src)
            {
                v.p.x += offset.x;
                v.p.y += offset.y;
                v.p.z += offset.z;
                out.push_back(v);
            }
            return true;
        }

      public:
        struct Stats
        {
            uint32_t pages = 0, resident = 0, pending = 0, fallback = 0, generated = 0, evicted = 0;
            uint32_t minLod = 11, maxLod = 0, vertices = 0, trees = 0, buildings = 0, flowers = 0, culled = 0;
        } stats;

        World()
        {
            m_leaves.reserve(Capacity);
            m_draw.reserve(Capacity);
            m_queue.reserve(Capacity);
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

        void Build(Mesh& out, double x, double y, double z, float /*time*/, unsigned flags, bool wait)
        {
            stats = {};
            out.clear();
            m_leaves.clear();
            const Alpine::View view{x, z, .61 * std::abs(y - std::max(0., Ground(x, z)))};
            for (int b : {-16384, 0})
                for (int a : {-16384, 0})
                    view.Select(a, b, 11, m_leaves);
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

            // Snapshot before assembly. The worker only fills empty cache entries while the
            // render thread reads these pages. Never let dense detail displace terrain.
            for (const auto& [key, page] : m_draw)
            {
                if (!page)
                    Page::Cover(m_cover, key);
                if (!Append(out, page ? page->land : m_cover, key, x, y, z))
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
                        if (Append(out, mesh, key, x, y, z))
                            total += count;
                        else
                            ++stats.culled;
                    }
                };
                draw(1, page->city, page->counts.buildings, stats.buildings);
                draw(2, page->forest, page->counts.trees, stats.trees);
                draw(4, page->flora, page->counts.flowers, stats.flowers);
            }
            stats.vertices = uint32_t(out.size());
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
            Build(other, 0, eye, 0, 40, 0, true);
            return !stats.pending && original.size() == other.size() &&
                   std::memcmp(original.data(), other.data(), original.size() * sizeof(Vertex)) == 0;
        }
    };
} // namespace Genesis
