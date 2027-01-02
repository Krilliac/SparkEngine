#include "GamePackager.h"

#include "Core/SparkPakWriter.h"
#include "Utils/FileUtils.h"

#include <algorithm>
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <format>
#include <fstream>
#include <optional>
#include <string>
#include <vector>

#if defined(SPARK_MINIZ_AVAILABLE) && __has_include(<miniz.h>)
#include <miniz.h>
#define SPARK_PACKAGER_HAS_MINIZ 1
#else
#define SPARK_PACKAGER_HAS_MINIZ 0
#endif

namespace Spark::Build
{
    namespace
    {
        namespace fs = std::filesystem;

        std::string_view PlatformName(PackagePlatform platform)
        {
            switch (platform)
            {
            case PackagePlatform::WindowsX64:
                return "Windows";
            case PackagePlatform::LinuxX64:
                return "Linux";
            case PackagePlatform::MacOSX64:
            case PackagePlatform::MacOSARM64:
                return "macOS";
            }
            return "Unknown";
        }

        std::string_view ModuleExtension(PackagePlatform platform)
        {
            switch (platform)
            {
            case PackagePlatform::WindowsX64:
                return ".dll";
            case PackagePlatform::LinuxX64:
                return ".so";
            case PackagePlatform::MacOSX64:
            case PackagePlatform::MacOSARM64:
                return ".dylib";
            }
            return {};
        }

        std::string_view ExecutableExtension(PackagePlatform platform)
        {
            return platform == PackagePlatform::WindowsX64 ? ".exe" : std::string_view{};
        }

        /// UTF-8 text for diagnostic messages only. path::string() goes through the
        /// Windows ANSI code page and throws for a name it cannot spell. Never feed
        /// the result into a packaging decision or the manifest: the placeholder
        /// matches no filter, so a policy check on it fails open.
        std::string DisplayName(const fs::path& path)
        {
            return FileUtils::TryPathToUtf8(path).value_or("<unrepresentable name>");
        }

        std::optional<std::string> TryGenericUtf8(const fs::path& path)
        {
            std::optional<std::string> utf8 = FileUtils::TryPathToUtf8(path);
            if (utf8)
            {
                std::replace(utf8->begin(), utf8->end(), '\\', '/');
            }
            return utf8;
        }

        std::optional<std::string> ReadEnvVar(const char* name)
        {
#ifdef _WIN32
            char* buffer = nullptr;
            size_t len = 0;
            if (_dupenv_s(&buffer, &len, name) != 0 || !buffer)
                return std::nullopt;
            std::string value(buffer);
            std::free(buffer);
            return value;
#else
            const char* raw = std::getenv(name);
            if (!raw)
            {
                return std::nullopt;
            }
            return std::string(raw);
#endif
        }

        int64_t ResolveManifestTimestamp()
        {
            if (const auto raw = ReadEnvVar("SOURCE_DATE_EPOCH"); raw && !raw->empty())
            {
                int64_t parsed = 0;
                const char* begin = raw->data();
                const char* end = begin + raw->size();
                const auto [ptr, ec] = std::from_chars(begin, end, parsed);
                if (ec == std::errc{} && ptr == end && parsed >= 0)
                {
                    return parsed;
                }
            }
            return static_cast<int64_t>(std::chrono::system_clock::to_time_t(std::chrono::system_clock::now()));
        }

        bool IsLegacyBinary(const fs::path& path, PackagePlatform platform, bool debugBuild)
        {
            const std::optional<std::string> extension = FileUtils::TryPathToUtf8(path.extension());
            if (!extension)
            {
                return false;
            }
            const auto moduleExtension = ModuleExtension(platform);
            const auto executableExtension = ExecutableExtension(platform);
            return *extension == moduleExtension || *extension == executableExtension ||
                   (debugBuild && *extension == ".pdb");
        }

        bool IsCountedLegacyBinary(const fs::path& path, PackagePlatform platform)
        {
            const std::optional<std::string> extension = FileUtils::TryPathToUtf8(path.extension());
            return extension &&
                   (*extension == ModuleExtension(platform) || *extension == ExecutableExtension(platform));
        }

        bool DirectoryHasLegacyBinaries(const fs::path& directory, PackagePlatform platform, bool debugBuild)
        {
            std::error_code ec;
            if (!fs::is_directory(directory, ec))
            {
                return false;
            }
            for (const auto& entry : fs::directory_iterator(directory, ec))
            {
                if (entry.is_regular_file(ec) && IsLegacyBinary(entry.path(), platform, debugBuild))
                {
                    return true;
                }
            }
            return false;
        }

        std::optional<fs::path> ResolveLegacyBinarySource(const char* configName, PackagePlatform platform,
                                                          bool debugBuild)
        {
            // Search canonical CMake output directories (build/bin/<Config>, build/bin)
            // ahead of historical flat build/<Config> and build/ layouts.
            const fs::path candidates[] = {
                fs::path("build") / "bin" / configName,
                fs::path("build") / "bin",
                fs::path("build") / configName,
                fs::path("build"),
            };

            for (const auto& candidate : candidates)
            {
                if (DirectoryHasLegacyBinaries(candidate, platform, debugBuild))
                {
                    return candidate;
                }
            }

            std::error_code ec;
            for (const auto& candidate : candidates)
            {
                if (fs::is_directory(candidate, ec))
                {
                    return candidate;
                }
            }
            return std::nullopt;
        }

        struct ScannedFile
        {
            fs::path fullPath;
            std::string relativeUtf8;
            uint64_t sizeBytes = 0;
        };

        bool ScanSortedFiles(const fs::path& root, bool excludeManifest, std::vector<ScannedFile>& outFiles,
                             std::vector<std::string>& errors)
        {
            outFiles.clear();
            std::error_code ec;
            for (const auto& entry : fs::recursive_directory_iterator(root, ec))
            {
                if (!entry.is_regular_file(ec))
                {
                    continue;
                }
                const fs::path relative = fs::relative(entry.path(), root, ec);
                std::optional<std::string> relativeUtf8 = ec ? std::nullopt : TryGenericUtf8(relative);
                if (!relativeUtf8)
                {
                    errors.emplace_back("Package output contains a file whose name is not valid Unicode");
                    ec.clear();
                    continue;
                }
                if (excludeManifest && *relativeUtf8 == "manifest.txt")
                {
                    continue;
                }
                outFiles.push_back(
                    {entry.path(), std::move(*relativeUtf8), static_cast<uint64_t>(entry.file_size(ec))});
            }
            std::sort(outFiles.begin(), outFiles.end(),
                      [](const ScannedFile& a, const ScannedFile& b) { return a.relativeUtf8 < b.relativeUtf8; });
            return errors.empty();
        }

    } // namespace

    bool GamePackager::WriteBuildManifest(const fs::path& outputRoot, const std::string& projectName,
                                          PackagePlatform platform, const char* configName, uint32_t assetCount,
                                          uint32_t dllCount, std::vector<std::string>& errors,
                                          std::vector<std::string>& warnings)
    {
        std::vector<ScannedFile> files;
        if (!ScanSortedFiles(outputRoot, /*excludeManifest=*/true, files, errors))
        {
            return false;
        }

        const fs::path manifestPath = outputRoot / "manifest.txt";
#ifdef _WIN32
        FILE* manifest = _wfopen(manifestPath.c_str(), L"wb");
#else
        FILE* manifest = std::fopen(manifestPath.c_str(), "wb");
#endif
        if (!manifest)
        {
            warnings.emplace_back("Failed to write package manifest");
            return false;
        }

        const int64_t timestamp = ResolveManifestTimestamp();
        const std::string_view platformName = PlatformName(platform);
        std::fprintf(manifest, "# SparkEngine Package Manifest\n");
        std::fprintf(manifest, "# Project: %s\n", projectName.c_str());
        std::fprintf(manifest, "# Platform: %.*s\n", static_cast<int>(platformName.size()), platformName.data());
        std::fprintf(manifest, "# Config: %s\n", configName);
        std::fprintf(manifest, "# Timestamp: %lld\n", static_cast<long long>(timestamp));
        std::fprintf(manifest, "# Assets: %u\n", assetCount);
        std::fprintf(manifest, "# DLLs: %u\n\n", dllCount);
        for (const ScannedFile& file : files)
        {
            std::fprintf(manifest, "%s %llu\n", file.relativeUtf8.c_str(),
                         static_cast<unsigned long long>(file.sizeBytes));
        }
        std::fclose(manifest);
        return true;
    }

    bool GamePackager::CreateZipArchive(const fs::path& sourceDir, const fs::path& zipPath, int compressionLevel,
                                        std::string& errorOut)
    {
#if SPARK_PACKAGER_HAS_MINIZ
        std::vector<ScannedFile> files;
        std::vector<std::string> scanErrors;
        if (!ScanSortedFiles(sourceDir, /*excludeManifest=*/false, files, scanErrors))
        {
            errorOut = scanErrors.empty() ? "Failed to enumerate package files" : scanErrors.front();
            return false;
        }

        mz_zip_archive zip{};
        if (!mz_zip_writer_init_heap(&zip, 0, 0))
        {
            errorOut = "miniz failed to initialize zip writer";
            return false;
        }

        const mz_uint clampedLevel = static_cast<mz_uint>(std::clamp(compressionLevel, 0, 9));
        for (const ScannedFile& file : files)
        {
            std::ifstream in(file.fullPath, std::ios::binary);
            if (!in)
            {
                mz_zip_writer_end(&zip);
                errorOut = "Failed to open '" + file.relativeUtf8 + "' for zip archiving";
                return false;
            }
            std::vector<uint8_t> bytes(static_cast<size_t>(file.sizeBytes));
            if (!bytes.empty())
            {
                in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
                if (!in)
                {
                    mz_zip_writer_end(&zip);
                    errorOut = "Failed to read '" + file.relativeUtf8 + "' for zip archiving";
                    return false;
                }
            }
            const void* dataPtr = bytes.empty() ? static_cast<const void*>("") : static_cast<const void*>(bytes.data());
            if (!mz_zip_writer_add_mem(&zip, file.relativeUtf8.c_str(), dataPtr, bytes.size(), clampedLevel))
            {
                mz_zip_writer_end(&zip);
                errorOut = "miniz failed to add '" + file.relativeUtf8 + "' to zip archive";
                return false;
            }
        }

        void* archiveBuf = nullptr;
        size_t archiveSize = 0;
        if (!mz_zip_writer_finalize_heap_archive(&zip, &archiveBuf, &archiveSize))
        {
            mz_zip_writer_end(&zip);
            errorOut = "miniz failed to finalize zip archive";
            return false;
        }

        std::ofstream out(zipPath, std::ios::binary | std::ios::trunc);
        const bool wrote =
            out.is_open() &&
            out.write(reinterpret_cast<const char*>(archiveBuf), static_cast<std::streamsize>(archiveSize)).good();
        mz_free(archiveBuf);
        mz_zip_writer_end(&zip);

        if (!wrote)
        {
            errorOut = "Failed to write zip archive '" + DisplayName(zipPath) + "'";
            return false;
        }
        return true;
#else
        (void)sourceDir;
        (void)zipPath;
        (void)compressionLevel;
        errorOut = "miniz compression support is not compiled into this build";
        return false;
#endif
    }

    bool GamePackager::CompressAssetsToPak(const fs::path& assetsDir, const fs::path& pakPath, std::string& errorOut)
    {
        std::vector<ScannedFile> files;
        std::vector<std::string> scanErrors;
        if (!ScanSortedFiles(assetsDir, /*excludeManifest=*/false, files, scanErrors))
        {
            errorOut = scanErrors.empty() ? "Failed to enumerate staged assets" : scanErrors.front();
            return false;
        }

        Spark::SparkPakWriter writer;
        for (const ScannedFile& file : files)
        {
            std::ifstream in(file.fullPath, std::ios::binary);
            if (!in)
            {
                errorOut = "Failed to open staged asset '" + file.relativeUtf8 + "' for compression";
                return false;
            }
            std::vector<uint8_t> bytes(static_cast<size_t>(file.sizeBytes));
            if (!bytes.empty())
            {
                in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
                if (!in)
                {
                    errorOut = "Failed to read staged asset '" + file.relativeUtf8 + "' for compression";
                    return false;
                }
            }
            writer.AddFile(file.relativeUtf8, bytes, /*compress=*/true);
        }

        const std::optional<std::string> pakPathUtf8 = FileUtils::TryPathToUtf8(pakPath);
        if (!pakPathUtf8)
        {
            errorOut = "Asset archive path is not valid Unicode";
            return false;
        }
        if (!writer.Finalize(*pakPathUtf8))
        {
            errorOut = "Failed to write compressed SparkPak archive '" + *pakPathUtf8 + "'";
            return false;
        }
        return true;
    }

    LegacyPackageResult GamePackager::PackageLegacy(const LegacyPackageConfig& config)
    {
        LegacyPackageResult result;
        const auto publish = [this](const LegacyPackageResult& legacy, bool countPackage)
        {
            m_lastResult = {};
            m_lastResult.success = legacy.success;
            m_lastResult.outputPath = legacy.outputPath;
            m_lastResult.filesCopied = legacy.filesCopied;
            m_lastResult.totalSizeBytes = static_cast<uint64_t>(legacy.totalSizeMB * 1024.0 * 1024.0);
            m_lastResult.warnings = legacy.warnings;
            if (!legacy.errors.empty())
            {
                m_lastResult.errorMessage = legacy.errors.front();
            }
            if (countPackage)
            {
                ++m_packageCount;
            }
            return legacy;
        };
        if (!m_initialized)
        {
            result.errors.emplace_back("GamePackager has not been initialized");
            return publish(result, false);
        }

        if (config.outputDirectory.empty())
        {
            result.errors.emplace_back("Output directory must not be empty");
        }
        if (config.projectName.empty())
        {
            result.errors.emplace_back("Project name must not be empty");
        }
        if (config.projectName.find_first_of("/\\:*?\"<>|") != std::string::npos)
        {
            result.errors.emplace_back("Project name contains invalid filesystem characters");
        }
        if (!result.errors.empty())
        {
            return publish(result, false);
        }

        const auto configName = config.debugBuild ? "Debug" : "Release";
        const fs::path outputRoot =
            fs::absolute(FileUtils::PathFromUtf8(config.outputDirectory) /
                         FileUtils::PathFromUtf8(
                             std::format("{}_{}_{}", config.projectName, PlatformName(config.platform), configName)));
        const fs::path binDestination = outputRoot / "Bin";
        const fs::path assetsDestination = outputRoot / "Assets";
        const fs::path configDestination = outputRoot / "Config";

        std::error_code ec;
        fs::create_directories(binDestination, ec);
        if (ec)
        {
            result.errors.push_back(std::format("Failed to create output directory: {}", ec.message()));
            return publish(result, false);
        }
        fs::create_directories(assetsDestination, ec);
        fs::create_directories(configDestination, ec);

        // Search canonical build/bin/<Config> and build/bin ahead of legacy build/<Config> and build/.
        const std::optional<fs::path> resolvedBinSource =
            ResolveLegacyBinarySource(configName, config.platform, config.debugBuild);
        if (!resolvedBinSource)
        {
            result.errors.push_back(std::format(
                "Binary source directory 'build/bin/{}' (or legacy 'build/{}') not found", configName, configName));
            return publish(result, false);
        }
        const fs::path& binSource = *resolvedBinSource;

        const fs::path assetsSource = "Assets";
        if (!fs::is_directory(assetsSource, ec))
        {
            result.warnings.emplace_back("Assets directory not found; skipping asset cooking");
        }
        else
        {
            for (const auto& entry : fs::recursive_directory_iterator(assetsSource, ec))
            {
                if (!entry.is_regular_file(ec))
                {
                    continue;
                }
                const fs::path relativePath = fs::relative(entry.path(), assetsSource, ec);
                if (ec || relativePath.empty())
                {
                    result.errors.push_back(std::format("Failed to resolve asset path: {}", ec.message()));
                    ec.clear();
                    continue;
                }
                const std::optional<std::string> relativeUtf8 = TryGenericUtf8(relativePath);
                if (!relativeUtf8)
                {
                    result.errors.emplace_back("Asset name is not valid Unicode; refusing to package it unfiltered");
                    continue;
                }
                const std::string& relative = *relativeUtf8;
                if (!config.includeEditor && IsEditorRelativePath(relative))
                {
                    continue;
                }

                const fs::path destination = assetsDestination / relativePath;
                fs::create_directories(destination.parent_path(), ec);
                ec.clear();
                fs::copy_file(entry.path(), destination, fs::copy_options::overwrite_existing, ec);
                if (ec)
                {
                    result.errors.push_back(std::format("Failed to copy asset '{}': {}", relative, ec.message()));
                    ec.clear();
                }
                else
                {
                    ++result.assetCount;
                    ++result.filesCopied;
                }
            }
        }

        // Preserve the historical Core ordering: assets are staged before binary
        // validation, so a binary copy failure still reports the assets copied.
        const std::string_view moduleExt = ModuleExtension(config.platform);
        const std::string_view exeExt = ExecutableExtension(config.platform);
        for (const auto& entry : fs::directory_iterator(binSource, ec))
        {
            if (!entry.is_regular_file(ec) || !IsLegacyBinary(entry.path(), config.platform, config.debugBuild))
            {
                continue;
            }

            const std::optional<std::string> filenameUtf8 = FileUtils::TryPathToUtf8(entry.path().filename());
            if (!filenameUtf8)
            {
                result.errors.emplace_back("Binary name is not valid Unicode; refusing to package it unfiltered");
                continue;
            }
            const std::string& filename = *filenameUtf8;
            if (!config.includeEditor && IsEditorName(filename))
            {
                continue;
            }

            const fs::path destBinary = binDestination / entry.path().filename();
            fs::copy_file(entry.path(), destBinary, fs::copy_options::overwrite_existing, ec);
            if (ec)
            {
                result.errors.push_back(std::format("Failed to copy binary '{}': {}", filename, ec.message()));
                ec.clear();
                continue;
            }

            const std::optional<std::string> extUtf8 = FileUtils::TryPathToUtf8(entry.path().extension());
            if (extUtf8 &&
                (*extUtf8 == exeExt || (config.platform != PackagePlatform::WindowsX64 && *extUtf8 == moduleExt)))
            {
                ApplyExecutablePermissions(destBinary, "Bin/" + filename, result.warnings);
            }

            if (IsCountedLegacyBinary(entry.path(), config.platform))
            {
                ++result.dllCount;
            }
            ++result.filesCopied;

            // Copy companion <Module>.sparkabi sidecar alongside module libraries.
            if (extUtf8 && *extUtf8 == moduleExt)
            {
                fs::path sidecar = entry.path();
                sidecar += ".sparkabi";
                if (fs::is_regular_file(sidecar, ec))
                {
                    const fs::path sidecarDest = binDestination / sidecar.filename();
                    fs::copy_file(sidecar, sidecarDest, fs::copy_options::overwrite_existing, ec);
                    if (ec)
                    {
                        result.errors.push_back(std::format("Failed to copy sidecar '{}': {}",
                                                            DisplayName(sidecar.filename()), ec.message()));
                        ec.clear();
                    }
                    else
                    {
                        ++result.filesCopied;
                    }
                }
                ec.clear();
            }
        }

        if (!result.errors.empty())
        {
            result.outputPath.clear();
            result.totalSizeMB = 0.0f;
            result.success = false;
            return publish(result, false);
        }

        // Fail closed if the binary directory contained zero runtime executables or game modules.
        if (result.dllCount == 0)
        {
            result.errors.push_back(
                std::format("No runtime executable or module binaries found in '{}'", DisplayName(binSource)));
            result.outputPath.clear();
            result.totalSizeMB = 0.0f;
            result.success = false;
            return publish(result, false);
        }

        if (config.stripDebugSymbols && !config.debugBuild)
        {
            for (const auto& entry : fs::directory_iterator(binDestination, ec))
            {
                if (!entry.is_regular_file(ec) || entry.path().extension() != ".pdb")
                {
                    continue;
                }
                fs::remove(entry.path(), ec);
                if (ec)
                {
                    result.warnings.push_back(
                        std::format("Could not remove debug file '{}'", DisplayName(entry.path().filename())));
                    ec.clear();
                }
            }
        }

        const std::optional<std::string> outputRootUtf8 = FileUtils::TryPathToUtf8(outputRoot);
        if (!outputRootUtf8)
        {
            result.errors.emplace_back("Output directory name is not valid Unicode");
        }

        WriteBuildManifest(outputRoot, config.projectName, config.platform, configName, result.assetCount,
                           result.dllCount, result.errors, result.warnings);
        if (!result.errors.empty())
        {
            result.outputPath.clear();
            result.totalSizeMB = 0.0f;
            result.success = false;
            return publish(result, false);
        }

        if (config.compressAssets)
        {
            if (!fs::is_directory(assetsDestination, ec) || fs::is_empty(assetsDestination, ec))
            {
                result.warnings.emplace_back("No assets to compress");
            }
            else
            {
                uint32_t fileCount = 0;
                for (const auto& entry : fs::recursive_directory_iterator(assetsDestination, ec))
                {
                    if (entry.is_regular_file(ec))
                    {
                        ++fileCount;
                    }
                }
                if (fileCount == 0)
                {
                    result.warnings.emplace_back("Assets directory is empty; nothing to compress");
                }
                else
                {
                    fs::path pakPath = outputRoot;
                    pakPath += ".assets.spk";
                    std::string pakError;
                    if (!CompressAssetsToPak(assetsDestination, pakPath, pakError))
                    {
                        result.errors.push_back(pakError);
                        result.outputPath.clear();
                        result.totalSizeMB = 0.0f;
                        result.success = false;
                        return publish(result, false);
                    }
                }
            }
        }

        uint64_t totalBytes = 0;
        for (const auto& entry : fs::recursive_directory_iterator(outputRoot, ec))
        {
            if (entry.is_regular_file(ec))
            {
                totalBytes += entry.file_size(ec);
            }
        }
        result.outputPath = outputRootUtf8.value_or(std::string{});
        result.totalSizeMB = static_cast<float>(totalBytes) / (1024.0f * 1024.0f);
        result.success = result.errors.empty();
        return publish(result, result.success);
    }

} // namespace Spark::Build
