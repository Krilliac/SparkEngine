#pragma once

#include <iterator>
#include <cstddef>
#include <charconv>
#include <cstdint>
#include <initializer_list>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace SparkCrashReporter
{
    /// Normalize recorded symbol/module offsets without retaining ASLR addresses,
    /// timestamps or source paths. Bounded, any-thread, owns the returned frames.
    /// Raw address-only frames cannot produce a stable signature and are skipped.
    [[nodiscard]] inline std::vector<std::string> NormalizeStackFrames(std::string_view text)
    {
        if (text.size() > 8 * 1024 * 1024)
            return {};
        std::unordered_map<std::string, std::string> modules;
        std::vector<std::string> symbolic;
        std::vector<std::string> legacy;
        const auto field = [](std::string_view line, std::string_view key)
        {
            const size_t at = line.find(key);
            if (at == std::string_view::npos)
                return std::string_view{};
            const size_t start = at + key.size();
            return line.substr(start, line.find_first_of(" \t\r", start) - start);
        };
        const auto offsetText = [](std::string_view value)
        {
            if (value.size() >= 2 && value[0] == '0' && (value[1] == 'x' || value[1] == 'X'))
                value.remove_prefix(2);
            if (value.empty())
                return std::string{};
            uint64_t offset = 0;
            const auto parsed = std::from_chars(value.data(), value.data() + value.size(), offset, 16);
            if (parsed.ec != std::errc{} || parsed.ptr != value.data() + value.size())
                return std::string{};
            char buffer[16];
            const auto converted = std::to_chars(std::begin(buffer), std::end(buffer), offset, 16);
            return std::string(buffer, converted.ptr);
        };
        size_t start = 0;
        while (start < text.size())
        {
            const size_t end = text.find('\n', start);
            auto line = text.substr(start, end == std::string_view::npos ? end : end - start);
            const size_t first = line.find_first_not_of(" \t\r");
            line = first == std::string_view::npos ? std::string_view{} : line.substr(first);
            if (line.substr(0, 7) == "MODULE " && modules.size() < 512)
            {
                const auto index = line.substr(7, line.find(' ', 7) - 7);
                const auto buildId = field(line, " build_id=");
                auto name = field(line, " name=");
                const size_t separator = name.find_last_of("/\\");
                if (separator != std::string_view::npos)
                    name.remove_prefix(separator + 1);
                if (!index.empty() && !name.empty())
                    modules[std::string(index)] = std::string(name) + "@" + std::string(buildId);
            }
            else if (line.substr(0, 9) == "SYMFRAME " && symbolic.size() < 256)
            {
                const auto module = field(line, " module=");
                const auto kind = field(line, " kind=");
                const std::string offset = offsetText(field(line, " offset="));
                if (!module.empty() && module != "-" && !offset.empty() && (kind == "pc" || kind == "ra"))
                {
                    const auto found = modules.find(std::string(module));
                    const std::string identity =
                        found == modules.end() ? "module:" + std::string(module) : found->second;
                    symbolic.push_back(identity + "+0x" + offset + ":" + std::string(kind));
                }
            }
            else if (line.substr(0, 6) == "FRAME " && legacy.size() < 256)
            {
                line.remove_prefix(6);
                const size_t plus = line.rfind("+0x");
                if (plus != std::string_view::npos)
                {
                    auto name = line.substr(0, plus);
                    while (!name.empty() && (name.back() == ' ' || name.back() == '\t'))
                        name.remove_suffix(1);
                    const size_t separator = name.find_last_of("/\\");
                    if (separator != std::string_view::npos)
                        name.remove_prefix(separator + 1);
                    const size_t offsetEnd = line.find_first_not_of("0123456789abcdefABCDEF", plus + 3);
                    const std::string offset = offsetText(line.substr(plus + 3, offsetEnd - plus - 3));
                    if (!name.empty() && !offset.empty())
                        legacy.push_back(std::string(name) + "+0x" + offset);
                }
            }
            if (end == std::string_view::npos)
                break;
            start = end + 1;
        }
        return symbolic.empty() ? legacy : symbolic;
    }

    /// Stable FNV-1a grouping key over ordered normalized frames. This is an
    /// incident grouping key, with no authentication or cryptographic purpose.
    /// Empty means that the report contains no usable symbol-relative frames.
    [[nodiscard]] inline std::string ComputeStackSignature(std::string_view text)
    {
        const auto frames = NormalizeStackFrames(text);
        if (frames.empty())
            return {};
        uint64_t hash = UINT64_C(14695981039346656037);
        for (const auto& frame : frames)
        {
            for (const unsigned char character : frame)
            {
                hash ^= character;
                hash *= UINT64_C(1099511628211);
            }
            hash ^= '\n';
            hash *= UINT64_C(1099511628211);
        }
        std::string signature(16, '0');
        constexpr char digits[] = "0123456789abcdef";
        for (size_t index = signature.size(); index > 0; --index)
        {
            signature[index - 1] = digits[hash & 15];
            hash >>= 4;
        }
        return signature;
    }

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
