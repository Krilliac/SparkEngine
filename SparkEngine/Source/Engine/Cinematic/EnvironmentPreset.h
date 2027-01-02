/**
 * @file EnvironmentPreset.h
 * @brief Versioned environment interchange for the sequencer and standalone renderers.
 *
 * Caller-owned values. Blocking I/O at authoring or startup only, with no retained handles.
 * The caller resolves the path in its own project and serializes edits to the same file.
 */
#pragma once

#include "../../Utils/SaveFileDurability.h"
#include <charconv>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <limits>
#include <locale>
#include <sstream>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

namespace Spark::Cinematic
{
    struct EnvironmentPreset
    {
        float weather = -1; ///< -1 follows the shot, otherwise 0 (clear) through 1 (storm).
        float wind = 1;
        float intensity = 1; ///< Indirect lighting multiplier.
        unsigned gi = 2;
        bool clusters = false;
        bool tour = false;
        bool reflections = true;
        bool puddles = true;

        bool operator==(const EnvironmentPreset&) const = default;

        [[nodiscard]] bool IsValid() const noexcept
        {
            return (weather == -1 || (weather >= 0 && weather <= 1)) && wind >= 0 && wind <= 2 && intensity >= 0 &&
                   intensity <= 2 && gi <= 2;
        }

        [[nodiscard]] bool Save(const std::filesystem::path& path) const
        {
            if (!IsValid())
            {
                return false;
            }
            std::ostringstream out;
            out.imbue(std::locale::classic());
            out << std::setprecision(std::numeric_limits<float>::max_digits10) << "SparkEnvironment 1\n"
                << "weather " << weather << "\nwind " << wind << "\nintensity " << intensity << "\ngi " << gi
                << "\nclusters " << clusters << "\ntour " << tour << "\nreflections " << reflections << "\npuddles "
                << puddles << '\n';
            std::error_code ec;
            return out && SaveFileDurability::PublishFileAtomically(path, out.str(), ec);
        }

        /// V1 uses ordered key/value pairs. Reject unknown, duplicated, partial or trailing fields.
        [[nodiscard]] bool Load(const std::filesystem::path& path)
        {
            std::error_code ec;
            if (!std::filesystem::is_regular_file(path, ec))
            {
                return false;
            }
            const auto size = std::filesystem::file_size(path, ec);
            if (ec || size == 0 || size > 4096)
            {
                return false;
            }
            std::ifstream file(path, std::ios::binary);
            std::string bytes(static_cast<std::size_t>(size), '\0');
            if (!file.read(bytes.data(), static_cast<std::streamsize>(size)) ||
                file.peek() != std::char_traits<char>::eof() || file.bad())
            {
                return false;
            }

            std::istringstream input(std::move(bytes));
            input.imbue(std::locale::classic());
            std::string key, token;
            const auto field = [&](std::string_view name) { return (input >> key >> token) && key == name; };
            const auto number = [&](std::string_view name, auto& value)
            {
                if (!field(name))
                {
                    return false;
                }
                if constexpr (std::is_floating_point_v<std::remove_reference_t<decltype(value)>>)
                {
                    // Standalone demo builds also use this header without the SDK.
                    if (token.empty() || token.front() == '+')
                    {
                        return false;
                    }
                    std::istringstream numberInput(token);
                    numberInput.imbue(std::locale::classic());
                    return (numberInput >> std::noskipws >> value) && numberInput.eof();
                }
                else
                {
                    const auto end = token.data() + token.size();
                    const auto result = std::from_chars(token.data(), end, value);
                    return result.ec == std::errc{} && result.ptr == end;
                }
            };
            const auto flag = [&](std::string_view name, bool& value)
            {
                if (!field(name) || (token != "0" && token != "1"))
                {
                    return false;
                }
                value = token == "1";
                return true;
            };
            EnvironmentPreset next;
            if (!field("SparkEnvironment") || token != "1" || !number("weather", next.weather) ||
                !number("wind", next.wind) || !number("intensity", next.intensity) || !number("gi", next.gi) ||
                !flag("clusters", next.clusters) || !flag("tour", next.tour) ||
                !flag("reflections", next.reflections) || !flag("puddles", next.puddles) || !(input >> std::ws).eof() ||
                !next.IsValid())
            {
                return false;
            }
            *this = next;
            return true;
        }
    };
} // namespace Spark::Cinematic
