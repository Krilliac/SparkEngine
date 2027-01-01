#pragma once

#include "Terrain.h"
#include <iostream>

namespace Inferno::Alpine
{
    namespace Grove
    {
        // Placement and crown resolution belong to the site, independent of camera and clock.
        struct Site
        {
            float x, z, height;
            unsigned key;
            int detail;
        };
        constexpr Site strike{-10, 0, 12, 101, 2}, second{3, 0, 10.8f, 102, 2}, third{12, 0, 12.6f, 103, 2};

        inline uint32_t Blend(uint32_t a, uint32_t b, float u)
        {
            auto channel = [&](unsigned shift)
            {
                return uint32_t(std::lerp(float((a >> shift) & 255), float((b >> shift) & 255), u) + .5f) << shift;
            };
            return channel(16) | channel(8) | channel(0);
        }

        // Failure starts at the simulated burn threshold. Gravity accelerates the crown
        // into the first supporting part of the hillside, then it rebounds and settles.
        inline float Duration(const Site& s)
        {
            return .69f * std::sqrt(s.height);
        }

        inline float Contact(const Site& s, V pivot, V downwind)
        {
            const float length = s.height * .95f;
            float limit = 2.1f;
            for (int i = 1; i <= 16; ++i)
            {
                const float f = float(i) / 16;
                const float radius = s.height * (.022f - .019f * f);
                float angle = Tau * .25f;
                for (int j = 0; j < 3; ++j)
                {
                    const V p = pivot + downwind * (length * f * std::sin(angle));
                    const float y = Ground(p.x, p.z) + radius - pivot.y;
                    angle = std::acos(std::clamp(y / (length * f), -1.f, 1.f));
                }
                limit = std::min(limit, angle);
            }
            return limit;
        }

        inline Frame Pose(const Site& s, V pivot, float t, float fallAt)
        {
            const float age = t - fallAt;
            const float q = std::clamp(age / Duration(s), 0.f, 1.f);
            const float wind = std::sin(1.45f * t - s.x * .41f + s.z);
            float angle = (.009f + .008f * wind) * (1 - q);
            if (s.key == strike.key)
                angle *= Ease(std::abs(t - 5.f));
            const V forward = Radial(s.key >= strike.key && s.key <= third.key ? -.38f : .88f * (Sample(s.key) - .5f));
            if (age > 0)
            {
                angle += Contact(s, pivot, forward) * q * (.19f + .81f * q * q);
                const float hit = age - Duration(s);
                if (hit > 0)
                    angle -= .078f * std::exp(-4.5f * hit) * std::abs(std::sin(10.f * hit));
            }
            const V up = Y * std::cos(angle) + forward * std::sin(angle);
            const V side = Cross(Y, forward);
            return {pivot, side, up, Cross(side, up)};
        }

        // A drooping woody spine carries pairs of swept, folded sprays. Shrink each
        // spray onto its own spine as the needles burn off, leaving a distinct snag.
        inline void Bough(const Model& m, const Site& s, unsigned i, unsigned count, float t,
                          float burn, float heat)
        {
            const unsigned k = s.key * 16384 + i * 31;
            const float u = (float(i) + Sample(k) * .7f) / float(count);
            const float skirt = .19f + .18f * Sample(s.key + 221);
            const float collar = std::lerp(skirt, .99f, u);
            const V base = Y * (s.height * (collar - .05f));
            const V dir = Radial(2.39996f * float(i) + Tau * Sample(s.key + 222) + .47f * Sample(k + 1));
            const V across = Cross(Y, dir);
            const float loss = Ease((burn - .08f - .23f * u - .18f * Sample(k + 2)) * 2.2f);
            const float taper = (1 - .89f * u) * (.77f + .38f * Sample(k + 3));
            const float span = s.height * (.153f + .061f * Sample(s.key + 225)) * taper;
            const float length = span * (1 - loss * (.2f + .62f * Sample(k + 4)));
            const float breadth = span * (.23f + .165f * Sample(k + 5)) * (1 - .957f * loss);
            const float flutter = std::sin(3.5f * t - s.x + float(i)) * (.023f + .041f * heat);
            const V axis = (dir + Y * (.4f * u - .43f * Sample(k + 6) - .15f + flutter)) * length;
            const V tip = base + axis;
            const uint32_t green = Blend(0x1e493e, 0x719340, Sample(s.key + 226) * .65f + .35f * u);
            const uint32_t autumn = Blend(green, 0x985325, Ease(heat + loss * 2));
            const Surface leaf{Needles, Blend(autumn, 0x211c1a, loss)};
            const Surface shade{Needles, Blend(leaf.tint, 0x0e1d19, .25f + .27f * Sample(k + 7))};
            if (s.detail == 2)
            {
                const float r = .022f * span;
                m.Tube(base, tip, r, .2f * r, {Wood, Blend(0x65442a, 0x201b1b, burn)}, 3, false);
            }
            else if (s.detail == 1)
            {
                const V rib = Y * (.024f * span);
                m.Tri(base + rib, base - rib, tip, {Wood, Blend(0x573322, 0x21191b, burn)});
            }
            const int pairs = s.detail == 2 ? 5 : s.detail == 1 ? 3 : 1;
            for (int j = 0; j < pairs; ++j)
            {
                const float v = float(j) / float(pairs);
                const V root = base + axis * v;
                const V end = base + axis * ((float(j) + 1) / float(pairs));
                for (int hand : {-1, 1})
                {
                    const unsigned seed = k + 9 + 4 * unsigned(j) + (hand > 0 ? 2 : 0);
                    const float width = breadth * (1 - .66f * v) * (.65f + .57f * Sample(seed));
                    const V fringe = (across * float(hand) - Y * (.35f + .81f * Sample(seed + 1))) * width;
                    const V ridge = root + axis * (.29f / float(pairs)) + fringe * .46f + Y * (width * .38f);
                    const V point = root + axis * (.71f / float(pairs) + .16f * (1 - v)) + fringe;
                    m.Tri(root, ridge, end, leaf);
                    m.Tri(ridge, point, end, shade);
                    if (s.detail == 2)
                        m.Tri(ridge, point, root + axis * .055f + fringe * .93f, leaf);
                }
            }
        }

        inline void Tree(Mesh& out, const Site& s, float t, unsigned flags)
        {
            const V foot{s.x, Ground(s.x, s.z), s.z};
            const auto fire = Fire(s.x, s.z, flags & 1 ? 0.f : t);
            const float fallAt = (flags & 9) || fire.y < .65f ? 1000.f : FallTime(s.x, s.z);
            const float r = s.height * .022f;
            const float stump = s.height * .05f;
            const Surface bark{Wood, Blend(0x69442c, 0x211c1c, Ease(fire.y * 1.31f))};
            const Model crown{out, Pose(s, foot + Y * stump, t, fallAt)};
            if (s.detail == 0)
            {
                crown.Tube(Y * (-stump - .2f), Y * (s.height * .95f), r, .1f * r, bark, 4, false);
            }
            else
            {
                const Model fixed{out, {foot}};
                const int sides = s.detail == 2 ? 10 : 6;
                fixed.Tube(Y * -.23f, Y * stump, 1.42f * r, r, bark, sides);
                crown.Tube(Y * -.031f, Y * (s.height * .95f), r, .1f * r, bark, sides);
                if (s.detail == 2)
                {
                    // Buttress roots and snapped fibres remain attached to the stump.
                    for (unsigned i = 0; i < 7; ++i)
                    {
                        const unsigned k = s.key * 107 + 4 * i;
                        const V radial = Radial((float(i) + Sample(k) * .63f) * Tau / 7);
                        const V root = radial * (r * (2.87f + 2.12f * Sample(k + 1)));
                        const float floor = Ground(s.x + root.x, s.z + root.z) - foot.y;
                        fixed.Tube(Y * (stump * .65f), root + Y * (floor - .092f), r * .68f, r * .15f, bark, 4, false);
                        const V split = radial * (r * .66f) + Y * stump;
                        const V width = Cross(radial, Y) * (r * .17f);
                        fixed.Tri(split - width, split + width, split + Y * (r * (.4f + Sample(k + 2))), Cut);
                        const V bud = Y * (s.height * (.044f + .25f * Sample(k + 3)));
                        const V twig = bud + (radial - Y * .36f) * (r * (1.81f + 2.16f * Sample(k)));
                        crown.Tube(bud, twig, r * .18f, r * .055f, bark, 3, false);
                        crown.Tri(twig - width * .31f, twig + width * .31f, twig + radial * (.28f * r), Cut);
                    }
                }
            }
            const unsigned count = s.detail == 2 ? 64 : s.detail == 1 ? 40 : 28;
            for (unsigned i = 0; i < count; ++i)
                Bough(crown, s, i, count, t, fire.y, fire.x);
        }

        inline void Talus(const Model& m, unsigned k, float t)
        {
            const float x = Sample(k) * 65 - 23, z = Sample(k + 1) * 20 - 10;
            const float scale = .14f + .92f * Sample(k + 2) * Sample(k + 2);
            const float burn = Fire(x, z, t).y;
            // A broken shoulder and mossy upper faces on a cluster of related stones.
            for (unsigned i = 0; i < 3; ++i)
            {
                const unsigned seed = k + i * 31;
                const V offset = Radial(Tau * Sample(seed + 3)) * (float(i) * .88f * scale);
                const V p{x + offset.x, Ground(x + offset.x, z + offset.z), z + offset.z};
                const float r = scale / float(1 + i);
                const float height = r * (.53f + .55f * Sample(seed + 4));
                const V peak = p + Y * height + X * (.19f * r);
                const uint32_t stone = Blend(0x504c4e, 0x969183, Sample(seed + 5));
                auto rim = [&](unsigned j)
                {
                    j %= 7;
                    const V dir = Radial((float(j) + .4f * Sample(seed + 6 + j)) * Tau / 7);
                    return V{dir.x, 0, dir.z * .78f} * (r * (.75f + .4f * Sample(seed + 13 + j)));
                };
                auto ledge = [&](unsigned j)
                {
                    return p + rim(j) * .74f + Y * (height * (.34f + .5f * Sample(seed + 20 + j % 7)));
                };
                for (unsigned j = 0; j < 7; ++j)
                {
                    const V a = ledge(j), b = ledge(j + 1);
                    const V base = p - Y * (.63f * r);
                    m.Quad(base + rim(j), a, b, base + rim(j + 1), {Masonry, stone});
                    const Surface moss{Needles, Blend(0x637933, 0x383128, burn)};
                    m.Tri(peak, b, a, Sample(seed + 24 + j) < .42f ? moss : Surface{Masonry, stone});
                }
            }
        }

        inline void Undergrowth(const Model& m, float t, unsigned flags)
        {
            const float clock = flags & 1 ? 0.f : t;
            for (unsigned i = 1; i <= 92; ++i)
                Talus(m, i * 103, clock);
            for (unsigned i = 1; i <= 4800; ++i)
            {
                const unsigned k = i * 71;
                const float x = Sample(k) * 61 - 21;
                const float z = Sample(k + 1) * 16 - 10;
                const V p{x, Ground(x, z) - .045f, z};
                const auto fire = Fire(x, z, clock);
                const float live = 1 - Ease(fire.y * 1.46f);
                const float wind = .25f + .17f * std::sin(4 * t - x * .87f + z * .66f);
                const float patch = .5f + .5f * std::cos(x * .8f + std::sin(z * 1.21f));
                const float h = .057f + live * (.12f + .22f * patch + .21f * Sample(k + 2));
                const uint32_t hue = Blend(0x617f32, 0xc3af5a, .56f * patch + .44f * Sample(k + 3));
                for (unsigned j = 0; j < 6; ++j)
                {
                    const V dir = Radial((float(j) + Sample(k + j + 4)) * Tau / 6);
                    const V base = p + dir * .08f;
                    const V width = Cross(Y, dir) * (.011f + .025f * Sample(k + j + 10));
                    const V stem = (dir * .59f + Y + X * wind) * (h * (.62f + .61f * Sample(k + j + 16)));
                    const uint32_t green = Blend(hue, 0x163223, Sample(k + j + 22) * .61f);
                    m.Tri(base - width, base + width, base + stem, {Needles, Blend(0x282220, green, live)});
                    if (i % 48 == 0)
                    {
                        // Paired leaflets arch outward above patches of bunchgrass.
                        for (int n = 1; n <= 5; ++n)
                        {
                            const float u = float(n) / 6;
                            const V a = base + stem * u;
                            for (float sign : {-1.f, 1.f})
                            {
                                const V leaf = a + width * (sign * 10 * (1 - u) * (.18f + live)) + stem * .18f;
                                m.Tri(a, a + stem * .13f, leaf, {Needles, Blend(0x221f1e, 0x739635, live)});
                            }
                        }
                    }
                }
            }
        }
    } // namespace Grove

    inline void LogImpacts()
    {
        using namespace Grove;
        auto hit = [](const Site& s) { return FallTime(s.x, s.z) + Duration(s); };
        std::cout << std::format("forest_impacts_s x=-10:{:.4f} x=3:{:.4f} x=12:{:.4f}\n",
                                 hit(strike), hit(second), hit(third));
    }

    /// Append to the caller's mesh after InitFire. All shots and control flags reuse
    /// the same primitive order, including the no-trees control for the DXR build.
    inline void BuildForest(Mesh& out, float t, unsigned flags)
    {
        using namespace Grove;
        const size_t start = out.size();
        // Leave fall paths and the tracking shot clear. Smaller saplings break the
        // profile between the old growth at the leading edge of the stand.
        constexpr Site edge[] = {
            strike, second, third, {-24, -.4f, 13, 104, 2}, {-19, 1.2f, 8.3f, 105, 2}, {-15, -1.6f, 10.7f, 106, 2},
            {-6.1f, 1.3f, 6.6f, 107, 2}, {-1.9f, .5f, 9.8f, 108, 2}, {7.1f, 1.3f, 7.2f, 109, 2},
            {16.2f, 1.6f, 5.1f, 110, 2}, {20, -.5f, 10.2f, 111, 2}, {24.1f, 1.3f, 12.5f, 112, 2},
            {27.6f, -1.4f, 6.7f, 113, 2}, {31.4f, .5f, 9.3f, 114, 2}, {36, -.5f, 11.5f, 115, 2},
            {40.3f, 1.2f, 8.4f, 116, 2}};
        for (const Site& s : edge)
            Tree(out, s, t, flags);
        for (unsigned row = 0; row < 12; ++row)
        {
            const bool nearStand = row < 4;
            const unsigned columns = nearStand ? 17 : 21;
            for (unsigned col = 0; col < columns; ++col)
            {
                const unsigned k = 1000 + (row * 21 + col) * 67;
                const float x = (float(col) - float(columns / 2) + .71f * (Sample(k + 1) - .5f)) * 4.5f + 5;
                const float z = 5 + 4.4f * float(row) + 3.1f * (Sample(k + 2) - .5f);
                const float height = 5.2f + 10.7f * Sample(k + 3);
                Tree(out, {x, z, height, k, nearStand ? 1 : 0}, t, flags);
            }
        }
        if (flags & 16)
            for (size_t i = start; i < out.size(); ++i)
                out[i].p.y -= 100;
        Undergrowth({out, {}}, t, flags);
    }
} // namespace Inferno::Alpine
