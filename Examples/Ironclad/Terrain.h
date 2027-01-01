#pragma once
#include "Kit.h"
#include "Mech.h"
#include "Foundry.h"

namespace Ironclad
{
    constexpr size_t MaxVertices = 1900000;
    using FloorField = std::array<DirectX::XMFLOAT4, 101 * 181>;

    // Each stamp displaces the maintenance lane's compacted grit. The edge buckles upwards.
    inline float Dent(float x, float z, float time)
    {
        using namespace Alpine;
        // Adjacent landings overlap in Z, but the two tracks are disjoint in X.
        const int side = x < 0 ? 1 : 0;
        const float local = z + 9.f - 3.f * side - .2f;
        const int stride = std::clamp(int(std::floor((local + 3.f) / 6.f)), 0, 3);
        const int step = 2 * stride + side;
        float u = std::abs(std::abs(x) - 1.65f);
        float v = std::abs(local - 6.f * stride);
        // Include one grid interpolation margin around the nine pads of Boot().
        float edge = std::max(u - 1.16f, v - 1.62f);
        float mark = -.25f * Ease(1 - edge * 4.5f) + .092f * Ease(1 - std::abs(edge - .28f) * 6);
        return mark * Ease((time - 9.94f - 2 * step) * 6);
    }
    inline void CheckTracks()
    {
        for (int k = 0; k < 8; ++k)
        {
            float x = k % 2 ? -1.65f : 1.65f, z = -9.f + k * 3.f, t = 10.f + 2 * k;
            for (float dx : {-1.15f, 1.15f})
                for (float dz : {-1.4f, 1.8f})
                    if (std::abs(Dent(x + dx, z + dz, t + .2f) + .25f) > .0001f)
                        throw std::runtime_error("Tread at edge of contact patch");
            if (Dent(x, z, t - .1f) != 0 || Dent(x, z, t + .2f) > -.24f ||
                Dent(x, z, 48) != Dent(x, z, t + .2f) || Dent(-x, z, 48) != 0)
                throw std::runtime_error("Invalid foot contact");
        }
        std::cout << "Eight persistent alternating contacts verified\n";
    }
    inline void Deck(Mesh& m, FloorField& field, float t)
    {
        using namespace Alpine;
        Model deck{m, {}};
        constexpr Surface grit{Masonry, 0x686463};
        for (int j = 0; j <= 180; j++)
            for (int i = 0; i <= 100; i++)
            {
                float x = (i - 50) * .2f, z = (j - 90) * .2f;
                float y = Dent(x, z, t);
                int p = j * 101 + i;
                field[p] = {y, std::abs(y), x, z};
                if (i && j)
                    deck.Quad({x, y, z}, {x, field[p-101].x, z-.2f},
                              {x-.2f, field[p-102].x, z-.2f}, {x-.2f, field[p-1].x, z}, grit);
            }
        for (float sign : {-1.f, 1.f})
        {
            deck.Box({16.5f * sign, -.25f, 0}, {13, .5f, 36}, grit);
            deck.Box({0, -.25f, 35.5f * sign}, {46, .5f, 35}, grit);
        }
    }
    inline void Fragments(Mesh& m, float t, unsigned flags)
    {
        using namespace Alpine;
        Model world{m, {}};
        for (int i = 0; i < 1750; ++i)
        {
            unsigned n = 21 * i + 19;
            int k = i < 280 ? 0 : i < 540 ? 1 : i < 780 ? 2 : 3;
            constexpr float hits[] = {26, 31, 36, 39};
            V origin = k == 0 ? V{3.6f,10.9f,11.8f} : V{0,10,12.85f};
            float age = t - hits[k] - Sample(n) * (k == 3 ? .45f : .17f);
            float life = .35f + Sample(n+1) * (k == 3 ? 3.7f : 1.95f);
            bool active = age >= 0 && age < life && !(flags & 41);
            float q = active ? age : 0;
            float theta = Tau * Sample(n+2);
            V speed = Radial(theta) * ((2 + 13 * Sample(n+3)) * (k == 3 ? 1.f : .64f))
                      + Y * (-4 + 15 * Sample(n+4)) + Z * 3;
            V center = origin + speed * q - Y * (4.905f * q * q);
            if (center.y < .15f)
                center.y = .15f + .24f * std::abs(center.y - .15f);
            if (!active) center.y = -80;
            if (i % 9)
            {
                V tail = Unit(speed - Y * (9.81f * q)) * (.04f + .42f * Sample(n+5));
                world.Beam(center, center + tail, .019f, .019f, {Lamp, q > life*.6f ? 0xf44907u : 0xffaf36u});
            }
            else
            {
                V dir = Radial(theta + q * 6);
                world.Beam(center, center + dir * (.18f + .46f * Sample(n+7)), .122f, .061f, Gunmetal);
            }
        }
    }
    inline void BuildMoving(Mesh& m, FloorField& field, float t, unsigned flags)
    {
        m.clear();
        m.reserve(MaxVertices);
        BuildMech(m, t, flags);
        size_t start = m.size();
        BuildFoundry(m, t, flags);
        if (flags & 16)
            for (size_t i = start; i < m.size(); i++) m[i].p.y -= 100;
        Deck(m, field, flags & 5 ? 0 : t);
        Fragments(m, t, flags);
    }
}
