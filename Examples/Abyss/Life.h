#pragma once

#include "Kit.h"

namespace Abyss::Fauna
{
    using namespace Alpine;

    enum Tissue : uint32_t
    {
        Hide = 10,
        Web,
        Gill,
        Fang,
        Throat,
        Photophore,
        Iris,
        Vitreous,
        Scales,
        Ember
    };

    inline float Length2(V p)
    {
        return p.x * p.x + p.y * p.y + p.z * p.z;
    }

    inline V Direction(V v, V fallback = X)
    {
        return Length2(v) > 1.e-14f ? Unit(v) : fallback;
    }

    inline uint32_t Light(uint32_t tint, float k)
    {
        auto channel = [&](unsigned shift)
        { return uint32_t(std::clamp(float((tint >> shift) & 255) * k, 0.f, 255.f)) << shift; };
        return channel(16) | channel(8) | channel(0);
    }

    inline V Mix(V a, V b, float u)
    {
        return a + (b - a) * u;
    }

    // Time in seconds. Mouth is the centre of the jaw hinge plane, not the bounds of
    // the moving animal. The last three knots control its closing speed at the glass.
    inline V Mouth(float t)
    {
        struct Key
        {
            float t;
            V p, v;
        };
        constexpr Key path[] = {{30, {-11, -79, 105}, {4.4f, 0, 0}},          {35, {11, -79, 105}, {4.4f, 0, 0}},
                                {37, {16, -79, 104}, {0, -.1f, -1.2f}},       {40, {8, -80, 101}, {-3.1f, -.4f, -.6f}},
                                {43, {.8f, -81, 99.5f}, {-1.1f, -.4f, -.7f}}, {45, {0, -81.9f, 96.8f}, {0, -.1f, -2}},
                                {46.75f, {0, -82, 92.7f}, {0, 0, -2.2f}},     {48, {0, -82, 90.8f}, {0, 0, -1}}};
        if (t < 30)
            return path[0].p + path[0].v * (t - 30);
        for (unsigned i = 1; i < std::size(path); ++i)
        {
            const auto& a = path[i - 1];
            const auto& b = path[i];
            if (t <= b.t)
            {
                const float dt = b.t - a.t, u = (t - a.t) / dt;
                return Mix(a.p, b.p, Ease(u)) + (a.v * (1 - u) - b.v * u) * (u * (1 - u) * dt);
            }
        }
        return path[std::size(path) - 1].p;
    }

    inline float Gape(float t)
    {
        const float breath = .5f + .5f * std::sin(2.57f * t);
        return std::lerp(.13f + .11f * breath, 1.f, .28f * Ease((t - 38) / 3) + .72f * Ease((t - 42.3f) / 3.2f));
    }

    // One row of lookahead gives smooth normals across folds and both sides of the
    // seam. All tessellation counts are fixed, including the hidden control passes.
    template <int Sides, bool Wrap = true> void Sheet(Mesh& out, int bands, Tissue mat, bool flip, auto sample)
    {
        using Row = std::array<Vertex, Sides + 1>;
        Row ring[3]{}, last;
        auto fill = [&](Row& row, int j)
        {
            for (int i = 0; i < (Wrap ? Sides : Sides + 1); ++i)
            {
                auto& p = row[i];
                p.material = mat;
                p.p = sample(float(i) / Sides, float(j) / float(bands), p.tint);
            }
            if constexpr (Wrap)
                row[Sides] = row[0];
        };
        fill(ring[0], 0);
        for (int j = 0; j <= bands; ++j)
        {
            auto& row = ring[j % 3];
            auto& ahead = ring[(j + 1) % 3];
            const auto& before = ring[(j + 2) % 3];
            if (j < bands)
                fill(ahead, j + 1);
            for (int i = 0; i <= Sides; ++i)
            {
                V du = row[i == Sides ? (Wrap ? 1 : Sides) : i + 1].p - row[i == 0 ? (Wrap ? Sides - 1 : 0) : i - 1].p;
                V dv = (j == bands ? row : ahead)[i].p - (j == 0 ? row : before)[i].p;
                row[i].n = Direction(flip ? Cross(dv, du) : Cross(du, dv));
                if (i && j)
                {
                    const auto& b = flip ? row[i - 1] : last[i];
                    const auto& d = flip ? last[i] : row[i - 1];
                    out.push_back(last[i - 1]);
                    out.push_back(b);
                    out.push_back(row[i]);
                    out.push_back(row[i]);
                    out.push_back(d);
                    out.push_back(last[i - 1]);
                }
            }
            last = row;
        }
    }

    // Parallel transport the ring basis to avoid a sudden half turn near vertical.
    template <int Sides = 8> void Strand(Mesh& out, int bands, Tissue mat, uint32_t tint, auto curve, auto radius)
    {
        V center{}, u = Y, v{};
        Sheet<Sides>(out, bands, mat, false,
                     [&](float f, float s, uint32_t& ink)
                     {
                         if (f == 0)
                         {
                             center = curve(s);
                             const float h = .5f / float(bands);
                             V axis = Direction(curve(std::min(1.f, s + h)) - curve(std::max(0.f, s - h)));
                             if (s == 0 && std::abs(axis.y) > .9f)
                                 u = X;
                             v = Direction(Cross(axis, u), Z);
                             u = Cross(v, axis);
                         }
                         ink = tint;
                         return center + (u * std::cos(f * Tau) + v * std::sin(f * Tau)) * radius(s);
                     });
    }

    // Ellipsoid with explicit polar triangles instead of collapsed quads.
    template <int Sides = 8, int Bands = 4> void Pearl(Mesh& out, V p, V u, V v, V w, Tissue mat, uint32_t tint)
    {
        std::array<Vertex, Sides> last, row;
        for (int j = 0; j <= Bands; ++j)
        {
            const float a = Tau * (.5f * float(j) / Bands - .25f);
            const float ca = (j == 0 || j == Bands) ? 0.f : std::cos(a);
            for (int i = 0; i < Sides; ++i)
            {
                const float phi = Tau * float(i) / Sides;
                float x = ca * std::cos(phi), y = ca * std::sin(phi), z = std::sin(a);
                V n = Direction(u * (x / Length2(u)) + v * (y / Length2(v)) + w * (z / Length2(w)));
                row[i] = {p + u * x + v * y + w * z, mat, n, tint};
            }
            if (j)
            {
                for (int i = 0; i < Sides; ++i)
                {
                    const int next = (i + 1) % Sides;
                    if (j > 1)
                    {
                        out.push_back(last[i]);
                        out.push_back(last[next]);
                        out.push_back(row[i]);
                    }
                    if (j < Bands)
                    {
                        out.push_back(row[i]);
                        out.push_back(last[next]);
                        out.push_back(row[next]);
                    }
                }
            }
            last = row;
        }
    }

    // Integrate unit tangents, so even a hard turn never stretches the backbone.
    // The skull follows the head rigidly. The travelling wave gains amplitude aft.
    struct Leviathan
    {
        Mesh& out;
        float t, open;
        std::array<Frame, 121> spine;

        explicit Leviathan(Mesh& mesh, float time) : out(mesh), t(time), open(Gape(t))
        {
            V p = Mouth(t);
            for (int i = 0; i < int(spine.size()); ++i)
            {
                const float d = float(i) * .25f, s = std::max(d - 3.f, 0.f);
                float phase = 2.35f * t - .34f * s;
                float local = t - .10f * s;
                float yaw = 2.28f * Ease((local - 35.4f) / 3.6f) - .71f * Ease((local - 39.6f) / 4.1f) +
                            (.04f + .48f * Ease(s / 26)) * std::sin(phase);
                float pitch = .055f * std::sin(.92f * t - .18f * s) - .046f;
                float roll =
                    .08f * std::sin(1.77f * t - .17f * s) - .21f * std::sin(Tau * .5f * Ease((local - 35) / 6));
                V z{std::cos(yaw) * std::cos(pitch), std::sin(pitch), -std::sin(yaw) * std::cos(pitch)};
                V x = Unit(Cross(Y, z)), y = Cross(z, x);
                if (i)
                    p = p - (spine[i - 1].z + z) * .125f;
                spine[i] = {p, x * std::cos(roll) + y * std::sin(roll), y * std::cos(roll) - x * std::sin(roll), z};
            }
        }

        Frame Bone(float d) const
        {
            float index = std::clamp(d * 4.f, 0.f, 120.f);
            int k = std::min(119, int(index));
            const auto& a = spine[k];
            const auto& b = spine[k + 1];
            float u = index - float(k);
            return {Mix(a.origin, b.origin, u), Mix(a.x, b.x, u), Mix(a.y, b.y, u), Mix(a.z, b.z, u)};
        }

        // Eyebrows, gills, barbels and the first row of teeth all use this same
        // surface. The lower mandible unfolds down and forward during the lunge.
        V Skin(float d, float a) const
        {
            float x = std::cos(a), y = std::sin(a), chin = std::max(0.f, -y);
            float jaw = 1 - Ease(d / 3.9f), belly = 1 - Ease((d - 4) / 24);
            // A heavy shoulder and a flattened, armoured skull surrounding the sockets.
            float shoulder = 1 - Ease((d - 6.f) / 9.f);
            float width = .24f + 4.71f * belly + shoulder * (1.17f + .36f * y);
            float height = .36f + 3.75f * belly + shoulder * (.55f + .35f * chin);
            float ribs = 1 + (.012f * std::sin(19 * a + .47f * d) + .009f * std::sin(31 * a - .8f * d)) * (1 - jaw);
            float scars = .078f * std::sin(13 * a) + .041f * std::sin(29 * a + 2) + .067f * std::sin(7 * a + .8f);
            float lips = (1.05f + 2.22f * open) * y - .55f * open * chin + .16f * std::cos(4 * a) + .45f * y * y * y -
                         .55f * x * x + .29f * std::sin(3 * a + 1.2f) + scars;
            return Bone(d).Map(
                {x * std::lerp(width * ribs, 3.72f + .23f * open - .53f * y + scars, jaw),
                 std::lerp(y * height * ribs, lips, jaw),
                 jaw * (.73f * open * chin - 1.24f * x * x * x * x + scars) - .12f * std::sin(3 * a) * (1 - jaw)});
        }

        void Body()
        {
            Sheet<96>(out, 104, Hide, true,
                      [&](float u, float v, uint32_t& tint)
                      {
                          float a = Tau * u, d = 28 * v;
                          float bands = std::sin(5 * d + 2.7f * std::sin(a * 7 + d * .65f));
                          float mottling = .88f + .11f * bands + .10f * std::sin(33 * a - 2 * d);
                          tint = Light(std::sin(a) < -.53f ? 0x789693 : 0x356175, mottling);
                          return Skin(d, a);
                      });
            const Frame tail = Bone(28);
            Pearl(out, tail.origin, tail.x * .30f, tail.y * .42f, tail.z * .58f, Hide, 0x325569);
            for (float side : {-1.f, 1.f})
            {
                auto flank = [&](float d, float a, float r)
                { return Skin(d, side > 0 ? a : Tau * .5f - a) + Bone(d).x * (side * r); };
                for (int i = 0; i < 6; ++i)
                {
                    float d = 5.2f + .71f * i;
                    auto slit = [&](float s)
                    {
                        float swell = .06f * std::sin(3 * t - .45f * i);
                        return flank(d + (.7f + swell) * std::sin(s * Tau * .5f), 1.04f - 1.72f * s, .02f);
                    };
                    Strand(out, 18, Gill, 0x862a46, slit,
                           [](float f) { return .055f + .16f * std::sin(f * Tau * .5f); });
                    Strand(
                        out, 18, Hide, 0x437884, [&](float f) { return slit(f) + Bone(d).z * .18f; },
                        [](float f) { return .06f + .19f * std::sin(f * Tau * .5f); });
                }
                for (int i = 0; i < 40; ++i)
                {
                    float d = 2.7f + .57f * i;
                    Frame b = Bone(d);
                    for (int row = 0; row < 2; ++row)
                    {
                        float a = (row == 0 ? -.79f : .43f) + .13f * std::sin(.46f * d + .4f * row);
                        float pulse = .7f + .28f * std::sin(4 * t - .83f * i + row);
                        float r = (row == 0 ? .138f : .086f) * (1.f + .3f * std::sin(i * 1.7f)) * (1 - .47f * d / 26);
                        Pearl(out, flank(d, a, .015f), b.x * r, b.y * r, b.z * (1.36f * r), Photophore,
                              Light(row == 0 ? 0x53ecf5 : 0x95afff, pulse));
                    }
                }
            }
        }

        void Jaws()
        {
            const auto& h = spine.front();
            auto palate = [&](float a, float u)
            {
                const float folds = .044f * std::sin(49 * u - 4 * t) + .037f * std::cos(21 * a + u * 9);
                const float scale = (1 - .96f * u) * (1 + folds * Ease(u * 12));
                return h.origin + (Skin(0, a) - h.origin) * scale - h.z * (6.8f * u) + h.y * (u * .52f);
            };
            Sheet<96>(out, 40, Throat, false,
                      [&](float u, float v, uint32_t& tint)
                      {
                          float a = u * Tau;
                          tint = Light(0x8c2949, (1 - .96f * v) * (.77f + .15f * std::sin(49 * v - 4 * t) +
                                                                   .08f * std::sin(21 * a + v * 9)));
                          return palate(a, v);
                      });
            Pearl(out, h.Map({0, .52f, -6.85f}), h.x * .35f, h.y * .37f, h.z * .23f, Throat, 0x100812);
            Strand<12>(
                out, 192, Gill, 0x58283a, [&](float s) { return Skin(0, Tau * s); },
                [](float s) { return .156f + .053f * std::cos(6 * Tau * s) + .038f * std::sin(37 * Tau * s); });

            // Irregular sockets, two interleaved rows of recurved teeth. Long
            // canines overlap the opposite lip when the mouth is at rest.
            for (int row = 0; row < 2; ++row)
            {
                int count = row ? 53 : 46;
                for (int i = 0; i < count; ++i)
                {
                    uint32_t seed = uint32_t(11 * i + 193 * row);
                    float a = Tau * (i + .48f * row + .58f * Sample(seed + 1)) / float(count);
                    float x = std::cos(a), y = std::sin(a);
                    V root = palate(a, row ? .085f + .079f * Sample(seed + 2) : 0.f);
                    V tangent = h.x * (-y) + h.y * x;
                    V inward = Direction(h.x * (-.52f * x) + h.y * (-y) + tangent * (.39f * (Sample(seed + 3) - .5f)));
                    float canine = std::pow(std::abs(std::sin(a * 3.16f + .43f)), 12.f);
                    float broken = Sample(seed + 7) < .15f ? .35f : 1.f;
                    float length = (.52f + 1.02f * Sample(seed + 4) + 1.06f * canine) * (row ? .64f : 1.f) * broken;
                    float width = (.063f + .081f * Sample(seed + 5) + .044f * canine) * (row ? .67f : 1.f);
                    float lean = Sample(seed + 8) - .5f;
                    float rootSize = width * 1.66f;
                    Pearl(out, root, tangent * rootSize, inward * (rootSize * 1.36f), h.z * rootSize, Gill,
                          Light(0x80394a, .67f + .33f * Sample(seed + 9)));
                    auto tooth = [&](float s)
                    {
                        float hook = (.88f + .5f * lean) * s - 1.07f * s * s;
                        return root +
                               (inward * (s * s * .41f + s * .59f) + h.z * hook + tangent * (.34f * lean * s * s)) *
                                   length +
                               h.z * width;
                    };
                    Strand<8>(out, 8, Fang, Light(0xffdfae, .67f + .33f * Sample(seed + 6)), tooth,
                              [=](float s) { return width * (1 - .976f * s) * (1 - .45f * s); });
                }
            }
            // A contracting ring of coals down in the gullet.
            for (int i = 0; i < 22; ++i)
            {
                float a = Tau * (i + Sample(i)) / 22;
                float phase = .43f + .33f * std::sin(6 * t - a * 3);
                Pearl(out, palate(a, .49f + .22f * Sample(i + 23)), h.x * .067f, h.y * .076f, h.z * .38f, Ember,
                      Light(0xff5737, phase));
            }
        }

        void Eyes()
        {
            const auto& h = spine.front();
            for (float side : {-1.f, 1.f})
            {
                float a = side > 0 ? .69f : Tau * .5f - .69f;
                V p = Skin(1.79f, a);
                V normal = Direction(h.z * .78f + h.x * (side * .62f) + h.y * .13f);
                V u = Direction(Cross(h.y, normal)), v = Cross(normal, u);
                Pearl<24, 12>(out, p, u * .90f, v * .63f, normal * .42f, Hide, 0x182e3b);
                p = p + normal * .17f;
                Pearl<24, 12>(out, p, u * .66f, v * .43f, normal * .41f, Vitreous, 0x111b21);
                V gaze = Direction(normal - h.x * (side * (.18f + .23f * Ease((t - 39) / 4))) - h.y * .1f);
                V right = Direction(Cross(h.y, gaze)), up = Cross(gaze, right);
                Pearl<24, 12>(out, p + gaze * .325f, right * .333f, up * .285f, gaze * .14f, Iris, 0xff9c34);
                float dilate = .104f + .068f * Ease((t - 41) / 4);
                Pearl<20, 10>(out, p + gaze * .39f, right * dilate, up * .254f, gaze * .098f, Vitreous, 0x030514);
                Pearl(out, p + gaze * .456f + right * .097f + up * .079f, right * .033f, up * .031f, gaze * .041f,
                      Photophore, 0x9cd7dd);

                // The inner edge of the orbital shelf descends across the iris. Its
                // outer edge sweeps into the cheek rather than circling the eye.
                auto ridge = [&](float s)
                {
                    float x = 2 * s - 1;
                    return p + u * (side * 1.49f * x) + v * (.57f + .58f * x - .24f * x * x) +
                           normal * (.48f - 1.11f * x * x + .043f * std::cos(31 * s));
                };
                Strand<14>(out, 36, Hide, 0x254953, ridge,
                           [](float s) { return .17f + .31f * std::sin(s * Tau * .5f) + .034f * std::sin(39 * s); });
                Strand<10>(
                    out, 28, Hide, 0x244354,
                    [&](float s)
                    {
                        float x = 2 * s - 1;
                        return p + u * (side * 1.16f * x) + v * (-.43f + .18f * x + .27f * x * x) +
                               normal * (.29f - .67f * x * x);
                    },
                    [](float s) { return .13f + .076f * std::sin(s * Tau * .5f); });

                // Overlapping ridges recede into the armoured temple.
                for (int i = 0; i < 7; ++i)
                {
                    float s = .21f + .098f * i;
                    V base = ridge(s);
                    float reach = .58f + .56f * Sample(i + (side > 0 ? 89 : 172));
                    V end = Skin(3.1f + s * 1.3f, a + side * (.63f - s * .69f));
                    Strand<10>(
                        out, 12, Hide, Light(0x365f68, .78f + .22f * Sample(i + 91)), [&](float f)
                        { return Mix(base, end, f) + (v + normal * .32f) * (reach * std::sin(f * Tau * .5f)); },
                        [](float f) { return .32f - .22f * f; });
                }
            }
        }

        void Fins()
        {
            // Tapered pectoral webs with a thick leading ray and smaller struts.
            for (float side : {-1.f, 1.f})
            {
                auto wing = [&](float s, float spread)
                {
                    float d = 6.1f + 7.7f * s;
                    V root = Skin(d, side > 0 ? -.33f : Tau * .5f + .33f);
                    float flap = std::sin(1.94f * t - 1.8f * s - 1.4f * spread + .12f * side);
                    float span = (7.f - 6.2f * s) * (.95f + .05f * std::cos(s * Tau * 11));
                    auto b = Bone(d);
                    return root +
                           (b.x * (side * span) + b.y * (span * (.28f * flap - .14f)) + b.z * (-4.6f + 1.9f * s)) *
                               spread;
                };
                Sheet<44, false>(out, 12, Web, side > 0,
                                 [&](float s, float spread, uint32_t& ink)
                                 {
                                     ink = Light(0x498994, .63f + .27f * spread + .1f * std::cos(s * Tau * 11));
                                     return wing(s, spread);
                                 });
                for (int i = 0; i <= 11; ++i)
                {
                    float s = i / 11.f;
                    Strand<6>(
                        out, 10, Hide, 0x74aea9, [&](float f) { return wing(s, f); },
                        [=](float f) { return (i ? .067f : .23f) * (1 - .91f * f); });
                }
                auto fluke = [&](float s, float f)
                {
                    const Frame b = Bone(23 + 4.6f * s);
                    float spread = (.5f + 4.f * std::sin(s * 2.3f)) * (side > 0 ? 1.1f : .87f);
                    return b.Map(
                        {.6f * f * std::sin(2.35f * t - 1.5f * s), side * (.14f + spread * f), -f * (4.4f - 1.6f * s)});
                };
                Sheet<24, false>(out, 9, Web, side < 0,
                                 [&](float s, float f, uint32_t& ink)
                                 {
                                     ink = Light(0x5793a5, .86f + .14f * std::cos(12 * s * Tau));
                                     return fluke(s, f);
                                 });
            }
            // The dorsal sail billows between curved spines.
            auto sail = [&](float s, float f)
            {
                float d = 3.6f + 20 * s;
                Frame b = Bone(d);
                float r = (2.75f - 2.4f * s) * (.86f + .14f * std::cos(s * Tau * 22));
                return Skin(d, Tau * .25f) +
                       (b.y * r - b.z * (1.6f + 1.7f * f) + b.x * (.33f * std::sin(2 * t - 7 * s))) * f;
            };
            Sheet<88, false>(out, 8, Web, false,
                             [&](float s, float f, uint32_t& ink)
                             {
                                 ink = Light(0x706389, .67f + .33f * f);
                                 return sail(s, f);
                             });
            for (int i = 0; i <= 22; ++i)
            {
                float s = i / 22.f;
                Strand<6>(
                    out, 8, Hide, 0x599296, [&](float f) { return sail(s, f); },
                    [](float f) { return .098f - .083f * f; });
            }
        }

        void Barbels()
        {
            const auto& h = spine.front();
            for (float side : {-1.f, 1.f})
            {
                for (int i = 0; i < 6; ++i)
                {
                    float a = -.26f - .21f * i;
                    V base = Skin(.93f, side > 0 ? a : Tau * .5f - a);
                    float length = 7.f + 6.f * Sample(23 * i + 3);
                    auto arm = [&](float s)
                    {
                        float phase = 2.6f * t - 8.1f * s + 1.57f * i + side;
                        float x = 3.85f * s + (1.8f - .25f * i) * std::sin(s * 3.1f) + 1.12f * s * std::sin(phase);
                        float y = -(2.1f + .14f * i) * std::sin(2.97f * s) + .98f * s * std::cos(phase);
                        return base + h.x * (side * x) + h.y * y +
                               h.z * (s * (4 - length * s) + s * .8f * std::sin(phase));
                    };
                    Strand(out, 36, Hide, 0x516e85, arm, [](float s) { return .026f + .29f * (1 - s) * (1 - s); });
                    for (int j = 1; j <= 9; ++j)
                    {
                        float s = .1f * j;
                        V p = arm(s) + h.z * (.026f + .29f * (1 - s) * (1 - s));
                        float r = .108f - .064f * s;
                        Pearl<6, 3>(out, p, h.x * r, h.y * r, h.z * r, Photophore,
                                    Light(0x74bdff, .63f + .35f * std::cos(3 * t - 8 * s + i)));
                    }
                }
            }
            V crown = Skin(2.1f, Tau * .25f);
            auto lure = [&](float s)
            {
                float a = 3.9f * s;
                return crown + h.x * (s * .42f * std::sin(2.3f * t + s * 2)) +
                       h.y * (2.41f * std::sin(a) + 3.3f * s + .19f * s * std::sin(1.94f * t)) +
                       h.z * (2.2f * (1 - std::cos(a)) + .22f * s * std::cos(t * 1.1f));
            };
            Strand<10>(out, 40, Hide, 0x517988, lure, [](float s) { return .088f + .125f * (1 - s) * (1 - s); });
            Pearl<18, 10>(out, lure(1), h.x * .36f, h.y * .53f, h.z * .36f, Photophore,
                          Light(0x82ffff, .9f + .1f * std::sin(5 * t)));
        }
    };

    constexpr int ShoalSize = 72, FishCount = ShoalSize * 3;
    struct Fish
    {
        V p, v;
    };

    // Each school has a migrating centre. Individual velocities respond to nearby
    // fish, the approaching sub and a pressure pulse travelling across the shoal.
    inline V Migration(int group, float t)
    {
        if (group == 0)
            return {9.f * std::tanh(.29f * (t - 2.1f)), -4.8f - 2.2f * Ease(t / 7), 10.f + .7f * std::sin(t * .8f)};
        if (group == 1)
            return {-11.f * std::tanh(.24f * (t - 9.f)), -8.2f - 7.f * Ease((t - 5) / 9),
                    31.f + 1.8f * std::sin(.54f * t)};
        return {-14.f * std::tanh(.16f * (t - 30.2f)), -79.f + .94f * std::sin(1.05f * t),
                83.2f + 2.3f * std::cos(t * .7f)};
    }

    constexpr int StepsPerSecond = 20;
    using School = std::array<Fish, FishCount>;

    inline std::vector<School> Simulate()
    {
        constexpr float dt = 1.f / StepsPerSecond;
        std::vector<School> frames(48 * StepsPerSecond + 1);
        for (int i = 0; i < FishCount; ++i)
        {
            int g = i / ShoalSize;
            V offset{(float(i % 6) - 2.5f) * 1.35f, (float(i / 6 % 3) - 1.f) * .84f,
                     (float(i / 18 % 4) - 1.5f) * 1.05f};
            V jitter{Sample(i + 1) - .5f, Sample(i + 257) - .5f, Sample(i + 719) - .5f};
            V v = (Migration(g, dt) - Migration(g, 0)) * StepsPerSecond;
            frames[0][i] = {Migration(g, 0) + offset + jitter * .62f, v + jitter * .9f};
        }

        for (int k = 1; k < int(frames.size()); ++k)
        {
            float t = (k - 1) * dt;
            const auto& prev = frames[k - 1];
            for (int g = 0; g < 3; ++g)
            {
                int start = g * ShoalSize;
                V goal = Migration(g, t);
                V cruise = (Migration(g, t + dt) - goal) * StepsPerSecond;
                for (int i = start; i < start + ShoalSize; ++i)
                {
                    auto [p, v] = prev[i];
                    V repel{}, align{}, cohesion{};
                    float weight = 0;
                    for (int j = start; j < start + ShoalSize; ++j)
                    {
                        V diff = prev[j].p - p;
                        float r2 = Length2(diff);
                        if (i == j || r2 >= 9.f)
                            continue;
                        float w = 1 - r2 / 9;
                        if (r2 < 1.69f)
                            repel = repel - diff * ((1.69f - r2) / (r2 + .064f));
                        align = align + (prev[j].v - v) * w;
                        cohesion = cohesion + diff * w;
                        weight += w;
                    }
                    V acceleration = (goal - p) * .31f + (cruise - v) * 1.46f + repel * 1.7f;
                    if (weight > 0)
                        acceleration = acceleration + (align * 1.05f + cohesion * .62f) * (1.f / weight);
                    acceleration.y += (goal.y - p.y) * .68f;
                    float phase = t * 2.64f + i * 1.491f;
                    acceleration =
                        acceleration + V{std::sin(phase), .46f * std::cos(phase), std::cos(.83f * phase)} * .61f;
                    float panic =
                        t - (g == 0 ? 3.35f : (g == 1 ? 10.45f : 31.92f)) - .085f * (p.z - goal.z) - .22f * Sample(i);
                    if (panic > 0 && panic < 1.34f)
                    {
                        V escape = Direction({p.x - goal.x, .5f * (p.y - goal.y), p.z - goal.z});
                        acceleration = acceleration + escape * (13.5f * std::sin(panic * Tau / 2.68f));
                    }
                    V next = v + acceleration * dt;
                    if (Length2(next) > 36)
                        next = Unit(next) * 6;
                    // Brake before the surface or shelf, including during a startle.
                    const float floor = g == 0 ? -11.5f : (g == 1 ? -13.f - 4 * Ease((p.z - 22) / 10) : -85.f);
                    next.y = std::clamp(next.y, 2 * (floor - p.y), 2 * (-1.3f - p.y));
                    frames[k][i] = {p + (v + next) * (.5f * dt), next};
                }
            }
        }
        return frames;
    }

    // The only allocation besides the caller's Mesh is this immutable 48 s cache.
    // C++ local static initialization permits independent concurrent seeks.
    inline Fish FishAt(int index, float t)
    {
        static const auto frames = Simulate();
        float sample = std::clamp(t, 0.f, 48.f) * StepsPerSecond;
        int k = std::min(int(frames.size()) - 2, int(sample));
        float u = sample - k;
        auto a = frames[k][index], b = frames[k + 1][index];
        return {Mix(a.p, b.p, u), Mix(a.v, b.v, u)};
    }

    inline void Minnow(Mesh& out, int index, float t)
    {
        auto [p, velocity] = FishAt(index, t);
        bool deep = index >= 2 * ShoalSize;
        float size = .60f + .52f * Sample(index + 29);
        float phase = t * (10 + 2.6f * Sample(index + 785)) + 8 * Sample(index + 71);
        V z = Direction(velocity), x = Direction(Cross(Y, z)), y = Cross(z, x);
        V right = x * std::cos(.17f * std::sin(phase)) + y * std::sin(.17f * std::sin(phase));
        Frame b{p, right * size, Cross(z, right) * size, z * size};
        auto body = [&](float u) { return V{.081f * u * u * std::sin(phase - 4 * u), 0, .33f - .68f * u}; };
        Sheet<8>(out, 6, Scales, true,
                 [&](float f, float u, uint32_t& ink)
                 {
                     float a = f * Tau;
                     float r = .14f + (.98f - .37f * u) * std::sin(Tau * .5f * u);
                     float top = std::sin(a);
                     ink = top > .35f ? (deep ? 0x483b76 : 0x2e7190) : (deep ? 0x937fa3 : 0xb7e1cf);
                     if (std::abs(top) < .25f)
                         ink = deep ? 0xb96154 : 0xf3c551;
                     return b.Map(body(u) + V{.077f * std::cos(a) * r, .146f * top * r, 0});
                 });
        auto fin = [&](V a, V c, V d)
        {
            V n = Direction(Cross(c - a, d - a));
            uint32_t ink = deep ? 0xa34866 : 0xe09f40;
            out.push_back({a, Web, n, ink});
            out.push_back({c, Web, n, ink});
            out.push_back({d, Web, n, ink});
        };
        V stalk = b.Map(body(1));
        float bend = .17f * std::sin(phase - 4.76f);
        V notch = b.Map({bend * .69f, 0, -.47f});
        for (float side : {-1.f, 1.f})
        {
            V corner = b.Map({bend, side * .158f, -.57f});
            fin(stalk, corner, notch);
            fin(stalk, b.Map({bend * .55f, side * .099f, -.42f}), corner);
            fin(b.Map({side * .057f, 0, .11f}), b.Map({side * .19f, -.074f + .041f * std::sin(phase), -.14f}),
                b.Map({side * .061f, -.047f, -.032f}));
            V eye = b.Map({side * .054f, .044f, .18f});
            Pearl<6, 3>(out, eye, b.x * .026f, b.y * .028f, b.z * .028f, deep ? Ember : Vitreous,
                        deep ? 0xff9d41 : 0x101824);
        }
        fin(b.Map({0, .105f, .118f}), b.Map({0, .22f, -.11f}), b.Map({0, .061f, -.21f}));
    }
} // namespace Abyss::Fauna

namespace Abyss
{
    // Append only. A/B controls translate all vertices after construction, leaving
    // shape, normals, BLAS layout and the other population byte-for-byte intact.
    inline void Life(Mesh& out, float t, unsigned flags)
    {
        const auto first = out.size();
        for (int i = 0; i < Fauna::FishCount; ++i)
            Fauna::Minnow(out, i, t);
        const auto giant = out.size();
        Fauna::Leviathan animal(out, t);
        animal.Body();
        animal.Jaws();
        animal.Eyes();
        animal.Fins();
        animal.Barbels();
        if (flags & 1u)
            for (auto i = first; i < giant; ++i)
                out[i].p.y += 256;
        if (flags & 2u)
            for (auto i = giant; i < out.size(); ++i)
                out[i].p.y += 256;
    }
} // namespace Abyss
