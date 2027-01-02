#pragma once
#include "Kit.h"

namespace Genesis::Alpine
{
    inline float Ramp(float a, float b, float x)
    {
        return Ease((x - a) / (b - a));
    }
    inline uint32_t Cell(int x, int z)
    {
        return uint32_t(x) * 0x9e3779b1u ^ uint32_t(z) * 0xb5297a4du ^ 0x85ebca6bu;
    }

    // Signed value noise. Signed cell indices wrap only in the unsigned hash.
    inline float Noise(float x, float z)
    {
        const int i = int(std::floor(x)), j = int(std::floor(z));
        const float u = Ease(x - float(i)), v = Ease(z - float(j));
        const float a = Sample(Cell(i, j)), b = Sample(Cell(i + 1, j));
        const float c = Sample(Cell(i, j + 1)), d = Sample(Cell(i + 1, j + 1));
        return 2 * ((a + (b - a) * u) * (1 - v) + (c + (d - c) * u) * v) - 1;
    }

    inline float Hill(float x, float z, float dx, float dz)
    {
        x /= dx;
        z /= dz;
        return std::max(0.f, 1 - x * x - z * z);
    }

    inline float Shore(float x, float z)
    {
        // Carve a fjord past the harbour, leaving a thin wooded promontory to walk out on.
        const float turn = .007f * x * x / (1.f + .000006f * x * x);
        const float headland = Ramp(
            24, 48, z + turn + 5 * Noise(x / 12, z / 13) + 185 * Ramp(80, 660, std::abs(x)) * Noise(x / 310, z / 230));
        const float inlet = Ramp(90, 440, x + 200 * Noise(z / 450, x / 480) - 450 * Ramp(850, 1600, -z)) *
                            Ramp(-4200, -3300, z) * Ramp(2700, 1900, x) * Ramp(68, 180, x);
        const float coast = std::max(headland, inlet);
        const float track = 6 - .045f * z + 1.3f * Noise(x / 9, z / 8) * Ramp(1, 9, std::abs(x)) +
                            .11f * Noise(x / 2, z / 2) + .035f * Noise(x / .61f, z / .7f);
        const float meadow = Ramp(35, 470, std::max(std::abs(x), -z));
        const float plain =
            35 + 14 * Noise(x / 330, z / 460) + 5 * Noise(x / 140, z / 110) + 1.4f * Noise(x / 25, z / 23);
        const float downtown = Ramp(-4350, -3960, z) * Ramp(-820, -1010, z) * Ramp(1340, 620, std::abs(x));
        const float beach = std::lerp(std::lerp(track, plain, meadow), 32.f, downtown);
        const float isles = 75 * Hill(x + 520, z - 760, 245, 326) + 38 * Hill(x - 905, z - 570, 460, 203) +
                            17 * Hill(x - 156, z - 268, 61, 64) + 26 * Hill(x + 760, z - 505, 180, 226);
        return std::lerp(beach, -12.f + isles + 6 * Noise(x / 73, z / 73) + 2 * Noise(x / 27, z / 27), coast);
    }

    inline float Elevation(float x, float z)
    {
        const float border = std::max(std::abs(x), std::abs(z));
        if (border >= 15000)
            return -80;
        const float fold = Noise(x / 870, z / 740);
        const float uplift = std::max(
            {Ramp(1450, 3970, std::abs(x) + 550 * fold), Ramp(1580, 4500, z + 610 * fold), Ramp(4150, 8550, -z)});
        const float sea = Shore(x, z);
        if (uplift <= 0)
            return sea;
        // Warped ridges with sharp crests and smaller scree channels down their flanks.
        float u = x + 320 * fold, v = z + 370 * Noise((x + 220) / 730, (z - 550) / 1100);
        float mass = 0, gain = 1, period = 2640;
        for (int octave = 0; octave < 7; ++octave)
        {
            const float bend = Noise(u / period, v / period);
            const float ridge = 1.07f - std::sqrt(bend * bend + .025f);
            mass += gain * ridge * ridge;
            gain *= .445f;
            period *= .48f;
            const float next = .8f * u - .6f * v;
            v = .6f * u + .8f * v;
            u = next;
        }
        float rock = 215 + 1390 * mass;
        const float saddle = Ramp(4050, 7300, -z) * Ramp(1350, 110, std::abs(x));
        rock = std::lerp(rock, 1330 + 160 * mass, saddle);
        return std::lerp(sea + uplift * rock, -80.f, Ramp(11300, 15000, border + 440 * fold));
    }
} // namespace Genesis::Alpine

namespace Genesis
{
    inline double Ground(double x, double z)
    {
        return Alpine::Elevation(float(x), float(z));
    }
} // namespace Genesis

namespace Genesis::Alpine
{
    inline Surface Paint(unsigned id, uint32_t tint)
    {
        return {static_cast<Finish>(id), tint};
    }
    inline uint32_t Blend(uint32_t a, uint32_t b, float weight)
    {
        uint32_t result = 0;
        for (unsigned i : {0u, 8u, 16u})
            result |= uint32_t(std::lerp(float((a >> i) & 255), float((b >> i) & 255), weight)) << i;
        return result;
    }
    inline float Path(float x, float z)
    {
        return std::abs(x - .18f * std::sin(z * .54f) - .1f * std::sin(z * .13f)) + .12f * Noise(x * 3, z * 2);
    }
    inline uint32_t Earth(float x, float h, float z, float slope)
    {
        const float speckle = Noise(x * .05f, z * .05f);
        const float grass = Ramp(-.64f, .78f, Noise(x * .006f, z * .005f) + .22f * speckle);
        uint32_t tint = Blend(0x294937, 0x89913d, grass);
        if (h > 760 || slope < .87f)
        {
            const auto stone = Blend(0x464b50, 0xaba698, .5f + .5f * speckle);
            tint = Blend(tint, stone, std::max(Ramp(760, 1380, h), Ramp(.87f, .63f, slope)));
            tint = Blend(tint, 0xe0ecf4, Ramp(1200, 1540, h + 105 * speckle) * Ramp(.23f, .68f, slope));
        }
        tint = Blend(tint, 0xc1ab83, Ramp(3, .4f, h));
        if (z < -975 && z > -4040 && x > -1480 && x < 1120 && h > 15 && h < 65)
            tint = Blend(0x696762, 0x918b81, .5f + .5f * speckle);
        if (std::abs(x) < 40 && std::abs(z) < 85)
        {
            tint =
                Blend(tint, Blend(0x638237, 0xb4ad4c, .5f + .5f * Noise(x * .6f, z * .6f)), Ramp(38, 4, std::abs(x)));
            tint = Blend(tint, Blend(0x877359, 0xc8a87a, .5f + .5f * Noise(x * 6, z * 5)),
                         Ramp(1.05f, .44f, Path(x, z)) * Ramp(32, 17, z));
        }
        return tint;
    }

    // Stable world-cell placement keeps the same stem and crown where two LODs meet.
    inline void Pine(const Model& mesh, V base, float h, uint32_t seed, int lod)
    {
        const float width = (.115f + .061f * Sample(seed + 7)) * h;
        const V axis = Y + Radial(Tau * Sample(seed + 15)) * .046f;
        const auto bark = Paint(2, Blend(0x41291e, 0x8f6140, Sample(seed + 33)));
        const auto green = Blend(0x123528, 0x396440, Sample(seed + 1));
        if (lod <= 2)
            mesh.Tube(base, base + axis * h * .96f, h * .021f, h * .003f, bark, lod == 0 ? 10 : 6, false);
        const int levels = lod == 0 ? 14 : lod == 1 ? 9 : lod == 2 ? 5 : lod == 3 ? 3 : 2;
        for (int i = 0; i < levels; ++i)
        {
            const float f = levels == 2 && i ? .34f + .16f * Sample(seed + 28) : float(i) / levels;
            const float a = Tau * Sample(seed + 60 + i);
            const float r = width * (1 - .8f * f);
            const float floor = lod < 2 ? .24f : lod == 2 ? .14f : 0.f;
            const V heart = base + axis * (h * (floor + (.9f - floor) * f));
            const V tip = i + 1 == levels ? base + axis * h : heart + axis * (h * (.16f + .72f / levels));
            const int n = lod <= 1 ? 9 : lod == 2 ? 7 : lod == 3 ? 5 : 4;
            V prev = heart + Radial(a) * r;
            for (int j = 1; j <= n; ++j)
            {
                const uint32_t pick = seed + uint32_t(i * 700 + j * 13);
                const V dir = Radial(a + Tau * float(j) / float(n));
                const V outer =
                    j == n ? heart + Radial(a) * r
                           : heart + dir * (r * (.8f + .4f * Sample(pick))) - Y * (.09f * r * Sample(pick + 1));
                const auto needles = Paint(3, Blend(green, 0x779745, .26f * f + .15f * Sample(pick + 2)));
                if (lod >= 2 || f > .78f)
                    mesh.Tri(prev, tip, outer, needles);
                if (lod >= 2 && lod <= 4 && Sample(pick + 62) > .34f)
                {
                    const V spray =
                        outer + dir * (r * (.18f + .5f * Sample(pick + 9))) + Y * (r * (Sample(pick + 21) - .55f));
                    mesh.Tri(prev, heart + axis * (.45f * r), spray, needles);
                }
                if (lod <= 1)
                {
                    // Drooping sprays with lifted tips, split again into individual lateral shoots up close.
                    const V start = heart + Y * (.18f * r);
                    const V end = outer + dir * (r * (.25f + .39f * Sample(pick + 3))) - Y * (.14f * r);
                    const V side = Cross(dir, Y) * r;
                    const V fork = end + dir * (.20f * r) + Y * (.1f * r);
                    mesh.Tri(start, end + side * .12f, fork, needles);
                    mesh.Tri(start, fork, end - side * .12f, needles);
                    if (lod == 0)
                    {
                        mesh.Tri(start + side * .04f, end, start - side * .04f, bark);
                        for (int k = 1; k <= 5; ++k)
                        {
                            const V node = start + (end - start) * (.16f * float(k));
                            const V fringe = side * ((k % 2 ? 1.f : -1.f) * (.44f - .05f * float(k)));
                            const V point = node + fringe + dir * (r * .32f) - Y * (r * .17f * Sample(pick + 4 + k));
                            mesh.Tri(node, node + dir * (r * .27f), point, Paint(3, Blend(green, 0xa3b455, .24f)));
                            mesh.Tri(node, point, node + fringe * .56f - Y * (r * .08f), needles);
                        }
                    }
                }
                prev = outer;
            }
        }
    }

    inline void Boulder(Mesh& out, V base, float radius, uint32_t seed, bool nearView = false)
    {
        // Weathered shoulders share normals across the silhouette. The small stones on
        // the path use a single ring, while the nearest outcrops get three bevels.
        const int sides = nearView ? 13 : 6;
        const int rings = nearView ? 4 : 2;
        const V axis = Radial(Tau * Sample(seed + 20)), side = Cross(axis, Y);
        const float aspect = .53f + .44f * Sample(seed + 21), lift = .32f + .57f * Sample(seed + 22);
        const auto stone = Blend(0x423e3a, 0x7c7c72, Sample(seed + 34));
        const auto cap = Blend(stone, 0x65683e, Sample(seed + 32) * .73f);
        const Vertex top = {base + (Y * lift + axis * .17f) * radius, 1, Y, cap};
        Vertex previous[4]{};
        for (int j = 0; j <= sides; ++j)
        {
            const int i = j % sides;
            const float theta = Tau * i / sides;
            const float u = std::cos(theta), v = std::sin(theta);
            const V ray = axis * u + side * (v * aspect);
            const float width = .85f + .26f * Sample(seed + i);
            Vertex current[4];
            for (int k = 0; k < rings; ++k)
            {
                const float t = float(k) / (rings - 1);
                const float h =
                    k == 0 ? -.34f : ((nearView ? .84f : .62f) * t + .16f * (Sample(seed + 14 + i) - .5f)) * lift;
                const float bevel = width * (1 - (nearView ? .5f : .29f) * t * t);
                const auto point = base + (ray * bevel + Y * h + axis * (.17f * t)) * radius;
                const auto normal = Unit(axis * u + side * (v / aspect) + Y * (1.8f * t * t));
                const auto tint = Blend(stone, cap, t * Sample(seed + i + 81));
                current[k] = {point, 1, normal, tint};
                if (j && k)
                    out.insert(out.end(),
                               {previous[k - 1], previous[k], current[k], current[k], current[k - 1], previous[k - 1]});
            }
            if (j)
                out.insert(out.end(), {previous[rings - 1], top, current[rings - 1]});
            std::copy_n(current, rings, previous);
        }
    }

    inline void Tuft(const Model& mesh, V p, uint32_t seed, bool flower)
    {
        const float h = .14f + .28f * Sample(seed + 12);
        const float orientation = Sample(seed + 13) * Tau;
        for (int j = 0; j < 5; ++j)
        {
            const V dir = Radial(orientation + 2.4f * float(j));
            const V stem = p + dir * .043f;
            const V side = Cross(dir, Y) * .016f;
            const V tip =
                stem + Y * (h * (.45f + .56f * Sample(seed + 15 + j))) + dir * (.05f + .09f * Sample(seed + 26 + j));
            const auto leaf = Paint(4, Blend(0x416820, 0xbac353, Sample(seed + 38 + j)));
            mesh.Tri(stem - side, stem + side, tip, leaf);
        }
        if (!flower)
            return;
        const V end = p + Y * (h + .21f) + X * .049f;
        mesh.Quad(p - X * .007f, p + X * .007f, end + X * .005f, end - X * .005f, Paint(4, 0x538635));
        const auto tint = Sample(seed + 45);
        const auto petal = Paint(5, tint < .30f   ? 0xffc434
                                    : tint < .63f ? 0xf6f0df
                                    : tint < .78f ? 0xff7056
                                                  : 0x9c84e1);
        const V up = Unit(Y + Radial(orientation) * 1.2f);
        const V side = Unit(Cross(up, Y));
        const V forward = Cross(up, side);
        for (int j = 0; j < 6; ++j)
        {
            const float a = float(j) * Tau / 6;
            const V dir = side * std::cos(a) + forward * std::sin(a);
            const V width = Cross(dir, up) * .017f;
            const V mid = end + dir * .035f;
            mesh.Quad(end, mid + width, mid + dir * .02f + up * .013f, mid - width, petal);
            mesh.Tri(end + up * .017f, end + dir * .017f + width * .59f, end + dir * .017f - width * .59f,
                     Paint(5, 0xffad24));
        }
    }

    inline void Tower(const Model& mesh, V base, float h, uint32_t seed, int lod)
    {
        const float w = 22 + 21 * Sample(seed + 7), d = 21 + 20 * Sample(seed + 9);
        const auto stone = Paint(6, Blend(0x687786, 0xe1d0af, Sample(seed + 10)));
        const auto glass = Paint(7, Blend(0x295060, 0x88a7b1, Sample(seed + 18)));
        const auto metal = Paint(9, 0xb8bdb9);
        mesh.Box(base + Y * (h * .5f - 5), {w, h + 10, d}, h > 74 ? glass : stone);
        if (lod >= 9)
            return;
        if (h > 95)
        {
            mesh.Box(base + Y * (1.06f * h), {w * .77f, h * .13f, d * .76f}, stone);
            mesh.Box(base + Y * (1.16f * h), {w * .54f, h * .07f, d * .53f}, glass);
            if (Sample(seed + 14) > .44f)
                mesh.Tube(base + Y * (h * 1.18f), base + Y * (h * 1.35f), 1.4f, .29f, metal, 5, false);
        }
        if (lod >= 7)
            return;
        mesh.Box(base + Y * h, {w + 1, 1.2f, d + 1}, metal);
        if (h < 95)
        {
            mesh.Box(base + Y * (h + 2.1f) - X * (w * .18f), {w * .42f, 3, d * .55f}, stone);
            mesh.Box(base + Y * (h + 1.85f) + X * (w * .2f), {w * .15f, 2.5f, d * .36f}, metal);
        }
        if (lod < 6 || h > 68)
        {
            for (float s : {-1.f, 1.f})
                mesh.Box(base + V{s * w * .45f, h * .5f, -d * .5f}, {2, h, 1.5f}, stone);
        }
        const float stride = lod < 5 ? 5.f : 10.f;
        for (float level = 6; level < h - 2; level += stride)
        {
            const bool light = Sample(seed + unsigned(level) * 374) > .84f;
            const Surface finish = light ? Paint(8, 0xffcc88) : h > 74 ? stone : glass;
            const float band = h > 74 ? 1.f : 2.6f;
            for (float s : {-1.f, 1.f})
            {
                const V a = base + V{-w * .46f * s, level, -(d * .5f + .08f) * s}, b = a + X * (w * .92f * s);
                const V c = base + V{(w * .5f + .08f) * s, level, -d * .46f * s}, e = c + Z * (d * .92f * s);
                mesh.Quad(a, a + Y * band, b + Y * band, b, finish);
                mesh.Quad(c, c + Y * band, e + Y * band, e, finish);
            }
        }
    }

    inline void Harbour(const Model& mesh, V base)
    {
        const auto concrete = Paint(6, 0x85807a);
        const auto red = Paint(9, 0xc05927);
        const auto steel = Paint(9, 0x9aa2a4);
        mesh.Box(base - Y * 14, {206, 30, 47}, concrete);
        for (float s : {-1.f, 1.f})
        {
            const V leg = base + Z * (s * 8);
            mesh.Beam(leg - X * 12, leg + Y * 54, 2, 2, red);
            mesh.Beam(leg + X * 12, leg + Y * 54, 2, 2, red);
            mesh.Beam(leg + Y * 38 - X * 22, leg + Y * 38 + X * 76, 3, 3, red);
            mesh.Beam(leg + Y * 54, leg + Y * 38 + X * 64, .48f, .48f, steel);
            mesh.Beam(leg + Y * 54, leg + Y * 38 - X * 22, .48f, .48f, steel);
            mesh.Beam(leg + Y * 38 + X * 52, leg + Y * 17 + X * 52, .24f, .24f, steel);
        }
        mesh.Box(base + Y * 38 - X * 14, {13, 7, 21}, steel);
        mesh.Box(base + Y * 17 + X * 52, {5, 4, 20}, red);
    }

    struct Habitat
    {
        int x, z, width, lod;
        const Mesh& terrain;
        static constexpr int Segments(int lod) { return lod >= 7 ? 24 : 12; }
        uint32_t trees = 0, buildings = 0, flowers = 0;

        // Interpolate the exact rendered triangle after edge stitching. A continuous height
        // field alone can put roots in the air where the coarser mesh cuts across a ridge.
        float Root(float a, float b) const
        {
            const int n = Segments(lod);
            float u = std::clamp((a - x) * n / width, 0.f, float(n));
            float v = std::clamp((b - z) * n / width, 0.f, float(n));
            const int i = std::min(int(u), n - 1), j = std::min(int(v), n - 1);
            u -= i;
            v -= j;
            const auto* tri = terrain.data() + 6 * (j * n + i);
            const float p = tri[0].p.y, q = tri[1].p.y, r = tri[2].p.y, s = tri[4].p.y;
            if (tri[2].p.z == tri[1].p.z)
                return u < v ? (1 - v) * p + (v - u) * q + u * r : (1 - u) * p + v * r + (u - v) * s;
            return u + v < 1 ? (1 - v - u) * p + v * q + u * r : (1 - u) * q + (1 - v) * r + (u + v - 1) * s;
        }

        bool Owns(float a, float b) const { return a >= x && b >= z && a < x + width && b < z + width; }

        // The same index maps to the same position even when a cell straddles a page edge.
        template <class Spawn> void Scatter(int step, uint32_t salt, Spawn spawn) const
        {
            const int x0 = int(std::floor(double(x) / step)), z0 = int(std::floor(double(z) / step));
            for (int i = x0; i * step < x + width; ++i)
                for (int j = z0; j * step < z + width; ++j)
                {
                    const auto seed = Cell(i, j) ^ salt;
                    const float a = step * (float(i) + .11f + .78f * Sample(seed + 2));
                    const float b = step * (float(j) + .11f + .78f * Sample(seed + 3));
                    if (Owns(a, b))
                        spawn(a, b, seed);
                }
        }
        void Boulevard(const Model& mesh)
        {
            if (lod > 7 || x > 0 || x + width <= 0)
                return;
            const auto asphalt = Paint(6, 0x353a41), stripe = Paint(6, 0xf7d88c), steel = Paint(9, 0x85776a);
            for (int i = 0; i < 58; ++i)
            {
                const float b = -3925 + 50.f * i;
                if (!Owns(0, b))
                    continue;
                const V p = {float(-x), 32.16f, b - z};
                mesh.Box(p, {48, .24f, 50}, asphalt);
                mesh.Box(p + Y * .19f, {4, .45f, 50}, Paint(6, 0x82914c));
                for (float side : {-1.f, 1.f})
                {
                    mesh.Box(p + X * (side * 22) + Y * .2f, {3, .48f, 50}, Paint(6, 0xc4bca8));
                    const auto seed = Cell(int(side), i);
                    for (int j = 0; j < 5; ++j)
                    {
                        const V point = p + Z * (10.f * j - 20);
                        mesh.Box(point + X * (side * 11) + Y * .14f, {.28f, .05f, 5}, stripe);
                        if (Sample(seed + 131 * j) < .6f)
                        {
                            const auto car = point + X * ((Sample(seed + 15 * j) > .5f ? 6 : 16) * side);
                            mesh.Box(car + Y * .72f, {2.5f, 1.2f, 5.4f},
                                     Paint(6, Blend(0x992c17, 0xf0f2fa, Sample(seed + j))));
                            mesh.Box(car + Y * 1.55f, {2.3f, .7f, 2.8f}, Paint(7, 0x687482));
                        }
                    }
                    const V post = p + X * (side * 21.2f);
                    mesh.Beam(post, post + Y * 10, .23f, .23f, steel);
                    mesh.Beam(post + Y * 10, post + Y * 11 - X * side * 4, .26f, .26f, steel);
                    mesh.Box(post + Y * 11 - X * side * 4, {2, .4f, .88f}, Paint(8, 0xffc785));
                }
                if (i % 11 == 5)
                {
                    mesh.Box(p + Y * 9, {87, 2.1f, 11}, steel);
                    mesh.Box(p + Y * 12, {84, 4, 9}, Paint(7, 0x77a6bb));
                    mesh.Box(p + Y * 14, {87, 1, 11}, Paint(6, 0xe1d7c8));
                    for (int j = -4; j <= 4; ++j)
                        mesh.Box(p + Y * 12 + X * (j * 9.f), {1, 5, 10}, steel);
                    for (float side : {-1.f, 1.f})
                        mesh.Box(p + Y * 4 + X * (side * 23), {2, 9, 9}, steel);
                }
            }
        }
        void Port(const Model& mesh)
        {
            if (lod > 9 || x > 1300 || x + width < -1700 || z > -900 || z + width < -4200)
                return;
            Boulevard(mesh);
            const int stride = 59;
            for (int i = -25; i <= 17; ++i)
                for (int j = -68; j <= -17; ++j)
                {
                    const uint32_t seed = Cell(i, j);
                    const float a = float(i * stride) + 6 * Sample(seed), b = float(j * stride) + 6 * Sample(seed + 1);
                    if (!Owns(a, b) || i == 0 || j % 9 == 0 || i % 8 == 0)
                        continue;
                    const float h = Root(a, b);
                    if (h < 13 || h > 65 || Sample(seed + 22) < .17f)
                        continue;
                    const float core = std::max(Hill(a + 390, b + 2220, 730, 865), Hill(a - 382, b + 1850, 475, 590));
                    const float high = 20 + 51 * Sample(seed + 5) + core * core * (29 + 154 * Sample(seed + 13));
                    Tower(mesh, {a - x, h, b - z}, high, seed, lod);
                    ++buildings;
                }
            for (int j = 0; j < 6; ++j)
            {
                const float b = -2370.f + 198.f * float(j);
                float a = 210;
                while (a < 1250 && Elevation(a, b) > 1)
                    a += 12;
                if (Owns(a, b))
                    Harbour(mesh, {a - x, 1, b - z});
            }
        }

        void Woods(const Model& mesh)
        {
            if (lod > 7)
                return;
            // Keep the flight corridor and the line of sight out of the grove clear.
            Scatter(lod > 6   ? 48
                    : lod > 5 ? 32
                    : lod > 4 ? 16
                              : 8,
                    0x24a691u,
                    [&](float a, float b, uint32_t seed)
                    {
                        if (std::abs(a) < 5.7f || (b > 0 && b < 52 && std::abs(a) < 11) ||
                            (std::abs(a) < 1550 && b < -930 && b > -4100))
                            return;
                        const float y = Root(a, b);
                        if (y < 3 || y > 1150 || Noise(a / 86, b / 107) + Sample(seed + 23) < .32f)
                            return;
                        const float height = 9 + 12 * Sample(seed + 4);
                        Pine(mesh, {a - x, y - (lod >= 3 ? .45f : .22f), b - z}, height, seed, lod);
                        ++trees;
                    });
            // Individual close-up specimens framing both sides of the bay.
            for (const V p : {V{-4.5f, 11, 2}, V{5.3f, 17, 5}, V{-5.1f, 16, 10}, V{4.5f, 12, 14}, V{-7.1f, 21, 19},
                              V{6.3f, 15, 24}, V{5.2f, 14, -8}, V{-5.1f, 12, -12}})
                if (Owns(p.x, p.z))
                {
                    Pine(mesh, {p.x - x, Root(p.x, p.z) - .25f, p.z - z}, p.y, Cell(int(p.x), int(p.z)), lod);
                    ++trees;
                }
        }

        void Meadow(const Model& mesh)
        {
            if (lod > 3)
                return;
            Scatter(4, 0x88843u,
                    [&](float a, float b, uint32_t seed)
                    {
                        const float y = Root(a, b);
                        const float patch = Noise(a * .065f + 7, b * .065f + 4);
                        const float threshold = std::abs(b) < 30 && std::abs(a) < 18 ? .55f : .91f - .18f * patch;
                        if (y > .6f && Path(a, b) > 1.72f && Sample(seed + 18) > threshold)
                        {
                            const float size = Sample(seed + 19);
                            Boulder(mesh.out, {a - x, y - .045f, b - z}, .25f + 1.05f * size * size, seed, lod <= 1);
                        }
                    });
            if (lod > 1)
                return;
            Scatter(1, 0x67391u,
                    [&](float a, float b, uint32_t seed)
                    {
                        const float h = Root(a, b);
                        if (h < 1.6f || h > 1150 || (b < -940 && b > -4100 && std::abs(a) < 1500))
                            return;
                        const int clumps = lod == 0 ? 7 : 1;
                        for (int k = 0; k < clumps; ++k)
                        {
                            const uint32_t n = seed + uint32_t(k) * 137;
                            const float u = std::clamp(a + Sample(n + 4) - .5f, x + .07f, x + width - .07f);
                            const float v = std::clamp(b + Sample(n + 5) - .5f, z + .07f, z + width - .07f);
                            const float path = Path(u, v);
                            const V p = {u - x, Root(u, v) - .037f, v - z};
                            if (path < .77f)
                            {
                                if (Sample(n + 7) < .14f)
                                    Boulder(mesh.out, p + Y * .025f, .046f + .056f * Sample(n + 6), n);
                                continue;
                            }
                            const bool flower = Sample(n + 7) < (.14f + .13f * Noise(a * .44f, b * .52f));
                            Tuft(mesh, p, n, flower);
                            if (flower)
                                ++flowers;
                        }
                    });
        }
    };
} // namespace Genesis::Alpine
