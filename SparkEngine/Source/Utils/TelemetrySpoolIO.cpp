/**
 * @file TelemetrySpoolIO.cpp
 * @brief Filesystem safety checks and platform file I/O for the telemetry spool.
 */

#include "Utils/TelemetrySpoolInternal.h"

#include <limits>
#include <system_error>
#include <array>
#include <cstring>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace Spark::TelemetryDetail
{
    namespace
    {
        bool HasReparseAttribute(const std::filesystem::path& path)
        {
#ifdef _WIN32
            const DWORD attributes = GetFileAttributesW(path.c_str());
            return attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
#else
            (void)path;
            return false;
#endif
        }

        bool IsSafeRegularFile(const std::filesystem::path& path)
        {
            std::error_code error;
            const auto status = std::filesystem::symlink_status(path, error);
            if (error || !std::filesystem::is_regular_file(status) || std::filesystem::is_symlink(status) ||
                HasReparseAttribute(path))
            {
                return false;
            }
            const auto links = std::filesystem::hard_link_count(path, error);
            return !error && links == 1;
        }
    } // namespace

    bool IsSafeDirectoryPath(const std::filesystem::path& path)
    {
        if (path.empty() || !path.is_absolute())
            return false;

        std::error_code error;
        const auto status = std::filesystem::symlink_status(path, error);
        if (error || !std::filesystem::is_directory(status) || std::filesystem::is_symlink(status) ||
            HasReparseAttribute(path))
        {
            return false;
        }

        std::filesystem::path current = path.root_path();
        for (const auto& component : path.relative_path())
        {
            current /= component;
            const auto componentStatus = std::filesystem::symlink_status(current, error);
            if (error || !std::filesystem::is_directory(componentStatus) ||
                std::filesystem::is_symlink(componentStatus) || HasReparseAttribute(current))
            {
                return false;
            }
        }
        return true;
    }

    bool PathExists(const std::filesystem::path& path, bool& exists)
    {
        std::error_code error;
        const auto status = std::filesystem::symlink_status(path, error);
        if (!error)
        {
            exists = std::filesystem::exists(status);
            return true;
        }
        if (error == std::errc::no_such_file_or_directory)
        {
            exists = false;
            return true;
        }
        exists = false;
        return false;
    }

    TelemetrySpoolResult RemoveOwnedFile(const std::filesystem::path& path)
    {
        bool exists = false;
        if (!PathExists(path, exists))
            return TelemetrySpoolResult::IoFailure;
        if (!exists)
            return TelemetrySpoolResult::Success;
        if (!IsSafeRegularFile(path))
            return TelemetrySpoolResult::Rejected;

        std::error_code error;
        if (!std::filesystem::remove(path, error) || error)
            return TelemetrySpoolResult::IoFailure;
        return TelemetrySpoolResult::Success;
    }

    TelemetrySpoolResult ReadOwnedFile(const std::filesystem::path& path, uint64_t maximumBytes,
                                       std::vector<uint8_t>& bytes)
    {
        if (!IsSafeRegularFile(path))
            return TelemetrySpoolResult::Rejected;

#ifdef _WIN32
        HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                  FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (file == INVALID_HANDLE_VALUE)
            return TelemetrySpoolResult::IoFailure;

        BY_HANDLE_FILE_INFORMATION information{};
        LARGE_INTEGER size{};
        const bool safe =
            GetFileInformationByHandle(file, &information) != FALSE &&
            (information.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) == 0 &&
            information.nNumberOfLinks == 1 && GetFileSizeEx(file, &size) != FALSE &&
            size.QuadPart >= static_cast<LONGLONG>(kHeaderBytes) &&
            static_cast<uint64_t>(size.QuadPart) <= maximumBytes;
        if (!safe)
        {
            CloseHandle(file);
            return TelemetrySpoolResult::Rejected;
        }

        if (!TryResize(bytes, static_cast<size_t>(size.QuadPart)))
        {
            CloseHandle(file);
            return TelemetrySpoolResult::IoFailure;
        }
        size_t offset = 0;
        while (offset < bytes.size())
        {
            DWORD read = 0;
            const DWORD request = static_cast<DWORD>(
                (std::min)(bytes.size() - offset, static_cast<size_t>((std::numeric_limits<DWORD>::max)())));
            if (!ReadFile(file, bytes.data() + offset, request, &read, nullptr) || read == 0)
            {
                CloseHandle(file);
                return TelemetrySpoolResult::IoFailure;
            }
            offset += read;
        }
        uint8_t extra = 0;
        DWORD extraRead = 0;
        const bool readSucceeded = ReadFile(file, &extra, 1, &extraRead, nullptr) != FALSE;
        CloseHandle(file);
        if (!readSucceeded)
            return TelemetrySpoolResult::IoFailure;
        return extraRead == 0 ? TelemetrySpoolResult::Success : TelemetrySpoolResult::Rejected;
#else
        const int file = open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
        if (file < 0)
            return errno == ELOOP ? TelemetrySpoolResult::Rejected : TelemetrySpoolResult::IoFailure;

        struct stat information
        {
        };
        if (fstat(file, &information) != 0 || !S_ISREG(information.st_mode) || information.st_nlink != 1 ||
            information.st_size < static_cast<off_t>(kHeaderBytes) ||
            static_cast<uint64_t>(information.st_size) > maximumBytes)
        {
            close(file);
            return TelemetrySpoolResult::Rejected;
        }

        if (!TryResize(bytes, static_cast<size_t>(information.st_size)))
        {
            close(file);
            return TelemetrySpoolResult::IoFailure;
        }
        size_t offset = 0;
        while (offset < bytes.size())
        {
            const ssize_t readCount = read(file, bytes.data() + offset, bytes.size() - offset);
            if (readCount < 0 && errno == EINTR)
                continue;
            if (readCount <= 0)
            {
                close(file);
                return TelemetrySpoolResult::IoFailure;
            }
            offset += static_cast<size_t>(readCount);
        }
        uint8_t extra = 0;
        ssize_t extraRead = -1;
        do
        {
            extraRead = read(file, &extra, 1);
        } while (extraRead < 0 && errno == EINTR);
        close(file);
        if (extraRead < 0)
            return TelemetrySpoolResult::IoFailure;
        return extraRead == 0 ? TelemetrySpoolResult::Success : TelemetrySpoolResult::Rejected;
#endif
    }

    TelemetrySpoolResult WriteOwnedFileAtomically(const std::filesystem::path& directory,
                                                  const std::filesystem::path& artifact,
                                                  const std::filesystem::path& staging,
                                                  const std::vector<uint8_t>& bytes)
    {
        const auto staleResult = RemoveOwnedFile(staging);
        if (staleResult != TelemetrySpoolResult::Success)
            return staleResult;

        bool artifactExists = false;
        if (!PathExists(artifact, artifactExists))
            return TelemetrySpoolResult::IoFailure;
        if (artifactExists && !IsSafeRegularFile(artifact))
            return TelemetrySpoolResult::Rejected;

#ifdef _WIN32
        // The staging file owns its protected DACL from creation. The process-user
        // SID, descriptor and ACL remain alive until CreateFileW has consumed them.
        HANDLE token = nullptr;
        if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
            return TelemetrySpoolResult::IoFailure;
        DWORD tokenBytes = 0;
        GetTokenInformation(token, TokenUser, nullptr, 0, &tokenBytes);
        if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || tokenBytes == 0)
        {
            CloseHandle(token);
            return TelemetrySpoolResult::IoFailure;
        }
        std::vector<uint8_t> tokenData;
        if (!TryResize(tokenData, tokenBytes))
        {
            CloseHandle(token);
            return TelemetrySpoolResult::IoFailure;
        }
        const bool gotUser = GetTokenInformation(token, TokenUser, tokenData.data(), tokenBytes, &tokenBytes) != FALSE;
        CloseHandle(token);
        if (!gotUser)
            return TelemetrySpoolResult::IoFailure;
        const auto* user = reinterpret_cast<const TOKEN_USER*>(tokenData.data());
        if (!IsValidSid(user->User.Sid))
            return TelemetrySpoolResult::IoFailure;

        constexpr size_t aclBytes = sizeof(ACL) + sizeof(ACCESS_ALLOWED_ACE) + SECURITY_MAX_SID_SIZE;
        std::array<DWORD, (aclBytes + sizeof(DWORD) - 1) / sizeof(DWORD)> aclStorage{};
        auto* acl = reinterpret_cast<PACL>(aclStorage.data());
        SECURITY_DESCRIPTOR descriptor{};
        if (!InitializeAcl(acl, static_cast<DWORD>(sizeof(aclStorage)), ACL_REVISION) ||
            !AddAccessAllowedAceEx(acl, ACL_REVISION, 0, FILE_ALL_ACCESS, user->User.Sid) ||
            !InitializeSecurityDescriptor(&descriptor, SECURITY_DESCRIPTOR_REVISION) ||
            !SetSecurityDescriptorOwner(&descriptor, user->User.Sid, FALSE) ||
            !SetSecurityDescriptorDacl(&descriptor, TRUE, acl, FALSE) ||
            !SetSecurityDescriptorControl(&descriptor, SE_DACL_PROTECTED, SE_DACL_PROTECTED))
        {
            return TelemetrySpoolResult::IoFailure;
        }
        SECURITY_ATTRIBUTES attributes{};
        attributes.nLength = sizeof(attributes);
        attributes.lpSecurityDescriptor = &descriptor;
        // Rename through this same checked handle. A path-based reopen can target a
        // different file, and restricted processes may not be able to reopen a
        // newly protected file for DELETE even when they can create it.
        std::error_code pathError;
        const auto destination = std::filesystem::absolute(artifact, pathError);
        if (pathError || destination.native().size() > 32767)
            return TelemetrySpoolResult::IoFailure;
        const auto nameBytes = static_cast<DWORD>(destination.native().size() * sizeof(wchar_t));
        std::vector<uint8_t> renameData(sizeof(FILE_RENAME_INFO) + nameBytes);
        auto* rename = reinterpret_cast<FILE_RENAME_INFO*>(renameData.data());
        rename->ReplaceIfExists = TRUE;
        rename->FileNameLength = nameBytes;
        std::memcpy(rename->FileName, destination.c_str(), nameBytes);
        HANDLE file = CreateFileW(staging.c_str(), GENERIC_WRITE | DELETE | FILE_READ_ATTRIBUTES, 0, &attributes,
                                  CREATE_NEW, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (file == INVALID_HANDLE_VALUE)
            return TelemetrySpoolResult::IoFailure;

        BY_HANDLE_FILE_INFORMATION information{};
        if (!GetFileInformationByHandle(file, &information) ||
            (information.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) != 0 ||
            information.nNumberOfLinks != 1)
        {
            FILE_DISPOSITION_INFO discard{TRUE};
            SetFileInformationByHandle(file, FileDispositionInfo, &discard, sizeof(discard));
            CloseHandle(file);
            return TelemetrySpoolResult::Rejected;
        }

        size_t offset = 0;
        bool written = true;
        while (offset < bytes.size())
        {
            DWORD count = 0;
            const DWORD request = static_cast<DWORD>(
                (std::min)(bytes.size() - offset, static_cast<size_t>((std::numeric_limits<DWORD>::max)())));
            if (!WriteFile(file, bytes.data() + offset, request, &count, nullptr) || count == 0)
            {
                written = false;
                break;
            }
            offset += count;
        }
        written = written && FlushFileBuffers(file) != FALSE;
        if (!written ||
            !SetFileInformationByHandle(file, FileRenameInfo, rename, static_cast<DWORD>(renameData.size())))
        {
            FILE_DISPOSITION_INFO discard{TRUE};
            SetFileInformationByHandle(file, FileDispositionInfo, &discard, sizeof(discard));
            CloseHandle(file);
            return TelemetrySpoolResult::IoFailure;
        }
        CloseHandle(file);
#else
        const int file = open(staging.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
        if (file < 0)
            return errno == ELOOP ? TelemetrySpoolResult::Rejected : TelemetrySpoolResult::IoFailure;

        size_t offset = 0;
        bool written = true;
        while (offset < bytes.size())
        {
            const ssize_t count = write(file, bytes.data() + offset, bytes.size() - offset);
            if (count < 0 && errno == EINTR)
                continue;
            if (count <= 0)
            {
                written = false;
                break;
            }
            offset += static_cast<size_t>(count);
        }
        written = written && fsync(file) == 0;
        close(file);
        if (!written)
        {
            unlink(staging.c_str());
            return TelemetrySpoolResult::IoFailure;
        }
        if (rename(staging.c_str(), artifact.c_str()) != 0)
        {
            unlink(staging.c_str());
            return TelemetrySpoolResult::IoFailure;
        }

        const int directoryHandle = open(directory.c_str(), O_RDONLY | O_CLOEXEC | O_DIRECTORY | O_NOFOLLOW);
        if (directoryHandle < 0 || fsync(directoryHandle) != 0)
        {
            if (directoryHandle >= 0)
                close(directoryHandle);
            return TelemetrySpoolResult::IoFailure;
        }
        close(directoryHandle);
#endif

        return IsSafeRegularFile(artifact) ? TelemetrySpoolResult::Success : TelemetrySpoolResult::Rejected;
    }

} // namespace Spark::TelemetryDetail
