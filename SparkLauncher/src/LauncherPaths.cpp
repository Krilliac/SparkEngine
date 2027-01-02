/** @file LauncherPaths.cpp @brief SparkLauncher executable and template path discovery. */
#include "LauncherPaths.h"
#include "LauncherProcess.h"
#include "Utils/JsonUtils.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <limits>
#include <string_view>
#include <system_error>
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
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#endif
#ifndef _WIN32
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace SparkLauncher
{
    namespace
    {
        // All state in these helpers belongs to the current call, except the atomic name counter.
        // Borrowed input text is never retained; only startup/action paths allocate, never frame paths.
        bool CleanText(std::string_view text)
        {
            return std::none_of(text.begin(), text.end(),
                                [](unsigned char character) { return character < 0x20 || character == 0x7f; });
        }

        std::string_view WithoutBom(std::string_view text)
        {
            if (text.starts_with("\xef\xbb\xbf"))
            {
                text.remove_prefix(3);
            }
            return text;
        }

        bool ValidRecentProject(const SparkEditor::RecentProject& project)
        {
            if (project.path.empty() || project.path.size() > 32768 || project.name.empty() ||
                project.name.size() > 4096 || project.engineVersion.size() > 256 || !CleanText(project.path) ||
                !CleanText(project.name) || !CleanText(project.engineVersion))
            {
                return false;
            }
            const auto path = PathFromUtf8(project.path);
            return path && path->extension() == ".sparkproject";
        }

        // The JSON depth limit bounds this recursion. Borrows values; object-key enumeration allocates.
        bool CleanProjectStrings(const Spark::Json::Value& value)
        {
            if (value.IsString())
            {
                return value.AsString().find('\0') == std::string::npos;
            }
            if (value.IsArray())
            {
                for (std::size_t index = 0; index < value.Size(); ++index)
                {
                    if (!CleanProjectStrings(value[index]))
                    {
                        return false;
                    }
                }
            }
            else if (value.IsObject())
            {
                for (const auto& key : value.GetKeys())
                {
                    if (key.find('\0') != std::string::npos || !CleanProjectStrings(value[key]))
                    {
                        return false;
                    }
                }
            }
            return true;
        }

        // Folder selection and recents must agree on what constitutes a readable manifest.
        bool ReadProjectManifest(const std::filesystem::path& file, Spark::Json::Value& document)
        {
            constexpr std::size_t kMaxProjectBytes = 4ULL * 1024U * 1024U;
            const auto bytes = ReadBoundedRegularFile(file, kMaxProjectBytes);
            const Spark::Json::JsonLimits limits{kMaxProjectBytes, 32, 65536, true};
            return bytes && Spark::Json::ParseBounded(WithoutBom(*bytes), limits, &document) && document.IsObject() &&
                   document["name"].IsString() && !document["name"].AsString().empty() &&
                   CleanText(document["name"].AsString()) && CleanProjectStrings(document);
        }

        // Owns only this call's exclusively-created sibling. Never removes another writer's file.
        // Noncopyable; stack-bound on any calling thread. Destructor is best-effort and non-throwing.
        struct TemporaryRecentFile
        {
            std::filesystem::path path;
            explicit TemporaryRecentFile(std::filesystem::path value) : path(std::move(value)) {}
            TemporaryRecentFile(const TemporaryRecentFile&) = delete;
            TemporaryRecentFile& operator=(const TemporaryRecentFile&) = delete;
            ~TemporaryRecentFile()
            {
                if (!path.empty())
                {
                    std::error_code error;
                    std::filesystem::remove(path, error);
                }
            }
        };

        bool PublishRecentDocument(const std::filesystem::path& file, std::string_view bytes)
        {
            static std::atomic<std::uint64_t> sequence{0};
#ifdef _WIN32
            const auto processId = GetCurrentProcessId();
#else
            const auto processId = getpid();
#endif
            for (unsigned int attempt = 0; attempt < 32; ++attempt)
            {
                auto temporary = file.parent_path() / "recent";
                temporary += "." + std::to_string(processId) + "." +
                             std::to_string(sequence.fetch_add(1, std::memory_order_relaxed)) + ".tmp";
#ifdef _WIN32
                const HANDLE handle = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                                  FILE_ATTRIBUTE_NORMAL, nullptr);
                if (handle == INVALID_HANDLE_VALUE)
                {
                    if (GetLastError() == ERROR_FILE_EXISTS || GetLastError() == ERROR_ALREADY_EXISTS)
                    {
                        continue;
                    }
                    return false;
                }
                TemporaryRecentFile cleanup(std::move(temporary));
                std::size_t written = 0;
                while (written < bytes.size())
                {
                    DWORD count = 0;
                    if (!WriteFile(handle, bytes.data() + written, static_cast<DWORD>(bytes.size() - written), &count,
                                   nullptr) ||
                        count == 0)
                    {
                        break;
                    }
                    written += count;
                }
                const bool flushed = written == bytes.size() && FlushFileBuffers(handle);
                const bool closed = CloseHandle(handle) != FALSE;
                if (!flushed || !closed ||
                    !MoveFileExW(cleanup.path.c_str(), file.c_str(),
                                 MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
                {
                    return false;
                }
#else
                const int descriptor = ::open(temporary.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
                if (descriptor < 0)
                {
                    if (errno == EEXIST)
                    {
                        continue;
                    }
                    return false;
                }
                TemporaryRecentFile cleanup(std::move(temporary));
                std::size_t written = 0;
                while (written < bytes.size())
                {
                    const ssize_t count = ::write(descriptor, bytes.data() + written, bytes.size() - written);
                    if (count < 0 && errno == EINTR)
                    {
                        continue;
                    }
                    if (count <= 0)
                    {
                        break;
                    }
                    written += static_cast<std::size_t>(count);
                }
                const bool flushed = written == bytes.size() && ::fsync(descriptor) == 0;
                const bool closed = ::close(descriptor) == 0;
                if (!flushed || !closed || ::rename(cleanup.path.c_str(), file.c_str()) != 0)
                {
                    return false;
                }
#endif
                cleanup.path.clear();
                return true;
            }
            return false;
        }
    } // namespace

    bool IsLauncherExtentUsable(float width, float height) noexcept
    {
        return std::isfinite(width) && std::isfinite(height) && width > 0.0f && height > 0.0f;
    }

    float SanitizeLauncherScale(float scale) noexcept
    {
        return std::isfinite(scale) && scale > 0.0f ? std::clamp(scale, 0.75f, 3.0f) : 1.0f;
    }

    std::vector<SparkEditor::RecentProject> ReadLauncherRecentProjects(const std::filesystem::path& file)
    {
        std::vector<SparkEditor::RecentProject> projects{};
        const auto bytes = ReadBoundedRegularFile(file, kMaxLauncherRecentProjectsBytes);
        if (!bytes)
        {
            return projects;
        }
        Spark::Json::Value document;
        const Spark::Json::JsonLimits limits{kMaxLauncherRecentProjectsBytes, 16, 8192, true};
        if (!Spark::Json::ParseBounded(WithoutBom(*bytes), limits, &document) || !document.IsObject() ||
            !document["recentProjects"].IsArray())
        {
            return projects;
        }
        const Spark::Json::Value& entries = document["recentProjects"];
        for (std::size_t index = 0; index < entries.Size() && projects.size() < kMaxLauncherRecentProjects; ++index)
        {
            const Spark::Json::Value& entry = entries[index];
            if (!entry.IsObject() || !entry["name"].IsString() || !entry["path"].IsString() ||
                !entry["engineVersion"].IsString() || !entry["lastOpened"].IsNumber())
            {
                continue;
            }
            const double timestamp = entry["lastOpened"].AsNumber();
            // JSON numbers are doubles. Above 2^53-1 integer round-trips lose bits; reject them
            // before conversion (also avoids undefined floating-to-integer overflow).
            constexpr double kLargestExactInteger = 9007199254740991.0;
            if (!std::isfinite(timestamp) || timestamp < 0.0 || timestamp > kLargestExactInteger ||
                std::floor(timestamp) != timestamp)
            {
                continue;
            }
            SparkEditor::RecentProject project{};
            project.name = entry["name"].AsString();
            project.path = entry["path"].AsString();
            project.engineVersion = entry["engineVersion"].AsString();
            project.lastOpened = static_cast<std::uint64_t>(timestamp);
            if (!ValidRecentProject(project))
            {
                continue;
            }
            const auto path = PathFromUtf8(project.path);
            std::error_code error;
            project.valid = std::filesystem::is_regular_file(*path, error) && !error;
            if (std::none_of(projects.begin(), projects.end(),
                             [&](const auto& existing) { return existing.path == project.path; }))
            {
                projects.push_back(std::move(project));
            }
        }
        return projects;
    }

    bool WriteLauncherRecentProjects(const std::filesystem::path& file,
                                     std::span<const SparkEditor::RecentProject> projects)
    {
        if (file.empty() || !CleanText(PathToUtf8(file)))
        {
            return false;
        }
        auto document = Spark::Json::Value::MakeObject();
        document["recentProjects"] = Spark::Json::Value::MakeArray();
        const std::size_t count = std::min(projects.size(), kMaxLauncherRecentProjects);
        for (std::size_t index = 0; index < count; ++index)
        {
            const auto& project = projects[index];
            if (!ValidRecentProject(project) || project.lastOpened > 9007199254740991ULL)
            {
                return false;
            }
            auto entry = Spark::Json::Value::MakeObject();
            entry["name"] = Spark::Json::Value(project.name);
            entry["path"] = Spark::Json::Value(project.path);
            entry["engineVersion"] = Spark::Json::Value(project.engineVersion);
            entry["lastOpened"] = Spark::Json::Value(static_cast<double>(project.lastOpened));
            document["recentProjects"].PushBack(std::move(entry));
        }
        const std::string bytes = Spark::Json::StringifyPretty(document) + '\n';
        if (bytes.size() > kMaxLauncherRecentProjectsBytes)
        {
            return false;
        }
        std::error_code error;
        if (!file.parent_path().empty())
        {
            std::filesystem::create_directories(file.parent_path(), error);
        }
        return !error && PublishRecentDocument(file, bytes);
    }

    std::filesystem::path FindLauncherProjectFile(const std::filesystem::path& folder)
    {
        if (!CleanText(PathToUtf8(folder)))
        {
            return {};
        }
        std::filesystem::path selected{};
        std::error_code error;
        for (std::filesystem::directory_iterator it(folder, error), end; !error && it != end; it.increment(error))
        {
            if (it->path().extension() != ".sparkproject")
            {
                continue;
            }
            std::error_code typeError;
            if (!std::filesystem::is_regular_file(it->symlink_status(typeError)) || typeError || !selected.empty())
            {
                return {};
            }
            selected = it->path();
        }
        if (error || selected.empty())
        {
            return {};
        }
        Spark::Json::Value document;
        if (!ReadProjectManifest(selected, document))
        {
            return {};
        }
        return selected;
    }

    std::filesystem::path GetLauncherExecutablePath()
    {
#ifdef _WIN32
        std::vector<wchar_t> buffer(32768, L'\0');
        const DWORD length = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
        if (length == 0 || length >= buffer.size())
        {
            return {};
        }
        return std::filesystem::path(buffer.data(), buffer.data() + length);
#elif defined(__APPLE__)
        uint32_t requiredSize = 0;
        (void)_NSGetExecutablePath(nullptr, &requiredSize);
        if (requiredSize == 0)
        {
            return {};
        }

        std::vector<char> buffer(requiredSize);
        if (_NSGetExecutablePath(buffer.data(), &requiredSize) != 0)
        {
            return {};
        }

        std::error_code error;
        const auto canonical = std::filesystem::weakly_canonical(std::filesystem::path(buffer.data()), error);
        return error ? std::filesystem::path(buffer.data()) : canonical;
#else
        std::array<char, 4096> buffer{};
        const ssize_t length = readlink("/proc/self/exe", buffer.data(), buffer.size() - 1);
        if (length <= 0 || static_cast<std::size_t>(length) >= buffer.size() - 1)
        {
            return {};
        }
        buffer[static_cast<std::size_t>(length)] = '\0';
        return std::filesystem::path(buffer.data());
#endif
    }

    std::filesystem::path FindLauncherTemplatesDirectory(const std::filesystem::path& executablePath,
                                                         const std::filesystem::path& currentDirectory)
    {
        const std::filesystem::path executableDirectory = executablePath.parent_path();
        const std::array candidates = {
            // An installed launcher must be self-contained and deterministic:
            // never let the caller's current directory shadow packaged data.
            executableDirectory / ".." / "share" / "SparkEngine" / "templates",
            executableDirectory / "Templates",
            currentDirectory / "Templates",
            currentDirectory.parent_path() / "Templates",
        };

        for (const auto& candidate : candidates)
        {
            // Normalize "bin/../share" before touching the filesystem.  POSIX
            // path traversal requires every intermediate component to exist;
            // an installed-layout probe must still work when the synthetic or
            // not-yet-launched executable path has no physical bin directory.
            const auto normalizedCandidate = candidate.lexically_normal();
            std::error_code error;
            if (!std::filesystem::is_directory(normalizedCandidate, error) || error)
            {
                continue;
            }
            const auto canonical = std::filesystem::canonical(normalizedCandidate, error);
            if (!error)
            {
                return canonical;
            }
        }
        return {};
    }

    ProjectPreview InspectProjectPreview(std::string_view path, std::string_view savedVersion,
                                         std::string_view expectedVersion)
    {
        namespace fs = std::filesystem;
        ProjectPreview preview;
        const auto decoded = PathFromUtf8(path);
        if (!decoded || decoded->empty() || decoded->extension() != ".sparkproject" || !CleanText(path))
        {
            return preview;
        }
        // Check before absolute() can collapse parent segments on Windows.
        for (const auto& component : *decoded)
        {
            if (component == "..")
            {
                return preview;
            }
        }
        ProjectHealthFacts facts;
        facts.sdkMatches = savedVersion.empty() || expectedVersion.empty() || savedVersion == expectedVersion;
        try
        {
            std::error_code error;
            const fs::path absolute = fs::absolute(*decoded, error);
            if (error)
            {
                return preview;
            }
            fs::path current = absolute.root_path();
            for (const auto& component : absolute.relative_path())
            {
                const auto native = component.native();
                if (component == ".." ||
                    native.find_first_of(fs::path("*?\"<>|:").native()) != fs::path::string_type::npos ||
                    std::any_of(native.begin(), native.end(),
                                [](auto c) { return (c > 0 && c < 32) || c == 0 || c == 127; }))
                {
                    return preview;
                }
                current /= component;
                const auto status = fs::symlink_status(current, error);
                if (fs::is_symlink(status))
                {
                    return preview;
                }
#ifdef _WIN32
                const DWORD attributes = GetFileAttributesW(current.c_str());
                if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0)
                {
                    return preview;
                }
#endif
                if (error && error != std::errc::no_such_file_or_directory && error != std::errc::not_a_directory)
                {
                    return preview;
                }
                error.clear();
            }
            facts.directoryExists = fs::is_directory(absolute.parent_path(), error) && !error;
            facts.manifestExists = false;
            if (facts.directoryExists)
            {
                Spark::Json::Value document;
                facts.manifestExists = ReadProjectManifest(absolute, document);
                if (facts.manifestExists)
                {
                    const auto& version = document["engineVersion"];
                    if (version.IsString())
                    {
                        const auto actual = version.AsString();
                        facts.sdkMatches = actual.empty() || expectedVersion.empty() || actual == expectedVersion;
                    }
                    const auto& identity = document["template"];
                    if (identity.IsString())
                    {
                        preview.category = CategoryForText(identity.AsString());
                    }
                    const auto& modules = document["modules"];
                    if (preview.category == GalleryCategory::Starter && modules.IsArray())
                    {
                        for (std::size_t index = 0; index < modules.Size(); ++index)
                        {
                            if (modules[index].IsString())
                            {
                                preview.category = CategoryForText(modules[index].AsString());
                                if (preview.category != GalleryCategory::Starter)
                                {
                                    break;
                                }
                            }
                        }
                    }
                }
            }
            preview.health = ClassifyProjectHealth(facts);
        }
        catch (const fs::filesystem_error&)
        {
            preview.health = ProjectHealth::ReparseOrUnsafePath;
        }
        return preview;
    }

} // namespace SparkLauncher
