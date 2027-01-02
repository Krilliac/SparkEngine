/**
 * @file Reef.h
 * @brief Procedural seabed, reef colonies and hydrothermal vents for the Abyss dive.
 */
#pragma once
#include "Kit.h"

namespace Abyss
{
    // Height in metres, excluding the rocks. A winding ravine opens onto the abyssal plain.
    inline float Seabed(float x, float z)
    {
        using Alpine::Ease;
        const float drop = Ease((z - 22.f) / 34.f);
        const float bank = std::abs(x + 1.2f * std::sin(z * .32f)) + .6f * std::sin(z * .79f + x * .41f);
        const float wall = Ease((bank - 4.8f) / 10.f) * Ease((z - 24.f) / 24.f) * (1 - Ease((z - 53.f) / 23.f));
        const float current = 6.8f * z + 1.4f * x + 1.7f * std::sin(.86f * x + z * .35f);
        const float sand = .056f * std::sin(current) + .015f * std::sin(2 * current + .65f);
        const float relief = .41f * std::sin(x * .54f + z * .46f) + .23f * std::cos(z * .67f - x * .97f);
        return -13.f - 76.f * drop + wall * (50.f + 4.f * std::cos(z * 1.35f)) +
               relief * (1.f + 1.8f * drop + 4.f * wall) + sand * (1.f - Ease((z - 23.f) / 3.f));
    }

    namespace Seafloor
    {
        using namespace Alpine;
        constexpr Finish Sand{0}, Limestone{1}, Basalt{2}, Branch{3}, Plate{4}, Blade{5}, Polyp{6}, Crust{7}, Sulfur{8},
            Worm{9}, Ember{20}, Pearl{21}, Filament{22};

        inline uint32_t Mix(uint32_t a, uint32_t b, float t)
        {
            auto channel = [&](unsigned shift)
            { return uint32_t(std::lerp(float((a >> shift) & 255), float((b >> shift) & 255), t) + .5f) << shift; };
            return channel(16) | channel(8) | channel(0);
        }

        inline V Site(float x, float z)
        {
            return {x, Seabed(x, z), z};
        }

        // Keep a fine sampling of the sand ripples. Stretch the outer rows beyond the dive path.
        inline void Terrain(Mesh& mesh)
        {
            std::array<Vertex, 121> row{}, next{};
            for (int j = 0; j <= 288; ++j)
            {
                const float z = j <= 140 ? .2f * j - 2 : j <= 264 ? 26 + .5f * (j - 140) : 88 + 3.f * (j - 264);
                for (int i = 0; i <= 120; ++i)
                {
                    const float edge = float(std::max(0, std::abs(i - 60) - 48));
                    const float x = .25f * (i - 60) + std::copysign(.41f * edge * edge, float(i - 60));
                    const V p = Site(x, z);
                    const float d = z < 26 ? .055f : .18f;
                    const V n = Unit(Cross(Site(x, z + d) - Site(x, z - d), Site(x + d, z) - Site(x - d, z)));
                    const float strata = .5f + .28f * std::sin(.62f * x + p.y * 1.1f) + .2f * std::cos(.95f * z - x);
                    const auto tint = z < 26 ? Mix(0xaf9571, 0xffefc9, strata) : Mix(0x17202a, 0x65565e, strata);
                    next[i] = {p, z < 26 ? Sand : Basalt, n, tint};
                }
                if (j)
                    for (int i = 0; i < 120; ++i)
                        mesh.insert(mesh.end(), {row[i], next[i], next[i + 1], next[i + 1], row[i + 1], row[i]});
                row = next;
            }
        }

        // Sample successive radial profiles from base to rim. The last ring can curl inwards
        // and descend to form a hollow throat with a separately shaded floor.
        template <int Sides> inline void Shell(const Model& m, V bottom, V top, int rows, auto point, auto finish)
        {
            std::array<V, Sides> lo{}, hi{};
            for (int k = 0; k < rows; ++k)
            {
                for (int i = 0; i < Sides; ++i)
                    hi[i] = point(k, i, Tau * float(i) / Sides);
                for (int i = 0; i < Sides; ++i)
                {
                    const int j = (i + 1) % Sides;
                    if (k)
                        m.Quad(lo[i], hi[i], hi[j], lo[j], finish(k));
                    else
                        m.Tri(bottom, hi[i], hi[j], finish(k));
                    if (k == rows - 1)
                        m.Tri(top, hi[j], hi[i], finish(rows));
                }
                lo = hi;
            }
        }

        template <int Sides, int Rows> inline V Crag(const Model& m, V p, float radius, float height, unsigned seed)
        {
            const V axis = Radial(Tau * Sample(seed));
            const V drift = axis * ((Sample(seed + 1) - .5f) * radius * .6f);
            const V crown = p + Y * height + drift;
            const bool shallow = p.z < 31;
            const auto rock =
                shallow ? Mix(0x49394b, 0x91755d, Sample(seed + 2)) : Mix(0x17202c, 0x423c48, Sample(seed + 2));
            auto point = [&](int k, int i, float a)
            {
                const float u = float(k) / (Rows - 1);
                const float fracture = .85f + .26f * Sample(seed + 23 + i) + .16f * Sample(seed + 40 + k * Sides + i);
                const float ledge = .96f + .13f * std::sin(10 * u + seed % 9);
                const float r = radius * fracture * ledge * std::sqrt(1.f - .83f * u * u);
                const float rise = u * (.84f + .14f * Sample(seed + 230 + i)) - .19f * (1 - u);
                return p + drift * u + axis * (r * std::cos(a)) + Cross(axis, Y) * (.78f * r * std::sin(a)) +
                       Y * (height * rise);
            };
            auto finish = [&](int k)
            {
                const float coat = Ease(float(k) / Rows) * (.25f + .36f * Sample(seed + 331 + k));
                return Surface{shallow ? Limestone : Basalt, Mix(rock, shallow ? 0x75a06a : 0x706673, coat)};
            };
            Shell<Sides>(m, p - Y * (.36f * height), crown, Rows, point, finish);
            return crown;
        }


        // Gorgonians grow across the current. Major ribs flatten into a fan while the lateral
        // shoots alternate sides and turn back upwards into the neighbouring branch.
        inline void Fan(const Model& m, V p, float h, unsigned seed)
        {
            const V side = Radial(.95f * Sample(seed) - .475f);
            const uint32_t pigment[] = {0xf43864, 0xff6f32, 0xbd60e4, 0xed3452, 0xffab38};
            const auto color = pigment[seed % 5];
            for (int rib = -4; rib <= 4; ++rib)
            {
                const unsigned key = seed + (rib + 4) * 29;
                const float spread = .282f * rib + .12f * Sample(key + 8);
                V a = p;
                for (int j = 1; j <= 6; ++j)
                {
                    const float u = j / 6.f;
                    const float angle = spread * (1.23f - .29f * u) + .11f * Sample(key + j);
                    const float r = h * u * (.83f + .17f * Sample(key + 10));
                    const V b = p + side * (r * std::sin(angle)) + Y * (r * std::cos(angle) + .12f * h * u) +
                                Z * (.13f * r * std::sin(2 * u + rib * .64f));
                    const Surface s{Branch, Mix(0x812241, color, Ease(u * 2))};
                    m.Tube(a, b, h * (.039f - .026f * u), h * (.032f - .024f * u), s, 5, j == 6);
                    if (j > 1)
                    {
                        const float sign = (rib + j) % 2 ? -1.f : 1.f;
                        const V fork = b + (side * (.083f * sign) + Y * .073f + Z * (.035f * sign)) * h;
                        m.Tube(b, fork, .013f * h, .009f * h, s, 4, false);
                        const V tip = fork + (Y * (.057f + .08f * Sample(key + 12 + j)) + side * (.034f * sign)) * h;
                        m.Tube(fork, tip, .01f * h, .005f * h, {Branch, Mix(color, 0xffdec1, .4f)}, 4);
                    }
                    a = b;
                }
            }
        }


        inline void Kelp(const Model& m, V root, float height, unsigned seed, float t)
        {
            const float phase = .92f * t + .43f * root.x - .51f * root.z;
            const V lean = Radial(Tau * Sample(seed + 5));
            const auto green = Mix(0x257954, 0xa09630, Sample(seed + 6));
            V p = root;
            for (int k = 1; k <= 14; ++k)
            {
                const float u = k / 14.f;
                const float flow = phase - 3.3f * u;
                const V current{.13f * std::sin(flow), 0, .08f * std::cos(flow * 1.31f)};
                const V q = root + (Y + lean * .19f + current * u) * (height * u);
                m.Tube(p, q, .026f, .026f, {Blade, green}, 4, false);
                p = q;
                if (k < 7)
                    continue;
                const float angle = k * 2.4f + seed % 9 + .42f * std::sin(flow);
                const V side = Radial(angle);
                const float length = height * (.17f + .15f * Sample(seed + 10 + k));
                const float width = (.052f + .043f * Sample(seed + 20 + k)) * length;
                V left = p - side * .012f, right = p + side * .012f, mid = p;
                for (int j = 1; j <= 7; ++j)
                {
                    const float v = j / 7.f;
                    const float wave = 2.f * phase + k - 5.f * v;
                    const V center = p + (side * (.77f - .31f * v) + Y * (.43f + .4f * v) + current * v +
                                          X * (.083f * std::sin(wave))) *
                                             (length * v);
                    const float span = width * (.08f + std::sin(3.1f * v)) * (.9f + .14f * std::cos(13 * v + k));
                    const V across = Radial(angle + 1.57f + .68f * std::sin(wave)) * span;
                    const V edge = center + side * (span * .34f);
                    const auto tint = Mix(green, 0xc0d85e, .56f * v);
                    m.Quad(left, edge - across, center, mid, {Blade, tint});
                    m.Quad(mid, center, edge + across, right, {Blade, Mix(tint, green, .35f)});
                    left = edge - across;
                    right = edge + across;
                    mid = center;
                }
            }
        }

        inline void Anemone(const Model& m, V p, float h, unsigned seed, float t)
        {
            const auto color = seed % 2 ? 0xd74dad : 0x34bcac;
            const V disc = p + Y * (.47f * h);
            m.Tube(p - Y * .16f, disc, h * .29f, h * .39f, {Polyp, Mix(color, 0x67364d, .57f)}, 12);
            for (int i = 0; i < 23; ++i)
            {
                const V direction = Radial(i * 2.4f);
                const float r = std::sqrt((i + .5f) / 23.f);
                const float phase = 1.43f * t + .76f * p.z + i * .45f;
                const V root = disc + direction * (r * h * .32f) - Y * .04f;
                V a = root;
                for (int j = 1; j <= 5; ++j)
                {
                    const float u = j * .2f;
                    const V sway{.17f * std::sin(phase - 3 * u), 0, .135f * std::cos(phase * .84f - 3 * u)};
                    const V b =
                        root + (direction * (r * .36f) + Y * (.46f + .44f * Sample(seed + i)) + sway * u) * (u * h);
                    m.Tube(a, b, h * .046f, h * .044f, {Polyp, Mix(color, 0xffeda1, u * u * .82f)}, 5, false);
                    a = b;
                }
                m.Tube(a, a + Y * (.062f * h), .06f * h, .031f * h, {Polyp, 0xffeeb2}, 5);
            }
        }

        inline void SeaPens(const Model& m, V p, unsigned seed, float t)
        {
            constexpr uint32_t glow[] = {0x2beaff, 0x9c70ff, 0x4cffa4, 0x447eff};
            for (int i = 0; i < 3; ++i)
            {
                const float phase = .76f * t + p.x + i;
                const V side = Radial(2.4f * i + seed % 12);
                const float h = 1.35f + 2.4f * Sample(seed + i);
                const auto tint = glow[(seed + i) % 4];
                V a = p;
                for (int j = 1; j <= 8; ++j)
                {
                    const float u = j * .125f;
                    const V b = p + (Y + side * .29f + X * (.14f * std::sin(phase - 2 * u) * u)) * (u * h);
                    m.Tube(a, b, .017f * h, .014f * h, {Polyp, 0x245562}, 4, false);
                    a = b;
                    if (j < 3)
                        continue;
                    for (float sign : {-1.f, 1.f})
                    {
                        const V axis = Radial(.65f * std::cos(u * 2 + phase));
                        const V tip = b + (axis * (sign * (.07f + .14f * std::sin(3.7f * (u - .18f)))) + Y * .09f) * h;
                        m.Tube(b, tip, .009f * h, .006f * h, {Filament, Mix(0x101323, tint, .37f)}, 3, false);
                        m.Tube(tip, tip + Y * (.046f * h), .023f * h, .014f * h, {Pearl, tint}, 4);
                    }
                }
            }
        }

        inline void Colony(const Model& m, V p, float r, unsigned seed)
        {
            const V shore = Radial(p.x > 0 ? 3.6f : -.46f);
            const uint32_t colors[] = {0xeb7130, 0xc74662, 0x4eb8a8, 0xd6563a};
            const auto color = colors[seed % 4];
            for (int k = 0; k < 5; ++k)
            {
                const unsigned key = seed + 71 * k;
                const float width = r * (.26f + .23f * Sample(key + 1));
                const V c =
                    p + (shore * (.23f + .055f * k) - Z * (.25f * Sample(key + 2)) - Y * (.17f + .145f * k)) * r;
                auto dish = [&](int row, int i, float a)
                {
                    constexpr float profile[] = {.83f, 1.f, .96f, .55f};
                    constexpr float rise[] = {.11f, .23f, .29f, .13f};
                    const float lobe = 1 + .11f * std::sin(5 * a + k) + .12f * Sample(key + 3 + i);
                    const float tilt = .11f * std::sin(3 * a + k) + .066f * std::cos(7 * a + 1);
                    return c + (Radial(a) * lobe + Y * tilt) * (width * profile[row]) + Y * (width * rise[row]);
                };
                auto finish = [&](int row)
                {
                    return Surface{Plate, row < 2 ? Mix(color, 0x352b4c, .48f) : row == 2 ? 0xffdaa0u : color};
                };
                Shell<18>(m, c - Y * (width * .23f), c, 4, dish, finish);

                // Sponge oscula, with a contrasting rolled lip and a recessed opening.
                const V q = p + (Radial(k * 2.4f) * .21f - Y * .31f) * r;
                const float length = r * (.37f + .51f * Sample(key + 25));
                const V axis = (Y + Radial(k * 2.4f) * .28f) * length;
                auto sponge = [&](int row, int, float a)
                {
                    constexpr float height[] = {0, .48f, .98f, 1, .55f};
                    constexpr float radius[] = {.065f, .128f, .105f, .075f, .05f};
                    return q + axis * height[row] + Radial(a) * ((1 + .08f * std::sin(3 * a + k)) * r * radius[row]);
                };
                Shell<9>(m, q - Y * (.12f * r), q + axis * .51f, 5, sponge, [](int row)
                         { return Surface{Plate, row == 3  ? 0xffdd84u
                                                 : row > 3 ? 0x632444u
                                                           : 0xd88231u}; });
            }
        }

        struct Habitat
        {
            Mesh rock, smokers;
            std::array<V, 22> discs{};
            std::array<V, 32> pens{};
        };

        inline void Shelf(const Model& m, Habitat& habitat)
        {
            // Leave a sinuous sand channel between the taller bommies. Alternate high silhouettes
            // with low colonies so that the camera sees the sunlit water behind the next crest.
            for (unsigned i = 0; i < 22; ++i)
            {
                const unsigned s = 1073 + i * 797;
                const float sign = i % 2 ? 1.f : -1.f;
                const float z = 5.f + 1.13f * i + .87f * Sample(s);
                const float x = sign * (i % 3 ? 4.1f + 2.1f * Sample(s + 1) : 8.f + 3.f * Sample(s + 1));
                const float r = 1.42f + 1.12f * Sample(s + 2);
                const float h = 2.1f + 4.1f * Sample(s + 3);
                const V top = Crag<16, 8>(m, Site(x, z), r, h, s + 4);
                if (i % 4 != 1)
                    Colony(m, top, r, s);
                if (i % 4 != 2)
                    Fan(m, top - Y * .15f, 1.35f + Sample(s + 6) * 1.7f, s);
                for (int j = 0; j < 6; ++j)
                {
                    const unsigned key = s + 31 * j;
                    const V q = Site(x, z) + Radial(j * 2.4f) * (r * (.58f + .51f * Sample(key + 50)));
                    const V b = Crag<10, 5>(m, Site(q.x, q.z), r * .63f, h * (.31f + .43f * Sample(key + 51)), key);
                    if (j == 2)
                        habitat.discs[i] = b;
                    if (j == 4)
                        Colony(m, b, .59f * r, key + 10);
                }
            }
            for (unsigned i = 1; i <= 260; ++i)
            {
                const float r = .07f + std::pow(Sample(i * 3), 3.f) * .64f;
                Crag<6, 3>(m, Site(31 * Sample(i * 3 + 1) - 15.5f, 2 + 25 * Sample(i * 3 + 2)), r, .73f * r, i * 503);
            }
        }


        inline void Trench(const Model& m, Habitat& habitat)
        {
            for (unsigned i = 0; i < 50; ++i)
            {
                const unsigned s = 5251 + i * 131;
                const float sign = i % 2 ? 1.f : -1.f;
                const float z = 30.f + i * .65f + Sample(s);
                const float x = sign * (6.8f + 5.f * Sample(s + 1));
                const V foot = Site(x, z);
                const float h = std::min(6.f + Sample(s + 2) * 19.f, -foot.y - 4.f);
                Crag<14, 8>(m, foot, 2.2f + Sample(s + 3) * 1.5f, h, s);
                const V ledge = Crag<10, 5>(m, Site(x - sign * 1.8f, z - .8f), 1.85f, .67f * h, s + 7);
                if (i >= 8 && i < 48 && (i % 4 == 1 || i % 4 == 2))
                    habitat.pens[2 * ((i - 8) / 4) + i % 4 - 1] = ledge;
            }
            // Scree gives way to open water in front of the leviathan.
            for (unsigned i = 0; i < 154; ++i)
            {
                const unsigned s = 383 + i * 133;
                const float sign = i % 2 ? 1.f : -1.f;
                const float x = i < 12 ? sign * (3.4f + 4 * Sample(s)) : sign * (2 + 21 * Sample(s));
                const float z = i < 12 ? 61.f + 2.42f * i : 57 + 31 * Sample(s + 1);
                const float r = .34f + 1.89f * Sample(s + 2);
                const V crown = Crag<8, 4>(m, Site(x, z), r, r * (.6f + Sample(s + 3)), s);
                if (i < 12)
                    habitat.pens[20 + i] = crown;
            }
        }

        template <int Sides, int Courses>
        inline void Chimney(const Model& m, V vent, float radius, unsigned s, bool active)
        {
            const V base = Site(vent.x, vent.z) - Y * radius;
            auto point = [&](int k, int i, float a)
            {
                const float u = std::min(1.f, float(k) / Courses);
                const float flute = .72f + .36f * Sample(s + i) + .23f * Sample(s + 37 + k * Sides + i);
                const float shelf = (k % 5 == 2 ? .22f : 0.f) + .18f * Sample(s + 300 + k);
                const float r = k < Courses    ? flute * (.47f + 1.07f * (1 - u) * (1 - u) + shelf)
                                : k == Courses ? .52f
                                               : .31f;
                const V bend = Radial(u * 8 + float(s % 23)) * (radius * .25f * std::sin(u * 3.141593f));
                const float height = k > Courses ? (k == Courses + 1 ? .0f : -.44f) : .09f * std::sin(a * 4);
                return base + (vent - base) * u + bend + (Radial(a) * r + Y * height) * radius;
            };
            auto finish = [&](int k)
            {
                if (k > Courses + 1)
                    return active ? Surface{Ember, 0xff4f09} : Surface{Crust, 0x1b131c};
                if (k == Courses + 1 || (k % 5 == 3 && k < Courses))
                    return Surface{Sulfur, k == Courses + 1 ? 0xe9ad55u : 0x8f7354u};
                return Surface{Crust, Mix(0x16131c, 0x50403a, Sample(s + 341 + k))};
            };
            Shell<Sides>(m, base - Y * radius, vent - Y * (radius * .49f), Courses + 3, point, finish);
        }

        inline void Smokers(const Model& m)
        {
            // Match the three plume sources and incandescent point lights in Abyss.hlsl.
            constexpr V vents[] = {{-6.1f, -71.4f, 67}, {5.4f, -77.2f, 74.5f}, {-5.7f, -80.2f, 82.5f}};
            unsigned s = 8781;
            for (V vent : vents)
            {
                Chimney<24, 23>(m, vent, 1.47f, s, true);
                const V p = Site(vent.x, vent.z);
                for (int j = 0; j < 10; ++j)
                {
                    s += 773;
                    const V q = p + Radial(2.4f * j) * (1.34f + 1.39f * Sample(s));
                    const V base = Site(q.x, q.z);
                    const float height = (vent.y - p.y) * (.13f + .52f * Sample(s + 1));
                    Chimney<10, 9>(m, base + Y * height, .45f + .5f * Sample(s + 2), s, false);
                    const V crown = Crag<12, 6>(m, base - Z * .8f, 1.05f, .31f * height, s + 3);
                    // Riftia colonies have red branchial plumes emerging from white tubes.
                    for (int i = 0; i < 10; ++i)
                    {
                        const V side = Radial(i * 2.4f);
                        const V root = crown + side * .14f - Y * .27f;
                        const V end =
                            root + side * (.17f + .31f * Sample(s + i + 7)) + Y * (.59f + .62f * Sample(s + i + 17));
                        m.Tube(root, end, .057f, .044f, {Worm, 0xe7d7b9}, 5, false);
                        m.Tube(end, end + Y * .18f + side * .056f, .069f, .025f, {Worm, 0xf83d32}, 5);
                    }
                }
            }
        }
    } // namespace Seafloor

    /// Append one deterministic triangle stream. Static geometry and attachment sites are
    /// shared read-only. Animated growth is evaluated directly at t, including after a seek.
    inline void Reef(Mesh& out, float t, unsigned flags)
    {
        using namespace Seafloor;
        static const Habitat site = []
        {
            Habitat h;
            h.rock.reserve(600000);
            h.smokers.reserve(74000);
            Terrain(h.rock);
            Shelf({h.rock, {}}, h);
            Trench({h.rock, {}}, h);
            Smokers({h.smokers, {}});
            return h;
        }();
        out.insert(out.end(), site.rock.begin(), site.rock.end());
        const auto start = out.size();
        out.insert(out.end(), site.smokers.begin(), site.smokers.end());
        if (flags & 4u)
            for (auto i = start; i < out.size(); ++i)
                out[i].p.y -= 64.f;
        const Model m{out, {}};
        for (unsigned i = 0; i < 24; ++i)
        {
            const unsigned s = 377 + i * 137;
            const float x = (i % 2 ? 1.f : -1.f) * (4.6f + 5.8f * Sample(s));
            const float z = 4 + i * .89f + .9f * Sample(s + 1);
            const V holdfast = Site(x, z) - Y * .21f;
            for (unsigned j = 0; j < 4; ++j)
                Kelp(m, holdfast, 5.3f + 5.7f * Sample(s + 41 + j), s + 13 * j, t);
        }
        for (unsigned i = 0; i < site.discs.size(); ++i)
            Anemone(m, site.discs[i], .62f + .61f * Sample(i + 371), i * 113, t);
        for (unsigned i = 0; i < site.pens.size(); ++i)
            SeaPens(m, site.pens[i] - Y * .1f, i * 193, t);
    }
} // namespace Abyss
