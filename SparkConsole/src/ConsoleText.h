#pragma once

#include <cstddef>
#include <string_view>

namespace ConsoleText
{
    inline constexpr std::size_t MaxLineBytes = 16 * 1024;

    // The only permitted ASCII control is horizontal spacing between tokens
    // or inside a log record. Framing consumes CRLF before validation.
    inline bool ValidLine(std::string_view line, bool allowTab = true)
    {
        if (line.size() > MaxLineBytes)
        {
            return false;
        }
        for (const unsigned char c : line)
        {
            if ((c < 0x20 && !(allowTab && c == '\t')) || c == 0x7f)
            {
                return false;
            }
        }
        return true;
    }

    inline bool ValidName(std::string_view name)
    {
        return !name.empty() && ValidLine(name, false) && name.find_first_of(" \"") == std::string_view::npos;
    }
} // namespace ConsoleText
