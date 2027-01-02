/**
 * @file AssetDatabaseText.h
 * @brief Escapes and decodes text fields stored in the editor asset database.
 */
#pragma once

#include <Spark/StringUtils.h>

#include <charconv>
#include <cmath>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

namespace SparkEditor
{
    // Stateless import helpers borrow their inputs. They may be called on any thread.
    template <typename T> bool ParseAssetNumber(std::string_view text, T& value)
    {
        if (text.empty())
        {
            return false;
        }
        if constexpr (std::is_floating_point_v<T>)
        {
            const auto parsed = Spark::StringUtils::ParseFloatingExact<T>(text);
            if (!parsed || !std::isfinite(*parsed))
            {
                return false;
            }
            value = *parsed;
        }
        else
        {
            T parsed{};
            const auto result = std::from_chars(text.data(), text.data() + text.size(), parsed);
            if (result.ec != std::errc{} || result.ptr != text.data() + text.size())
            {
                return false;
            }
            value = parsed;
        }
        return true;
    }

    // Version 2 encodes separators and control characters so one value stays on one line.
    inline std::string EscapeAssetDatabaseString(std::string_view text)
    {
        std::string escaped;
        for (const char c : text)
        {
            switch (c)
            {
            case '\\':
                escaped += "\\\\";
                break;
            case '\n':
                escaped += "\\n";
                break;
            case '\r':
                escaped += "\\r";
                break;
            case '\t':
                escaped += "\\t";
                break;
            case ' ':
                escaped += "\\s";
                break;
            default:
                escaped += c;
                break;
            }
        }
        return escaped;
    }

    inline bool DecodeAssetDatabaseString(std::string_view text, std::string& value)
    {
        std::string decoded;
        for (size_t i = 0; i < text.size(); ++i)
        {
            if (text[i] != '\\')
            {
                decoded += text[i];
                continue;
            }
            if (++i == text.size())
            {
                return false;
            }
            switch (text[i])
            {
            case '\\':
                decoded += '\\';
                break;
            case 'n':
                decoded += '\n';
                break;
            case 'r':
                decoded += '\r';
                break;
            case 't':
                decoded += '\t';
                break;
            case 's':
                decoded += ' ';
                break;
            default:
                return false;
            }
        }
        value = std::move(decoded);
        return true;
    }
} // namespace SparkEditor
