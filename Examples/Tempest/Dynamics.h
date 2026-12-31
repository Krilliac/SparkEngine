#pragma once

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
        explicit Dynamics(float sea = 1, float wind = 1, float buoyancy = 1)
        {
            Simulation sim{sea, wind, buoyancy};
            m_pitch.reserve(50 * Hz + 1);
            m_pitch.push_back(0.f);
            m_frames.reserve(50 * Hz + 1);
            m_frames.push_back(sim.Frame());
            for (int tick = 1; tick <= 50 * Hz; ++tick)
            {
                sim.Step(static_cast<float>(tick) / Hz);
                m_pitch.push_back(sim.cargoPitch);
                m_frames.push_back(sim.Frame());
            }
        }

        [[nodiscard]] std::array<float, 16> Sample(float seconds) const noexcept
        {
            const float tick = (std::isfinite(seconds) ? std::clamp(seconds, 0.f, 50.f) : 0.f) * Hz;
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
            const float tick = (std::isfinite(seconds) ? std::clamp(seconds, 0.f, 50.f) : 0.f) * Hz;
            const auto i = static_cast<std::size_t>(tick);
            return i + 1 < m_pitch.size() ? std::lerp(m_pitch[i], m_pitch[i + 1], tick - float(i)) : m_pitch[i];
        }

      private:
        std::vector<float> m_pitch;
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

            // Keep in sync with SeaHeight and seaBreaker in Ocean.hlsli, including
            // encounter speed, bound harmonics and the asymmetric breaker profile.
            float Water(float x, float z, float t) const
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
                return sea * (swell + envelope * (25.5f * std::exp2(-crest * crest)
                                                - 4.6f * std::exp2(-trough * trough)));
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

            float Hull(float t, float air)
            {
                // Sample paired displacement columns at the waterplane. Draft
                // and freeboard are each 7 m. Subtract an equal share of weight
                // at each station so still water balances exactly at unit lift.
                float lift = 0.f, trim = 0.f, heel = 0.f, forward = 0.f, aft = 0.f;
                for (int station = -9; station <= 9; station += 2)
                {
                    const float z = 8.f * station;
                    const float beam = std::abs(station) == 9 ? 4.f : 8.f;
                    for (float x : {-beam, beam})
                    {
                        const Point p = World(x, 0.f, z);
                        const float depth = Water(p.x, p.z, t) - p.y;
                        const float displaced = std::clamp(1.f + depth / 7.f, 0.f, 2.f);
                        const float force = (buoyancy * displaced - 1.f) * (Gravity / 20.f);
                        lift += force;
                        trim += force * p.z;
                        heel -= force * p.x * std::cos(pitch);

                        // Water overtopping the moving deck fills two draining
                        // reservoirs. A steep crest submerges one end first.
                        const Point deck = World(x, 7.f, z);
                        float& inlet = z > 0 ? forward : aft;
                        inlet = std::max(inlet, Water(deck.x, deck.z, t) - deck.y);
                    }
                }
                bow = std::clamp(bow + Dt * (0.65f * forward - 0.85f * bow), 0.f, 1.f);
                stern = std::clamp(stern + Dt * (0.65f * aft - 0.85f * stern), 0.f, 1.f);
                wash = 0.5f * (bow + stern);

                // Torques per unit mass divided by squared radii of gyration.
                // Wind pressure on the topsides heels the ship to starboard.
                const float angularAccel = (heel + 0.0016f * air * air) / 81.f - 0.78f * rollRate;
                verticalRate += Dt * (lift - 1.08f * verticalRate);
                pitchRate += Dt * (trim / (43.f * 43.f) - 0.95f * pitchRate);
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
                float wet = 0.f, lift = 0.f, torque = 0.f;
                for (float z : {-6.05f, 0.f, 6.05f})
                {
                    for (float x : {-1.25f, 1.25f})
                    {
                        for (float y : {-1.3f, 1.3f})
                        {
                            const float dx = c * x - s * y, dy = s * x + c * y;
                            const float worldZ = box.z + cp * z - sp * dy;
                            const float depth = Water(box.x + dx, worldZ, t) - (box.y + cp * dy + sp * z);
                            if (depth <= 0.f)
                                continue;
                            const float rate = velocity.y + spin * dx * cp;
                            if (contact < 0)
                            {
                                contact = t;
                                hitX = box.x + dx;
                                hitZ = worldZ;
                                speed = std::max(0.f, -rate);
                            }
                            const float fraction = std::min(depth / 1.3f, 1.f) / 12.f;
                            const float force = fraction * (buoyancy * Gravity / 0.30f - 5.f * rate);
                            wet += fraction;
                            lift += force;
                            torque += force * dx * cp;
                        }
                    }
                }
                velocity.y += Dt * lift;
                spin += Dt * (torque / 1.084f - wet * 2.f * spin);
                velocity.x += Dt * wet * 4.f * (0.04f * air - velocity.x);
                velocity.z += Dt * wet * 4.f * (-6.f - velocity.z);
            }

            void Step(float t)
            {
                // A broadside squall is an external load. Release, departure and
                // entry times all emerge from the response to that load.
                const float phase = (t - 28.f) / 1.12f;
                const float air = wind * (14.f + 36.f * std::exp(-phase * phase));
                const float angularAccel = Hull(t - Dt, air);
                if (slide < 1.25f)
                    Deck(t, air, angularAccel);
                else
                    Free(t, air);
            }
        };
    };
}
