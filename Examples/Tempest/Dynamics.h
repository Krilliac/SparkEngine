#pragma once

#include "Fluid.h"
#include "PressureLoads.h"
#include <functional>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <vector>

namespace Tempest
{
    // Ship-relative metres. Bake once per settings change so seeking, capture and
    // playback all use the same trajectory. Concurrent reads allocate nothing.
    struct Dynamics
    {
        using PressureStep = std::function<PressureLoads(const Dynamics&, int)>;
        explicit Dynamics(float sea = 1, float wind = 1, float buoyancy = 1,
                          bool feedback = true, bool cargoFeedback = true, PressureStep pressure = {})
        {
            Simulation sim{sea, wind, buoyancy, feedback, feedback && cargoFeedback, Fluid(sea)};
            m_heights.reserve((50 * Fluid::Hz + 1) * Fluid::Count);
            sim.fluid.Append(m_heights);
            m_deck.reserve(50 * Fluid::Hz + 1);
            m_deck.emplace_back();
            m_pitch.reserve(50 * Hz + 1);
            m_pitch.push_back(0.f);
            m_frames.reserve(50 * Hz + 1);
            m_frames.push_back(sim.Frame());
            // Pressure from completed poses at t drives [t,t+1/30).
            auto project = [&](int frame)
            {
                m_impactSurface = sim.hitSurface;
                sim.load3D = pressure(*this, frame);
                m_pressure.push_back(sim.load3D);
            };
            if (pressure)
            {
                m_coupled = true;
                m_pressure.reserve(50 * Fluid::Hz + 1);
                project(0);
            }
            for (int tick = 1; tick <= 50 * Hz; ++tick)
            {
                sim.Step(static_cast<float>(tick) / Hz);
                if (tick % (Hz / Fluid::Hz) == 0)
                {
                    const bool firstWet = sim.cargoFeedback && sim.contact >= 0.f && m_contactFrame < 0;
                    if (firstWet)
                    {
                        m_contactFrame = tick / (Hz / Fluid::Hz) - 1;
                        m_contactTime = sim.contact;
                        m_withoutCargo.resize(Fluid::Count);
                    }
                    sim.fluid.Advance(firstWet ? m_withoutCargo.data() : nullptr);
                    sim.fluid.Append(m_heights);
                    m_deck.push_back(sim.WashProfile(m_deck.back(), float(tick) / Hz));
                }
                m_pitch.push_back(sim.cargoPitch);
                m_frames.push_back(sim.Frame());
                if (pressure && tick % (Hz / Fluid::Hz) == 0)
                    project(tick / (Hz / Fluid::Hz));
            }
            m_impactSurface = sim.hitSurface;
        }

        [[nodiscard]] PressureLoads Applied(float seconds) const noexcept
        {
            if (m_pressure.empty())
                return {};
            const auto i = std::min(std::size_t(Ticks(seconds, Fluid::Hz)), m_pressure.size() - 1);
            return m_pressure[i];
        }

        // Total water height read by the first wet cargo probe. Valid on contact.
        [[nodiscard]] float ImpactSurface() const noexcept { return m_impactSurface; }

        // Row-major 80 x 128 perturbation field in metres, excluding incident swell.
        void Surface(float seconds, float* output) const noexcept
        {
            const float tick = Ticks(seconds, Fluid::Hz);
            const auto frame = static_cast<int>(tick);
            const float* a = m_heights.data() + frame * Fluid::Count;
            const float* b = std::size_t(frame + 1) < m_heights.size() / Fluid::Count ? a + Fluid::Count : a;
            const float blend = tick - frame;
            // During the first wet interval, interpolate the hull-only field
            // independently so no cargo disturbance appears before contact.
            if (frame == m_contactFrame)
            {
                const float remaining = (frame + 1.f) / Fluid::Hz - m_contactTime;
                const float ramp = remaining > 0.f ? std::clamp((seconds - m_contactTime) / remaining, 0.f, 1.f) : 0.f;
                for (int i = 0; i < Fluid::Count; ++i)
                {
                    const float base = m_withoutCargo[i];
                    output[i] = a[i] + blend * (base - a[i]) + ramp * (b[i] - base);
                }
                return;
            }
            for (int i = 0; i < Fluid::Count; ++i)
                output[i] = a[i] + blend * (b[i] - a[i]);
        }

        [[nodiscard]] std::array<float, 16> Sample(float seconds) const noexcept
        {
            const float tick = Ticks(seconds, Hz);
            const auto i = static_cast<std::size_t>(tick);
            auto frame = m_frames[i];
            if (i + 1 < m_frames.size())
            {
                const float fraction = tick - static_cast<float>(i);
                // Impact and break records are latched at a tick, never interpolated
                // through the -1 sentinel or exposed before the event.
                for (std::size_t j = 0; j < frame.size(); ++j)
                    if (j < 8 || j > 12)
                        frame[j] = std::lerp(frame[j], m_frames[i + 1][j], fraction);
            }
            return frame;
        }

        [[nodiscard]] float CargoPitch(float seconds) const noexcept
        {
            const float tick = Ticks(seconds, Hz);
            const auto i = static_cast<std::size_t>(tick);
            return i + 1 < m_pitch.size() ? std::lerp(m_pitch[i], m_pitch[i + 1], tick - float(i)) : m_pitch[i];
        }

        // Ship.hlsli reads cross-sections now and both rails over 1.7 s of free fall.
        static constexpr int Stations = 41;
        static constexpr int History = 51;
        static constexpr int DeckCount = Stations * (3 + 2 * History);
        void Deck(float seconds, float* output) const noexcept
        {
            const float end = float(m_deck.size() - 1) / Fluid::Hz;
            const float time = std::isfinite(seconds) ? std::clamp(seconds, 0.f, end) : 0.f;
            for (int age = 0; age <= History; ++age)
            {
                const float tick = std::max(0.f, time - float(age) / Fluid::Hz) * Fluid::Hz;
                const auto index = static_cast<std::size_t>(tick);
                const auto& a = m_deck[index];
                const auto& b = m_deck[std::min(index + 1, m_deck.size() - 1)];
                for (int i = 0; i < Stations; ++i)
                    for (int lane = 0; lane < 3; lane += age ? 2 : 1)
                    {
                        const int k = i * 3 + lane;
                        *output++ = std::lerp(a[k], b[k], tick - float(index));
                    }
            }
        }

        // Keep in sync with SeaHeight and seaBreaker in Ocean.hlsli, including
        // encounter speed, bound harmonics and the asymmetric breaker profile.
        static float Sea(float x, float z, float t)
        {
            const auto wave = [](float phase)
            {
                const float s = std::sin(phase);
                return s + 0.22f * (s * s - 0.5f);
            };
            const float swell = 2.45f * wave(0.009f * x + 0.049f * z + 0.993f * t + 2.1f)
                              + 1.75f * wave(-0.043f * x + 0.072f * z + 1.339f * t + 4.7f)
                              + 1.10f * wave(0.109f * x + 0.095f * z + 1.761f * t + 0.5f)
                              + 0.60f * wave(-0.089f * x + 0.260f * z + 3.202f * t + 2.8f);
            const float age = t - 41.f;
            const float q = z - 0.10f * x + 40.f * age + 2.6f * std::sin(0.052f * x + 0.76f * age)
                          + 0.7f * std::sin(0.148f * x - 1.25f * age);
            const float crest = q / (q < 0 ? 17.f : 36.f);
            const float trough = (q + 37.f) / 21.f;
            const float envelope = std::exp2(-age * age / 61.f - x * x / 58000.f);
            return (swell + envelope * (25.5f * std::exp2(-crest * crest)
                                            - 4.6f * std::exp2(-trough * trough)));
        }

        static float Air(float t)
        {
            const float phase = (t - 28.f) / 1.12f;
            return 14.f + 36.f * std::exp(-phase * phase);
        }

      private:
        using Profile = std::array<float, Stations * 3>;
        bool m_coupled = false;
        std::vector<PressureLoads> m_pressure;
        float Ticks(float seconds, int rate) const noexcept
        {
            const float tick = (std::isfinite(seconds) ? std::clamp(seconds, 0.f, 50.f) : 0.f) * rate;
            if (!m_coupled)
                return tick;
            const float nearest = std::round(tick);
            const float end = float((m_frames.size() - 1) / (Hz / rate));
            return std::min(end, seconds == nearest / rate ? nearest : tick);
        }
        std::vector<Profile> m_deck;
        float m_impactSurface{};
        int m_contactFrame = -1;
        float m_contactTime{};
        std::vector<float> m_pitch, m_heights, m_withoutCargo;
        static constexpr int Hz = 120;
        static constexpr float Dt = 1.f / Hz;
        static constexpr float Gravity = 9.81f;
        std::vector<std::array<float, 16>> m_frames;

        struct Point
        {
            float x, y, z;
        };

        struct Simulation
        {
            float sea, wind, buoyancy;
            bool feedback, cargoFeedback;
            Fluid fluid;
            PressureLoads load3D{};
            std::array<float, 20> hullVolume{};
            std::array<float, 12> cargoVolume{};
            float hitSurface{};
            float heave{}, pitch{}, roll{}, verticalRate{}, pitchRate{}, rollRate{};
            float wash{}, bow{}, stern{};
            float cargoPitch{}, slide{}, slideRate{}, angle{}, spin{}, damage{};
            Point box{11.25f, 16.1f, 10.f}, velocity{};
            float broken = -1.f, contact = -1.f, hitX{}, hitZ{}, speed{};

            std::array<float, 16> Frame() const noexcept
            {
                return {heave, pitch, roll, wash, box.x, box.y, box.z, angle,
                        contact, hitX, hitZ, speed, broken, damage, bow, stern};
            }

            float Water(float x, float z, float t) const
            {
                return sea * Sea(x, z, t);
            }

            // Inverse of the shader's world-to-hull transform. Positive pitch
            // raises the bow (+Z), positive roll lowers starboard (+X).
            Point World(float x, float y, float z) const
            {
                const float up = y * std::cos(roll) - x * std::sin(roll);
                return {x * std::cos(roll) + y * std::sin(roll),
                        heave + up * std::cos(pitch) + z * std::sin(pitch),
                        z * std::cos(pitch) - up * std::sin(pitch)};
            }

            // Material derivative of the incident profile along the mean current,
            // plus the grid's vertical velocity from horizontal convergence.
            Fluid::Cell WaterState(float x, float z, float t, float air) const
            {
                auto water = fluid.Sample(x, z);
                const float incident = Water(x, z, t);
                water.h += incident;
                water.x += 0.04f * air;
                const float next = Water(x, z - 6.f * sea * Dt, t + Dt);
                water.up = std::clamp(water.up + (next - incident) / Dt, -8.f, 8.f);
                return water;
            }

            // The two reservoirs already apply the load. Reconstruct the visible
            // film from local overtopping without exchanging that mass twice.
            Profile WashProfile(Profile depth, float t) const
            {
                constexpr float dt = 1.f / Fluid::Hz;
                for (int i = 0; i < Stations; ++i)
                {
                    const float z = 4.f * i - 80.f;
                    const float bowTaper = std::max(0.f, (z - 44.f) / 36.f);
                    const float aftTaper = std::max(0.f, (-z - 59.f) / 21.f);
                    const float rail = 14.f - 13.65f * bowTaper * bowTaper - 4.25f * aftTaper * aftTaper;
                    for (int lane = 0; lane < 3; ++lane)
                    {
                        const Point p = World((lane - 1) * rail, 7.f, z);
                        const float surface = Water(p.x, p.z, t) + fluid.Sample(p.x, p.z).h;
                        const float inlet = std::max(0.f, surface - p.y);
                        float& level = depth[i * 3 + lane];
                        level = std::clamp(level + dt * (0.65f * inlet - 0.85f * level), 0.f, 1.f);
                    }
                }
                return depth;
            }

            void Reservoir(float& level, float inlet, float z)
            {
                const float old = level;
                level = std::clamp(old + Dt * (0.65f * inlet - 0.85f * old), 0.f, 1.f);
                // A 100 m^2 catchment per end. Return drainage to the two rails.
                if (feedback && level != old)
                    for (float x : {-13.f, 13.f})
                    {
                        const Point rail = World(x, 7.f, z);
                        fluid.Exchange(rail.x, rail.z, (old - level) * 50.f, 0.f, 0.f, 4, 8);
                    }
            }

            float Hull(float t, float air)
            {
                // Sample paired displacement columns at the waterplane. Draft
                // and freeboard are each 7 m. Subtract an equal share of weight
                // at each station so still water balances exactly at unit lift.
                float lift = 0.f, trim = 0.f, heel = 0.f, forward = 0.f, aft = 0.f;
                int panel = 0;
                constexpr float panelArea = 112.f; // 16 m station spacing, 7 m effective half-beam
                for (int station = -9; station <= 9; station += 2)
                {
                    const float z = 8.f * station;
                    const float beam = std::abs(station) == 9 ? 4.f : 8.f;
                    for (float x : {-beam, beam})
                    {
                        const Point p = World(x, 0.f, z);
                        const auto water = WaterState(p.x, p.z, t, air);
                        const float draft = std::clamp(7.f + water.h - p.y, 0.f, 14.f);
                        const float wet = std::min(1.f, draft / 7.f);
                        const float arm = p.x * std::cos(pitch);
                        const float rate = verticalRate + p.z * pitchRate - arm * rollRate;
                        const float force = ((buoyancy * draft / 7.f - 1.f) * Gravity
                                           + 0.10f * wet * (water.up - rate)) / 20.f;
                        // Horizontal drag acts at mid-draft. Surge and sway are
                        // constrained by the vessel frame, but its moments remain.
                        const float dragX = 0.07f * wet * (water.x + 3.5f * rollRate);
                        const float dragZ = 0.045f * wet * (water.z - 3.5f * pitchRate);
                        lift += force;
                        trim += force * p.z + 3.5f * dragZ / 20.f;
                        heel -= force * arm + 3.5f * dragX / 20.f;
                        const float volume = draft * panelArea;
                        if (feedback && t > 0.f)
                        {
                            const float reaction = -Dt * 7.f * panelArea;
                            fluid.Exchange(p.x, p.z, volume - hullVolume[panel], reaction * dragX,
                                           reaction * dragZ, 9, 8);
                        }
                        hullVolume[panel++] = volume;

                        const Point deck = World(x, 7.f, z);
                        float& inlet = z > 0 ? forward : aft;
                        const float surface = Water(deck.x, deck.z, t) + fluid.Sample(deck.x, deck.z).h;
                        inlet = std::max(inlet, surface - deck.y);
                    }
                }
                Reservoir(bow, forward, 48.f);
                Reservoir(stern, aft, -48.f);
                wash = 0.5f * (bow + stern);
                const float load = Gravity * 100.f / (20.f * panelArea * 7.f);
                lift -= load * (bow + stern);
                trim -= load * 48.f * (bow - stern);

                // Torques per unit mass divided by squared radii of gyration.
                // Wind pressure on the topsides heels the ship to starboard.
                const float angularAccel = (heel + 0.0016f * air * air) / 81.f - 0.70f * rollRate + load3D.roll;
                verticalRate += Dt * (lift - 0.98f * verticalRate + load3D.heave);
                pitchRate += Dt * (trim / (43.f * 43.f) - 0.85f * pitchRate + load3D.pitch);
                rollRate += Dt * angularAccel;
                heave += Dt * verticalRate;
                pitch += Dt * pitchRate;
                roll += Dt * rollRate;
                return angularAccel;
            }

            void Deck(float t, float air, float angularAccel)
            {
                // Broadside drag on a lightly loaded container, gravity along
                // the deck and inertia at the height of the freight stack.
                const float relative = air - slideRate;
                const float shear = 0.0029f * relative * std::abs(relative)
                                  + Gravity * std::sin(roll) * std::cos(pitch) - 16.1f * angularAccel;
                if (broken < 0)
                {
                    // Accumulate overload beyond the lashing's proof load.
                    damage = std::min(1.f, damage + Dt * 5.f * std::max(0.f, std::abs(shear) - 3.f));
                    if (damage >= 1.f)
                        broken = t;
                }
                if (broken >= 0)
                {
                    // Neighbouring boxes block travel inboard. Wet steel slides
                    // until the centre of mass passes the 12.5 m support edge.
                    slideRate = std::max(0.f, slideRate + Dt * (shear - 0.11f * Gravity));
                    slide += Dt * slideRate;
                }
                const Point next = World(11.25f + slide, 16.1f, 10.f);
                velocity = {(next.x - box.x) / Dt, (next.y - box.y) / Dt, (next.z - box.z) / Dt};
                box = next;
                angle = -roll;
                cargoPitch = pitch;
                if (slide >= 1.25f)
                    spin = -rollRate - 0.46f * slideRate;
            }

            void Free(float t, float air)
            {
                // Integrate gravity and drag from the last deck velocity. The
                // long axis retains departure pitch, with free roll about it.
                const float relative = air - velocity.x;
                velocity.x += Dt * 0.0029f * relative * std::abs(relative);
                velocity.y -= Dt * Gravity;
                box.x += Dt * velocity.x;
                box.y += Dt * velocity.y;
                box.z += Dt * velocity.z;
                angle += Dt * spin;

                // Twelve probes on the rotated box. Each represents a 1.3 m
                // layer of cargo. Local damping and off-centre lift arrest spin.
                const float c = std::cos(angle), s = std::sin(angle);
                const float cp = std::cos(cargoPitch), sp = std::sin(cargoPitch);
                float wet = 0.f, lift = 0.f, torque = 0.f, dragX = 0.f, dragZ = 0.f;
                int probe = 0;
                constexpr float boxVolume = 12.1f * 2.5f * 2.6f;
                for (float z : {-6.05f, 0.f, 6.05f})
                {
                    for (float x : {-1.25f, 1.25f})
                    {
                        for (float y : {-1.3f, 1.3f})
                        {
                            const float dx = c * x - s * y, dy = s * x + c * y;
                            const float worldZ = box.z + cp * z - sp * dy;
                            const auto water = WaterState(box.x + dx, worldZ, t, air);
                            const float depth = water.h - (box.y + cp * dy + sp * z);
                            const float fraction = std::clamp(depth / 1.3f, 0.f, 1.f) / 12.f;
                            const float volume = fraction * boxVolume;
                            const float displaced = volume - cargoVolume[probe];
                            cargoVolume[probe++] = volume;

                            // Wetting pushes water out. A drying probe must also
                            // withdraw its previous displacement, even in midair.
                            const float ax = fraction * 4.f * (water.x - velocity.x);
                            const float az = fraction * 4.f * (water.z - velocity.z);
                            if (cargoFeedback && (fraction > 0.f || displaced != 0.f))
                            {
                                const float reaction = -Dt * 0.30f * boxVolume;
                                fluid.Exchange(box.x + dx, worldZ, displaced, reaction * ax, reaction * az, 3, 3, true);
                            }
                            if (fraction == 0.f)
                                continue;
                            const float rate = velocity.y + spin * dx * cp;
                            if (contact < 0)
                            {
                                contact = t;
                                hitX = box.x + dx;
                                hitZ = worldZ;
                                hitSurface = water.h;
                                speed = std::max(0.f, -rate);
                            }
                            const float force = fraction * (buoyancy * Gravity / 0.30f - 5.f * (rate - water.up));
                            wet += fraction;
                            lift += force;
                            torque += force * dx * cp;
                            dragX += ax;
                            dragZ += az;
                        }
                    }
                }
                velocity.y += Dt * (lift + load3D.cargoY);
                spin += Dt * (torque / 1.084f - wet * 2.f * spin + load3D.spin);
                velocity.x += Dt * (dragX + load3D.cargoX);
                velocity.z += Dt * (dragZ + load3D.cargoZ);
            }

            void Step(float t)
            {
                // A broadside squall is an external load. Release, departure and
                // entry times all emerge from the response to that load.
                const float air = wind * Air(t);
                const float angularAccel = Hull(t - Dt, air);
                if (slide < 1.25f)
                    Deck(t, air, angularAccel);
                else
                    Free(t, air);
            }
        };
    };
}
