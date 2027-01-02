/**
 * @file Meridian.h
 * @brief Six-notch linked dials in the Sun Court.
 */
#pragma once

#include <array>
#include <cstdint>
#include <optional>

namespace ShowcaseMeridian
{
    using Dials = std::array<unsigned, 3>;
    // Each chart has an optimal solution of length two, five or seven.
    inline constexpr std::array<Dials, 3> Charts{{{5, 4, 5}, {2, 3, 3}, {1, 1, 2}}};
    inline constexpr unsigned Notches = 6;
    inline constexpr float Degrees = 360.0f / Notches;

    /// Chart zero is the idle gallery. The floor index and three needle transforms
    /// carry this complete state through an ordinary ECS save, including a solved chart.
    struct Calibration
    {
        unsigned chart{};
        Dials dials{};

        bool Solved() const { return chart != 0 && dials == Dials{}; }

        /// Return the first move of a shortest solution. Order commutes, so only
        /// six counts per dial need consideration. Used only on a hint request.
        std::optional<unsigned> Hint() const
        {
            if (chart == 0 || Solved())
            {
                return std::nullopt;
            }
            unsigned best = Notches * 3;
            std::optional<unsigned> first;
            for (unsigned moon = 0; moon < Notches; ++moon)
            {
                const unsigned sun = (2 * Notches - dials[1] - moon) % Notches;
                const unsigned star = (2 * Notches - dials[2] - sun) % Notches;
                if ((dials[0] + star + moon) % Notches == 0 && moon + sun + star < best)
                {
                    best = moon + sun + star;
                    first = moon ? 0u : (sun ? 1u : 2u);
                }
            }
            return first;
        }
    };

    struct Bindings
    {
        std::array<uint32_t, 3> keepers{UINT32_MAX, UINT32_MAX, UINT32_MAX};
        std::array<uint32_t, 4> hands{UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX};
        std::array<uint32_t, 4> bezels{UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX};
        uint32_t trophy{UINT32_MAX};
        uint32_t sky{UINT32_MAX};
    };
} // namespace ShowcaseMeridian
