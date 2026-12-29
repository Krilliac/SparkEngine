/** @file ServiceFileIO.h @brief Bounded reads through one verified regular-file handle. */
#pragma once

#include "Utils/ScopeGuard.h"

#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace Spark::Daemon
{
    /// Any thread. Owns its local handle; retains no paths or buffers. The caller
    /// owns output, which is published only after an exact read. Missing files may
    /// represent an empty new journal. Other open failures always fail closed.
    /// Allocates at most maximumBytes; links, directories, devices, short reads,
    /// and files that grow during the read are refused.
    inline bool ReadServiceFile(const std::filesystem::path& path, size_t maximumBytes, std::vector<uint8_t>& output,
                                bool missingIsEmpty = false)
    {
#if defined(_WIN32)
        HANDLE file = ::CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                    FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (file == INVALID_HANDLE_VALUE)
        {
            const DWORD error = ::GetLastError();
            if (missingIsEmpty && (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND))
            {
                output.clear();
                return true;
            }
            return false;
        }
        const auto closeFile = Spark::MakeScopeExit([file] { ::CloseHandle(file); });
        BY_HANDLE_FILE_INFORMATION information{};
        LARGE_INTEGER length{};
        if (::GetFileType(file) != FILE_TYPE_DISK || !::GetFileInformationByHandle(file, &information) ||
            (information.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != 0 ||
            information.nNumberOfLinks != 1 || !::GetFileSizeEx(file, &length) || length.QuadPart < 0 ||
            static_cast<uint64_t>(length.QuadPart) > maximumBytes)
            return false;
        std::vector<uint8_t> bytes(static_cast<size_t>(length.QuadPart));
        size_t position = 0;
        while (position < bytes.size())
        {
            const DWORD wanted = static_cast<DWORD>(std::min<size_t>(bytes.size() - position, MAXDWORD));
            DWORD received = 0;
            if (!::ReadFile(file, bytes.data() + position, wanted, &received, nullptr) || received == 0)
                return false;
            position += received;
        }
        uint8_t extra = 0;
        DWORD received = 0;
        if (!::ReadFile(file, &extra, 1, &received, nullptr) || received != 0)
            return false;
#else
        const int file = ::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
        if (file < 0)
        {
            if (missingIsEmpty && errno == ENOENT)
            {
                output.clear();
                return true;
            }
            return false;
        }
        const auto closeFile = Spark::MakeScopeExit([file] { ::close(file); });
        struct stat information
        {
        };
        if (::fstat(file, &information) != 0 || !S_ISREG(information.st_mode) || information.st_nlink != 1 ||
            information.st_size < 0 || static_cast<uint64_t>(information.st_size) > maximumBytes)
            return false;
        std::vector<uint8_t> bytes(static_cast<size_t>(information.st_size));
        size_t position = 0;
        while (position < bytes.size())
        {
            const ssize_t received = ::read(file, bytes.data() + position, bytes.size() - position);
            if (received < 0 && errno == EINTR)
                continue;
            if (received <= 0)
                return false;
            position += static_cast<size_t>(received);
        }
        uint8_t extra = 0;
        ssize_t received = 0;
        do
        {
            received = ::read(file, &extra, 1);
        } while (received < 0 && errno == EINTR);
        if (received != 0)
            return false;
#endif
        output = std::move(bytes);
        return true;
    }
} // namespace Spark::Daemon
