/**
 * @file LauncherProcess.cpp
 * @brief Cross-platform SparkLauncher child-process construction and launch.
 */

#include "LauncherProcess.h"
#include "Utils/JsonUtils.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <limits>
#include <optional>
#include <system_error>
#include <unordered_set>
#include <utility>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <sys/resource.h>
#if defined(__linux__)
#include <sys/syscall.h>
#endif
#include <unistd.h>
#endif

namespace SparkLauncher
{
    namespace
    {
        // Any thread, allocation-free; borrows the path's native string and keeps no state.
        bool HasNativeNul(const std::filesystem::path& path) noexcept
        {
            return path.native().find(std::filesystem::path::value_type{}) != std::filesystem::path::string_type::npos;
        }

#ifdef _WIN32
        // Strict UTF-8 -> UTF-16 without exceptions: std::filesystem::u8path throws
        // std::system_error on invalid input, and nothing on the launcher's UI path
        // catches it, so every conversion of untrusted text goes through here.
        std::optional<std::wstring> WideFromUtf8(std::string_view text)
        {
            if (text.empty())
                return std::wstring{};
            if (text.size() > static_cast<size_t>((std::numeric_limits<int>::max)()))
                return std::nullopt;
            const int sourceLength = static_cast<int>(text.size());
            const int wideLength =
                MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), sourceLength, nullptr, 0);
            if (wideLength <= 0)
                return std::nullopt;
            std::wstring wide(static_cast<size_t>(wideLength), L'\0');
            if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), sourceLength, wide.data(),
                                    wideLength) != wideLength)
                return std::nullopt;
            return wide;
        }
#endif

        std::filesystem::path ExecutablePath(const std::filesystem::path& directory, const char* name)
        {
#ifdef _WIN32
            return directory / (std::string(name) + ".exe");
#else
            return directory / name;
#endif
        }

        std::string Lowercase(std::string value)
        {
            std::transform(value.begin(), value.end(), value.begin(),
                           [](unsigned char character) { return static_cast<char>(std::tolower(character)); });
            return value;
        }

        std::string NativeModuleExtension()
        {
#ifdef _WIN32
            return ".dll";
#elif defined(__APPLE__)
            return ".dylib";
#else
            return ".so";
#endif
        }

        std::filesystem::path CanonicalPath(const std::filesystem::path& path)
        {
            std::error_code error;
            auto canonical = std::filesystem::weakly_canonical(path, error);
            return (error ? std::filesystem::absolute(path, error) : canonical).lexically_normal();
        }

        std::string PathKey(const std::filesystem::path& path)
        {
            std::string key = PathToUtf8(CanonicalPath(path));
#ifdef _WIN32
            key = Lowercase(std::move(key));
#endif
            return key;
        }

        bool IsPathWithin(const std::filesystem::path& candidate, const std::filesystem::path& directory)
        {
            std::string candidateKey = PathKey(candidate);
            std::string directoryKey = PathKey(directory);
            if (candidateKey == directoryKey)
                return true;
            if (!directoryKey.ends_with('/'))
                directoryKey.push_back('/');
            return candidateKey.starts_with(directoryKey);
        }

        bool HasAbiSidecar(const std::filesystem::path& module)
        {
            std::error_code error;
            auto sidecar = module;
            sidecar += ".sparkabi";
            return std::filesystem::is_regular_file(sidecar, error) && !error;
        }

        bool IsSymlink(const std::filesystem::path& path)
        {
            std::error_code error;
            return std::filesystem::is_symlink(std::filesystem::symlink_status(path, error)) && !error;
        }

        bool IsSharedLibraryExtension(const std::string& extension)
        {
            return extension == ".dll" || extension == ".so" || extension == ".dylib";
        }

        std::string ModuleStem(const std::filesystem::path& path)
        {
            std::string stem = Lowercase(PathToUtf8(path.stem()));
            const std::string extension = Lowercase(PathToUtf8(path.extension()));
            if ((extension == ".so" || extension == ".dylib") && stem.starts_with("lib") && stem.size() > 3)
                stem.erase(0, 3);
            return stem;
        }

        // std::filesystem::u8path threw on invalid UTF-8 on Windows (nothing catches it on the
        // launch path) and kept an embedded NUL everywhere, which the OS then reads as the end
        // of the name: "Game\u0000.so" resolved to a file named "Game".
        std::expected<std::filesystem::path, std::string> ManifestPath(std::string path)
        {
#ifndef _WIN32
            std::replace(path.begin(), path.end(), '\\', '/');
#endif
            return PathFromUtf8(path);
        }

        void AppendUniqueDirectory(std::vector<std::filesystem::path>& directories,
                                   std::unordered_set<std::string>& seen, const std::filesystem::path& directory)
        {
            if (!directory.empty() && seen.insert(PathKey(directory)).second)
                directories.push_back(CanonicalPath(directory));
        }

        std::vector<std::filesystem::path> DevelopmentModuleDirectories(const std::filesystem::path& binaryDirectory,
                                                                        const std::filesystem::path& projectRoot)
        {
            std::vector<std::filesystem::path> directories;
            std::unordered_set<std::string> seen;
            const auto buildRoot = projectRoot / "build";
            AppendUniqueDirectory(directories, seen, buildRoot);

            constexpr const char* configurations[] = {"Debug", "RelWithDebInfo", "Release", "MinSizeRel"};
            const std::string binaryLeaf = Lowercase(PathToUtf8(binaryDirectory.filename()));
            bool selectedConfiguration = false;
            for (const char* configuration : configurations)
            {
                if (binaryLeaf != Lowercase(configuration))
                    continue;
                AppendUniqueDirectory(directories, seen, buildRoot / configuration);
                AppendUniqueDirectory(directories, seen, buildRoot / configuration / configuration);
                selectedConfiguration = true;
            }
            if (!selectedConfiguration)
                for (const char* configuration : configurations)
                {
                    AppendUniqueDirectory(directories, seen, buildRoot / configuration);
                    AppendUniqueDirectory(directories, seen, buildRoot / configuration / configuration);
                }
            AppendUniqueDirectory(directories, seen, binaryDirectory);
            return directories;
        }

        std::expected<std::vector<std::filesystem::path>, std::string> FindModuleMatches(
            const std::vector<std::filesystem::path>& directories, const std::string& wantedStem)
        {
            std::vector<std::filesystem::path> matches;
            std::unordered_set<std::string> seen;
            for (const auto& directory : directories)
            {
                std::error_code error;
                std::filesystem::directory_iterator iterator(
                    directory, std::filesystem::directory_options::skip_permission_denied, error);
                const std::filesystem::directory_iterator end;
                while (!error && iterator != end)
                {
                    const auto& entry = *iterator;
                    std::error_code entryError;
                    const auto candidate = entry.path();
                    if (entry.is_regular_file(entryError) && !entryError &&
                        Lowercase(PathToUtf8(candidate.extension())) == NativeModuleExtension() &&
                        ModuleStem(candidate) == wantedStem && HasAbiSidecar(candidate))
                    {
                        const auto canonical = CanonicalPath(candidate);
                        if (!IsPathWithin(canonical, directory))
                            return std::unexpected("Module symlink escapes its discovery directory: " +
                                                   PathToUtf8(candidate));
                        if (seen.insert(PathKey(canonical)).second)
                            matches.push_back(canonical);
                    }
                    iterator.increment(error);
                }
            }
            std::sort(matches.begin(), matches.end());
            return matches;
        }

        std::expected<std::filesystem::path, std::string> ResolveModule(
            const std::filesystem::path& manifestDirectory, const std::string& declaredPath,
            const std::vector<std::filesystem::path>& searchDirectories)
        {
            const auto declaredOrError = ManifestPath(declaredPath);
            if (!declaredOrError)
            {
                return std::unexpected("Project module path is unusable (" + declaredOrError.error() +
                                       "): " + declaredPath);
            }
            const std::filesystem::path& declared = *declaredOrError;
            // POSIX filesystem paths do not recognize a drive prefix in a Windows manifest.
            const bool drivePrefix = declaredPath.size() >= 2 && declaredPath[1] == ':' &&
                                     std::isalpha(static_cast<unsigned char>(declaredPath[0]));
            if (!declared.is_relative() || declared.has_root_name() || declared.has_root_directory() || drivePrefix)
            {
                return std::unexpected("Project module path must be relative to its manifest directory: " +
                                       declaredPath);
            }
            const std::string extension = Lowercase(PathToUtf8(declared.extension()));
            if (!IsSharedLibraryExtension(extension))
                return std::unexpected("Manifest uses an unsupported shared-library extension: " + declaredPath);

            for (const auto& part : declared)
            {
                if (part == "..")
                    return std::unexpected("Project module path must not escape its manifest directory: " +
                                           declaredPath);
            }

            std::error_code error;
            const auto direct = manifestDirectory / declared;
            if (extension == NativeModuleExtension() && std::filesystem::is_regular_file(direct, error) && !error &&
                HasAbiSidecar(direct))
            {
                const auto canonical = CanonicalPath(direct);
                if (!IsPathWithin(canonical, manifestDirectory))
                    return std::unexpected("Project module symlink escapes its manifest directory: " + declaredPath);
                return canonical;
            }

            auto matches = FindModuleMatches(searchDirectories, ModuleStem(declared));
            if (!matches)
                return std::unexpected(matches.error());
            if (matches->empty())
                return std::unexpected("No native built module with an ABI sidecar matches '" + declaredPath + "'");
            if (matches->size() != 1)
                return std::unexpected("Multiple built modules match '" + declaredPath +
                                       "' across the active launch context; remove stale outputs");
            if (!IsPathWithin(matches->front(), manifestDirectory))
            {
                return std::unexpected("Discovered project module symlink escapes its manifest directory: " +
                                       declaredPath);
            }
            return matches->front();
        }

        std::expected<Spark::Json::Value, std::string> ReadAndResolveManifest(
            const std::filesystem::path& manifest, const std::vector<std::filesystem::path>& searchDirectories)
        {
            // The manifest comes from whatever project the user opens. The caller's
            // is_regular_file check named a path; the read decides on the opened handle, so a
            // FIFO swapped in afterwards cannot block the launcher and the size cap holds.
            const auto content = ReadBoundedRegularFile(manifest, kMaxModuleManifestBytes);
            if (!content)
            {
                return std::unexpected("Project module manifest " + content.error() + ": " + PathToUtf8(manifest));
            }

            Spark::Json::JsonLimits limits;
            limits.maxBytes = kMaxModuleManifestBytes;
            Spark::Json::Value root;
            std::string parseError;
            if (!Spark::Json::ParseBounded(*content, limits, &root, &parseError) || !root.IsObject())
                return std::unexpected("Project module manifest is not valid JSON: " + PathToUtf8(manifest) +
                                       (parseError.empty() ? std::string{} : " (" + parseError + ")"));

            auto& modules = root["modules"];
            if (!modules.IsArray() || modules.Size() == 0)
                return std::unexpected("Project module manifest must contain a non-empty modules array: " +
                                       PathToUtf8(manifest));
            for (size_t index = 0; index < modules.Size(); ++index)
            {
                auto& entry = modules[index];
                if (!entry.IsObject() || !entry["path"].IsString() || entry["path"].AsString().empty())
                    return std::unexpected("Project module manifest entry " + std::to_string(index) +
                                           " must contain a non-empty string path");
                auto resolved = ResolveModule(manifest.parent_path(), entry["path"].AsString(), searchDirectories);
                if (!resolved)
                    return std::unexpected(resolved.error());
                entry["path"] = Spark::Json::Value(PathToUtf8(*resolved));
            }
            return root;
        }

        struct GameLaunchContext
        {
            std::filesystem::path executable;
            std::filesystem::path workingDirectory;
            std::filesystem::path projectFile;
            std::filesystem::path manifest;
        };

        std::expected<GameLaunchContext, std::string> ResolveGameLaunchContext(
            const std::filesystem::path& binaryDirectory, const std::filesystem::path& projectFile)
        {
            const auto projectRoot = CanonicalPath(projectFile.parent_path());
            const auto sourceManifest = projectRoot / "spark.modules.json";
            std::error_code error;
            if (!std::filesystem::is_regular_file(sourceManifest, error) || error)
                return std::unexpected("Project module manifest not found: " + PathToUtf8(sourceManifest));

            const auto packageContext =
                [&](const std::filesystem::path& packageRoot) -> std::expected<GameLaunchContext, std::string>
            {
                // Each package path segment must remain inside the opened project.
                auto segment = projectRoot;
                for (const auto& part : packageRoot.lexically_relative(projectRoot))
                {
                    segment /= part;
                    if (IsSymlink(segment) || !IsPathWithin(segment, projectRoot))
                    {
                        return std::unexpected("Package directory symlink escapes the project: " + PathToUtf8(segment));
                    }
                }
                const auto canonicalPackageRoot = CanonicalPath(packageRoot);
                const auto packageManifest = canonicalPackageRoot / "spark.modules.json";
                const auto packageExecutable = ExecutablePath(canonicalPackageRoot, "SparkEngine");
                if (!std::filesystem::is_regular_file(packageManifest, error) || error ||
                    !std::filesystem::is_regular_file(packageExecutable, error) || error)
                    return std::unexpected("Packaged runtime is incomplete under " + PathToUtf8(canonicalPackageRoot));
                if (IsSymlink(packageExecutable) || !IsPathWithin(packageExecutable, canonicalPackageRoot) ||
                    IsSymlink(packageManifest) || !IsPathWithin(packageManifest, canonicalPackageRoot))
                {
                    return std::unexpected("Packaged runtime files escape the package directory");
                }
                // A self-contained package consumes its original, portable manifest. Require
                // every declaration to resolve directly, without development stem remapping.
                auto resolved = ReadAndResolveManifest(packageManifest, {});
                if (!resolved)
                    return std::unexpected(resolved.error());
                auto packagedProject = canonicalPackageRoot / projectFile.filename();
                if (!std::filesystem::is_regular_file(packagedProject, error) || error)
                    packagedProject = projectFile;
                else if (IsSymlink(packagedProject) || !IsPathWithin(packagedProject, canonicalPackageRoot))
                    return std::unexpected("Packaged project escapes the package directory");
                return GameLaunchContext{CanonicalPath(packageExecutable), canonicalPackageRoot,
                                         CanonicalPath(packagedProject), CanonicalPath(packageManifest)};
            };

            if (PathKey(projectRoot) == PathKey(binaryDirectory) &&
                std::filesystem::is_regular_file(projectRoot / "manifest.json", error) && !error)
            {
                return packageContext(projectRoot);
            }

            const auto buildRoot = projectRoot / "build";
            if (IsSymlink(buildRoot) ||
                (std::filesystem::exists(buildRoot, error) && !error && !IsPathWithin(buildRoot, projectRoot)))
                return std::unexpected("Project build directory escapes the project through a symlink: " +
                                       PathToUtf8(buildRoot));

            auto resolved =
                ReadAndResolveManifest(sourceManifest, DevelopmentModuleDirectories(binaryDirectory, projectRoot));
            if (!resolved && resolved.error().starts_with("No native built module"))
            {
                const auto packageRoot = projectRoot / "Build" / "Output";
                auto package = packageContext(packageRoot);
                if (package)
                    return package;
            }
            if (!resolved)
                return std::unexpected(resolved.error());

            const auto generatedDirectory = buildRoot / ".spark-launcher";
            if (IsSymlink(generatedDirectory) || (std::filesystem::exists(generatedDirectory, error) && !error &&
                                                  !IsPathWithin(generatedDirectory, projectRoot)))
                return std::unexpected("Launcher manifest output path escapes the project through a symlink: " +
                                       PathToUtf8(generatedDirectory));
            error.clear();
            std::filesystem::create_directories(generatedDirectory, error);
            if (error || !IsPathWithin(generatedDirectory, projectRoot))
                return std::unexpected("Could not create a project-contained launcher manifest directory: " +
                                       PathToUtf8(generatedDirectory));
            const auto generatedManifest = generatedDirectory / "spark.modules.json";
            if (IsSymlink(generatedManifest) || (std::filesystem::exists(generatedManifest, error) && !error &&
                                                 !IsPathWithin(generatedManifest, generatedDirectory)))
                return std::unexpected("Resolved launcher manifest is a symlink outside its output directory: " +
                                       PathToUtf8(generatedManifest));
            std::ofstream output(generatedManifest, std::ios::binary | std::ios::trunc);
            if (!output)
                return std::unexpected("Could not write resolved launcher manifest: " + PathToUtf8(generatedManifest));
            output << Spark::Json::StringifyPretty(*resolved) << '\n';
            output.close();
            if (!output)
                return std::unexpected("Could not finish resolved launcher manifest: " + PathToUtf8(generatedManifest));
            return GameLaunchContext{ExecutablePath(binaryDirectory, "SparkEngine"), projectRoot,
                                     CanonicalPath(projectFile), CanonicalPath(generatedManifest)};
        }

#ifdef _WIN32
        void AppendQuotedArgument(std::wstring& commandLine, const std::wstring& argument)
        {
            commandLine.push_back(L'"');
            size_t backslashes = 0;
            for (const wchar_t character : argument)
            {
                if (character == L'\\')
                {
                    ++backslashes;
                    continue;
                }
                if (character == L'"')
                {
                    commandLine.append(backslashes * 2 + 1, L'\\');
                    commandLine.push_back(L'"');
                    backslashes = 0;
                    continue;
                }
                commandLine.append(backslashes, L'\\');
                backslashes = 0;
                commandLine.push_back(character);
            }
            commandLine.append(backslashes * 2, L'\\');
            commandLine.push_back(L'"');
        }
#endif
    } // namespace

    std::string PathToUtf8(const std::filesystem::path& path)
    {
        const std::u8string utf8 = path.generic_u8string();
        return {reinterpret_cast<const char*>(utf8.data()), utf8.size()};
    }

    std::expected<std::filesystem::path, std::string> PathFromUtf8(std::string_view text)
    {
        if (text.find('\0') != std::string_view::npos)
        {
            return std::unexpected("Path contains an embedded NUL character");
        }
#ifdef _WIN32
        auto wide = WideFromUtf8(text);
        if (!wide)
            return std::unexpected("Path is not valid UTF-8");
        return std::filesystem::path(std::move(*wide));
#else
        return std::filesystem::path(std::string(text));
#endif
    }

    std::expected<std::string, std::string> ReadBoundedRegularFile(const std::filesystem::path& path,
                                                                   std::size_t maxBytes, bool* opened, bool* missing)
    {
        if (opened != nullptr)
        {
            *opened = false;
        }
        if (missing != nullptr)
        {
            *missing = false;
        }
        if (HasNativeNul(path))
        {
            return std::unexpected("path contains an embedded NUL character");
        }
        const std::string tooLarge = "exceeds the " + std::to_string(maxBytes) + "-byte limit";
#ifdef _WIN32
        const HANDLE file =
            CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                        OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
        if (file == INVALID_HANDLE_VALUE)
        {
            if (missing != nullptr)
            {
                const DWORD error = GetLastError();
                *missing = error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
            }
            return std::unexpected("could not be opened");
        }
        if (opened != nullptr)
        {
            *opened = true;
        }
        struct HandleCloser
        {
            HANDLE handle;
            ~HandleCloser() { CloseHandle(handle); }
        } closer{file};

        // A pipe, console or other device is not FILE_TYPE_DISK; a directory needs
        // FILE_FLAG_BACKUP_SEMANTICS to open at all, and is refused here if it did.
        BY_HANDLE_FILE_INFORMATION info{};
        if (GetFileType(file) != FILE_TYPE_DISK || !GetFileInformationByHandle(file, &info) ||
            (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0)
        {
            return std::unexpected("is not a regular file");
        }
        const std::uint64_t size = (static_cast<std::uint64_t>(info.nFileSizeHigh) << 32U) | info.nFileSizeLow;
        if (size > maxBytes)
        {
            return std::unexpected(tooLarge);
        }

        std::string bytes(static_cast<std::size_t>(size), '\0');
        std::size_t total = 0;
        while (total < bytes.size())
        {
            DWORD got = 0;
            const DWORD request = static_cast<DWORD>(std::min<std::size_t>(bytes.size() - total, 1U << 30));
            if (!ReadFile(file, bytes.data() + total, request, &got, nullptr) || got == 0)
            {
                break;
            }
            total += got;
        }
        char extra = 0;
        DWORD extraRead = 0;
        const bool atEnd = ReadFile(file, &extra, 1, &extraRead, nullptr) && extraRead == 0;
#else
        // O_NONBLOCK keeps a FIFO from blocking the open; fstat then refuses it, a directory, a
        // device and every other non-regular file.
        const int fd = ::open(path.c_str(), O_RDONLY | O_NONBLOCK | O_NOCTTY | O_CLOEXEC);
        if (fd < 0)
        {
            if (missing != nullptr)
            {
                *missing = errno == ENOENT || errno == ENOTDIR;
            }
            return std::unexpected("could not be opened");
        }
        if (opened != nullptr)
        {
            *opened = true;
        }
        struct FdCloser
        {
            int fd;
            ~FdCloser() { ::close(fd); }
        } closer{fd};

        struct stat info = {};
        if (::fstat(fd, &info) != 0 || !S_ISREG(info.st_mode))
        {
            return std::unexpected("is not a regular file");
        }
        if (info.st_size < 0 || static_cast<std::uint64_t>(info.st_size) > maxBytes)
        {
            return std::unexpected(tooLarge);
        }

        std::string bytes(static_cast<std::size_t>(info.st_size), '\0');
        std::size_t total = 0;
        while (total < bytes.size())
        {
            const ssize_t got = ::read(fd, bytes.data() + total, bytes.size() - total);
            if (got < 0 && errno == EINTR)
            {
                continue;
            }
            if (got <= 0)
            {
                break;
            }
            total += static_cast<std::size_t>(got);
        }
        char extra = 0;
        ssize_t extraRead = 0;
        do
        {
            extraRead = ::read(fd, &extra, 1);
        } while (extraRead < 0 && errno == EINTR);
        const bool atEnd = extraRead == 0;
#endif
        // Exactly the size the handle reported, and then end of file: a file that shrank or
        // grew while it was read is not the file that was measured.
        if (total != bytes.size() || !atEnd)
        {
            return std::unexpected("changed size while it was read");
        }
        return bytes;
    }

    std::expected<LaunchRequest, std::string> BuildLaunchRequest(const std::filesystem::path& binaryDirectory,
                                                                 const std::filesystem::path& projectFile,
                                                                 LaunchTarget target)
    {
        if (HasNativeNul(binaryDirectory) || HasNativeNul(projectFile))
        {
            return std::unexpected("Launch path contains an embedded NUL character");
        }
        std::error_code error;
        if (!std::filesystem::is_regular_file(projectFile, error))
            return std::unexpected("Project file not found: " + PathToUtf8(projectFile));
        if (projectFile.extension() != ".sparkproject")
            return std::unexpected("Expected a .sparkproject file: " + PathToUtf8(projectFile));

        LaunchRequest request;
        request.workingDirectory = projectFile.parent_path();
        switch (target)
        {
        case LaunchTarget::Editor:
            request.executable = ExecutablePath(binaryDirectory, "SparkEditor");
            // Every argument is UTF-8 (LaunchDetached decodes it as such). A narrow
            // path::string() is the active code page on Windows, which LaunchDetached
            // cannot decode for any non-ASCII project folder.
            request.arguments = {"--project", PathToUtf8(projectFile)};
            break;
        case LaunchTarget::Game:
        {
            auto context = ResolveGameLaunchContext(binaryDirectory, projectFile);
            if (!context)
                return std::unexpected(context.error());
            request.executable = context->executable;
            request.workingDirectory = context->workingDirectory;
            request.arguments = {"-manifest", PathToUtf8(context->manifest), "--project",
                                 PathToUtf8(context->projectFile)};
            break;
        }
        case LaunchTarget::DedicatedServer:
        {
            const std::filesystem::path config = request.workingDirectory / "Config" / "server.ini";
            if (!std::filesystem::is_regular_file(config, error))
                return std::unexpected("Dedicated server config not found: " + PathToUtf8(config));
            request.executable = ExecutablePath(binaryDirectory, "SparkServer");
            request.arguments = {"--config", PathToUtf8(config)};
            break;
        }
        case LaunchTarget::ServiceTopology:
            request.executable = ExecutablePath(binaryDirectory, "SparkEditor");
            request.arguments = {"--project", PathToUtf8(projectFile), "--open-panel", "ServiceTopology"};
            break;
        }

        if (!std::filesystem::is_regular_file(request.executable, error))
            return std::unexpected(std::string(LaunchTargetName(target)) +
                                   " executable not found: " + PathToUtf8(request.executable));
        return request;
    }

    std::expected<void, std::string> LaunchDetached(const LaunchRequest& request)
    {
        if (HasNativeNul(request.executable) || HasNativeNul(request.workingDirectory))
        {
            return std::unexpected("Launch path contains an embedded NUL character");
        }
        // Arguments are validated before anything is started: an embedded NUL would
        // silently truncate the child's command line, and invalid UTF-8 is refused
        // as an error instead of escaping as an exception.
        for (const auto& argument : request.arguments)
        {
            if (argument.find('\0') != std::string::npos)
            {
                return std::unexpected("Launch argument contains an embedded NUL character");
            }
        }
#ifdef _WIN32
        std::wstring commandLine;
        AppendQuotedArgument(commandLine, request.executable.wstring());
        for (const auto& argument : request.arguments)
        {
            const auto wideArgument = WideFromUtf8(argument);
            if (!wideArgument)
                return std::unexpected("Launch argument is not valid UTF-8");
            commandLine.push_back(L' ');
            AppendQuotedArgument(commandLine, *wideArgument);
        }

        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        PROCESS_INFORMATION process{};
        const auto executable = request.executable.wstring();
        const auto workingDirectory = request.workingDirectory.wstring();
        const BOOL started = CreateProcessW(executable.c_str(), commandLine.data(), nullptr, nullptr, FALSE,
                                            DETACHED_PROCESS, nullptr, workingDirectory.c_str(), &startup, &process);
        if (!started)
            return std::unexpected("CreateProcess failed (error " + std::to_string(GetLastError()) + ")");
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
#else
        // Construct argv before fork. The child only performs async-signal-safe operations.
        std::string executable = request.executable.string();
        std::vector<char*> arguments;
        arguments.reserve(request.arguments.size() + 2);
        arguments.push_back(executable.data());
        for (const auto& argument : request.arguments)
        {
            arguments.push_back(const_cast<char*>(argument.c_str()));
        }
        arguments.push_back(nullptr);
        struct rlimit descriptorLimit
        {
        };
        if (getrlimit(RLIMIT_NOFILE, &descriptorLimit) != 0)
        {
            return std::unexpected(std::string("getrlimit failed: ") + std::strerror(errno));
        }
        constexpr rlim_t kFallbackMaxDescriptor = 65536;
        const long configuredOpenMax = sysconf(_SC_OPEN_MAX);
        const rlim_t sysconfCap =
            configuredOpenMax > 0 ? static_cast<rlim_t>(configuredOpenMax) : kFallbackMaxDescriptor;
        const rlim_t softLimit = (descriptorLimit.rlim_cur == RLIM_INFINITY || descriptorLimit.rlim_cur == 0)
                                     ? sysconfCap
                                     : descriptorLimit.rlim_cur;
        const rlim_t maxDescriptor = std::min<rlim_t>(softLimit, kFallbackMaxDescriptor);
        int statusPipe[2];
#if defined(__linux__) && defined(O_CLOEXEC) && defined(_GNU_SOURCE)
        // Publish neither end to a concurrent exec between pipe creation and fcntl.
        if (pipe2(statusPipe, O_CLOEXEC) != 0)
            return std::unexpected(std::string("status pipe failed: ") + std::strerror(errno));
#else
        if (pipe(statusPipe) != 0)
        {
            return std::unexpected(std::string("status pipe failed: ") + std::strerror(errno));
        }
        for (const int descriptor : statusPipe)
        {
            const int flags = fcntl(descriptor, F_GETFD);
            if (flags < 0 || fcntl(descriptor, F_SETFD, flags | FD_CLOEXEC) != 0)
            {
                const int error = errno;
                close(statusPipe[0]);
                close(statusPipe[1]);
                return std::unexpected(std::string("status pipe configuration failed: ") + std::strerror(error));
            }
        }
#endif
        const pid_t child = fork();
        if (child < 0)
        {
            const int error = errno;
            close(statusPipe[0]);
            close(statusPipe[1]);
            return std::unexpected(std::string("fork failed: ") + std::strerror(error));
        }
        if (child == 0)
        {
            close(statusPipe[0]);
            const auto fail = [&](int error)
            {
                ssize_t written;
                do
                {
                    written = write(statusPipe[1], &error, sizeof(error));
                } while (written < 0 && errno == EINTR);
                _exit(127);
            };
            if (setsid() < 0)
            {
                fail(errno);
            }
            const pid_t detached = fork();
            if (detached < 0)
            {
                fail(errno);
            }
            if (detached > 0)
            {
                _exit(0);
            }
#if defined(__linux__) && defined(SYS_close_range)
            const bool closedLow = statusPipe[1] <= 3 ||
                                   syscall(SYS_close_range, 3U, static_cast<unsigned int>(statusPipe[1] - 1), 0U) == 0;
            const bool closedHigh =
                syscall(SYS_close_range, static_cast<unsigned int>(statusPipe[1] + 1), ~0U, 0U) == 0;
            if (!closedLow || !closedHigh)
#endif
            {
                for (rlim_t descriptor = 3; descriptor < maxDescriptor; ++descriptor)
                {
                    if (static_cast<int>(descriptor) != statusPipe[1])
                    {
                        close(static_cast<int>(descriptor));
                    }
                }
            }
            if (!request.workingDirectory.empty() && chdir(request.workingDirectory.c_str()) != 0)
            {
                fail(errno);
            }
            execv(executable.c_str(), arguments.data());
            fail(errno);
        }
        close(statusPipe[1]);
        int launchError = 0;
        ssize_t errorBytes;
        do
        {
            errorBytes = read(statusPipe[0], &launchError, sizeof(launchError));
        } while (errorBytes < 0 && errno == EINTR);
        const int pipeError = errno;
        close(statusPipe[0]);
        int status = 0;
        pid_t waited;
        do
        {
            waited = waitpid(child, &status, 0);
        } while (waited < 0 && errno == EINTR);
        if (errorBytes != 0)
        {
            return std::unexpected(std::string("Detached launch failed (chdir/exec): ") +
                                   std::strerror(errorBytes > 0 ? launchError : pipeError));
        }
        if (waited < 0 || !WIFEXITED(status) || WEXITSTATUS(status) != 0)
        {
            return std::unexpected("Detached launch supervisor failed");
        }
#endif
        return {};
    }

    const char* LaunchTargetName(LaunchTarget target)
    {
        switch (target)
        {
        case LaunchTarget::Editor:
            return "Editor";
        case LaunchTarget::Game:
            return "Game";
        case LaunchTarget::DedicatedServer:
            return "Dedicated server";
        case LaunchTarget::ServiceTopology:
            return "Service topology";
        }
        return "Spark process";
    }
} // namespace SparkLauncher
