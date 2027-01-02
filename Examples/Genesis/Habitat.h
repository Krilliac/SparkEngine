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
        // Stagger the heights of neighbouring massifs. Broaden the folds into
        // shoulders before adding spurs, so one grid sample cannot form a spire.
        const float range = Noise((x + .31f * z) / 3850, (z - .31f * x) / 2950);
        float u = x + 185 * fold, v = z + 230 * Noise((x + 220) / 930, (z - 550) / 1280);
        float mass = 0, gain = 1, period = 2730;
        for (int octave = 0; octave < 5; ++octave)
        {
            const float bend = Noise(u / period, v / period);
            const float ridge = 1.25f - 1.18f * std::sqrt(bend * bend + .082f);
            mass += gain * ridge * ridge;
            // Leave sub-grid scree to AlpineSurface. Using the same spectrum at
            // every LOD keeps absolute edge heights identical during streaming.
            gain *= octave < 2 ? .41f : .31f;
            period *= .53f;
            const float next = .8f * u - .6f * v;
            v = .6f * u + .8f * v;
            u = next;
        }
        float rock = 215 + (1450 + 265 * range) * mass;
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
    // Match CityEdge in Planet.hlsli. Let whole neighbourhoods run out
    // into the woods instead of clearing a rectangle around the port.
    inline float CityEdge(float x, float z)
    {
        const float u = 1300 - std::abs(x + 180), v = 1532.5f - std::abs(z + 2507.5f);
        const float edge = std::min({u, v, .7071f * (u + v - 510)});
        return edge < -250 ? edge : edge + 165 * Noise(x / 256, z / 206);
    }

    // The two approaches turn back to meet streets at x=-321.5 and
    // x=445.5. Keep the arc, house setbacks and junctions clear of trees.
    inline float LoopRadius(float side) { return side > 0 ? 160.75f : 222.75f; }
    inline bool PortClearing(float x, float z)
    {
        if (x < -1740 || x > 1380 || z > -740 || z < -4300)
            return false;
        const float side = z > -2500 ? 1.f : -1.f;
        const float u = side * x, v = std::abs(z + 2500) - 1490;
        const float r = LoopRadius(side);
        if ((std::abs(u) < 30 && v < 0) || (u >= -2 * r - 12 && u <= 42 && std::abs(v) < 42) ||
            (std::abs(u + 2 * r) < 10 && v > -320 && v < 0))
            return true;
        if (v >= 0 && std::abs(std::sqrt((u + r) * (u + r) + v * v) - r) < 37)
            return true;
        if (CityEdge(x, z) < -70)
            return false;
        // The same empty lots become pocket parks in StreetDetail.
        const int i = int(std::round((x - 3) / 59)), j = int(std::round((z - 3) / 59));
        return Sample(Cell(i, j)) >= .18f || std::abs(x - 3 - i * 59) > 17 || std::abs(z - 3 - j * 59) > 17;
    }
    inline uint32_t Earth(float x, float h, float z, float slope)
    {
        const float speckle = Noise(x * .05f, z * .05f);
        const float grass = Ramp(-.64f, .78f, Noise(x * .006f, z * .005f) + .22f * speckle);
        uint32_t tint = Blend(0x364736, 0x8c8a4b, grass);
        if (h > 760 || slope < .87f)
        {
            const auto stone = Blend(0x464b50, 0xaba698, .5f + .5f * speckle);
            tint = Blend(tint, stone, std::max(Ramp(760, 1380, h), Ramp(.87f, .63f, slope)));
            tint = Blend(tint, 0xe0ecf4, Ramp(1200, 1540, h + 105 * speckle) * Ramp(.23f, .68f, slope));
        }
        tint = Blend(tint, 0xc1ab83, Ramp(3, .4f, h));
        if (h > 15 && h < 65)
        {
            const float edge = CityEdge(x, z);
            if (edge > 0)
                tint = Blend(tint, Blend(0x696762, 0x918b81, .5f + .5f * speckle), Ramp(0, 370, edge));
        }
        if (std::abs(x) < 40 && std::abs(z) < 85)
        {
            tint =
                Blend(tint, Blend(0x52632e, 0xaaa055, .5f + .5f * Noise(x * .6f, z * .6f)), Ramp(38, 4, std::abs(x)));
            tint = Blend(tint, Blend(0x877359, 0xc8a87a, .5f + .5f * Noise(x * 6, z * 5)),
                         Ramp(1.05f, .44f, Path(x, z)) * Ramp(32, 17, z));
        }
        return tint;
    }

    // The lip of each skirt is split into staggered boughs. Only the close
    // mesh adds the woody spine and sprays, retaining the same branch tips.
    inline void Bough(const Model& mesh, V start, V tip, V side, V dir, Surface bark, Surface leaf, uint32_t seed,
                      bool pendant = false)
    {
        const V bend = (start + tip) * .5f - Y * (.14f * Sample(seed + 3)) + side * .033f;
        const V wood = side * .018f;
        mesh.Tri(start - wood, start + wood, bend, bark);
        mesh.Tri(bend - wood * .54f, bend + wood * .54f, tip, bark);
        for (int k = 0; k < 6; ++k)
        {
            const float t = .12f + .135f * k + .045f * Sample(seed + k + 6);
            const V node = t < .5f ? start + (bend - start) * (2 * t) : bend + (tip - bend) * (2 * t - 1);
            const V fringe = side * ((k % 2 ? 1.f : -1.f) * (.48f - .3f * t));
            const V shoot = node + fringe + dir * .25f - Y * (.06f + .33f * Sample(seed + k + 27));
            const V upturn = shoot + dir * .14f + Y * (.16f * Sample(seed + k + 43));
            mesh.Tri(node, upturn, shoot - fringe * .49f, leaf);
            mesh.Tri(node, upturn, shoot + fringe * .23f, Paint(3, Blend(leaf.tint, 0x98a75c, .19f)));
            if (pendant)
            {
                // Draped secondary shoots give the spray depth when viewed edge-on.
                const V fork = node + (upturn - node) * .53f;
                const float drop = (.13f + .36f * Sample(seed + 105 + k)) * (1 - .4f * t);
                const V tail = shoot + fringe * .25f - Y * drop;
                mesh.Tri(fork, tail, shoot - dir * .12f, leaf);
                mesh.Tri(fork, tail, upturn + dir * .05f, leaf);
            }
        }
    }

    enum class PineSite
    {
        Forest,
        Grove,
        Landmark
    };

    // Keep the eight landmark crowns fixed through the entire approach. Across the
    // surrounding 18 x 18 cells, each tree adds at most 78 triangles over the far mesh.
    inline void TrailCrown(const Model& mesh, V base, V axis, float h, float width, float skirt, uint32_t seed, int lod,
                           Surface bark, uint32_t green, bool landmark)
    {
        const int levels = lod < 2 ? 12 : 8;
        const int sprays = lod < 2 ? 7 : 5;
        const float spacing = h * (.965f - skirt) / levels;
        for (int i = 0; i < levels; ++i)
        {
            const uint32_t ring = seed + uint32_t(i) * 701;
            const float angle = Tau * Sample(ring + 60);
            const float r = width * (1 - .88f * float(i) / levels) * (.93f + .22f * Sample(ring + 91));
            for (int j = 0; j < sprays; ++j)
            {
                const uint32_t pick = ring + uint32_t(j) * 13;
                const float phase = float(i) + .12f + .77f * Sample(pick + 2);
                const float t = phase / levels;
                const V dir = Radial(angle + Tau * (j + .43f * Sample(pick + 1)) / sprays);
                const V side = Cross(dir, Y) * r;
                const V start = base + axis * (h * skirt + phase * spacing);
                const float sag = .24f + .29f * Sample(pick + 8) - .28f * t;
                const V tip = start + dir * (r * (.72f + .44f * Sample(pick))) - Y * (r * sag);
                const V mid = start + (tip - start) * .55f;
                const V drape = mid - Y * (r * .21f + spacing * (.24f + .29f * Sample(pick + 5)));
                const auto leaf = Paint(3, Blend(green, 0x889e53, .25f * t + .16f * Sample(pick + 4)));
                mesh.Tri(start, tip, drape + side * .42f, leaf);
                mesh.Tri(start, tip, drape - side * .37f, leaf);
                if (lod <= 2)
                    mesh.Tri(start, tip, mid + Y * (.12f * r + .24f * spacing) + side * .15f, leaf);
                if (lod == 0)
                    Bough(mesh, start, tip, side, dir * r, bark, leaf, pick, landmark);
            }
        }
        // Short upright leaders replace the straight cap at the top.
        for (int j = 0; j < 6; ++j)
        {
            const V dir = Radial(2.4f * j + Tau * Sample(seed + 46));
            const V node = base + axis * (h * (.91f + .009f * j));
            const V tip = base + axis * (h * (.974f + .0052f * j)) + dir * (width * (.13f - .02f * j));
            mesh.Tri(node, tip, node + (dir + Y * .55f) * (.14f * width), Paint(3, Blend(green, 0x889e53, .26f)));
        }
    }

    inline void Pine(const Model& mesh, V base, float h, uint32_t seed, int lod, PineSite site)
    {
        if (site == PineSite::Landmark && lod <= 5)
            lod = 0;
        const float spread = Sample(seed + 7);
        const bool forest = site == PineSite::Forest;
        const float width = ((forest ? .17f : .142f) + .093f * spread) * h;
        const V axis = Y + Radial(Tau * Sample(seed + 15)) * (.015f + .069f * Sample(seed + 16));
        const auto bark = Paint(2, Blend(0x39271e, 0x795740, Sample(seed + 33)));
        const auto green = Blend(0x18342e, forest ? 0x465b41 : 0x566338, Sample(seed + 1));
        const float skirt = forest ? .15f + .106f * Sample(seed + 50) : .176f + .174f * Sample(seed + 50);
        const float trunk = h * (.013f + .006f * spread);
        if (lod <= 2)
        {
            const V waist = base + axis * (.28f + 1.25f * trunk);
            const int sides = lod == 0 ? 10 : 5;
            mesh.Tube(base, waist, trunk * 1.46f, trunk, bark, sides, false);
            mesh.Tube(waist, base + axis * h * .96f, trunk, h * .003f, bark, sides, false);
            if (lod == 0)
            {
                for (int i = 0; i < 6; ++i)
                {
                    const V dir = Radial(2.4f * i + Tau * Sample(seed + 53));
                    // Flare into the trunk with a filled ridge, never a free-standing strut.
                    const float reach = Sample(seed + i + 83);
                    const V foot = base + dir * (trunk * (1.47f + .95f * reach)) + Y * .13f;
                    const V heel = base + dir * trunk;
                    const V rim = Cross(dir, Y) * (trunk * (.36f + .32f * reach));
                    const V crest = base + axis * (.31f + trunk * reach) + dir * (.91f * trunk);
                    mesh.Tri(heel - rim, crest, foot, bark);
                    mesh.Tri(heel + rim, foot, crest, bark);
                    const V stub = base + axis * (h * skirt * (.55f + .068f * i));
                    mesh.Tube(stub, stub + dir * (.17f * width) - Y * .08f, trunk * .15f, trunk * .06f, bark, 4);
                }
            }
        }
        else
        {
            const V top = base + axis * (h * .96f);
            mesh.Tri(base - X * trunk, base + X * trunk, top, bark);
            mesh.Tri(base - Z * trunk, base + Z * trunk, top, bark);
        }

        if (site != PineSite::Forest && lod <= 5)
        {
            TrailCrown(mesh, base, axis, h, width, skirt, seed, lod, bark, green, site == PineSite::Landmark);
            return;
        }

        // Thin a single spiral of overlapping sprays. Retained branches keep their
        // endpoints through every page split, including the eight-triangle crown.
        const int sprays = lod <= 1 ? 7 : lod == 2 ? 3 : lod == 3 ? 2 : 1;
        const float phase = Tau * Sample(seed + 60);
        for (int i = 0; i < 12; ++i)
        {
            if (lod >= 5 && i % 3 == 1)
                continue;
            const float f = float(i) / 11;
            const float r = width * (1 - .88f * f) * (.89f + .21f * Sample(seed + 90 + i));
            const float level = std::lerp(skirt, .922f, f);
            const V heart = base + axis * (h * level);
            for (int j = 0; j < sprays; ++j)
            {
                const auto pick = seed + uint32_t(i * 701 + j * 13);
                const V dir = Radial(phase + 2.4f * i + 2.72f * j + .54f * Sample(pick + 1));
                const V side = Cross(dir, Y) * r;
                const float sag = .12f + .28f * Sample(pick + 2) - .24f * f;
                const V tip = heart + dir * (r * (.78f + .37f * Sample(pick))) - Y * (r * sag);
                const float reach = std::min(.84f + .16f * f, level + .122f + .082f * Sample(pick + 3));
                const V peak = base + axis * (h * reach);
                // Carry the short, drooping side across the trunk. Even with one
                // spray per turn, the next branch fills the inside of this fork.
                const V wing = heart - dir * (.45f * r) - side * .61f - Y * (r * .26f * Sample(pick + 5));
                const auto leaf = Paint(3, Blend(green, 0x79915e, .21f * f + .13f * Sample(pick + 4)));
                mesh.Tri(peak, tip, wing, leaf);
                if (lod <= 2)
                {
                    const V start = heart + Y * (.15f * r);
                    const V drape = (start + tip) * .5f - Y * (.28f * r) + side * .46f;
                    mesh.Tri(start, tip, drape, leaf);
                    if (lod == 0)
                        Bough(mesh, start, tip, side, dir * r, bark, leaf, pick);
                }
            }
        }
    }

    inline void Boulder(Mesh& out, V base, float radius, uint32_t seed, bool nearView = false)
    {
        // Use the same six fracture lines at both resolutions. Nearby stone
        // gets an extra sample per face and a bevel along the bedding plane.
        const int sides = nearView ? 12 : 6;
        const int rings = nearView ? 4 : 2;
        const V axis = Radial(Tau * Sample(seed + 20)), side = Cross(axis, Y);
        const float aspect = .48f + .49f * Sample(seed + 21), lift = .31f + .64f * Sample(seed + 22);
        const float tilt = .54f * Sample(seed + 25) - .27f;
        const auto stone = Blend(0x423e3a, 0x938977, Sample(seed + 34));
        const auto cap = Blend(stone, 0x757646, Sample(seed + 32) * .78f);
        const V normal = Unit(Y - axis * tilt);
        const Vertex top = {base + (Y * lift + axis * .17f) * radius, 1, normal, cap};
        Vertex previous[4]{};
        for (int j = 0; j <= sides; ++j)
        {
            const int i = (j % sides) * 12 / sides;
            const V radial = Radial(Tau * float(i) / 12);
            const float u = radial.x, v = radial.z;
            const V ray = axis * u + side * (v * aspect);
            const float width = .73f + .42f * Sample(seed + i);
            const float joint = Sample(seed + 14 + i) - .5f;
            Vertex current[4];
            for (int k = 0; k < rings; ++k)
            {
                const float t = nearView ? float(k) / 3 : float(k);
                const float bevel = width * (1 - .24f * t * t + (nearView && k == 2 ? .09f : 0.f));
                const float h = k == 0 ? -.45f : (.87f * t + .23f * joint) * lift + tilt * u * bevel;
                const V point = base + (ray * bevel + Y * h + axis * (.17f * t)) * radius;
                const V face = Unit(axis * u + side * (v / aspect) + normal * (.23f * joint + 1.43f * t * t * t));
                const auto tint = Blend(stone, cap, t * Sample(seed + i + 81));
                current[k] = {point, 1, face, tint};
                if (j && k)
                    out.insert(out.end(),
                               {previous[k - 1], previous[k], current[k], current[k], current[k - 1], previous[k - 1]});
            }
            if (j)
                out.insert(out.end(), {previous[rings - 1], top, current[rings - 1]});
            std::copy_n(current, rings, previous);
        }
    }

    // Arching groundcover grows in the sheltered pockets between the grasses.
    inline void Fern(const Model& mesh, V p, uint32_t seed)
    {
        const float size = .44f + .44f * Sample(seed + 65);
        const float turn = Tau * Sample(seed + 66);
        const auto stem = Paint(4, 0x8b9b45);
        for (int j = 0; j < 6; ++j)
        {
            const V dir = Radial(turn + 2.4f * j);
            const V side = Cross(dir, Y) * size;
            const V bend = p + (dir * .32f + Y * (.37f + .24f * Sample(seed + 77 + j))) * size;
            const V tip = bend + (dir * .43f - Y * (.23f * Sample(seed + 84 + j))) * size;
            mesh.Tri(p - side * .009f, p + side * .009f, bend, stem);
            mesh.Tri(bend - side * .008f, bend + side * .008f, tip, stem);
            const auto leaf = Paint(4, Blend(0x294b1f, 0x85983e, Sample(seed + j + 90)));
            for (int k = 0; k < 5; ++k)
            {
                const V node = k == 0 ? bend + (p - bend) * .26f : bend + (tip - bend) * (.21f * (k - 1));
                const V reach = dir * (.17f * size);
                const V blade = side * (.16f - .024f * k);
                mesh.Tri(node, node + reach * .5f, node + reach + blade, leaf);
                mesh.Tri(node, node + reach * .5f, node + reach - blade, leaf);
            }
        }
    }

    inline void Tuft(const Model& mesh, V p, uint32_t seed, float patch, bool flower)
    {
        const float h = .135f + .15f * Sample(seed + 12) + .061f * patch;
        const float orientation = Sample(seed + 13) * Tau;
        const auto green = Blend(0x78883d, 0xc2bd66, .52f - .43f * patch);
        for (int j = 0; j < 7; ++j)
        {
            const V dir = Radial(orientation + 2.4f * float(j));
            const V stem = p + dir * (.029f + .09f * Sample(seed + 5 + j));
            const V side = Cross(dir, Y) * (.007f + .009f * Sample(seed + 33 + j));
            const float length = h * (.59f + .51f * Sample(seed + 15 + j));
            const V tip = stem + (Y + dir * (.44f + .75f * Sample(seed + 26 + j)) + X * .21f) * length;
            const auto leaf = Paint(4, Blend(0x677a35, green, Sample(seed + 38 + j)));
            if (j == 0)
            {
                const V bend = stem + (Y * .83f + dir * .13f) * length;
                mesh.Quad(stem - side, stem + side, bend + side * .65f, bend - side * .65f, leaf);
                mesh.Tri(bend - side * .65f, bend + side * .65f, tip, Paint(4, green));
            }
            else
                mesh.Tri(stem - side, stem + side, tip, leaf);
        }
        if (!flower)
            return;
        const V end = p + Y * (h + .09f + .18f * Sample(seed + 44)) + Radial(orientation) * .062f;
        mesh.Quad(p - X * .005f, p + X * .005f, end + X * .004f, end - X * .004f, Paint(4, 0x538635));
        const float tint = patch + .31f * Sample(seed + 45);
        const auto petal = Paint(5, tint < -.12f  ? 0xffc434
                                    : tint < .29f ? 0xf6f0df
                                    : tint < .63f ? 0xa088dc
                                                  : 0xfe7552);
        const V up = Unit(Y + Radial(orientation) * (.5f + Sample(seed + 46)));
        const V side = Unit(Cross(up, Y));
        const V forward = Cross(up, side);
        const int petals = tint < .29f ? 7 : 5;
        const float radius = .032f + .032f * Sample(seed + 47);
        for (int j = 0; j < petals; ++j)
        {
            const float a = float(j) * Tau / petals;
            const V dir = side * std::cos(a) + forward * std::sin(a);
            const V width = Cross(dir, up) * (radius * .32f);
            const V mid = end + dir * (radius * .64f);
            mesh.Quad(end, mid + width, end + (dir + up * .21f) * radius, mid - width, petal);
            mesh.Tri(end + up * (radius * .28f), end + dir * (radius * .28f) + width * .58f,
                     end + dir * (radius * .28f) - width * .58f, Paint(5, 0xe49b25));
        }
    }

    // An eight-sided shaft with a single roof plane. Chamfers catch the sky
    // along the corners without paying for a high-resolution cylinder.
    inline void Shaft(const Model& mesh, V base, float w, float d, float height, float inset, float rake, Surface wall,
                      Surface roof)
    {
        const V center = base + Y * height;
        const float a = .5f * w, b = .5f * d;
        V last = X * -a - Z * (b - inset);
        for (V corner :
             {X * (-a + inset) - Z * b, X * (a - inset) - Z * b, X * a - Z * (b - inset), X * a + Z * (b - inset),
              X * (a - inset) + Z * b, X * (-a + inset) + Z * b, X * -a + Z * (b - inset), X * -a - Z * (b - inset)})
        {
            const V p = center + last + Y * (rake * last.x);
            const V q = center + corner + Y * (rake * corner.x);
            mesh.Quad(base + last, p, q, base + corner, wall);
            mesh.Tri(center, q, p, roof);
            last = corner;
        }
    }

    // A short ridge gives a hipped roof. Extending it to the end walls gives
    // a gable with the same fourteen triangles, including the buried walls.
    inline void LowRise(const Model& mesh, V base, float w, float d, float h, Surface wall, uint32_t seed)
    {
        const bool gable = Sample(seed + 41) < .44f;
        const V along = w > d ? X * (.49f * w) : Z * (.49f * d);
        const V across = w > d ? Z * (.37f * d) : X * (-.37f * w);
        const V eaves = base + Y * h;
        const V foundation = base - Y * 10;
        const V ridge = eaves + Y * (std::min(w, d) * (.1f + .13f * Sample(seed + 42)));
        const auto roof = Paint(9, Blend(0x343e49, Sample(seed + 43) < .38f ? 0x9f563a : 0x687878, Sample(seed + 44)));
        for (float s : {-1.f, 1.f})
        {
            const V a = along * s, b = across * s;
            const V end = a * (gable ? 1.f : .56f);
            mesh.Quad(eaves + a + b, eaves - a + b, foundation - a + b, foundation + a + b, wall);
            mesh.Quad(eaves + a - b, eaves + a + b, foundation + a + b, foundation + a - b, wall);
            mesh.Quad(eaves - a + b, eaves + a + b, ridge + end, ridge - end, roof);
            mesh.Tri(eaves + a + b, eaves + a - b, ridge + end, gable ? wall : roof);
        }
    }

    inline void Tower(const Model& mesh, V base, float h, uint32_t seed, int lod)
    {
        const float w = 21 + 20 * Sample(seed + 7), d = 18 + 22 * Sample(seed + 9);
        const int style = int(6 * Sample(seed + 31));
        const float side = Sample(seed + 32) > .5f ? 1.f : -1.f;
        const auto stone = Paint(6, Blend(0x6a584e, 0xe3d6bd, Sample(seed + 10)));
        const auto glass = style == 4 ? Paint(7, Blend(0x493d37, 0xb6a18c, Sample(seed + 18)))
                                      : Paint(7, Blend(style == 2 ? 0x215253 : 0x24384c, 0x91afb8, Sample(seed + 18)));
        const auto metal = Paint(9, Blend(style == 4 ? 0x87442f : 0x3b4951, 0xc2bbaa, Sample(seed + 25)));
        const auto wall = h > 80 || style == 1 || style == 3 ? glass : stone;
        constexpr float floor = 3.6f;
        h = floor * std::round((base.y + h - 32) / floor) + 32 - base.y;
        if (h < 23 || (h < 44 && style == 5))
        {
            LowRise(mesh, base, w, d, h, stone, seed);
            return;
        }
        const bool tall = h > 86;
        const bool sloped = style == 1 || (style == 4 && tall);
        const bool tier = tall && (style == 0 || style == 3 || style == 5);
        const float rise = tier ? floor * std::round(h * (.14f + .13f * Sample(seed + 23)) / floor) : 0;
        if (sloped || style == 2)
        {
            const float cut = std::min(w, d) * (style == 2 ? .28f : .13f);
            const float rake = (tall ? .33f : .13f) + .25f * Sample(seed + 27);
            Shaft(mesh, base - Y * 10, w, d, h + 10, cut, sloped ? side * rake : 0, wall, metal);
        }
        else
            mesh.Box(base + Y * (.5f * (h - 10)), {w, h + 10, d}, wall);

        V roof = base + Y * (h + rise);
        if (tier)
        {
            const float ratio = style == 3 ? .57f : style == 5 ? .89f : .74f;
            roof = roof + (style == 5 ? Z * (side * d * .15f) : X * (side * w * .115f));
            mesh.Box(roof - Y * (.5f * rise), {w * ratio, rise, d * (style == 5 ? .61f : .76f)},
                     style == 0 ? stone : glass);
        }
        if (tall && Sample(seed + 14) > .67f && !sloped)
            mesh.Tube(roof, roof + Y * (h * .17f), 1.13f, .18f, metal, 4, false);
        if (lod >= 7)
            return;

        // Stagger annexes, service cores and elevator overruns along the block.
        if (style == 3 || style == 4)
        {
            const float annex = floor * std::round(h * .57f / floor);
            mesh.Box(base + V{side * w * .43f, (annex - 5) * .5f, d * .08f}, {w * .29f, annex + 5, d * .68f},
                     style == 3 ? stone : glass);
        }
        if (!sloped)
        {
            const float rw = tier ? .54f * w : w, rd = tier ? (style == 5 ? .58f : .72f) * d : d;
            const float lift = floor * (tall ? 1 + int(3 * Sample(seed + 35)) : 1);
            const V core = roof - X * (side * rw * .13f) + Z * (rd * (.3f * Sample(seed + 36) - .15f));
            mesh.Box(core + Y * (.5f * lift), {rw * (.28f + .19f * Sample(seed + 37)), lift, rd * .41f}, metal);
            if (lod <= 5)
            {
                const int fans = 1 + int(3 * Sample(seed + 38));
                for (int i = 0; i < fans; ++i)
                {
                    const V fan = roof + X * (side * rw * .23f) + Z * ((i - .5f * (fans - 1)) * .21f * rd);
                    mesh.Box(fan + Y * .86f, {rw * .17f, 1.72f, rd * .16f}, Paint(9, 0x778184));
                    mesh.Box(fan + Y * 1.76f, {rw * .13f, .08f, rd * .13f}, Paint(9, 0x303641));
                }
            }
        }
        if (lod >= 6)
            return;

        const float podium = floor * (2 + int(3 * Sample(seed + 76)));
        mesh.Box(base + Y * (.5f * podium - 2), {w + 4, podium + 4, d + 3}, tall ? stone : glass);
        mesh.Box(base + Y * podium, {w + 5, .67f, d + 4}, metal);
        if (tall && style != 2)
        {
            for (float s : {-1.f, 1.f})
            {
                const float column = h - (sloped ? w * .3f : 0.f);
                mesh.Box(base + V{s * w * .32f, column * .5f, -d * .5f}, {1.25f, column, 1.35f}, metal);
            }
        }
        if (style == 0 || style == 5)
            for (float level = floor * 6; level < h; level += floor * 6)
                mesh.Box(base + Y * level, {w + .78f, .81f, d + .78f}, metal);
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
            // Only the level centre carries raised kerbs, lamps and cars.
            // Beyond it StreetDetail follows the rendered terrain triangles.
            for (int i = 2; i < 56; ++i)
            {
                const float b = -3925 + 50.f * i;
                if (!Owns(0, b))
                    continue;
                const V p = {float(-x), 32.16f, b - z};
                mesh.Box(p - Y * .08f, {48, .40f, 50}, asphalt);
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
        void Village(const Model& mesh, float side)
        {
            const float r = LoopRadius(side), center = -2500 + side * 1490;
            if (z > center + r + 40 || z + width < center - r - 40 || x > 500 || x + width < -400)
                return;
            const int lots = side > 0 ? 16 : 22;
            for (int i = 2; i < lots - 1; ++i)
                for (int row : {-1, 1})
                {
                    const auto seed = Cell(i * int(side), row) ^ 0xc51079u;
                    if (Sample(seed) < .24f)
                        continue;
                    const float phase = (i + .36f + .28f * Sample(seed + 1)) * (.5f * Tau / lots);
                    const V radial = Radial(phase) * side;
                    const float setback = r + row * (18 + 7 * Sample(seed + 2));
                    const float a = -side * r + radial.x * setback, b = center + radial.z * setback;
                    if (!Owns(a, b))
                        continue;
                    const float h = Root(a, b);
                    if (h < 12 || h > 68)
                        continue;
                    const Frame lot{{a - x, h, b - z}, Cross(Y, radial), Y, radial};
                    const auto plaster = Paint(6, Blend(0x8e7564, 0xefe4ca, Sample(seed + 3)));
                    LowRise({mesh.out, lot}, {}, 12 + 6 * Sample(seed + 4), 10 + 4 * Sample(seed + 5),
                            5 + 4 * Sample(seed + 6), plaster, seed);
                    ++buildings;
                }
        }

        void Port(const Model& mesh)
        {
            if (lod > 9 || x > 1300 || x + width < -1700 || z > -780 || z + width < -4260)
                return;
            Boulevard(mesh);
            Village(mesh, 1);
            Village(mesh, -1);
            const int stride = 59;
            for (int i = -25; i <= 17; ++i)
                for (int j = -68; j <= -17; ++j)
                {
                    const uint32_t seed = Cell(i, j);
                    const float a = float(i * stride) + 6 * Sample(seed), b = float(j * stride) + 6 * Sample(seed + 1);
                    if (!Owns(a, b) || i == 0 || Sample(seed) < .18f)
                        continue;
                    const float side = b > -2500 ? 1.f : -1.f;
                    if (std::abs(b + 2500) > 1445 && a * side > -2 * LoopRadius(side) - 32 && a * side < 75)
                        continue;
                    const float h = Root(a, b);
                    if (h < 13 || h > 65)
                        continue;
                    // Vary the fringe by neighbourhood, independent of page size.
                    const float district = Ramp(0, 420, CityEdge(a, b));
                    if (district == 0 || Sample(seed + 22) < std::lerp(.9f, .21f, district))
                        continue;
                    const float core = std::max(Hill(a + 390, b + 2220, 730, 865), Hill(a - 382, b + 1850, 475, 590));
                    const float floors = Sample(seed + 5);
                    const float high = std::lerp(13 + 8 * floors, 20 + 51 * floors, district) +
                                       core * core * (29 + 154 * Sample(seed + 13));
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
            // A coarse tile selects an actual descendant of each group of trees.
            // Every step is aligned to a power-of-two page boundary, even west
            // of the origin. Descend only one path, not all the discarded cells.
            const int step = lod >= 6 ? 32 : lod == 5 ? 16 : 8;
            const int stride = lod == 7 ? 64 : step;
            for (int i = x; i < x + width; i += stride)
                for (int j = z; j < z + width; j += step)
                {
                    int u = i, v = j;
                    if (stride > step && Sample(Cell(i, j) + 79) > .5f)
                        u += step;
                    for (int size = step; size > 8; size /= 2)
                    {
                        const auto choice = Cell(u, v) ^ uint32_t(size);
                        if (Sample(choice + 91) > .5f)
                            u += size / 2;
                        if (Sample(choice + 92) > .5f)
                            v += size / 2;
                    }
                    const uint32_t seed = Cell(u / 8, v / 8) ^ 0x24a691u;
                    const float a = u + .88f + 6.24f * Sample(seed + 2);
                    const float b = v + .88f + 6.24f * Sample(seed + 3);
                    if (std::abs(a) < 5.7f || (b > 0 && b < 52 && std::abs(a) < 11) || PortClearing(a, b))
                        continue;
                    const float y = Root(a, b);
                    if (y < 3 || y > 1150)
                        continue;
                    const float grove = Noise(a / 86, b / 107) + .31f * Noise(a / 25, b / 31);
                    if (grove + Sample(seed + 23) < .32f)
                        continue;
                    const float height = (7 + 14 * Sample(seed + 4) + 2 * grove) * (1 - .44f * Ramp(650, 1150, y));
                    const bool trail = std::abs(a) < 72 && b >= -104 && b < 40;
                    Pine(mesh, {a - x, y - .27f, b - z}, height, seed, lod, trail ? PineSite::Grove : PineSite::Forest);
                    ++trees;
                }
            // Individual close-up specimens framing both sides of the bay.
            for (const V p : {V{-4.5f, 11, 2}, V{5.3f, 17, 5}, V{-5.1f, 16, 10}, V{4.5f, 12, 14}, V{-7.1f, 21, 19},
                              V{6.3f, 15, 24}, V{5.2f, 14, -8}, V{-5.1f, 12, -12}})
                if (Owns(p.x, p.z))
                {
                    Pine(mesh, {p.x - x, Root(p.x, p.z) - .25f, p.z - z}, p.y, Cell(int(p.x), int(p.z)), lod,
                         PineSite::Landmark);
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
                        if (y > .6f && Path(a, b) > 1.72f && Sample(seed + 18) > threshold && !PortClearing(a, b))
                        {
                            const float size = Sample(seed + 19);
                            const float radius = .25f + 1.05f * size * size;
                            Boulder(mesh.out, {a - x, y - .045f, b - z}, radius, seed, lod <= 1);
                            if (radius > .67f)
                            {
                                const V offset = Radial(Tau * Sample(seed + 20)) * radius;
                                const float u = a + offset.x, v = b + offset.z;
                                if (Owns(u, v) && Path(u, v) > 1.15f)
                                    Boulder(mesh.out, {u - x, Root(u, v) - .04f, v - z}, radius * .41f, seed + 617);
                            }
                        }
                    });
            if (lod > 1)
                return;
            Scatter(1, 0x67391u,
                    [&](float a, float b, uint32_t seed)
                    {
                        const float h = Root(a, b);
                        if (h < 1.6f || h > 1150 || PortClearing(a, b))
                            return;
                        const float patch = Noise(a * .44f, b * .52f);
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
                            if (k == 0 && path > 1.2f && Sample(n + 80) < .026f + .064f * patch)
                                Fern(mesh, p, n);
                            const bool flower = k < 5 && Sample(n + 7) < (.12f + .085f * patch);
                            Tuft(mesh, p, n, patch, flower);
                            if (flower)
                                ++flowers;
                        }
                    });
        }
    };
} // namespace Genesis::Alpine
