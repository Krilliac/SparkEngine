#pragma once

#include "Spray.h"
#include <functional>
#include <memory>

namespace Tempest
{
    // Low-pass voxel entry/exit discontinuities before the 120 Hz integration.
    // A detached, dry body stops receiving pressure immediately.
    inline PressureLoads FilterPressure(PressureLoads a, const Volume& water, bool hull, bool cargo)
    {
        const auto& b = water.loads;
        const float slow = 1.f - std::exp(-1.f / (Fluid::Hz * .16f));
        const float fast = 1.f - std::exp(-1.f / (Fluid::Hz * .05f));
        PressureLoads p{};
        if (hull)
        {
            p.heave = std::lerp(a.heave, b.heave, slow);
            p.pitch = std::lerp(a.pitch, b.pitch, slow);
            p.roll = std::lerp(a.roll, b.roll, slow);
        }
        if (cargo && water.cargoWet)
        {
            p.cargoX = std::lerp(a.cargoX, b.cargoX, fast);
            p.cargoY = std::lerp(a.cargoY, b.cargoY, fast);
            p.cargoZ = std::lerp(a.cargoZ, b.cargoZ, fast);
            p.spin = std::lerp(a.spin, b.spin, fast);
        }
        return p;
    }

    // Observe the initial state and each completed 30 Hz tick. The observer
    // runs synchronously and can unwind this private simulation on cancellation.
    using WaterCheckpoint = std::function<void(const Volume&, const Spray&, int)>;

    inline std::unique_ptr<Dynamics> PressureDynamics(float sea = 1, float wind = 1, float buoyancy = 1,
                                                      bool feedback = true, bool hullPressure = true,
                                                      bool cargoPressure = true, const WaterCheckpoint& checkpoint = {})
    {
        const bool coupled = feedback && (hullPressure || cargoPressure);
        if (!coupled && !checkpoint)
            return std::make_unique<Dynamics>(sea, wind, buoyancy, feedback);

        Volume water;
        Spray spray;
        auto advance = [&](const Dynamics& d, int frame)
        {
            if (!frame)
            {
                water.Reset(d, sea, 0.f);
                spray.Reset();
            }
            else
            {
                const float t = float(frame) / Fluid::Hz;
                water.Step(d, sea, t);
                spray.Step(water, d, sea, wind, t);
            }
            if (checkpoint)
                checkpoint(water, spray, frame);
        };
        if (!coupled)
        {
            // Keep the uncoupled trajectory's sampling rules. Passing even a
            // zero-load pressure callback would change its tick rounding.
            auto dynamics = std::make_unique<Dynamics>(sea, wind, buoyancy, feedback);
            for (int frame = 0; frame <= 50 * Fluid::Hz; ++frame)
                advance(*dynamics, frame);
            return dynamics;
        }

        PressureLoads filtered{};
        auto update = [&](const Dynamics& d, int frame) -> PressureLoads
        {
            advance(d, frame);
            if (!frame)
                return {};
            const float t = float(frame) / Fluid::Hz;
            filtered = FilterPressure(filtered, water, hullPressure, cargoPressure && d.Sample(t)[8] >= 0);
            return filtered;
        };
        return std::make_unique<Dynamics>(sea, wind, buoyancy, feedback, true, update);
    }
}
