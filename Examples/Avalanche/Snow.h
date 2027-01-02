#pragma once

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <format>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace Avalanche
{
    // Metres, +Z downhill. Match the linear pitch and the flat valley floor
    // with a quadratic runout whose first derivative is continuous at both ends.
    inline float Ground(float x, float z) noexcept
    {
        const float run = std::max(0.f, 95.f - z);
        const float base = z < 25 ? .56f * (60 - z) : .004f * run * run;
        const float relief = .32f * std::sin(.085f * x + .041f * z) + .13f * std::sin(.19f * x - .116f * z)
                             + .065f * std::sin(.317f * x + .241f * z);
        const float side = std::max(0.f, std::abs(x) - 50.f);
        const float wall = side > 0 ? side * side * (.016f + .0035f * std::sin(.13f * z + .1f * x)) : 0.f;
        return base + relief + wall;
    }

    // Depth-averaged particle-in-cell slide. One immutable bake per process,
    // initialized on first use. Any thread can seek without stepping or allocating.
    namespace SnowModel
    {
        constexpr int Width = 101, Height = 181, Cells = Width * Height;
        constexpr int Hz = 10, Substeps = 3, Frames = 37 * Hz + 1, RestFrame = (44 - 11) * Hz;
        constexpr float Start = 11, Dt = 1.f / (Hz * Substeps), Never = 1000;
        constexpr float Spacing = 2, Area = Spacing * Spacing;

        struct Parcel
        {
            float x, z, volume, release, vx = 0, vz = 0;
        };
        struct Node
        {
            float depth, vx, vz, frictionStep, gravityStep;
        };
        struct Bed
        {
            float downhillX, downhillZ, gravityStep, friction, pressure;
        };
        struct Sample
        {
            float depth, powder;
        };

        // The same bilinear shape function transfers mass and horizontal
        // momentum to the grid, gathers velocity and reconstructs the surface.
        struct Stencil
        {
            int index;
            float u, v;

            Stencil(float x, float z) noexcept
            {
                const float i = (x + 100) / Spacing, j = (z + 180) / Spacing;
                const int col = std::min(int(i), Width - 2), row = std::min(int(j), Height - 2);
                index = row * Width + col;
                u = i - col;
                v = j - row;
            }

            template <class T>
            float Read(const T* field, float T::*value) const noexcept
            {
                const T* a = field + index;
                const float top = a[0].*value * (1 - u) + a[1].*value * u;
                const float bottom = a[Width].*value * (1 - u) + a[Width + 1].*value * u;
                return top * (1 - v) + bottom * v;
            }

            void Scatter(Node* grid, const Parcel& p) const noexcept
            {
                auto add = [&](int offset, float weight)
                {
                    Node& n = grid[index + offset];
                    const float h = weight * (p.volume / Area);
                    n.depth += h;
                    n.vx += h * p.vx;
                    n.vz += h * p.vz;
                };
                add(0, (1 - u) * (1 - v));
                add(1, u * (1 - v));
                add(Width, (1 - u) * v);
                add(Width + 1, u * v);
            }
        };

        inline Bed BedAt(float x, float z) noexcept
        {
            const float sx = (Ground(x - 1, z) - Ground(x + 1, z)) * .5f;
            const float sz = (Ground(x, z - 1) - Ground(x, z + 1)) * .5f;
            const float flat = std::clamp((z - 25) / 70.f, 0.f, 1.f);
            // Rougher, compressive runout versus an extending slab on the steep
            // face. The pressure coefficient multiplies the local depth gradient.
            const float mu = .32f + .08f * flat + .018f * std::sin(.148f * x + .023f * z);
            return {sx, sz, 9.81f * Dt / (1 + sx * sx + sz * sz), mu, .1f + flat};
        }

        inline std::vector<Parcel> Pack()
        {
            std::vector<Parcel> parcels;
            for (float x = -49.5f; x < 50; x += 1)
            {
                const float crown = -135 + 1.6f * std::sin(.22f * x) + .8f * std::sin(.76f * x);
                const float toe = -94 + 2.3f * std::sin(.16f * x) - 1.6f * std::sin(.39f * x);
                for (float z = -146.5f; z < toe; z += 1)
                {
                    const float thickness = 8.9f + 1.2f * std::sin(.14f * x + .17f * z)
                                            + .75f * std::sin(.32f * x - .23f * z);
                    const float taper = std::clamp(std::min(50 - std::abs(x), z + 147) / 7.f, 0.f, 1.f);
                    // Fracture propagates across the face from one weak point.
                    // The uphill cornice stays pinned, exposing the torn crown.
                    const float delay = .016f * std::abs(x + 7.5f) + .014f * std::abs(z + 104.5f);
                    parcels.push_back({x, z, thickness * taper, z < crown ? Never : Start + delay});
                }
            }
            return parcels;
        }

        inline void Resolve(Node* grid, const Bed* bed)
        {
            for (int i = Width + 1; i < Cells - Width - 1; ++i)
            {
                Node& n = grid[i];
                if (n.depth == 0)
                    continue;
                const Bed& b = bed[i];
                // All parcels, even arrested deposits, contribute to the head.
                const float dx = (grid[i + 1].depth - grid[i - 1].depth) / (2 * Spacing);
                const float dz = (grid[i + Width].depth - grid[i - Width].depth) / (2 * Spacing);
                n.vx = n.vx / n.depth + b.gravityStep * (b.downhillX - b.pressure * dx);
                n.vz = n.vz / n.depth + b.gravityStep * (b.downhillZ - b.pressure * dz);
                n.gravityStep = b.gravityStep;
                n.frictionStep = b.friction * b.gravityStep;
            }
        }

        inline void Advance(std::vector<Parcel>& parcels, const Node* grid, float time)
        {
            for (Parcel& p : parcels)
            {
                if (time < p.release)
                    continue;
                const Stencil s(p.x, p.z);
                // Apply the yield criterion to the parcel's net impulse.
                // Yielding separately at each corner causes spurious creep
                // when only a sliver of its footprint is on a steep face.
                const float vx = s.Read(grid, &Node::vx), vz = s.Read(grid, &Node::vz);
                const float resistance = s.Read(grid, &Node::frictionStep);
                const float speed = std::sqrt(vx * vx + vz * vz);
                // Interlocked grains stay at rest until the static limit
                // breaks. Once sliding they feel the smaller kinetic friction
                // immediately, even if the initial breakaway speed is small.
                // Only the compressive runout builds a packed bed. On the
                // fractured face the weak layer has already lost cohesion.
                const bool settled = p.z > 25 && p.vx * p.vx + p.vz * p.vz < .25f * .25f;
                const bool holds = settled && speed <= resistance + .22f * s.Read(grid, &Node::gravityStep);
                const float slip = holds ? 0.f : speed - resistance;
                // Kinetic Coulomb friction followed by quadratic drag.
                const float scale = slip > 0 ? slip / (speed * (1 + .008f * speed * Dt)) : 0;
                p.vx = vx * scale;
                p.vz = vz * scale;
                p.x += p.vx * Dt;
                p.z += p.vz * Dt;
                // Leave the outer nodes dry for the pressure stencil. Never
                // silently discard snow or bounce it off the domain edge.
                if (!(std::abs(p.x) < 98 && std::abs(p.z) < 178))
                    throw std::runtime_error("Avalanche escaped its terrain domain");
            }
        }

        struct Bake
        {
            std::vector<Sample> frames;
            std::vector<float> arrival;
            double volume = 0, released = 0, maxVolumeError = 0, seconds = 0;
            float peakRms = 0, lastMotion = Start, lastDrift = 0, peakPowder = 0;
            std::size_t count = 0;

            Bake()
            {
                const auto begin = std::chrono::steady_clock::now();
                frames.resize(Frames * Cells);
                arrival.assign(Cells, Never);
                auto parcels = Pack();
                count = parcels.size();
                for (const auto& p : parcels)
                {
                    volume += p.volume;
                    if (p.release != Never)
                        released += p.volume;
                }
                std::vector<Node> grid(Cells);
                std::vector<Bed> bed(Cells);
                for (int i = 0; i < Cells; ++i)
                    bed[i] = BedAt((i % Width) * Spacing - 100, (i / Width) * Spacing - 180);

                for (int step = 0; step <= (Frames - 1) * Substeps; ++step)
                {
                    const float time = Start + step * Dt;
                    std::fill(grid.begin(), grid.end(), Node{});
                    for (const auto& p : parcels)
                        Stencil(p.x, p.z).Scatter(grid.data(), p);
                    if (step % Substeps == 0)
                        Record(grid.data(), step / Substeps, time);
                    if (step < (Frames - 1) * Substeps)
                    {
                        Resolve(grid.data(), bed.data());
                        Advance(parcels, grid.data(), time);
                    }
                }
                seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - begin).count();
            }

            void Record(const Node* grid, int frame, float time)
            {
                Sample* target = frames.data() + frame * Cells;
                double measured = 0, kinetic = 0;
                for (int i = Width + 1; i < Cells - Width - 1; ++i)
                {
                    if (i % Width == 0 || i % Width == Width - 1)
                        continue;
                    const Node& n = grid[i];
                    const float flux2 = n.vx * n.vx + n.vz * n.vz;
                    const float energy = n.depth > 0 ? flux2 / n.depth : 0;
                    if (arrival[i] == Never && n.depth >= .35f && flux2 > n.depth * n.depth)
                        arrival[i] = time;

                    // Optical tracer, independent of the dense snow mass budget.
                    // The wake drifts +Z and slightly right, diffuses and settles.
                    // Local moving snow supplies new powder through its kinetic head.
                    float wake = 0;
                    if (frame)
                    {
                        const Sample* prev = target + i - Cells;
                        wake = .48f * prev[0].powder + .22f * prev[-Width].powder + .06f * prev[Width].powder
                               + .105f * prev[-1].powder + .075f * prev[1].powder;
                    }
                    const float powder = wake + (1 - wake) * std::min(1.f, .00085f * energy);
                    if (!(n.depth >= 0 && std::isfinite(n.depth + energy) && powder >= 0 && powder <= 1))
                        throw std::runtime_error("Invalid avalanche field");
                    target[i] = {n.depth, powder};
                    measured += n.depth * Area;
                    kinetic += energy * Area;
                    peakPowder = std::max(peakPowder, powder);
                    if (frame > RestFrame)
                        lastDrift = std::max(lastDrift, std::abs(n.depth - frames[RestFrame * Cells + i].depth));
                }
                maxVolumeError = std::max(maxVolumeError, std::abs(measured - volume));
                const float rms = float(std::sqrt(kinetic / released));
                peakRms = std::max(peakRms, rms);
                if (rms > .02f)
                    lastMotion = time;
            }
        };

        inline const Bake& Data()
        {
            static const Bake bake;
            return bake;
        }

        inline bool Inside(float x, float z) noexcept
        {
            return std::abs(x) <= 100 && std::abs(z) <= 180;
        }

        inline float SampleAt(float x, float z, float t, float Sample::*channel)
        {
            if (!Inside(x, z) || !std::isfinite(t))
                return 0;
            const float frame = std::clamp((t - Start) * Hz, 0.f, float(Frames - 1));
            const int floor = std::min(int(frame), Frames - 2);
            const Sample* a = Data().frames.data() + Cells * floor;
            const Stencil s(x, z);
            const float u = frame - floor;
            return s.Read(a, channel) * (1 - u) + s.Read(a + Cells, channel) * u;
        }
    }

    inline float Depth(float x, float z, float t)
    {
        return SnowModel::SampleAt(x, z, t, &SnowModel::Sample::depth);
    }

    inline float Powder(float x, float z, float t)
    {
        return SnowModel::SampleAt(x, z, t, &SnowModel::Sample::powder);
    }

    inline float Impact(float x, float z)
    {
        using namespace SnowModel;
        if (!Inside(x, z))
            return Never;
        const Stencil s(x, z);
        const float* p = Data().arrival.data() + s.index;
        // At the margin use the nearest node rather than interpolating a
        // fictitious hit time between a moving and a permanently dry node.
        if (p[0] == Never || p[1] == Never || p[Width] == Never || p[Width + 1] == Never)
            return p[(s.u >= .5f) + (s.v >= .5f) * Width];
        return std::lerp(std::lerp(p[0], p[1], s.u), std::lerp(p[Width], p[Width + 1], s.u), s.v);
    }

    inline void CheckSnow()
    {
        using namespace SnowModel;
        const auto& b = Data();
        const float upper = Impact(0, -50), middle = Impact(0, 0), lower = Impact(0, 50);
        std::cout << std::format("Snow {} parcels, {:.1f} m3 ({:.1f} released), max drift {:.6f} m3, "
                                 "{} frames, {:.1f} MiB in {:.3f} s\n"
                                 "Forest -50/0/50 m at {:.2f}/{:.2f}/{:.2f} s, peak RMS {:.2f} m/s, "
                                 "last RMS > 2 cm/s at {:.1f} s, max drift after 44 s {:.5f} m, peak powder {:.3f}\n",
                                 b.count, b.volume, b.released, b.maxVolumeError, Frames,
                                 b.frames.size() * sizeof(Sample) / 1048576., b.seconds, upper, middle, lower, b.peakRms,
                                 b.lastMotion, b.lastDrift, b.peakPowder);
        auto cabin = [&](float x, float z)
        {
            const float hit = Impact(x, z), cover = Depth(x, z, 34), final = Depth(x, z, 48);
            std::cout << std::format("Cabin ({},{}) hit {:.2f} s, cover {:.2f} m at 34 s, {:.2f} m final\n",
                                     x, z, hit, cover, final);
            return hit > lower && hit < 32 && Depth(x, z, 20) == 0 && cover >= 5 && final >= 5;
        };
        const bool west = cabin(-12, 78), south = cabin(9, 90), east = cabin(26, 73);
        if (!(b.volume > b.released && b.released > 20000 && b.maxVolumeError < b.volume * 1.e-5))
            throw std::runtime_error("Snow volume conservation");
        if (!(Depth(0, -115, 11) >= 6 && Depth(0, -115, 34) < .1f && Depth(0, -139, 48) > 5))
            throw std::runtime_error("Slab release or crown loss");
        if (!(upper > 16 && upper < middle && middle < lower && lower < 28 && Impact(90, 0) == Never))
            throw std::runtime_error("Snow front arrival order");
        if (!west || !south || !east)
            throw std::runtime_error("Cabin burial");
        if (!(b.peakRms > 8 && b.lastMotion <= 44 && b.lastDrift < .02f && b.peakPowder > .6f &&
              Powder(0, 0, 11) == 0 && Powder(0, 0, middle + 1) > .2f && Powder(0, 0, 48) < .01f))
            throw std::runtime_error("Avalanche motion, deposition or powder wake");
    }
}
