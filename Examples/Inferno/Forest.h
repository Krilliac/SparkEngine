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

        // Rain keeps weighing down the twigs as the squall passes. The two gust
        // frequencies travel across the stand, with a faster ripple on the tips.
        inline float WaterLoad(float t)
        {
            return Ease((t - 34) / 3) * (1 - .64f * Ease((t - 41) / 7));
        }

        inline float Gust(float x, float z, float t)
        {
            return .62f * std::sin(1.84f * t - .46f * x + .29f * z) +
                   .38f * std::sin(3.71f * t - .88f * x - .33f * z);
        }

        // Each thin fuel has a different ignition delay and burn duration.
        // Age is measured in local consumed-fuel units, so seeking, wind sway
        // and cooling cannot restore lost tissue. Only glow follows live heat.
        struct Scorch
        {
            float dry, black, spent, glow;

            uint32_t Color(uint32_t fresh) const
            {
                if (dry == 0)
                    return fresh;
                if (black == 1)
                    return 0x211c19;
                return Blend(Blend(fresh, 0xb6742e, dry), 0x211c19, black);
            }

            uint32_t BladeTint(uint32_t fresh) const
            {
                return Color(fresh) | (uint32_t(255 * glow + .5f) << 24);
            }
        };

        inline float Radiance(float heat, float moisture)
        {
            return Ease((heat - .22f) * 1.62f) * (1 - Ease((moisture - .18f) * 2.5f));
        }

        inline Scorch Sear(float age, float radiance)
        {
            if (age <= -.25f)
                return {};
            if (age >= 1)
                return {1, 1, 1, 0};
            const float front = Ease(age * 5) * (1 - Ease((age - .28f) * 2.6f));
            return {Ease((age + .25f) * 4), Ease((age - .08f) * 2.3f), Ease((age - .5f) * 2), radiance * front};
        }

        // Material 20 reserves bit 31 for the solid interior. Bits 30:28
        // carry ember intensity and 27:24 carry new growth (Needle.hlsli).
        inline void SprayTriangle(Mesh& out, Vertex a, Vertex b, Vertex tip, bool solid = false)
        {
            if (solid)
                a.tint |= 0x80000000u;
            out.push_back(a);
            out.push_back(b);
            out.push_back(tip);
        }

        inline Vertex AlongSpray(Vertex a, Vertex b, float t)
        {
            auto field = [&](unsigned shift, uint32_t mask)
            {
                const float value = std::lerp(float((a.tint >> shift) & mask), float((b.tint >> shift) & mask), t);
                return uint32_t(value + .5f) << shift;
            };
            return {a.p + (b.p - a.p) * t, a.material, a.n + (b.n - a.n) * t,
                    Blend(a.tint, b.tint, t) | field(24, 15) | field(28, 7)};
        }

        // Lower limbs bow under their own weight. The ends of the new shoots
        // turn back up. Keep both halves of each spray on that same bent spine.
        inline void Bough(const Model& m, const Site& s, unsigned i, unsigned count, float t, float clock,
                          const DirectX::XMFLOAT4& trunk, float wet, float gust)
        {
            const unsigned k = s.key * 16384 + i * 128;
            const float u = (float(i) + Sample(k) * .88f) / float(count);
            const float habit = Sample(s.key + 225);
            const float skirt = .145f + .22f * Sample(s.key + 221);
            const float collar = std::lerp(skirt, .998f, u);
            const V base = Y * (s.height * (collar - .05f));
            const V dir = Radial(2.39996f * float(i) + Tau * Sample(s.key + 222) + .74f * Sample(k + 1));
            const V across = Cross(Y, dir);
            const float taper = std::lerp(1 - u, std::sqrt(1 - u), .42f + .53f * habit);
            const float span = s.height * (.178f + .069f * habit) * (.092f + taper) *
                               (.69f + .39f * Sample(k + 3)) * (.81f + .19f * Ease(u * 7));
            // Sample the upright limb's footprint. The hinge rotates around
            // frame.x, so this anchor stays fixed even during a fall.
            const V offset = (m.frame.x * dir.x + Cross(m.frame.x, Y) * dir.z) * (.71f * span);
            const auto field = Fire(s.x + offset.x, s.z + offset.z, clock);
            const float burn = std::max(.68f * trunk.y, std::lerp(trunk.y, field.y, .74f));
            const float heat = std::max(.68f * trunk.x, field.x);
            const float radiance = Radiance(heat, field.w);
            const float ignition = .081f + .21f * u + .11f * Sample(k + 2);
            const float loss = Ease((burn - ignition - .11f) * 3.15f);
            const float live = 1 - loss;
            const float length = span * (1 - loss * (.36f + .52f * Sample(k + 4)));
            const float breadth = span * (.34f + .22f * Sample(k + 5));
            const float ripple = std::sin(4.6f * t - s.x + float(i)) * (.024f + .067f * heat);
            const float flex = live * (gust * (.041f + .05f * wet) + ripple - .128f * wet);
            const float bend = .46f * u - .24f * Sample(k + 6) - .21f + flex;
            const V elbow = base + (dir * .5f + Y * (.5f * bend - .084f)) * length;
            const V tip = base + (dir + Y * (bend + .11f * u) + across * (.24f * Sample(k + 7) - .12f)) * length;
            const float spruce = Sample(s.key + 226);
            const uint32_t hue = Blend(0x24554d, 0x729838, .55f * spruce + .29f * u + .16f * Sample(k + 8));
            const uint32_t flush = Blend(hue, 0xc8d860, .17f + .19f * u);
            const uint32_t shade = Blend(hue, 0x122f28, .46f);
            auto needle = [&](V p, V n, uint32_t color, float growth, Scorch state)
            {
                const Frame& f = m.frame;
                return Vertex{f.Map(p), 20u, Unit(f.x * n.x + f.y * n.y + f.z * n.z),
                              state.Color(color) | (uint32_t(15 * growth + .5f) << 24) |
                                  (uint32_t(7 * state.glow + .5f) << 28)};
            };
            const V spine = Y - dir * bend;
            const Surface wood{Wood, Blend(0x65442a, 0x221b1b, Ease(1.5f * burn))};
            if (s.detail == 2)
            {
                const float r = .023f * span;
                m.Tube(base, elbow, r, .58f * r, wood, 3, false);
                m.Tube(elbow, tip, .62f * r, .17f * r, wood, 3, false);
            }
            else if (s.detail == 1)
            {
                const V rib = Y * (.022f * span);
                m.Tri(base + rib, base - rib, elbow, wood);
                m.Tri(elbow + rib * .55f, elbow - rib * .55f, tip, wood);
            }

            const int pairs = s.detail == 2 ? 6 : s.detail == 1 ? 4 : 2;
            const V inner = (elbow - base) * (2.f / float(pairs));
            const V outer = (tip - elbow) * (2.f / float(pairs));
            for (int j = 0; j < pairs; ++j)
            {
                const float v = float(j) / float(pairs);
                const V step = j < pairs / 2 ? inner : outer;
                const V root = j < pairs / 2 ? base + inner * float(j) : elbow + outer * float(j - pairs / 2);
                const V end = root + step;
                for (int hand : {-1, 1})
                {
                    const unsigned seed = k + 12 + 16 * unsigned(j) + (hand > 0 ? 8 : 0);
                    // Fine tips flash first. The thicker ridge chars later,
                    // leaving a narrow black rib where the fringe was.
                    const float age = (burn - ignition) * 5.5f - .55f * v - .33f * Sample(seed + 7);
                    const Scorch fringe = Sear(age, radiance);
                    const Scorch center = Sear(age - .28f, radiance);
                    const Scorch stem = Sear(age - .55f, radiance);
                    const float curl = fringe.dry * (1 - center.spent);
                    const float width = breadth * (1 - .64f * v) * (.63f + .57f * Sample(seed)) *
                                        (1 - .65f * fringe.spent - .32f * center.spent);
                    const V wing = across * (float(hand) * width);
                    const float droop = .41f + .73f * Sample(seed + 1) + .3f * wet + .68f * curl;
                    const V hang = Y * (width * droop);
                    const V ridge = root + step * .52f + wing * .43f + Y * (.084f * width);
                    const V point = end + step * ((.09f + .67f * Sample(seed + 2)) * (1 - .76f * curl)) +
                                    wing * (1 - .41f * curl) - hang * .83f;
                    const uint32_t leaf = Blend(hue, flush, .44f * v + .56f * Sample(seed + 3));
                    const V turn = across * (float(hand) * droop);
                    const Vertex a = needle(root, spine, shade, 0, stem);
                    const Vertex b = needle(end, spine, shade, 0, stem);
                    const Vertex mid = needle(ridge, spine + turn * .24f, hue, .35f, center);
                    const Vertex head = needle(point, spine + turn, leaf, .93f, fringe);
                    SprayTriangle(m.out, a, b, mid, true);
                    SprayTriangle(m.out, mid, b, head);
                    if (s.detail > 0)
                    {
                        const V tail = root + step * .34f + wing * .84f - hang * (.68f + .54f * Sample(seed + 4));
                        const Vertex rear = needle(tail, spine + turn * 1.35f, hue, .72f, fringe);
                        SprayTriangle(m.out, a, mid, rear);
                        if (s.detail == 2)
                        {
                            // Split the hanging fringe into tapered, backlit fingers.
                            const V gap = point - tail;
                            const V fork = tail + gap * (.27f + .2f * Sample(seed + 5));
                            SprayTriangle(m.out, mid, AlongSpray(mid, rear, .61f),
                                          needle(fork - hang * .39f, spine + turn * 1.6f, leaf, .91f, fringe));
                            SprayTriangle(m.out, mid, AlongSpray(mid, head, .78f),
                                          needle(fork + wing * .32f, spine + turn * .78f, flush, 1, fringe));
                            const V bud = point + step * .57f + hang * (.33f + .54f * Sample(seed + 6));
                            SprayTriangle(m.out, b, AlongSpray(b, head, .42f),
                                          needle(bud, spine + turn * .61f, leaf, 1, fringe));
                        }
                    }
                }
            }
        }

        // Uneven vertical flutes and broken ridges run all the way around the
        // leading trunks. The cut face rotates with the log when it breaks free.
        inline void Trunk(const Model& m, const Site& s, float r, float burn)
        {
            constexpr unsigned sides = 22;
            std::array<V, sides> ring{};
            for (unsigned i = 0; i < sides; ++i)
                ring[i] = Radial((float(i) + Sample(s.key + i) * .35f) * Tau / float(sides));
            const V bottom = Y * -.036f;
            const V top = Y * (s.height * .95f);
            const Surface split{Wood, Blend(Cut.tint, 0x573422, burn)};
            for (unsigned i = 0; i < sides; ++i)
            {
                const unsigned next = (i + 1) % sides;
                auto point = [&](unsigned j, unsigned row)
                {
                    const float u = float(row) / 7;
                    const float grain = (j % 2 ? .92f : 1.f) + .071f * Sample(s.key * 93 + j * 8 + row);
                    return bottom + (top - bottom) * u + ring[j] * (r * grain * (1 - .915f * u));
                };
                m.Tri(bottom, point(i, 0), point(next, 0), split);
                m.Tri(top, point(next, 7), point(i, 7), split);
                V a = point(i, 0), b = point(next, 0);
                for (unsigned row = 1; row <= 7; ++row)
                {
                    const unsigned seed = s.key * 53 + i;
                    const float grain = .64f * Sample(seed) + .36f * Sample(seed * 31 + row);
                    const uint32_t bark = Blend(0x40271c, 0x9c6941, grain);
                    const uint32_t ash = Blend(0x161415, 0x49413e, grain * grain);
                    const V c = point(i, row), d = point(next, row);
                    m.Quad(a, c, d, b, {Wood, Blend(bark, ash, Ease(burn * 1.54f))});
                    a = c;
                    b = d;
                }
            }
        }

        inline void Tree(Mesh& out, const Site& s, float t, unsigned flags)
        {
            const V foot{s.x, Ground(s.x, s.z), s.z};
            const float clock = flags & 1 ? 0.f : t;
            const auto fire = Fire(s.x, s.z, clock);
            const float fallAt = (flags & 9) || fire.y < .65f ? 1000.f : FallTime(s.x, s.z);
            const float r = s.height * .022f;
            const float stump = s.height * .05f;
            const Surface bark{Wood, Blend(0x69442c, 0x211c1c, Ease(fire.y * 1.31f))};
            const Model crown{out, Pose(s, foot + Y * stump, t, fallAt)};
            if (s.detail == 0)
            {
                crown.Tube(Y * (-stump - .74f), Y * (s.height * .95f), r, .1f * r, bark, 4, false);
            }
            else
            {
                const Model fixed{out, {foot}};
                const int sides = s.detail == 2 ? 14 : 6;
                fixed.Tube(Y * -.23f, Y * stump, 1.42f * r, r, bark, sides);
                if (s.detail == 1)
                    crown.Tube(Y * -.031f, Y * (s.height * .95f), r, .1f * r, bark, sides);
                else
                {
                    Trunk(crown, s, r, fire.y);
                    // Buttress roots and snapped fibres remain attached to the stump.
                    for (unsigned i = 0; i < 7; ++i)
                    {
                        const unsigned k = s.key * 107 + 4 * i;
                        const V radial = Radial((float(i) + Sample(k) * .63f) * Tau / 7);
                        const V root = radial * (r * (2.87f + 2.12f * Sample(k + 1)));
                        const float floor = Ground(s.x + root.x, s.z + root.z) - foot.y;
                        const V turn = radial * (r * 1.7f) + Cross(Y, radial) * (r * (Sample(k + 2) - .5f));
                        const float rise = Ground(s.x + turn.x, s.z + turn.z) - foot.y;
                        const V knee = turn + Y * (rise + r * .21f);
                        const V end = root + Y * (floor - .094f);
                        fixed.Tube(Y * (stump * .67f), knee, r * .71f, r * .41f, bark, 5, false);
                        fixed.Tube(knee, end, r * .42f, r * .16f, bark, 5, false);
                        const V fork = turn * 1.46f + Cross(Y, radial) * (r * 1.26f);
                        fixed.Tube(knee, fork + Y * (Ground(s.x + fork.x, s.z + fork.z) - foot.y - .09f),
                                   r * .31f, r * .085f, bark, 3, false);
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
            const float wet = WaterLoad(t), gust = Gust(s.x, s.z, t);
            const unsigned count = s.detail == 2 ? 100 : s.detail == 1 ? 64 : 44;
            for (unsigned i = 0; i < count; ++i)
                Bough(crown, s, i, count, t, clock, fire, wet, gust);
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

        // Keep the base edge homogeneous and interpolate to a separately
        // burning tip. Material 11 uses the entire top byte for glow.
        inline void Blade(const Model& m, V a, V b, V tip, uint32_t baseTint, uint32_t tipTint)
        {
            m.Tri(a, b, tip, {Needles, baseTint});
            m.out.back().tint = tipTint;
        }

        // Feathered fronds spring from a single crown. The leaflets share
        // their inner edge with the rib so the tips stay attached in gusts.
        inline void Fern(const Model& m, unsigned k, V p, float h, float age, float radiance, float wind, float wet)
        {
            for (unsigned j = 0; j < 6; ++j)
            {
                const V dir = Radial((float(j) + .81f * Sample(k + j + 31)) * Tau / 6);
                const V side = Cross(Y, dir);
                const float exposure = age - .61f * Sample(k + j + 43);
                const Scorch stem = Sear(exposure - 1.1f, radiance);
                const float size = h * (1.09f + .59f * Sample(k + j + 37)) * (1 - .86f * stem.spent);
                V start = p;
                for (int n = 1; n <= 5; ++n)
                {
                    const float u = float(n) / 5;
                    const float local = exposure - .58f * (1 - u);
                    const Scorch edge = Sear(local, radiance);
                    const Scorch core = Sear(local - .52f, radiance);
                    const float curl = edge.dry * (1 - edge.spent);
                    const float droop = 1.94f + wet * .22f + .36f * core.dry;
                    const V arc = dir * u + Y * (2.56f - u * droop) + X * (wind * u);
                    const V end = p + arc * (u * size);
                    const V rib = side * (.018f * size);
                    m.Tri(start - rib, start + rib, end, {Needles, core.BladeTint(0x377132)});
                    const V width = side * (size * (.34f - .28f * u) * (1 - .91f * edge.spent));
                    const V tip = end + (end - start) * (.36f - .21f * curl) - Y * ((.064f + .13f * curl) * size);
                    const uint32_t back = n % 2 ? 0x81b238 : 0x377132;
                    Blade(m, start, end, tip + width, core.BladeTint(0x81b238), edge.BladeTint(0x81b238));
                    Blade(m, start, end, tip - width, core.BladeTint(back), edge.BladeTint(back));
                    start = end;
                }
            }
        }

        inline void Flower(const Model& m, unsigned k, V p, float h, float age, float radiance, float wind, float wet)
        {
            constexpr uint32_t colors[] = {0xffbd26, 0xe990f5, 0xfef0bd, 0xab91ff, 0xff7054};
            const Scorch bloom = Sear(age, radiance);
            const Scorch stalk = Sear(age - .73f, radiance);
            const Surface stem{Needles, stalk.BladeTint(0x568233)};
            const Surface petal{Needles, bloom.BladeTint(colors[k % 5])};
            const Surface pollen{Needles, bloom.BladeTint(0xffac1a)};
            const float size = h * (.14f + .087f * Sample(k + 31)) * (1 - .89f * bloom.spent);
            const float height = h * (1 - .89f * stalk.spent);
            const V head = p + (Y * (1.59f - .21f * wet - .31f * bloom.dry) + X * (.64f * wind)) * height;
            m.Tri(p - Z * .009f, p + Z * .009f, head, stem);
            m.Tri(p - X * .009f, p + X * .009f, head, stem);
            const V facing = Unit(Y + V{wind, 0, -.28f - .7f * Sample(k + 32) - wet});
            const V a = Unit(Cross(facing, Z)), b = Cross(facing, a);
            for (unsigned j = 0; j < 6; ++j)
            {
                const float theta = Tau * (float(j) + Sample(k + 33)) / 6;
                const V dir = a * std::cos(theta) + b * std::sin(theta);
                const V lip = head + dir * (size * .61f);
                const V width = Cross(facing, dir) * (size * .29f);
                const float lift = .29f - .52f * wet - .52f * bloom.dry;
                const V tip = head + (dir * (.83f + .34f * Sample(k + j + 34)) + facing * lift) * size;
                m.Quad(head, lip - width, tip, lip + width, petal);
                m.Tri(head + (dir - Cross(facing, dir) * .58f) * (.25f * size),
                      head + (dir + Cross(facing, dir) * .58f) * (.25f * size), head + facing * (.23f * size), pollen);
            }
        }

        inline void Undergrowth(const Model& m, float t, unsigned flags)
        {
            const float clock = flags & 1 ? 0.f : t;
            const float wet = WaterLoad(t);
            for (unsigned i = 1; i <= 92; ++i)
                Talus(m, i * 103, clock);
            for (unsigned i = 1; i <= 5600; ++i)
            {
                const unsigned k = i * 71;
                const float x = Sample(k) * 64 - 24;
                const float z = Sample(k + 1) * 17 - 11;
                const V p{x, Ground(x, z) - .058f, z};
                const auto fire = Fire(x, z, clock);
                const float radiance = Radiance(fire.x, fire.w);
                const float wind = .23f + (.21f + .17f * wet) * Gust(x, z, t);
                const float patch = .5f + .5f * std::cos(x * .8f + std::sin(z * 1.21f));
                const float h = .192f + .22f * patch + .21f * Sample(k + 2);
                const uint32_t hue = Blend(0x3d862c, 0xc8b34e, .56f * patch + .44f * Sample(k + 3));
                // Straw ignites ahead of greener clumps. Stagger the six
                // blades and let the hot edge descend into the damp crown.
                const float ignition = .047f + .089f * Sample(k + 28) + .045f * (1 - patch);
                const float age = (fire.y - ignition) * 7.4f;
                for (unsigned j = 0; j < 6; ++j)
                {
                    const float local = age - .58f * Sample(k + j + 49);
                    const Scorch end = Sear(local, radiance);
                    const Scorch middle = Sear(local - .39f, radiance);
                    const Scorch root = Sear(local - .78f, radiance);
                    const float curl = end.dry * (1 - middle.spent);
                    const V dir = Radial((float(j) + Sample(k + j + 4)) * Tau / 6);
                    const V base = p + dir * .056f;
                    const float breadth = (.011f + .023f * Sample(k + j + 10)) * (1 - .65f * root.spent);
                    const V width = Cross(Y, dir) * breadth;
                    const float scale = .67f + .61f * Sample(k + j + 16);
                    const float loss = .26f * end.spent + .43f * middle.spent + .31f * root.spent;
                    const float height = std::lerp(h, .082f, loss) * scale;
                    const V lean = dir * .65f + X * wind;
                    const float lift = .95f - .21f * wet - .36f * curl;
                    const V tip = base + (lean * (1 - .32f * curl) + Y * lift) * height;
                    const uint32_t green = Blend(hue, 0x153b27, Sample(k + j + 22) * .51f);
                    const uint32_t low = root.BladeTint(green);
                    if (j < 2)
                    {
                        const uint32_t mid = middle.BladeTint(green);
                        const uint32_t high = end.BladeTint(Blend(green, 0xe8da74, .33f));
                        const V bend = base + (lean * .26f + Y * .68f) * height;
                        const V left = bend - width * .62f, right = bend + width * .62f;
                        Blade(m, base - width, base + width, right, low, mid);
                        Blade(m, right, left, base - width, mid, low);
                        Blade(m, left, right, tip, mid, high);
                    }
                    else
                        Blade(m, base - width, base + width, tip, low, end.BladeTint(green));
                }
                if (i % 32 == 0)
                    Fern(m, k, p, h, age, radiance, wind, wet);
                if (i % 16 == 7)
                    Flower(m, k, p, h, age, radiance, wind, wet);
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
