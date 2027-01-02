#pragma once

#include "Volume.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <stdexcept>
#include <vector>

namespace Tempest
{
    // One playback thread owns the pool. Copying a checkpoint also copies the
    // sampler state. The fixed budget bounds memory and avoids tick allocations.
    struct Spray
    {
        void Reset() noexcept
        {
            m_live = 0;
            m_seed = Seed;
        }

        // Called once after each volume tick, in the ship's translating frame.
        void Step(Volume& water, const Dynamics& d, float sea, float wind, float time) noexcept
        {
            const Volume::Bodies bodies(d, time);
            const float air = wind * Dynamics::Air(time);
            int kept = 0;
            for (int n = 0; n < m_live; ++n)
            {
                Drop p = m_pool[n];
                if (Fly(p, water, bodies, air, -6.f * sea))
                    m_pool[kept++] = p;
            }
            m_live = kept;

            const auto pose = d.Sample(time);
            const float age = time - pose[8];
            const float impact = pose[8] >= 0 && age >= 0 ? pose[11] * std::max(0.f, 1 - age / .32f) : 0.f;
            const Volume::Bodies previous(d, time - Dt);
            // Rotate the first slice so budget saturation cannot favour the stern.
            const int start = int(Random() * (Volume::Z - 2));
            for (int slice = 0; slice < Volume::Z - 2 && m_live < Capacity; ++slice)
            {
                const int k = 1 + (start + slice) % (Volume::Z - 2);
                for (int j = 1; j < Volume::Y - 1; ++j)
                    for (int i = 1; i < Volume::X - 1; ++i)
                    {
                        const int index = Volume::Index(i, j, k);
                        auto& cell = water.cells[index];
                        if (cell.fill < .06f || water.cells[index + Volume::X].fill >= .06f)
                            continue;

                        const float x = 2.f * i - 47, y = 2.f * (j + cell.fill) - 20, z = 2.f * k - 87;
                        const float clearance = bodies.Hull(x, y, z);
                        if (clearance < 0 || bodies.Cargo(x, y, z) < 0)
                            continue;

                        // A rising free face or fast sheet spilling into air.
                        // Suppress uniform translation, including the mean current.
                        constexpr int row = Volume::X * Volume::Y;
                        const float low = std::min({water.cells[index - 1].fill, water.cells[index + 1].fill,
                                                    water.cells[index - row].fill, water.cells[index + row].fill});
                        const float edge = std::max(0.f, cell.fill - low);
                        const float speed = std::sqrt(cell.vx * cell.vx + cell.vz * cell.vz);
                        const float breaking =
                            std::max(0.f, cell.vy - 4) * (.35f + .65f * edge) + .45f * edge * std::max(0.f, speed - 8);
                        float slam = 0;
                        if (clearance < 2.5f)
                        {
                            const float approach =
                                (previous.Hull(x - cell.vx * Dt, y - cell.vy * Dt, z - cell.vz * Dt) - clearance) / Dt;
                            const float rail = std::max(0.f, 1 - std::abs(bodies.DeckY(x, y, z)) / 2.5f);
                            slam = (1 - clearance / 2.5f) *
                                   (std::max(0.f, approach - 1.f) + .6f * rail * std::max(0.f, speed - 2.f));
                        }

                        // Only the first wet probe's measured entry drives the
                        // radial crown. An empty voxel can never emit spray.
                        const float dx = x - pose[9], dz = z - pose[10], dy = y - d.ImpactSurface();
                        const float distance2 = dx * dx + dz * dz + dy * dy;
                        const float crown = impact * std::max(0.f, 1 - distance2 / 49);
                        const float event = breaking + slam;
                        const float rate = std::min(.48f, .003f * event * event) + .18f * crown;
                        if (rate > 0)
                            Emit(cell, bodies, x, y, z, dx, dz, event, crown, rate);
                    }
            }
        }

        // Cloud-in-cell deposition. For spherical drops with extinction efficiency
        // ~2 the cross-section per liquid volume is 3/(2r). Store 1-transmittance
        // over two metres, combining optical depths before applying Beer-Lambert.
        void Raster(float* density) const noexcept
        {
            std::fill_n(density, Volume::Count, 0.f);
            for (int n = 0; n < m_live; ++n)
            {
                const Drop& p = m_pool[n];
                const float u = (p.x + 47) * .5f, v = (p.y + 19) * .5f, w = (p.z + 87) * .5f;
                const int i = int(std::floor(u)), j = int(std::floor(v)), k = int(std::floor(w));
                const float depth = 3 * p.fill / p.radius;
                for (int c = k; c <= k + 1; ++c)
                    for (int b = j; b <= j + 1; ++b)
                        for (int a = i; a <= i + 1; ++a)
                        {
                            if (a < 0 || b < 0 || c < 0 || a >= Volume::X || b >= Volume::Y || c >= Volume::Z)
                                continue;
                            density[Volume::Index(a, b, c)] +=
                                depth * (1 - std::abs(u - a)) * (1 - std::abs(v - b)) * (1 - std::abs(w - c));
                        }
            }
            for (int i = 0; i < Volume::Count; ++i)
                if (density[i] > 0)
                    density[i] = 1 - std::exp(-density[i]);
        }

      private:
        friend void CheckSpray();
        static constexpr int Capacity = 12288;
        static constexpr float Dt = 1.f / Fluid::Hz;
        static constexpr std::uint32_t Seed = 0xa3b9c07du;

        // Each particle carries a parcel of equal-radius droplets. Fill is the
        // parcel's liquid volume / 8 m^3, in the same units as Volume::Cell.
        struct Drop
        {
            float x, y, z, vx, vy, vz, radius, fill;
        };
        std::vector<Drop> m_pool = std::vector<Drop>(Capacity);
        int m_live{};
        std::uint32_t m_seed = Seed;

        float Random() noexcept
        {
            m_seed ^= m_seed << 13;
            m_seed ^= m_seed >> 17;
            m_seed ^= m_seed << 5;
            return float(m_seed >> 8) / 16777216.f;
        }

        static bool Solid(const Volume::Bodies& bodies, float x, float y, float z) noexcept
        {
            return bodies.Hull(x, y, z) <= 0 || bodies.Cargo(x, y, z) <= 0;
        }

        void Emit(Volume::Cell& cell, const Volume::Bodies& bodies, float x, float y, float z, float dx, float dz,
                  float event, float crown, float rate) noexcept
        {
            const int count = int(rate + Random());
            const float kick = std::min(22.f, .6f * event + crown);
            const float radial = .55f * crown / std::sqrt(1 + dx * dx + dz * dz);
            for (int n = 0; n < count && m_live < Capacity; ++n)
            {
                Drop p{};
                p.x = x + 1.9f * (Random() - .5f);
                p.z = z + 1.9f * (Random() - .5f);
                p.y = y + .06f;
                if (Solid(bodies, p.x, p.y, p.z))
                    continue;
                const float size = Random();
                p.radius = .00009f + .0024f * size * size;
                p.fill = p.radius * std::min(.22f, .025f + .008f * kick);
                p.vx = cell.vx + radial * dx + kick * .75f * (Random() - .5f);
                p.vy = std::max(0.f, cell.vy) + kick * (.35f + .6f * Random());
                p.vz = cell.vz + radial * dz + kick * .75f * (Random() - .5f);
                m_pool[m_live++] = p;

                // Subtract parcel momentum, including the recoil from ejection.
                cell.fill -= p.fill;
                const float ratio = p.fill / cell.fill;
                cell.vx += ratio * (cell.vx - p.vx);
                cell.vy += ratio * (cell.vy - p.vy);
                cell.vz += ratio * (cell.vz - p.vz);
            }
        }

        static void Deposit(Volume& water, const Volume::Bodies& bodies, int i, int j, int k, Drop p) noexcept
        {
            // At the cut cells of a sloped side, find the nearest free
            // neighbour. Never lift a side splash through the hull to the deck.
            const auto blocked = [&](int a, int b, int c)
            { return Solid(bodies, 2.f * a - 47, 2.f * b - 19, 2.f * c - 87); };
            if (blocked(i, j, k))
            {
                float best = 1e6f;
                const int x = i, y = j, z = k;
                for (int c = std::max(0, z - 1); c <= std::min(Volume::Z - 1, z + 1); ++c)
                    for (int b = std::max(0, y - 1); b <= std::min(Volume::Y - 1, y + 1); ++b)
                        for (int a = std::max(0, x - 1); a <= std::min(Volume::X - 1, x + 1); ++a)
                        {
                            const float dx = 2.f * a - 47 - p.x, dy = 2.f * b - 19 - p.y, dz = 2.f * c - 87 - p.z;
                            const float r2 = dx * dx + dy * dy + dz * dz;
                            if (r2 < best && !blocked(a, b, c))
                            {
                                best = r2;
                                i = a;
                                j = b;
                                k = c;
                            }
                        }
            }
            int last = j;
            for (; j < Volume::Y && p.fill > 0 && !blocked(i, j, k); ++j)
            {
                last = j;
                auto& cell = water.cells[Volume::Index(i, j, k)];
                const float added = std::min(p.fill, 1 - cell.fill);
                if (added <= 0)
                    continue;
                p.fill -= added;
                cell.fill += added;
                const float blend = added / cell.fill;
                cell.vx += blend * (p.vx - cell.vx);
                cell.vy += blend * (p.vy - cell.vy);
                cell.vz += blend * (p.vz - cell.vz);
            }
            // Route returns trapped below steel through the next lateral relief pass.
            if (p.fill > 0.f && j < Volume::Y)
                water.Retain(Volume::Index(i, last, k), {p.fill, p.vx, p.vy, p.vz}, p.fill);
        }

        static bool Fly(Drop& p, Volume& water, const Volume::Bodies& bodies, float airX, float airZ) noexcept
        {
            // Resolve crossings at sub-voxel intervals even during the squall.
            const float speed = std::max({std::abs(p.vx), std::abs(p.vy), std::abs(p.vz), std::abs(airX)});
            const int steps = 1 + int(Dt * speed);
            const float dt = Dt / steps;
            for (int n = 0; n < steps; ++n)
            {
                // Symmetric gravity kicks around an exact quadratic drag velocity
                // update in air space. k = 3 Cd rho_air / (8 rho_water r).
                const float u = p.vx - airX, v = p.vy - .5f * dt * 9.81f, w = p.vz - airZ;
                const float kDrag = 3 * .47f * 1.225f / (8 * 1025.f * p.radius);
                const float drag = 1 / (1 + dt * kDrag * std::sqrt(u * u + v * v + w * w));
                p.x += dt * (airX + .5f * u * (1 + drag));
                p.y += dt * (.5f * v * (1 + drag));
                p.z += dt * (airZ + .5f * w * (1 + drag));
                p.vx = airX + u * drag;
                p.vy = v * drag - .5f * dt * 9.81f;
                p.vz = airZ + w * drag;
                if (p.x < -48 || p.x >= 48 || p.y < -20 || p.y >= 44 || p.z < -88 || p.z >= 88)
                    return false; // open boundaries
                const int i = 24 + int(std::floor(p.x * .5f)), j = 10 + int(std::floor(p.y * .5f)),
                          k = 44 + int(std::floor(p.z * .5f));
                const float fill = water.cells[Volume::Index(i, j, k)].fill;
                if (Solid(bodies, p.x, p.y, p.z))
                    p.vx = p.vy = p.vz = 0;
                else if (fill <= 0 || p.y > 2.f * (j + fill) - 20)
                    continue;
                Deposit(water, bodies, i, j, k, p);
                return false;
            }
            return true;
        }
    };

    inline void CheckSpray()
    {
        const auto require = [](bool ok, const char* why)
        {
            if (!ok)
                throw std::runtime_error(why);
        };
        const Dynamics d;
        Volume water;
        water.cells.assign(Volume::Count, Volume::Cell{});
        Spray spray;
        constexpr float dt = Spray::Dt;
        constexpr int source = Volume::Index(8, 9, 9); // (-31, -1, -69)
        constexpr Spray::Drop drop{-31, 10, -69, 0, 0, 0, .002f, .0001f};
        spray.m_pool[0] = drop;
        spray.m_live = 1;
        spray.Step(water, d, 0, 0, dt);
        const auto& falling = spray.m_pool[0];
        require(spray.m_live == 1 && std::abs(falling.vy + 9.81f * dt) < .001f &&
                    std::abs(falling.y - (10 - 4.905f * dt * dt)) < .00001f,
                "spray gravity or trajectory mismatch");

        spray.m_live = 2;
        spray.m_pool[0] = spray.m_pool[1] = drop;
        spray.m_pool[1].radius = .0001f;
        spray.Step(water, d, 0, 1, dt);
        require(spray.m_live == 2 && spray.m_pool[0].vx > 0 && spray.m_pool[0].vx < spray.m_pool[1].vx &&
                    spray.m_pool[1].vx < Dynamics::Air(dt),
                "spray size-dependent drag mismatch");

        auto& cell = water.cells[source];
        std::vector<float> first(Volume::Count, -1.f), repeat(Volume::Count, -1.f);
        for (auto* field : {&first, &repeat})
        {
            spray.Reset();
            cell = {.5f, 2, 32, -3};
            for (int t = 1; t <= 16 && !spray.m_live; ++t)
                spray.Step(water, d, 0, 0, t * dt);
            require(spray.m_live == 1, "isolated upward jet emitted no spray");
            const auto& p = spray.m_pool[0];
            require(cell.fill < .5f && std::abs(cell.fill + p.fill - .5f) < 1e-6f &&
                        std::abs(cell.fill * cell.vy + p.fill * p.vy - 16) < 1e-5f,
                    "spray emission lost mass or momentum");
            spray.Raster(field->data());
            require((*field)[source] > 0 && (*field)[source + Volume::X] > 0 &&
                        std::all_of(field->begin(), field->end(), [](float f) { return f >= 0 && f <= 1; }),
                    "invalid or missing negative-coordinate spray splat");
        }
        require(first == repeat, "spray reset changed the trajectory");
        spray.m_pool[0] = {-31, -.99f, -69, 0, -6, 0, .002f, .0001f};
        cell = {.5f, 0, 0, 0};
        spray.Step(water, d, 0, 0, dt);
        require(spray.m_live == 0 && std::abs(cell.fill - .5001f) < 1e-6f && cell.vy < 0,
                "spray failed to return water and downward impulse");
        spray.Raster(first.data());
        require(std::all_of(first.begin(), first.end(), [](float f) { return f == 0; }), "stale spray raster");

        {
            // A full voxel directly below the starboard bridge wing.
            Volume pocket;
            const Volume::Bodies rest(d, 0.f);
            constexpr int n = Volume::Index(29, 19, 16);
            pocket.cells[n].fill = 1.f;
            pocket.m_wall[n - 1] = pocket.m_wall[n + Volume::X] = 1;
            Spray::Deposit(pocket, rest, 29, 19, 16, {11, 19, -55, 1, -2, 3, .002f, .0001f});
            require(pocket.m_hasTrapped && pocket.m_trapped[n].fill == .0001f &&
                        pocket.m_trapped[n].vy == -.0002f, "spray vanished below the bridge wing");
            pocket.Relieve();
            require(!pocket.m_hasTrapped && pocket.cells[n + 1].fill == .0001f &&
                        pocket.cells[n + 1].vy == -2.f, "spray return did not reach the lateral outlet");
        }

        // Below the open-water threshold, incoming sheets still break at the rails.
        cell = {};
        for (int k = 23; k <= 64; ++k)
        {
            water.cells[Volume::Index(16, 13, k)] = {.55f, 7, 0, 0};
            water.cells[Volume::Index(31, 13, k)] = {.55f, -7, 0, 0};
        }
        spray.Step(water, d, 0, 0, dt);
        require(spray.m_live > 0, "no local rail spray");

        // Keep the impact pool still and clear of the hull. Only the actual
        // probe contact, with water present, should launch a crown.
        const auto hit = d.Sample(49);
        require(hit[8] > 0 && hit[11] > 0, "missing cargo impact for spray check");
        spray.Reset();
        std::fill(water.cells.begin(), water.cells.end(), Volume::Cell{});
        const int level = int(std::round((d.ImpactSurface() + 19) * .5f));
        require(level > 0 && level < Volume::Y - 1, "cargo impact outside spray grid");
        for (int k = 1; k < Volume::Z - 1; ++k)
            for (int i = 33; i < Volume::X - 1; ++i)
                water.cells[Volume::Index(i, level, k)].fill = .5f;
        spray.Step(water, d, 1, 1, hit[8] - dt);
        require(!spray.m_live, "premature cargo spray");
        spray.Step(water, d, 1, 1, hit[8] + dt);
        require(spray.m_live > 0, "missing cargo spray");
        for (int n = 0; n < spray.m_live; ++n)
            require(std::abs(spray.m_pool[n].x - hit[9]) < 8 && std::abs(spray.m_pool[n].z - hit[10]) < 8,
                    "cargo spray detached from impact");
    }
} // namespace Tempest
