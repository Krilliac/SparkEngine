/** @file ServiceValidation.h @brief Pure validation shared by daemon services and their CLIs. */
#pragma once

#include <charconv>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string_view>

namespace Spark::Daemon
{
    /// Any thread; borrows text, retains nothing, and leaves output unchanged on failure.
    inline bool ParseScaledUnsigned(std::string_view text, uint64_t scale, uint64_t& output) noexcept
    {
        if (text.empty() || text.front() < '0' || text.front() > '9' || scale == 0)
            return false;
        uint64_t value = 0;
        const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
        if (error != std::errc{} || end != text.data() + text.size() ||
            value > std::numeric_limits<uint64_t>::max() / scale)
            return false;
        output = value * scale;
        return true;
    }

    // Asset keys are opaque logical names, never filesystem paths. Preserve absolute
    // and virtual names used by clients, but reject empty, excessive, or control-bearing keys.
    inline constexpr size_t kMaximumAssetKeyBytes = 64 * 1024;

    /// Any thread; allocation-free and independent of the host's filesystem syntax.
    inline bool IsValidAssetKey(std::string_view key) noexcept
    {
        if (key.empty() || key.size() > kMaximumAssetKeyBytes)
            return false;
        for (const unsigned char byte : key)
            if (byte < 0x20 || byte == 0x7f)
                return false;
        return true;
    }
} // namespace Spark::Daemon
