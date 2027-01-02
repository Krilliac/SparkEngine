/**
 * @file SaveFileDurability.cpp
 * @brief Exclusive staging writes, atomic replace, atomic copy and whole-document writes.
 */

#include <type_traits>
#include "SaveFileDurability.h"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <limits>
#include <random>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace Spark::SaveFileDurability
{
    namespace
    {
        /// Unlink-and-retry rounds when something re-occupies the staging name between the
        /// unlink and the exclusive create. Past this the write fails closed.
        constexpr int kMaxStagingCreateAttempts = 3;

        /// Chunk size for CopyFileAtomically's streamed copy.
        constexpr std::size_t kCopyChunkBytes = std::size_t{64} * 1024;

        char AsciiUpper(char c) noexcept
        {
            return (c >= 'a' && c <= 'z') ? static_cast<char>(c - ('a' - 'A')) : c;
        }

        wchar_t AsciiUpperWide(wchar_t c) noexcept
        {
            return (c >= L'a' && c <= L'z') ? static_cast<wchar_t>(c - (L'a' - L'A')) : c;
        }

        std::filesystem::path StripTrailingSeparators(const std::filesystem::path& rawPath)
        {
            std::filesystem::path cleaned = rawPath;
            const std::filesystem::path root = cleaned.root_path();
            while (!cleaned.empty() && cleaned != root && !cleaned.has_filename())
            {
                const std::filesystem::path parent = cleaned.parent_path();
                if (parent == cleaned)
                {
                    break;
                }
                cleaned = parent;
            }
            return cleaned;
        }

        bool IsStrictLexicalPrefix(const std::filesystem::path& prefix, const std::filesystem::path& target,
                                   std::size_t& outPrefixComponents)
        {
            outPrefixComponents = 0;
            if (prefix.empty() || target.empty())
            {
                return false;
            }
            auto pIt = prefix.begin();
            auto tIt = target.begin();
            std::size_t matched = 0;
            for (; pIt != prefix.end() && tIt != target.end(); ++pIt, ++tIt)
            {
                if (pIt->empty())
                {
                    continue;
                }
#if defined(_WIN32)
                const std::wstring& lhs = pIt->native();
                const std::wstring& rhs = tIt->native();
                if (lhs.size() != rhs.size())
                {
                    return false;
                }
                for (std::size_t i = 0; i < lhs.size(); ++i)
                {
                    if (AsciiUpperWide(lhs[i]) != AsciiUpperWide(rhs[i]))
                    {
                        return false;
                    }
                }
#else
                if (*pIt != *tIt)
                {
                    return false;
                }
#endif
                ++matched;
            }
            if (pIt != prefix.end())
            {
                return false;
            }
            while (tIt != target.end() && tIt->empty())
            {
                ++tIt;
            }
            if (tIt == target.end())
            {
                return false; // Equal, not a strict prefix.
            }
            outPrefixComponents = matched;
            return true;
        }

        struct PathAnchor
        {
            std::filesystem::path root;
            std::size_t components = 0;
        };

        // Trust only a strict prefix. Even a path naming a host root itself must be inspected.
        PathAnchor FindAnchor(const std::filesystem::path& absolute, const std::filesystem::path& cwd)
        {
            PathAnchor anchor;
            const auto consider = [&](const std::filesystem::path& candidate)
            {
                std::size_t count = 0;
                if (candidate.is_absolute() && IsStrictLexicalPrefix(candidate, absolute, count) &&
                    count > anchor.components)
                {
                    anchor = {candidate, count};
                }
            };
            consider(cwd);
            std::error_code ec;
            const auto temp = std::filesystem::temp_directory_path(ec);
            if (!ec)
            {
                consider(StripTrailingSeparators(temp));
            }
#if defined(_WIN32)
            const DWORD size = ::GetEnvironmentVariableW(L"USERPROFILE", nullptr, 0);
            if (size != 0)
            {
                std::vector<wchar_t> profile(size);
                const DWORD length = ::GetEnvironmentVariableW(L"USERPROFILE", profile.data(), size);
                if (length != 0 && length < size)
                {
                    consider(StripTrailingSeparators(profile.data()));
                }
            }
#else
            if (const char* home = std::getenv("HOME"))
            {
                consider(StripTrailingSeparators(home));
            }
#endif
            return anchor;
        }

#if defined(_WIN32)
        std::error_code LastWindowsError()
        {
            return {static_cast<int>(::GetLastError()), std::system_category()};
        }

        constexpr bool IsNameSurrogateReparseTag(DWORD tag)
        {
            return IsReparseTagNameSurrogate(tag) || tag == IO_REPARSE_TAG_SYMLINK || tag == IO_REPARSE_TAG_MOUNT_POINT;
        }

        static_assert(IsNameSurrogateReparseTag(IO_REPARSE_TAG_MOUNT_POINT));
#ifdef IO_REPARSE_TAG_CLOUD
        static_assert(!IsNameSurrogateReparseTag(IO_REPARSE_TAG_CLOUD));
#endif

        bool VerifyHandle(HANDLE handle, bool directory, std::error_code& error)
        {
            BY_HANDLE_FILE_INFORMATION info{};
            FILE_ATTRIBUTE_TAG_INFO tagInfo{};
            if (!::GetFileInformationByHandle(handle, &info) ||
                !::GetFileInformationByHandleEx(handle, FileAttributeTagInfo, &tagInfo, sizeof(tagInfo)))
            {
                error = LastWindowsError();
                return false;
            }
            if (((info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) != directory ||
                (!directory && info.nNumberOfLinks != 1) ||
                ((tagInfo.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) &&
                 IsNameSurrogateReparseTag(tagInfo.ReparseTag)))
            {
                error = std::make_error_code(std::errc::operation_not_permitted);
                return false;
            }
            return true;
        }

        bool FinalDirectoryPath(HANDLE handle, std::filesystem::path& result, std::error_code& error)
        {
            const DWORD size = ::GetFinalPathNameByHandleW(handle, nullptr, 0, FILE_NAME_NORMALIZED);
            if (size == 0)
            {
                error = LastWindowsError();
                return false;
            }
            std::vector<wchar_t> buffer(size);
            const DWORD length = ::GetFinalPathNameByHandleW(handle, buffer.data(), size, FILE_NAME_NORMALIZED);
            if (length == 0 || length >= size)
            {
                error = length == 0 ? LastWindowsError() : std::make_error_code(std::errc::filename_too_long);
                return false;
            }
            result = StripTrailingSeparators(buffer.data());
            return true;
        }
#else
        std::error_code LastPosixError()
        {
            return {errno, std::generic_category()};
        }
#endif

        // Keep the absolute spelling used to open the directories for every subsequent Windows
        // operation, including cleanup. A concurrent change to the process cwd cannot retarget it.
        class PinnedDirectoryChain
        {
          public:
            PinnedDirectoryChain() = default;
            PinnedDirectoryChain(const PinnedDirectoryChain&) = delete;
            PinnedDirectoryChain& operator=(const PinnedDirectoryChain&) = delete;
            ~PinnedDirectoryChain()
            {
#if defined(_WIN32)
                for (HANDLE handle : m_handles)
                {
                    ::CloseHandle(handle);
                }
#endif
            }

            const std::filesystem::path& Target() const { return m_target; }

            bool Prepare(const std::filesystem::path& input, std::error_code& error)
            {
                if (HasUnsafePathComponents(input, /*rejectTraversalSegments=*/false))
                {
                    error = std::make_error_code(std::errc::invalid_argument);
                    return false;
                }
#if defined(_WIN32)
                m_target = std::filesystem::absolute(input, error);
                if (error)
                {
                    return false;
                }
                const auto cwd = std::filesystem::current_path(error);
                if (error)
                {
                    return false;
                }
                const auto anchor = FindAnchor(m_target, StripTrailingSeparators(cwd));
                auto current = anchor.root;
                const auto parent = m_target.parent_path();
                if (!current.empty() && !Pin(current, error))
                {
                    return false;
                }
                std::size_t seen = 0;
                for (const auto& component : parent)
                {
                    if (component.empty() || ++seen <= anchor.components)
                    {
                        continue;
                    }
                    current /= component;
                    if (current == parent.root_name() || (current == parent.root_path() && current != parent))
                    {
                        continue;
                    }
                    if (!Pin(current, error))
                    {
                        return false;
                    }
                }
                if (!anchor.root.empty() && m_handles.size() > 1)
                {
                    std::filesystem::path rootFinal, parentFinal;
                    if (!FinalDirectoryPath(m_handles.front(), rootFinal, error) ||
                        !FinalDirectoryPath(m_handles.back(), parentFinal, error))
                    {
                        return false;
                    }
                    std::size_t matched = 0;
                    if (!IsStrictLexicalPrefix(rootFinal, parentFinal, matched))
                    {
                        error = std::make_error_code(std::errc::operation_not_permitted);
                        return false;
                    }
                }
#else
                m_target = input;
#endif
                return true;
            }

          private:
            std::filesystem::path m_target;
#if defined(_WIN32)
            bool Pin(const std::filesystem::path& directory, std::error_code& error)
            {
                // Allocate before opening so even an allocation failure cannot leak the handle.
                // Nested saves request only list (read) access, never DELETE.
                m_handles.push_back(INVALID_HANDLE_VALUE);
                m_handles.back() =
                    ::CreateFileW(directory.c_str(), FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                  OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
                if (m_handles.back() == INVALID_HANDLE_VALUE)
                {
                    error = LastWindowsError();
                    m_handles.pop_back();
                    return false;
                }
                return VerifyHandle(m_handles.back(), true, error);
            }

            std::vector<HANDLE> m_handles;
#endif
        };

        /**
         * A staging file this process created itself: exclusive create, no link following,
         * and writes and the flush go through the one verified handle. Nothing is ever
         * reopened by name.
         */
        class ExclusiveStagingFile
        {
          public:
            ExclusiveStagingFile() = default;
            ExclusiveStagingFile(const ExclusiveStagingFile&) = delete;
            ExclusiveStagingFile& operator=(const ExclusiveStagingFile&) = delete;
            ~ExclusiveStagingFile() { CloseQuietly(); }

            /// Create @p path; fails when anything (file, link, directory) already has the name.
            bool TryCreate(const std::filesystem::path& path, std::error_code& error)
            {
#if defined(_WIN32)
                m_handle = ::CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                         FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
                if (m_handle == INVALID_HANDLE_VALUE)
                {
                    error = LastWindowsError();
                    return false;
                }
#else
                int flags = O_WRONLY | O_CREAT | O_EXCL;
#if defined(O_NOFOLLOW)
                flags |= O_NOFOLLOW;
#endif
#if defined(O_CLOEXEC)
                flags |= O_CLOEXEC;
#endif
                // 0666 minus the umask: the same mode the previous std::ofstream staging produced.
                m_fd = ::open(path.c_str(), flags, 0666);
                if (m_fd < 0)
                {
                    error = LastPosixError();
                    return false;
                }
#endif
                return true;
            }

            /// The handle must name a fresh regular file with one link and no redirection.
            bool VerifyFreshRegularFile(std::error_code& error) const
            {
#if defined(_WIN32)
                return VerifyHandle(m_handle, false, error);
#else
                struct stat info
                {
                };
                if (::fstat(m_fd, &info) != 0)
                {
                    error = LastPosixError();
                    return false;
                }
                if (!S_ISREG(info.st_mode) || info.st_nlink != 1)
                {
                    error = std::make_error_code(std::errc::operation_not_permitted);
                    return false;
                }
                return true;
#endif
            }

            bool Write(const char* data, std::size_t size, std::error_code& error)
            {
                while (size > 0)
                {
#if defined(_WIN32)
                    const DWORD request = static_cast<DWORD>(std::min<std::size_t>(size, std::size_t{1} << 30));
                    DWORD written = 0;
                    if (!::WriteFile(m_handle, data, request, &written, nullptr))
                    {
                        error = LastWindowsError();
                        return false;
                    }
                    if (written == 0)
                    {
                        error = std::make_error_code(std::errc::io_error);
                        return false;
                    }
#else
                    const std::size_t request =
                        std::min<std::size_t>(size, static_cast<std::size_t>(std::numeric_limits<ssize_t>::max()));
                    const ssize_t written = ::write(m_fd, data, request);
                    if (written < 0)
                    {
                        if (errno == EINTR)
                        {
                            continue;
                        }
                        error = LastPosixError();
                        return false;
                    }
                    if (written == 0)
                    {
                        error = std::make_error_code(std::errc::io_error);
                        return false;
                    }
#endif
                    data += written;
                    size -= static_cast<std::size_t>(written);
                }
                return true;
            }

            /// Flush to stable storage through the handle, then close it and report either failure.
            bool FlushAndClose(std::error_code& error)
            {
#if defined(_WIN32)
                const bool flushed = ::FlushFileBuffers(m_handle) != FALSE;
                const std::error_code flushError = flushed ? std::error_code{} : LastWindowsError();
                const bool closed = ::CloseHandle(m_handle) != FALSE;
                m_handle = INVALID_HANDLE_VALUE;
                if (!flushed)
                {
                    error = flushError;
                    return false;
                }
                if (!closed)
                {
                    error = LastWindowsError();
                    return false;
                }
#else
                const bool flushed = ::fsync(m_fd) == 0;
                const std::error_code flushError = flushed ? std::error_code{} : LastPosixError();
                const bool closed = ::close(m_fd) == 0;
                const std::error_code closeError = closed ? std::error_code{} : LastPosixError();
                m_fd = -1;
                if (!flushed)
                {
                    error = flushError;
                    return false;
                }
                if (!closed)
                {
                    error = closeError;
                    return false;
                }
#endif
                return true;
            }

            /// Close without flushing to stable storage, reporting a failed close. For snapshots
            /// that are atomic against a killed process but deliberately not durable.
            bool Close(std::error_code& error)
            {
#if defined(_WIN32)
                const bool closed = ::CloseHandle(m_handle) != FALSE;
                m_handle = INVALID_HANDLE_VALUE;
                if (!closed)
                    error = LastWindowsError();
#else
                const bool closed = ::close(m_fd) == 0;
                m_fd = -1;
                if (!closed)
                {
                    error = LastPosixError();
                }
#endif
                return closed;
            }

            /// Close without flushing. Callers close before unlinking a failed staging file:
            /// Windows cannot delete a file while this unshared handle is open.
            void CloseQuietly() noexcept
            {
#if defined(_WIN32)
                if (m_handle != INVALID_HANDLE_VALUE)
                    ::CloseHandle(m_handle);
                m_handle = INVALID_HANDLE_VALUE;
#else
                if (m_fd >= 0)
                {
                    ::close(m_fd);
                }
                m_fd = -1;
#endif
            }

          private:
#if defined(_WIN32)
            HANDLE m_handle = INVALID_HANDLE_VALUE;
#else
            int m_fd = -1;
#endif
        };

        /**
         * Create @p staging exclusively. An existing non-directory entry at the name is
         * unlinked (the entry itself, never a link target) and the exclusive create retried.
         */
        bool CreateStaging(ExclusiveStagingFile& file, const std::filesystem::path& staging, std::error_code& error)
        {
            for (int attempt = 0; attempt < kMaxStagingCreateAttempts; ++attempt)
            {
                std::error_code createError;
                if (file.TryCreate(staging, createError))
                {
                    if (file.VerifyFreshRegularFile(error))
                    {
                        return true;
                    }
                    file.CloseQuietly();
                    std::error_code removeError;
                    std::filesystem::remove(staging, removeError);
                    return false;
                }

                std::error_code statusError;
                const std::filesystem::file_status status = std::filesystem::symlink_status(staging, statusError);
                if (statusError || status.type() == std::filesystem::file_type::not_found)
                {
                    // Nothing occupies the name, so the create failed for another reason.
                    error = createError;
                    return false;
                }
                if (status.type() == std::filesystem::file_type::directory)
                {
                    error = std::make_error_code(std::errc::is_a_directory);
                    return false;
                }

                // A staging file a killed writer left behind, or a planted symlink / hard link.
                // std::filesystem::remove never follows a link: it removes the entry itself.
                std::error_code removeError;
                bool removed = std::filesystem::remove(staging, removeError) && !removeError;
#if defined(_WIN32)
                if (!removed && IsLinkOrReparsePoint(staging))
                {
                    if (::RemoveDirectoryW(staging.c_str()) != FALSE || ::DeleteFileW(staging.c_str()) != FALSE)
                    {
                        removed = true;
                        removeError.clear();
                    }
                }
#endif
                if (!removed && removeError)
                {
                    error = removeError;
                    return false;
                }
            }
            error = std::make_error_code(std::errc::file_exists);
            return false;
        }

        void RemoveQuietly(const std::filesystem::path& path)
        {
            std::error_code removeError;
            std::filesystem::remove(path, removeError);
        }

        /// Publish @p staging over @p destination; true once committed (durable or not).
        bool Publish(const std::filesystem::path& staging, const std::filesystem::path& destination,
                     std::error_code& error)
        {
            switch (ReplaceFileAtomically(staging, destination, error))
            {
            case ReplaceOutcome::CommittedDurable:
                error.clear();
                return true;
            case ReplaceOutcome::CommittedNotDurable:
                // Committed: the staging name is gone and destination holds the new bytes.
                // error keeps the directory-sync failure for the caller to report.
                return true;
            case ReplaceOutcome::NotCommitted:
                break;
            }
            if (!error)
            {
                error = std::make_error_code(std::errc::io_error);
            }
            RemoveQuietly(staging);
            return false;
        }
    } // namespace

    bool HasControlOrNullChars(std::string_view text) noexcept
    {
        for (char raw : text)
        {
            const auto c = static_cast<unsigned char>(raw);
            if (c < 0x20u || c == 0x7Fu)
            {
                return true;
            }
        }
        return false;
    }

    bool HasControlOrNullChars(std::wstring_view text) noexcept
    {
        for (wchar_t raw : text)
        {
            const auto c = static_cast<std::uint32_t>(static_cast<std::make_unsigned_t<decltype(raw)>>(raw));
            if (c < 0x20u || c == 0x7Fu)
            {
                return true;
            }
        }
        return false;
    }

    bool IsWindowsReservedDeviceName(std::string_view filename) noexcept
    {
        const std::size_t slash = filename.find_last_of("/\\");
        std::string_view stem = filename;
        if (slash != std::string_view::npos)
        {
            stem.remove_prefix(slash + 1);
        }
        const std::size_t dot = stem.find('.');
        if (dot != std::string_view::npos)
        {
            stem.remove_suffix(stem.size() - dot);
        }
        while (!stem.empty() && (stem.back() == ' ' || stem.back() == '.'))
        {
            stem.remove_suffix(1);
        }
        if (stem.size() == 3)
        {
            const char a = AsciiUpper(stem[0]);
            const char b = AsciiUpper(stem[1]);
            const char c = AsciiUpper(stem[2]);
            return (a == 'C' && b == 'O' && c == 'N') || (a == 'P' && b == 'R' && c == 'N') ||
                   (a == 'A' && b == 'U' && c == 'X') || (a == 'N' && b == 'U' && c == 'L');
        }
        if (stem.size() == 4)
        {
            const char a = AsciiUpper(stem[0]);
            const char b = AsciiUpper(stem[1]);
            const char c = AsciiUpper(stem[2]);
            const auto d = static_cast<unsigned char>(stem[3]);
            const bool isComOrLpt = (a == 'C' && b == 'O' && c == 'M') || (a == 'L' && b == 'P' && c == 'T');
            if (isComOrLpt && ((d >= '0' && d <= '9') || d == 0xB9u || d == 0xB2u || d == 0xB3u))
            {
                return true;
            }
        }
        if (stem.size() == 5)
        {
            const char a = AsciiUpper(stem[0]);
            const char b = AsciiUpper(stem[1]);
            const char c = AsciiUpper(stem[2]);
            const auto u0 = static_cast<unsigned char>(stem[3]);
            const auto u1 = static_cast<unsigned char>(stem[4]);
            const bool isComOrLpt = (a == 'C' && b == 'O' && c == 'M') || (a == 'L' && b == 'P' && c == 'T');
            if (isComOrLpt && u0 == 0xC2u && (u1 == 0xB9u || u1 == 0xB2u || u1 == 0xB3u))
            {
                return true;
            }
        }
        if (stem.size() == 6)
        {
            return AsciiUpper(stem[0]) == 'C' && AsciiUpper(stem[1]) == 'O' && AsciiUpper(stem[2]) == 'N' &&
                   AsciiUpper(stem[3]) == 'I' && AsciiUpper(stem[4]) == 'N' && stem[5] == '$';
        }
        if (stem.size() == 7)
        {
            return AsciiUpper(stem[0]) == 'C' && AsciiUpper(stem[1]) == 'O' && AsciiUpper(stem[2]) == 'N' &&
                   AsciiUpper(stem[3]) == 'O' && AsciiUpper(stem[4]) == 'U' && AsciiUpper(stem[5]) == 'T' &&
                   stem[6] == '$';
        }
        return false;
    }

    bool IsWindowsReservedDeviceName(std::wstring_view filename) noexcept
    {
        const std::size_t slash = filename.find_last_of(L"/\\");
        std::wstring_view stem = filename;
        if (slash != std::wstring_view::npos)
        {
            stem.remove_prefix(slash + 1);
        }
        const std::size_t dot = stem.find(L'.');
        if (dot != std::wstring_view::npos)
        {
            stem.remove_suffix(stem.size() - dot);
        }
        while (!stem.empty() && (stem.back() == L' ' || stem.back() == L'.'))
        {
            stem.remove_suffix(1);
        }
        if (stem.size() == 3)
        {
            const wchar_t a = AsciiUpperWide(stem[0]);
            const wchar_t b = AsciiUpperWide(stem[1]);
            const wchar_t c = AsciiUpperWide(stem[2]);
            return (a == L'C' && b == L'O' && c == L'N') || (a == L'P' && b == L'R' && c == L'N') ||
                   (a == L'A' && b == L'U' && c == L'X') || (a == L'N' && b == L'U' && c == L'L');
        }
        if (stem.size() == 4)
        {
            const wchar_t a = AsciiUpperWide(stem[0]);
            const wchar_t b = AsciiUpperWide(stem[1]);
            const wchar_t c = AsciiUpperWide(stem[2]);
            const wchar_t d = stem[3];
            const bool isComOrLpt = (a == L'C' && b == L'O' && c == L'M') || (a == L'L' && b == L'P' && c == L'T');
            if (isComOrLpt && ((d >= L'0' && d <= L'9') || d == 0x00B9 || d == 0x00B2 || d == 0x00B3))
            {
                return true;
            }
        }
        if (stem.size() == 6)
        {
            return AsciiUpperWide(stem[0]) == L'C' && AsciiUpperWide(stem[1]) == L'O' &&
                   AsciiUpperWide(stem[2]) == L'N' && AsciiUpperWide(stem[3]) == L'I' &&
                   AsciiUpperWide(stem[4]) == L'N' && stem[5] == L'$';
        }
        if (stem.size() == 7)
        {
            return AsciiUpperWide(stem[0]) == L'C' && AsciiUpperWide(stem[1]) == L'O' &&
                   AsciiUpperWide(stem[2]) == L'N' && AsciiUpperWide(stem[3]) == L'O' &&
                   AsciiUpperWide(stem[4]) == L'U' && AsciiUpperWide(stem[5]) == L'T' && stem[6] == L'$';
        }
        return false;
    }

    bool HasUnsafePathComponents(const std::filesystem::path& path, bool rejectTraversalSegments) noexcept
    {
        if (path.empty())
        {
            return true;
        }
        const auto& rawNative = path.native();
        if (HasControlOrNullChars(rawNative))
        {
            return true;
        }

        // Root decomposition and path comparisons may allocate. Refuse a path
        // whose components could not be validated, including on allocation failure.
        try
        {
            const std::filesystem::path rootName = path.root_name();
            const std::filesystem::path rootDir = path.root_directory();
            bool sawComponent = false;
            for (const auto& component : path)
            {
                if (component.empty() || component == rootName || component == rootDir)
                {
                    continue;
                }
                if (component == "..")
                {
                    if (rejectTraversalSegments)
                    {
                        return true;
                    }
                    continue;
                }
                if (component == ".")
                {
                    continue;
                }
                sawComponent = true;

                const auto& compNative = component.native();
                if (IsWindowsReservedDeviceName(compNative))
                {
                    return true;
                }
#if defined(_WIN32)
                if (!compNative.empty() && (compNative.back() == L' ' || compNative.back() == L'.'))
                {
                    return true;
                }
#else
                if (!compNative.empty() && (compNative.back() == ' ' || compNative.back() == '.'))
                {
                    return true;
                }
#endif
            }
            return !sawComponent;
        }
        catch (...)
        {
            return true;
        }
    }

    bool IsLinkOrReparsePoint(const std::filesystem::path& path) noexcept
    {
        if (path.empty())
        {
            return false;
        }
        try
        {
            const std::filesystem::path cleaned = StripTrailingSeparators(path);
            if (cleaned.empty())
            {
                return false;
            }
#if defined(_WIN32)
            WIN32_FIND_DATAW info{};
            const HANDLE search = ::FindFirstFileW(cleaned.c_str(), &info);
            if (search == INVALID_HANDLE_VALUE)
            {
                return false;
            }
            ::FindClose(search);
            return (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) &&
                   IsNameSurrogateReparseTag(info.dwReserved0);
#else
            struct stat st
            {
            };
            return ::lstat(cleaned.c_str(), &st) == 0 && S_ISLNK(st.st_mode);
#endif
        }
        catch (...)
        {
            return true;
        }
    }

    bool PathContainsLinkOrReparseEscape(const std::filesystem::path& path) noexcept
    {
        if (path.empty())
        {
            return false;
        }
        try
        {
            if (HasControlOrNullChars(path.native()))
            {
                return true;
            }
            const std::filesystem::path cleanedInput = StripTrailingSeparators(path);
            if (IsLinkOrReparsePoint(cleanedInput))
            {
                return true;
            }

            std::error_code ec;
            const std::filesystem::path cwdRaw = std::filesystem::current_path(ec);
            const std::filesystem::path cwdRoot = ec ? std::filesystem::path{} : StripTrailingSeparators(cwdRaw);

            const std::filesystem::path absPath =
                cleanedInput.is_absolute()
                    ? cleanedInput
                    : (cwdRoot.empty() ? cleanedInput : StripTrailingSeparators(cwdRoot / cleanedInput));
            if (IsLinkOrReparsePoint(absPath))
            {
                return true;
            }

            // Anchor the downward component walk below host environment roots (such as
            // macOS /var -> /private/var on temp_directory_path) while checking every
            // directory/file component inside the workspace or scratch tree.
            const auto anchor = FindAnchor(absPath, cwdRoot);
            auto current = anchor.root;
            std::size_t seen = 0;

            for (const auto& component : absPath)
            {
                if (component.empty())
                {
                    continue;
                }
                ++seen;
                if (seen <= anchor.components)
                {
                    continue;
                }
                if (current.empty())
                {
                    current = component;
                }
                else
                {
                    current /= component;
                }
                if (current == absPath.root_name() || current == absPath.root_path())
                {
                    continue;
                }
#if !defined(_WIN32)
                if (current != absPath && (current == "/var" || current == "/tmp" || current == "/home"))
                {
                    continue;
                }
#endif
                if (IsLinkOrReparsePoint(current))
                {
                    return true;
                }
            }
            return false;
        }
        catch (...)
        {
            return true;
        }
    }

    bool WriteStagingFile(const std::filesystem::path& stagingPath, std::string_view bytes, std::error_code& error)
    {
        PinnedDirectoryChain pins;
        if (!pins.Prepare(stagingPath, error))
        {
            return false;
        }
        const auto& staging = pins.Target();
        if (staging.has_parent_path() && PathContainsLinkOrReparseEscape(staging.parent_path()))
        {
            error = std::make_error_code(std::errc::operation_not_permitted);
            return false;
        }
        ExclusiveStagingFile file;
        if (!CreateStaging(file, staging, error))
        {
            return false;
        }
        if (!file.Write(bytes.data(), bytes.size(), error))
        {
            file.CloseQuietly();
            RemoveQuietly(staging);
            return false;
        }
        // FlushAndClose closes the handle on failure too.
        if (!file.FlushAndClose(error))
        {
            RemoveQuietly(staging);
            return false;
        }
        return true;
    }

    ReplaceOutcome ReplaceFileAtomically(const std::filesystem::path& temporaryPath,
                                         const std::filesystem::path& destinationPath, std::error_code& error)
    {
        PinnedDirectoryChain temporaryPins, destinationPins;
        if (!temporaryPins.Prepare(temporaryPath, error) || !destinationPins.Prepare(destinationPath, error))
        {
            return ReplaceOutcome::NotCommitted;
        }
        const auto& temporary = temporaryPins.Target();
        const auto& destination = destinationPins.Target();
        if (PathContainsLinkOrReparseEscape(temporary) || PathContainsLinkOrReparseEscape(destination))
        {
            error = std::make_error_code(std::errc::operation_not_permitted);
            return ReplaceOutcome::NotCommitted;
        }
#if defined(_WIN32)
        if (::MoveFileExW(temporary.c_str(), destination.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        {
            return ReplaceOutcome::CommittedDurable;
        }
        error = LastWindowsError();
        return ReplaceOutcome::NotCommitted;
#else
        // Open the directory before the rename. If it cannot be opened the replace is refused
        // uncommitted; opening it afterwards would let that failure land after the commit.
        const std::filesystem::path directory = destination.has_parent_path() ? destination.parent_path() : ".";
        int directoryFlags = O_RDONLY;
#if defined(O_DIRECTORY)
        directoryFlags |= O_DIRECTORY;
#endif
#if defined(O_CLOEXEC)
        directoryFlags |= O_CLOEXEC;
#endif
        const int directoryFile = ::open(directory.c_str(), directoryFlags);
        if (directoryFile < 0)
        {
            error = LastPosixError();
            return ReplaceOutcome::NotCommitted;
        }

        std::filesystem::rename(temporary, destination, error);
        if (error)
        {
            ::close(directoryFile);
            return ReplaceOutcome::NotCommitted;
        }

        const bool flushed = ::fsync(directoryFile) == 0;
        const std::error_code flushError = flushed ? std::error_code{} : LastPosixError();
        ::close(directoryFile);
        if (!flushed)
        {
            error = flushError;
            return ReplaceOutcome::CommittedNotDurable;
        }
        return ReplaceOutcome::CommittedDurable;
#endif
    }

    bool CopyFileAtomically(const std::filesystem::path& sourcePath, const std::filesystem::path& destinationPath,
                            std::error_code& error)
    {
        PinnedDirectoryChain sourcePins, destinationPins;
        if (!sourcePins.Prepare(sourcePath, error) || !destinationPins.Prepare(destinationPath, error))
        {
            return false;
        }
        const auto& source = sourcePins.Target();
        const auto& destination = destinationPins.Target();
        if (PathContainsLinkOrReparseEscape(source) || PathContainsLinkOrReparseEscape(destination))
        {
            error = std::make_error_code(std::errc::operation_not_permitted);
            return false;
        }
        std::filesystem::path staging = destination;
        staging += ".tmp";

        std::ifstream input(source, std::ios::binary);
        if (!input.is_open())
        {
            error = std::make_error_code(std::errc::no_such_file_or_directory);
            return false;
        }

        {
            ExclusiveStagingFile file;
            if (!CreateStaging(file, staging, error))
            {
                return false;
            }

            std::vector<char> chunk(kCopyChunkBytes);
            while (input)
            {
                input.read(chunk.data(), static_cast<std::streamsize>(chunk.size()));
                const std::streamsize got = input.gcount();
                if (got > 0 && !file.Write(chunk.data(), static_cast<std::size_t>(got), error))
                {
                    file.CloseQuietly();
                    RemoveQuietly(staging);
                    return false;
                }
            }
            if (input.bad())
            {
                error = std::make_error_code(std::errc::io_error);
                file.CloseQuietly();
                RemoveQuietly(staging);
                return false;
            }
            if (!file.FlushAndClose(error))
            {
                RemoveQuietly(staging);
                return false;
            }
        }

        return Publish(staging, destination, error);
    }

    std::filesystem::path BackupPathFor(const std::filesystem::path& destination)
    {
        std::filesystem::path backup = destination;
        backup += ".bak";
        return backup;
    }

    bool WriteFileAtomically(const std::filesystem::path& destinationPath, std::string_view bytes, bool retainBackup,
                             std::error_code& error)
    {
        error.clear();
        PinnedDirectoryChain pins;
        if (!pins.Prepare(destinationPath, error))
        {
            return false;
        }
        const auto& destination = pins.Target();
        if (PathContainsLinkOrReparseEscape(destination) ||
            (retainBackup && IsLinkOrReparsePoint(BackupPathFor(destination))))
        {
            error = std::make_error_code(std::errc::operation_not_permitted);
            return false;
        }
        std::error_code destStatusError;
        if (std::filesystem::symlink_status(destination, destStatusError).type() ==
            std::filesystem::file_type::directory)
        {
            error = std::make_error_code(std::errc::is_a_directory);
            return false;
        }
        std::filesystem::path staging = destination;
        staging += ".tmp";

        if (!WriteStagingFile(staging, bytes, error))
        {
            return false;
        }

        if (retainBackup)
        {
            std::error_code existsError;
            const auto destStatus = std::filesystem::symlink_status(destination, existsError);
            if (!existsError && destStatus.type() == std::filesystem::file_type::regular &&
                !IsLinkOrReparsePoint(destination))
            {
                std::error_code backupError;
                if (!CopyFileAtomically(destination, BackupPathFor(destination), backupError))
                {
                    error = backupError;
                    RemoveQuietly(staging);
                    return false;
                }
                // A committed-but-not-durable backup refresh still counts as retained.
            }
        }

        return Publish(staging, destination, error);
    }

    namespace
    {
        /// `<destination>.<64-bit random>.<process-wide counter>.tmp`. The random part makes the
        /// name unguessable in advance; the counter keeps concurrent publishers distinct.
        std::filesystem::path UniqueStagingPath(const std::filesystem::path& destination)
        {
            static std::atomic<uint64_t> s_counter{0};
            std::random_device device;
            const uint64_t salt = (static_cast<uint64_t>(device()) << 32) ^ static_cast<uint64_t>(device()) ^
                                  static_cast<uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count());
            char suffix[64];
            std::snprintf(suffix, sizeof(suffix), ".%016llx.%llu.tmp", static_cast<unsigned long long>(salt),
                          static_cast<unsigned long long>(s_counter.fetch_add(1, std::memory_order_relaxed)));
            std::filesystem::path staging = destination;
            staging += suffix;
            return staging;
        }
    } // namespace

    bool PublishFileAtomically(const std::filesystem::path& destinationPath, std::string_view bytes,
                               std::error_code& error)
    {
        error.clear();
        PinnedDirectoryChain pins;
        if (!pins.Prepare(destinationPath, error))
        {
            return false;
        }
        const auto& destination = pins.Target();
        if (PathContainsLinkOrReparseEscape(destination))
        {
            error = std::make_error_code(std::errc::operation_not_permitted);
            return false;
        }
        std::error_code destStatusError;
        if (std::filesystem::symlink_status(destination, destStatusError).type() ==
            std::filesystem::file_type::directory)
        {
            error = std::make_error_code(std::errc::is_a_directory);
            return false;
        }
        const std::filesystem::path staging = UniqueStagingPath(destination);
        // CreateStaging creates the unpredictable name exclusively and never through a link. The staging
        // file is removed on every failure, and the destination is never deleted first, so a failed publish
        // keeps the previous complete snapshot.
        //
        // Nothing is fsynced: callers republish a status snapshot every few hundred milliseconds from a
        // server tick, where a file plus directory fsync stalls the tick for tens to hundreds of
        // milliseconds on a busy disk. The rename alone keeps the snapshot atomic against a killed process;
        // surviving a power loss has no value for a snapshot the next tick replaces.
        ExclusiveStagingFile file;
        if (!CreateStaging(file, staging, error))
        {
            if (!error)
            {
                error = std::make_error_code(std::errc::io_error);
            }
            return false;
        }
        if (!file.Write(bytes.data(), bytes.size(), error))
        {
            file.CloseQuietly();
            RemoveQuietly(staging);
            return false;
        }
        if (!file.Close(error))
        {
            RemoveQuietly(staging);
            return false;
        }
        std::filesystem::rename(staging, destination, error);
        if (error)
        {
            RemoveQuietly(staging);
            return false;
        }
        return true;
    }
} // namespace Spark::SaveFileDurability
