/**
 * @file EditorRecoveryFiles.h
 * @brief Internal filesystem helpers for editor recovery persistence.
 */

#pragma once

#include "EditorRecoveryJson.h"

#include "../Utils/EditorFileRead.h"

#include <array>
#include <atomic>
#include <chrono>
#include <fstream>
#include <system_error>

#ifdef _WIN32
#include <windows.h>
#endif

namespace SparkEditor::RecoveryDetail
{
    namespace fs = std::filesystem;

    inline std::string EncodeProjectIdentityForPath(std::string_view projectIdentity)
    {
        constexpr char hex[] = "0123456789abcdef";
        std::string encoded;
        encoded.reserve(projectIdentity.size() * 2u);
        for (const unsigned char byte : projectIdentity)
        {
            encoded.push_back(hex[byte >> 4u]);
            encoded.push_back(hex[byte & 0x0fu]);
        }
        return encoded;
    }

    struct RecoveryFiles
    {
        fs::path primary;
        fs::path backup;
    };

    inline RecoveryFiles RecoveryFilesForProject(const fs::path& root, std::string_view projectIdentity)
    {
        constexpr size_t kKeySegmentLength = 96;
        const std::string key = EncodeProjectIdentityForPath(projectIdentity);
        fs::path directory = root / "recovery-v1";
        for (size_t offset = 0; offset < key.size(); offset += kKeySegmentLength)
        {
            directory /= key.substr(offset, kKeySegmentLength);
        }
        return {directory / "recovery-v1.json", directory / "recovery-v1.backup.json"};
    }

    /// Reads a recovery file through one opened handle. The size used to be checked by path
    /// and the file then read by name without a bound, so a file swapped or grown between the
    /// two (or a link to a pseudo-file whose reported size is 0) was read whole.
    inline bool ReadFile(const fs::path& path, std::string& bytes, std::string& error)
    {
        switch (ReadRegularFileBounded(path, kEditorRecoveryMaxBytes, bytes))
        {
        case BoundedReadStatus::Ok:
            return true;
        case BoundedReadStatus::TooLarge:
            error = "recovery file exceeds the size limit";
            return false;
        case BoundedReadStatus::Missing:
            error = "cannot open recovery file";
            return false;
        case BoundedReadStatus::NotRegularFile:
            error = "recovery file is not a regular file";
            return false;
        case BoundedReadStatus::Failed:
            break;
        }
        error = "cannot read recovery file";
        return false;
    }

    inline fs::path TemporarySibling(const fs::path& destination)
    {
        static std::atomic<uint64_t> counter{0};
        const uint64_t nonce = static_cast<uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count()) ^
                               counter.fetch_add(1, std::memory_order_relaxed);
        return destination.parent_path() / (destination.filename().string() + ".tmp." + std::to_string(nonce));
    }

    inline bool IsReparseOrSymlink(const fs::path& target)
    {
        std::error_code ec;
        const auto st = fs::symlink_status(target, ec);
        if (!ec && fs::is_symlink(st))
        {
            return true;
        }
#ifdef _WIN32
        const DWORD attrs = ::GetFileAttributesW(target.c_str());
        if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0)
        {
            return true;
        }
#endif
        return false;
    }

    class PinnedRecoveryDirectory
    {
      public:
        PinnedRecoveryDirectory() = default;
        ~PinnedRecoveryDirectory()
        {
#ifdef _WIN32
            if (m_dirHandle != INVALID_HANDLE_VALUE)
            {
                ::CloseHandle(m_dirHandle);
            }
            if (m_rootHandle != INVALID_HANDLE_VALUE)
            {
                ::CloseHandle(m_rootHandle);
            }
#endif
        }
        PinnedRecoveryDirectory(const PinnedRecoveryDirectory&) = delete;
        PinnedRecoveryDirectory& operator=(const PinnedRecoveryDirectory&) = delete;

        bool PinAndVerify(const fs::path& leafDir, const fs::path& rootDir, std::string& error)
        {
            if (IsReparseOrSymlink(rootDir) || IsReparseOrSymlink(leafDir))
            {
                error = "recovery directory is a symlink or reparse point";
                return false;
            }
#ifdef _WIN32
            m_rootHandle =
                ::CreateFileW(rootDir.c_str(), FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                              OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
            m_dirHandle =
                ::CreateFileW(leafDir.c_str(), FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                              OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
            if (m_rootHandle == INVALID_HANDLE_VALUE || m_dirHandle == INVALID_HANDLE_VALUE)
            {
                error = "cannot pin recovery directory";
                return false;
            }
            BY_HANDLE_FILE_INFORMATION rootInfo{};
            BY_HANDLE_FILE_INFORMATION dirInfo{};
            if (!::GetFileInformationByHandle(m_rootHandle, &rootInfo) ||
                !::GetFileInformationByHandle(m_dirHandle, &dirInfo) ||
                (rootInfo.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0 ||
                (dirInfo.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0 ||
                (rootInfo.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0 ||
                (dirInfo.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0)
            {
                error = "pinned recovery directory is a reparse point or non-directory";
                return false;
            }
            auto queryFinalPath = [](HANDLE h, std::wstring& out) -> bool
            {
                DWORD needed = ::GetFinalPathNameByHandleW(h, nullptr, 0, FILE_NAME_NORMALIZED);
                if (needed == 0)
                {
                    return false;
                }
                out.resize(needed);
                DWORD written = ::GetFinalPathNameByHandleW(h, out.data(), needed, FILE_NAME_NORMALIZED);
                if (written == 0 || written >= needed)
                {
                    return false;
                }
                out.resize(written);
                return true;
            };
            std::wstring finalRoot;
            std::wstring finalDir;
            if (!queryFinalPath(m_rootHandle, finalRoot) || !queryFinalPath(m_dirHandle, finalDir))
            {
                error = "cannot verify canonical recovery handle containment";
                return false;
            }
            const fs::path rel = fs::path(finalDir).lexically_relative(fs::path(finalRoot));
            if (rel.empty() || rel.is_absolute() || *rel.begin() == L"..")
            {
                error = "pinned recovery directory escaped recovery root";
                return false;
            }
#endif
            return true;
        }

      private:
#ifdef _WIN32
        HANDLE m_rootHandle = INVALID_HANDLE_VALUE;
        HANDLE m_dirHandle = INVALID_HANDLE_VALUE;
#endif
    };

    inline bool ReplaceAtomically(const fs::path& temporary, const fs::path& destination, std::string& error)
    {
        if (IsReparseOrSymlink(destination))
        {
            error = "refusing to replace symlink or reparse recovery target";
            return false;
        }
#ifdef _WIN32
        if (::MoveFileExW(temporary.c_str(), destination.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        {
            return true;
        }
        error = "cannot atomically replace recovery file: " +
                std::error_code(static_cast<int>(::GetLastError()), std::system_category()).message();
        return false;
#else
        std::error_code filesystemError;
        fs::rename(temporary, destination, filesystemError);
        if (!filesystemError)
        {
            return true;
        }
        error = "cannot atomically replace recovery file: " + filesystemError.message();
        return false;
#endif
    }

    inline bool WriteAndVerify(const fs::path& path, std::string_view document, std::string& error)
    {
#ifdef _WIN32
        HANDLE h = ::CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                 FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (h == INVALID_HANDLE_VALUE)
        {
            error = "cannot open exclusive temporary recovery file";
            return false;
        }
        const char* ptr = document.data();
        size_t remaining = document.size();
        while (remaining > 0)
        {
            const DWORD chunk = static_cast<DWORD>(std::min<size_t>(remaining, 1u << 20));
            DWORD written = 0;
            if (!::WriteFile(h, ptr, chunk, &written, nullptr) || written != chunk)
            {
                ::CloseHandle(h);
                error = "cannot write temporary recovery file";
                return false;
            }
            ptr += written;
            remaining -= written;
        }
        const BOOL flushed = ::FlushFileBuffers(h);
        ::CloseHandle(h);
        if (!flushed)
        {
            error = "cannot flush temporary recovery file";
            return false;
        }
#else
        if (IsReparseOrSymlink(path) || fs::exists(path))
        {
            error = "cannot open temporary recovery file";
            return false;
        }
        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        if (!output)
        {
            error = "cannot open temporary recovery file";
            return false;
        }
        output.write(document.data(), static_cast<std::streamsize>(document.size()));
        output.close();
        if (!output.good())
        {
            error = "cannot write temporary recovery file";
            return false;
        }
#endif

        std::string reread;
        if (!ReadFile(path, reread, error) || reread != document)
        {
            if (error.empty())
            {
                error = "temporary recovery file did not round-trip";
            }
            return false;
        }

        Spark::Json::Value root;
        return ParseRecoveryJson(reread, root, error);
    }

    struct ParsedRecoveryFile
    {
        bool exists = false;
        bool readable = false;
        std::optional<EditorRecoverySnapshot> snapshot;
        std::string document;
        std::string error;
    };

    inline ParsedRecoveryFile ReadRecoveryFile(const fs::path& path)
    {
        ParsedRecoveryFile result;
        const BoundedReadStatus readStatus = ReadRegularFileBounded(path, kEditorRecoveryMaxBytes, result.document);
        if (readStatus == BoundedReadStatus::Missing)
        {
            return result;
        }
        result.exists = true;
        if (readStatus != BoundedReadStatus::Ok)
        {
            switch (readStatus)
            {
            case BoundedReadStatus::TooLarge:
                result.error = "recovery file exceeds the size limit";
                break;
            case BoundedReadStatus::NotRegularFile:
                result.error = "recovery file is not a regular file";
                break;
            case BoundedReadStatus::Failed:
                result.error = "cannot read recovery file";
                break;
            case BoundedReadStatus::Ok:
            case BoundedReadStatus::Missing:
                break;
            }
            return result;
        }
        result.readable = true;

        Spark::Json::Value root;
        if (!ParseRecoveryJson(result.document, root, result.error))
        {
            return result;
        }

        result.snapshot = SnapshotFromJson(root, result.error);
        return result;
    }

    inline bool RotatePrimaryToBackup(const fs::path& primary, const fs::path& backup, std::string& error)
    {
        ParsedRecoveryFile existing = ReadRecoveryFile(primary);
        if (!existing.exists)
        {
            if (!existing.error.empty())
            {
                error = existing.error;
                return false;
            }
            return true;
        }
        if (!existing.readable)
        {
            error = "cannot preserve existing recovery snapshot: " + existing.error;
            return false;
        }
        if (!existing.snapshot)
        {
            return true;
        }

        const fs::path temporary = TemporarySibling(backup);
        if (!WriteAndVerify(temporary, existing.document, error))
        {
            std::error_code cleanupError;
            fs::remove(temporary, cleanupError);
            return false;
        }
        if (!ReplaceAtomically(temporary, backup, error))
        {
            std::error_code cleanupError;
            fs::remove(temporary, cleanupError);
            return false;
        }
        return true;
    }
} // namespace SparkEditor::RecoveryDetail
