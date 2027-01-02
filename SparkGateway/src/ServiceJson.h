#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace Spark::Services
{
    /// Thread-independent JSON string escaping. Owns its return value and retains no input.
    /// Well-formed UTF-8 is preserved; malformed bytes are escaped individually as U+00XX.
    inline std::string EscapeJson(std::string_view value)
    {
        constexpr char digits[] = "0123456789abcdef";
        std::string output;
        const auto escapeByte = [&](unsigned char byte)
        {
            output += "\\u00";
            output.push_back(digits[byte >> 4]);
            output.push_back(digits[byte & 0x0f]);
        };
        size_t position = 0;
        while (position < value.size())
        {
            const auto byte = static_cast<unsigned char>(value[position]);
            if (byte < 0x80)
            {
                if (byte == '"' || byte == '\\')
                {
                    output.push_back('\\');
                    output.push_back(static_cast<char>(byte));
                }
                else if (byte == '\n')
                    output += "\\n";
                else if (byte == '\r')
                    output += "\\r";
                else if (byte == '\t')
                    output += "\\t";
                else if (byte < 0x20)
                    escapeByte(byte);
                else
                    output.push_back(static_cast<char>(byte));
                ++position;
                continue;
            }
            size_t length = 0;
            uint32_t codePoint = 0;
            if (byte >= 0xc2 && byte <= 0xdf)
            {
                length = 2;
                codePoint = byte & 0x1fu;
            }
            else if (byte >= 0xe0 && byte <= 0xef)
            {
                length = 3;
                codePoint = byte & 0x0fu;
            }
            else if (byte >= 0xf0 && byte <= 0xf4)
            {
                length = 4;
                codePoint = byte & 0x07u;
            }
            bool valid = length != 0 && length <= value.size() - position;
            for (size_t index = 1; valid && index < length; ++index)
            {
                const auto continuation = static_cast<unsigned char>(value[position + index]);
                valid = (continuation & 0xc0u) == 0x80u;
                codePoint = (codePoint << 6) | (continuation & 0x3fu);
            }
            valid = valid && !(length == 3 && codePoint < 0x800) && !(length == 4 && codePoint < 0x10000) &&
                    !(codePoint >= 0xd800 && codePoint <= 0xdfff) && codePoint <= 0x10ffff;
            if (valid)
            {
                output.append(value.substr(position, length));
                position += length;
            }
            else
            {
                escapeByte(byte);
                ++position;
            }
        }
        return output;
    }
} // namespace Spark::Services
