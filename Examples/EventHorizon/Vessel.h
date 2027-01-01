#pragma once

#include <DirectXMath.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <utility>
#include <vector>

namespace EventHorizon
{
    // Non-indexed triangle list, metres, nose along +Z. Tint is packed sRGB, 0xRRGGBB.
    struct Vertex
    {
        DirectX::XMFLOAT3 p;
        uint32_t material;
        DirectX::XMFLOAT3 n;
        uint32_t tint;
    };
    static_assert(sizeof(Vertex) == 32);
    using Mesh = std::vector<Vertex>;

    namespace Vessel
    {
        using V = DirectX::XMFLOAT3;
        constexpr V X{1, 0, 0}, Y{0, 1, 0}, Z{0, 0, 1};
        constexpr float Tau = 6.283185307f;
        enum Finish : uint32_t
        {
            Ceramic,
            Carbon,
            Metal,
            Foil,
            Glass,
            Paint,
            Rock,
            Lamp,
            Reactor,
            Plume,
            Spark
        };

        struct Surface
        {
            Finish material;
            uint32_t tint = 0xffffff;
        };
        constexpr Surface White{Ceramic, 0xf5f3ed}, Grey{Ceramic, 0xadbacc}, Black{Carbon, 0x353c4a};
        constexpr Surface Alloy{Metal, 0xbac6d0}, Iron{Metal, 0x687483}, Gold{Foil, 0xffc16a};
        constexpr Surface Vermilion{Paint, 0xff4a19}, Window{Glass, 0x5c99ba}, Ice{Lamp, 0xb7eeff};

        inline V operator+(V a, V b)
        {
            return {a.x + b.x, a.y + b.y, a.z + b.z};
        }
        inline V operator-(V a, V b)
        {
            return {a.x - b.x, a.y - b.y, a.z - b.z};
        }
        inline V operator*(V a, float s)
        {
            return {a.x * s, a.y * s, a.z * s};
        }
        inline V Cross(V a, V b)
        {
            return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
        }
        inline V Unit(V a)
        {
            return a * (1.f / std::sqrt(a.x * a.x + a.y * a.y + a.z * a.z));
        }
        inline V Mix(V a, V b, float t)
        {
            return a + (b - a) * t;
        }
        inline float Ease(float a, float b, float t)
        {
            const float u = std::clamp((t - a) / (b - a), 0.f, 1.f);
            return u * u * (3 - 2 * u);
        }
        inline V Radial(float angle)
        {
            return {std::cos(angle), std::sin(angle), 0};
        }

        // Stateless sample per part. Evaluating frames out of order gives the same debris trajectories.
        inline float Noise(uint32_t seed)
        {
            seed ^= seed >> 16;
            seed *= 0x7feb352du;
            seed ^= seed >> 15;
            seed *= 0x846ca68bu;
            seed ^= seed >> 16;
            return static_cast<float>(seed >> 8) / 16777216.f;
        }
        inline V Direction(uint32_t seed)
        {
            const float z = 2 * Noise(seed + 1) - 1;
            return Radial(Tau * Noise(seed)) * std::sqrt(1 - z * z) + Z * z;
        }

        struct Frame
        {
            V center{}, pivot{}, x = X, y = Y, z = Z;
            V Map(V p) const
            {
                const V d = p - pivot;
                return center + x * d.x + y * d.y + z * d.z;
            }
            void Rotate(float yaw, float roll)
            {
                const float cy = std::cos(yaw), sy = std::sin(yaw), cr = std::cos(roll), sr = std::sin(roll);
                x = {cy * cr, sr, -sy * cr};
                y = {-cy * sr, cr, sy * sr};
                z = {sy, 0, cy};
            }
        };

        struct Geometry
        {
            Mesh& out;
            float time;
            float tide;
            bool engines;
            uint32_t serial = 1;
            Frame frame{};

            // Preserve each part's rigid local dimensions through initial failure, then pull splinters
            // into long narrow streams. Strain is common before release so seams stay closed.
            void Part(V pivot)
            {
                const uint32_t seed = (serial++) * 17u;
                if (tide <= 29)
                    return;
                const float pull = Ease(29, 35, tide);
                const float start = 34.f - .2f * pivot.z + 2.4f * Noise(seed);
                const float age = (std::max)(0.f, tide - start);
                const float release = Ease(start, start + 1.2f, tide);
                const float stream = Ease(38, 44, tide);
                const float fall = (std::max)(0.f, tide - 39);
                const float squeeze = 1 - .11f * pull - .68f * stream;
                const float length = 1 + .42f * pull + 1.15f * Ease(33, 41, tide);
                const V kick = Direction(seed + 2) * (age * release * (.36f + 1.25f * Noise(seed + 4)));
                const V delta = pivot + kick;
                frame.pivot = pivot;
                frame.center = {delta.x * squeeze, delta.y * squeeze, delta.z * length + 2 * pull + fall * fall * 2.6f};
                frame.Rotate((Noise(seed + 5) - .5f) * age * release * 2, (Noise(seed + 6) - .5f) * age * release * 3);
                auto strain = [&](V a) { return V{a.x * squeeze, a.y * squeeze, a.z * (length + stream * 9)}; };
                frame.x = strain(frame.x);
                frame.y = strain(frame.y);
                frame.z = strain(frame.z);
            }

            void Triangle(V a, V b, V c, Surface s)
            {
                a = frame.Map(a);
                b = frame.Map(b);
                c = frame.Map(c);
                const V n = Unit(Cross(b - a, c - a));
                out.push_back({a, s.material, n, s.tint});
                out.push_back({b, s.material, n, s.tint});
                out.push_back({c, s.material, n, s.tint});
            }
            void Quad(V a, V b, V c, V d, Surface s)
            {
                Triangle(a, b, c, s);
                Triangle(c, d, a, s);
            }
            void Beam(V a, V b, float width, float depth, Surface s)
            {
                const V axis = Unit(b - a);
                const V x = Unit(Cross(std::abs(axis.y) < .95f ? Y : X, axis)) * (width * .5f);
                const V y = Unit(Cross(axis, x)) * (depth * .5f);
                Part((a + b) * .5f);
                Quad(a - x - y, a - x + y, a + x + y, a + x - y, s);
                Quad(b - x - y, b + x - y, b + x + y, b - x + y, s);
                for (float sign : {-1.f, 1.f})
                {
                    const V u = x * sign, v = y * sign;
                    Quad(a + u - v, a + u + v, b + u + v, b + u - v, s);
                    Quad(a + u + v, a - u + v, b - u + v, b + u + v, s);
                }
            }

            // Raised tile with bevelled edges and a closed back, also visible once shed.
            void Tile(V a, V b, V c, V d, Surface s, float height = .049f)
            {
                const V center = (a + b + c + d) * .25f;
                const V lift = Unit(Cross(b - a, d - a)) * height;
                const V corners[] = {a, b, c, d};
                V face[4];
                Part(center);
                for (int i = 0; i < 4; ++i)
                    face[i] = Mix(corners[i], center, .063f) + lift;
                Quad(face[0], face[1], face[2], face[3], s);
                Quad(d, c, b, a, Iron);
                for (int i = 0; i < 4; ++i)
                {
                    const int j = (i + 1) % 4;
                    Quad(corners[i], corners[j], face[j], face[i], s);
                }
            }

            // Frustum between two positive radii, with optional end plates.
            void Tube(V a, V b, float r0, float r1, Surface s, int sides = 10, bool caps = true)
            {
                const V axis = Unit(b - a);
                const V x = Unit(Cross(std::abs(axis.y) < .95f ? Y : X, axis));
                const V y = Cross(axis, x);
                Part((a + b) * .5f);
                V prev = x;
                for (int i = 1; i <= sides; ++i)
                {
                    const float angle = Tau * float(i) / float(sides);
                    const V next = i == sides ? x : x * std::cos(angle) + y * std::sin(angle);
                    Quad(a + prev * r0, a + next * r0, b + next * r1, b + prev * r1, s);
                    if (caps)
                    {
                        Triangle(a, a + next * r0, a + prev * r0, s);
                        Triangle(b, b + prev * r1, b + next * r1, s);
                    }
                    prev = next;
                }
            }
        };

        struct Section
        {
            float z, width, height, y;
            V At(float sector) const
            {
                const V r = Radial((sector - .5f) * Tau / 12.f);
                return {width * r.x, y + height * r.y, z};
            }
        };

        // Pressure hull and replaceable shingles. A shallow recess between courses reveals the black frame.
        enum Body
        {
            Keel,
            Nacelle,
            Canopy
        };
        // Local UV on one removable plate. Decals, recess surrounds and fasteners move with the plate.
        struct Plate
        {
            Geometry& g;
            V origin;
            const Section& aft;
            const Section& fore;
            const Section& previous;
            const Section& following;
            int sector;
            bool curved;

            V Point(float u, float v, float height) const
            {
                const float angle = sector + v;
                V a = aft.At(angle), b = fore.At(angle);
                V p = Mix(a, b, u);
                if (curved)
                {
                    // Interpolate the canopy through its measured cross sections with matching tangents.
                    V d0 = (b - previous.At(angle)) * .5f, d1 = (following.At(angle) - a) * .5f;
                    p = p + ((d0 - (b - a)) * (1 - u) + ((b - a) - d1) * u) * (u * (1 - u));
                }
                return origin + p + Radial((angle - .5f) * Tau / 12) * height;
            }

            void Skin(Surface finish)
            {
                g.Part(Point(.5f, .5f, 0));
                const int rows = curved ? 4 : 1;
                constexpr int strips = 4;
                constexpr float depth = .052f;
                auto normal = [&](float u, float v)
                {
                    const V p = g.frame.Map(Point(u, v, depth));
                    return Unit(
                        Cross(g.frame.Map(Point(u, v + .01f, depth)) - p, g.frame.Map(Point(u + .01f, v, depth)) - p));
                };
                for (int j = 0; j < rows; ++j)
                {
                    const float a = .031f + .938f * float(j) / rows, b = .031f + .938f * float(j + 1) / rows;
                    for (int i = 0; i < strips; ++i)
                    {
                        const float c = .048f + .904f * float(i) / strips, d = .048f + .904f * float(i + 1) / strips;
                        const V p = Point(a, c, depth), q = Point(a, d, depth), r = Point(b, d, depth),
                                s = Point(b, c, depth);
                        const V pp = Point(j == 0 ? .012f : a, i == 0 ? .014f : c, .003f);
                        const V qq = Point(j == 0 ? .012f : a, i == strips - 1 ? .986f : d, .003f);
                        const V rr = Point(j == rows - 1 ? .988f : b, i == strips - 1 ? .986f : d, .003f);
                        const V ss = Point(j == rows - 1 ? .988f : b, i == 0 ? .014f : c, .003f);
                        auto emit = [&](V pos, V n)
                        { g.out.push_back({g.frame.Map(pos), finish.material, n, finish.tint}); };
                        const V pn = normal(a, c), rn = normal(b, d);
                        emit(p, pn);
                        emit(q, normal(a, d));
                        emit(r, rn);
                        emit(r, rn);
                        emit(s, normal(b, c));
                        emit(p, pn);
                        g.Quad(ss, rr, qq, pp, Iron);
                        const Surface trim = finish.material == Glass ? Alloy : finish;
                        if (i == 0)
                            g.Quad(pp, p, s, ss, trim);
                        if (i == strips - 1)
                            g.Quad(qq, rr, r, q, trim);
                        if (j == 0)
                            g.Quad(pp, qq, q, p, trim);
                        if (j == rows - 1)
                            g.Quad(ss, s, r, rr, trim);
                    }
                }
            }

            // Screen-oriented coordinates on port and starboard. Subdivide large strokes to hug the curved plate.
            void Mark(float x, float y, float w, float h, Surface ink, float layer = .061f, float lean = 0)
            {
                auto sample = [&](float u, float v)
                {
                    float a = x + w * u + lean * v, b = y + h * v;
                    return sector >= 4 && sector <= 8 ? Point(1 - a, b, layer) : Point(a, 1 - b, layer);
                };
                const int steps = h > .36f ? 3 : 1;
                for (int j = 0; j < steps; ++j)
                {
                    float top = float(j) / steps, bottom = float(j + 1) / steps;
                    g.Quad(sample(0, top), sample(1, top), sample(1, bottom), sample(0, bottom), ink);
                }
            }

            void Detail(Body body, int row)
            {
                const bool side = sector == 0 || sector == 6;
                if (curved)
                {
                    if (sector == 1 || sector == 5)
                    {
                        Mark(.065f, .72f, .87f, .135f, Black, .073f);
                        Mark(.072f, .738f, .85f, .042f, Gold, .082f);
                    }
                    return;
                }
                if (!side && sector != 1 && sector != 5 && sector != 2 && sector != 4 && sector != 7 && sector != 11)
                    return;
                const Surface ink{Paint, 0x17213a};
                if (body == Nacelle && row == 4 && side)
                {
                    // Expedition number 07 and split chevron.
                    Mark(.10f, .21f, .061f, .57f, ink);
                    Mark(.225f, .21f, .061f, .57f, ink);
                    for (float y : {.21f, .65f})
                        Mark(.16f, y, .066f, .13f, ink);
                    Mark(.328f, .21f, .186f, .134f, ink);
                    Mark(.449f, .344f, .065f, .436f, ink, .063f, -.083f);
                    for (float shift : {0.f, .133f})
                    {
                        Mark(.621f + shift, .16f, .067f, .338f, Vermilion, .068f, .1f);
                        Mark(.721f + shift, .5f, .067f, .338f, Vermilion, .068f, -.1f);
                    }
                }
                else if ((body == Nacelle && row == 5 && side) || (body == Keel && row == 7 && side) ||
                         (body == Nacelle && row == 0 && side) ||
                         ((row == 2 || row == 4) && (sector == 2 || sector == 4)))
                {
                    Mark(.14f, .135f, .59f, .73f, ink);
                    Mark(.159f, .175f, .549f, .65f, Iron, .069f);
                    Mark(.188f, .225f, .493f, .55f, Grey, .076f);
                    Mark(.29f, .405f, .291f, .201f, Black, .084f);
                    Mark(.33f, .44f, .21f, .09f, Gold, .091f);
                    for (int i = 0; i < 3; ++i)
                        Mark(.8f, .21f + .221f * i, .09f, .11f, ink, .066f, -.026f);
                }
                else if ((row == 3 && body == Nacelle) || (row == 5 && body == Keel))
                {
                    Mark(.11f, .087f, .063f, .82f, ink);
                    Mark(.807f, .087f, .079f, .82f, White);
                    if (side)
                        Mark(.35f, .28f, .27f, .44f, White);
                }
                else if ((row + sector) % 3 == 1)
                {
                    Mark(.14f, .18f, .63f, .054f, Iron);
                    Mark(.14f, .275f, .39f, .054f, Iron);
                    Mark(.14f, .55f, .115f, .18f, Vermilion);
                }
                for (float x : {.058f, .914f})
                    for (float y : {.102f, .845f})
                        Mark(x, y, .027f, .055f, Black);
            }
        };

        inline void Shell(Geometry& g, V origin, Body body, std::initializer_list<Section> stations)
        {
            const Section* prev = stations.begin();
            for (const Section* next = prev + 1; next != stations.end(); ++prev, ++next)
            {
                const int row = static_cast<int>(prev - stations.begin());
                const V rear = origin + V{0, prev->y, prev->z}, fore = origin + V{0, next->y, next->z};
                g.Part((rear + fore) * .5f);
                for (int i = 0; i < 12; ++i)
                {
                    const float k = float(i);
                    const V a = origin + prev->At(k), b = origin + prev->At(k + 1);
                    const V c = origin + next->At(k + 1), d = origin + next->At(k);
                    g.Quad(a, b, c, d, Black);
                    g.Triangle(rear + Z * .012f, b, a, Iron);
                    g.Triangle(fore - Z * .012f, d, c, Iron);
                }
                for (int i = 0; i < 12; ++i)
                {
                    const bool top = i >= 1 && i <= 5;
                    Surface finish = (row * 3 + i) % 7 == 0 ? Grey : White;
                    if (body == Canopy)
                    {
                        if (!top)
                            continue;
                        finish = (row == 0 || row == 4) ? White : Window;
                    }
                    if (body == Keel)
                    {
                        if ((row == 1 || row == 3) && i != 3 && i != 9)
                            continue;
                        if (i == 9 || i == 8 || i == 10)
                            finish = Iron;
                        if ((row == 5 && (i == 0 || i == 6)) || (i == 3 && row < 5))
                            finish = Vermilion;
                    }
                    if (body == Nacelle)
                    {
                        if (row == 1)
                            continue;
                        if (row == 3 || (i == 3 && row == 2))
                            finish = Vermilion;
                        if (i == 8 || i == 10)
                            finish = Black;
                    }
                    Plate plate{g,
                                origin,
                                *prev,
                                *next,
                                row ? prev[-1] : *prev,
                                next + 1 == stations.end() ? *next : next[1],
                                i,
                                body == Canopy};
                    plate.Skin(finish);
                    plate.Detail(body, row);
                }
            }
        }

        // Exit plane is at p. Three independent throttle envelopes flutter within the ceramic nozzle petals.
        inline void Drive(Geometry& g, V p, float scale, float phase)
        {
            auto axial = [&](float z) { return p + Z * (scale * z); };
            g.Tube(axial(.13f), axial(1.35f), .69f * scale, .9f * scale, Black, 24);
            g.Tube(axial(.01f), axial(.73f), .64f * scale, .48f * scale, Iron, 24, false);
            for (int i = 0; i < 5; ++i)
            {
                const float z = .48f + .14f * i;
                const float r = scale * (.78f + .026f * i);
                g.Tube(axial(z), axial(z + .064f), r, r, i == 3 ? Gold : Alloy, 24, false);
            }
            for (int i = 0; i < 18; ++i)
            {
                const float a = Tau * float(i) / 18;
                const V x = Radial(a), y = Radial(a + .324f);
                g.Tile(axial(0) + x * (.67f * scale), axial(0) + y * (.67f * scale), axial(.52f) + y * (.75f * scale),
                       axial(.52f) + x * (.75f * scale), i % 3 ? Iron : Alloy);
                if (i % 3 == 0)
                    g.Beam(axial(.43f) + x * (.8f * scale), axial(1.28f) + x * (.96f * scale), .11f, .09f, Black);
            }

            const float burn = g.engines ? 1 - Ease(33.8f + phase * .3f, 36.5f + phase * .3f, g.tide) : 0;
            const float pulse = 1 + .09f * std::sin(17 * g.time + phase) + .055f * std::sin(32 * g.time + 2 * phase);
            const Surface core = burn > .02f ? Surface{Reactor, 0xdbfaff} : Black;
            g.Tube(axial(.082f), axial(.12f), .58f * scale, .58f * scale, core, 24);
            g.Tube(axial(.034f), axial(.08f), .36f * scale, .4f * scale, Iron, 20, false);

            // At cutoff the jets retract behind the throat. Keep the triangle count and finite thickness.
            const Surface jet = burn > .02f ? Surface{Plume, 0x539aff} : Black;
            const V nozzle = axial(.28f * (1 - burn));
            const float power = burn * pulse;
            g.Tube(nozzle - Z * (scale * (1.84f * power + .04f)), nozzle, .023f, .31f * scale, jet, 12);
            for (int i = 0; i < 8; ++i)
            {
                const V radial = Radial(Tau * i / 8.f) * scale;
                const float flicker = .88f + .24f * std::sin(21 * g.time + float(i) + phase);
                g.Tube(nozzle + radial * .31f - Z * (scale * (power * flicker + .04f)), nozzle + radial * .45f, .014f,
                       .073f * scale, jet, 5);
            }
        }

        inline void Spine(Geometry& g)
        {
            Shell(g, {}, Keel,
                  {{-4.95f, 1.1f, 1, 0},
                   {-4.1f, 1.32f, 1.06f, 0},
                   {-3.48f, 1.25f, .97f, 0},
                   {-2.16f, 1.38f, 1.02f, 0},
                   {-.54f, 1.25f, .91f, 0},
                   {.48f, 1.46f, 1.01f, 0},
                   {1.24f, 1.51f, 1.06f, 0},
                   {2.61f, 1.43f, .92f, -.04f},
                   {3.92f, 1.13f, .72f, -.12f},
                   {5.1f, .71f, .43f, -.16f},
                   {5.76f, .36f, .24f, -.14f}});
            Shell(g, {}, Canopy,
                  {{1.08f, .69f, .37f, .74f},
                   {2.09f, .92f, .71f, .79f},
                   {3.16f, .87f, .74f, .7f},
                   {4.09f, .72f, .52f, .56f},
                   {4.81f, .52f, .35f, .24f},
                   {5.23f, .32f, .26f, .02f}});
            Drive(g, {0, 0, -5.95f}, 1.15f, 0);
            g.Tube({0, -.14f, 5.73f}, {0, -.14f, 5.91f}, .21f, .18f, Black, 16);
            g.Tube({0, -.14f, 5.91f}, {0, -.14f, 5.96f}, .154f, .149f, Window, 16);
            for (float side : {-1.f, 1.f})
            {
                // Service galleries and pressure lines bridging the exposed reactor bay.
                for (int i = 0; i < 7; ++i)
                {
                    const float angle = (i - 3) * .39f;
                    const V a{side * std::cos(angle), std::sin(angle), 0};
                    const V p{a.x * 1.36f, a.y * 1.02f, -2.23f}, q{a.x * 1.27f, a.y * .98f, -.44f};
                    g.Tube(p, q, .079f, .079f, i % 3 ? Alloy : Gold, 8);
                    for (float t : {.22f, .76f})
                        g.Tube(Mix(p, q, t), Mix(p, q, t + .065f), .107f, .107f, Black, 8);
                    g.Beam({a.x * 1.32f, a.y * 1.05f, -4.18f}, {a.x * 1.28f, a.y * 1.01f, -3.39f}, .083f, .082f, Iron);
                }
                g.Beam({side * 1.39f, .31f, 2.3f}, {side * .74f, .01f, 5.25f}, .103f, .092f, Iron);
                g.Beam({side * 1.42f, .32f, 2.3f}, {side * 1.16f, .227f, 3.51f}, .058f, .065f, Ice);
                // Louvered chin inlets and forward ranging whiskers.
                const V chin{side * .88f, -.425f, 3.9f};
                g.Beam(chin - Z * .63f, chin + Z * .295f, .24f, .146f, Black);
                for (int i = 0; i < 6; ++i)
                {
                    const V vent = chin + Z * (.132f * i - .522f);
                    g.Beam(vent + V{side * .1f, .064f, 0}, vent + V{side * .14f, -.082f, -.062f}, .062f, .069f, Alloy);
                }
                const V whisker{side * .74f, .15f, 4.42f};
                g.Tube(whisker, whisker + Z * .91f, .078f, .046f, White, 10);
                g.Tube(whisker + Z * .91f, whisker + Z * 1.29f, .029f, .022f, Gold, 8);
                g.Tube(whisker + Z * 1.29f, whisker + Z * 1.36f, .031f, .025f, Ice, 8);
                // A pair of canted survey masts with parallax sights.
                const V foot{side * .95f, .54f, -2.88f}, head{side * 1.65f, 1.42f, -3.54f};
                g.Tube(foot, head, .086f, .042f, Alloy, 8);
                g.Tube(head - Z * .25f, head + Z * .35f, .088f, .12f, White, 10);
                g.Tube(head + Z * .35f, head + Z * .41f, .095f, .091f, Window, 10);
                g.Tube(head - Z * .32f, head - Z * .25f, .049f, .053f, Ice, 8);
            }
            // Folded high-gain dish above the aft deck, with a tripod-suspended feed.
            const V base{0, 1.02f, -3.21f}, axis = Unit(V{-.18f, .76f, -.64f});
            const V rim = base + axis * .415f;
            g.Tube(base - Y * .23f, base + axis * .24f, .16f, .15f, Iron);
            g.Tube(base + axis * .17f, rim, .15f, .56f, White, 24, false);
            g.Tube(base + axis * .19f, rim + axis * .02f, .12f, .534f, Gold, 24, false);
            for (int i = 0; i < 3; ++i)
            {
                const V x = Unit(Cross(Y, axis)), y = Cross(axis, x);
                const V ray = Radial(Tau * i / 3);
                g.Beam(rim + x * (ray.x * .52f) + y * (ray.y * .52f), rim + axis * .32f, .024f, .024f, Alloy);
            }
            g.Tube(rim + axis * .28f, rim + axis * .4f, .061f, .048f, Black);
        }

        inline void Outrigger(Geometry& g, float side)
        {
            const V pod{3.25f * side, 0, 0};
            Shell(g, pod, Nacelle,
                  {{-4.4f, .86f, .83f, 0},
                   {-3.47f, .93f, .91f, 0},
                   {-2.92f, .82f, .8f, 0},
                   {-1.38f, .86f, .84f, 0},
                   {-.91f, .83f, .81f, 0},
                   {.35f, .74f, .72f, 0},
                   {1.68f, .5f, .46f, -.08f},
                   {2.31f, .29f, .28f, -.11f}});
            Drive(g, pod - Z * 5.4f, .91f, side + 2);
            for (int i = 0; i < 12; ++i)
            {
                V offset = Radial(Tau * i / 12.f);
                g.Beam(pod + offset * .918f - Z * 3.49f, pod + offset * .831f - Z * 2.89f, .114f, .113f, Iron);
            }
            // Load-bearing sweep and exposed diagonal bracing. The aft cooling array fills the gap.
            auto wing = [&](float u, float v) { return V{side * (1.11f + 1.91f * u), .09f - .21f * u, v - 1.65f * u}; };
            for (float z : {1.8f, .29f, -1.42f})
                g.Beam(wing(0, z), wing(1, z), .32f, .36f, Iron);
            for (int i = 0; i < 4; ++i)
            {
                const float u = i * .25f, v = u + .247f;
                V a = wing(u, .25f) + Y * .17f, b = wing(u, 1.94f) + Y * .17f;
                V c = wing(v, 1.94f) + Y * .17f, d = wing(v, .25f) + Y * .17f;
                if (side < 0)
                {
                    std::swap(a, d);
                    std::swap(b, c);
                }
                g.Tile(a, b, c, d, i == 2 ? Vermilion : White, .11f);
                g.Tile(d - Y * .34f, c - Y * .34f, b - Y * .34f, a - Y * .34f, Grey, .09f);
                g.Beam(wing(u, -1.42f), wing(v, .27f), .098f, .093f, Gold);
            }
            for (int i = 0; i < 12; ++i)
            {
                const float z = -1.22f + .115f * i;
                g.Beam(wing(0, z) + Y * .12f, wing(1, z) + Y * .12f, .069f, .119f, i % 4 == 0 ? Alloy : Black);
            }
            // Twin raked stabilizers, painted bars and separate navigation beacons.
            const V root = pod + V{side * .4f, .38f, -3.72f}, tip = pod + V{side * 1.18f, 1.58f, -4.61f};
            for (int i = 0; i < 5; ++i)
            {
                const float t = .2f * i;
                V a = Mix(root, tip, t), b = Mix(root, tip, t + .198f);
                V c = b + Z * (1.97f - 1.43f * (t + .198f)), d = a + Z * (1.97f - 1.43f * t);
                Surface color = i == 3 ? Vermilion : White;
                g.Tile(a, b, c, d, color, .068f);
                g.Tile(d, c, b, a, color, .069f);
            }
            const Surface nav{Lamp, side < 0 ? 0xff3920u : 0x46ffbeu};
            g.Beam(tip - Z * .12f, tip + Z * .48f, .13f, .115f, Black);
            g.Beam(tip - Z * .18f, tip + Z * .12f, .14f, .128f, nav);
            const V outer = pod + X * (side * .865f);
            for (int i = 0; i < 7; ++i)
            {
                const float z = -2.77f + .164f * i;
                g.Beam(outer + V{.021f * side, -.19f, z}, outer + V{.021f * side, .19f, z + .13f}, .072f, .089f, Iron);
            }
            g.Beam(pod + V{0, .924f, -4.3f}, pod + V{0, .949f, -3.56f}, .26f, .069f, Black);
            for (int i = 0; i < 4; ++i)
            {
                const V p = pod + V{0, .98f, -4.2f + .16f * i};
                g.Beam(p - X * .103f, p + X * .103f, .071f, .032f, i == 0 ? Ice : Gold);
            }
            // Shielded instrument bus and a comb of spectrometer pickups over the slotted radiator.
            const V bus = pod + V{side * .808f, .525f, -2.77f};
            for (float z : {0.f, .67f, 1.31f})
            {
                const V p = bus + Z * z;
                g.Beam(p - V{side * .148f, .131f, 0}, p, .105f, .109f, Black);
                g.Tube(p - Z * .058f, p + Z * .058f, .076f, .076f, Alloy, 8);
            }
            g.Tube(bus - Z * .14f, bus + Z * 1.45f, .044f, .044f, Gold, 8);
            g.Tube(bus - Z * .23f, bus - Z * .095f, .064f, .064f, Ice, 8);
            const V sensor = pod + V{side * .49f, .49f, .41f};
            g.Beam(sensor - Z * .328f, sensor + Z * .54f, .168f, .139f, Iron);
            for (int i = 0; i < 4; ++i)
            {
                const V a = sensor + Z * (.156f * i - .14f);
                const V b = a + V{side * .17f, .29f, .25f} * (1 - .127f * i);
                g.Tube(a, b, .033f, .021f, Alloy, 6);
                g.Tube(b, b + Z * .142f, .034f, .019f, i == 0 ? Ice : Gold, 6);
            }
            // Concentric survey lens barrel and two forward probes on the nose fairing.
            const V collar = pod + V{0, -.081f, 1.73f};
            g.Tube(collar, collar + Z * .069f, .54f, .509f, Iron, 24, false);
            g.Tube(collar + Z * .07f, collar + Z * .104f, .506f, .49f, Gold, 24, false);
            for (float sign : {-1.f, 1.f})
            {
                const V rootPin = collar + V{.38f * side, sign * .265f, 0};
                const V end = rootPin + V{side * .052f, sign * .058f, 1.08f};
                g.Tube(rootPin, end, .05f, .019f, Iron, 8);
                g.Tube(end, end + Z * .077f, .027f, .022f, Gold, 8);
            }
            // Lidar and reaction-control ports.
            const V front = pod + V{0, -.11f, 2.25f};
            g.Tube(front, front + Z * .24f, .25f, .22f, Iron, 16);
            g.Tube(front + Z * .24f, front + Z * .27f, .19f, .173f, Window, 16);
            for (float sign : {-1.f, 1.f})
            {
                const V dir{side * .78f, sign * .63f, 0};
                const V p = pod + dir * .68f - Z * 3.91f;
                g.Tube(p, p + dir * .34f, .154f, .215f, Iron, 12, false);
                g.Tube(p + dir * .1f, p + dir * .29f, .149f, .176f, Black, 12);
                const float burn = g.engines ? Ease(.45f, .92f, std::sin(1.77f * g.time + side * 2 + sign)) *
                                                   (1 - Ease(32, 35, g.tide))
                                             : 0;
                g.Tube(p + dir * .22f, p + dir * (.27f + .76f * burn), .092f, .018f,
                       burn > .074f ? Surface{Plume, 0x86caff} : Black, 8);
            }
        }

        struct Asteroid
        {
            V center;
            float radius;
            float onset;
            uint32_t seed;
            int order;
        };

        // An octahedral lattice keeps the samples on shared fracture edges identical before separation.
        // Each of the 32 chunks owns its jagged outer crust and the three newly exposed fracture walls.
        inline void Boulder(Geometry& g, Asteroid rock)
        {
            const float phase = Tau * Noise(rock.seed);
            const float age = g.tide - rock.onset;
            const float stretch = Ease(0, 10, age);
            const float width = rock.radius * (1 - .67f * stretch);
            const float length = rock.radius * (1 + 4.8f * stretch);
            Frame spin;
            spin.Rotate(g.time * .28f + phase, g.time * .17f + 2 * phase);
            uint32_t index = 0;
            auto chunk = [&](V a, V b, V c)
            {
                const uint32_t id = rock.seed + (++index) * 16;
                const float drift = Ease(3.2f + 2 * Noise(id), 10.9f, age);
                const V normal = Unit(spin.Map(a + b + c));
                const V kick = (normal + Direction(id + 1) * .49f) * drift;
                Frame tumble;
                tumble.Rotate(drift * (7 * Noise(id + 3) - 3.5f), drift * (7 * Noise(id + 4) - 3.5f));
                auto deform = [&](V p) { return V{p.x * width, p.y * width * .87f, p.z * length}; };
                g.frame.center = rock.center + deform(normal * .51f + kick * 1.86f);
                g.frame.pivot = Unit(a + b + c) * .51f;
                g.frame.x = deform(tumble.Map(spin.x));
                g.frame.y = deform(tumble.Map(spin.y));
                g.frame.z = deform(tumble.Map(spin.z));
                // At zero drift use the same affine frame for every chunk, including edge rounding.
                if (drift == 0)
                {
                    g.frame.center = rock.center;
                    g.frame.pivot = {};
                }
                auto point = [&](V p)
                {
                    V v = Unit(p);
                    const float coarse = std::sin(5 * v.x + phase) * std::cos(4 * v.y - 3 * v.z + phase);
                    const float fine = std::sin(13 * v.z - 7 * v.x + phase) * std::cos(21 * v.y + phase);
                    return v * (.94f + .17f * coarse + .097f * fine + .041f * std::sin(41 * v.x + 35 * v.z));
                };
                const int n = rock.order;
                const Surface inside{Rock, 0x887369};
                const Surface outside{Rock, Noise(id + 5) < .32f ? 0x675c59u : 0x817873u};
                std::array<V, 9> last{}, row{};
                for (int j = 0; j <= n; ++j)
                {
                    for (int i = 0; i <= n - j; ++i)
                    {
                        row[i] = point(a * float(n - i - j) + b * float(i) + c * float(j));
                        if (!j && i)
                            g.Triangle({}, row[i], row[i - 1], inside);
                        if (!j)
                            continue;
                        g.Triangle(last[i], last[i + 1], row[i], outside);
                        if (i)
                            g.Triangle(row[i - 1], last[i], row[i], outside);
                        else
                            g.Triangle({}, last[0], row[0], inside);
                        if (i == n - j)
                            g.Triangle({}, row[i], last[i + 1], inside);
                    }
                    row.swap(last);
                }
            };
            for (float sx : {-1.f, 1.f})
                for (float sy : {-1.f, 1.f})
                    for (float sz : {-1.f, 1.f})
                    {
                        const V a = X * sx, b = sy * sx * sz > 0 ? Y * sy : Z * sz,
                                c = sy * sx * sz > 0 ? Z * sz : Y * sy;
                        const V ab = (a + b) * .5f, bc = (b + c) * .5f, ca = (c + a) * .5f;
                        chunk(a, ab, ca);
                        chunk(b, bc, ab);
                        chunk(c, ca, bc);
                        chunk(ab, bc, ca);
                    }
        }

        inline void Belt(Geometry& g, bool hidden)
        {
            // Park outside the free-flight box plus the maximum primary and shadow ray lengths.
            const V park = hidden ? V{1300, 0, 0} : V{};
            const float t = g.time;
            const float veer = Ease(19, 24, t);
            Boulder(g, {{8 + 9.5f * veer + park.x, -5 * veer, 4 - 4 * (t - 19)}, 2.07f, 14, 7503, 8});
            Boulder(g, {park + V{-8.5f, -2.4f, 3 * (6 - t)}, 1.61f, 15, 961, 5});
            Boulder(g, {park + V{8.2f, 2.6f, 3.8f * (12 - t)}, 1.22f, 14, 105, 5});
            Boulder(g, {park + V{-8, 3.2f, 4.3f * (21 - t)}, 1.81f, 15.1f, 133, 6});
            Boulder(g, {park + V{4.3f, 6.8f, 4.6f * (24 - t)}, 1.25f, 16, 591, 5});
            Boulder(g, {park + V{-7.5f, -4.5f, 4.1f * (26 - t)}, 1.08f, 17, 963, 5});
            for (uint32_t i = 0; i < 31; ++i)
            {
                const uint32_t seed = 3497 + i * 727;
                const float x = (i % 2 ? -1 : 1) * (16 + Noise(seed) * 35);
                const float y = Noise(seed + 1) * 38 - 19;
                const float z = (5 + 24 * Noise(seed + 2) - t) * (3 + Noise(seed + 3) * 2);
                Boulder(g, {park + V{x, y, z}, .43f + Noise(seed + 4) * 1.58f, 13 + Noise(seed + 5) * 5, seed,
                            i < 11 ? 3 : 2});
            }
        }

        // Bright, short-lived ejecta from two failing couplings, followed by a train of heated splinters.
        inline void Ejecta(Geometry& g)
        {
            g.frame = {};
            for (uint32_t i = 0; i < 480; ++i)
            {
                const uint32_t id = i * 31 + 200;
                const float onset = (i < 140 ? 34.7f : i < 280 ? 36.8f : 33 + 7.8f * Noise(id)) + .42f * Noise(id + 1);
                const float age = g.tide - onset;
                const float life = 1.1f + 4.2f * Noise(id + 2);
                const float fall = (std::max)(0.f, g.tide - 39);
                const V velocity = Direction(id + 3) * (1.3f + 2.7f * Noise(id + 5));
                const float u = std::clamp(age / life, 0.f, 1.f);
                const V axis = Unit(velocity + Z * (.2f + 3 * u + fall));
                const V x = Unit(Cross(axis, std::abs(axis.y) < .9f ? Y : X)) * (.012f + .038f * Noise(id + 6));
                const V y = Cross(axis, x);
                const V source = i < 140 ? V{0, 0, 2} : i < 280 ? V{3.1f, 0, -4} : Direction(id + 7) * 2;
                V p = source + velocity * (u * life) + Z * (age * age * 1.4f + fall * fall * 2.6f);
                const bool hot = age >= 0 && age < life;
                if (!hot)
                    p = {1200 + float(i % 20), float(i / 20), 0};
                const V tip = p + axis * ((.12f + Noise(id + 9)) * (.28f + u * 1.2f));
                const Surface s{hot ? Spark : Carbon, u < .25f ? 0xffe4a8u : u < .62f ? 0xff993fu : 0xc93a0fu};
                const V a = p + x, b = p + y - x * .5f, c = p - y - x * .5f;
                g.Triangle(a, c, b, s);
                g.Triangle(a, b, tip, s);
                g.Triangle(b, c, tip, s);
                g.Triangle(c, a, tip, s);
            }
        }
    } // namespace Vessel

    /// Refill the DXR mesh in caller-owned storage. Time is absolute seconds. Flags never change topology.
    inline void BuildMoving(Mesh& out, float time, uint32_t flags)
    {
        out.clear();
        out.reserve(150000);
        Vessel::Geometry g{out, time, (flags & 32u) ? 0.f : time, (flags & 64u) == 0};
        Vessel::Spine(g);
        Vessel::Outrigger(g, -1);
        Vessel::Outrigger(g, 1);
        Vessel::Ejecta(g);
        Vessel::Belt(g, (flags & 16u) != 0);
    }
} // namespace EventHorizon
