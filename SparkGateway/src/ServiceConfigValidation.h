#pragma once

#include "Utils/ConfigParser.h"

#include <charconv>
#include <cmath>
#include <locale>
#include <sstream>
#include <string>
#include <type_traits>

namespace Spark::Services
{
    /// Startup-only INI validation. Missing keys retain defaults; malformed or duplicate keys fail.
    /// No borrowed data is retained, and output is changed only after the complete value validates.
    template <typename T>
    bool ReadConfigNumber(const ConfigParser& config, const std::string& section, const std::string& key, T minimum,
                          T maximum, T& output)
    {
        if (!config.HasKey(section, key))
            return output >= minimum && output <= maximum;
        if (config.GetKeyOccurrenceCount(section, key) != 1)
            return false;
        const std::string text = config.GetString(section, key);
        if (text.empty())
            return false;
        T parsed{};
        if constexpr (std::is_integral_v<T>)
        {
            const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), parsed);
            if (error != std::errc{} || end != text.data() + text.size())
                return false;
        }
        else
        {
            std::istringstream input(text);
            input.imbue(std::locale::classic());
            if (!(input >> std::noskipws >> parsed) || input.peek() != std::char_traits<char>::eof() ||
                !std::isfinite(parsed))
                return false;
        }
        if (parsed < minimum || parsed > maximum)
            return false;
        output = parsed;
        return true;
    }
} // namespace Spark::Services
