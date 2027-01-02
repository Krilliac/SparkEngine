/// @file AssetImportDirectory.h
/// Synchronous asset import. Each operation owns its directory and output handles
/// and streams through a fixed-size buffer on the calling thread.
#pragma once

#include "AssetBrowserPathUtils.h"
#include "Engine/Modding/HeldHandles.h"
#include "Utils/ScopeGuard.h"
#include <array>
#include <fstream>
#include <optional>

#ifdef _WIN32
#include <winternl.h>
#include <limits>
#else
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#endif

namespace SparkEditor::AssetBrowserDetail
{
    class AssetImportDirectory
    {
      public:
        // The browser stores absolute canonical names. Validate the opened directory
        // against those names, never against a fresh resolution of a possibly swapped root.
        AssetImportDirectory(const fs::path& root, const fs::path& directory)
        {
            const auto relative = directory.lexically_relative(root);
            if (!root.is_absolute() || !directory.is_absolute() || relative.empty() || *relative.begin() == ".." ||
                directory != directory.lexically_normal() || root != root.lexically_normal())
            {
                return;
            }
#ifdef _WIN32
            auto pin = Spark::HeldHandles::OpenPinnedDirectory(directory, /*allowReparse=*/false);
            if (!pin.IsValid())
            {
                return;
            }
            // An intermediate junction may have changed before OpenPinnedDirectory.
            const DWORD size = ::GetFinalPathNameByHandleW(pin.Get(), nullptr, 0, FILE_NAME_NORMALIZED);
            if (!size)
            {
                return;
            }
            std::wstring finalPath(size, L'\0');
            const DWORD length = ::GetFinalPathNameByHandleW(pin.Get(), finalPath.data(), size, FILE_NAME_NORMALIZED);
            if (!length || length >= size)
            {
                return;
            }
            finalPath.resize(length);
            if (finalPath.starts_with(L"\\\\?\\UNC\\"))
            {
                finalPath = L"\\\\" + finalPath.substr(8);
            }
            else if (finalPath.starts_with(L"\\\\?\\"))
            {
                finalPath.erase(0, 4);
            }
            if (fs::path(finalPath) == directory)
            {
                m_directory.emplace(std::move(pin));
            }
#else
            // O_NOFOLLOW applies to the last component only. Start at the filesystem
            // root so it also covers the Assets directory and every ancestor.
            constexpr int flags = O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC |
#ifdef O_PATH
                                  O_PATH;
#else
                                  O_RDONLY;
#endif
            m_directory.emplace(::open("/", flags));
            for (const auto& component : directory.relative_path())
            {
                if (m_directory->Get() < 0)
                {
                    break;
                }
                m_directory.emplace(::openat(m_directory->Get(), component.c_str(), flags));
            }
            if (m_directory->Get() < 0)
            {
                m_directory.reset();
            }
#endif
        }

        [[nodiscard]] bool IsOpen() const { return m_directory.has_value(); }

        [[nodiscard]] bool CopyNew(const fs::path& source, const fs::path& leaf) const
        {
            if (!IsOpen() || leaf.has_parent_path() || !SafeRelativeAssetPath(PathToUtf8(leaf)))
            {
                return false;
            }
            std::ifstream input(source, std::ios::binary | std::ios::ate);
            const std::streamoff length = input.tellg();
            if (length < 0 || !input.seekg(0, std::ios::beg))
            {
                return false;
            }
            // Some filebuf implementations report a short read as ordinary EOF.
            return WriteNew(input, leaf, static_cast<std::uintmax_t>(length));
        }

        /// Create a new leaf from a borrowed stream, including editor-generated material JSON.
        /// Both generated and copied assets use the same pinned directory and exclusive create.
        [[nodiscard]] bool WriteNew(std::istream& input, const fs::path& leaf,
                                    std::optional<std::uintmax_t> expectedBytes = std::nullopt) const
        {
            if (!input || !m_directory.has_value() || leaf.has_parent_path() ||
                !SafeRelativeAssetPath(PathToUtf8(leaf)))
            {
                return false;
            }
#ifdef _WIN32
            const Spark::HeldHandles::ScopedHandle output(CreateNew(leaf));
            if (!output.IsValid())
            {
                return false;
            }
            // Discard through the original handle. Never resolve the destination again on failure.
            auto rollback = Spark::MakeScopeExit(
                [&]() noexcept
                {
                    FILE_DISPOSITION_INFO discard{TRUE};
                    ::SetFileInformationByHandle(output.Get(), FileDispositionInfo, &discard, sizeof(discard));
                });
#else
            const int parent = m_directory->Get();
            const Spark::HeldHandles::ScopedFd output(
                ::openat(parent, leaf.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0666));
            if (output.Get() < 0)
            {
                return false;
            }
            // POSIX does not pin the directory entry. Use the pinned parent and only discard
            // the leaf if it still identifies this descriptor, never a replacement or symlink.
            auto rollback = Spark::MakeScopeExit(
                [&]() noexcept
                {
                    struct stat opened
                    {
                    }, current{};
                    if (::fstat(output.Get(), &opened) == 0 &&
                        ::fstatat(parent, leaf.c_str(), &current, AT_SYMLINK_NOFOLLOW) == 0 &&
                        current.st_dev == opened.st_dev && current.st_ino == opened.st_ino)
                    {
                        ::unlinkat(parent, leaf.c_str(), 0);
                    }
                });
#endif
            std::array<char, 64ULL * 1024> buffer;
            while (input)
            {
                try
                {
                    input.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
                }
                catch (...)
                {
                    // A borrowed stream may throw on a normal final short read too.
                    if (!input.eof() || input.bad())
                    {
                        return false;
                    }
                }
                const auto count = static_cast<size_t>(input.gcount());
                if (input.bad() || (expectedBytes && count > *expectedBytes))
                {
                    return false;
                }
                if (expectedBytes)
                {
                    *expectedBytes -= count;
                }
                size_t offset = 0;
                while (offset < count)
                {
#ifdef _WIN32
                    DWORD written = 0;
                    if (!::WriteFile(output.Get(), buffer.data() + offset, static_cast<DWORD>(count - offset), &written,
                                     nullptr) ||
                        !written)
                    {
                        return false;
                    }
#else
                    const auto written = ::write(output.Get(), buffer.data() + offset, count - offset);
                    if (written < 0 && errno == EINTR)
                    {
                        continue;
                    }
                    if (written <= 0)
                    {
                        return false;
                    }
#endif
                    offset += static_cast<size_t>(written);
                }
            }
            if (!input.eof() || input.bad() || expectedBytes.value_or(0) != 0)
            {
                return false;
            }
            // Surface delayed write errors (e.g. a full volume) before releasing rollback.
#ifdef _WIN32
            if (!::FlushFileBuffers(output.Get()))
#else
            if (::fsync(output.Get()) != 0)
#endif
            {
                return false;
            }
            rollback.Dismiss();
            return true;
        }

      private:
#ifdef _WIN32
        // CreateFileW would re-resolve all parents. NtCreateFile takes a single name
        // relative to RootDirectory, with exclusive creation even for a dangling link.
        HANDLE CreateNew(const fs::path& leaf) const
        {
            static const auto create = reinterpret_cast<decltype(&::NtCreateFile)>(
                reinterpret_cast<void*>(::GetProcAddress(::GetModuleHandleW(L"ntdll.dll"), "NtCreateFile")));
            if (!create || leaf.native().size() > (std::numeric_limits<USHORT>::max)() / sizeof(wchar_t))
            {
                return INVALID_HANDLE_VALUE;
            }
            UNICODE_STRING name{};
            name.Buffer = const_cast<PWSTR>(leaf.c_str());
            name.Length = static_cast<USHORT>(leaf.native().size() * sizeof(wchar_t));
            name.MaximumLength = name.Length;
            OBJECT_ATTRIBUTES attributes{};
            InitializeObjectAttributes(&attributes, &name, OBJ_CASE_INSENSITIVE, m_directory->Get(), nullptr);
            IO_STATUS_BLOCK status{};
            HANDLE file = INVALID_HANDLE_VALUE;
            const auto result =
                create(&file, GENERIC_WRITE | DELETE | SYNCHRONIZE, &attributes, &status, nullptr,
                       FILE_ATTRIBUTE_NORMAL, 0, FILE_CREATE,
                       FILE_NON_DIRECTORY_FILE | FILE_OPEN_REPARSE_POINT | FILE_SYNCHRONOUS_IO_NONALERT, nullptr, 0);
            return result >= 0 ? file : INVALID_HANDLE_VALUE;
        }

        std::optional<Spark::HeldHandles::ScopedHandle> m_directory;
#else
        std::optional<Spark::HeldHandles::ScopedFd> m_directory;
#endif
    };
} // namespace SparkEditor::AssetBrowserDetail
