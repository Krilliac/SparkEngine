#pragma once

#include "Kit.h"

namespace Ironclad
{
    namespace Foundry
    {
        using namespace Alpine;
        constexpr Surface Rib{Steel, 0x414d59}, Flange{Steel, 0x78818a}, Skin{Steel, 0x303a45},
            Mill{Masonry, 0x676b6c}, Primer{Enamel, 0x912522}, Vermilion{Enamel, 0xd33921},
            Ochre{Enamel, 0xda8a2d}, Zinc{Enamel, 0x939d9c}, Chalk{Enamel, 0xf2ebd4},
            Arc{Lamp, 0xb9e6ff}, Sodium{Interior, 0xff9f39};

        // Local +Z points into the hall on every wall, -X reads left to right from the aisle.
        inline void Number(const Model& m, V p, int value, float h)
        {
            constexpr unsigned masks[]{0x3f, 0x06, 0x5b, 0x4f, 0x66, 0x6d, 0x7d, 0x07, 0x7f, 0x6f};
            constexpr V strokes[]{{0, .44f, 0}, {.21f, .22f, 0}, {.21f, -.22f, 0}, {0, -.44f, 0},
                                  {-.21f, -.22f, 0}, {-.21f, .22f, 0}, {0, 0, 0}};
            p.x += .32f * h;
            for (int digit : {value / 10, value % 10})
            {
                for (int i = 0; i < 7; ++i)
                {
                    if (!(masks[digit] & (1u << i)))
                        continue;
                    const V size = i % 3 == 0 ? V{.51f, .115f, 0} : V{.115f, .305f, 0};
                    const V a = p + (V{-strokes[i].x, strokes[i].y, 0} - size * .5f) * h;
                    const V u = X * (size.x * h), v = Y * (size.y * h);
                    m.Quad(a, a + u, a + u + v, a + v, Chalk);
                }
                p.x -= .64f * h;
            }
        }

        inline void Stripes(const Model& m, V p, int count, float step)
        {
            m.Box(p, {float(count) * step, step * .72f, .055f}, Primer);
            const V u = X * (step * .39f), v = V{.45f, .72f, 0} * step;
            for (int i = 0; i < count; ++i)
            {
                const V a = p + V{(float(i) + .08f - float(count) * .5f) * step, -.36f * step, .032f};
                m.Quad(a, a + u, a + u + v, a + v, Chalk);
            }
        }

        // Slack lines have a fixed subdivision count even as the attachment points move.
        inline void Hose(const Model& m, V a, V b, float drop, float r, Surface s = Black)
        {
            V last = a;
            for (int i = 1; i <= 8; ++i)
            {
                const float u = float(i) / 8.f;
                const V next = a + (b - a) * u - Y * (4 * drop * u * (1 - u));
                m.Tube(last, next, r, r, s, 6, false);
                last = next;
            }
        }

        inline void Deck(const Model& m, float y, float reach)
        {
            m.Box({0, y - .21f, reach * .5f}, {11.98f, .42f, reach}, Rib);
            m.Box({0, y - .24f, reach}, {11.98f, .22f, .15f}, Flange);
            m.Box({0, y + .08f, reach}, {11.98f, .16f, .11f}, Primer);
            for (int i = -5; i <= 5; ++i)
                m.Box({float(i), y + .55f, reach}, {.055f, 1.1f, .055f}, Gunmetal);
            for (float h : {.53f, 1.1f})
                m.Box({0, y + h, reach}, {11.98f, .055f, .06f}, h > 1 ? Ochre : Flange);
            for (float x : {-4.f, 0.f, 4.f})
            {
                m.Beam({x, y - 2.15f, .3f}, {x, y - .37f, reach - .5f}, .2f, .24f, Rib);
                m.Box({x, y - .5f, reach - 1}, {2.65f, .19f, .52f}, Black);
                m.Box({x, y - .59f, reach - 1}, {2.4f, .08f, .34f}, y < 10 ? Sodium : Arc);
            }
            Stripes(m, {0, y - .23f, reach + .09f}, 9, .32f);
        }

        inline void Reservoir(const Model& m, float x)
        {
            const V c{x, 0, 3.5f};
            m.Tube(c + Y * .35f, c + Y * 4, .86f, .86f, Zinc, 16, false);
            m.Tube(c + Y * 4, c + Y * 4.5f, .86f, .43f, Flange, 16);
            m.Tube(c + Y * 4.5f, c + Y * 4.89f, .22f, .22f, Chrome);
            for (float h : {.32f, 1.14f, 3.32f, 4.f})
            {
                const bool base = h < .5f;
                m.Tube(c + Y * (base ? 0.f : h - .13f), c + Y * (h + .1f), .91f, .91f, base ? Rib : Primer, 16);
            }
            const V riser = c + V{.52f, 0, .84f};
            m.Tube(riser + Y * .38f, riser + Y * 3.38f, .05f, .05f, Chrome);
            m.Tube(riser + Y * 1.62f, riser + Y * 1.62f + Z * .2f, .26f, .26f, Vermilion, 12);
        }

        inline void Freight(const Model& m, V p, float size, Surface color)
        {
            m.Box(p + Y * (size * .5f), {size, size, size}, color);
            for (float f : {.08f, .92f})
            {
                m.Box(p + Y * (size * f), {size + .08f, .1f, size + .08f}, Rib);
                m.Box(p + V{f - .5f, .5f, 0} * size, {.095f, size, size + .055f}, Flange);
            }
            m.Box(p + V{-.2f, .7f, .5f} * size, {.24f, .14f, .02f}, Chalk);
        }

        inline void Gallery(const Model& m, int bay)
        {
            m.Box({0, 13, .12f}, {12, 26, .24f}, Skin);
            m.Box({0, 2.6f, .38f}, {11.9f, 5.2f, .36f}, Mill);
            Deck(m, 5.7f, 7.5f);
            Deck(m, 13.2f, 6.f);
            // Human-scale access doors and lit control booths behind the railings.
            m.Box({-3.8f, 1.25f, .63f}, {1.52f, 2.5f, .21f}, Rib);
            m.Box({-3.8f, 1.19f, .76f}, {1.27f, 2.38f, .13f}, Primer);
            m.Box({-3.8f, 1.69f, .83f}, {.61f, .51f, .05f}, Pane);
            m.Box({-3.8f, 2.59f, .81f}, {.95f, .12f, .22f}, Arc);
            m.Box({0, 8.35f, 1.5f}, {10.f, 5.3f, 2.7f}, Rib);
            m.Box({0, 8.25f, 2.86f}, {9.8f, 2.4f, .14f}, Black);
            for (int i = -4; i <= 4; ++i)
            {
                const float x = float(i) * 1.06f;
                const bool lit = Sample(unsigned((i + 5) * 53 + bay)) > .76f;
                m.Box({x, 8.25f, 2.95f}, {.98f, 2.17f, .08f}, lit ? Sodium : Pane);
                m.Box({x, 10.41f, 2.94f}, {.95f, .48f, .2f}, Skin);
            }
            m.Box({0, 8.93f, 3}, {9.8f, .09f, .1f}, Rib);
            m.Box({0, 7, 3.07f}, {10, .18f, .56f}, Flange);
            for (float x : {-4.8f, -3.9f, 3.9f, 4.8f})
            {
                m.Tube({x, 13.2f, 1}, {x, 24.9f, 1}, .35f, .35f, Rib, 8, false);
                for (float y : {14.f, 18.f, 22.f})
                    m.Box({x, y, 1}, {.83f, .24f, .83f}, Gunmetal);
            }
            for (int i = -3; i <= 3; ++i)
                m.Box({0, 17.6f + float(i) * .54f, .6f}, {6, .19f, .78f}, Gunmetal);
            Hose(m, {-5.8f, 18.6f, 4.6f}, {5.8f, 18.f, 4.6f}, 2.3f, .065f);
            Hose(m, {-5.8f, 18.4f, 4.73f}, {5.8f, 18.6f, 4.76f}, 3.38f, .039f, Primer);
            if (bay % 2)
            {
                for (float x : {-1.65f, .55f, 2.75f})
                    Reservoir(m, x);
            }
            else
            {
                m.Box({0, 2.17f, .73f}, {5.1f, 4.34f, .4f}, Black);
                for (int i = 0; i < 12; ++i)
                    m.Box({0, .17f + float(i) * .35f, .92f}, {4.75f, .33f, .19f}, Gunmetal);
                Stripes(m, {0, 4.31f, 1.01f}, 12, .4f);
            }
            for (float x : {-4.f, 4.f})
                Freight(m, {x, 5.7f, 5.f}, 1.1f, x < 0 ? Primer : Zinc);
            const float offset = Sample(unsigned(bay + 29)) * 4.f - 4.f;
            Freight(m, {offset, 0, 9.3f}, 1.38f, Zinc);
            if (bay % 3)
                Freight(m, {offset + .13f, 1.38f, 9.23f}, .92f, Primer);
            Freight(m, {offset + 1.47f, 0, 9.55f}, 1.06f, Rib);
            for (int i = 0; i < 3; ++i)
            {
                const V p{2.4f + float(i) * 1.2f, 0, 10.35f};
                m.Tube(p, p + Y * .95f, .145f, .12f, Vermilion);
                m.Tube(p + Y * .55f, p + Y * .71f, .145f, .145f, Chalk);
            }
        }

        inline void Buttress(const Model& m, int id)
        {
            m.Box({0, 11.8f, 7.63f}, {1.52f, 23.6f, 1.5f}, Rib);
            m.Box({0, 1.5f, 7.75f}, {2.55f, 3, 2.95f}, Mill);
            for (float s : {-1.f, 1.f})
            {
                m.Box({s * .81f, 13, 7.8f}, {.15f, 20, 1.94f}, Gunmetal);
                m.Box({s * .78f, 5.1f, 8.78f}, {.16f, 3.5f, .18f}, Sodium);
                m.Beam({s * .62f, 14.3f, 8.34f}, {s * .62f, 23.41f, 15.f}, .35f, .76f, Rib);
                m.Beam({s * .62f, 15.8f, 8.34f}, {s * .62f, 23.41f, 13.74f}, .24f, .32f, Gunmetal);
            }
            m.Box({0, 10.3f, 8.53f}, {1.72f, 4.25f, .4f}, Primer);
            Number(m, {0, 10.5f, 8.75f}, id, 1.28f);
            Stripes(m, {0, 8.44f, 8.76f}, 5, .34f);
            Stripes(m, {0, 2.67f, 9.24f}, 6, .42f);
            for (float y : {3.17f, 7.4f, 13.5f, 17.f})
                m.Box({0, y, 7.68f}, {2, .35f, 2.12f}, Flange);
            m.Box({0, 13.52f, 8.79f}, {1.35f, .19f, .25f}, Tail);
        }

        inline void Bulkhead(const Model& m, int id)
        {
            m.Box({0, 13, .1f}, {43.96f, 26, .2f}, Skin);
            for (float s : {-1.f, 1.f})
            {
                // Armoured split door. Keep all the relief within a metre of the end wall.
                m.Box({s * 5.55f, 9, .34f}, {10.96f, 18.f, .32f}, Black);
                for (int i = 0; i < 6; ++i)
                {
                    const float y = 1.5f + 3 * float(i);
                    m.Box({s * 5.58f, y, .56f}, {10.8f, 2.94f, .27f}, Rib);
                    m.Box({s * 5.58f, y - 1.23f, .7f}, {10.75f, .13f, .12f}, Gunmetal);
                    m.Box({s * .42f, y, .73f}, {.47f, 2.92f, .11f}, Primer);
                    m.Box({s * .41f, y, .82f}, {.055f, 1.4f, .12f}, Tail);
                    m.Box({s * 9.88f, y, .68f}, {2.4f, .9f, .5f}, Gunmetal);
                }
                m.Box({s * 11.81f, 9.52f, .59f}, {1.6f, 19.04f, .75f}, Primer);
                m.Box({s * 11.24f, 9.52f, .98f}, {.16f, 18.61f, .22f}, Arc);
                m.Box({s * 13.15f, 9.8f, 1.1f}, {1.f, 19.6f, 1.75f}, Rib);
                for (float y : {3.f, 6.f, 9.f, 12.f, 15.f})
                    m.Box({s * 13.15f, y, 1.12f}, {1.47f, .23f, 1.98f}, Gunmetal);
                Stripes(m, {s * 5.6f, .54f, .74f}, 12, .78f);
            }
            m.Box({0, 19.32f, .61f}, {27, 2.3f, .75f}, Rib);
            for (float x : {-9.f, -5.f, 5.f, 9.f})
                m.Box({x, 19.3f, 1}, {3.63f, .25f, .26f}, Sodium);
            m.Box({0, 19.99f, 1}, {5.44f, 3.52f, .3f}, Primer);
            Number(m, {0, 19.99f, 1.18f}, id, 2.88f);
        }

        inline void Roof(const Model& m)
        {
            // Leave the roof slot physically open between the slats for directional light and cast shadows.
            m.Box({-14, 25.8f, 10}, {16, .4f, 84}, Skin);
            m.Box({10.5f, 25.8f, 10}, {23, .4f, 84}, Skin);
            for (float x : {-6.f, -1.f})
                m.Box({x, 25.48f, 10}, {.21f, .98f, 84}, Flange);
            for (int i = 0; i < 7; ++i)
            {
                const float z = -26 + 12 * float(i);
                for (int j = -2; j <= 2; ++j)
                {
                    const float p = z + float(j) * 2;
                    m.Box({-3.5f, 25.66f, p}, {5, .47f, .21f}, Gunmetal);
                    m.Box({-3.5f, 25.43f, p}, {5, .09f, .43f}, Rib);
                }
                for (float s : {-1.f, 1.f})
                {
                    for (int j = 0; j < 9; ++j)
                        m.Box({s * (7.f + 1.72f * float(j)), 25.45f, z}, {.19f, .37f, 11.97f}, Rib);
                    for (float x : {7.7f, 13.45f})
                    {
                        m.Box({s * x, 22.94f, z}, {1.01f, .46f, 11.92f}, Black);
                        for (float d : {-2.62f, 2.62f})
                        {
                            const V lamp{s * x, 22.68f, z + d};
                            m.Box(lamp, {.61f, .19f, 4.97f}, x < 10 ? Arc : Sodium);
                            m.Box(lamp - Y * .1f, {.067f, .09f, 4.99f}, Rib);
                        }
                    }
                }
            }
            for (int i = 0; i <= 7; ++i)
            {
                const float z = std::clamp(-32 + 12 * float(i), -31.2f, 51.2f);
                m.Box({0, 23.32f, z}, {43.6f, .54f, .76f}, Rib);
                m.Box({0, 23.05f, z}, {43.6f, .12f, .97f}, Flange);
                m.Box({0, 25.29f, z}, {43.6f, .36f, .53f}, Rib);
                for (int j = -6; j < 6; ++j)
                {
                    const float x = float(j) * 3.5f;
                    m.Beam({x, 23.5f, z}, {x + 1.75f, 25.3f, z}, .32f, .21f, Gunmetal);
                    m.Beam({x + 1.75f, 25.3f, z}, {x + 3.5f, 23.5f, z}, .32f, .21f, Gunmetal);
                }
            }
        }

        inline void Crane(const Model& m)
        {
            for (float s : {-1.f, 1.f})
            {
                m.Box({s * 11, 22.35f, 10}, {.72f, 1.48f, 83}, Rib);
                m.Box({s * 11, 21.65f, 10}, {1.33f, .2f, 83}, Flange);
                m.Box({0, 20.92f, -18 + s * .72f}, {24, 1.31f, .55f}, Ochre);
                m.Box({0, 20.23f, -18 + s * .72f}, {24, .17f, .74f}, Primer);
                for (int i = -5; i <= 5; ++i)
                    m.Box({float(i) * 2.1f, 20.92f, -18 + s * .99f}, {.11f, 1.34f, .22f}, Rib);
                Stripes(m, {s * 8.f, 20.9f, -16.95f}, 8, .69f);
                m.Box({s * 11, 19.99f, -18}, {1.3f, .39f, 2.22f}, Rib);
                m.Box({s * 11, 19.74f, -17.09f}, {.46f, .32f, .42f}, Amber);
            }
            m.Box({4.1f, 20.07f, -18}, {4, .41f, 2.93f}, Rib);
            m.Tube({2.38f, 19.74f, -18}, {5.82f, 19.74f, -18}, .47f, .47f, Gunmetal, 16);
            for (int i = 0; i <= 15; ++i)
            {
                const V a{2.51f + float(i) * .2f, 19.74f, -18};
                const float r = i % 5 ? .5f : .62f;
                m.Tube(a, a + X * .14f, r, r, i % 5 ? Black : Ochre, 12);
            }
        }

        inline void Link(const Model& m, V a, V b, bool upper)
        {
            const V axis = Unit(b - a);
            const Model link{m.out, {m.frame.Map(a), m.frame.x, m.frame.y * axis.y + m.frame.z * axis.z,
                                     m.frame.z * axis.y - m.frame.y * axis.z}};
            link.Box({0, 3.2f, 0}, {1.05f, 6.4f, .83f}, Skin);
            link.Box({0, 2.75f, 0}, {1.19f, 3.76f, 1.02f}, upper ? Primer : Zinc);
            for (float side : {-1.f, 1.f})
            {
                const V base{side * .7f, 0, 0};
                link.Tube(base + Y * .82f, base + Y * 3.89f, .17f, .17f, Rib);
                link.Tube(base + Y * 3.89f, base + Y * 5.88f, .105f, .105f, Chrome);
                link.Box(base + Y * 3.76f, {.4f, .27f, .41f}, Ochre);
                link.Box({0, 3, side * .56f}, {.27f, 2.63f, .12f}, Rib);
                link.Box({0, 2.21f, side * .63f}, {.11f, .84f, .06f}, Amber);
            }
            for (int i = 0; i < 4; ++i)
                link.Box({0, 4.03f + float(i) * .24f, 0}, {1.28f, .105f, 1.15f}, Gunmetal);
        }

        inline void Arm(const Model& m, float t, float y)
        {
            // Two rigid 6.4 m links. Solve the elbow on the wall side of the shoulder-wrist chord.
            const float fold = Ease(t / 4.9f);
            const V shoulder{0, 20.3f, 11.f};
            const V wrist{0, y + (16.65f - y) * fold, 15.74f - 5.49f * fold};
            const V delta = wrist - shoulder;
            const float halfChordSq = .25f * (delta.y * delta.y + delta.z * delta.z);
            const V elbow = shoulder + delta * .5f + Unit(Cross(X, delta)) * std::sqrt(6.4f * 6.4f - halfChordSq);
            m.Box({0, 21.f, 11.f}, {2.13f, 1.29f, 1.53f}, Primer);
            Link(m, shoulder, elbow, true);
            Link(m, elbow, wrist, false);
            for (V p : {shoulder, elbow, wrist})
            {
                m.Tube(p - X * .86f, p + X * .86f, .81f, .81f, Rib, 16);
                for (float s : {-1.f, 1.f})
                {
                    m.Tube(p + X * (s * .85f), p + X * (s * .95f), .65f, .65f, Vermilion, 16);
                    m.Tube(p + X * (s * .95f), p + X * (s * 1.01f), .43f, .39f, Flange, 12);
                    m.Tube(p + X * s, p + X * (s * 1.04f), .23f, .23f, Black);
                }
            }
            for (float s : {-1.f, 1.f})
            {
                const V offset = X * (s * .89f);
                Hose(m, shoulder + offset, elbow + offset, 1.11f, .081f);
                Hose(m, elbow + offset, wrist + offset, 1.74f, .075f, Primer);
                const V pivot = wrist + Y * (s * .93f);
                const V tip = pivot + V{0, s * .6f * Ease(t / .91f), .93f};
                m.Beam(wrist, pivot, .75f, .53f, Gunmetal);
                m.Beam(pivot, tip, .68f, .29f, Ochre);
                m.Box(tip, {.79f, .4f, .24f}, Black);
                m.Box(tip + Z * .13f, {.54f, .14f, .06f}, Arc);
            }
        }
    }

    // Append the hall and time-sampled service rig. The caller supplies the floor and owns the mesh.
    inline void BuildFoundry(Mesh& out, float t, unsigned flags)
    {
        using namespace Foundry;
        if (flags & 1u)
            t = 0;
        const Model hall{out, {{0, 0, 0}}};
        Roof(hall);
        Crane(hall);
        for (float s : {-1.f, 1.f})
        {
            const auto side = [&](float z) { return Model{out, {{s * 22, 0, z}, Z * s, Y, X * -s}}; };
            for (int i = 0; i < 7; ++i)
                Gallery(side(-26 + float(i) * 12), i + (s > 0 ? 7 : 0));
            for (int i = 1; i < 7; ++i)
                Buttress(side(-32 + float(i) * 12), i + (s > 0 ? 6 : 0));
            const float start = s > 0 ? 1.35f : 1.f;
            Arm(side(-14.8f), t - start, 11.5f);
            Arm(side(-10.15f), t - start - .75f, 9.48f);
        }
        Bulkhead({out, {{0, 0, -32}}}, 7);
        Bulkhead({out, {{0, 0, 52}, X * -1, Y, Z * -1}}, 8);
    }
}
