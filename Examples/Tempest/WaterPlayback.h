#pragma once

#include "Volume.h"
#include "Pressure.h"
#include <chrono>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>

namespace Tempest
{
    // Fixed ticks decouple physics from frame rate. Checkpoints include the
    // particle RNG and fluid momentum so backward seeks reproduce the same shot.
    class WaterPlayback
    {
        struct State
        {
            Volume water;
            Spray spray;
        };
        static constexpr int Interval = 5 * Fluid::Hz;
        static constexpr int End = 50 * Fluid::Hz;
        std::array<std::unique_ptr<State>, End / Interval> m_keys{};
        State m_state;
        int m_tick = -1;
        bool m_ready = false;
        float m_contact = -1.f;
        std::array<float, 4> m_inputs{};
        std::vector<float> m_left, m_right;

        void Snapshot(std::vector<float>& data) const
        {
            data.resize(Count);
            const auto& cells = m_state.water.cells;
            for (int i = 0; i < Volume::Count; ++i)
            {
                data[i] = cells[i].fill;
                data[2 * Volume::Count + i] = cells[i].vy;
            }
            m_state.spray.Raster(data.data() + Volume::Count);
        }

      public:
        static_assert(Volume::X == 48 && Volume::Y == 32 && Volume::Z == 88 && Fluid::Hz == 30);
        static constexpr int Count = 3 * Volume::Count;

        // Save complete solver state during a background pressure bake. The
        // dynamics contact record becomes available only after the last step.
        void Seed(const Volume& water, const Spray& spray, int frame, float sea, float wind,
                  float buoyancy, bool feedback)
        {
            if (frame < 0 || frame >= End || frame % Interval)
                return;
            if (!frame)
            {
                for (auto& key : m_keys)
                    key.reset();
                m_inputs = {sea, wind, buoyancy, float(feedback)};
                m_tick = -1;
            }
            m_keys[frame / Interval] = std::make_unique<State>(water, spray);
        }

        // Only the pending replacement uses a step budget. Never expose a
        // partially advanced pair of snapshots to Write.
        bool Prepare(const Dynamics& d, float sea, float wind, float buoyancy, bool feedback, float seconds,
                     bool verifyPressure = false, int budget = End)
        {
            const float target = std::clamp(seconds, 0.f, 50.f) * Fluid::Hz;
            const int left = std::min(int(target), End - 1);
            const std::array<float, 4> inputs{sea, wind, buoyancy, float(feedback)};
            if (inputs != m_inputs || !m_keys[0])
            {
                m_state.water.Reset(d, sea, 0.f);
                m_state.spray.Reset();
                Seed(m_state.water, m_state.spray, 0, sea, wind, buoyancy, feedback);
            }
            if (m_tick < 0)
            {
                m_contact = d.Sample(50.f)[8];
                m_state = *m_keys[0];
                m_tick = 0;
                m_ready = false;
            }
            if (m_ready && m_tick == left + 1)
                return true;
            m_ready = false;
            const int key = left / Interval;
            if (m_tick > left || (key * Interval > m_tick && m_keys[key]))
            {
                m_state = *m_keys[key];
                m_tick = key * Interval;
            }
            while (m_tick <= left)
            {
                if (budget-- <= 0)
                    return false;
                if (m_tick == left)
                    Snapshot(m_left);
                const float t = float(++m_tick) / Fluid::Hz;
                m_state.water.Step(d, sea, t);
                m_state.spray.Step(m_state.water, d, sea, wind, t);
                if (verifyPressure)
                {
                    const auto prior = d.Applied(float(m_tick - 1) / Fluid::Hz);
                    const auto actual = FilterPressure(prior, m_state.water, true, d.Sample(t)[8] >= 0);
                    if (actual != d.Applied(t))
                        throw std::runtime_error("3D playback pressure differs at tick " + std::to_string(m_tick));
                }
                if (m_tick % Interval == 0 && m_tick < End && !m_keys[m_tick / Interval])
                    m_keys[m_tick / Interval] = std::make_unique<State>(m_state);
            }
            Snapshot(m_right);
            m_ready = true;
            return true;
        }

        void Write(float seconds, float* out, bool spray) const noexcept
        {
            // Do not leak the first wet endpoint into pre-impact frames. If
            // contact lands exactly on a tick the following pair starts wet.
            const float t0 = float(m_tick - 1) / Fluid::Hz, t1 = float(m_tick) / Fluid::Hz;
            const float start = m_contact > t0 && m_contact <= t1 ? m_contact : t0;
            const float f = start < t1 ? std::clamp((seconds - start) / (t1 - start), 0.f, 1.f) : 0.f;
            for (int i = 0; i < Count; ++i)
                out[i] = m_left[i] + f * (m_right[i] - m_left[i]);
            if (!spray)
                std::fill_n(out + Volume::Count, Volume::Count, 0.f);
        }
    };

    inline void CheckPlayback()
    {
        const auto coupled = PressureDynamics();
        const Dynamics& storm = *coupled;
        WaterPlayback player;
        std::vector<float> data(WaterPlayback::Count), silent(data.size());
        const auto sample = [&](float t)
        {
            player.Prepare(storm, 1, 1, 1, true, t, true);
            player.Write(t, data.data(), true);
            if (!std::all_of(data.begin(), data.end(), [](float v) { return std::isfinite(v); }))
                throw std::runtime_error("Nonfinite 3D water upload");
        };
        const auto begin = std::chrono::steady_clock::now();
        int reentries = 0, ceiling = 0, overturnTicks = 0, maxSpan = 0;
        float crown = 0;
        const auto metrics = [&](float t)
        {
            sample(t);
            const auto pose = storm.Sample(t);
            int airGaps = 0;
            float highest = -20, bulk = -20;
            float peakUp = 0, peakSpray = 0;
            for (int k = 0; k < Volume::Z; ++k)
                for (int i = 0; i < Volume::X; ++i)
                {
                    bool wet = false, gap = false;
                    // Exclude the central hull and any cavity created by the cargo.
                    float column = -20;
                    const float x = 2.f * i - 47.f, z = 2.f * k - 87.f;
                    const bool open = std::abs(x) > 19.f && std::abs(x) < 39 && std::abs(z) < 79 &&
                                      (std::abs(x - pose[4]) > 6 || std::abs(z - pose[6]) > 8);
                    for (int j = 0; j < Volume::Y; ++j)
                    {
                        const int n = i + Volume::X * (j + Volume::Y * k);
                        const float fill = data[n], spray = data[Volume::Count + n];
                        if (fill < -0.0001f || fill > 1.0001f || spray < 0 || spray > 1.0001f)
                            throw std::runtime_error("Out-of-range volume fraction or spray");
                        if (j >= Volume::Y - 2 && fill >= .5f)
                            ++ceiling;
                        if (open)
                        {
                            column += 2 * fill;
                            bulk = std::max(bulk, column);
                            if (fill > .5f)
                                highest = std::max(highest, 2.f * j - 19);
                        }
                        if (pose[8] >= 0 && t - pose[8] < .8f && std::abs(x - pose[9]) < 9 &&
                            std::abs(z - pose[10]) < 9 && 2 * j - 19 > storm.ImpactSurface())
                            crown = std::max(crown, spray);
                        if (open && gap && fill > 0.5f)
                        {
                            ++airGaps;
                            gap = false;
                        }
                        wet |= fill > 0.5f;
                        gap |= wet && fill < 0.5f;
                        if (fill > 0.5f)
                            peakUp = std::max(peakUp, data[2 * Volume::Count + n]);
                        peakSpray = std::max(peakSpray, spray);
                    }
                }

            std::cout << "Peak wet voxel / equivalent column (m): " << highest << ' ' << bulk << ". Water at " << t << "s, vertical reentries outside hull, peak up m/s, peak spray: "
                      << airGaps << ' ' << peakUp << ' ' << peakSpray << std::endl;
            return peakSpray;
        };
        const float contact = storm.Sample(50.f)[8];
        const float dry = (std::ceil(contact * Fluid::Hz) - 1) / Fluid::Hz;
        sample(dry);
        const auto before = data;
        sample((dry + contact) * .5f);
        if (data != before)
            throw std::runtime_error("Pre-impact volume interpolation");
        metrics(29.8f);
        const float cargo = metrics(30.25f);
        // Inspect the actual uploaded volume at the starboard rail. A
        // height-field timing check alone misses early flooding in this pass.
        std::array<float, 3> arrival{};
        float crest = 0;
        std::vector<float> reference;
        for (int frame = 37 * Fluid::Hz; frame <= 44 * Fluid::Hz; ++frame)
        {
            const float t = float(frame) / Fluid::Hz;
            sample(t);
            const auto pose = storm.Sample(t);
            std::array<bool, Volume::X> overhang{};
            for (int k = 0; k < Volume::Z; ++k)
                for (int i = 0; i < Volume::X; ++i)
                {
                    if (data[Volume::Index(i, Volume::Y - 2, k)] >= .5f)
                        ++ceiling;
                    // Count liquid-air-liquid columns across the whole pass.
                    // Ignore the solid hull, cargo, and the boundary sponge.
                    const float x = 2.f * i - 47, z = 2.f * k - 87;
                    if (std::abs(x) <= 21 || std::abs(x) > 33 || std::abs(z) > 73)
                        continue;
                    if (std::abs(x - pose[4]) < 7 && std::abs(z - pose[6]) < 9)
                        continue;
                    if (data[Volume::Index(i, 0, k)] < .5f)
                        continue;
                    bool gap = false;
                    for (int j = 1; j < Volume::Y - 1; ++j)
                    {
                        if (data[Volume::Index(i, j, k)] < .5f)
                            gap = true;
                        else if (gap)
                        {
                            overhang[i] = true;
                            ++reentries;
                            break;
                        }
                    }
                }
            const int span = int(std::count(overhang.begin(), overhang.end(), true));
            maxSpan = std::max(maxSpan, span);
            if (span)
                ++overturnTicks;
            const Volume::Bodies bodies(storm, t);
            for (int station = 0; station < 3; ++station)
            {
                const int k = 75 - 32 * station;
                // Probe a metre above deck elevation, just outside the beam.
                const float z = float(2 * k - 87);
                for (int j = 1; j < Volume::Y; ++j)
                {
                    if (bodies.DeckY(17.f, float(2 * j - 19), z) < 1.f)
                        continue;
                    if (!arrival[station] && data[Volume::Index(32, j, k)] >= .5f)
                        arrival[station] = t;
                    break;
                }
            }
            if (frame == 40 * Fluid::Hz + 22)
            {
                sample(40.75f);
                reference = data;
            }
            if (frame % 15 == 0 && t >= 39 && t <= 43)
                crest = std::max(crest, metrics(t));
        }
        std::cout << "3D rail arrivals (+63, -1, -65 m): " << arrival[0] << ' ' << arrival[1]
                  << ' ' << arrival[2] << std::endl;
        sample(40.75f);
        if (data != reference)
            throw std::runtime_error("Seek changed the 3D upload");
        player.Write(40.75f, silent.data(), false);
        for (int n = 0; n < WaterPlayback::Count; ++n)
        {
            const bool spray = n >= Volume::Count && n < 2 * Volume::Count;
            if (silent[n] != (spray ? 0.f : reference[n]))
                throw std::runtime_error("Spray isolation changed water");
        }

        std::cout << "Local cargo spray / open reentries / ceiling contacts: " << crown << ' ' << reentries
                  << ' ' << ceiling << std::endl;
        std::cout << "Overturn ticks / maximum simultaneous transverse stations: " << overturnTicks
                  << ' ' << maxSpan << std::endl;
        if (arrival[0] < 38.f || arrival[1] - arrival[0] < .7f || arrival[2] - arrival[1] < .7f)
            throw std::runtime_error("3D rail arrival out of sequence");
        // A single disconnected wet cell is not a sustained breaking sheet.
        if (ceiling || !reentries || overturnTicks < Fluid::Hz || maxSpan < 3)
            throw std::runtime_error("Clipped breaker or no volumetric overturn");
        if (crown <= 0.f || cargo <= 0.f || crest <= 0.f)
            throw std::runtime_error("Missing simulated spray in rendered timeline");
        sample(39.5f);
        sample(40.75f);
        if (data != reference)
            throw std::runtime_error("Checkpoint replay changed 3D water");
        sample(50.f);
        std::cout << "All 1500 pressure steps matched playback. ";
        std::cout << "Playback and replay verified in "
                  << std::chrono::duration<double>(std::chrono::steady_clock::now() - begin).count() << " s\n";
    }
}
