/**
 * @file CrashReporterApp.cpp
 * @brief Out-of-process crash reporter implementation
 */

#include "CrashReporterApp.h"
#include "CrashAutoIssues.h"
#include "CrashReporterValidation.h"

#include <algorithm>
#include <charconv>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <unordered_set>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <commctrl.h> // TASKDIALOGCONFIG only; comctl32 is resolved at runtime, never linked.
#else
#include <csignal>
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace SparkCrashReporter
{

    // ============================================================================
    // JSON helpers (bounded, strict, and dependency-free)
    // ============================================================================

    namespace
    {
        constexpr size_t kMaxManifestBytes = static_cast<size_t>(1024 * 1024);
        constexpr size_t kMaxJsonStringBytes = static_cast<size_t>(256 * 1024);
        constexpr size_t kMaxJsonDepth = 16;
        constexpr size_t kMaxCollectionEntries = 4096;
        constexpr size_t kMaxReadyManifests = 32;

        void SecureWipeString(std::string& value) noexcept
        {
            if (value.empty())
            {
                return;
            }
            volatile char* bytes = value.data();
            for (size_t index = 0; index < value.size(); ++index)
            {
                bytes[index] = 0;
            }
            value.clear();
        }

        class ScopedStringWiper
        {
          public:
            explicit ScopedStringWiper(std::string& value) : m_value(value) {}
            ScopedStringWiper(const ScopedStringWiper&) = delete;
            ScopedStringWiper& operator=(const ScopedStringWiper&) = delete;
            ~ScopedStringWiper() { SecureWipeString(m_value); }

          private:
            std::string& m_value;
        };

        void SecureWipeTransportConfiguration(CrashManifest& manifest) noexcept
        {
            SecureWipeString(manifest.uploadURL);
            SecureWipeString(manifest.proxyURL);
            SecureWipeString(manifest.githubRepo);
            SecureWipeString(manifest.githubToken);
            SecureWipeString(manifest.githubLabels);
            SecureWipeString(manifest.smtpUser);
            SecureWipeString(manifest.smtpPass);
            SecureWipeString(manifest.emailTo);
            SecureWipeString(manifest.emailFrom);
            manifest.timeoutSeconds = 5;
        }

        class ScopedManifestCredentialWiper
        {
          public:
            explicit ScopedManifestCredentialWiper(CrashManifest& manifest) : m_manifest(manifest) {}
            ScopedManifestCredentialWiper(const ScopedManifestCredentialWiper&) = delete;
            ScopedManifestCredentialWiper& operator=(const ScopedManifestCredentialWiper&) = delete;
            ~ScopedManifestCredentialWiper() { SecureWipeTransportConfiguration(m_manifest); }

          private:
            CrashManifest& m_manifest;
        };

        class ManifestJsonReader
        {
          public:
            explicit ManifestJsonReader(std::string_view json) : m_json(json) {}

            bool Parse(CrashManifest& manifest)
            {
                SkipWhitespace();
                if (!Consume('{'))
                {
                    return false;
                }

                SkipWhitespace();
                if (Consume('}'))
                {
                    return Finish();
                }

                size_t entryCount = 0;
                while (entryCount++ < kMaxCollectionEntries)
                {
                    std::string key;
                    if (!ParseString(key) || !m_seenKeys.insert(key).second)
                    {
                        return false;
                    }

                    SkipWhitespace();
                    if (!Consume(':'))
                    {
                        return false;
                    }
                    SkipWhitespace();

                    if (!ParseManifestMember(key, manifest))
                    {
                        return false;
                    }

                    SkipWhitespace();
                    if (Consume('}'))
                    {
                        return Finish();
                    }
                    if (!Consume(','))
                    {
                        return false;
                    }
                    SkipWhitespace();
                }
                return false;
            }

          private:
            bool Finish()
            {
                SkipWhitespace();
                return m_position == m_json.size();
            }

            void SkipWhitespace()
            {
                while (m_position < m_json.size())
                {
                    const char c = m_json[m_position];
                    if (c != ' ' && c != '\t' && c != '\r' && c != '\n')
                    {
                        break;
                    }
                    ++m_position;
                }
            }

            bool Consume(char expected)
            {
                if (m_position >= m_json.size() || m_json[m_position] != expected)
                {
                    return false;
                }
                ++m_position;
                return true;
            }

            static int HexValue(char c)
            {
                if (c >= '0' && c <= '9')
                {
                    return c - '0';
                }
                if (c >= 'a' && c <= 'f')
                {
                    return c - 'a' + 10;
                }
                if (c >= 'A' && c <= 'F')
                {
                    return c - 'A' + 10;
                }
                return -1;
            }

            bool ParseHex4(uint32_t& value)
            {
                if (m_json.size() - m_position < 4)
                {
                    return false;
                }
                value = 0;
                for (int index = 0; index < 4; ++index)
                {
                    const int digit = HexValue(m_json[m_position++]);
                    if (digit < 0)
                    {
                        return false;
                    }
                    value = (value << 4) | static_cast<uint32_t>(digit);
                }
                return true;
            }

            static void AppendUtf8(uint32_t codePoint, std::string& output)
            {
                if (codePoint <= 0x7F)
                {
                    output.push_back(static_cast<char>(codePoint));
                }
                else if (codePoint <= 0x7FF)
                {
                    output.push_back(static_cast<char>(0xC0 | (codePoint >> 6)));
                    output.push_back(static_cast<char>(0x80 | (codePoint & 0x3F)));
                }
                else if (codePoint <= 0xFFFF)
                {
                    output.push_back(static_cast<char>(0xE0 | (codePoint >> 12)));
                    output.push_back(static_cast<char>(0x80 | ((codePoint >> 6) & 0x3F)));
                    output.push_back(static_cast<char>(0x80 | (codePoint & 0x3F)));
                }
                else
                {
                    output.push_back(static_cast<char>(0xF0 | (codePoint >> 18)));
                    output.push_back(static_cast<char>(0x80 | ((codePoint >> 12) & 0x3F)));
                    output.push_back(static_cast<char>(0x80 | ((codePoint >> 6) & 0x3F)));
                    output.push_back(static_cast<char>(0x80 | (codePoint & 0x3F)));
                }
            }

            bool ParseString(std::string& output)
            {
                if (!Consume('"'))
                {
                    return false;
                }

                output.clear();
                while (m_position < m_json.size())
                {
                    const auto c = static_cast<unsigned char>(m_json[m_position++]);
                    if (c == '"')
                    {
                        return output.size() <= kMaxJsonStringBytes;
                    }
                    if (c < 0x20)
                    {
                        return false;
                    }

                    if (c != '\\')
                    {
                        output.push_back(static_cast<char>(c));
                    }
                    else
                    {
                        if (m_position >= m_json.size())
                        {
                            return false;
                        }
                        const char escape = m_json[m_position++];
                        switch (escape)
                        {
                        case '"':
                        case '\\':
                        case '/':
                            output.push_back(escape);
                            break;
                        case 'b':
                            output.push_back('\b');
                            break;
                        case 'f':
                            output.push_back('\f');
                            break;
                        case 'n':
                            output.push_back('\n');
                            break;
                        case 'r':
                            output.push_back('\r');
                            break;
                        case 't':
                            output.push_back('\t');
                            break;
                        case 'u':
                        {
                            uint32_t codePoint = 0;
                            if (!ParseHex4(codePoint))
                            {
                                return false;
                            }
                            if (codePoint >= 0xD800 && codePoint <= 0xDBFF)
                            {
                                if (m_json.size() - m_position < 6 || m_json[m_position] != '\\' ||
                                    m_json[m_position + 1] != 'u')
                                {
                                    return false;
                                }
                                m_position += 2;
                                uint32_t low = 0;
                                if (!ParseHex4(low) || low < 0xDC00 || low > 0xDFFF)
                                {
                                    return false;
                                }
                                codePoint = 0x10000 + ((codePoint - 0xD800) << 10) + (low - 0xDC00);
                            }
                            else if (codePoint >= 0xDC00 && codePoint <= 0xDFFF)
                            {
                                return false;
                            }
                            AppendUtf8(codePoint, output);
                            break;
                        }
                        default:
                            return false;
                        }
                    }

                    if (output.size() > kMaxJsonStringBytes)
                    {
                        return false;
                    }
                }
                return false;
            }

            bool ParseBoolean(bool& output)
            {
                if (m_json.substr(m_position, 4) == "true")
                {
                    m_position += 4;
                    output = true;
                    return true;
                }
                if (m_json.substr(m_position, 5) == "false")
                {
                    m_position += 5;
                    output = false;
                    return true;
                }
                return false;
            }

            bool ParseInteger(int& output)
            {
                const size_t start = m_position;
                if (m_position < m_json.size() && m_json[m_position] == '-')
                {
                    ++m_position;
                }
                if (m_position >= m_json.size())
                {
                    return false;
                }
                if (m_json[m_position] == '0')
                {
                    ++m_position;
                    if (m_position < m_json.size() && m_json[m_position] >= '0' && m_json[m_position] <= '9')
                    {
                        return false;
                    }
                }
                else
                {
                    if (m_json[m_position] < '1' || m_json[m_position] > '9')
                    {
                        return false;
                    }
                    while (m_position < m_json.size() && m_json[m_position] >= '0' && m_json[m_position] <= '9')
                    {
                        ++m_position;
                    }
                }

                int64_t parsed = 0;
                const char* begin = m_json.data() + start;
                const char* end = m_json.data() + m_position;
                const auto result = std::from_chars(begin, end, parsed);
                if (result.ec != std::errc{} || result.ptr != end || parsed < std::numeric_limits<int>::min() ||
                    parsed > std::numeric_limits<int>::max())
                {
                    return false;
                }
                output = static_cast<int>(parsed);
                return true;
            }

            bool SkipNumber()
            {
                if (m_position < m_json.size() && m_json[m_position] == '-')
                {
                    ++m_position;
                }
                if (m_position >= m_json.size())
                {
                    return false;
                }
                if (m_json[m_position] == '0')
                {
                    ++m_position;
                }
                else
                {
                    if (m_json[m_position] < '1' || m_json[m_position] > '9')
                    {
                        return false;
                    }
                    while (m_position < m_json.size() && m_json[m_position] >= '0' && m_json[m_position] <= '9')
                    {
                        ++m_position;
                    }
                }
                if (m_position < m_json.size() && m_json[m_position] == '.')
                {
                    ++m_position;
                    const size_t fractionStart = m_position;
                    while (m_position < m_json.size() && m_json[m_position] >= '0' && m_json[m_position] <= '9')
                    {
                        ++m_position;
                    }
                    if (fractionStart == m_position)
                    {
                        return false;
                    }
                }
                if (m_position < m_json.size() && (m_json[m_position] == 'e' || m_json[m_position] == 'E'))
                {
                    ++m_position;
                    if (m_position < m_json.size() && (m_json[m_position] == '+' || m_json[m_position] == '-'))
                    {
                        ++m_position;
                    }
                    const size_t exponentStart = m_position;
                    while (m_position < m_json.size() && m_json[m_position] >= '0' && m_json[m_position] <= '9')
                    {
                        ++m_position;
                    }
                    if (exponentStart == m_position)
                    {
                        return false;
                    }
                }
                return true;
            }

            bool SkipValue(size_t depth)
            {
                if (depth > kMaxJsonDepth || m_position >= m_json.size())
                {
                    return false;
                }

                if (m_json[m_position] == '"')
                {
                    std::string ignored;
                    return ParseString(ignored);
                }
                if (m_json[m_position] == '{')
                {
                    ++m_position;
                    SkipWhitespace();
                    if (Consume('}'))
                    {
                        return true;
                    }
                    size_t entries = 0;
                    while (entries++ < kMaxCollectionEntries)
                    {
                        std::string ignoredKey;
                        if (!ParseString(ignoredKey))
                        {
                            return false;
                        }
                        SkipWhitespace();
                        if (!Consume(':'))
                        {
                            return false;
                        }
                        SkipWhitespace();
                        if (!SkipValue(depth + 1))
                        {
                            return false;
                        }
                        SkipWhitespace();
                        if (Consume('}'))
                        {
                            return true;
                        }
                        if (!Consume(','))
                        {
                            return false;
                        }
                        SkipWhitespace();
                    }
                    return false;
                }
                if (m_json[m_position] == '[')
                {
                    ++m_position;
                    SkipWhitespace();
                    if (Consume(']'))
                    {
                        return true;
                    }
                    size_t entries = 0;
                    while (entries++ < kMaxCollectionEntries)
                    {
                        if (!SkipValue(depth + 1))
                        {
                            return false;
                        }
                        SkipWhitespace();
                        if (Consume(']'))
                        {
                            return true;
                        }
                        if (!Consume(','))
                        {
                            return false;
                        }
                        SkipWhitespace();
                    }
                    return false;
                }
                if (m_json.substr(m_position, 4) == "true" || m_json.substr(m_position, 4) == "null")
                {
                    m_position += 4;
                    return true;
                }
                if (m_json.substr(m_position, 5) == "false")
                {
                    m_position += 5;
                    return true;
                }
                return SkipNumber();
            }

            bool ParseManifestMember(const std::string& key, CrashManifest& manifest)
            {
                if (key == "enginePID")
                {
                    return ParseString(manifest.enginePID);
                }
                if (key == "timestamp")
                {
                    return ParseString(manifest.timestamp);
                }
                if (key == "dumpFile")
                {
                    return ParseString(manifest.dumpFile);
                }
                if (key == "logFile")
                {
                    return ParseString(manifest.logFile);
                }
                if (key == "screenshotFile")
                {
                    return ParseString(manifest.screenshotFile);
                }
                if (key == "zipFile")
                {
                    return ParseString(manifest.zipFile);
                }
                if (key == "crashTitle")
                {
                    return ParseString(manifest.crashTitle);
                }
                if (key == "uploadURL")
                {
                    return ParseDiscardedString();
                }
                if (key == "proxyURL")
                {
                    return ParseDiscardedString();
                }
                if (key == "githubRepo")
                {
                    return ParseDiscardedString();
                }
                if (key == "githubToken")
                {
                    return ParseDiscardedString();
                }
                if (key == "githubLabels")
                {
                    return ParseDiscardedString();
                }
                if (key == "smtpUser")
                {
                    return ParseDiscardedString();
                }
                if (key == "smtpPass")
                {
                    return ParseDiscardedString();
                }
                if (key == "emailTo")
                {
                    return ParseDiscardedString();
                }
                if (key == "emailFrom")
                {
                    return ParseDiscardedString();
                }
                if (key == "requireConsent")
                {
                    return ParseBoolean(manifest.requireConsent);
                }
                if (key == "allowScreenshotRefusal")
                {
                    return ParseBoolean(manifest.allowScreenshotRefusal);
                }
                if (key == "promptUserDescription")
                {
                    return ParseBoolean(manifest.promptUserDescription);
                }
                if (key == "fullMemoryDump")
                {
                    return ParseBoolean(manifest.fullMemoryDump);
                }
                if (key == "timeoutSeconds")
                {
                    int ignored = 0;
                    return ParseInteger(ignored);
                }
                return SkipValue(0);
            }

            bool ParseDiscardedString()
            {
                std::string legacyValue;
                ScopedStringWiper wipeLegacyValue(legacyValue);
                legacyValue.reserve(m_json.size() - m_position);
                return ParseString(legacyValue);
            }

            std::string_view m_json;
            size_t m_position = 0;
            std::unordered_set<std::string> m_seenKeys;
        };

        std::filesystem::path PathFromUtf8(std::string_view path)
        {
#ifdef _WIN32
            try
            {
                return std::filesystem::path(
                    std::u8string_view(reinterpret_cast<const char8_t*>(path.data()), path.size()));
            }
            catch (const std::system_error&)
            {
                return {}; // Invalid UTF-8 is an invalid path, not a reporter crash.
            }
#else
            return {path};
#endif
        }

        std::string PathToUtf8(const std::filesystem::path& path)
        {
#ifdef _WIN32
            const std::u8string utf8 = path.u8string();
            return std::string(reinterpret_cast<const char*>(utf8.data()), utf8.size());
#else
            return path.string();
#endif
        }

        bool SameIdentity(const ArtifactIdentity& lhs, const ArtifactIdentity& rhs)
        {
            return lhs.valid && rhs.valid && lhs.device == rhs.device && lhs.file == rhs.file;
        }

        class ScopedNativeHandle
        {
          public:
#ifdef _WIN32
            using Value = HANDLE;
            static Value Invalid() noexcept { return INVALID_HANDLE_VALUE; }
#else
            using Value = int;
            static constexpr Value Invalid() noexcept { return -1; }
#endif

            ScopedNativeHandle() = default;
            explicit ScopedNativeHandle(Value value) : m_value(value) {}
            ScopedNativeHandle(const ScopedNativeHandle&) = delete;
            ScopedNativeHandle& operator=(const ScopedNativeHandle&) = delete;
            ScopedNativeHandle(ScopedNativeHandle&& other) noexcept : m_value(other.Release()) {}
            ScopedNativeHandle& operator=(ScopedNativeHandle&& other) noexcept
            {
                if (this != &other)
                {
                    Reset();
                    m_value = other.Release();
                }
                return *this;
            }
            ~ScopedNativeHandle() { Reset(); }

            explicit operator bool() const { return m_value != Invalid(); }
            Value Get() const { return m_value; }

          private:
            Value Release()
            {
                const Value value = m_value;
                m_value = Invalid();
                return value;
            }
            void Reset()
            {
                if (m_value == Invalid())
                {
                    return;
                }
#ifdef _WIN32
                CloseHandle(m_value);
#else
                close(m_value);
#endif
                m_value = Invalid();
            }

            Value m_value = Invalid();
        };

        struct PinnedDirectory
        {
            ScopedNativeHandle handle;
            std::filesystem::path path;
            ArtifactIdentity identity;
        };

        bool GetHandleIdentity(ScopedNativeHandle::Value handle, bool requireRegularFile, ArtifactIdentity& identity,
                               std::uint64_t* size = nullptr)
        {
#ifdef _WIN32
            BY_HANDLE_FILE_INFORMATION info{};
            if (!GetFileInformationByHandle(handle, &info) ||
                (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0)
            {
                return false;
            }
            const bool directory = (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
            if (requireRegularFile && (directory || info.nNumberOfLinks != 1))
            {
                return false;
            }
            if (!requireRegularFile && !directory)
            {
                return false;
            }
            identity.device = info.dwVolumeSerialNumber;
            identity.file = (static_cast<std::uint64_t>(info.nFileIndexHigh) << 32) | info.nFileIndexLow;
            identity.valid = true;
            if (size)
            {
                *size = (static_cast<std::uint64_t>(info.nFileSizeHigh) << 32) | info.nFileSizeLow;
            }
#else
            struct stat info
            {
            };
            if (fstat(handle, &info) != 0)
            {
                return false;
            }
            if (requireRegularFile && (!S_ISREG(info.st_mode) || info.st_nlink != 1))
            {
                return false;
            }
            if (!requireRegularFile && !S_ISDIR(info.st_mode))
            {
                return false;
            }
            identity.device = static_cast<std::uint64_t>(info.st_dev);
            identity.file = static_cast<std::uint64_t>(info.st_ino);
            identity.valid = true;
            if (size)
            {
                *size = static_cast<std::uint64_t>(info.st_size);
            }
#endif
            return true;
        }

        bool OpenPinnedDirectory(const std::filesystem::path& root, PinnedDirectory& output)
        {
            std::error_code error;
            const std::filesystem::path absoluteRoot = std::filesystem::absolute(root, error).lexically_normal();
            if (error || absoluteRoot.empty())
            {
                return false;
            }

#ifdef _WIN32
            ScopedNativeHandle handle(CreateFileW(absoluteRoot.c_str(), FILE_READ_ATTRIBUTES,
                                                  FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                                                  FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
#else
            int flags = O_RDONLY;
#ifdef O_DIRECTORY
            flags |= O_DIRECTORY;
#endif
#ifdef O_NOFOLLOW
            flags |= O_NOFOLLOW;
#endif
#ifdef O_CLOEXEC
            flags |= O_CLOEXEC;
#endif
            ScopedNativeHandle handle(open(absoluteRoot.c_str(), flags));
#endif
            ArtifactIdentity identity;
            if (!handle || !GetHandleIdentity(handle.Get(), false, identity))
            {
                return false;
            }

            output.handle = std::move(handle);
            output.path = absoluteRoot;
            output.identity = identity;
            return true;
        }

        bool ArtifactNameInRoot(const PinnedDirectory& root, std::string_view artifactPath, std::filesystem::path& name)
        {
            namespace fs = std::filesystem;
            if (artifactPath.empty())
            {
                return false;
            }

            // Reject aliases before normalization can erase traversal components.
            // A native drive prefix is allowed only as part of a local absolute
            // path; UNC/device namespaces and alternate data streams are refused.
            if (artifactPath.starts_with("\\\\") || artifactPath.starts_with("//"))
            {
                return false;
            }
            const fs::path candidate = PathFromUtf8(artifactPath);
            for (const auto& component : candidate.relative_path())
            {
                if (!IsSafeArtifactLeaf(PathToUtf8(component)))
                {
                    return false;
                }
            }
            if (candidate.is_absolute())
            {
                if (candidate.parent_path() != root.path)
                {
                    return false;
                }
                name = candidate.filename();
            }
            else
            {
                if (candidate.has_parent_path())
                {
                    return false;
                }
                name = candidate;
            }
            return IsSafeArtifactLeaf(PathToUtf8(name));
        }

        bool OpenArtifact(const PinnedDirectory& root, const std::filesystem::path& name, ScopedNativeHandle& output,
                          ArtifactIdentity& identity, std::uint64_t* size = nullptr, bool requestDelete = false)
        {
            if (!IsSafeArtifactLeaf(PathToUtf8(name)))
            {
                return false;
            }
#ifdef _WIN32
            const DWORD access = GENERIC_READ | (requestDelete ? DELETE : 0);
            const DWORD sharing = FILE_SHARE_READ | (requestDelete ? FILE_SHARE_DELETE : 0);
            ScopedNativeHandle handle(CreateFileW((root.path / name).c_str(), access, sharing, nullptr, OPEN_EXISTING,
                                                  FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
#else
            (void)requestDelete;
            // Opening a FIFO can block before fstat has a chance to reject it.
            int flags = O_RDONLY | O_NONBLOCK;
#ifdef O_NOFOLLOW
            flags |= O_NOFOLLOW;
#endif
#ifdef O_CLOEXEC
            flags |= O_CLOEXEC;
#endif
            ScopedNativeHandle handle(openat(root.handle.Get(), name.c_str(), flags));
#endif
            if (!handle || !GetHandleIdentity(handle.Get(), true, identity, size))
            {
                return false;
            }
            output = std::move(handle);
            return true;
        }

        bool RemoveOpenedArtifact(const PinnedDirectory& root, const std::filesystem::path& name,
                                  ScopedNativeHandle::Value handle, const ArtifactIdentity& openedIdentity)
        {
#ifdef _WIN32
            (void)root;
            (void)name;
            (void)openedIdentity;
            FILE_DISPOSITION_INFO disposition{};
            disposition.DeleteFile = TRUE;
            return SetFileInformationByHandle(handle, FileDispositionInfo, &disposition, sizeof(disposition)) != FALSE;
#else
            (void)handle;
            struct stat namedInfo
            {
            };
            if (fstatat(root.handle.Get(), name.c_str(), &namedInfo, AT_SYMLINK_NOFOLLOW) != 0)
            {
                return false;
            }
            ArtifactIdentity namedIdentity;
            namedIdentity.device = static_cast<std::uint64_t>(namedInfo.st_dev);
            namedIdentity.file = static_cast<std::uint64_t>(namedInfo.st_ino);
            namedIdentity.valid = S_ISREG(namedInfo.st_mode) && namedInfo.st_nlink == 1;
            return SameIdentity(openedIdentity, namedIdentity) && unlinkat(root.handle.Get(), name.c_str(), 0) == 0;
#endif
        }

        bool ReadOpenedFile(ScopedNativeHandle::Value handle, std::uint64_t size, size_t maximumBytes,
                            std::string& output)
        {
            if (size > maximumBytes || size > static_cast<std::uint64_t>(std::numeric_limits<size_t>::max()))
            {
                return false;
            }
            output.assign(static_cast<size_t>(size), '\0');
            size_t offset = 0;
#ifdef _WIN32
            LARGE_INTEGER beginning{};
            if (!SetFilePointerEx(handle, beginning, nullptr, FILE_BEGIN))
            {
                return false;
            }
            while (offset < output.size())
            {
                DWORD count = 0;
                const DWORD requested = static_cast<DWORD>(
                    (std::min)(output.size() - offset, static_cast<size_t>(std::numeric_limits<DWORD>::max())));
                if (!ReadFile(handle, output.data() + offset, requested, &count, nullptr) || count == 0)
                {
                    return false;
                }
                offset += count;
            }
#else
            if (lseek(handle, 0, SEEK_SET) < 0)
            {
                return false;
            }
            while (offset < output.size())
            {
                const ssize_t count = read(handle, output.data() + offset, output.size() - offset);
                if (count < 0 && errno == EINTR)
                {
                    continue;
                }
                if (count <= 0)
                {
                    return false;
                }
                offset += static_cast<size_t>(count);
            }
#endif
            return true;
        }

        bool WriteNewFileInDirectory(const PinnedDirectory& root, const std::filesystem::path& name,
                                     std::string_view content)
        {
            if (name.empty() || name.has_parent_path())
            {
                return false;
            }
#ifdef _WIN32
            ScopedNativeHandle handle(CreateFileW((root.path / name).c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                                                  CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
#else
            int flags = O_WRONLY | O_CREAT | O_EXCL;
#ifdef O_NOFOLLOW
            flags |= O_NOFOLLOW;
#endif
#ifdef O_CLOEXEC
            flags |= O_CLOEXEC;
#endif
            ScopedNativeHandle handle(openat(root.handle.Get(), name.c_str(), flags, S_IRUSR | S_IWUSR));
#endif
            if (!handle)
            {
                return false;
            }

            size_t offset = 0;
            while (offset < content.size())
            {
#ifdef _WIN32
                DWORD count = 0;
                const DWORD requested = static_cast<DWORD>(
                    (std::min)(content.size() - offset, static_cast<size_t>(std::numeric_limits<DWORD>::max())));
                if (!WriteFile(handle.Get(), content.data() + offset, requested, &count, nullptr) || count == 0)
                {
                    return false;
                }
#else
                const ssize_t count = write(handle.Get(), content.data() + offset, content.size() - offset);
                if (count < 0 && errno == EINTR)
                {
                    continue;
                }
                if (count <= 0)
                {
                    return false;
                }
#endif
                offset += static_cast<size_t>(count);
            }
            return true;
        }

        bool PinArtifactPath(const PinnedDirectory& root, std::string& artifactPath, ArtifactIdentity& identity,
                             bool required)
        {
            if (artifactPath.empty())
            {
                return !required;
            }

            std::filesystem::path name;
            if (!ArtifactNameInRoot(root, artifactPath, name))
            {
                return false;
            }

            ScopedNativeHandle handle;
            if (!OpenArtifact(root, name, handle, identity))
            {
                return false;
            }
            artifactPath = PathToUtf8(root.path / name);
            return true;
        }

        bool NormalizeManifestArtifacts(CrashManifest& manifest, PinnedDirectory& root)
        {
            if (!PinArtifactPath(root, manifest.logFile, manifest.logIdentity, true) ||
                !PinArtifactPath(root, manifest.dumpFile, manifest.dumpIdentity, false) ||
                !PinArtifactPath(root, manifest.screenshotFile, manifest.screenshotIdentity, false) ||
                !PinArtifactPath(root, manifest.zipFile, manifest.zipIdentity, false))
            {
                return false;
            }

            manifest.artifactRoot = PathToUtf8(root.path);
            manifest.artifactRootIdentity = root.identity;
            return true;
        }

        bool ReadArtifact(const PinnedDirectory& root, const std::string& artifactPath,
                          const ArtifactIdentity& expectedIdentity, size_t maximumBytes, std::string& output)
        {
            std::filesystem::path name;
            if (!ArtifactNameInRoot(root, artifactPath, name))
            {
                return false;
            }

            ScopedNativeHandle handle;
            ArtifactIdentity actualIdentity;
            std::uint64_t size = 0;
            if (!OpenArtifact(root, name, handle, actualIdentity, &size) ||
                !SameIdentity(expectedIdentity, actualIdentity))
            {
                return false;
            }
            return ReadOpenedFile(handle.Get(), size, maximumBytes, output);
        }

        bool ValidateArtifact(const PinnedDirectory& root, const std::string& artifactPath,
                              const ArtifactIdentity& expectedIdentity, bool required)
        {
            if (artifactPath.empty())
            {
                return !required;
            }
            std::filesystem::path name;
            if (!ArtifactNameInRoot(root, artifactPath, name))
            {
                return false;
            }
            ScopedNativeHandle handle;
            ArtifactIdentity actualIdentity;
            return OpenArtifact(root, name, handle, actualIdentity) && SameIdentity(expectedIdentity, actualIdentity);
        }

        bool ParseManifestJsonPayload(std::string_view json, CrashManifest& output)
        {
            if (json.empty() || json.size() > kMaxManifestBytes)
            {
                return false;
            }

            CrashManifest parsed;
            ScopedManifestCredentialWiper wipeParsedCredentials(parsed);
            ManifestJsonReader reader(json);
            if (!reader.Parse(parsed))
            {
                return false;
            }

            SecureWipeTransportConfiguration(output);
            output = std::move(parsed);
            return true;
        }

        bool LoadManifestFromPinnedDirectory(PinnedDirectory& root, const std::filesystem::path& manifestName,
                                             CrashManifest& output, bool consume = false)
        {
            if (manifestName.empty() || manifestName.has_parent_path())
            {
                return false;
            }

            ScopedNativeHandle manifestHandle;
            ArtifactIdentity manifestIdentity;
            std::uint64_t manifestSize = 0;
            if (!OpenArtifact(root, manifestName, manifestHandle, manifestIdentity, &manifestSize, consume) ||
                manifestSize == 0 || manifestSize > kMaxManifestBytes)
            {
                return false;
            }

            std::string json;
            ScopedStringWiper wipeJson(json);
            if (!ReadOpenedFile(manifestHandle.Get(), manifestSize, kMaxManifestBytes, json))
            {
                return false;
            }

            CrashManifest parsed;
            if (!ParseManifestJsonPayload(json, parsed) || parsed.logFile.empty() ||
                !NormalizeManifestArtifacts(parsed, root))
            {
                return false;
            }

            if (consume && !RemoveOpenedArtifact(root, manifestName, manifestHandle.Get(), manifestIdentity))
            {
                return false;
            }

            SecureWipeTransportConfiguration(output);
            output = std::move(parsed);
            return true;
        }

        bool IsReadyManifestName(std::string_view name)
        {
            constexpr std::string_view prefix = "crash_manifest_";
            constexpr std::string_view suffix = ".json";
            if (name.size() != prefix.size() + 16 + suffix.size() || !name.starts_with(prefix) ||
                !name.ends_with(suffix))
            {
                return false;
            }
            for (const char character : name.substr(prefix.size(), 16))
            {
                if (!((character >= '0' && character <= '9') || (character >= 'a' && character <= 'f')))
                {
                    return false;
                }
            }
            return true;
        }

        std::vector<std::filesystem::path> ListReadyManifests(const PinnedDirectory& root)
        {
            std::vector<std::filesystem::path> manifests;
#ifdef _WIN32
            WIN32_FIND_DATAW entry{};
            HANDLE search = FindFirstFileW((root.path / L"crash_manifest_*.json").c_str(), &entry);
            if (search != INVALID_HANDLE_VALUE)
            {
                do
                {
                    const std::filesystem::path name(entry.cFileName);
                    if (IsReadyManifestName(PathToUtf8(name)))
                    {
                        manifests.push_back(name);
                        if (manifests.size() >= kMaxReadyManifests)
                        {
                            break;
                        }
                    }
                } while (FindNextFileW(search, &entry));
                FindClose(search);
            }
#else
            int flags = O_RDONLY;
#ifdef O_DIRECTORY
            flags |= O_DIRECTORY;
#endif
#ifdef O_NOFOLLOW
            flags |= O_NOFOLLOW;
#endif
#ifdef O_CLOEXEC
            flags |= O_CLOEXEC;
#endif
            const int directoryHandle = openat(root.handle.Get(), ".", flags);
            if (directoryHandle < 0)
            {
                return manifests;
            }
            DIR* directory = fdopendir(directoryHandle);
            if (!directory)
            {
                close(directoryHandle);
                return manifests;
            }
            while (const dirent* entry = readdir(directory))
            {
                if (IsReadyManifestName(entry->d_name))
                {
                    manifests.emplace_back(entry->d_name);
                    if (manifests.size() >= kMaxReadyManifests)
                    {
                        break;
                    }
                }
            }
            closedir(directory);
#endif
            std::sort(manifests.begin(), manifests.end(),
                      [](const auto& lhs, const auto& rhs) { return PathToUtf8(lhs) < PathToUtf8(rhs); });
            return manifests;
        }

        bool ClaimManifest(const PinnedDirectory& root, const std::filesystem::path& readyName,
                           std::filesystem::path& claimedName)
        {
            if (!IsReadyManifestName(PathToUtf8(readyName)))
            {
                return false;
            }
            claimedName = readyName;
            claimedName += ".claimed.";
#ifdef _WIN32
            claimedName += std::to_string(GetCurrentProcessId());
#else
            claimedName += std::to_string(getpid());
#endif
#ifdef _WIN32
            return MoveFileExW((root.path / readyName).c_str(), (root.path / claimedName).c_str(),
                               MOVEFILE_WRITE_THROUGH) != FALSE;
#else
            return renameat(root.handle.Get(), readyName.c_str(), root.handle.Get(), claimedName.c_str()) == 0;
#endif
        }

        void RemoveClaimedManifest(const PinnedDirectory& root, const std::filesystem::path& claimedName)
        {
            ScopedNativeHandle handle;
            ArtifactIdentity identity;
            if (OpenArtifact(root, claimedName, handle, identity, nullptr, true))
            {
                RemoveOpenedArtifact(root, claimedName, handle.Get(), identity);
            }
        }

        bool ClaimNextManifest(PinnedDirectory& root, CrashManifest& output, bool& rejectedManifest)
        {
            rejectedManifest = false;
            for (const std::filesystem::path& readyName : ListReadyManifests(root))
            {
                std::filesystem::path claimedName;
                if (!ClaimManifest(root, readyName, claimedName))
                {
                    continue;
                }
                if (LoadManifestFromPinnedDirectory(root, claimedName, output, true))
                {
                    return true;
                }
                rejectedManifest = true;
                RemoveClaimedManifest(root, claimedName);
            }
            return false;
        }
    } // namespace

    bool ParseManifestJson(std::string_view json, CrashManifest& out)
    {
        return ParseManifestJsonPayload(json, out);
    }

    static std::string JsonEscape(const std::string& s)
    {
        std::string out;
        out.reserve(s.size() + 16);
        constexpr char hex[] = "0123456789abcdef";
        for (unsigned char c : s)
        {
            if (c == '"')
            {
                out += "\\\"";
            }
            else if (c == '\\')
            {
                out += "\\\\";
            }
            else if (c == '\b')
            {
                out += "\\b";
            }
            else if (c == '\f')
            {
                out += "\\f";
            }
            else if (c == '\n')
            {
                out += "\\n";
            }
            else if (c == '\r')
            {
                out += "\\r";
            }
            else if (c == '\t')
            {
                out += "\\t";
            }
            else if (c < 0x20)
            {
                out += "\\u00";
                out.push_back(hex[c >> 4]);
                out.push_back(hex[c & 0x0F]);
            }
            else
            {
                out += static_cast<char>(c);
            }
        }
        return out;
    }

    // ============================================================================
    // Manifest I/O
    // ============================================================================

    bool LoadManifest(const std::string& path, CrashManifest& out)
    {
        const std::filesystem::path manifestPath = PathFromUtf8(path);
        PinnedDirectory root;
        if (!OpenPinnedDirectory(
                manifestPath.parent_path().empty() ? std::filesystem::path(".") : manifestPath.parent_path(), root))
        {
            return false;
        }

        std::filesystem::path manifestName;
        if (!ArtifactNameInRoot(root, path, manifestName))
        {
            return false;
        }
        return LoadManifestFromPinnedDirectory(root, manifestName, out);
    }

    bool WriteManifest(const std::string& path, const CrashManifest& m)
    {
        for (const std::string* value :
             {&m.enginePID, &m.timestamp, &m.dumpFile, &m.logFile, &m.screenshotFile, &m.zipFile, &m.crashTitle})
        {
            if (value->size() > kMaxJsonStringBytes)
            {
                return false;
            }
        }
        const std::filesystem::path manifestPath = PathFromUtf8(path);
        PinnedDirectory root;
        if (!OpenPinnedDirectory(
                manifestPath.parent_path().empty() ? std::filesystem::path(".") : manifestPath.parent_path(), root))
        {
            return false;
        }

        std::filesystem::path manifestName;
        if (!ArtifactNameInRoot(root, path, manifestName))
        {
            return false;
        }

        std::ostringstream json;
        json << "{\n";
        json << R"(  "enginePID": ")" << JsonEscape(RedactDiagnosticText(m.enginePID)) << "\",\n";
        json << R"(  "timestamp": ")" << JsonEscape(RedactDiagnosticText(m.timestamp)) << "\",\n";
        json << R"(  "dumpFile": ")" << JsonEscape(m.dumpFile) << "\",\n";
        json << R"(  "logFile": ")" << JsonEscape(m.logFile) << "\",\n";
        json << R"(  "screenshotFile": ")" << JsonEscape(m.screenshotFile) << "\",\n";
        json << R"(  "zipFile": ")" << JsonEscape(m.zipFile) << "\",\n";
        json << R"(  "crashTitle": ")" << JsonEscape(RedactDiagnosticText(m.crashTitle)) << "\",\n";
        json << "  \"requireConsent\": " << (m.requireConsent ? "true" : "false") << ",\n";
        json << "  \"allowScreenshotRefusal\": " << (m.allowScreenshotRefusal ? "true" : "false") << ",\n";
        json << "  \"promptUserDescription\": " << (m.promptUserDescription ? "true" : "false") << ",\n";
        json << "  \"fullMemoryDump\": " << (m.fullMemoryDump ? "true" : "false") << "\n";
        json << "}\n";
        const std::string serialized = json.str();
        return serialized.size() <= kMaxManifestBytes && WriteNewFileInDirectory(root, manifestName, serialized);
    }

    // ============================================================================
    // Console-based crash reporter dialog (cross-platform)
    // ============================================================================

    std::string BuildConsentMessage(const CrashManifest& manifest)
    {
        std::string message = "SparkEngine has crashed. Would you like to review the crash report saved locally?\n\n"
                              "This reporter does not send files automatically. The local report can include ";
        if (!manifest.dumpFile.empty())
        {
            if (manifest.fullMemoryDump)
            {
                message += "a full-memory process dump (which can contain application or user data held in memory), ";
            }
            else
            {
                message += "a minimal process dump or core-location hint (which can still contain limited memory "
                           "and file paths), ";
            }
        }
        message += "stack traces, system and process information, and file paths. These diagnostics may contain "
                   "personal or sensitive data.";

        if (!manifest.screenshotFile.empty() && manifest.allowScreenshotRefusal)
        {
            message += "\n\nA screenshot was captured locally. You can choose whether to consider it part of the local "
                       "report in the next dialog.";
        }
        else if (!manifest.screenshotFile.empty())
        {
            message += "\n\nThe report also includes a screenshot of the last rendered frame.";
        }
        return message;
    }

    std::string TerminalSafe(std::string_view text)
    {
        constexpr char kHex[] = "0123456789abcdef";
        std::string safe;
        safe.reserve(text.size());
        const auto escapeByte = [&](unsigned char byte)
        {
            safe += "\\x";
            safe.push_back(kHex[byte >> 4]);
            safe.push_back(kHex[byte & 0x0F]);
        };

        size_t index = 0;
        while (index < text.size())
        {
            const auto lead = static_cast<unsigned char>(text[index]);
            if (lead < 0x20 || lead == 0x7F)
            {
                escapeByte(lead); // C0 controls (ESC, BEL, CR, LF, ...) and DEL
                ++index;
                continue;
            }
            if (lead < 0x80)
            {
                safe.push_back(static_cast<char>(lead));
                ++index;
                continue;
            }

            // Copy only well-formed UTF-8. A stray byte such as a raw 0x9B is
            // an 8-bit CSI on some terminals, so malformed input is escaped.
            size_t length = 0;
            uint32_t codePoint = 0;
            if (lead >= 0xC2 && lead <= 0xDF)
            {
                length = 2;
                codePoint = lead & 0x1Fu;
            }
            else if (lead >= 0xE0 && lead <= 0xEF)
            {
                length = 3;
                codePoint = lead & 0x0Fu;
            }
            else if (lead >= 0xF0 && lead <= 0xF4)
            {
                length = 4;
                codePoint = lead & 0x07u;
            }
            bool wellFormed = length != 0 && text.size() - index >= length;
            for (size_t offset = 1; wellFormed && offset < length; ++offset)
            {
                const auto continuation = static_cast<unsigned char>(text[index + offset]);
                if ((continuation & 0xC0) != 0x80)
                {
                    wellFormed = false;
                }
                codePoint = (codePoint << 6) | (continuation & 0x3Fu);
            }
            if (wellFormed)
            {
                const bool overlong = (length == 3 && codePoint < 0x800) || (length == 4 && codePoint < 0x10000);
                const bool surrogate = codePoint >= 0xD800 && codePoint <= 0xDFFF;
                wellFormed = !overlong && !surrogate && codePoint <= 0x10FFFF;
            }
            if (!wellFormed)
            {
                escapeByte(lead);
                ++index;
                continue;
            }
            if (codePoint >= 0x80 && codePoint <= 0x9F)
            {
                // C1 controls (CSI, OSC, ...) encoded as UTF-8.
                safe += "\\u00";
                safe.push_back(kHex[codePoint >> 4]);
                safe.push_back(kHex[codePoint & 0x0F]);
            }
            else
            {
                safe.append(text.substr(index, length));
            }
            index += length;
        }
        return safe;
    }

    bool ReadConsentAnswer(std::istream& input, bool emptyMeansYes)
    {
        // A detached watchdog, service, or CI job has stdin closed, redirected
        // from /dev/null, or broken. That is nobody answering, never consent,
        // so a failed read declines regardless of the prompt's default.
        constexpr size_t kMaxAnswerBytes = 64;
        if (!input.good())
        {
            return false;
        }

        // Read at most kMaxAnswerBytes + 1 characters. An unbounded
        // std::getline would buffer a newline-free stdin (a pipe, /dev/zero)
        // until memory ran out before any length check could run.
        std::string answer;
        answer.reserve(kMaxAnswerBytes);
        bool terminated = false;
        char next = 0;
        while (input.get(next))
        {
            if (next == '\n')
            {
                terminated = true;
                break;
            }
            // Overlong input is not an answer. Nothing is drained: the rest
            // of an endless stream would never end, and a declined prompt
            // reads no further input.
            if (answer.size() == kMaxAnswerBytes)
            {
                return false;
            }
            answer.push_back(next);
        }
        // Like std::getline, end of input with nothing read is no answer.
        if (input.bad() || (!terminated && answer.empty()))
        {
            return false;
        }

        const auto isSpace = [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
        const auto first = std::find_if_not(answer.begin(), answer.end(), isSpace);
        const auto last = std::find_if_not(answer.rbegin(), answer.rend(), isSpace).base();
        std::string word = first < last ? std::string(first, last) : std::string{};
        if (word.empty())
        {
            return emptyMeansYes; // Interactive Enter keeps the documented default.
        }

        std::transform(word.begin(), word.end(), word.begin(),
                       [](unsigned char c) { return static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c); });
        return word == "y" || word == "yes";
    }

    namespace
    {
        constexpr std::string_view kCrashReportTitle = "Crash Report";
        constexpr const char* kStoppedInstruction = "SparkEngine stopped unexpectedly";

#ifdef _WIN32
        /// UTF-8 to UTF-16. Malformed bytes in untrusted manifest text become U+FFFD instead of blocking the
        /// consent question. Returns an empty string when @p text is empty or cannot be converted.
        std::wstring ToWide(std::string_view text)
        {
            if (text.empty() || text.size() > static_cast<size_t>(std::numeric_limits<int>::max()))
            {
                return {};
            }
            const int length = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
            if (length <= 0)
            {
                return {};
            }
            std::wstring wide(static_cast<size_t>(length), L'\0');
            if (MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), wide.data(), length) !=
                length)
            {
                return {};
            }
            return wide;
        }

        using TaskDialogIndirectFn = HRESULT(WINAPI*)(const TASKDIALOGCONFIG*, int*, int*, BOOL*);

        /// Shows @p request through comctl32's TaskDialogIndirect, resolved at runtime so no link dependency is
        /// added. Returns the pressed button id, or nullopt when the API is unavailable (no comctl32 v6 manifest)
        /// or the call fails.
        std::optional<int> ShowTaskDialog(const DialogRequest& request, const std::wstring& title,
                                          const std::wstring& instruction, const std::wstring& content)
        {
            const HMODULE comctl = LoadLibraryExW(L"comctl32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
            if (comctl == nullptr)
            {
                return std::nullopt;
            }
            std::optional<int> pressed;
            const auto proc = reinterpret_cast<void*>(GetProcAddress(comctl, "TaskDialogIndirect"));
            if (proc != nullptr)
            {
                TASKDIALOGCONFIG config = {};
                config.cbSize = sizeof(config);
                config.pszWindowTitle = title.c_str();
                config.pszMainInstruction = instruction.empty() ? nullptr : instruction.c_str();
                config.pszContent = content.c_str();
                config.dwCommonButtons = request.askYesNo ? (TDCBF_YES_BUTTON | TDCBF_NO_BUTTON) : TDCBF_OK_BUTTON;
                config.nDefaultButton = request.askYesNo ? (request.defaultNo ? IDNO : IDYES) : IDOK;
                switch (request.icon)
                {
                case DialogIcon::Shield:
                    config.pszMainIcon = TD_SHIELD_ICON;
                    break;
                case DialogIcon::Warning:
                    config.pszMainIcon = TD_WARNING_ICON;
                    break;
                case DialogIcon::Information:
                    config.pszMainIcon = TD_INFORMATION_ICON;
                    break;
                }
                int button = 0;
                if (SUCCEEDED(reinterpret_cast<TaskDialogIndirectFn>(proc)(&config, &button, nullptr, nullptr)))
                {
                    pressed = button;
                }
            }
            FreeLibrary(comctl);
            return pressed;
        }

        /// MessageBoxW fallback. Without an interactive desktop it returns 0, which is a failure, not IDYES.
        DialogAnswer ShowMessageBox(const DialogRequest& request, const std::wstring& title,
                                    const std::wstring& instruction, const std::wstring& content)
        {
            const std::wstring text = instruction.empty() ? content : instruction + L"\n\n" + content;
            UINT style = request.askYesNo ? MB_YESNO : MB_OK;
            style |= request.icon == DialogIcon::Information ? MB_ICONINFORMATION : MB_ICONWARNING;
            if (request.askYesNo && request.defaultNo)
            {
                style |= MB_DEFBUTTON2;
            }
            const int pressed = MessageBoxW(nullptr, text.c_str(), title.c_str(), style);
            if (pressed == 0)
            {
                return DialogAnswer::Failed;
            }
            return pressed == (request.askYesNo ? IDYES : IDOK) ? DialogAnswer::Yes : DialogAnswer::No;
        }

        /// Native Windows backend: TaskDialogIndirect when available, MessageBoxW otherwise.
        DialogAnswer ShowNativeDialog(const DialogRequest& request)
        {
            const std::wstring title = ToWide(request.title);
            const std::wstring instruction = ToWide(request.instruction);
            const std::wstring content = ToWide(request.content);
            if ((!request.title.empty() && title.empty()) || (!request.instruction.empty() && instruction.empty()) ||
                (!request.content.empty() && content.empty()))
            {
                return DialogAnswer::Failed;
            }
            if (const std::optional<int> pressed = ShowTaskDialog(request, title, instruction, content))
            {
                return *pressed == (request.askYesNo ? IDYES : IDOK) ? DialogAnswer::Yes : DialogAnswer::No;
            }
            return ShowMessageBox(request, title, instruction, content);
        }
#endif
    } // namespace

    ReporterUi MakeDialogReporterUi(DialogBackend backend)
    {
        // Any backend failure, including an exception, is a decline.
        const auto show = [backend = std::move(backend)](const DialogRequest& request)
        {
            if (!backend)
            {
                return DialogAnswer::Failed;
            }
            try
            {
                return backend(request);
            }
            catch (...)
            {
                return DialogAnswer::Failed;
            }
        };

        ReporterUi ui;
        ui.ask = [show](const std::string& message, const char* title, bool publication)
        {
            DialogRequest request;
            request.title = title != nullptr ? title : "";
            if (request.title == kCrashReportTitle)
            {
                request.instruction = kStoppedInstruction;
            }
            request.content = message;
            request.icon = publication ? DialogIcon::Shield : DialogIcon::Information;
            request.askYesNo = true;
            request.defaultNo = publication;
            return show(request) == DialogAnswer::Yes;
        };
        ui.notifyIssueOutcome = [show](const std::string& message, bool confirmed)
        {
            std::cerr << message << '\n';
            // The engine launches this reporter detached on Windows, so stderr
            // cannot be the only place a playtester sees delivery status. The
            // issue URL stays plain text: no hyperlink, no shell launch.
            DialogRequest request;
            request.title = confirmed ? "SparkEngine Issue created" : "SparkEngine Issue not confirmed";
            request.content = message;
            request.icon = confirmed ? DialogIcon::Information : DialogIcon::Warning;
            show(request);
        };
        return ui;
    }

    ReporterUi PlatformReporterUi()
    {
#ifdef _WIN32
        return MakeDialogReporterUi(ShowNativeDialog);
#else
        ReporterUi ui;
        ui.ask = [](const std::string& message, const char* title, bool publication)
        {
            (void)title;
            // A yes that authorizes a public post must be typed, not defaulted.
            std::cerr << message << (publication ? "\n[y/N]: " : "\n[Y/n]: ");
            return ReadConsentAnswer(std::cin, !publication);
        };
        ui.notifyIssueOutcome = [](const std::string& message, bool confirmed)
        {
            (void)confirmed;
            std::cerr << message << '\n';
        };
        return ui;
#endif
    }

    int SymbolicateCrashFile(const std::string& path)
    {
        constexpr size_t maximumLogBytes = 8ULL * 1024 * 1024;
        std::string log;
        const auto inputPath = PathFromUtf8(path);
        if (inputPath.empty())
        {
            return 2;
        }
        if (inputPath.extension() == ".json")
        {
            CrashManifest manifest;
            PinnedDirectory root;
            if (!LoadManifest(path, manifest) || !OpenPinnedDirectory(PathFromUtf8(manifest.artifactRoot), root) ||
                !SameIdentity(manifest.artifactRootIdentity, root.identity) ||
                !ReadArtifact(root, manifest.logFile, manifest.logIdentity, maximumLogBytes, log))
            {
                std::cerr << "Symbolication rejected: could not safely read the report's local log.\n";
                return 2;
            }
        }
        else
        {
            std::error_code error;
            const auto absolute = std::filesystem::absolute(inputPath, error);
            PinnedDirectory root;
            ScopedNativeHandle handle;
            ArtifactIdentity identity;
            uint64_t size = 0;
            if (error || !OpenPinnedDirectory(absolute.parent_path(), root) ||
                !OpenArtifact(root, absolute.filename(), handle, identity, &size) ||
                !ReadOpenedFile(handle.Get(), size, maximumLogBytes, log))
            {
                std::cerr << "Symbolication rejected: could not safely read the bounded local log.\n";
                return 2;
            }
        }
        const auto frames = NormalizeStackFrames(log);
        const std::string signature = ComputeStackSignature(log);
        if (signature.empty())
        {
            std::cerr << "No recorded symbol-relative frames are available; raw addresses cannot be resolved "
                         "without matching local symbols.\n";
            return 2;
        }
        std::cout << "Recorded symbols and module-relative offsets (no external symbol lookup):\n";
        for (size_t index = 0; index < frames.size(); ++index)
        {
            std::cout << index << " " << TerminalSafe(RedactDiagnosticText(frames[index])) << '\n';
        }
        std::cout << "Stack signature: " << signature << '\n';
        return 0;
    }

    int RunCrashReporter(const CrashManifest& manifest)
    {
        return RunCrashReporter(manifest, PlatformReporterUi());
    }

    int RunCrashReporter(const CrashManifest& untrustedManifest, const ReporterUi& ui)
    {
        CrashManifest manifest = untrustedManifest;
        SecureWipeTransportConfiguration(manifest);
        PinnedDirectory root;
        if (manifest.artifactRoot.empty() || !manifest.artifactRootIdentity.valid ||
            !OpenPinnedDirectory(PathFromUtf8(manifest.artifactRoot), root) ||
            !SameIdentity(manifest.artifactRootIdentity, root.identity) ||
            !ValidateArtifact(root, manifest.logFile, manifest.logIdentity, true) ||
            !ValidateArtifact(root, manifest.dumpFile, manifest.dumpIdentity, false) ||
            !ValidateArtifact(root, manifest.screenshotFile, manifest.screenshotIdentity, false) ||
            !ValidateArtifact(root, manifest.zipFile, manifest.zipIdentity, false))
        {
            std::cerr << "Crash report rejected: the private artifact root or a file identity changed.\n";
            return 2;
        }

        constexpr auto kMaxCrashLogBytes = static_cast<size_t>(8 * 1024 * 1024);
        std::string crashLog;
        if (!ReadArtifact(root, manifest.logFile, manifest.logIdentity, kMaxCrashLogBytes, crashLog))
        {
            std::cerr << "Crash report rejected: the crash log could not be read safely within the size limit.\n";
            return 2;
        }

        std::cerr << "\n";
        std::cerr << "================================================================\n";
        std::cerr << "       SPARK ENGINE CRASH REPORTER\n";
        std::cerr << "================================================================\n";
        std::cerr << "\n";
        // Manifest strings are untrusted and may decode JSON escapes into
        // terminal control sequences, so every one is rendered inert.
        std::cerr << "The engine has crashed: " << TerminalSafe(RedactDiagnosticText(manifest.crashTitle)) << "\n";
        std::cerr << "Timestamp: " << TerminalSafe(RedactDiagnosticText(manifest.timestamp)) << "\n";
        std::cerr << "Crash log: " << TerminalSafe(RedactDiagnosticText(manifest.logFile)) << "\n";
        std::cerr << "Crash log bytes read safely: " << crashLog.size() << "\n";
        const std::string stackSignature = ComputeStackSignature(crashLog);
        if (!stackSignature.empty())
        {
            std::cerr << "Stack signature: " << stackSignature << '\n';
        }
        if (!manifest.dumpFile.empty())
        {
            std::cerr << "Dump file: " << TerminalSafe(RedactDiagnosticText(manifest.dumpFile)) << "\n";
        }
        if (!manifest.screenshotFile.empty())
        {
            std::cerr << "Screenshot: " << TerminalSafe(RedactDiagnosticText(manifest.screenshotFile)) << "\n";
        }
        if (!manifest.zipFile.empty())
        {
            std::cerr << "Prebuilt archive: ignored by this read-only reporter\n";
        }
        std::cerr << "\n";

        // This setting is user-local. No manifest field, including the legacy
        // transport fields or requireConsent, can opt a user into publishing.
        const bool autoIssues = AutoIssuesEnabled();
        if (autoIssues)
        {
            std::cerr << "Automatic GitHub Issues are enabled by this user's local setting. "
                         "Issue metadata will be public; no crash artifacts will be sent.\n";
        }
        // Only automatic-Issue runs report an outcome, and every one of them
        // asked the user first, so the outcome is always shown.
        const auto showIssueOutcome = [&](const std::string& message, bool confirmed)
        {
            if (ui.notifyIssueOutcome)
            {
                try
                {
                    ui.notifyIssueOutcome(message, confirmed);
                    return;
                }
                catch (...)
                {
                    // Delivery state is already persisted. Keep the fallback notification below.
                    std::fputs("Could not display the crash report outcome in the UI.\n", stderr);
                }
            }
            std::cerr << message << '\n';
        };
        constexpr std::string_view manualIssueUrl = "https://github.com/Krilliac/SparkEngine/issues/new";

        const auto askConsent = [&ui](const std::string& message, const char* title, bool publication)
        {
            try
            {
                return ui.ask && ui.ask(message, title, publication);
            }
            catch (...)
            {
                return false;
            }
        };

        // Consent. manifest.requireConsent only controls the local review
        // prompt; it comes from the manifest (or the engine's screenshot
        // setting) and must never waive the per-crash confirmation of a
        // public post. With automatic Issues enabled the prompt is mandatory
        // and defaults to No, so an unattended run publishes nothing.
        bool shouldReview = true;
        if (manifest.requireConsent || autoIssues)
        {
            std::string consentMessage = BuildConsentMessage(manifest);
            if (autoIssues)
            {
                consentMessage += "\n\nIf you continue, a metadata-only GitHub Issue will be attempted publicly. "
                                  "No log, dump, screenshot, path, or description will be sent.";
            }
            shouldReview = askConsent(consentMessage, "Crash Report", autoIssues); // no dialog declines
        }

        if (!shouldReview)
        {
            std::cerr << "Crash report review declined. No files were sent or modified; artifacts remain local.\n";
            return 0;
        }

        // Screenshot consent
        bool includeScreenshot = true;
        if (manifest.allowScreenshotRefusal && !manifest.screenshotFile.empty())
        {
            includeScreenshot = askConsent("Include a screenshot of the last rendered frame with the crash report?",
                                           "Screenshot Consent", false);
        }

        if (!includeScreenshot && !manifest.screenshotFile.empty())
        {
            std::cerr << "Screenshot excluded from this review. Raw local artifacts were not modified.\n";
            manifest.screenshotFile.clear();
        }
        // Prebuilt archives can contain a screenshot or other stale bytes from
        // before the consent choice. This executable never reuses them.
        manifest.zipFile.clear();

        if (manifest.promptUserDescription)
        {
            std::cerr << "This read-only reporter does not append descriptions to crash files.\n";
        }

        std::cerr << "\nCrash report remains saved locally. No crash artifacts were modified or uploaded.\n";
        if (autoIssues)
        {
            const std::string receiptKey = CrashReceiptKey(manifest);
            const std::string incidentId = GeneratePublicIncidentId();
            if (incidentId.empty())
            {
                showIssueOutcome("Automatic issue not attempted: secure incident ID unavailable. Report manually at " +
                                     std::string(manualIssueUrl),
                                 false);
                return 3;
            }
            const PreparedAutoIssue prepared = PrepareAutoIssue(manifest, incidentId);
            if (!prepared.ready)
            {
                showIssueOutcome("Automatic issue not attempted: " + prepared.reason +
                                     ". Local artifacts remain available. Incident ID: " + incidentId +
                                     ". Report manually at " + std::string(manualIssueUrl) +
                                     " or retry after GitHub CLI setup.",
                                 false);
                return 3;
            }
            // Claim before making an external request. A timeout or lost reply
            // is uncertain, so automatic retry could create duplicate issues.
            const std::filesystem::path receiptName = "issue_attempt_" + receiptKey + ".txt";
            if (!WriteNewFileInDirectory(root, receiptName,
                                         "Public incident: " + incidentId +
                                             "\nAutomatic issue attempt started; outcome may be uncertain. "
                                             "Do not retry automatically.\n"))
            {
                showIssueOutcome(
                    "Automatic issue not attempted: incident already claimed or local receipt unavailable. "
                    "Check existing GitHub Issues before reporting again.",
                    false);
                return 3;
            }
            const AutoIssueResult issue = SubmitPreparedAutoIssue(prepared);
            const std::filesystem::path resultName = "issue_result_" + receiptKey + ".txt";
            const std::string resultText = issue.delivered ? "confirmed\n" + issue.issueUrl + "\n" : "unconfirmed\n";
            if (!WriteNewFileInDirectory(root, resultName, resultText))
            {
                showIssueOutcome("Automatic issue outcome could not be saved locally. Incident ID: " + incidentId +
                                     ". Check GitHub Issues before any manual retry.",
                                 false);
                return 3;
            }
            if (issue.delivered)
            {
                showIssueOutcome("Automatic GitHub Issue created: " + issue.issueUrl + "\nIncident ID: " + incidentId,
                                 true);
                return 0;
            }
            showIssueOutcome("Automatic GitHub Issue not confirmed: " + issue.reason +
                                 ". Local crash artifacts remain available. Incident ID: " + incidentId +
                                 ". Check GitHub Issues before reporting manually.",
                             false);
            return 3;
        }
        std::cerr << "No files were modified, archived, or uploaded.\n";
        return 0;
    }

    int ShowAutoIssueStatus(const std::string& crashDirectory)
    {
        PinnedDirectory root;
        if (!OpenPinnedDirectory(PathFromUtf8(crashDirectory), root))
        {
            std::cerr << "Cannot open a private crash directory for issue status.\n";
            return 2;
        }
        constexpr std::string_view prefix = "issue_attempt_";
        constexpr std::string_view suffix = ".txt";
        std::vector<std::filesystem::path> receipts;
        std::error_code error;
        size_t entries = 0;
        for (const auto& entry : std::filesystem::directory_iterator(root.path, error))
        {
            if (++entries > 4096)
            {
                break;
            }
            const std::filesystem::path name = entry.path().filename();
            const std::string text = PathToUtf8(name);
            if (text.size() != prefix.size() + 16 + suffix.size() || !text.starts_with(prefix) ||
                !text.ends_with(suffix))
            {
                continue;
            }
            if (!std::all_of(text.begin() + static_cast<std::ptrdiff_t>(prefix.size()),
                             text.end() - static_cast<std::ptrdiff_t>(suffix.size()),
                             [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); }))
            {
                continue;
            }
            receipts.push_back(name);
            if (receipts.size() == 32)
            {
                break;
            }
        }
        if (error)
        {
            std::cerr << "Cannot enumerate issue receipts safely.\n";
            return 2;
        }
        std::sort(receipts.begin(), receipts.end());
        if (receipts.empty())
        {
            std::cout << "No automatic issue attempts found.\n";
            return 0;
        }
        constexpr std::string_view urlPrefix = "https://github.com/Krilliac/SparkEngine/issues/";
        for (const std::filesystem::path& receiptName : receipts)
        {
            ScopedNativeHandle receiptHandle;
            ArtifactIdentity identity;
            if (!OpenArtifact(root, receiptName, receiptHandle, identity))
            {
                continue;
            }
            const std::string key = PathToUtf8(receiptName).substr(prefix.size(), 16);
            const std::filesystem::path resultName = "issue_result_" + key + ".txt";
            ScopedNativeHandle resultHandle;
            ArtifactIdentity resultIdentity;
            std::uint64_t resultBytes = 0;
            std::string status;
            if (OpenArtifact(root, resultName, resultHandle, resultIdentity, &resultBytes) && resultBytes <= 256)
            {
                (void)ReadOpenedFile(resultHandle.Get(), resultBytes, 256, status);
            }
            std::cout << "Incident " << key << ": ";
            if (status.starts_with("confirmed\n"))
            {
                std::string_view url(status.data() + 10, status.size() - 10);
                if (!url.empty() && url.back() == '\n')
                {
                    url.remove_suffix(1);
                }
                if (url.starts_with(urlPrefix) && url.size() > urlPrefix.size() &&
                    std::all_of(url.begin() + static_cast<std::ptrdiff_t>(urlPrefix.size()), url.end(),
                                [](char c) { return c >= '0' && c <= '9'; }))
                {
                    std::cout << "confirmed " << url << '\n';
                    continue;
                }
            }
            std::cout << (status == "unconfirmed\n" ? "unconfirmed" : "outcome unavailable") << '\n';
        }
        return 0;
    }

    // ============================================================================
    // Watchdog mode — monitor engine process
    // ============================================================================

    static bool IsProcessAlive(const std::string& pidStr)
    {
        if (pidStr.empty())
        {
            return false;
        }

        std::uint64_t parsedPid = 0;
        const auto [end, error] = std::from_chars(pidStr.data(), pidStr.data() + pidStr.size(), parsedPid);
        if (error != std::errc{} || end != pidStr.data() + pidStr.size() || parsedPid == 0)
        {
            return false;
        }

#ifdef _WIN32
        if (parsedPid > (std::numeric_limits<DWORD>::max)())
        {
            return false;
        }
        const DWORD pid = static_cast<DWORD>(parsedPid);
        HANDLE hProcess = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (!hProcess)
        {
            return false;
        }
        DWORD exitCode = 0;
        GetExitCodeProcess(hProcess, &exitCode);
        CloseHandle(hProcess);
        return (exitCode == STILL_ACTIVE);
#else
        if (parsedPid > static_cast<std::uint64_t>((std::numeric_limits<pid_t>::max)()))
        {
            return false;
        }
        const auto pid = static_cast<pid_t>(parsedPid);
        return kill(pid, 0) == 0 || errno == EPERM;
#endif
    }

    int WatchAndReport(const std::string& manifestDir, const std::string& enginePID)
    {
        std::cerr << "[CrashReporter] Watching engine process (PID " << TerminalSafe(enginePID) << ")...\n";

        PinnedDirectory manifestRoot;
        if (!OpenPinnedDirectory(PathFromUtf8(manifestDir), manifestRoot))
        {
            std::cerr << "[CrashReporter] Refusing untrusted or replaced manifest directory.\n";
            return 2;
        }
        int result = 0;
        bool engineExitObserved = false;

        // Atomically claim and drain every ready manifest before considering
        // process exit. A final grace interval catches publications racing exit.
        while (true)
        {
            CrashManifest manifest;
            bool rejectedManifest = false;
            const bool manifestLoaded = ClaimNextManifest(manifestRoot, manifest, rejectedManifest);
            if (rejectedManifest)
            {
                std::cerr << "[CrashReporter] Crash manifest rejected.\n";
                result = 2;
            }
            if (manifestLoaded)
            {
                std::cerr << "[CrashReporter] Crash manifest detected!\n";
                const int reportResult = RunCrashReporter(manifest);
                if (reportResult != 0)
                {
                    result = reportResult;
                }
                continue;
            }

            if (!IsProcessAlive(enginePID))
            {
                if (!engineExitObserved)
                {
                    engineExitObserved = true;
                    std::this_thread::sleep_for(std::chrono::milliseconds(500));
                    continue;
                }
                std::cerr << "[CrashReporter] Engine exited normally.\n";
                return result;
            }

            engineExitObserved = false;
            std::this_thread::sleep_for(std::chrono::milliseconds(500));
        }
    }

} // namespace SparkCrashReporter
