#pragma once

namespace Tempest
{
    // One projection tick of accelerations, in m/s^2 and rad/s^2. Positive
    // pitch lifts the bow (+Z), positive roll lowers starboard (+X). Cargo
    // translation is in the tank frame and spin is about the box's local +Z.
    struct PressureLoads
    {
        bool operator==(const PressureLoads&) const = default;
        float heave{}, pitch{}, roll{}, cargoX{}, cargoY{}, cargoZ{}, spin{};
    };
}
