#pragma once

#include <cstdint>

namespace Spark::Net
{
    // RFC 1982. The exact half-range is unordered in both directions.
    [[nodiscard]] constexpr bool SeqGreaterThan16(uint16_t a, uint16_t b) noexcept
    {
        return a != b && static_cast<uint16_t>(a - b) < 0x8000u;
    }

    [[nodiscard]] constexpr bool SeqGreaterThan32(uint32_t a, uint32_t b) noexcept
    {
        return a != b && a - b < 0x80000000u;
    }

    // Reliable and delta streams reserve zero for untracked messages.
    [[nodiscard]] constexpr uint32_t NextReliableSequence(uint32_t sequence) noexcept
    {
        return sequence == UINT32_MAX ? 1u : sequence + 1u;
    }
} // namespace Spark::Net
