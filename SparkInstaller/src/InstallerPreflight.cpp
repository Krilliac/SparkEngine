#include "InstallerPreflight.h"

#include "GitRunner.h"
#include "InstallState.h"
#include "PathUtf8.h"
#include "ProcessRunner.h"

#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace SparkInstaller::Preflight
{
    namespace fs = std::filesystem;

    namespace
    {
        bool PathEntryExists(const fs::path& path)
        {
            std::error_code error;
            // symlink_status so a dangling link still counts as an existing entry.
            return fs::exists(fs::symlink_status(path, error));
        }

        fs::path NearestExistingAncestor(const fs::path& destination)
        {
            fs::path current = destination;
            while (!PathEntryExists(current) && current.has_parent_path() && current != current.parent_path())
            {
                current = current.parent_path();
            }
            return current;
        }

        bool IsSymlinkOrJunction(const fs::path& path)
        {
            std::error_code error;
            if (fs::is_symlink(fs::symlink_status(path, error)))
            {
                return true;
            }
#ifdef _WIN32
            // std::filesystem does not portably report NTFS junctions (mount
            // points), which redirect writes exactly like a directory symlink.
            if (path == path.root_path())
            {
                return false;
            }
            WIN32_FIND_DATAW data{};
            const HANDLE find = ::FindFirstFileW(path.wstring().c_str(), &data);
            if (find == INVALID_HANDLE_VALUE)
            {
                return false;
            }
            ::FindClose(find);
            return (data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0 &&
                   (data.dwReserved0 == IO_REPARSE_TAG_MOUNT_POINT || data.dwReserved0 == IO_REPARSE_TAG_SYMLINK);
#else
            return false;
#endif
        }

        // A root-owned symlink is part of the system layout (macOS /var and /tmp,
        // distribution merged-/usr links): no unprivileged principal can have
        // planted or retargeted it. A root installer cannot tell system links
        // from its own, so it refuses them all, as does Windows for junctions.
        bool IsSystemOwnedLink(const fs::path& path)
        {
#ifdef _WIN32
            (void)path;
            return false;
#else
            struct stat info
            {
            };
            return ::geteuid() != 0 && ::lstat(path.c_str(), &info) == 0 && S_ISLNK(info.st_mode) && info.st_uid == 0;
#endif
        }

        // The first existing component of @p destination (root excluded) that is
        // a symlink or junction, or an empty path when none is. Checking only the
        // nearest existing ancestor missed a link higher up, e.g. C:\a being a
        // junction under an ordinary C:\a\b.
        fs::path FirstLinkedComponent(const fs::path& destination)
        {
            fs::path current;
            for (const fs::path& part : destination)
            {
                current /= part;
                if (current == current.root_path())
                {
                    continue; // "C:", "C:\", "\\server\" or "/"
                }
                if (!PathEntryExists(current))
                {
                    break; // nothing deeper exists yet
                }
                if (IsSymlinkOrJunction(current) && !IsSystemOwnedLink(current))
                {
                    return current;
                }
            }
            return {};
        }

        unsigned long CurrentProcessId()
        {
#ifdef _WIN32
            return static_cast<unsigned long>(::GetCurrentProcessId());
#else
            return static_cast<unsigned long>(::getpid());
#endif
        }

        // Create and remove one uniquely named probe file. Refuses to reuse an
        // existing entry so the probe can never truncate or delete user data.
        bool ProbeWritable(const fs::path& directory, std::string& detail)
        {
            const fs::path probe = directory / (".sparkinstaller-preflight-" + std::to_string(CurrentProcessId()));
            if (PathEntryExists(probe))
            {
                detail = "probe path already exists: " + PathToUtf8(probe);
                return false;
            }
#ifdef _WIN32
            const HANDLE file =
                ::CreateFileW(probe.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (file == INVALID_HANDLE_VALUE)
            {
                detail = "cannot exclusively create a probe in " + PathToUtf8(directory);
                return false;
            }
            const bool closed = ::CloseHandle(file) != 0;
#else
            const int file = ::open(probe.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
            if (file < 0)
            {
                detail = "cannot exclusively create a probe in " + PathToUtf8(directory);
                return false;
            }
            const bool closed = ::close(file) == 0;
#endif
            std::error_code error;
            if (!fs::remove(probe, error) || error || !closed)
            {
                detail = "cannot remove preflight probe " + PathToUtf8(probe);
                return false;
            }
            return true;
        }

        std::string FormatGiB(std::uintmax_t bytes)
        {
            const std::uintmax_t tenths = bytes / (kGiB / 10);
            return std::to_string(tenths / 10) + "." + std::to_string(tenths % 10) + " GiB";
        }
    } // namespace

    std::uintmax_t DefaultMinFreeBytes(const InstallerContext& ctx)
    {
        return ctx.skipBuild ? kDefaultMinFreeBytesSource : kDefaultMinFreeBytesBuild;
    }

    static std::vector<PreflightFailure> RunChecks(const InstallerContext& ctx, bool recoveryOnly)
    {
        std::vector<PreflightFailure> failures;
        const fs::path destination = PathFromUtf8(ctx.destination);
        const fs::path ancestor = NearestExistingAncestor(destination);

        const fs::path linkedComponent = FirstLinkedComponent(destination);
        const bool linked = !linkedComponent.empty();
        if (linked)
        {
            failures.push_back(
                {"destination-link", (linkedComponent == destination ? "destination " : "destination path component ") +
                                         PathToUtf8(linkedComponent) +
                                         " is a symlink or junction; choose the real directory path"});
        }

        std::error_code error;
        const bool isDirectory = fs::is_directory(fs::symlink_status(ancestor, error));
        if (!linked && !isDirectory)
        {
            failures.push_back({"destination-not-directory", PathToUtf8(ancestor) + " exists and is not a directory"});
        }

        if (!linked && isDirectory)
        {
            std::string detail;
            if (!ProbeWritable(ancestor, detail))
            {
                failures.push_back({"destination-not-writable", detail});
            }

            if (!recoveryOnly)
            {
                const std::uintmax_t required = ctx.minFreeBytes.value_or(DefaultMinFreeBytes(ctx));
                const fs::space_info space = fs::space(ancestor, error);
                if (error)
                {
                    failures.push_back({"free-space-unknown",
                                        "cannot query free space on " + PathToUtf8(ancestor) + ": " + error.message()});
                }
                else if (space.available < required)
                {
                    failures.push_back({"insufficient-free-space", FormatGiB(space.available) + " free on " +
                                                                       PathToUtf8(ancestor) + ", " +
                                                                       FormatGiB(required) + " required"});
                }
            }
        }
        if (!recoveryOnly && !ctx.skipBuild)
        {
            const std::string& cmakePath = ctx.configManager.config.cmakePath;
            // cmakePath is UTF-8; ProcessRunner needs the process code page.
            std::string processCmakePath;
            const bool encodable = ProcessArgFromUtf8(cmakePath, processCmakePath);
            const std::string cmake =
                processCmakePath.empty() ? "cmake" : GitRunner::EncodeProcessRunnerArgument(processCmakePath);
            SparkBuild::ProcessRunner runner;
            std::string output;
            if (!encodable)
            {
                failures.push_back(
                    {"cmake-path-encoding", cmakePath + " cannot be passed to a process in this system's code page; "
                                                        "use a CMake path without those characters"});
            }
            else if (runner.RunSync(cmake + " --version", {}, output) != 0)
            {
                failures.push_back(
                    {"cmake-unavailable", (cmakePath.empty() ? std::string("cmake on PATH") : cmakePath) +
                                              " did not run `--version`; install CMake 3.25+ and put "
                                              "it on PATH"});
            }
        }

        if (!recoveryOnly && ctx.mode == Mode::Update)
        {
            const fs::path marker = destination / InstallState::FileName();
            InstallState ignored;
            const auto markerStatus = fs::symlink_status(marker, error);
            if ((error && error != std::errc::no_such_file_or_directory) ||
                (fs::exists(markerStatus) && !InstallState::Load(ctx.destination, ignored)))
            {
                failures.push_back({"corrupt-install-marker",
                                    PathToUtf8(marker) + " exists but cannot be parsed; repair or remove it before "
                                                         "updating"});
            }
        }

        return failures;
    }

    std::vector<PreflightFailure> Run(const InstallerContext& ctx)
    {
        return RunChecks(ctx, false);
    }

    std::vector<PreflightFailure> RunRecovery(const InstallerContext& ctx)
    {
        return RunChecks(ctx, true);
    }
} // namespace SparkInstaller::Preflight
