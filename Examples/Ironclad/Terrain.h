#pragma once
#include "Kit.h"
#include "Thermal.h"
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
    // Solve first contact with the floor, then carry horizontal momentum through
    // two inelastic rebounds. Keep cold spall where it finally comes to rest.
    inline Alpine::V Flight(Alpine::V start, Alpine::V velocity, float t, float radius)
    {
        using namespace Alpine;
        for (int i = 0; i < 3; ++i)
        {
            float impact = (velocity.y + std::sqrt(velocity.y*velocity.y +
                                19.62f*std::max(0.f, start.y-radius))) / 9.81f;
            float dt = std::min(t, impact);
            start = start + velocity * dt - Y * (4.905f * dt * dt);
            if (t <= impact)
                break;
            t -= dt;
            start.y = radius;
            velocity.y = .27f * (9.81f * impact - velocity.y);
            velocity.x *= .48f;
            velocity.z *= .48f;
        }
        return start;
    }

    inline void Fragments(Mesh& m, float t, unsigned flags)
    {
        using namespace Alpine;
        Model world{m, {}};
        constexpr Finish molten = static_cast<Finish>(21);
        // Sample emission at birth so seeks and arbitrary render order agree.
        for (int i = 0; i < 2150; ++i)
        {
            unsigned n = 21 * i + 19;
            int k = i < 280 ? 0 : i < 540 ? 1 : i < 780 ? 2 : 3;
            constexpr float hits[] = {26, 31, 36, 39};
            V origin = k == 0 ? V{3.6f,10.9f,11.88f} : k == 1 ? V{.48f,10.36f,12.87f} : V{0,10,12.4f};
            bool liquid = i >= 1750;
            bool shard = i % 9 == 0 && !liquid;
            float birth = liquid ? 35.f + Sample(n) * 4.07f :
                          hits[k] + (k == 3 ? .32f * Sample(n) : .46f * Sample(n) - (shard ? 0.f : .31f));
            auto state = Reactor(birth, flags);
            bool active = t >= birth && !(flags & 41);
            float q = active ? t - birth : 0;
            float theta = Tau * Sample(n+2);
            float scale = k == 3 ? std::sqrt(state.pressure) : .51f;
            V speed = (Radial(theta) * (2 + 11 * Sample(n+3)) +
                       Y * (-4 + 15 * Sample(n+4)) + Z * 4) * scale;
            float r = .015f + .036f * Sample(n+6);
            if (liquid)
            {
                origin = origin + V{.93f * std::cos(theta), .93f * std::sin(theta), .23f};
                speed = Radial(theta) * (.25f + state.melt * 4) + Z * (1.2f + Sample(n+9));
                r *= .37f + state.melt * 4.8f;
                active = active && state.melt > .002f;
            }
            float life = .21f + Sample(n+1) * (k == 3 ? 2.65f : 1.19f);
            if (!shard && !liquid && q > life) active = false;
            float height = shard ? .078f : r;
            V center = Flight(origin, speed, q, height);
            if (!active || std::abs(center.x)>21 || center.z>51 || center.z< -31) center.y = -80;
            if (liquid)
            {
                float cool = std::exp(-q * .82f);
                float stretch = center.y <= r + .01f ? 2.6f : 1.f;
                Surface metal = cool > .09f ? Surface{molten, cool > .49f ? 0xffac38u : 0xcb370bu} : Gunmetal;
                world.Tube(center - Y * r, center + Y * (r * 2 / stretch), r * stretch, .64f * r * stretch, metal, 6);
            }
            else if (shard)
            {
                V dir = Radial(theta + std::min(q, 1.65f) * 6);
                world.Beam(center, center + dir * (.18f + .46f * Sample(n+7)), .122f, .061f, Gunmetal);
            }
            else
            {
                V trail = center - Flight(origin, speed, std::max(0.f, q - .018f), r);
                if (std::abs(trail.x)+std::abs(trail.y)+std::abs(trail.z) < .01f || center.y < 0)
                    trail = Y * .024f;
                world.Beam(center, center - trail, .018f, .018f, {Lamp, q > life*.6f ? 0xe54209u : 0xffc258u});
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
