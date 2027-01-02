#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace Tempest
{
    // Local nonlinear shallow-water disturbance, superimposed on the incident sea.
    // Owned by one bake thread. All buffers are allocated at construction.
    class Fluid
    {
      public:
        static constexpr int Width = 80, Height = 128, Count = Width * Height;
        static constexpr int Hz = 30;

        struct Cell
        {
            float h{}, x{}, z{}, up{}; // surface elevation (m), velocity (m/s)
        };

        explicit Fluid(float sea) : m_speed(6.f * sea)
        {
            for (int j = 0; j < Height; ++j)
                for (int i = 0; i < Width; ++i)
                {
                    const int edge = std::min({i, Width - 1 - i, j, Height - 1 - j});
                    const float sponge = std::max(0.f, 1.f - edge / 10.f);
                    m_decay[j * Width + i] = std::exp(-(0.20f + 16.f * sponge * sponge) / Hz);
                }
        }

        [[nodiscard]] Cell Sample(float x, float z) const noexcept
        {
            Cell result{};
            Stencil(x, z, [&](int index, float weight)
            {
                const auto& c = m_current[index];
                result.h += weight * c.h;
                result.x += weight * c.x;
                result.z += weight * c.z;
                result.up += weight * c.up;
            });
            result.z -= m_speed;
            return result;
        }

        // Net displaced volume (m^3) and reaction impulse / water density
        // (m^4/s). Smooth over a panel footprint to avoid cell-sized pistons.
        // Accumulate separately so probe traversal cannot affect any reading.
        void Exchange(float x, float z, float volume, float impulseX, float impulseZ, int nx, int nz,
                      bool cargo = false) noexcept
        {
            const float scale = 1.f / (Dx * Dx * nx * nz);
            for (int j = 0; j < nz; ++j)
                for (int i = 0; i < nx; ++i)
                    Stencil(x + (i - (nx - 1) * 0.5f) * Dx, z + (j - (nz - 1) * 0.5f) * Dx,
                            [&](int index, float weight)
                    {
                        auto& src = (cargo ? m_cargo : m_sources)[index];
                        const float areaWeight = weight * scale;
                        src.h += areaWeight * volume;
                        src.x += areaWeight * impulseX;
                        src.z += areaWeight * impulseZ;
                    });
        }

        // Advance conserved depth and both momenta, recovering velocities
        // for probes. The 2D Courant sum is bounded by
        // (2*(10 + sqrt(g*12)) + 7.5) / 60 < 0.83 at max encounter speed.
        void Advance(float* withoutCargo = nullptr) noexcept
        {
            constexpr float ratio = 1.f / (Dx * Hz);
            std::array<Flux, Width> back{};
            for (int j = 0; j < Height - 1; ++j)
            {
                Flux left{};
                for (int col = 0; col < Width - 1; ++col)
                {
                    const int i = j * Width + col;
                    const auto& q = m_current[i];
                    const auto right = Face(q, m_current[i + 1], true);
                    const auto front = Face(q, m_current[i + Width], false);
                    if (j > 0 && col > 0)
                    {
                        const auto& src = m_sources[i];
                        const auto& cargo = m_cargo[i];
                        const float decay = m_decay[i];
                        auto& out = m_next[i];
                        const float h = q.h + ratio * (left.h - right.h + back[col].h - front.h) + src.h;
                        if (withoutCargo)
                            withoutCargo[i] = std::clamp(decay * h, -3.f, 3.f);
                        // Apply breaking limits and sponge losses after transport.
                        out.h = std::clamp(decay * (h + cargo.h), -3.f, 3.f);
                        const float depth = Depth + q.h;
                        const float scale = decay / (Depth + out.h);
                        const float mx = depth * q.x + ratio * (left.x - right.x + back[col].x - front.x);
                        const float mz = depth * q.z + ratio * (left.z - right.z + back[col].z - front.z);
                        out.x = std::clamp(scale * (mx + src.x + cargo.x), -10.f, 10.f);
                        out.z = std::clamp(scale * (mz + src.z + cargo.z), -10.f, 10.f);
                        out.up = -depth * (m_current[i + 1].x - m_current[i - 1].x +
                                          m_current[i + Width].z - m_current[i - Width].z) / (2.f * Dx);
                        m_sources[i] = {};
                        m_cargo[i] = {};
                    }
                    left = right;
                    back[col] = front;
                }
            }
            m_current.swap(m_next);
        }

        void Append(std::vector<float>& heights) const
        {
            for (const auto& cell : m_current)
                heights.push_back(cell.h);
        }

      private:
        static constexpr float Dx = 2.f, Depth = 9.f;
        float m_speed;
        std::vector<float> m_decay = std::vector<float>(Count);
        std::vector<Cell> m_current{Count}, m_next{Count}, m_sources{Count}, m_cargo{Count};

        struct Flux
        {
            float h, x, z;
        };

        // Rusanov flux of (H, H*u, H*v). Subtract the ship speed from
        // advection. Constant pressure cancels between opposite faces.
        [[nodiscard]] Flux Face(const Cell& a, const Cell& b, bool alongX) const noexcept
        {
            constexpr float g = 9.81f;
            const float ha = Depth + a.h, hb = Depth + b.h;
            const float ua = alongX ? a.x : a.z - m_speed;
            const float ub = alongX ? b.x : b.z - m_speed;
            const float speed = std::max(std::abs(ua) + std::sqrt(g * ha), std::abs(ub) + std::sqrt(g * hb));
            const float fa = 0.5f * ha * (ua + speed);
            const float fb = 0.5f * hb * (ub - speed);
            const float p = 0.25f * g * (a.h * (Depth + ha) + b.h * (Depth + hb));
            return {0.5f * (ha * ua + hb * ub - speed * (b.h - a.h)),
                    fa * a.x + fb * b.x + (alongX ? p : 0.f),
                    fa * a.z + fb * b.z + (alongX ? 0.f : p)};
        }

        // Cell centres (-79,-127) ... (79,127). The outer row and column
        // remain zero so the solution joins the unbounded incident sea.
        template <class Visit> static void Stencil(float x, float z, Visit visit) noexcept
        {
            const float u = x / Dx + (Width - 1) * 0.5f;
            const float v = z / Dx + (Height - 1) * 0.5f;
            if (!(u >= 0 && u < Width - 1 && v >= 0 && v < Height - 1))
                return;
            const int i = static_cast<int>(u), j = static_cast<int>(v);
            const float a = u - i, b = v - j;
            const int k = j * Width + i;
            if (i > 0 && j > 0)
                visit(k, (1.f - a) * (1.f - b));
            if (i < Width - 2 && j > 0)
                visit(k + 1, a * (1.f - b));
            if (i > 0 && j < Height - 2)
                visit(k + Width, (1.f - a) * b);
            if (i < Width - 2 && j < Height - 2)
                visit(k + Width + 1, a * b);
        }
    };
}
