#pragma once

#include "Snow.h"
#include <DirectXMath.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <vector>

namespace Avalanche
{
    // Unindexed world-space triangles, in metres. Tint is sRGB packed as 0xRRGGBB.
    struct Vertex
    {
        DirectX::XMFLOAT3 p;
        uint32_t material;
        DirectX::XMFLOAT3 n;
        uint32_t tint;
    };
    static_assert(sizeof(Vertex) == 32);
    using Mesh = std::vector<Vertex>;

    inline float CatX(float t)
    {
        // Brake on the valley floor before the escarpment, clear of the main chute.
        const float braking = std::clamp(t - 11.f, 0.f, 3.f);
        return -31.f + 6.f * (std::min)(11.f, t) + braking * (6.f - braking);
    }

    namespace Alpine
    {
        using V = DirectX::XMFLOAT3;
        constexpr V X{1, 0, 0}, Y{0, 1, 0}, Z{0, 0, 1};
        constexpr float Tau = 6.283185307f;

        enum Finish : uint32_t
        {
            Wood = 10,
            Needles,
            SnowCap,
            Enamel,
            Steel,
            Rubber,
            Glass,
            Interior,
            Lamp,
            Masonry
        };
        struct Surface
        {
            Finish material;
            uint32_t tint;
        };
        constexpr Surface Drift{SnowCap, 0xf4f9ff}, Bark{Wood, 0x513528}, Cut{Wood, 0xc18754}, Trim{Wood, 0xe9d8bb},
            Slate{Masonry, 0x68626a}, Warm{Interior, 0xffb65a};
        constexpr Surface Red{Enamel, 0xe72419}, Oxide{Enamel, 0x981715}, Cream{Enamel, 0xfff3d8},
            Chrome{Steel, 0xbac5ce}, Gunmetal{Steel, 0x606d77}, Black{Rubber, 0x21242b}, Pane{Glass, 0x486d82},
            Tail{Lamp, 0xff270a}, Amber{Lamp, 0xff910f}, White{Lamp, 0xfff0c9};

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
        inline V Unit(V v)
        {
            return v * (1.f / std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z));
        }
        inline V Radial(float a)
        {
            return {std::cos(a), 0, std::sin(a)};
        }
        inline float Ease(float t)
        {
            const float f = std::clamp(t, 0.f, 1.f);
            return f * f * (3 - 2 * f);
        }
        // Key the variation to the individual tree or course, independent of playback order.
        inline float Sample(uint32_t n)
        {
            n ^= n >> 16;
            n *= 0x7feb352du;
            n ^= n >> 15;
            n *= 0x846ca68bu;
            return static_cast<float>((n ^ (n >> 16)) >> 8) / 16777216.f;
        }

        struct Frame
        {
            V origin, x = X, y = Y, z = Z;
            V Map(V p) const { return origin + x * p.x + y * p.y + z * p.z; }
        };

        struct Model
        {
            Mesh& out;
            Frame frame;

            void Tri(V a, V b, V c, Surface s) const
            {
                a = frame.Map(a);
                b = frame.Map(b);
                c = frame.Map(c);
                const V n = Unit(Cross(b - a, c - a));
                out.push_back({a, s.material, n, s.tint});
                out.push_back({b, s.material, n, s.tint});
                out.push_back({c, s.material, n, s.tint});
            }
            void Quad(V a, V b, V c, V d, Surface s) const
            {
                Tri(a, b, c, s);
                Tri(c, d, a, s);
            }
            // Extrude a counter-clockwise profile along its normal.
            void Prism(V a, V b, V c, V d, V span, Surface s) const
            {
                Quad(d, c, b, a, s);
                Quad(a + span, b + span, c + span, d + span, s);
                Quad(a, b, b + span, a + span, s);
                Quad(b, c, c + span, b + span, s);
                Quad(c, d, d + span, c + span, s);
                Quad(d, a, a + span, d + span, s);
            }
            void Box(V center, V size, Surface s) const
            {
                const V a = center - size * .5f, b = a + X * size.x;
                Prism(a, b, b + Y * size.y, a + Y * size.y, Z * size.z, s);
            }
            void Beam(V a, V b, float width, float height, Surface s) const
            {
                const V axis = Unit(b - a);
                const V side = Unit(Cross(std::abs(axis.y) < .95f ? Y : X, axis));
                const V u = side * (.5f * width), v = Cross(axis, side) * (.5f * height);
                Prism(a - u - v, a + u - v, a + u + v, a - u + v, b - a, s);
            }
            void Tube(V a, V b, float r, float end, Surface s, int sides = 8, bool closed = true) const
            {
                const V axis = Unit(b - a);
                const V u = Unit(Cross(std::abs(axis.y) < .95f ? Y : X, axis)), v = Cross(axis, u);
                V p = u;
                for (int i = 1; i <= sides; ++i)
                {
                    const float angle = Tau * float(i) / float(sides);
                    const V q = i == sides ? u : u * std::cos(angle) + v * std::sin(angle);
                    Quad(a + p * r, a + q * r, b + q * end, b + p * end, s);
                    if (closed)
                    {
                        Tri(a, a + q * r, a + p * r, s);
                        Tri(b, b + p * end, b + q * end, s);
                    }
                    p = q;
                }
            }
        };

        // Arc length around a track. The bottom run travels backwards at road speed.
        constexpr float Axle = 1.82f, Radius = .48f, Loop = 4 * Axle + Tau * Radius;
        inline V Tread(float distance, float z, float offset)
        {
            float d = std::fmod(distance, Loop);
            if (d < 2 * Axle)
                return {-Axle + d, 1.04f + offset, z};
            d -= 2 * Axle;
            if (d < Tau * .5f * Radius)
                return V{Axle, .56f, z} + V{std::sin(d / Radius), std::cos(d / Radius), 0} * (Radius + offset);
            d -= Tau * .5f * Radius;
            if (d < 2 * Axle)
                return {Axle - d, .08f - offset, z};
            const float angle = (d - 2 * Axle) / Radius;
            return V{-Axle, .56f, z} - V{std::sin(angle), std::cos(angle), 0} * (Radius + offset);
        }

        inline void Tracks(const Model& m, float sign, float travel)
        {
            const float z = sign * 1.25f;
            constexpr int links = 30;
            for (int i = 0; i < links; ++i)
            {
                const float d = travel + Loop * float(i) / links;
                const V a = Tread(d, z - .41f, .037f), b = Tread(d + Loop / links, z - .41f, .037f);
                const V c = Tread(d + Loop / links, z - .41f, -.054f), e = Tread(d, z - .41f, -.054f);
                m.Prism(e, c, b, a, Z * .82f, Black);
                const V shoe = Tread(d + Loop / (2 * links), z, .067f);
                const V along = Unit(b - a) * .034f, up{-along.y, along.x, 0};
                const V p = shoe - Z * .45f;
                m.Prism(p - along - up, p + along - up, p + along + up, p - along + up, Z * .90f, Gunmetal);
            }
            for (int i = -2; i <= 2; ++i)
            {
                const float radius = std::abs(i) == 2 ? .42f : .355f;
                const V axle{float(i) * Axle / 2, .14f + radius, z};
                const V side = Z * sign;
                m.Tube(axle - side * .32f, axle + side * .32f, radius, radius, Black, 16);
                m.Tube(axle + side * .32f, axle + side * .36f, radius * .79f, radius * .7f, Oxide, 12);
                m.Tube(axle + side * .36f, axle + side * .405f, .145f, .125f, Gunmetal);
                for (int j = 0; j < 6; ++j)
                {
                    const float angle = Tau * float(j) / 6 - travel / radius;
                    const V bolt = axle + V{std::cos(angle), std::sin(angle), 0} * .096f;
                    m.Tube(bolt + side * .404f, bolt + side * .423f, .02f, .02f, Chrome, 5);
                }
            }
            m.Box({0, 1.17f, z}, {4.46f, .12f, .93f}, Oxide);
            m.Box({-.18f, 1.22f, z + sign * .47f}, {3.87f, .057f, .035f}, Cream);
        }

        inline void Plow(const Model& m)
        {
            // Dished blade with a replaceable cutting edge, raised wings and hydraulic rams.
            const V rib[] = {{3.38f, .08f, 0}, {3.11f, .34f, 0}, {2.98f, .78f, 0}, {3.09f, 1.28f, 0}};
            for (int i = 1; i <= 3; ++i)
            {
                m.Beam(rib[i - 1], rib[i], 4.04f, .105f, Red);
                for (float z : {-1.98f, -1.25f, -.55f, .55f, 1.25f, 1.98f})
                {
                    const V shift{-.073f, 0, z};
                    m.Beam(rib[i - 1] + shift, rib[i] + shift, .065f, .23f, Oxide);
                }
            }
            m.Box({3.4f, .105f, 0}, {.13f, .13f, 4.13f}, Chrome);
            m.Box({3.1f, 1.27f, 0}, {.15f, .105f, 4.13f}, Gunmetal);
            for (float side : {-1.f, 1.f})
            {
                const V dz = Z * side;
                m.Beam(V{1.6f, .53f, 0} + dz * .55f, rib[1] + dz * .65f, .19f, .25f, Gunmetal);
                m.Tube(V{2.05f, .73f, 0} + dz * .62f, V{2.57f, .88f, 0} + dz * .75f, .097f, .097f, Oxide);
                m.Tube(V{2.57f, .88f, 0} + dz * .75f, V{2.98f, .995f, 0} + dz * .85f, .052f, .052f, Chrome);
                m.Beam(V{3.15f, .69f, 0} + dz * 1.97f, V{3.55f, .69f, 0} + dz * 2.48f, .12f, 1.17f, Red);
                m.Tube(V{3.52f, 1.19f, 0} + dz * 2.46f, V{3.52f, 1.85f, 0} + dz * 2.46f, .025f, .017f, Cream);
                m.Box(V{3.52f, 1.87f, 0} + dz * 2.46f, {.085f, .09f, .085f}, Amber);
                for (float h : {.43f, .81f})
                {
                    const V center = V{3.307f, h, 0} + dz * 2.283f;
                    const V d = X * .123f + dz * .157f + Y * .092f;
                    m.Beam(center - d, center + d, .032f, .105f, Cream);
                }
            }
        }

        inline void Cargo(const Model& m)
        {
            m.Box({-1.34f, 1.52f, 0}, {1.72f, .68f, 2.36f}, Red);
            m.Box({-1.35f, 1.89f, 0}, {1.79f, .09f, 2.42f}, Oxide);
            m.Box({-2.214f, 1.56f, 0}, {.04f, .46f, 1.55f}, Black);
            for (int i = -3; i <= 3; ++i)
                m.Box({-2.25f, 1.56f + .061f * float(i), 0}, {.071f, .025f, 1.49f}, Gunmetal);
            m.Box({-2.306f, 1.56f, 0}, {.046f, .33f, .34f}, Red);
            m.Box({-2.334f, 1.56f, 0}, {.016f, .249f, .077f}, Cream);
            m.Box({-2.337f, 1.56f, 0}, {.016f, .077f, .249f}, Cream);
            m.Box({-2.22f, 1.18f, 0}, {.27f, .22f, 2.55f}, Black);
            for (int i = -4; i <= 4; ++i)
            {
                const float z = .261f * float(i);
                m.Beam({-2.36f, 1.09f, z - .06f}, {-2.36f, 1.27f, z + .06f}, .115f, .018f, Cream);
            }
            // Rear pintle, shackle, and recovery cable drum.
            m.Box({-2.27f, .88f, 0}, {.36f, .19f, .38f}, Oxide);
            for (float s : {-1.f, 1.f})
            {
                m.Tube({-2.42f, .88f, s * .12f}, {-2.63f, .88f, s * .09f}, .034f, .034f, Chrome);
                m.Tube({-2.63f, .88f, s * .09f}, {-2.68f, .88f, 0}, .034f, .034f, Chrome);
                m.Box({-2.232f, 1.56f, s * .999f}, {.09f, .37f, .32f}, Black);
                m.Box({-2.291f, 1.63f, s * .999f}, {.053f, .138f, .26f}, Tail);
                m.Box({-2.291f, 1.485f, s * .999f}, {.053f, .095f, .26f}, Amber);
                m.Box({-1.34f, 1.52f, s * 1.19f}, {1.22f, .4f, .045f}, Oxide);
                for (int j = 0; j < 10; ++j)
                {
                    const float x = -1.86f + .115f * float(j);
                    m.Beam({x, 1.38f, s * 1.222f}, {x + .04f, 1.66f, s * 1.222f}, .045f, .07f, Black);
                }
                m.Tube({-1.59f, 2.085f, s * .45f}, {-1.59f, 2.085f, s * .51f}, .211f, .211f, Gunmetal, 12);
                for (float x : {-2.08f, -.65f})
                    m.Tube({x, 1.91f, s * 1.08f}, {x, 2.18f, s * 1.08f}, .036f, .036f, Chrome);
                m.Tube({-2.08f, 2.18f, s * 1.08f}, {-.65f, 2.18f, s * 1.08f}, .036f, .036f, Chrome);
            }
            for (int i = -7; i <= 7; ++i)
            {
                const float z = .06f * float(i);
                m.Tube({-1.59f, 2.085f, z - .03f}, {-1.59f, 2.085f, z + .03f}, .153f, .159f, Black, 12);
            }
            m.Tube({-.81f, 1.91f, -.87f}, {-.81f, 2.73f, -.87f}, .118f, .118f, Gunmetal, 10);
            m.Tube({-.81f, 2.73f, -.87f}, {-.81f, 3.15f, -.87f}, .084f, .084f, Black);
            m.Tube({-.81f, 3.15f, -.87f}, {-1.02f, 3.25f, -.87f}, .084f, .084f, Gunmetal);
        }

        inline void Cab(const Model& m, float t)
        {
            // Sloped windscreen, tapered rear glass, rain gutters, wipers and cast headlamp pods.
            const V a{-.44f, 1.82f, -1.206f}, b{2.1f, 1.82f, -1.206f}, c{1.64f, 2.96f, -1.206f},
                d{-.23f, 2.96f, -1.206f};
            m.Prism(a, b, c, d, Z * 2.412f, Pane);
            m.Prism({-.48f, 1.15f, -1.25f}, {2.21f, 1.15f, -1.25f}, {2.14f, 1.85f, -1.25f}, {-.48f, 1.85f, -1.25f},
                    Z * 2.5f, Red);
            m.Box({.69f, 2.98f, 0}, {2.21f, .13f, 2.64f}, Red);
            m.Box({.69f, 3.054f, 0}, {2.08f, .052f, 2.48f}, Cream);
            m.Box({.81f, 1.8f, 0}, {2.68f, .103f, 2.56f}, Oxide);
            m.Box({.81f, 1.64f, 0}, {2.68f, .088f, 2.54f}, Cream);
            m.Beam({2.1f, 1.82f, 0}, {1.64f, 2.96f, 0}, .059f, .06f, Black);
            m.Beam({-.285f, 2.91f, .49f}, {-.373f, 2.47f, -.24f}, .038f, .044f, Black);
            m.Beam({-.446f, 2.137f, -.27f}, {-.31f, 2.809f, -.27f}, .041f, .046f, Black);
            m.Box({1.51f, 3.12f, 0}, {.21f, .12f, 1.92f}, Black);
            for (float s : {-1.f, 1.f})
            {
                const V shift = Z * (1.206f * (1 + s));
                m.Beam(a + shift, d + shift, .117f, .14f, Red);
                m.Beam(b + shift, c + shift, .12f, .12f, Red);
                m.Box({.27f, 2.39f, 1.214f * s}, {.096f, 1.11f, .092f}, Black);
                m.Box({1.49f, 2.38f, 1.214f * s}, {.058f, 1.11f, .07f}, Black);
                m.Box({.59f, 1.49f, 1.27f * s}, {.26f, .055f, .076f}, Black);
                m.Tube({.279f, 1.56f, 1.31f * s}, {.279f, 2.28f, 1.31f * s}, .028f, .028f, Chrome);
                for (float h : {1.56f, 2.28f})
                    m.Tube({.279f, h, 1.236f * s}, {.279f, h, 1.314f * s}, .035f, .035f, Gunmetal);
                for (float h : {1.379f, 1.743f})
                    m.Box({1.477f, h, 1.264f * s}, {.123f, .071f, .075f}, Gunmetal);
                m.Box({.98f, 1.28f, 1.412f * s}, {1.17f, .071f, .28f}, Gunmetal);
                m.Tube({1.52f, 2.54f, 1.19f * s}, {1.74f, 2.53f, 1.57f * s}, .034f, .034f, Chrome);
                m.Box({1.75f, 2.45f, 1.61f * s}, {.105f, .314f, .189f}, Black);
                m.Box({1.69f, 2.45f, 1.61f * s}, {.03f, .26f, .136f}, Pane);
                m.Beam({2.13f, 1.87f, .86f * s}, {2.03f, 2.104f, .36f * s}, .028f, .032f, Black);
                m.Beam({2.093f, 1.969f, .145f * s}, {1.989f, 2.212f, .82f * s}, .032f, .036f, Black);
                m.Box({2.215f, 1.53f, .86f * s}, {.14f, .355f, .51f}, Black);
                for (float z : {.76f, .969f})
                    m.Tube({2.278f, 1.52f, z * s}, {2.32f, 1.52f, z * s}, .1f, .087f, White, 10);
                m.Box({1.627f, 3.13f, .47f * s}, {.025f, .088f, .87f}, White);
                m.Box({-.393f, 2.978f, 1.073f * s}, {.074f, .09f, .22f}, Amber);
            }
            m.Tube({.14f, 3.06f, 0}, {.14f, 3.18f, 0}, .183f, .15f, Black);
            m.Tube({.14f, 3.18f, 0}, {.14f, 3.372f, 0}, .145f, .117f, Amber, 12);
            const V beacon = V{.14f, 3.27f, 0} + Radial(12 * t) * .131f;
            m.Box(beacon, {.05f, .155f, .05f}, White);
            m.Tube({-.24f, 3.05f, .9f}, {-.48f, 3.96f, .91f}, .024f, .012f, Black, 5);
        }

        inline void Window(const Model& m, V p, bool side, Surface light)
        {
            const V across = side ? Z : X;
            const V face = side ? X * (p.x > 0 ? 1.f : -1.f) : Z * (p.z > 0 ? 1.f : -1.f);
            const auto panel = [&](V center, float width, float height, float depth, Surface s)
            { m.Beam(center - across * (.5f * width), center + across * (.5f * width), depth, height, s); };
            panel(p, 1.65f, 1.54f, .17f, Bark);
            panel(p + face * .105f, 1.42f, 1.33f, .077f, light);
            for (float s : {-1.f, 1.f})
            {
                panel(p + across * (.77f * s) + face * .15f, .104f, 1.5f, .11f, Trim);
                panel(p + Y * (.74f * s) + face * .16f, 1.84f, .134f, .21f, Trim);
                panel(p + Y * (.833f * s) + face * .19f, 1.87f, .078f, .22f, Drift);
            }
            panel(p + face * .161f, .057f, 1.33f, .057f, Bark);
            panel(p + face * .161f + Y * .12f, 1.47f, .058f, .057f, Bark);
        }

        inline void Dormer(const Model& m, Surface light)
        {
            // Perpendicular gable on the eastern pitch. The small loft light is high enough
            // to outlast the buried porch windows in the final reverse shot.
            m.Box({1.77f, 6.67f, 2}, {1.8f, 1.91f, 1.78f}, Bark);
            m.Tri({2.67f, 7.58f, 1.11f}, {2.67f, 7.99f, 2}, {2.67f, 7.58f, 2.89f}, Cut);
            for (float sign : {-1.f, 1.f})
            {
                const float edge = 2 + sign * 1.03f;
                m.Beam({1.65f, 7.86f, 2}, {1.65f, 7.43f, edge}, 2.46f, .158f, Bark);
                m.Beam({1.65f, 8.034f, 2}, {1.65f, 7.605f, edge}, 2.51f, .217f, Drift);
                m.Beam({2.91f, 7.86f, 2}, {2.91f, 7.43f, edge}, .096f, .097f, Trim);
            }
            Frame loft = m.frame;
            loft.origin = loft.Map({2.64f, 7.021f, 2});
            loft.x = loft.x * .7f;
            loft.y = loft.y * .7f;
            loft.z = loft.z * .7f;
            Window({m.out, loft}, {.11f, 0, 0}, true, light);
        }

        inline void Roof(const Model& m, unsigned seed)
        {
            // The front porch sits beneath the same long ridge as the house.
            constexpr float ridge = 7.37f, eave = 3.57f;
            m.Beam({0, ridge, -4.65f}, {0, ridge, 5.48f}, .39f, .36f, Bark);
            for (float sign : {-1.f, 1.f})
            {
                m.Beam({0, ridge, .39f}, {5.35f * sign, eave, .39f}, 9.96f, .27f, Bark);
                for (int j = 0; j < 9; ++j)
                {
                    const float z = -4.65f + 1.26f * float(j);
                    m.Beam({0, ridge - .21f, z}, {5.39f * sign, eave - .24f, z}, .23f, .226f, j == 8 ? Cut : Bark);
                }
                // Connected strips across the slope with a rounded, varying snow cornice.
                V last[5]{};
                for (int j = 0; j <= 18; ++j)
                {
                    const float z = -4.69f + 10.16f * float(j) / 18.f;
                    const float drift = .21f * Sample(seed + unsigned(j));
                    const V line[] = {{0, ridge + .59f + .4f * drift, z},
                                      {4.92f * sign, 4.44f + drift, z},
                                      {(5.37f + .33f * drift) * sign, 3.996f + drift, z},
                                      {(5.52f + .35f * drift) * sign, 3.64f - drift, z},
                                      {5.23f * sign, 3.546f, z}};
                    for (int k = 0; k < 4; ++k)
                    {
                        if (j > 0)
                            m.Quad(last[k], line[k], line[k + 1], last[k + 1], Drift);
                        if (j == 0 || j == 18)
                            m.Tri(line[k], line[k + 1], {0, ridge, z}, Drift);
                    }
                    std::copy_n(line, 5, last);
                }
            }
        }

        inline void Chalet(Mesh& out, float x, float z, float yaw, float scale, unsigned seed, float t)
        {
            const float age = t - Impact(x, z);
            const float hit = Ease(age / 1.33f);
            const float lean = .064f * hit + .053f * std::sin(6 * age) * hit * (1 - Ease(age / 3));
            const V right = Radial(yaw), front = Cross(right, Y);
            const V up = Y * std::cos(lean) + front * std::sin(lean);
            const V site{x, Ground(x, z) - .24f * hit, z + .41f * hit};
            Model m{out, {site, right * scale, up * scale, Cross(right, up) * scale}};
            const Surface cedar{Wood, seed % 2 == 0 ? 0x925536u : 0x79412au};
            const Surface light = age > .75f && seed % 2 == 0 ? Pane : Warm;
            m.Box({0, -.38f, 0}, {8.32f, 1.8f, 7.39f}, Slate);
            for (int course = 0; course < 20; ++course)
            {
                const float y = .54f + .342f * float(course);
                const float length = course < 12 ? 4.52f : (7.32f - y) * 1.4f;
                const Surface log = course % 3 ? cedar : Surface{Wood, 0x704225};
                for (float sign : {-1.f, 1.f})
                {
                    const float wall = 3.61f * sign;
                    m.Tube({-length, y, wall}, {length, y, wall}, .213f, .213f, log, 7);
                    if (course < 12)
                    {
                        const float span = 3.97f + .11f * Sample(seed + unsigned(course));
                        m.Tube({4.08f * sign, y + .17f, -span}, {4.08f * sign, y + .17f, span}, .216f, .216f, log, 7);
                    }
                }
            }
            m.Box({0, .45f, 4.45f}, {8.8f, .33f, 1.96f}, cedar);
            for (int i = 0; i < 3; ++i)
                m.Box({0, .44f - .18f * float(i), 5.5f + .34f * float(i)}, {2.19f, .17f, .38f}, Cut);
            m.Box({0, 1.82f, 3.9f}, {1.59f, 2.52f, .26f}, Bark);
            m.Box({0, 1.815f, 4.046f}, {1.29f, 2.38f, .054f}, cedar);
            m.Box({0, 2.35f, 4.08f}, {.92f, .855f, .059f}, light);
            m.Box({0, 2.35f, 4.126f}, {.061f, .858f, .056f}, Bark);
            m.Box({.51f, 1.63f, 4.14f}, {.093f, .18f, .12f}, Chrome);
            m.Box({0, 3.125f, 4.03f}, {1.93f, .13f, .36f}, Trim);
            for (float s : {-1.f, 1.f})
            {
                Window(m, {0, 5.32f, s * 3.87f}, false, light);
                for (float w : {-1.f, 1.f})
                {
                    Window(m, {w * 2.39f, 2.15f, s * 3.857f}, false, light);
                    Window(m, {s * 4.319f, 2.21f, w * 1.81f}, true, light);
                }
                const float px = 3.79f * s;
                m.Box({px, -.83f, 5.094f}, {.48f, 2.45f, .48f}, Slate);
                m.Box({px, 2.26f, 5.094f}, {.267f, 3.55f, .267f}, Bark);
                m.Beam({px, 2.73f, 5.094f}, {px - 1.12f * s, 3.69f, 5.094f}, .17f, .17f, Cut);
                m.Beam({px, 2.58f, 5.094f}, {px, 3.64f, 3.95f}, .16f, .16f, Cut);
                m.Box({px, 3.89f, .38f}, {.3f, .34f, 10.5f}, Bark);
                m.Box({s * 2.47f, 1.44f, 5.117f}, {2.72f, .143f, .21f}, Cut);
                m.Box({s * 2.47f, 1.565f, 5.117f}, {2.72f, .124f, .226f}, Drift);
                for (int i = 0; i < 8; ++i)
                    m.Box({s * (1.18f + .351f * float(i)), .97f, 5.117f}, {.097f, .887f, .097f}, cedar);
            }
            m.Box({0, 3.821f, 5.094f}, {8.67f, .28f, .24f}, Bark);
            m.Box({0, 6.423f, 5.094f}, {.169f, 1.534f, .169f}, Cut);
            // Roof shifts downhill on its wall plates but remains visible above the apron.
            m.frame.origin = m.frame.origin + front * (.78f * hit) - Y * (.295f * hit);
            Roof(m, seed);
            Dormer(m, light);
            for (int i = 0; i < 8; ++i)
            {
                const float width = .857f + .072f * Sample(seed + unsigned(i));
                m.Box({-2.18f, 5.47f + .354f * float(i), -1.65f}, {width, .347f, .896f},
                      i % 2 ? Slate : Surface{Masonry, 0x867772});
            }
            m.Box({-2.18f, 5.816f, -1.65f}, {.82f, 4.f, .82f}, Bark);
            m.Box({-2.18f, 8.074f, -1.65f}, {1.147f, .194f, 1.143f}, Gunmetal);
            m.Box({-2.18f, 8.211f, -1.65f}, {1.159f, .127f, 1.153f}, Drift);
            m.Tube({-2.18f, 8.163f, -1.65f}, {-2.18f, 8.48f, -1.65f}, .27f, .25f, Black);
        }

        // Split-rail sections break free independently as the flow crosses the fence.
        inline void Fence(Mesh& out, float x, float z, float t)
        {
            for (int i = 0; i < 7; ++i)
            {
                const float px = x + 2.41f * float(i), pz = z + .24f * std::sin(float(i));
                const float age = t - Impact(px, pz);
                const float topple = Ease(age / .76f);
                const float slide = Ease((age - .16f) / 2.53f);
                const float qz = pz + (4.f + 1.18f * float(i)) * slide;
                const float height = Ground(px, qz) + topple * (Depth(px, qz, t) - .22f);
                const float angle = 1.48f * topple;
                const V up{0, std::cos(angle), std::sin(angle)};
                const V right = Radial(.58f * float(i - 3) * slide);
                const V axis = X * right.x + Cross(X, up) * right.z;
                Model m{out, {{px, height, qz}, axis, up, Cross(axis, up)}};
                m.Tube({0, -.48f, 0}, {0, 1.59f, 0}, .16f, .117f, Bark, 6);
                m.Tube({0, 1.59f, 0}, {0, 1.74f, 0}, .16f, .073f, Drift, 6);
                if (i < 6)
                {
                    for (float h : {.52f, 1.21f})
                        m.Beam({0, h, .13f}, {2.46f, h + .074f, .13f}, .13f, .18f, Cut);
                    m.Beam({0, 1.342f, .13f}, {2.46f, 1.416f, .13f}, .156f, .085f, Drift);
                }
            }
        }

        // Each bough forks into two independently drooping sprays. Snow rests on the raised
        // midrib and scalloped tips, leaving a ragged underside of dark needles.
        inline void Bough(const Model& m, V base, V twig, float sag, float width, unsigned seed, Surface fir, bool bare)
        {
            const V side = Cross(Y, twig) * width;
            const V down = Y * sag;
            const V shoulder = base + twig * .47f - down * .14f;
            const V lip = base + twig * .87f - down * .7f;
            const V tip = base + twig * 1.105f - down * 1.1f;
            const Surface cap = bare ? Cut : Drift;
            const Surface fringe = bare ? Bark : fir;
            for (int k = 0; k < 2; ++k)
            {
                const unsigned fork = seed + unsigned(k) * 5;
                const V across = side * ((k == 0 ? 1.f : -1.f) * (.75f + .55f * Sample(fork)));
                const V lobe =
                    base + twig * (.38f + .14f * Sample(fork + 1)) + across - down * (.49f + .27f * Sample(fork + 2));
                const V split = base + twig * .62f + across * .46f - down * .49f;
                const V pad = base + twig * .82f + across * .73f - down * (.83f + .28f * Sample(fork + 3));
                const V inner = lobe + twig * .096f + across * .29f - down * .42f;
                const V outer = pad + twig * (.089f + .16f * Sample(fork + 4)) + across * .11f - down * .41f;
                m.Tri(base, shoulder, lobe, cap);
                m.Tri(lobe, shoulder, split, cap);
                m.Tri(split, shoulder, lip, cap);
                m.Tri(split, lip, pad, cap);
                m.Tri(lobe, split, inner, fringe);
                m.Tri(split, pad, outer, fringe);
                m.Tri(pad, lip, tip, fringe);
                m.Tri(base, lobe, split, fringe);
                m.Tri(base, split, tip, fringe);
            }
        }

        inline void Crown(const Model& m, unsigned key, float height, bool close, float fall)
        {
            // A jittered spiral staggers the individual branch collars along the trunk, even
            // when seen end-on after impact. The bough count is fixed for each original site.
            const int count = close ? 31 : 25;
            const float spread = height * (.156f + .079f * Sample(key + 3));
            const float phase = Tau * Sample(key + 4);
            const float skirt = .19f + .124f * Sample(key + 5);
            const float damage = .14f + .67f * Sample(key + 6);
            const float twist = 2.39996f + .095f * (Sample(key + 7) - .5f);
            const Surface needle{Needles, Sample(key + 8) < .5f ? 0x24493eu : 0x34574eu};
            for (int i = 0; i < count; ++i)
            {
                const unsigned seed = key * 521u + unsigned(i) * 19u;
                const float u = (float(i) + .6f * Sample(seed)) / (float(count) - .35f);
                const float collar = std::lerp(skirt, .98f, u);
                const V base = Y * (height * collar);
                const float turn = phase + twist * float(i) + .58f * Sample(seed + 1);
                const float tear = Sample(seed + 2) < damage ? Ease((fall - .18f - .41f * Sample(seed + 3)) / .39f) : 0;
                const float taper = 1 - .63f * u - .217f * u * u;
                const float length = spread * taper * (.71f + .56f * Sample(seed + 4)) * (1 - .855f * tear);
                const float sag = length * (.28f + .42f * Sample(seed + 5)) * (1 - .46f * tear);
                const float width = (.287f + .167f * Sample(seed + 6)) * (1 - .76f * tear);
                const Surface shade = Sample(seed + 7) < .21f ? Surface{Needles, 0x18342f} : needle;
                Bough(m, base, Radial(turn) * length, sag, width, seed + 8, shade, tear > .87f);
            }
            // Tapered deadwood protrudes through the crown where the slide strips the lower
            // limbs. Keep the short, splintered remnants attached to the moving trunk.
            for (unsigned i = 0; i < 4; ++i)
            {
                const unsigned seed = key + 11 + i * 3;
                const V base = Y * (height * (.122f + .124f * float(i) + .06f * Sample(seed)));
                const V spoke = Radial(phase + twist * float(i));
                const V end =
                    base + (spoke + Y * (Sample(seed + 1) * .75f - .36f)) * (spread * (.21f + .34f * Sample(seed + 2)));
                m.Tube(base, end, height * .008f, height * .004f, Bark, 3, false);
                const V cut = Cross(Y, spoke) * (height * .005f);
                m.Tri(end - cut, end + cut, end + spoke * (height * .018f) + Y * (height * .007f), Cut);
            }
        }

        inline void Fir(Mesh& out, unsigned key, float x, float z, float t, bool hidden)
        {
            const float height = 6.81f + 8.26f * Sample(key + 1);
            const float radius = height * .022f;
            const bool close = std::abs(x) < 47;
            const bool snap = Sample(key + 2) < .27f;
            const float age = t - Impact(x, z) - .31f * Sample(key + 110);
            const float fall = Ease(age / (.94f + .73f * Sample(key + 111)));
            const float carry = Ease((age - .23f) / (3.7f + 1.64f * Sample(key + 112)));
            const float sideways = Sample(key + 113) - .5f;
            const float dx = sideways * 11 * carry;
            const float dz = (13 + 19 * Sample(key + 114)) * carry;
            const V axis = Radial(sideways * (1.18f + carry * .74f));
            const V downhill = Cross(axis, Y);
            // Settle both ends to the *local* moving surface, including the grade under the crown.
            const float qx = x + dx, qz = z + dz;
            const float snow = Ground(qx, qz) + Depth(qx, qz, t);
            const float reach = .8f * height;
            const float tx = qx + downhill.x * reach, tz = qz + downhill.z * reach;
            const float drop = snow - Ground(tx, tz) - Depth(tx, tz, t);
            const float slope = std::atan2(drop, reach);
            const float tilt = (1.51f + slope) * fall + .035f * sideways;
            const V up = Y * std::cos(tilt) + downhill * std::sin(tilt);
            const float stump = snap ? 1.63f : 0.f;
            const float y = std::lerp(Ground(x, z) + stump, snow + radius, fall);
            const V base{qx, hidden ? -175.f : y, qz};
            Model m{out, {base, axis, up, Cross(axis, up)}};
            m.Tube({0, -.086f, 0}, {0, height * .982f, 0}, radius, radius * .13f, Bark, 6);
            Crown(m, key, height, close, fall);
            if (snap)
            {
                // Exposed cambium at the break and a splintered stump left in place.
                m.Tube({0, -.128f, 0}, {0, -.077f, 0}, radius * .73f, radius * .9f, Cut, 6);
                m.frame = {{x, hidden ? -175.f : Ground(x, z), z}};
                m.Tube({0, -.77f, 0}, {0, stump, 0}, radius * 1.23f, radius, Bark, 6);
                for (int i = 0; i < 3; ++i)
                {
                    const V p = Radial(float(i) * 2.0944f) * (.52f * radius);
                    m.Tri(p - X * .095f + Y * stump, p + Y * (stump + .23f + .11f * float(i)),
                          p + X * .095f + Y * stump, Cut);
                }
            }
            else
            {
                // A torn root plate and splayed taproots become visible as the trunk rotates.
                m.Tube({0, -.69f, 0}, {0, .27f, 0}, radius * 2.54f, radius * 1.21f, Bark, 6);
                for (int i = 0; i < 5; ++i)
                {
                    const V root = Radial(float(i) * Tau / 5) * radius;
                    m.Tube(root - Y * .29f, root * 3.51f - Y * (.69f + .12f * float(i)), radius * .64f, .043f, Bark, 3,
                           false);
                }
            }
        }

        inline void Forest(Mesh& out, float t, bool hidden)
        {
            // Jittered stands. Thin out the chute and keep the valley road, porches, and
            // low reverse tracking shots clear. Culling decisions never depend on the clock.
            for (unsigned row = 0; row < 25; ++row)
            {
                for (unsigned col = 0; col < 21; ++col)
                {
                    const unsigned key = 128 * (1 + 21 * row + col);
                    const float x = 9.2f * float(col) - 92.f + 6.45f * (Sample(key + 118) - .5f);
                    const float z = 10.f * float(row) - 105.f + 7.7f * (Sample(key + 119) - .5f);
                    if ((z > 99 && z < 111) || (z > 94 && z < 135 && std::abs(x) < 48) ||
                        (z > 63 && z < 99 && x > -23 && x < 37) || (z < -89 && std::abs(x) < 53))
                        continue;
                    const float density = std::abs(x) < 18 ? .57f : .906f;
                    if (Sample(key + 120) < density)
                        Fir(out, key, x, z, t, hidden);
                }
            }
        }
    } // namespace Alpine

    // The caller owns the mesh and can retain its upload capacity across seeks. Changing
    // effect flags moves or freezes instances without changing the DXR primitive count.
    inline void BuildAlpine(Mesh& out, float t, uint32_t flags)
    {
        using namespace Alpine;
        out.clear();
        const float x = CatX(t);
        const V forward = Unit({4, Ground(x + 2, 105) - Ground(x - 2, 105), 0});
        const Model cat{out, {{x, Ground(x, 105) - .084f, 105}, forward, Cross(Z, forward), Z}};
        cat.Box({0, .739f, 0}, {4.34f, .72f, 1.62f}, Black);
        for (float sign : {-1.f, 1.f})
            Tracks(cat, sign, x + 31.f);
        Cargo(cat);
        Plow(cat);
        Cab(cat, t);

        const float response = (flags & 9u) ? 0.f : t;
        Chalet(out, -12, 78, -.184f, 1.28f, 31, response);
        Chalet(out, 9, 90, .172f, 1.197f, 54, response);
        Chalet(out, 26, 73, .485f, 1.175f, 83, response);
        Fence(out, -20, 88, response);
        Fence(out, 18, 85, response);
        Forest(out, response, (flags & 16u) != 0);
    }
} // namespace Avalanche
