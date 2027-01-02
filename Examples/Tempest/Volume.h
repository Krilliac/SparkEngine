#pragma once

#include "Dynamics.h"
#include "PressureLoads.h"
#include "Topside.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace Tempest
{
    // Ship-frame, 2 m finite volumes. One playback thread per instance. Vectors
    // own all work storage, so a copy is a complete, independently seekable state.
    // Stored velocities are cell centred. Shared normal face speeds carry both
    // liquid volume and momentum, with air at zero gauge pressure.
    struct Volume
    {
        static constexpr int X = 48, Y = 32, Z = 88, Count = X * Y * Z;
        struct Cell
        {
            float fill{}, vx{}, vy{}, vz{};
        };
        std::vector<Cell> cells = std::vector<Cell>(Count);
        PressureLoads loads{};
        bool cargoWet{};

        static constexpr int Index(int i, int j, int k) noexcept { return i + X * (j + Y * k); }

        // Rigid transforms shared by water and spray. Signed distances in metres
        // are negative inside. The hull envelope follows the flared tangent planes
        // in shipHull, not a box at the unperturbed waterline.
        struct Bodies
        {
            std::array<float, 16> pose;
            float cp, sp, cr, sr, cb, sb, ca, sa;

            Bodies(const Dynamics& d, float t) : Bodies(d.Sample(t), d.CargoPitch(t)) {}

            Bodies(const std::array<float, 16>& frame, float boxPitch) noexcept
                : pose(frame), cp(std::cos(pose[1])), sp(std::sin(pose[1])), cr(std::cos(pose[2])),
                  sr(std::sin(pose[2])), cb(std::cos(boxPitch)), sb(std::sin(boxPitch)),
                  ca(std::cos(pose[7])), sa(std::sin(pose[7]))
            {
            }

            float DeckY(float x, float y, float z) const noexcept
            {
                return x * sr + ((y - pose[0]) * cp - z * sp) * cr - 7.f;
            }

            float Hull(float x, float y, float z) const noexcept
            {
                const float up = (y - pose[0]) * cp - z * sp;
                const float along = (y - pose[0]) * sp + z * cp;
                const float side = std::abs(x * cr - up * sr);
                const float high = x * sr + up * cr;
                if (high >= 7.f && Topside(side, high, along))
                    return -.1f;
                const float bow = (along - 44.f) / 36.f + .24f * (7.f - high) / 13.65f;
                const float aft = (-along - 59.f) / 21.f + .06f * (7.f - high) / 4.25f;
                const float b = std::clamp(bow, 0.f, 1.f), a = std::clamp(aft, 0.f, 1.f);
                const float cut = std::max(13.65f * b * (2.f * bow - b), 4.25f * a * (2.f * aft - a));
                return std::max({std::abs(high) - 7.f, std::abs(along) - 80.f, side + cut - 14.f});
            }

            float Cargo(float x, float y, float z) const noexcept
            {
                const float dx = x - pose[4], dy = y - pose[5], dz = z - pose[6];
                const float up = dy * cb - dz * sb;
                return std::max({std::abs(ca * dx + sa * up) - 1.25f, std::abs(ca * up - sa * dx) - 1.3f,
                                 std::abs(dy * sb + dz * cb) - 6.05f});
            }

            // Fade the whole box together as its first corner enters the
            // seven-cell sponge or approaches a prescribed vertical boundary.
            // A clipped box would otherwise feel an unpaired pressure force.
            float CargoCoverage() const noexcept
            {
                if (pose[8] < 0.f)
                    return 0.f;
                const float side = 1.25f * std::abs(ca) + 1.3f * std::abs(sa);
                const float up = 1.25f * std::abs(sa) + 1.3f * std::abs(ca);
                const float x = 47.f - std::abs(pose[4]) - side;
                const float y = 31.f - std::abs(pose[5] - 12.f) - up * std::abs(cb) - 6.05f * std::abs(sb);
                const float z = 87.f - std::abs(pose[6]) - up * std::abs(sb) - 6.05f * std::abs(cb);
                return std::clamp(std::min({x / 14.f, y / 2.f, z / 14.f}), 0.f, 1.f);
            }
        };

        void Reset(const Dynamics& d, float sea, float time)
        {
            std::fill(m_trapped.begin(), m_trapped.end(), Cell{});
            m_hasTrapped = false;
            m_bottomFlux = {};
            loads = {};
            cargoWet = false;
            Surface(d, sea, time - Dt);
            Prepare(d, sea, time, true);
        }

        // One tick, with time at the END of the interval.
        void Step(const Dynamics& d, float sea, float time)
        {
            const Bodies body = Prepare(d, sea, time, false);
            Project();
            ReadPressure(body);
            Advect(true);
        }

      private:
        friend void CheckVolume();
        friend void CheckPressureFaces();
        friend void CheckSpray();
        friend struct Spray; // Route a returning parcel trapped under steel through Retain().
        static constexpr int Plane = X * Y;
        static constexpr unsigned char HullWall = 1, CargoWall = 2;
        static constexpr float Dt = 1.f / Fluid::Hz, Ratio = Dt / 2.f, Gravity = 9.81f * Dt;
        // The projection puts the zero-pressure node one grid step above
        // the last >= 50% full cell. Count those same steps at every face.
        static float Hydrostatic(float height, float y) noexcept
        {
            return Gravity * std::max(0.f, std::floor(.5f * (height - y) + 1.f));
        }
        static float Limit(float v) noexcept { return std::clamp(v, -48.f, 48.f); }
        // A plunging lip can overtake the incident front. Keep each
        // longitudinal sweep below one cell (54 * Dt / 2 = .9).
        static constexpr float Longitudinal = 54.f;
        static float LimitZ(float v) noexcept { return std::clamp(v, -Longitudinal, Longitudinal); }

        struct Column
        {
            float height{}, previous{}, up{}, target{};
            int ceiling{};
        };
        struct Face
        {
            float x{}, y{}, z{}, inverse{};
        };
        std::vector<Column> m_columns = std::vector<Column>(X * Z);
        std::vector<Face> m_faces = std::vector<Face>(Count);
        std::vector<float> m_pressure = std::vector<float>(Count), m_rhs = std::vector<float>(Count);
        std::vector<unsigned char> m_wall = std::vector<unsigned char>(Count);
        std::vector<Cell> m_next = std::vector<Cell>(Count);
        std::vector<int> m_active = std::vector<int>(Count);
        int m_wet{};
        Cell m_bottomFlux{}; // Signed volume and momentum, in cell units, positive into the domain.
        // One fixed slot per cell, in conserved units. A chamber can close
        // completely between ticks. Keep displaced liquid until it can escape.
        std::vector<Cell> m_trapped = std::vector<Cell>(Count);
        bool m_hasTrapped{};

        void Surface(const Dynamics& d, float sea, float time)
        {
            std::array<float, Fluid::Count> response;
            d.Surface(time, response.data());
            for (int k = 0; k < Z; ++k)
                for (int i = 0; i < X; ++i)
                {
                    auto& c = m_columns[k * X + i];
                    c.previous = c.height;
                    const int offset = (k + (Fluid::Height - Z) / 2) * Fluid::Width + i + (Fluid::Width - X) / 2;
                    c.height = sea * Dynamics::Sea(2.f * i - 47.f, 2.f * k - 87.f, time) + response[offset];
                }
        }

        // Boundary data: D(height)/Dt with the ship-frame current. A permeable
        // lower boundary supplies the long-wave flux that crosses this truncated
        // tank. A breaking crest has faster forward motion at the lip than at its
        // base. The interior gets accelerations, never a rebuilt height field.
        Bodies Prepare(const Dynamics& d, float sea, float time, bool reset)
        {
            Surface(d, sea, time);
            const Bodies body(d, time);
            const auto& pose = body.pose;
            const auto old = d.Sample(time - Dt);
            const float pitch = (pose[1] - old[1]) / Dt, roll = (pose[2] - old[2]) / Dt;
            const float spin = (pose[7] - old[7]) / Dt;
            const float boxPitch = (d.CargoPitch(time) - d.CargoPitch(time - Dt)) / Dt;
            for (int k = 0; k < Z; ++k)
                for (int i = 0; i < X; ++i)
                {
                    const int col = k * X + i;
                    auto& c = m_columns[col];
                    const float x = 2.f * i - 47.f, z = 2.f * k - 87.f;
                    const int edge = std::min({i, X - 1 - i, k, Z - 1 - k});
                    const float sponge = std::max(0.f, 1.f - edge / 7.f);
                    const float slope = (m_columns[col + (k + 1 < Z ? X : 0)].height -
                                         m_columns[col - (k > 0 ? X : 0)].height) / (k > 0 && k + 1 < Z ? 4.f : 2.f);
                    const float current = -6.f * sea;
                    // Shear is a function of *altitude*. Scaling the whole column
                    // with crest height double-counts convergence in D(height)/Dt.
                    const auto shear = [current](float h)
                    { return std::max(-45.f, current - 1.65f * std::max(0.f, h - 4.f)); };
                    const float crest = std::clamp((c.height - 4.f) / 12.f, 0.f, 1.f);
                    const float up = std::clamp((c.height - c.previous) / Dt + shear(c.height) * slope, -21.f, 21.f);
                    const float acceleration = std::clamp(up - c.up, -2.f, 2.f);
                    // Plunging breaker closure. Detect a steep rising wave face
                    // from the local slope and measured encounter speed. Convert
                    // a share of its pressure head into a forward jet as the
                    // orbital speed approaches the propagation speed. Once the
                    // sheet separates it coasts under gravity, without forcing.
                    const float encounter = (c.height - c.previous) / (Dt * std::max(.2f, slope));
                    const float steep = std::clamp((slope - .18f) * 4.f, 0.f, 1.f);
                    const float front = steep * std::clamp((encounter - 24.f) / 9.f, 0.f, 1.f);
                    const float head = c.height - m_columns[col - X * std::min(k, 7)].height;
                    const float jet = std::sqrt(2.f * 9.81f * std::max(0.f, head));
                    const float speed = std::clamp(encounter, 34.f, 40.f);
                    c.up = up;
                    c.target = 0.f;
                    c.ceiling = Y - 1;
                    for (int j = 0; j < Y; ++j)
                    {
                        const int n = Index(i, j, k);
                        auto& q = cells[n];
                        const float y = 2.f * j - 19.f;
                        const float fill = std::clamp(.5f + .5f * (c.height - y), 0.f, 1.f);
                        const bool hull = std::abs(x) < 22.f && body.Hull(x, y, z) < 0.f;
                        const bool cargo = pose[8] >= 0.f && body.Cargo(x, y, z) < 0.f;
                        m_wall[n] = hull ? HullWall : cargo ? CargoWall : 0;
                        if (m_wall[n])
                            c.ceiling = std::min(j, c.ceiling);
                        if (j > 0 && j < c.ceiling)
                            c.target += fill;
                        const bool inlet = reset || edge == 0 || j == 0 || j == Y - 1;
                        if (inlet || m_wall[n] || q.fill < .5f)
                            m_pressure[n] = inlet && !m_wall[n] && fill >= .5f ? Hydrostatic(c.height, y) : 0.f;
                        if (m_wall[n])
                        {
                            if (reset)
                                q.fill = 0.f;
                            // omega cross radius, including translation of the moving origin.
                            if (hull)
                            {
                                const float upArm = (y - pose[0]) * body.cp - z * body.sp;
                                q.vx = roll * upArm;
                                q.vy = (pose[0] - old[0]) / Dt + pitch * z - roll * x * body.cp;
                                q.vz = -pitch * (y - pose[0]) + roll * x * body.sp;
                            }
                            else
                            {
                                const float arm = (y - pose[5]) * body.cb - (z - pose[6]) * body.sb;
                                q.vx = (pose[4] - old[4]) / Dt - spin * arm;
                                const float turn = spin * (x - pose[4]);
                                q.vy = (pose[5] - old[5]) / Dt + boxPitch * (z - pose[6]) + turn * body.cb;
                                q.vz = (pose[6] - old[6]) / Dt - boxPitch * (y - pose[5]) - turn * body.sb;
                            }
                            continue;
                        }
                        if (!inlet && q.fill == 0.f && sponge == 0.f)
                            continue;
                        const float vz = shear(y);
                        if (inlet)
                            q = {fill, 0.f, up, vz};
                        else
                        {
                            const float wet = std::clamp(.6f + (c.height - y) * .2f, 0.f, 1.f);
                            const float relax = std::min(1.f, sponge * sponge + wet * (.065f + .24f * crest));
                            q.fill += sponge * sponge * (fill - q.fill);
                            if (q.fill < .5f)
                                m_pressure[n] = 0.f; // A newly exposed sponge cell is atmospheric.
                            // Aerated sheets lose momentum to entrainment after
                            // leaving the sea. Keep gravity active during flight.
                            const float drag = 1.f / (1.f + .009f * (1.f - wet) * std::abs(q.vy));
                            q.vx *= 1.f - .025f * wet;
                            q.vy = drag * std::lerp(q.vy + wet * .42f * acceleration, up, relax);
                            q.vz = std::lerp(q.vz, vz, std::max(relax, .42f * crest * wet));
                            if (front > 0.f && q.fill > .05f)
                            {
                                const float orbit = std::clamp((-vz / speed - .60f) * 9.f, 0.f, 1.f);
                                const float skin = std::clamp(3.6f - std::abs(c.height - y - .5f), 0.f, 1.f);
                                const float plunge = front * orbit * skin;
                                q.vz = std::lerp(q.vz, LimitZ(-speed - .95f * jet), plunge);
                                q.vy = std::lerp(q.vy, .25f * jet, .8f * plunge);
                            }
                        }
                        if (!inlet && q.fill > 0.f)
                            q.vy -= Gravity;
                    }
                }
            return body;
        }

        float Normal(int n, int b, float u, float v) const noexcept
        {
            if (m_wall[n])
                return u;
            if (m_wall[b])
                return v;
            // Keep subcell parcels mobile in air, but let the liquid dictate
            // face velocity when it meets a much smaller droplet.
            const float aFill = cells[n].fill, bFill = cells[b].fill;
            if (aFill < .01f || bFill < .01f)
                return aFill + bFill > 0.f ? (aFill * u + bFill * v) / (aFill + bFill) : 0.f;
            return .5f * (u + v);
        }

        float Divergence(int n) const noexcept
        {
            const auto& f = m_faces[n];
            return f.x - m_faces[n - 1].x + f.y - m_faces[n - X].y + f.z - m_faces[n - Plane].z;
        }

        float Correction(int n, int b) const noexcept
        {
            return m_wall[b] || m_wall[n] ? 0.f : m_pressure[n] - m_pressure[b];
        }

        // Projection on shared faces. p is pressure impulse / (density * dx).
        // Air is Dirichlet, moving walls impose their own normal velocity. Only
        // water cells enter the warm-started, bounded Gauss-Seidel solve.
        void Project()
        {
            m_wet = 0;
            for (int k = 0; k < Z - 1; ++k)
                for (int j = 0; j < Y - 1; ++j)
                    for (int i = 0; i < X - 1; ++i)
                    {
                        const int n = Index(i, j, k);
                        auto& f = m_faces[n];
                        const auto& q = cells[n];
                        f.x = Normal(n, n + 1, q.vx, cells[n + 1].vx);
                        const float lower = j == 0 && !m_wall[n] ? q.vy - Gravity : q.vy;
                        f.y = Normal(n, n + X, lower, cells[n + X].vy);
                        f.z = Normal(n, n + Plane, q.vz, cells[n + Plane].vz);
                        if (i == 0 || j == 0 || k == 0 || m_wall[n] || q.fill < .5f)
                            continue;
                        const int sides = !m_wall[n - 1] + !m_wall[n + 1] + !m_wall[n - X] + !m_wall[n + X] +
                                          !m_wall[n - Plane] + !m_wall[n + Plane];
                        if (sides > 0)
                        {
                            m_rhs[n] = -Divergence(n);
                            f.inverse = 1.f / sides;
                            m_active[m_wet++] = n;
                        }
                    }
            float* p = m_pressure.data();
            for (int pass = 0; pass < 10; ++pass)
                for (int a = 0; a < m_wet; ++a)
                {
                    const int n = m_active[a];
                    const float sum = p[n - 1] + p[n + 1] + p[n - X] + p[n + X] + p[n - Plane] + p[n + Plane];
                    p[n] += 1.45f * ((sum + m_rhs[n]) * m_faces[n].inverse - p[n]);
                }
            for (int k = 0; k < Z - 1; ++k)
                for (int j = 0; j < Y - 1; ++j)
                    for (int i = 0; i < X - 1; ++i)
                    {
                        const int n = Index(i, j, k);
                        auto& f = m_faces[n];
                        const float dx = Correction(n, n + 1);
                        const float dy = Correction(n, n + X);
                        const float dz = Correction(n, n + Plane);
                        f.x += dx;
                        f.y += dy;
                        f.z += dz;
                        if (i == 0 || j == 0 || k == 0 || m_wall[n] || cells[n].fill == 0.f)
                            continue;
                        auto& q = cells[n];
                        q.vx = Limit(q.vx + .5f * (dx + Correction(n - 1, n)));
                        q.vy = m_wall[n - X] || m_wall[n + X] ? Limit(.5f * (m_faces[n - X].y + f.y))
                            : Limit(q.vy + .5f * (dy + Correction(n - X, n)));
                        q.vz = LimitZ(q.vz + .5f * (dz + Correction(n - Plane, n)));
                    }
        }

        // One pass over the projected cells. Positive pressure pushes from
        // liquid into the solid. The face centre differs from the liquid
        // centre only along the force, so both give the same moment.
        void ReadPressure(const Bodies& b) noexcept
        {
            loads = {};
            cargoWet = false;
            const float coverage = b.CargoCoverage();
            for (int a = 0; a < m_wet; ++a)
            {
                const int n = m_active[a];
                if (m_faces[n].inverse <= 1.f / 6.f)
                    continue; // Six open neighbours.
                const int i = n % X, j = (n / X) % Y, k = n / Plane;
                const float x = 2.f * i - 47.f, y = 2.f * j - 19.f, z = 2.f * k - 87.f;
                // Dynamics already integrates displacement. Subtract the very
                // same discrete head used to initialise this column. Ignore
                // roundoff below ~6 Pa and bound isolated impulses at 20 m head.
                const float dp = m_pressure[n] - Hydrostatic(m_columns[k * X + i].height, y);
                if (!std::isfinite(dp))
                    continue;
                const float p = std::abs(dp) < .0001f ? 0.f : std::clamp(dp, -10.f * Gravity, 10.f * Gravity);
                // p = P dt / (rho dx). Multiply by dx^3 / dt for F/rho
                // on a 2x2 m face, taking fill as the wetted area fraction.
                const float force = p * (8.f / Dt) * cells[n].fill;
                const auto component = [&](unsigned char owner, int step)
                { return force * ((m_wall[n + step] == owner) - (m_wall[n - step] == owner)); };
                const float fx = component(HullWall, 1), fy = component(HullWall, X), fz = component(HullWall, Plane);
                const float dy = y - b.pose[0];
                loads.heave += fy;
                loads.pitch += z * fy - dy * fz;
                loads.roll += (dy * b.cp - z * b.sp) * fx - x * (b.cp * fy - b.sp * fz);

                if (coverage > 0.f &&
                    (m_wall[n + 1] == CargoWall || m_wall[n - 1] == CargoWall || m_wall[n + X] == CargoWall ||
                     m_wall[n - X] == CargoWall || m_wall[n + Plane] == CargoWall || m_wall[n - Plane] == CargoWall))
                {
                    cargoWet = true;
                    const float cx = component(CargoWall, 1), cy = component(CargoWall, X);
                    const float cz = component(CargoWall, Plane);
                    const float arm = (y - b.pose[5]) * b.cb - (z - b.pose[6]) * b.sb;
                    loads.cargoX += cx;
                    loads.cargoY += cy;
                    loads.cargoZ += cz;
                    loads.spin += (x - b.pose[4]) * (b.cb * cy - b.sb * cz) - arm * cx;
                }
            }

            // Same mass/rho and squared radii of gyration as Dynamics. The
            // effective beam of its displacement panels is half the voxel
            // envelope's 28 m beam. Limit the residual to ~1/4 g in heave
            // and at the bow, ~1/8 g at the rail and 1 g on the light box.
            constexpr float hull = .5f / (20.f * 112.f * 7.f);
            constexpr float box = 1.f / (.30f * 12.1f * 2.5f * 2.6f);
            loads.heave = std::clamp(hull * loads.heave, -2.45f, 2.45f);
            loads.pitch = std::clamp(hull * loads.pitch / (43.f * 43.f), -.03f, .03f);
            loads.roll = std::clamp(hull * loads.roll / 81.f, -.08f, .08f);
            loads.cargoX = coverage * std::clamp(box * loads.cargoX, -9.81f, 9.81f);
            loads.cargoY = coverage * std::clamp(box * loads.cargoY, -9.81f, 9.81f);
            loads.cargoZ = coverage * std::clamp(box * loads.cargoZ, -9.81f, 9.81f);
            loads.spin = coverage * std::clamp(box * loads.spin / 1.084f, -6.f, 6.f);
        }

        // A partial cell exposes its wet side first when flow is toward the
        // liquid and its dry side first when flow is toward air. Use donor
        // concentration for tangential flow. Limit the total six-face outflow.
        float Flux(int n, int step, float speed) const noexcept
        {
            if (speed <= 0.f || m_wall[n + step])
                return 0.f;
            const float fraction = Ratio * std::min(std::abs(step) == Plane ? Longitudinal : 48.f, speed);
            const float fill = cells[n].fill;
            if (fill == 1.f)
                return fraction;
            const float slope = cells[n + step].fill - cells[n - step].fill;
            if (slope > .5f)
                return std::min(fraction, fill);
            if (slope < -.5f)
                return std::max(0.f, fraction + fill - 1.f);
            return fraction * fill;
        }

        // Work cells hold volume and three momenta until the final division.
        static void Add(Cell& dst, const Cell& src, float amount) noexcept
        {
            dst.fill += amount;
            dst.vx += amount * src.vx;
            dst.vy += amount * src.vy;
            dst.vz += amount * src.vz;
        }

        // Distribute displaced volume across the outward swept faces. The
        // liquid can also escape sideways around a blunt body. Use the same
        // weights for all momentum components, including their signs.
        void Displace(int n, int j, const Cell& q) noexcept
        {
            constexpr int offsets[] = {-1, 1, -X, X, -Plane, Plane};
            const float normal[] = {-q.vx, q.vx, -q.vy, q.vy, -q.vz, q.vz};
            const float lateral = .25f * (std::abs(q.vx) + std::abs(q.vy) + std::abs(q.vz));
            float weight[6]{}, total = 0.f;
            for (int side = 0; side < 6; ++side)
            {
                const int to = n + offsets[side];
                if (m_wall[to])
                    continue;
                weight[side] = std::max(0.f, normal[side]) + lateral * cells[to].fill + .001f;
                total += weight[side];
            }
            if (total == 0.f)
            {
                Retain(n, q, q.fill);
                return;
            }
            for (int side = 0; side < 6; ++side)
                if (weight[side] > 0.f)
                {
                    const float amount = q.fill * (weight[side] / total);
                    Add(m_next[n + offsets[side]], q, amount);
                    if (j == 1 && offsets[side] == -X)
                        Add(m_bottomFlux, q, -amount);
                }
        }

        void Advect(bool openSea = false)
        {
            m_bottomFlux = {};
            std::fill(m_next.begin(), m_next.end(), Cell{});
            for (int k = 1; k < Z - 1; ++k)
                for (int j = 1; j < Y - 1; ++j)
                    for (int i = 1; i < X - 1; ++i)
                    {
                        const int n = Index(i, j, k);
                        const auto& q = cells[n];
                        const auto& f = m_faces[n];
                        if (i == 1)
                            Inlet(n, -1, m_faces[n - 1].x);
                        if (i == X - 2)
                            Inlet(n, 1, -f.x);
                        if (j == 1)
                            Inlet(n, -X, m_faces[n - X].y);
                        if (j == Y - 2)
                            Inlet(n, X, -f.y);
                        if (k == 1)
                            Inlet(n, -Plane, m_faces[n - Plane].z);
                        if (k == Z - 2)
                            Inlet(n, Plane, -f.z);
                        if (q.fill <= 0.f)
                            continue;
                        if (m_wall[n])
                        {
                            Displace(n, j, q);
                            continue;
                        }
                        const float l = Flux(n, -1, -m_faces[n - 1].x), r = Flux(n, 1, f.x);
                        const float b = Flux(n, -X, -m_faces[n - X].y), t = Flux(n, X, f.y);
                        const float a = Flux(n, -Plane, -m_faces[n - Plane].z), h = Flux(n, Plane, f.z);
                        const float out = l + r + b + t + a + h;
                        const float scale = out > q.fill ? q.fill / out : 1.f;
                        Add(m_next[n], q, std::max(0.f, q.fill - out));
                        Add(m_next[n - 1], q, scale * l);
                        Add(m_next[n + 1], q, scale * r);
                        Add(m_next[n - X], q, scale * b);
                        if (j == 1)
                            Add(m_bottomFlux, q, -scale * b);
                        Add(m_next[n + X], q, scale * t);
                        Add(m_next[n - Plane], q, scale * a);
                        Add(m_next[n + Plane], q, scale * h);
                    }
            if (openSea)
                Exchange();
            // Transport any overfill from a convergent front to the first
            // available space in that connected column. At a solid ceiling
            // the excess drains to the lower ocean, never through the deck.
            for (int k = 1; k < Z - 1; ++k)
                for (int i = 1; i < X - 1; ++i)
                    for (int j = 1; j < Y - 1; ++j)
                    {
                        const int n = Index(i, j, k);
                        auto& q = cells[n];
                        const auto& v = m_next[n];
                        if (m_wall[n] || v.fill < 1.e-12f)
                        {
                            q = {};
                            continue;
                        }
                        const float inv = 1.f / v.fill;
                        q = {std::min(1.f, v.fill), Limit(v.vx * inv), Limit(v.vy * inv), LimitZ(v.vz * inv)};
                        if (v.fill > 1.f)
                        {
                            if (!m_wall[n + X])
                                Add(m_next[n + X], q, v.fill - 1.f);
                            else
                                Drain(n, j, q, v.fill - 1.f);
                        }
                    }
            // Resolve only after every receiver has finished packing. This
            // avoids dependence on which side of the chamber was visited first.
            if (m_hasTrapped)
                Relieve();
        }

        // Compute the lower-boundary correction *after* horizontal transport,
        // using only liquid below the first solid. Exchange across successive
        // horizontal faces carries momentum with it. A gap stops the outward
        // sweep so the controller cannot pull an airborne sheet into the sea.
        void Exchange() noexcept
        {
            for (int k = 1; k < Z - 1; ++k)
                for (int i = 1; i < X - 1; ++i)
                {
                    const auto& c = m_columns[k * X + i];
                    if (c.ceiling <= 1)
                        continue;
                    const int base = Index(i, 0, k);
                    float liquid = 0.f;
                    for (int j = 1; j < c.ceiling; ++j)
                        liquid += m_next[base + j * X].fill;
                    const float strength = .17f + .21f * std::clamp((c.height - 5.f) / 10.f, 0.f, 1.f);
                    const float flux = std::clamp(strength * (c.target - liquid), -.55f, .55f);
                    if (flux > 0.f)
                    {
                        Add(m_next[base + X], cells[base], flux);
                        Add(m_bottomFlux, cells[base], flux);
                        continue;
                    }
                    float pull = -flux;
                    for (int j = 1; j < c.ceiling && pull > 1.e-7f; ++j)
                    {
                        const int n = base + j * X;
                        auto& v = m_next[n];
                        if (v.fill < 1.e-7f)
                            break;
                        pull = std::min(pull, v.fill);
                        const Cell donor{1.f, v.vx / v.fill, v.vy / v.fill, v.vz / v.fill};
                        Add(v, donor, -pull);
                        if (j == 1)
                            Add(m_bottomFlux, donor, -pull);
                        else
                            Add(m_next[n - X], donor, pull);
                    }
                }
        }

        // A submerged ceiling diverts displaced water down, not onto the deck.
        // Fill any vacancies below it before exchanging with the lower ocean.
        void Drain(int n, int j, const Cell& donor, float spill) noexcept
        {
            const int origin = n;
            while (j > 1 && !m_wall[n - X] && spill > 0.f)
            {
                n -= X;
                --j;
                Deposit(cells[n], donor, spill);
            }
            if (j == 1)
                Add(m_bottomFlux, donor, -spill);
            else if (spill > 0.f)
                Retain(origin, donor, spill);
        }

        static void Deposit(Cell& dst, const Cell& donor, float& spill) noexcept
        {
            const float take = std::min(spill, 1.f - dst.fill);
            if (take <= 0.f)
                return;
            dst.fill += take;
            const float weight = take / dst.fill;
            dst.vx = std::lerp(dst.vx, donor.vx, weight);
            dst.vy = std::lerp(dst.vy, donor.vy, weight);
            dst.vz = std::lerp(dst.vz, donor.vz, weight);
            spill -= take;
        }

        void Retain(int n, const Cell& donor, float amount) noexcept
        {
            Add(m_trapped[n], donor, amount);
            m_hasTrapped = true;
        }

        // A roof over a deck is not connected to the bottom reservoir.
        // Seek vacancies along unobstructed interior faces, at most 6 m
        // sideways or one voxel vertically. Never cross a second solid.
        void Relieve() noexcept
        {
            m_hasTrapped = false;
            for (int n = 0; n < Count; ++n)
            {
                auto& v = m_trapped[n];
                if (v.fill <= 0.f)
                    continue;
                float spill = v.fill;
                const Cell donor{1.f, v.vx / spill, v.vy / spill, v.vz / spill};
                const int i = n % X, j = (n / X) % Y, k = n / Plane;
                const auto reach = [&](int step, int span)
                {
                    for (int d = 1; d <= std::min(3, span) && spill > 0.f; ++d)
                    {
                        const int to = n + d * step;
                        if (m_wall[to])
                            break;
                        Deposit(cells[to], donor, spill);
                    }
                };
                if (!m_wall[n])
                    Deposit(cells[n], donor, spill);
                reach(-1, i - 1);
                reach(1, X - 2 - i);
                reach(-Plane, k - 1);
                reach(Plane, Z - 2 - k);
                reach(-X, j > 1 ? 1 : 0);
                reach(X, j < Y - 2 ? 1 : 0);
                v = {};
                if (spill > 0.f)
                    Retain(n, donor, spill);
            }
        }

        void Inlet(int n, int step, float u) noexcept
        {
            const Cell& source = cells[n + step];
            if (u > 0.f && !m_wall[n] && !m_wall[n + step])
            {
                const float mass = Ratio * std::min(std::abs(step) == Plane ? Longitudinal : 48.f, u) * source.fill;
                Add(m_next[n], source, mass);
                if (step == -X)
                    Add(m_bottomFlux, source, mass);
            }
        }
    };

    inline void CheckPressureFaces()
    {
        const auto require = [](bool ok, const char* message)
        {
            if (!ok)
                throw std::runtime_error(message);
        };
        const auto closeTo = [](float value, float expected)
        { return std::abs(value - expected) <= 1.e-8f + .00001f * std::abs(expected); };
        const auto balanced = [](const PressureLoads& q)
        {
            return q.heave == 0 && q.pitch == 0 && q.roll == 0 && q.cargoX == 0 && q.cargoY == 0 && q.cargoZ == 0 &&
                   q.spin == 0;
        };

        // One wet voxel at (3,1,5). A ceiling advancing at 1 m/s and a
        // stationary box to starboard leave four open faces. With zero
        // neighbouring pressures the projection solves 4p = 1.
        Volume v;
        constexpr int n = Volume::Index(25, 10, 46);
        std::array<float, 16> pose{};
        pose[4] = 5.f;
        pose[5] = 2.f;
        pose[6] = 5.f;
        const Volume::Bodies body(pose, 0.f);
        v.cells[n].fill = 1.f;
        v.cells[n + Volume::X].vy = -1.f;
        v.m_wall[n + Volume::X] = Volume::HullWall;
        v.m_wall[n + 1] = Volume::CargoWall;
        v.Project();
        v.ReadPressure(body);
        const auto& q = v.loads;
        require(v.m_wet == 1 && std::abs(v.m_pressure[n] - .25f) < .0001f && v.cargoWet && q.heave > 0.f &&
                    q.pitch > 0.f && q.roll < 0.f && q.cargoX > 0.f && q.spin > 0.f,
                "moving wall did not generate the expected pressure reactions");

        // Change only the pressure head. A 5.5 m surface gives three steps
        // from this voxel to the first air node. Displacement is already paid.
        v.m_columns[46 * Volume::X + 25].height = 5.5f;
        v.m_pressure[n] = 3.f * Volume::Gravity;
        v.ReadPressure(body);
        require(v.cargoWet && balanced(q), "hydrostatic pressure counted twice");
        v.m_pressure[n] += .25f; // 15 kPa over 4 m^2 at rho = 1000 kg/m^3.
        v.ReadPressure(body);
        constexpr float hull = 30.f / 15680.f, box = 60.f / 23.595f;
        require(closeTo(q.heave, hull) && closeTo(q.pitch, 5.f * hull / 1849.f) && closeTo(q.roll, -3.f * hull / 81.f) &&
                    closeTo(q.cargoX, box) && q.cargoY == 0 && q.cargoZ == 0 && closeTo(q.spin, box / 1.084f),
                "hull and cargo face loads mixed or mis-scaled");

        // Reverse faces of the same owner cancel even when the pressure
        // itself is nonzero. Inactive air cannot retain a previous load.
        v.m_wall[n - Volume::X] = Volume::HullWall;
        v.m_wall[n - 1] = Volume::CargoWall;
        v.ReadPressure(body);
        require(v.cargoWet && balanced(q), "opposite pressure faces did not balance");
        v.m_wall[n - 1] = 0;
        v.ReadPressure(body);
        require(q.heave == 0 && q.pitch == 0 && q.roll == 0 && closeTo(q.cargoX, box),
                "cargo-only residual leaked into the hull");
        pose[4] = 46.f;
        v.ReadPressure(Volume::Bodies(pose, 0.f));
        require(!v.cargoWet && balanced(q), "clipped cargo retained a pressure force");

        // Longitudinal force on a pitched hull and a pitched box. Positive
        // tank Z has a negative projection on the box's transverse up axis.
        v.m_wall[n - Volume::X] = 0;
        v.m_wall[n + Volume::X] = 0;
        v.m_wall[n + 1] = 0;
        v.m_wall[n + Volume::Plane] = Volume::HullWall;
        v.m_wall[n - Volume::Plane] = Volume::CargoWall;
        pose[0] = -1.f;
        pose[1] = .3f;
        pose[4] = 2.f;
        v.ReadPressure(Volume::Bodies(pose, .4f));
        require(q.heave == 0 && closeTo(q.pitch, -2.f * hull / 1849.f) &&
                    closeTo(q.roll, 3.f * std::sin(.3f) * hull / 81.f) && closeTo(q.cargoZ, -box) &&
                    closeTo(q.spin, std::sin(.4f) * box / 1.084f),
                "longitudinal pressure projected onto the wrong axes");
        v.m_wall[n + Volume::Plane] = 0;
        v.m_wall[n - Volume::Plane] = 0;
        v.m_wall[n + Volume::X] = Volume::CargoWall;
        v.ReadPressure(Volume::Bodies(pose, .4f));
        require(closeTo(q.cargoY, box) && closeTo(q.spin, std::cos(.4f) * box / 1.084f),
                "vertical cargo pressure did not act about the box axis");
        v.cells[n].fill = 0.f;
        v.Project();
        v.ReadPressure(body);
        require(!v.cargoWet && balanced(q), "dry pressure face retained a force");
    }

    inline void CheckVolume()
    {
        const auto require = [](bool ok, const char* message)
        {
            if (!ok)
                throw std::runtime_error(message);
        };
        constexpr int n = Volume::Index(14, 16, 32);
        {
            // No sea, bodies, sources, gravity or boundaries in reach. An
            // isolated liquid packet must retain its mass and vector momentum.
            Volume v;
            v.cells[n] = {.25f, 3.f, 12.f, -6.f};
            v.Project();
            v.Advect();
            float mass = 0, px = 0, py = 0, pz = 0;
            for (const auto& c : v.cells)
            {
                mass += c.fill;
                px += c.fill * c.vx;
                py += c.fill * c.vy;
                pz += c.fill * c.vz;
            }
            require(std::abs(mass - .25f) < 1.e-6f && std::abs(px - .75f) < 1.e-5f &&
                    std::abs(py - 3.f) < 1.e-5f && std::abs(pz + 1.5f) < 1.e-5f, "lost 3D mass or momentum");
            require(v.cells[n + Volume::X].fill > .04f && v.cells[n - Volume::X].fill == 0.f &&
                    v.cells[n + 1].fill > .01f && v.cells[n - Volume::Plane].fill > .02f,
                    "isolated packet did not move along all three axes");
        }
        {
            Volume v;
            for (int k = -2; k <= 2; ++k)
                for (int j = -2; j <= 2; ++j)
                    for (int i = -2; i <= 2; ++i)
                        v.cells[n + Volume::Index(i, j, k)].fill = 1.f;
            v.cells[n] = {1.f, 8.f, -12.f, 10.f};
            v.Project();
            double before = 0, after = 0;
            for (int a = 0; a < v.m_wet; ++a)
            {
                const int cell = v.m_active[a];
                const float residual = v.Divergence(cell);
                const float rhsSquared = v.m_rhs[cell] * v.m_rhs[cell];
                const float residualSquared = residual * residual;
                before += static_cast<double>(rhsSquared);
                after += static_cast<double>(residualSquared);
            }
            std::cout << "Volume pressure cells, L2 divergence before/after (1/s): " << v.m_wet << ' '
                      << .5 * std::sqrt(before) << ' ' << .5 * std::sqrt(after) << '\n';
            require(v.m_wet == 125 && before > 1. && after < .01 * before, "ineffective 3D pressure projection");
            require(std::abs(v.cells[n + Volume::X].vx) > .01f, "missing transverse pressure response");
        }
        {
            Volume v;
            v.m_wall[n] = 1;
            v.cells[n] = {.75f, 2.f, -5.f, -3.f};
            v.Advect();
            Volume::Cell moved{};
            for (const auto& cell : v.cells)
                Volume::Add(moved, cell, cell.fill);
            require(v.cells[n].fill == 0.f && v.cells[n + 1].fill > .1f && v.cells[n - Volume::X].fill > .3f &&
                    std::abs(moved.fill - .75f) < 1.e-6f && std::abs(moved.vx - 1.5f) < 1.e-5f &&
                    std::abs(moved.vy + 3.75f) < 1.e-5f && std::abs(moved.vz + 2.25f) < 1.e-5f,
                    "swept body lost liquid or signed momentum");
        }
        {
            // Two opposing streams converge under an impermeable ceiling.
            // Account for the excess as lower-boundary flux, not a deck jet.
            Volume v;
            constexpr int c = Volume::Index(10, 1, 16);
            v.m_wall[c + Volume::X] = 1;
            v.cells[c] = {1.f, 0.f, 0.f, 0.f};
            v.cells[c - 1] = {1.f, 6.f, 0.f, 0.f};
            v.cells[c + 1] = {1.f, -6.f, 0.f, 0.f};
            v.m_faces[c - 1].x = 6.f;
            v.m_faces[c].x = -6.f;
            v.Advect();
            float mass = 0.f;
            for (const auto& cell : v.cells)
                mass += cell.fill;
            require(std::abs(mass - 2.8f) < 1.e-5f && std::abs(v.m_bottomFlux.fill + .2f) < 1.e-5f &&
                    v.cells[c + Volume::X].fill == 0.f && v.cells[c + 2 * Volume::X].fill == 0.f,
                    "lost liquid or leaked through rigid ceiling");
        }
        {
            // A bridge wing over a solid deck. The inlet along Z supplies
            // .2 cells, with room to escape only to the starboard side.
            Volume v;
            for (int step : {-1, Volume::X, -Volume::X, -Volume::Plane})
                v.m_wall[n + step] = 1;
            v.cells[n].fill = 1.f;
            v.cells[n + Volume::Plane] = {1.f, 0.f, 0.f, -12.f};
            v.m_faces[n].z = -12.f;
            v.Advect();
            Volume::Cell moved{};
            for (const auto& cell : v.cells)
                Volume::Add(moved, cell, cell.fill);
            require(std::abs(v.cells[n + 1].fill - .2f) < 1.e-5f && !v.m_hasTrapped &&
                    std::abs(moved.fill - v.m_bottomFlux.fill - 2.f) < 1.e-5f &&
                    v.m_bottomFlux.fill == 0.f && std::abs(moved.vz + 12.f) < 1.e-5f,
                    "pocket under bridge wing lost water or drained through steel");
        }
        {
            // A swept cell with every exit shut must retain its charge
            // until a wall moves, including all signed momentum components.
            Volume v;
            for (int step : {0, -1, 1, Volume::X, -Volume::X, Volume::Plane, -Volume::Plane})
                v.m_wall[n + step] = 1;
            v.cells[n] = {.75f, 2.f, -5.f, -3.f};
            v.Advect();
            require(v.m_hasTrapped && v.m_trapped[n].fill == .75f && v.m_bottomFlux.fill == 0.f,
                    "sealed swept cell lost its liquid");
            v.m_wall[n + 1] = 0;
            v.Advect();
            const auto& out = v.cells[n + 1];
            require(!v.m_hasTrapped && out.fill == .75f && out.vx == 2.f && out.vy == -5.f && out.vz == -3.f,
                    "reopened pocket lost liquid or momentum");
        }
        {
            Dynamics calm(0, 0);
            Volume v;
            v.Reset(calm, 0, 0);
            for (int tick = 1; tick <= 8; ++tick)
                v.Step(calm, 0, tick * Volume::Dt);
            for (int j = 0; j < Volume::Y; ++j)
            {
                const auto& q = v.cells[Volume::Index(8, j, 44)];
                require(std::abs(q.fill - (j < 10 ? 1.f : 0.f)) < .001f && std::abs(q.vy) < .01f,
                        "flat water drifted at rest");
            }
        }
    }
}
