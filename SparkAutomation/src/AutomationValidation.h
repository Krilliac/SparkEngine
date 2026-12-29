#pragma once

#include <charconv>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>

namespace Spark::Automation
{
    /// Pure, thread-independent parser. Output is changed only after a complete valid decimal.
    template <typename Integer> bool ParseInteger(std::string_view input, Integer& output, bool allowNegative)
    {
        if (input.empty() || input.front() == '+' || (!allowNegative && input.front() == '-'))
            return false;
        Integer parsed{};
        const auto [end, error] = std::from_chars(input.data(), input.data() + input.size(), parsed, 10);
        if (error != std::errc{} || end != input.data() + input.size())
            return false;
        output = parsed;
        return true;
    }

    /// Pure lexical guard for a screenshot that automation may delete. Both paths must be absolute.
    /// The caller resolves filesystem aliases before invoking this thread-independent helper.
    inline bool IsConfinedScreenshot(const std::filesystem::path& root, const std::filesystem::path& candidate)
    {
        if (!root.is_absolute() || !candidate.is_absolute())
            return false;
        const auto relative = candidate.lexically_relative(root);
        if (relative.empty() || relative == "." || relative.is_absolute())
            return false;
        for (const auto& part : relative)
        {
            if (part == "..")
                return false;
        }
        return true;
    }

    /// Return at most @p maxBytes from the end of @p log without splitting a valid UTF-8 code point.
    [[nodiscard]] inline std::string DiagnosticTailUtf8(std::string_view log, size_t maxBytes = 12'000)
    {
        if (log.size() <= maxBytes)
            return std::string(log);
        size_t start = log.size() - maxBytes;
        size_t skipped = 0;
        while (start < log.size() && skipped < 3 && (static_cast<unsigned char>(log[start]) & 0xc0u) == 0x80u)
        {
            ++start;
            ++skipped;
        }
        return std::string(log.substr(start));
    }

    /// Escape arbitrary captured output into well-formed XML 1.0 or RFC 8259 JSON string content.
    [[nodiscard]] inline std::string EscapeReportText(std::string_view input, bool xml)
    {
        constexpr char kHex[] = "0123456789abcdef";
        std::string output;
        size_t pos = 0;
        while (pos < input.size())
        {
            const auto byte = static_cast<unsigned char>(input[pos]);
            if (byte < 0x80u)
            {
                const char value = static_cast<char>(byte);
                if (xml)
                {
                    if (value == '&')
                        output += "&amp;";
                    else if (value == '<')
                        output += "&lt;";
                    else if (value == '>')
                        output += "&gt;";
                    else if (value == '"')
                        output += "&quot;";
                    else if (value == '\'')
                        output += "&apos;";
                    else if (value == '\n')
                        output += "&#10;";
                    else if (value == '\r')
                        output += "&#13;";
                    else if (value == '\t')
                        output += "&#9;";
                    else if (byte < 0x20u || byte == 0x7fu)
                        output += "\xEF\xBF\xBD";
                    else
                        output.push_back(value);
                }
                else
                {
                    if (value == '\n')
                        output += "\\n";
                    else if (value == '\r')
                        output += "\\r";
                    else if (value == '\t')
                        output += "\\t";
                    else if (value == '\b')
                        output += "\\b";
                    else if (value == '\f')
                        output += "\\f";
                    else if (value == '\\' || value == '"')
                    {
                        output.push_back('\\');
                        output.push_back(value);
                    }
                    else if (byte < 0x20u || byte == 0x7fu)
                    {
                        output += "\\u00";
                        output.push_back(kHex[(byte >> 4u) & 0x0fu]);
                        output.push_back(kHex[byte & 0x0fu]);
                    }
                    else
                        output.push_back(value);
                }
                ++pos;
                continue;
            }

            size_t length = 0;
            uint32_t codePoint = 0;
            if (byte >= 0xc2u && byte <= 0xdfu)
            {
                length = 2;
                codePoint = byte & 0x1fu;
            }
            else if (byte >= 0xe0u && byte <= 0xefu)
            {
                length = 3;
                codePoint = byte & 0x0fu;
            }
            else if (byte >= 0xf0u && byte <= 0xf4u)
            {
                length = 4;
                codePoint = byte & 0x07u;
            }
            bool valid = length != 0 && length <= input.size() - pos;
            for (size_t i = 1; valid && i < length; ++i)
            {
                const auto cont = static_cast<unsigned char>(input[pos + i]);
                valid = (cont & 0xc0u) == 0x80u;
                codePoint = (codePoint << 6u) | (cont & 0x3fu);
            }
            valid = valid && !(length == 3 && codePoint < 0x800u) && !(length == 4 && codePoint < 0x10000u) &&
                    !(codePoint >= 0xd800u && codePoint <= 0xdfffu) && codePoint <= 0x10ffffu &&
                    !(xml && (codePoint == 0xfffeu || codePoint == 0xffffu));
            if (valid)
            {
                output.append(input.substr(pos, length));
                pos += length;
            }
            else
            {
                output += xml ? "\xEF\xBF\xBD" : "\\ufffd";
                ++pos;
            }
        }
        return output;
    }
} // namespace Spark::Automation
