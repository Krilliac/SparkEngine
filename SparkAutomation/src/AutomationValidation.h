#pragma once

#include <charconv>
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <stdexcept>
#include <system_error>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#endif

namespace Spark::Automation
{
    /// Thread-independent UTF-8 boundary. Returned strings and paths own their storage.
    [[nodiscard]] inline std::string PathUtf8(const std::filesystem::path& path)
    {
        const auto utf8 = path.generic_u8string();
        return {reinterpret_cast<const char*>(utf8.data()), utf8.size()};
    }

    [[nodiscard]] inline std::filesystem::path PathFromUtf8(std::string_view value)
    {
        return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(value.data()), value.size()));
    }

#ifdef _WIN32
    [[nodiscard]] inline std::wstring WideFromUtf8(std::string_view value)
    {
        if (value.empty())
            return {};
        const int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(),
                                              static_cast<int>(value.size()), nullptr, 0);
        if (count == 0)
            throw std::invalid_argument("invalid UTF-8 argument");
        std::wstring output(static_cast<size_t>(count), L'\0');
        MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), static_cast<int>(value.size()), output.data(),
                            count);
        return output;
    }

    [[nodiscard]] inline std::string Utf8FromWide(std::wstring_view value)
    {
        if (value.empty())
            return {};
        const int count = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value.data(),
                                              static_cast<int>(value.size()), nullptr, 0, nullptr, nullptr);
        if (count == 0)
            throw std::invalid_argument("invalid UTF-16 argument");
        std::string output(static_cast<size_t>(count), '\0');
        WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value.data(), static_cast<int>(value.size()), output.data(),
                            count, nullptr, nullptr);
        return output;
    }
#endif

    /// Pure Windows argv quoting, including embedded quotes and trailing backslashes.
    [[nodiscard]] inline std::wstring QuoteWindowsArgument(std::wstring_view argument)
    {
        if (!argument.empty() && argument.find_first_of(L" \t\"") == std::wstring_view::npos)
            return std::wstring(argument);
        std::wstring output = L"\"";
        size_t slashes = 0;
        for (const wchar_t value : argument)
        {
            if (value == L'\\')
                ++slashes;
            else
            {
                output.append(slashes * (value == L'"' ? 2 : 1) + (value == L'"' ? 1 : 0), L'\\');
                output.push_back(value);
                slashes = 0;
            }
        }
        output.append(slashes * 2, L'\\');
        output.push_back(L'"');
        return output;
    }

    /// Single-threaded child-log accumulator. Owns a bounded tail and one overlap window.
    /// Allocates during Append, bounded by tailBytes plus the longest supplied expectation.
    class StreamingLog
    {
      public:
        explicit StreamingLog(std::vector<std::string> expectations, size_t tailBytes = 12'000)
            : m_expectations(std::move(expectations)), m_matched(m_expectations.size(), false), m_tailBytes(tailBytes)
        {
            for (const auto& expected : m_expectations)
                m_overlapBytes = (std::max)(m_overlapBytes, expected.empty() ? size_t{0} : expected.size() - 1);
        }

        void Append(std::string_view chunk)
        {
            m_bytesRead += chunk.size();
            m_window.append(chunk);
            for (size_t index = 0; index < m_expectations.size(); ++index)
                m_matched[index] = m_matched[index] || m_window.find(m_expectations[index]) != std::string::npos;
            if (m_window.size() > m_overlapBytes)
                m_window.erase(0, m_window.size() - m_overlapBytes);
            m_tail.append(chunk);
            if (m_tail.size() > m_tailBytes)
            {
                size_t first = m_tail.size() - m_tailBytes;
                while (first < m_tail.size() && (static_cast<unsigned char>(m_tail[first]) & 0xc0u) == 0x80u)
                    ++first;
                m_tail.erase(0, first);
            }
        }

        [[nodiscard]] bool Matches(size_t index) const { return index < m_matched.size() && m_matched[index]; }
        [[nodiscard]] const std::string& Tail() const { return m_tail; }
        [[nodiscard]] uint64_t BytesRead() const { return m_bytesRead; }

      private:
        std::vector<std::string> m_expectations;
        std::vector<bool> m_matched;
        std::string m_window;
        std::string m_tail;
        size_t m_tailBytes;
        size_t m_overlapBytes = 0;
        uint64_t m_bytesRead = 0;
    };

    /// Pure lexical guard for a screenshot that automation may delete. Both paths must be absolute.
    /// The caller resolves filesystem aliases before invoking this thread-independent helper.
    inline bool IsConfinedScreenshot(const std::filesystem::path& root, const std::filesystem::path& candidate)
    {
        if (!root.is_absolute() || !candidate.is_absolute())
        {
            return false;
        }
        const auto relative = candidate.lexically_relative(root);
        if (relative.empty() || relative == "." || relative.is_absolute())
        {
            return false;
        }
        for (const auto& part : relative)
        {
            if (part == "..")
            {
                return false;
            }
        }
        return true;
    }

    [[nodiscard]] inline bool PathsOverlap(const std::filesystem::path& first, const std::filesystem::path& second)
    {
        return first == second || IsConfinedScreenshot(first, second) || IsConfinedScreenshot(second, first);
    }

    /// Read-only validation before installed verifier creates any output. Thread-independent.
    [[nodiscard]] inline bool ValidateInstalledGameSdkOptions(const std::filesystem::path& engineBuild,
                                                              const std::filesystem::path& repoRoot,
                                                              const std::filesystem::path& scratch,
                                                              std::string_view config)
    {
        if (engineBuild.empty() || repoRoot.empty() || scratch.empty() || (config != "Debug" && config != "Release"))
        {
            return false;
        }
        std::error_code ec;
        if (!std::filesystem::is_regular_file(engineBuild / "CMakeCache.txt", ec) || ec ||
            !std::filesystem::is_regular_file(repoRoot / "Templates/EmptyProject/CMakeLists.txt", ec) || ec ||
            !std::filesystem::is_regular_file(repoRoot / "GameModules/SparkGameFPS/CMakeLists.txt", ec) || ec)
        {
            return false;
        }
        const auto canonicalEngine = std::filesystem::canonical(engineBuild, ec);
        if (ec)
        {
            return false;
        }
        const auto canonicalRepo = std::filesystem::canonical(repoRoot, ec);
        if (ec)
        {
            return false;
        }
        const auto absoluteScratch = std::filesystem::absolute(scratch, ec);
        if (ec)
        {
            return false;
        }
        const auto canonicalScratch = std::filesystem::weakly_canonical(absoluteScratch, ec);
        if (ec)
        {
            return false;
        }
        return !PathsOverlap(canonicalScratch, canonicalRepo) && !PathsOverlap(canonicalScratch, canonicalEngine);
    }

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
