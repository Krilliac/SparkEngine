/**
 * @file Rock.h
 * @brief Closed granite outcrops and scree for the Inferno grove. Included inside Grove.
 */
#pragma once

// Valley.h splits each metre of ground along the (0,0) to (1,1) diagonal.
// Seat even the smallest chips on those triangles instead of the analytic hill.
inline float RockSeat(float x, float z)
{
    const float a = std::floor(x), b = std::floor(z);
    const float u = x - a, v = z - b;
    const float corner = u > v ? Ground(a + 1, b) : Ground(a, b + 1);
    return Ground(a, b) * (1 - std::max(u, v)) + corner * std::abs(u - v) + Ground(a + 1, b + 1) * std::min(u, v);
}

template <unsigned Sides, unsigned Rings>
inline void Boulder(const Model& m, V p, float radius, unsigned seed, uint32_t stone)
{
    p.y = RockSeat(p.x, p.z);
    const float height = radius * (.53f + .55f * Sample(seed + 4));
    const float width = radius * (.63f + .28f * Sample(seed + 6));
    const V u = Radial(Tau * Sample(seed + 7)), v = Cross(u, Y);
    const float block = .24f + .53f * Sample(seed + 8);
    const float split = .59f + .37f * Sample(seed + 9);
    const float slope = .42f * Sample(seed + 10) - .21f;
    const float crown = .79f + .23f * Sample(seed + 11);

    // Intersect radial samples of a rounded block with oblique fracture planes.
    // Vary the overhang and erode a narrow seam through one shoulder.
    auto carve = [&](V d, float weathering)
    {
        const V square{d.x * d.x, d.y * d.y, d.z * d.z};
        const float box = std::sqrt(std::sqrt(square.x * square.x + square.y * square.y + square.z * square.z));
        float inv = std::lerp(1.f, box, block);
        inv = std::max(inv, (d.x + .38f * d.y - .14f * d.z) / split);
        inv = std::max(inv, (.73f * d.z - .64f * d.x + .27f * d.y) / .79f);
        inv = std::max(inv, (d.y + slope * d.z - .12f * d.x) / crown);
        const float seam = Ease(1 - 6 * std::abs(d.y + .33f * d.x - .19f * d.z - .42f));
        const V q = d * ((weathering - .105f * seam) / inv);
        const V point = p + u * ((q.x + slope * q.y) * radius) + v * (q.z * width) + Y * ((.14f + .86f * q.y) * height);
        return m.frame.Map(point);
    };

    constexpr unsigned bottom = Sides * Rings, top = bottom + 1;
    std::array<V, top + 1> positions{}, normals{};
    positions[bottom] = carve(Y * -1, 1);
    positions[top] = carve(Y, 1);
    for (unsigned row = 0; row < Rings; ++row)
    {
        // Spend the tessellation above the soil line, with staggered courses.
        const float latitude = -.44f + (.25f * Tau + .44f) * float(row) / float(Rings);
        const float y = std::sin(latitude), r = std::cos(latitude);
        for (unsigned j = 0; j < Sides; ++j)
        {
            const unsigned index = row * Sides + j;
            const float phase = float(j) + .33f * (row & 1) + .18f * Sample(seed + 19 + j);
            const V direction = Radial(Tau * phase / float(Sides)) * r + Y * y;
            const float weathering = .93f + .08f * Sample(seed + 41 + j) + .06f * Sample(seed + 59 + index);
            positions[index] = carve(direction, weathering);
        }
    }

    // Accumulate area-weighted normals before expanding the shared vertices
    // into the DXR triangle stream. The rain pass still sees the actual facets.
    std::array<std::array<unsigned, 3>, 2 * Sides * Rings> faces;
    unsigned count = 0;
    auto face = [&](unsigned a, unsigned b, unsigned c)
    {
        faces[count++] = {a, b, c};
        const V n = Cross(positions[b] - positions[a], positions[c] - positions[a]);
        normals[a] = normals[a] + n;
        normals[b] = normals[b] + n;
        normals[c] = normals[c] + n;
    };
    for (unsigned j = 0; j < Sides; ++j)
    {
        unsigned a = j, b = (j + 1) % Sides;
        face(bottom, a, b);
        for (unsigned row = 1; row < Rings; ++row)
        {
            face(a, a + Sides, b + Sides);
            face(b + Sides, b, a);
            a += Sides;
            b += Sides;
        }
        face(top, b, a);
    }
    for (V& n : normals)
        n = Unit(n);
    for (const auto& triangle : faces)
        for (unsigned i : triangle)
            m.out.push_back({positions[i], Masonry, normals[i], stone});
}

// Each of the 92 sites emits exactly 6 * (105 + 40 + 24 + 10 + 10) vertices.
// Retain the three original centres, with two fresh chips at the perimeter.
inline void Talus(const Model& m, unsigned k, float t)
{
    const float x = Sample(k) * 65 - 23, z = Sample(k + 1) * 20 - 10;
    const float scale = .14f + .92f * Sample(k + 2) * Sample(k + 2);
    const float burn = Fire(x, z, t).y;
    const V centre{x, 0, z};
    auto tint = [&](unsigned seed)
    {
        const uint32_t granite = Blend(0x777983, 0xb6ada0, Sample(seed + 5));
        return Blend(granite, 0x544e4c, .19f * burn);
    };
    auto offset = [&](unsigned seed, float distance)
    {
        return centre + Radial(Tau * Sample(seed + 3)) * (scale * distance);
    };
    Boulder<15, 7>(m, centre, scale, k, tint(k));
    Boulder<10, 4>(m, offset(k + 31, .88f), .5f * scale, k + 31, tint(k + 31));
    Boulder<8, 3>(m, offset(k + 62, 1.76f), scale / 3, k + 62, tint(k + 62));
    for (unsigned seed : {k + 77, k + 91})
    {
        const float chip = .027f + scale * (.064f + .086f * Sample(seed));
        Boulder<5, 2>(m, offset(seed, 1.08f + .31f * Sample(seed + 1)), chip, seed, tint(k));
    }
}
