#pragma once

#include <DirectXMath.h>
#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <vector>

namespace Sanctuary
{
    using namespace DirectX;

    /// @brief Non-indexed DXR triangle list in metres. The shader expects an sRGB multiplier per face.
    struct Vertex
    {
        XMFLOAT3 p;
        uint32_t material;
        XMFLOAT3 n;
        uint32_t tint;
    };
    static_assert(sizeof(Vertex) == 32);
    using Mesh = std::vector<Vertex>;

    namespace Villa
    {
        using V = XMFLOAT3;
        constexpr float Pi = 3.141592654f, Tau = 2 * Pi;
        constexpr V Up{0, 1, 0};
        enum Finish : uint32_t
        {
            Plaster,
            Marble,
            Oak,
            Walnut,
            Leather,
            Brass,
            Steel,
            Iron,
            Glass,
            Sheer,
            Lamp,
            Linen,
            Travertine,
            Olive,
            Wool,
            Mosaic,
            Paint,
            Ceramics,
            Mirror,
            Smoke
        };

        struct Surface
        {
            Finish material;
            uint32_t tint;
            constexpr Surface(Finish id, uint32_t color = 0xffffff) : material(id), tint(color) {}
        };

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
        inline V Unit(V p)
        {
            float d = p.x * p.x + p.y * p.y + p.z * p.z;
            return d > 1e-24f ? p * (1.f / std::sqrt(d)) : Up;
        }
        inline V Radial(float angle)
        {
            return {std::cos(angle), 0, std::sin(angle)};
        }
        inline V Yaw(V p, float a)
        {
            return {p.x * std::cos(a) - p.z * std::sin(a), p.y, p.x * std::sin(a) + p.z * std::cos(a)};
        }

        // All mesh generation is local to the caller. No draw-time RNG or global generation state.
        struct Geometry
        {
            Mesh& out;
            uint32_t state = 182743u;
            float Random()
            {
                state = state * 1664525u + 1013904223u;
                return float(state >> 8) / 16777216.f;
            }

            void Triangle(V a, V b, V c, Surface s)
            {
                V n = Unit(Cross(b - a, c - a));
                out.push_back({a, s.material, n, s.tint});
                out.push_back({b, s.material, n, s.tint});
                out.push_back({c, s.material, n, s.tint});
            }

            void Face(V a, V b, V c, V d, Surface s)
            {
                Triangle(a, b, c, s);
                Triangle(c, d, a, s);
            }

            void Panel(V center, V size, Surface s, float yaw = 0)
            {
                V x = Yaw({size.x * .5f, 0, 0}, yaw), y = Up * (size.y * .5f), z = Yaw({0, 0, size.z * .5f}, yaw);
                auto side = [&](V a, V b, V c)
                {
                    Face(center + a - b - c, center + a + b - c, center + a + b + c, center + a - b + c, s);
                    Face(center - a - b + c, center - a + b + c, center - a + b - c, center - a - b - c, s);
                };
                side(x, y, z);
                side(y, z, x);
                side(z, x, y);
            }

            // Use a pair of rows for displaced surfaces, including the animated sheers.
            template <class Sample> void Patch(int columns, int rows, Surface s, Sample point)
            {
                assert(columns > 0 && columns <= 128 && rows > 0);
                std::array<Vertex, 129> last, next;
                auto* previous = &last;
                auto* current = &next;
                for (int j = 0; j <= rows; ++j)
                {
                    float v = float(j) / float(rows);
                    for (int i = 0; i <= columns; ++i)
                    {
                        float u = float(i) / float(columns);
                        constexpr float e = .001f;
                        V du = point(u + e, v) - point(u - e, v), dv = point(u, v + e) - point(u, v - e);
                        (*current)[i] = {point(u, v), s.material, Unit(Cross(du, dv)), s.tint};
                        if (i && j)
                        {
                            const auto& a = (*previous)[i - 1];
                            const auto& b = (*previous)[i];
                            const auto& c = (*current)[i];
                            const auto& d = (*current)[i - 1];
                            out.push_back(a);
                            out.push_back(b);
                            out.push_back(c);
                            out.push_back(c);
                            out.push_back(d);
                            out.push_back(a);
                        }
                    }
                    std::swap(previous, current);
                }
            }

            // Six projected patches give closed, smoothly deformed upholstery without pole pinching.
            template <class Position>
            void Upholster(V halfSize, float exponent, int steps, Surface s, Position position)
            {
                auto face = [&](V axis, V a, V b)
                {
                    Patch(steps, steps, s,
                          [&](float u, float v)
                          {
                              V p = axis + a * (u * 2 - 1) + b * (v * 2 - 1);
                              auto weight = [&](float x) { return std::pow(std::abs(x), exponent); };
                              float r = std::pow(weight(p.x) + weight(p.y) + weight(p.z), -1.f / exponent);
                              return position(V{p.x * halfSize.x, p.y * halfSize.y, p.z * halfSize.z} * r);
                          });
                };
                V x{1, 0, 0}, z{0, 0, 1};
                for (float sign : {-1.f, 1.f})
                {
                    face(x * sign, Up * sign, z);
                    face(Up * sign, z * sign, x);
                    face(z * sign, x * sign, Up);
                }
            }

            void Oval(V center, V radii, Surface s, int steps = 5)
            {
                Upholster(radii, 2.f, steps, s, [&](V p) { return center + p; });
            }

            // Spin a radius/height profile. Include radius zero for flat end caps with a single fan.
            struct Ring
            {
                float radius, height;
            };
            void Turn(V origin, Surface s, std::initializer_list<Ring> profile, int sides = 32, float aspect = 1.f)
            {
                Ring a = *profile.begin();
                for (auto it = profile.begin() + 1; it != profile.end(); ++it)
                {
                    Ring b = *it;
                    if (a.radius == 0 || b.radius == 0)
                    {
                        V hub = origin + Up * (a.radius == 0 ? a.height : b.height);
                        Ring edge = a.radius == 0 ? b : a;
                        auto rim = [&](int i)
                        {
                            V d = Radial(Tau * float(i % sides) / float(sides));
                            return origin + V{d.x * edge.radius, edge.height, d.z * edge.radius * aspect};
                        };
                        for (int i = 0; i < sides; ++i)
                        {
                            if (a.radius == 0)
                                Triangle(hub, rim(i), rim(i + 1), s);
                            else
                                Triangle(hub, rim(i + 1), rim(i), s);
                        }
                    }
                    else
                    {
                        Patch(sides, 1, s,
                              [&](float u, float v)
                              {
                                  float r = a.radius + (b.radius - a.radius) * v;
                                  V d = Radial((u == 1.f ? 0.f : -u) * Tau);
                                  return origin + V{r * d.x, a.height + (b.height - a.height) * v, r * d.z * aspect};
                              });
                    }
                    a = b;
                }
            }

            void Rod(V a, V b, float radius, Surface s, int sides = 10, float endRadius = 0)
            {
                V n = Unit(b - a);
                V x = Unit(Cross(n, std::abs(n.y) < .92f ? Up : V{1, 0, 0}));
                V z = Cross(n, x);
                if (endRadius == 0)
                    endRadius = radius;
                V delta = b - a;
                float length = std::sqrt(delta.x * delta.x + delta.y * delta.y + delta.z * delta.z);
                V slope = n * ((radius - endRadius) / length);
                V d = x;
                for (int i = 1; i <= sides; ++i)
                {
                    float angle = Tau * float(i % sides) / float(sides);
                    V e = x * std::cos(angle) + z * std::sin(angle);
                    V p = a + d * radius, q = a + e * radius, r = b + e * endRadius, t = b + d * endRadius;
                    Triangle(a, q, p, s);
                    Triangle(b, t, r, s);
                    Vertex v0{p, s.material, Unit(d + slope), s.tint}, v1{q, s.material, Unit(e + slope), s.tint};
                    Vertex v2{r, s.material, v1.n, s.tint}, v3{t, s.material, v0.n, s.tint};
                    out.push_back(v0);
                    out.push_back(v1);
                    out.push_back(v2);
                    out.push_back(v2);
                    out.push_back(v3);
                    out.push_back(v0);
                    d = e;
                }
            }

            template <class Curve> void Pipe(int segments, float radius, Surface s, Curve path, int sides = 8)
            {
                // A consistent binormal keeps the cross-section stable along planar splines.
                V normal = Unit(Cross(path(.5f) - path(0.f), path(.25f) - path(0.f)));
                Patch(segments, sides, s,
                      [&](float u, float v)
                      {
                          V tangent = Unit(path(u + .0005f) - path(u - .0005f));
                          V d = Radial(Tau * (v == 1.f ? 0.f : v));
                          return path(u) + (normal * d.x + Unit(Cross(normal, tangent)) * d.z) * radius;
                      });
            }

            void Hoop(V center, float radius, float wire, Surface s, int segments = 40, float aspect = 1.f)
            {
                Pipe(segments, wire, s,
                     [&](float u)
                     {
                         V p = Radial(Tau * (u == 1.f ? 0.f : u));
                         return center + V{radius * p.x, 0, radius * aspect * p.z};
                     });
            }
        };

        inline void Shell(Geometry& g)
        {
            g.Panel({0, -.125f, -1}, {16.4f, .25f, 10}, Marble);
            g.Panel({0, 1.9f, -6.11f}, {16.4f, 3.8f, .22f}, Plaster);
            g.Panel({0, 3.985f, -.7f}, {16.8f, .37f, 11.2f}, Plaster);

            // Shadow gaps between the suspended ceiling rafts expose a continuous brass reveal.
            for (float side : {-1.f, 1.f})
            {
                g.Panel({side * 4, 3.752f, -1.24f}, {7.46f, .096f, 9.1f}, Plaster);
                for (float edge : {-1.f, 1.f})
                {
                    g.Panel({side * 4 + edge * 3.79f, 3.764f, -1.24f}, {.08f, .071f, 9.29f}, Brass);
                    g.Panel({side * 4 + edge * 3.79f, 3.723f, -1.24f}, {.044f, .014f, 9.25f}, Lamp);
                    g.Panel({side * 4, 3.733f, -1.24f + edge * 4.61f}, {7.51f, .03f, .042f}, Lamp);
                }
                for (int i = 0; i < 5; ++i)
                {
                    V p{side * (1.2f + 1.4f * i), 3.7f, -4.68f};
                    g.Rod(p, p + Up * .012f, .067f, Iron, 20);
                    g.Rod(p - Up * .002f, p, .047f, Lamp, 16);
                }
                // Thin bronze window frames, deep plaster returns, and an uninterrupted sea-facing opening.
                g.Panel({side * 8.1f, 1.9f, -3.95f}, {.2f, 3.8f, 4.1f}, Plaster);
                g.Panel({side * 8.1f, 1.9f, 3.8f}, {.21f, 3.8f, .4f}, Plaster);
                for (float y : {.052f, 3.748f})
                    g.Panel({side * 8.05f, y, .85f}, {.18f, .104f, 5.5f}, Walnut);
                for (float z : {-1.87f, .85f, 3.57f})
                    g.Panel({side * 8.f, 1.9f, z}, {.12f, 3.62f, .062f}, Iron);
                float x = side * 8.025f;
                g.Face({x, .1f, -1.88f}, {x, 3.7f, -1.88f}, {x, 3.7f, 3.58f}, {x, .1f, 3.58f}, Glass);
                g.Panel({side * 7.98f, .052f, -3.96f}, {.042f, .104f, 4.06f}, Walnut);
                g.Panel({side * 8.08f, .22f, 6.f}, {.24f, .44f, 4.4f}, Plaster);
                g.Panel({side * 8.08f, .46f, 6.f}, {.29f, .04f, 4.45f}, Travertine);
            }
            for (float z : {3.93f, 4.045f})
            {
                g.Panel({0, .005f, z}, {16, .01f, .078f}, Steel);
                g.Panel({0, .012f, z}, {16, .006f, .019f}, Iron);
                g.Panel({0, 3.74f, z}, {16, .12f, .104f}, Iron);
            }
            g.Panel({0, 3.76f, 3.58f}, {15.98f, .08f, .093f}, Brass);
            for (int i = 0; i < 20; ++i)
                g.Panel({0, 3.771f, 4.16f + .036f * i}, {16.2f, .054f, .03f}, Oak);
        }

        inline void Pool(Geometry& g)
        {
            g.Panel({0, -.18f, 6}, {16.4f, .36f, 4}, Travertine);
            g.Panel({0, -1.75f, 12.5f}, {12.6f, .2f, 9.5f}, Mosaic);
            g.Panel({0, -.975f, 7.9f}, {12, 1.4f, .2f}, Mosaic);
            // The ocean edge is submerged. Water and the distant sea are traced analytically by the shader.
            g.Panel({0, -.886f, 17.06f}, {12, 1.59f, .12f}, Mosaic);
            for (float side : {-1.f, 1.f})
            {
                g.Panel({side * 7.1f, -.18f, 12.5f}, {2.2f, .36f, 9}, Travertine);
                g.Panel({side * 6.15f, -.98f, 12.5f}, {.3f, 1.37f, 9}, Mosaic);
                g.Panel({side * 6.14f, .011f, 12.48f}, {.33f, .022f, 9.04f}, Marble);
                g.Panel({side * 8.06f, -1.08f, 12.48f}, {.26f, 1.55f, 9.05f}, Travertine);
                for (int i = 0; i < 4; ++i)
                {
                    V p{side * 5.99f, -.54f, 8.8f + 2.43f * i};
                    g.Rod(p, p + V{side * .027f, 0, 0}, .103f, Steel, 20);
                    g.Rod(p - V{side * .005f, 0, 0}, p, .08f, {Lamp, 0x9acbff}, 20);
                }
                g.Panel({side * 10.4f, -.3f, 1}, {4.4f, .46f, 15}, {Travertine, 0xc9af89});
            }
            g.Panel({0, .011f, 7.86f}, {11.94f, .022f, .31f}, Marble);
            // Projecting stone treads, each returning into the left retaining wall.
            for (int i = 0; i < 6; ++i)
            {
                float y = -.22f - .234f * i;
                g.Panel({-4.72f, y - .052f, 8.22f + i * .438f}, {2.58f, .104f, .445f}, Travertine);
                g.Panel({-4.72f, y - .16f, 8.2f + i * .438f}, {2.56f, .16f, .38f}, Mosaic);
            }
        }

        inline void Gallery(Geometry& g)
        {
            g.Panel({-4, 1.86f, -5.95f}, {7.72f, 3.72f, .10f}, {Walnut, 0x856f67});
            for (int i = 0; i < 88; ++i)
            {
                float x = -7.828f + i * .088f;
                g.Panel({x, 1.85f, -5.884f}, {.057f, 3.7f, .052f}, Walnut);
                g.Rod({x, 0, -5.856f}, {x, 3.7f, -5.856f}, .0285f, Walnut, 10);
            }
            g.Panel({-4, .36f, -5.61f}, {5.92f, .36f, .48f}, Oak);
            g.Panel({-4, .566f, -5.595f}, {6.04f, .052f, .56f}, Marble);
            g.Panel({-4, .16f, -5.5f}, {5.82f, .028f, .046f}, Lamp);
            for (int i = 0; i < 6; ++i)
                g.Panel({-6.45f + i * .98f, .365f, -5.354f}, {.966f, .322f, .032f}, Walnut);

            // A relief triptych: terracotta sun, chalk, ochre and cobalt cut into overlapping headlands.
            constexpr uint32_t colors[] = {0xdcb389, 0xb96642, 0x753f31, 0x477377, 0x163f4a};
            for (int i = 0; i < 3; ++i)
            {
                float x = -5.38f + 1.38f * i;
                g.Panel({x, 2.038f, -5.77f}, {1.29f, 2.075f, .09f}, Brass);
                g.Panel({x, 2.038f, -5.71f}, {1.247f, 2.033f, .048f}, {Paint, 0xf3e5ca});
                if (i == 1)
                    g.Rod({x + .044f, 2.5f, -5.69f}, {x + .044f, 2.5f, -5.666f}, .32f, {Paint, 0xc2693e}, 56);
                for (int j = 0; j < 5; ++j)
                {
                    g.Patch(42, 1, {Paint, colors[j]},
                            [&](float u, float v)
                            {
                                float px = x + 1.228f * (u - .5f);
                                float hill = 2.17f - .199f * j + .182f * std::sin(1.76f * px + 1.62f * j) +
                                             .07f * std::sin(3.8f * px + j);
                                return V{px, 1.04f + (hill - 1.04f) * v, -5.66f + .009f * j};
                            });
                }
            }

            // Recessed west niche, lit behind a freestanding bronze oval mirror.
            g.Panel({-7.94f, 1.88f, -3.96f}, {.12f, 3.6f, 2.91f}, {Plaster, 0xe5cec1});
            V center{-7.842f, 1.93f, -3.96f};
            auto rim = [&](float u) { return center + V{0, 1.19f * std::cos(Tau * u), .89f * std::sin(Tau * u)}; };
            g.Pipe(64, .033f, Brass, rim);
            for (int i = 0; i < 64; ++i)
                g.Triangle(center, rim(float(i) / 64), rim(float(i + 1) / 64), Mirror);
        }

        inline void Books(Geometry& g, V base, int count)
        {
            constexpr uint32_t covers[] = {0x314446, 0xe2c6a4, 0x9f422c, 0x222626, 0xf8f1dc};
            for (int i = 0; i < count; ++i)
            {
                Surface cover{Paint, covers[i % 5]};
                float angle = .32f * g.Random() - .16f;
                float w = .38f - .028f * i;
                g.Panel(base + Up * .021f, {w, .033f, .237f}, {Paint, 0xefe3c9}, angle);
                for (float y : {.0025f, .0395f})
                    g.Panel(base + Up * y, {w + .006f, .005f, .247f}, cover, angle);
                g.Panel(base + Yaw({0, .021f, .12f}, angle), {w, .042f, .009f}, cover, angle);
                for (float x : {-.094f, .096f})
                    g.Panel(base + Yaw({x, .021f, .125f}, angle), {.005f, .04f, .002f}, Brass, angle);
                base = base + Up * .042f;
            }
        }

        inline void Amphora(Geometry& g, V p, float h, Surface s)
        {
            g.Turn(p, s,
                   {{0, 0},
                    {.2f * h, 0},
                    {.23f * h, .04f * h},
                    {.31f * h, .26f * h},
                    {.34f * h, .47f * h},
                    {.33f * h, .57f * h},
                    {.285f * h, .68f * h},
                    {.147f * h, .82f * h},
                    {.12f * h, .89f * h},
                    {.128f * h, h},
                    {.096f * h, h},
                    {.09f * h, .88f * h},
                    {.28f * h, .5f * h},
                    {0, .2f * h}},
                   32);
            for (float side : {-1.f, 1.f})
                g.Pipe(17, .031f * h, s,
                       [&](float u)
                       {
                           return p + V{side * h * (.111f + .206f * u + .135f * std::sin(Pi * u)),
                                        h * (.92f - .368f * u + .066f * std::sin(Pi * u)), 0};
                       });
        }

        inline void Suspension(Geometry& g, V c, float r, bool cone)
        {
            float neck = cone ? .215f : r * .78f;
            g.Rod({c.x, 3.68f, c.z}, {c.x, 3.71f, c.z}, .067f, Brass, 20);
            g.Rod(c + Up * neck, {c.x, 3.69f, c.z}, .006f, Iron, 8);
            g.Rod(c + Up * (neck - .05f), c + Up * (neck + .025f), .032f, Brass, 18);
            if (cone)
            {
                g.Turn(c, Brass,
                       {{.025f, .215f},
                        {.062f, .193f},
                        {.08f, .145f},
                        {r, .039f},
                        {r, .026f},
                        {r - .013f, .026f},
                        {.064f, .125f},
                        {0, .125f}},
                       48);
                g.Oval(c, {.139f, .096f, .139f}, Lamp, 8);
                g.Hoop(c - Up * .027f, .205f, .0065f, Brass);
            }
            else
            {
                g.Oval(c, {r * .73f, r * .73f, r * .73f}, Lamp, 9);
                // Two oblique rings around each opal core.
                for (float side : {-1.f, 1.f})
                    g.Pipe(48, .012f, Brass,
                           [&](float u)
                           {
                               V d = Radial(Tau * u);
                               return c + V{d.x, side * .46f * d.z, .91f * d.z} * r;
                           });
            }
        }

        inline V Arc(float x, float y, float depth)
        {
            constexpr float r = 3.57f;
            return {-4 + (r - depth) * std::sin(x / r), y, -1.65f + r - (r - depth) * std::cos(x / r)};
        }

        inline void Lounge(Geometry& g)
        {
            V origin{-4, 0, .01f};
            g.Turn(origin, {Wool, 0xe9d2ae}, {{0, .001f}, {3.59f, .001f}, {3.59f, .023f}, {0, .023f}}, 80, .829f);
            for (float r : {3.25f, 3.29f, 3.38f, 3.51f})
                g.Hoop(origin + Up * .024f, r, .007f, {Wool, 0x8c6847}, 84, .829f);

            // Five individual sprung leather seats sweep around the stone table. All trim uses the
            // same local arclength mapping, so the welt doesn't cut through the turn at the ends.
            for (int i = -2; i <= 2; ++i)
            {
                float x = 1.025f * i;
                for (float z : {-.38f, .35f})
                {
                    V foot = Arc(x, .023f, z);
                    g.Rod(foot, foot + Up * .158f, .051f, Brass, 14, .069f);
                }
                g.Upholster({.512f, .108f, .586f}, 7, 10, {Leather, 0xb7947e},
                            [&](V a) { return Arc(x + a.x, .229f + a.y, a.z); });
                g.Upholster({.509f, .115f, .476f}, 5, 13, Leather,
                            [&](V a) { return Arc(x + a.x, .413f + a.y, .115f + a.z); });
                g.Upholster({.51f, .36f, .161f}, 5, 13, Leather,
                            [&](V a) { return Arc(x + a.x, .648f + a.y, -.452f + a.z - .18f * a.y); });
                for (float y : {.35f, .471f})
                    g.Pipe(
                        28, .0045f, {Leather, 0xcfa481},
                        [&](float u)
                        {
                            float local = (u - .5f) * .93f;
                            float z = .115f + .476f * std::pow(.954f - std::pow(std::abs(local / .509f), 5.f), .2f);
                            return Arc(x + local, y, z);
                        },
                        6);
            }
            for (float sign : {-1.f, 1.f})
                g.Upholster({.146f, .268f, .569f}, 4, 10, Leather,
                            [&](V p) { return Arc(sign * 2.675f + p.x, .421f + p.y, p.z); });

            constexpr uint32_t covers[] = {0x36545b, 0xffedc7, 0x953d26, 0xf0dbb1, 0x294949};
            constexpr float offsets[] = {-2.11f, -1.63f, -.37f, 1.46f, 2.04f};
            for (int i = 0; i < 5; ++i)
            {
                float tilt = i % 2 ? -.26f : .17f;
                g.Upholster({.308f, .292f, .136f}, 3.1f, 13, {Linen, covers[i]},
                            [&](V p)
                            {
                                // Pinch the filling at the corners; crease the face just below the top seam.
                                float fold = std::exp(-135.f * p.x * p.x) * p.y * p.y;
                                float pinch = 1.f - 36.f * std::abs(p.x * p.y) * std::abs(p.x * p.y) - fold * 5;
                                return Arc(offsets[i] + p.x + tilt * p.y, .773f + p.y - tilt * p.x,
                                           -.066f + (i % 2) * .127f + p.z * pinch - .41f * p.y +
                                               .009f * std::sin(31 * p.x + 21 * p.y));
                            });
            }
            V c{-4, .023f, .25f};
            g.Turn(c, Walnut, {{0, 0}, {.496f, 0}, {.43f, .044f}, {.36f, .271f}, {.47f, .29f}}, 48, .72f);
            g.Turn(c, Brass, {{.47f, .29f}, {.76f, .302f}, {.76f, .317f}}, 52, .72f);
            g.Turn(c, Marble,
                   {{0, .317f}, {1.054f, .317f}, {1.083f, .348f}, {1.083f, .378f}, {1.069f, .386f}, {0, .386f}}, 72,
                   .67f);
            Books(g, {-3.55f, .409f, .31f}, 3);
            Amphora(g, {-4.37f, .409f, .16f}, .392f, {Ceramics, 0xb46340});
            g.Turn({-4, .409f, .57f}, Brass,
                   {{0, 0}, {.08f, 0}, {.18f, .065f}, {.17f, .065f}, {.07f, .012f}, {0, .012f}});
            Books(g, {-5.55f, .592f, -5.59f}, 4);
            Amphora(g, {-6.278f, .592f, -5.59f}, .629f, {Ceramics, 0xe6caa1});
            Amphora(g, {-2.38f, .592f, -5.595f}, .481f, {Ceramics, 0x344c48});
            Suspension(g, {-5.25f, 2.42f, -.2f}, .33f, false);
            Suspension(g, {-4.65f, 2.75f, -.42f}, .247f, false);
            Suspension(g, {-5.55f, 2.92f, .2f}, .208f, false);
        }

        inline void Stool(Geometry& g, float x)
        {
            V c{x, 0, .024f};
            g.Turn(c, Brass,
                   {{0, 0},
                    {.245f, 0},
                    {.245f, .017f},
                    {.193f, .029f},
                    {.043f, .05f},
                    {.032f, .097f},
                    {.032f, .545f},
                    {.063f, .578f},
                    {.184f, .608f}},
                   28);
            g.Hoop(c + Up * .213f, .174f, .012f, Brass, 32);
            g.Rod(c + V{-.172f, .213f, 0}, c + V{.172f, .213f, 0}, .012f, Brass);
            g.Turn(c, Walnut, {{0, .58f}, {.283f, .596f}, {.308f, .635f}, {0, .636f}}, 32, .87f);
            g.Upholster({.294f, .062f, .245f}, 2.7f, 8, {Leather, 0x8f694c}, [&](V p) { return c + Up * .674f + p; });
            g.Upholster({.297f, .151f, .038f}, 3.3f, 8, Walnut,
                        [&](V p) { return c + V{p.x, .792f + p.y, .229f + p.z - 1.42f * p.x * p.x + .28f * p.y}; });
        }

        inline void Island(Geometry& g)
        {
            g.Panel({4, .062f, -1.24f}, {3.47f, .124f, .91f}, Iron);
            g.Panel({4, .136f, -1.225f}, {3.62f, .046f, 1.088f}, Brass);
            g.Panel({4, .526f, -1.575f}, {3.62f, .743f, .42f}, Walnut);
            g.Panel({4, .363f, -.99f}, {3.62f, .404f, .64f}, Oak);
            g.Panel({4, .926f, -1.2f}, {3.94f, .068f, 1.286f}, Marble);
            g.Panel({4, .876f, -1.2f}, {3.806f, .029f, 1.18f}, Brass);
            for (float x : {2.104f, 5.896f})
                g.Panel({x, .446f, -1.2f}, {.148f, .892f, 1.285f}, Marble);
            for (int i = 0; i < 4; ++i)
            {
                float x = 2.62f + i * .917f;
                g.Panel({x, .357f, -.663f}, {.902f, .386f, .049f}, Walnut);
                if (i)
                {
                    g.Panel({x, .702f, -.994f}, {.911f, .302f, .667f}, Walnut);
                    g.Panel({x, .706f, -.648f}, {.902f, .279f, .027f}, Oak);
                }
                for (int j = 0; j < 13; ++j)
                    g.Panel({x - .42f + j * .07f, .357f, -.631f}, {.041f, .383f, .018f}, Oak);
            }
            for (float x : {3.469f, 4.399f, 5.34f})
                Stool(g, x);
            for (float x : {2.7f, 4.f, 5.3f})
                Suspension(g, {x, 2.15f, -1.2f}, .307f, true);
            V fruit{3.035f, .96f, -1.195f};
            g.Turn(fruit, Ceramics,
                   {{0, 0},
                    {.097f, 0},
                    {.114f, .023f},
                    {.239f, .076f},
                    {.28f, .142f},
                    {.269f, .145f},
                    {.227f, .087f},
                    {.094f, .026f},
                    {0, .026f}},
                   40);
            for (int i = 0; i < 8; ++i)
            {
                float a = Tau * i / 7;
                V pos = fruit + (i == 7 ? Up * .146f : Radial(a) * .153f + Up * (.124f + .021f * std::sin(a * 3)));
                g.Oval(pos, {.059f, .065f, .078f}, {Paint, i % 3 ? 0xffc745u : 0xc5bc50u}, 5);
                g.Rod(pos + Up * .059f, pos + V{.004f, .081f, .003f}, .004f, Walnut, 6);
            }
            g.Panel({4.965f, .974f, -1.217f}, {.712f, .028f, .405f}, Oak, -.16f);
            Amphora(g, {5.144f, .988f, -1.244f}, .319f, {Ceramics, 0x344e4a});
            for (float x : {4.76f, 4.899f})
                g.Turn({x, .988f, -1.195f}, Ceramics,
                       {{0, 0}, {.041f, 0}, {.052f, .131f}, {.043f, .131f}, {.036f, .011f}, {0, .011f}}, 20);
        }

        inline void Kitchen(Geometry& g)
        {
            // Book-matched stone recess, framed by full-height joinery.
            g.Panel({4, 1.864f, -5.985f}, {7.61f, 3.728f, .03f}, Walnut);
            g.Panel({4, 1.442f, -5.943f}, {4.87f, 1.42f, .055f}, Marble);
            for (float x : {.53f, 1.214f, 6.786f, 7.47f})
            {
                g.Panel({x, 1.86f, -5.618f}, {.678f, 3.675f, .574f}, Oak);
                for (float y : {1.313f, 3.154f})
                    g.Panel({x, y, -5.305f}, {.673f, y < 2 ? 2.457f : .985f, .047f}, Walnut);
                if (x != 1.214f)
                    g.Panel({x + .236f, 1.32f, -5.26f}, {.018f, .84f, .059f}, Brass);
            }
            for (float y : {1.061f, 1.649f})
            {
                g.Panel({1.214f, y, -5.238f}, {.656f, .579f, .094f}, Iron);
                g.Panel({1.214f, y - .056f, -5.187f}, {.553f, .345f, .018f}, Smoke);
                g.Panel({1.214f, y + .153f, -5.153f}, {.58f, .027f, .08f}, Steel);
                for (float x : {1.005f, 1.413f})
                    g.Rod({x, y + .229f, -5.198f}, {x, y + .229f, -5.144f}, .031f, Steel, 16);
            }
            g.Panel({4, .366f, -5.632f}, {4.878f, .712f, .562f}, Walnut);
            for (int i = 0; i < 8; ++i)
            {
                float x = 1.879f + i * .606f;
                g.Panel({x, .463f, -5.326f}, {.593f, .749f, .05f}, Oak);
                g.Panel({x, 2.853f, -5.714f}, {.596f, 1.659f, .518f}, Walnut);
                g.Panel({x, .811f, -5.274f}, {.517f, .017f, .043f}, Brass);
            }
            // Four pieces leave an actual hole for the steel basin.
            for (float side : {-1.f, 1.f})
            {
                g.Panel({4 + 1.421f * side, .806f, -5.632f}, {2.036f, .168f, .562f}, Walnut);
                g.Panel({4 + 1.412f * side, .916f, -5.587f}, {2.042f, .052f, .678f}, Marble);
                g.Panel({4 + .391f * side, .833f, -5.587f}, {.013f, .215f, .46f}, Steel);
                g.Panel({4, .916f, -5.587f + .285f * side}, {.782f, .052f, .108f}, Marble);
                g.Panel({4, .833f, -5.587f + .23f * side}, {.782f, .215f, .012f}, Steel);
            }
            g.Panel({4, .732f, -5.587f}, {.79f, .018f, .46f}, Steel);
            g.Rod({4, .741f, -5.623f}, {4, .744f, -5.623f}, .058f, Iron, 24);
            g.Pipe(
                32, .019f, Brass, [](float u)
                { return V{4, 1.144f + .139f * std::sin(Pi * u), -5.729f - .122f * std::cos(Pi * u)}; }, 12);
            g.Rod({4, .941f, -5.851f}, {4, 1.15f, -5.851f}, .024f, Brass, 16);
            g.Rod({4, 1.149f, -5.607f}, {4, 1.097f, -5.607f}, .025f, Brass, 16);
            g.Panel({4, 1.696f, -5.691f}, {4.881f, .068f, .452f}, Oak);
            g.Panel({4, 1.651f, -5.53f}, {4.826f, .025f, .029f}, Lamp);
            for (int i = 0; i < 10; ++i)
            {
                V jar{1.87f + .46f * i, 1.73f, -5.588f};
                float h = .103f + .131f * g.Random();
                float r = .061f + .044f * g.Random();
                g.Turn(jar, {Ceramics, i % 3 ? 0xf2dfc4u : 0x744535u},
                       {{0, 0}, {r, 0}, {r, h}, {r * .68f, h + .023f}, {0, h + .023f}}, 20);
                g.Rod(jar + Up * (h + .023f), jar + Up * (h + .048f), r * .7f, Oak, 16);
            }
            // Flush induction hob, with separately modeled inlaid cooking zones.
            g.Panel({2.586f, .948f, -5.573f}, {.984f, .012f, .521f}, Smoke);
            for (float x : {2.31f, 2.86f})
                for (float z : {-5.706f, -5.448f})
                    g.Hoop({x, .954f, z}, .108f, .0017f, Steel, 28);
            Amphora(g, {5.856f, .942f, -5.511f}, .386f, {Ceramics, 0x9a6042});
        }

        inline void Lounger(Geometry& g, float x)
        {
            for (float side : {-1.f, 1.f})
            {
                for (float z : {5.292f, 6.78f})
                    g.Rod({x + .466f * side, .005f, z}, {x + .422f * side, .246f, z}, .032f, Iron);
                g.Panel({x + .439f * side, .225f, 6.05f}, {.062f, .096f, 2.162f}, Walnut);
                g.Rod({x + .411f * side, .23f, 5.037f}, {x + .411f * side, .61f, 5.378f}, .024f, Brass);
            }
            for (int j = 0; j < 22; ++j)
                g.Panel({x, .277f, 5.04f + j * .096f}, {.99f, .043f, .083f}, Oak);
            g.Upholster({.487f, .085f, .625f}, 6, 11, Linen, [&](V p) { return V{x, .373f, 6.482f} + p; });
            auto recline = [&](V p)
            { return V{x + p.x, .603f + .839f * p.y - .544f * p.z, 5.461f + .544f * p.y + .839f * p.z}; };
            g.Upholster({.487f, .085f, .478f}, 6, 11, Linen, recline);
            g.Upholster({.393f, .09f, .101f}, 3, 8, {Linen, 0xc58f67},
                        [&](V p) { return recline(p + V{0, .152f, -.273f}); });
            // Striped cotton towel drapes over both rails.
            for (int i = 0; i < 11; ++i)
            {
                g.Patch(36, 2, {Linen, i % 2 ? 0xd9d2bcu : 0x375655u},
                        [&](float u, float v)
                        {
                            float a = 2 * u - 1;
                            return V{x + .58f * a, .468f - .282f * std::pow(a, 10.f) + .004f * std::sin(a * 22.f),
                                     6.44f + .037f * (i + v)};
                        });
            }
        }

        inline void Leaf(Geometry& g, V root, V stem, V halfWidth, float bend, Surface color)
        {
            V tip = root + stem;
            V center = root + stem * .47f + Up * bend;
            V edge = center - Up * (bend * .32f);
            g.Triangle(root, edge + halfWidth, center, color);
            g.Triangle(center, edge + halfWidth, tip, color);
            g.Triangle(tip, edge - halfWidth, center, color);
            g.Triangle(center, edge - halfWidth, root, color);
        }

        inline void OliveTree(Geometry& g, V p, float scale)
        {
            auto at = [&](V d) { return p + d * scale; };
            g.Turn(p, {Ceramics, 0xdab897},
                   {{0, 0},
                    {.252f * scale, 0},
                    {.268f * scale, .037f * scale},
                    {.364f * scale, .532f * scale},
                    {.372f * scale, .563f * scale},
                    {.365f * scale, .59f * scale},
                    {.334f * scale, .59f * scale},
                    {.335f * scale, .537f * scale}},
                   40);
            g.Rod(at({0, .522f, 0}), at({0, .54f, 0}), .336f * scale, {Walnut, 0x654936}, 32);
            V branch = at({-.116f, 1.104f, .054f});
            g.Rod(at({0, .533f, 0}), branch, .093f * scale, Walnut, 12, .06f * scale);
            V fork = branch + V{.215f, .468f, -.118f} * scale;
            g.Rod(branch, fork, .066f * scale, Walnut, 12, .046f * scale);
            constexpr uint32_t palette[] = {0xf9ffd6, 0xbacf9a, 0xfffcd3, 0x8c9f82, 0xf5dead};
            float phase = Tau * g.Random();
            for (int i = 0; i < 9; ++i)
            {
                float a = phase + i * 2.39996f;
                V base = i % 3 == 0 ? branch : fork;
                float reach = .246f + .266f * g.Random();
                V elbow = base + (Radial(a) * reach + Up * (.32f + .54f * g.Random())) * scale;
                g.Rod(base, elbow, .037f * scale, Walnut, 7, .014f * scale);
                for (int j = 0; j < 5; ++j)
                {
                    float b = a + 2.2f * g.Random() - 1.1f;
                    float spread = .103f + .276f * g.Random();
                    V end = elbow + (Radial(b) * spread + Up * (.057f + .299f * g.Random())) * scale;
                    g.Rod(elbow, end, .015f * scale, Walnut, 6, .007f * scale);
                    for (int k = 0; k < 4; ++k)
                    {
                        float t = b + k * 1.79f;
                        V start = elbow + (end - elbow) * (.45f + k * .178f);
                        V twig = (Radial(t) * .209f + Up * (.256f * g.Random() - .101f)) * scale;
                        g.Rod(start, start + twig, .006f * scale, Walnut, 5, .002f * scale);
                        for (int l = 0; l < 11; ++l)
                        {
                            float dir = t + l * 2.39996f;
                            float blade = .061f + .067f * g.Random();
                            V stem = (Radial(dir) * blade + Up * (.135f * g.Random() - .038f)) * scale;
                            Leaf(g, start + twig * (.139f + l * .086f), stem, Radial(dir + Pi * .5f) * (.017f * scale),
                                 .016f * scale, {Olive, palette[(i + j + k + l) % 5]});
                        }
                    }
                }
            }
        }

        inline void Terrace(Geometry& g)
        {
            Lounger(g, -4.9f);
            Lounger(g, -3.35f);
            g.Turn({-4.125f, 0, 6.02f}, Marble,
                   {{0, 0}, {.19f, 0}, {.144f, .108f}, {.094f, .371f}, {.239f, .417f}, {.239f, .443f}, {0, .443f}}, 36);
            Books(g, {-4.125f, .443f, 6.02f}, 2);
            OliveTree(g, {-6.96f, .023f, 1.59f}, 1.065f);
            OliveTree(g, {6.84f, 0, 1.86f}, 1.12f);
            OliveTree(g, {6.75f, 0, 6.32f}, 1.414f);
            OliveTree(g, {-6.97f, 0, 6.96f}, 1.205f);
            for (float side : {-1.f, 1.f})
            {
                OliveTree(g, {side * 9.64f, -.07f, -.54f}, 1.52f);
                for (int j = 0; j < 15; ++j)
                {
                    float x = side * (7.651f + .158f * g.Random());
                    float z = 8.31f + .59f * j;
                    // Drought-tolerant border planted in long, low stone troughs.
                    if (!j)
                    {
                        g.Panel({side * 7.77f, .177f, 12.523f}, {.788f, .354f, 8.845f}, Travertine);
                        g.Panel({side * 7.77f, .355f, 12.523f}, {.68f, .008f, 8.697f}, {Walnut, 0x5e5242});
                    }
                    float h = .215f + g.Random() * .457f;
                    for (int i = 0; i < 27; ++i)
                    {
                        float a = i * 2.4f + z;
                        float lean = .2f + .797f * i / 26;
                        Leaf(g, {x, .353f, z}, (Radial(a) * lean + Up * (1.1f - lean)) * h,
                             Radial(a + Pi * .5f) * .052f, .073f, {Olive, i % 2 ? 0x9aaea8u : 0xe9d588u});
                    }
                }
            }
        }

        inline void GlassPanel(Geometry& g, float center, float z, bool handle, float side)
        {
            constexpr float w = 1.995f;
            g.Face({center - w, .06f, z}, {center + w, .06f, z}, {center + w, 3.677f, z}, {center - w, 3.677f, z},
                   Glass);
            for (float s : {-1.f, 1.f})
            {
                g.Panel({center + s * 1.979f, 1.85f, z}, {.038f, 3.663f, .069f}, Iron);
                g.Panel({center + s * 1.979f, 1.85f, z - .037f}, {.009f, 3.653f, .006f}, Brass);
            }
            g.Panel({center, .046f, z}, {3.99f, .06f, .071f}, Iron);
            g.Panel({center, 3.66f, z}, {3.99f, .051f, .073f}, Iron);
            if (handle)
            {
                V p{center - side * 1.918f, 1.187f, z - .116f};
                g.Rod(p - Up * .326f, p + Up * .326f, .018f, Brass, 14);
                for (float y : {-.268f, .268f})
                    g.Rod(p + Up * y, p + Up * y + V{0, 0, .116f}, .014f, Brass);
            }
        }

        inline void Curtains(Geometry& g, float time, float wind, float open, float side)
        {
            // Sewn pleats gather at the track. Displacement is zero there, grows toward the hem,
            // and shortens the vertical fall as the fabric blows into the room.
            const float breeze = wind * (.44f + .56f * open);
            const float width = 3.45f - 1.62f * open;
            g.Patch(112, 36, Sheer,
                    [&](float u, float v)
                    {
                        float gust = std::sin(1.7f * time + .7f * side - 2.1f * v + u);
                        float ripple = std::sin(3.86f * time + 6.f * u - 5.f * v + side);
                        float drift = breeze * v * v * (.096f + .904f * u);
                        float dx = drift * (.55f * gust + .116f * ripple);
                        float dz = drift * (.43f + .24f * ripple + .131f * gust);
                        float phase = Tau * 13.f * u + .51f * std::sin(Tau * 3 * u) + v * .53f + drift * ripple * 1.5f;
                        float fold = (.087f + .031f * open) * std::cos(phase) + .012f * std::cos(phase * 2);
                        float lift = (dx * dx + dz * dz) * .205f + .012f * v * std::sin(phase);
                        return V{side * (7.91f - width * u + dx), 3.69f - 3.645f * v + lift, 3.58f + fold - dz};
                    });
        }

        inline void Drawer(Geometry& g, float extension)
        {
            // Keep the brass pull, organizer, cutlery and sides rigidly attached to the same carriage.
            V front{2.62f, .706f, -.648f + .46f * extension};
            g.Panel(front, {.902f, .279f, .027f}, Oak);
            g.Panel(front + V{0, .061f, .042f}, {.45f, .017f, .066f}, Brass);
            g.Panel(front + V{0, -.093f, -.296f}, {.842f, .027f, .571f}, Walnut);
            g.Panel(front + V{0, -.005f, -.569f}, {.842f, .173f, .022f}, Oak);
            for (int i = -2; i <= 2; ++i)
            {
                g.Panel(front + V{.203f * i, -.025f, -.29f}, {.021f, .132f, .555f}, Oak);
                if (i == 2)
                    break;
                for (int j = 0; j < 3; ++j)
                {
                    V utensil = front + V{.203f * i + .049f + .052f * j, -.071f, -.313f};
                    g.Rod(utensil, utensil + V{0, 0, .227f}, .008f, Steel, 8);
                    g.Panel(utensil + V{0, 0, -.059f}, {.026f, .011f, .122f}, Steel);
                }
            }
        }
    } // namespace Villa

    /// @brief Build the immutable villa BLAS input once. The caller retains all vertex memory.
    inline void BuildVilla(Mesh& mesh)
    {
        mesh.clear();
        mesh.reserve(660000);
        Villa::Geometry g{mesh};
        Villa::Shell(g);
        Villa::Pool(g);
        Villa::Gallery(g);
        Villa::Lounge(g);
        Villa::Island(g);
        Villa::Kitchen(g);
        Villa::Terrace(g);
        for (float side : {-1.f, 1.f})
            Villa::GlassPanel(g, side * 6, 4.045f, false, side);
    }

    /// @brief Refill the moving BLAS with stable topology. Controls are normalized, time is in seconds.
    inline void BuildMoving(Mesh& mesh, float time, float wind, float open, float drawer)
    {
        mesh.clear();
        mesh.reserve(65536);
        Villa::Geometry g{mesh};
        open = std::clamp(open, 0.f, 1.f);
        for (float side : {-1.f, 1.f})
        {
            Villa::GlassPanel(g, side * (2.f + 3.935f * open), 3.93f, true, side);
            Villa::Curtains(g, time, std::clamp(wind, 0.f, 1.f), open, side);
        }
        Villa::Drawer(g, std::clamp(drawer, 0.f, 1.f));
    }
} // namespace Sanctuary
