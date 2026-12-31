#pragma once

#include "Pressure.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <string>

namespace Tempest
{
    namespace PressureCheck
    {
        constexpr int Hz = 120;
        using Axes = std::array<float, 7>;
        using Pose = std::array<float, 16>;

        enum class Mode
        {
            HullOnly,
            CargoOnly,
            Combined
        };

        inline Axes Loads(const Dynamics& d, float t)
        {
            const auto a = d.Applied(t);
            return {a.heave, a.pitch, a.roll, a.cargoX, a.cargoY, a.cargoZ, a.spin};
        }

        // Keep the incident sea, wind, shallow-water feedback and lashing model
        // identical. Only one body's pressure feedback differs in each pair.
        inline void Compare(const Dynamics& run, const Dynamics& control, Mode mode)
        {
            const float contact = run.Sample(50.f)[8];
            if (!(contact > 26.f && contact < 32.f))
                throw std::runtime_error("Pressure run missed cargo entry");
            const bool cargo = mode != Mode::HullOnly;
            const int start = cargo ? 3 : 0, end = cargo ? 7 : 3;
            Axes peak{}, response{};
            float first = -1.f;
            Pose previous = run.Sample(0.f);
            for (int tick = 0; tick <= 50 * Hz; ++tick)
            {
                const float t = float(tick) / Hz;
                const auto load = Loads(run, t), base = Loads(control, t);
                const auto pose = run.Sample(t), ref = control.Sample(t);
                for (float value : pose)
                    if (!std::isfinite(value))
                        throw std::runtime_error("Nonfinite pressure trajectory");
                if (!(std::abs(pose[0]) < 30 && std::abs(pose[1]) < 1 && std::abs(pose[2]) < 1 &&
                      std::abs(run.CargoPitch(t)) < 1 && std::abs(pose[7]) < 100 && std::abs(pose[4]) < 500 &&
                      std::abs(pose[5]) < 500 && std::abs(pose[6]) < 500 && std::abs(pose[7] - previous[7]) * Hz < 15 &&
                      std::hypot(pose[4] - previous[4], pose[5] - previous[5], pose[6] - previous[6]) * Hz < 60))
                    throw std::runtime_error("Unstable hull or freight under pressure");
                previous = pose;
                // A projection at t can affect only subsequent integration steps.
                if (first < 0 && (pose != ref || run.CargoPitch(t) != control.CargoPitch(t)))
                    throw std::runtime_error("Trajectory diverged before first pressure step");

                for (int i = 0; i < 7; ++i)
                {
                    constexpr Axes limits{2.45f, .03f, .08f, 9.81f, 9.81f, 9.81f, 6.f};
                    if (!(std::abs(load[i]) <= limits[i]))
                        throw std::runtime_error("Invalid pressure acceleration");
                    if (i < start || i >= end)
                    {
                        if (mode != Mode::Combined && load[i] != 0)
                            throw std::runtime_error("Disabled pressure channel still active");
                        continue;
                    }
                    if (base[i] != 0)
                        throw std::runtime_error("Unexpected pressure in control");
                    if (load[i] != 0 && first < 0)
                        first = t;
                    // Measure hull motion before entry and freight motion in
                    // the first four seconds after it, avoiding late drift.
                    if (t <= contact + (cargo ? 4.f : 0.f))
                    {
                        const int k = cargo ? i + 1 : i;
                        peak[i] = std::max(peak[i], std::abs(load[i]));
                        response[i] = std::max(response[i], std::abs(pose[k] - ref[k]));
                    }
                }
                if (first < 0 && load != base)
                    throw std::runtime_error("Pressure history diverged before cargo feedback");
            }

            std::cout << (mode == Mode::Combined ? "Combined cargo"
                          : cargo                ? "Cargo only"
                                                 : "Hull only")
                      << " pressure onset (s) " << first << ", peak acceleration / displacement (SI)";
            for (int i = start; i < end; ++i)
                std::cout << ' ' << peak[i] << '/' << response[i];
            std::cout << std::endl;
            if (!(first >= (cargo ? contact : 1.f / Fluid::Hz)))
                throw std::runtime_error("Missing or premature pressure feedback");
            constexpr Axes minimum{.001f, .00001f, .00001f, .001f, .001f, .001f, .0001f};
            constexpr const char* names[]{"heave", "pitch", "roll", "cargo x", "cargo y", "cargo z", "cargo spin"};
            for (int i = start; i < end; ++i)
                if (peak[i] <= minimum[i] || response[i] <= minimum[i])
                    throw std::runtime_error(std::string("Insufficient pressure response in ") + names[i]);
        }

        // A known load isolates the sign, units and application time of each
        // acceleration. At 35 s the cargo is free and the breaker has yet to arrive.
        inline void Pulse(const Dynamics& shallow)
        {
            constexpr int frame = 35 * Fluid::Hz;
            constexpr PressureLoads pulse{1.5f, -.02f, .05f, -5.f, 7.f, -4.f, 3.f};
            const Dynamics driven(1, 1, 1, true, true,
                                  [&](const Dynamics&, int tick) { return tick == frame ? pulse : PressureLoads{}; });
            constexpr float t = float(frame) / Fluid::Hz;
            if (driven.Sample(t) != shallow.Sample(t) || shallow.Sample(t)[8] < 0)
                throw std::runtime_error("Pressure pulse did not start from identical free cargo");
            // Hull integrates velocity then position. Freight updates velocity
            // after moving, so its first displacement is one tick later.
            const auto check = [&](int axis, int steps, float acceleration)
            {
                const float time = float(35 * Hz + steps) / Hz;
                const float delta = driven.Sample(time)[axis] - shallow.Sample(time)[axis];
                const float expected = acceleration / (Hz * Hz);
                // Allow position quantization and one step of horizontal air drag.
                if (!(std::abs(delta - expected) <= .04f * std::abs(expected)))
                    throw std::runtime_error("Wrong pressure impulse on pose axis " + std::to_string(axis));
            };
            check(0, 1, pulse.heave);
            check(1, 1, pulse.pitch);
            check(2, 1, pulse.roll);
            for (int i = 4; i <= 7; ++i)
                check(i, 1, 0.f);
            check(4, 2, pulse.cargoX);
            check(5, 2, pulse.cargoY);
            check(6, 2, pulse.cargoZ);
            check(7, 2, pulse.spin);
        }

        // Re-integrate the recorded load stream without a fourth volume bake.
        // Seek backwards to compare every pose, including the impact records.
        inline void Replay(const Dynamics& run)
        {
            const Dynamics replay(1, 1, 1, true, true,
                                  [&](const Dynamics&, int frame) { return run.Applied(float(frame) / Fluid::Hz); });
            for (int tick = 50 * Hz; tick >= 0; --tick)
            {
                const float t = float(tick) / Hz;
                if (replay.Sample(t) != run.Sample(t) || replay.CargoPitch(t) != run.CargoPitch(t) ||
                    Loads(replay, t) != Loads(run, t))
                    throw std::runtime_error("Pressure replay changed the trajectory or loads");
            }
            if (replay.ImpactSurface() != run.ImpactSurface())
                throw std::runtime_error("Pressure replay changed the impact surface");
        }
    } // namespace PressureCheck

    inline void CheckPressure()
    {
        using namespace PressureCheck;
        // A zero callback uses the same exact-tick snapping as a live solve.
        // Check it against the shallow path wherever both clocks agree.
        const Dynamics zero(1, 1, 1, true, true, [](const Dynamics& d, int step)
        {
            if (step == 0 || step == 700)
            {
                std::array<float, Dynamics::DeckCount> now{}, future{};
                d.Deck(float(step) / Fluid::Hz, now.data());
                d.Deck(50.f, future.data());
                if (now != future)
                    throw std::runtime_error("Callback read future deck history");
            }
            return PressureLoads{};
        });
        {
            const auto shallow = PressureDynamics(1, 1, 1, true, false, false);
            for (int tick = 0; tick <= 50 * Hz; ++tick)
            {
                const float t = float(tick) / Hz;
                if (Loads(*shallow, t) != Axes{} || (t * Hz == tick && (zero.Sample(t) != shallow->Sample(t) ||
                                                                        zero.CargoPitch(t) != shallow->CargoPitch(t))))
                    throw std::runtime_error("Zero load changed the shallow trajectory");
            }
        }
        Pulse(zero);
        const auto hull = PressureDynamics(1, 1, 1, true, true, false);
        Compare(*hull, zero, Mode::HullOnly);
        {
            const auto cargo = PressureDynamics(1, 1, 1, true, false, true);
            Compare(*cargo, zero, Mode::CargoOnly);
        }
        const auto run = PressureDynamics();
        Compare(*run, *hull, Mode::Combined);
        Replay(*run);
        std::cout << "Pressure trajectories and load replay verified at 120 Hz\n";
    }
} // namespace Tempest
