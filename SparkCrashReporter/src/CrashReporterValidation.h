#pragma once

#include <cstddef>
#include <initializer_list>
#include <string>
#include <string_view>

namespace SparkCrashReporter
{
    /// Pure, allocation-free validation of one portable artifact filename. Borrows
    /// the input; safe on any thread. Directory confinement is checked by the caller.
    [[nodiscard]] inline bool IsSafeArtifactLeaf(std::string_view name) noexcept
    {
        if (name.empty() || name == "." || name == ".." || name.back() == '.' || name.back() == ' ')
            return false;
        for (const unsigned char character : name)
        {
            if (character < 0x20 || character == 0x7f ||
                std::string_view("/\\:<>\"|?*").find(static_cast<char>(character)) != std::string_view::npos)
                return false;
        }
        auto base = name.substr(0, name.find('.'));
        while (!base.empty() && base.back() == ' ')
            base.remove_suffix(1);
        const auto equals = [base](std::string_view reserved)
        {
            if (base.size() != reserved.size())
                return false;
            for (size_t index = 0; index < base.size(); ++index)
            {
                const char character = base[index];
                const char upper =
                    character >= 'a' && character <= 'z' ? static_cast<char>(character - 'a' + 'A') : character;
                if (upper != reserved[index])
                    return false;
            }
            return true;
        };
        if (equals("CON") || equals("PRN") || equals("AUX") || equals("NUL") || equals("CONIN$") || equals("CONOUT$"))
            return false;
        for (const std::string_view reserved :
             {"COM\xC2\xB9", "COM\xC2\xB2", "COM\xC2\xB3", "LPT\xC2\xB9", "LPT\xC2\xB2", "LPT\xC2\xB3"})
        {
            if (equals(reserved))
                return false;
        }
        if (base.size() == 4 && base[3] >= '1' && base[3] <= '9')
        {
            const auto prefix = base.substr(0, 3);
            const auto upper = [](char c) { return c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c; };
            if ((upper(prefix[0]) == 'C' && upper(prefix[1]) == 'O' && upper(prefix[2]) == 'M') ||
                (upper(prefix[0]) == 'L' && upper(prefix[1]) == 'P' && upper(prefix[2]) == 'T'))
                return false;
        }
        return true;
    }

    /// Redact sensitive diagnostic lines before display or manifest serialization.
    /// Owns the returned text, borrows input, and has no shared state. Raw artifacts
    /// remain local: this is not a sanitizer for binary dumps or arbitrary secrets.
    [[nodiscard]] inline std::string RedactDiagnosticText(std::string_view input)
    {
        std::string output;
        size_t start = 0;
        while (start < input.size())
        {
            const size_t end = input.find('\n', start);
            const auto line = input.substr(start, end == std::string_view::npos ? end : end - start);
            std::string lower(line);
            for (char& c : lower)
            {
                if (c >= 'A' && c <= 'Z')
                    c = static_cast<char>(c - 'A' + 'a');
            }
            bool sensitive = false;
            for (const std::string_view marker :
                 {"secret", "credential", "token", "authorization", "cookie", "password", "passwd", "api_key",
                  "api key", "apikey", "access_key", "private_key", "bearer ", "ghp_", "github_pat_"})
                sensitive = sensitive || lower.find(marker) != std::string::npos;
            // Environment assignments and URL query/userinfo are conservatively
            // removed as entire lines, including unknown parameter/variable names.
            for (size_t equals = line.find('='); equals != std::string_view::npos; equals = line.find('=', equals + 1))
            {
                size_t nameEnd = equals;
                while (nameEnd > 0 && (line[nameEnd - 1] == ' ' || line[nameEnd - 1] == '\t'))
                    --nameEnd;
                size_t nameStart = nameEnd;
                const auto identifier = [](char c)
                { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_'; };
                while (nameStart > 0 && identifier(line[nameStart - 1]))
                    --nameStart;
                const bool boundary = nameStart == 0 || line[nameStart - 1] == ' ' || line[nameStart - 1] == '\t' ||
                                      line[nameStart - 1] == ':' || line[nameStart - 1] == '$';
                if (nameStart < nameEnd && boundary && !(line[nameStart] >= '0' && line[nameStart] <= '9'))
                    sensitive = true;
            }
            sensitive =
                sensitive || (line.find("://") != std::string_view::npos &&
                              (line.find('@') != std::string_view::npos || line.find('?') != std::string_view::npos));
            if (sensitive)
                output += "[REDACTED]";
            else
                output.append(line);
            if (end == std::string_view::npos)
                break;
            output.push_back('\n');
            start = end + 1;
        }
        return output;
    }
} // namespace SparkCrashReporter
