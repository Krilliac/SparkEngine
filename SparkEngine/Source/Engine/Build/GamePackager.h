/**
 * @file GamePackager.h
 * @brief Standalone game packaging system for distributable builds
 * @author Spark Engine Team
 * @date 2026
 *
 * Produces a self-contained redistributable directory from a built game.
 * Collects the executable, game module DLLs, .sparkabi sidecars, runtime
 * libraries, cooked assets, and configuration files into an output folder,
 * writes a deterministic sorted manifest (honoring SOURCE_DATE_EPOCH), and
 * optionally creates a compressed .zip / .spk archive.
 *
 * ## Usage
 * @code
 *   auto& packager = Spark::Build::GamePackager::GetInstance();
 *   packager.Initialize();
 *
 *   PackageConfig config;
 *   config.projectName = "MyGame";
 *   config.executablePath = "build/bin/Release/SparkEngine.exe";
 *   config.outputDirectory = "Package/MyGame";
 *   config.moduleDirectory = "build/bin/Release";
 *   config.assetDirectory = "Assets";
 *   config.createZip = true;
 *
 *   auto result = packager.Package(config);
 *   if (result.success)
 *       // result.outputPath contains the final package path
 * @endcode
 */

#pragma once

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <unordered_set>
#include <vector>

#include "Utils/FileUtils.h"
#include "Utils/LogMacros.h"

namespace Spark::Build
{

    /** @brief Target platform for the package */
    enum class PackagePlatform
    {
        WindowsX64, ///< Windows 64-bit
        LinuxX64,   ///< Linux 64-bit
        MacOSX64,   ///< macOS Intel
        MacOSARM64  ///< macOS Apple Silicon
    };

    /** @brief Configuration for a packaging operation */
    struct PackageConfig
    {
        std::string projectName = "SparkGame";   ///< Project/game name
        std::string executablePath;              ///< Path to the built executable
        std::string outputDirectory = "Package"; ///< Output directory for the package
        std::string moduleDirectory;             ///< Directory containing game module DLLs
        std::string assetDirectory = "Assets";   ///< Directory containing game assets
        std::string dataDirectory = "Data";      ///< Directory containing cooked data (.spk files)

        PackagePlatform platform = PackagePlatform::WindowsX64; ///< Target platform

        bool includeDebugSymbols = false; ///< Include PDB/DWARF files
        bool includeEditor = false;       ///< Include editor components
        bool includeDevConsole = false;   ///< Include developer console
        bool createZip = false;           ///< Create a .zip archive of the output
        int compressionLevel = 6;         ///< Zip compression level (1-9)

        std::vector<std::string> extraFiles;      ///< Additional files to include
        std::vector<std::string> excludePatterns; ///< Glob patterns to exclude
        std::vector<std::string> requiredModules; ///< Specific game modules to include (empty = all)
    };

    /** @brief A single file entry in the package manifest */
    struct ManifestEntry
    {
        std::string sourcePath;    ///< Source path (UTF-8; reopened through FileUtils::PathFromUtf8)
        std::string relativePath;  ///< Path within the package (UTF-8, forward slashes)
        uint64_t sizeBytes = 0;    ///< File size
        bool isExecutable = false; ///< Whether to set executable bit (Linux/macOS)
    };

    /** @brief Result of a packaging operation */
    struct PackageResult
    {
        bool success = false;              ///< Whether packaging succeeded
        std::string outputPath;            ///< Output directory (UTF-8; open via FileUtils::PathFromUtf8)
        uint32_t filesCopied = 0;          ///< Number of files in the package
        uint64_t totalSizeBytes = 0;       ///< Total package size
        double durationSeconds = 0.0;      ///< Time taken for the operation
        std::string errorMessage;          ///< Error description on failure
        std::vector<std::string> warnings; ///< Non-fatal warnings
    };

    /** @brief Compatibility request for the historical Core packaging surface. */
    struct LegacyPackageConfig
    {
        std::string outputDirectory = "Build/Package";
        std::string projectName = "SparkGame";
        PackagePlatform platform = PackagePlatform::WindowsX64;
        bool debugBuild = false;
        bool stripDebugSymbols = true;
        bool compressAssets = true;
        bool includeEditor = false;
    };

    /** @brief Compatibility result retaining the historical Core fields. */
    struct LegacyPackageResult
    {
        bool success = false;
        std::string outputPath; ///< Absolute output directory (UTF-8; open via FileUtils::PathFromUtf8)
        float totalSizeMB = 0.0f;
        std::vector<std::string> errors;
        std::vector<std::string> warnings;
        uint32_t assetCount = 0;
        uint32_t dllCount = 0;
        uint32_t filesCopied = 0; ///< Payload files copied; excludes generated manifest metadata.
    };

    /**
     * @brief Standalone game packaging system
     *
     * Collects all files needed for a distributable game build into a single
     * directory, optionally creating a .zip archive. Handles platform-specific
     * file extensions, executable permissions, .sparkabi sidecars, SparkRuntime.dll,
     * deterministic manifest generation, and dependency collection.
     *
     * Thread safety: Not thread-safe. Call from main thread only.
     */
    class GamePackager
    {
      public:
        static GamePackager& GetInstance()
        {
            static GamePackager instance;
            return instance;
        }

        /** @brief Initialize the packaging system. [game thread, non-thread-safe] */
        void Initialize()
        {
            m_initialized = true;
            m_lastResult = {};
            m_packageCount = 0;
            SPARK_LOG_INFO(Spark::LogCategory::Core, "GamePackager initialized");
        }

        /** @brief Shut down. [game thread, non-thread-safe] */
        void Shutdown() { m_initialized = false; }

        /**
         * @brief Package a game build into a distributable directory
         * @param config Packaging configuration
         * @return Result of the packaging operation
         * [game thread, non-thread-safe]
         */
        PackageResult Package(const PackageConfig& config)
        {
            if (!m_initialized)
            {
                SPARK_LOG_ERROR(Spark::LogCategory::Core, "GamePackager: Package called but not initialized");
                return {false, "", 0, 0, 0.0, "GamePackager not initialized", {}};
            }

            auto startTime = std::chrono::steady_clock::now();
            PackageResult result;
            SPARK_LOG_INFO(Spark::LogCategory::Core, "GamePackager: Packaging '%s'...", config.projectName.c_str());

            // Validate config
            if (config.projectName.empty())
            {
                result.errorMessage = "Project name is empty";
                SPARK_LOG_ERROR(Spark::LogCategory::Core, "GamePackager: %s", result.errorMessage.c_str());
                m_lastResult = result;
                return result;
            }
            if (config.projectName.find_first_of("/\\") != std::string::npos || config.projectName == "." ||
                config.projectName == "..")
            {
                result.errorMessage = "Project name must be a single safe path component";
                SPARK_LOG_ERROR(Spark::LogCategory::Core, "GamePackager: %s", result.errorMessage.c_str());
                m_lastResult = result;
                return result;
            }

            // Build the manifest
            std::vector<ManifestEntry> manifest;

            // 1. Collect executable (+ SparkRuntime.dll + optional SparkConsole)
            if (!CollectExecutable(config, manifest, result))
            {
                m_lastResult = result;
                return result;
            }

            // 2. Collect game module binaries and .sparkabi sidecars (fail-closed if requested/missing)
            if (!CollectModules(config, manifest, result))
            {
                m_lastResult = result;
                return result;
            }

            // 3. Collect assets
            CollectAssets(config, manifest, result);

            // 4. Collect data directory (.spk archives)
            CollectDataFiles(config, manifest, result);

            // 5. Collect extra files
            for (const auto& extra : config.extraFiles)
            {
                std::error_code ec;
                const std::filesystem::path extraPath = FileUtils::PathFromUtf8(extra);
                if (std::filesystem::exists(extraPath, ec))
                {
                    const std::string filename = FileUtils::GetFilename(extra);
                    if (!config.includeEditor && IsEditorName(filename))
                    {
                        continue;
                    }
                    if (!config.includeDevConsole && IsDevConsoleName(filename))
                    {
                        continue;
                    }

                    ManifestEntry entry;
                    entry.sourcePath = extra;
                    entry.relativePath = NormalizeRelativePath(filename);
                    entry.sizeBytes = std::filesystem::file_size(extraPath, ec);
                    manifest.push_back(std::move(entry));
                }
                else
                {
                    result.warnings.push_back("Extra file not found: " + extra);
                }
            }

            // 6. Filter excludes and sort lexicographically for deterministic staging/manifests
            if (!config.excludePatterns.empty())
            {
                FilterExcludes(manifest, config.excludePatterns);
            }
            for (auto& entry : manifest)
            {
                entry.relativePath = NormalizeRelativePath(entry.relativePath);
            }
            std::sort(manifest.begin(), manifest.end(),
                      [](const ManifestEntry& a, const ManifestEntry& b) { return a.relativePath < b.relativePath; });

            // 7. Create output directory
            std::filesystem::path outDir = FileUtils::PathFromUtf8(config.outputDirectory);
            outDir /= FileUtils::PathFromUtf8(config.projectName);
            std::error_code ec;
            std::filesystem::create_directories(outDir, ec);
            if (ec)
            {
                result.errorMessage = "Failed to create output directory: " + ec.message();
                SPARK_LOG_ERROR(Spark::LogCategory::Core, "GamePackager: %s", result.errorMessage.c_str());
                m_lastResult = result;
                return result;
            }

            // 8. Copy files. Every collected file is part of the package, so any
            // copy failure makes the package incomplete: collect all of them and
            // fail rather than publishing a partial directory as a success.
            std::vector<std::string> copyFailures;
            for (const auto& entry : manifest)
            {
                std::filesystem::path destPath = outDir / FileUtils::PathFromUtf8(entry.relativePath);
                std::filesystem::create_directories(destPath.parent_path(), ec);
                ec.clear();

                std::filesystem::copy_file(FileUtils::PathFromUtf8(entry.sourcePath), destPath,
                                           std::filesystem::copy_options::overwrite_existing, ec);
                if (ec)
                {
                    copyFailures.push_back(entry.sourcePath + " (" + ec.message() + ")");
                    ec.clear();
                    continue;
                }

                if (entry.isExecutable)
                {
                    ApplyExecutablePermissions(destPath, entry.relativePath, result.warnings);
                }

                result.filesCopied++;
                result.totalSizeBytes += entry.sizeBytes;
            }

            auto endTime = std::chrono::steady_clock::now();
            result.durationSeconds = std::chrono::duration<double>(endTime - startTime).count();

            if (!copyFailures.empty())
            {
                result.errorMessage = "Failed to copy " + std::to_string(copyFailures.size()) + " file(s): ";
                for (size_t i = 0; i < copyFailures.size(); ++i)
                {
                    if (i > 0)
                    {
                        result.errorMessage += "; ";
                    }
                    result.errorMessage += copyFailures[i];
                }
                SPARK_LOG_ERROR(Spark::LogCategory::Core, "GamePackager: %s", result.errorMessage.c_str());
                result.success = false;
                m_lastResult = result;
                return result;
            }

            // 9. Write deterministic sorted build manifest (excluded from filesCopied).
            uint32_t assetCount = 0;
            uint32_t binaryCount = 0;
            for (const auto& entry : manifest)
            {
                if (entry.relativePath.starts_with("Assets/"))
                {
                    ++assetCount;
                }
                else if (entry.isExecutable || entry.relativePath.starts_with("Modules/"))
                {
                    ++binaryCount;
                }
            }
            std::vector<std::string> manifestErrors;
            WriteBuildManifest(outDir, config.projectName, config.platform,
                               config.includeDebugSymbols ? "Debug" : "Release", assetCount, binaryCount,
                               manifestErrors, result.warnings);
            if (!manifestErrors.empty())
            {
                result.errorMessage = manifestErrors.front();
                result.success = false;
                m_lastResult = result;
                return result;
            }

            // 10. Optional compressed .zip archive (sibling to output directory)
            if (config.createZip)
            {
                std::filesystem::path zipPath = outDir;
                zipPath += ".zip";
                std::string zipError;
                if (!CreateZipArchive(outDir, zipPath, config.compressionLevel, zipError))
                {
                    result.errorMessage = "Failed to create zip archive: " + zipError;
                    SPARK_LOG_ERROR(Spark::LogCategory::Core, "GamePackager: %s", result.errorMessage.c_str());
                    result.success = false;
                    m_lastResult = result;
                    return result;
                }
            }

            result.outputPath = FileUtils::TryPathToUtf8(outDir).value_or(config.outputDirectory);
            result.success = (result.filesCopied > 0) && result.errorMessage.empty();

            SPARK_LOG_INFO(Spark::LogCategory::Core, "GamePackager: Packaging complete (%u files, %llu bytes, %.2fs)",
                           result.filesCopied, static_cast<unsigned long long>(result.totalSizeBytes),
                           result.durationSeconds);
            m_lastResult = result;
            m_packageCount++;
            return result;
        }

        /**
         * @brief Package the legacy build-tree layout through this canonical owner.
         * [game thread] This compatibility operation is not thread-safe.
         */
        LegacyPackageResult PackageLegacy(const LegacyPackageConfig& config);

        /** @brief Validate a config without actually packaging. [game thread, non-thread-safe] */
        std::vector<std::string> ValidateConfig(const PackageConfig& config) const
        {
            std::vector<std::string> errors;
            std::error_code ec;

            if (config.projectName.empty())
            {
                errors.push_back("Project name is empty");
            }
            else if (config.projectName.find_first_of("/\\") != std::string::npos || config.projectName == "." ||
                     config.projectName == "..")
            {
                errors.push_back("Project name must be a single safe path component");
            }
            if (config.executablePath.empty())
            {
                errors.push_back("Executable path is empty");
            }
            else if (!std::filesystem::exists(FileUtils::PathFromUtf8(config.executablePath), ec))
            {
                errors.push_back("Executable not found: " + config.executablePath);
            }
            if (!config.moduleDirectory.empty() &&
                !std::filesystem::exists(FileUtils::PathFromUtf8(config.moduleDirectory), ec))
            {
                errors.push_back("Module directory not found: " + config.moduleDirectory);
            }
            if (!config.assetDirectory.empty() &&
                !std::filesystem::exists(FileUtils::PathFromUtf8(config.assetDirectory), ec))
            {
                errors.push_back("Asset directory not found: " + config.assetDirectory);
            }

            return errors;
        }

        /** @brief Get the result of the last packaging operation. [game thread, non-thread-safe] */
        const PackageResult& GetLastResult() const { return m_lastResult; }

        /** @brief Get total number of packages created. [game thread, non-thread-safe] */
        uint32_t GetPackageCount() const { return m_packageCount; }

        /** @brief Get the platform-specific DLL extension. [any thread, pure] */
        static std::string GetModuleExtension(PackagePlatform platform)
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
            return ".dll";
        }

        /** @brief Get the platform-specific executable extension. [any thread, pure] */
        static std::string GetExecutableExtension(PackagePlatform platform)
        {
            switch (platform)
            {
            case PackagePlatform::WindowsX64:
                return ".exe";
            default:
                return "";
            }
        }

        /** @brief Get console-friendly status string. [game thread, non-thread-safe] */
        std::string Console_GetStatus() const
        {
            if (!m_initialized)
            {
                return "[GamePackager] Not initialized";
            }

            std::string status = "[GamePackager] Packages built: " + std::to_string(m_packageCount);
            if (m_lastResult.success)
            {
                status += " | Last: " + m_lastResult.outputPath;
                status += " (" + std::to_string(m_lastResult.filesCopied) + " files, ";
                status += FormatSize(m_lastResult.totalSizeBytes) + ")";
            }
            return status;
        }

      private:
        GamePackager() = default;

        static bool IsEditorName(const std::string& name) { return name.find("Editor") != std::string::npos; }

        static bool IsDevConsoleName(const std::string& name)
        {
            return name == "SparkConsole" || name == "SparkConsole.exe" || name.starts_with("SparkConsole.");
        }

        static bool IsEditorRelativePath(const std::string& normalizedRelative)
        {
            return normalizedRelative == "Editor" || normalizedRelative.starts_with("Editor/") ||
                   normalizedRelative.find("/Editor/") != std::string::npos;
        }

        static std::string NormalizeRelativePath(std::string path)
        {
            std::replace(path.begin(), path.end(), '\\', '/');
            return path;
        }

        static void ApplyExecutablePermissions(const std::filesystem::path& destPath, const std::string& displayRel,
                                               std::vector<std::string>& warnings)
        {
#ifndef _WIN32
            std::error_code permEc;
            std::filesystem::permissions(destPath,
                                         std::filesystem::perms::owner_all | std::filesystem::perms::group_read |
                                             std::filesystem::perms::group_exec | std::filesystem::perms::others_read |
                                             std::filesystem::perms::others_exec,
                                         std::filesystem::perm_options::replace, permEc);
            if (permEc)
            {
                warnings.push_back("Failed to set executable permissions on '" + displayRel + "': " + permEc.message());
            }
#else
            (void)destPath;
            (void)displayRel;
            (void)warnings;
#endif
        }

        static bool WriteBuildManifest(const std::filesystem::path& outputRoot, const std::string& projectName,
                                       PackagePlatform platform, const char* configName, uint32_t assetCount,
                                       uint32_t dllCount, std::vector<std::string>& errors,
                                       std::vector<std::string>& warnings);

        static bool CreateZipArchive(const std::filesystem::path& sourceDir, const std::filesystem::path& zipPath,
                                     int compressionLevel, std::string& errorOut);

        static bool CompressAssetsToPak(const std::filesystem::path& assetsDir, const std::filesystem::path& pakPath,
                                        std::string& errorOut);

        bool CollectExecutable(const PackageConfig& config, std::vector<ManifestEntry>& manifest,
                               PackageResult& result) const
        {
            std::error_code ec;
            const std::filesystem::path executable = FileUtils::PathFromUtf8(config.executablePath);
            if (config.executablePath.empty() || !std::filesystem::is_regular_file(executable, ec))
            {
                result.errorMessage = "Executable not found: " + config.executablePath;
                SPARK_LOG_ERROR(Spark::LogCategory::Core, "GamePackager: %s", result.errorMessage.c_str());
                return false;
            }

            SPARK_LOG_INFO(Spark::LogCategory::Core, "GamePackager: Collecting executable '%s'",
                           config.executablePath.c_str());
            const std::string exeFilename = FileUtils::GetFilename(config.executablePath);
            ManifestEntry entry;
            entry.sourcePath = config.executablePath;
            entry.relativePath = exeFilename;
            entry.sizeBytes = std::filesystem::file_size(executable, ec);
            entry.isExecutable = true;
            manifest.push_back(std::move(entry));

            const std::filesystem::path exeDir = executable.parent_path();

            // Stage SparkRuntime.dll alongside the Windows executable when present.
            if (config.platform == PackagePlatform::WindowsX64 && exeFilename != "SparkRuntime.dll")
            {
                const std::filesystem::path runtimeDll = exeDir / "SparkRuntime.dll";
                if (std::filesystem::is_regular_file(runtimeDll, ec))
                {
                    if (const auto runtimeUtf8 = ToManifestPath(runtimeDll, result))
                    {
                        ManifestEntry runtimeEntry;
                        runtimeEntry.sourcePath = *runtimeUtf8;
                        runtimeEntry.relativePath = "SparkRuntime.dll";
                        runtimeEntry.sizeBytes = std::filesystem::file_size(runtimeDll, ec);
                        manifest.push_back(std::move(runtimeEntry));
                    }
                }
                ec.clear();
            }

            // Stage developer console binary when explicitly requested.
            if (config.includeDevConsole)
            {
                const std::string consoleName = "SparkConsole" + GetExecutableExtension(config.platform);
                if (exeFilename != consoleName)
                {
                    const std::filesystem::path consolePath = exeDir / FileUtils::PathFromUtf8(consoleName);
                    if (std::filesystem::is_regular_file(consolePath, ec))
                    {
                        if (const auto consoleUtf8 = ToManifestPath(consolePath, result))
                        {
                            ManifestEntry consoleEntry;
                            consoleEntry.sourcePath = *consoleUtf8;
                            consoleEntry.relativePath = consoleName;
                            consoleEntry.sizeBytes = std::filesystem::file_size(consolePath, ec);
                            consoleEntry.isExecutable = true;
                            manifest.push_back(std::move(consoleEntry));
                        }
                    }
                    ec.clear();
                }
            }

            // Collect debug symbols if requested
            if (config.includeDebugSymbols)
            {
                const std::string pdbPath = FileUtils::ChangeExtension(config.executablePath, ".pdb");
                if (std::filesystem::exists(FileUtils::PathFromUtf8(pdbPath), ec))
                {
                    ManifestEntry pdb;
                    pdb.sourcePath = pdbPath;
                    pdb.relativePath = FileUtils::GetFilename(pdbPath);
                    pdb.sizeBytes = std::filesystem::file_size(FileUtils::PathFromUtf8(pdbPath), ec);
                    manifest.push_back(std::move(pdb));
                }
            }

            return true;
        }

        bool CollectModules(const PackageConfig& config, std::vector<ManifestEntry>& manifest,
                            PackageResult& result) const
        {
            if (config.moduleDirectory.empty())
            {
                if (!config.requiredModules.empty())
                {
                    result.errorMessage = "Required modules specified without a moduleDirectory";
                    SPARK_LOG_ERROR(Spark::LogCategory::Core, "GamePackager: %s", result.errorMessage.c_str());
                    return false;
                }
                return true;
            }

            std::error_code ec;
            const std::filesystem::path moduleDirectory = FileUtils::PathFromUtf8(config.moduleDirectory);
            if (!std::filesystem::is_directory(moduleDirectory, ec))
            {
                result.errorMessage = "Module directory not found: " + config.moduleDirectory;
                SPARK_LOG_ERROR(Spark::LogCategory::Core, "GamePackager: %s", result.errorMessage.c_str());
                return false;
            }

            const std::string ext = GetModuleExtension(config.platform);
            const std::unordered_set<std::string> required(config.requiredModules.begin(),
                                                           config.requiredModules.end());
            std::unordered_set<std::string> foundModules;
            uint32_t moduleCount = 0;

            for (const auto& entry : std::filesystem::directory_iterator(moduleDirectory, ec))
            {
                if (!entry.is_regular_file(ec))
                {
                    continue;
                }
                if (entry.path().extension() != ext)
                {
                    continue;
                }

                const std::optional<std::string> sourcePath = ToManifestPath(entry.path(), result);
                const std::optional<std::string> stem = FileUtils::TryPathToUtf8(entry.path().stem());
                const std::optional<std::string> filename = FileUtils::TryPathToUtf8(entry.path().filename());
                if (!sourcePath || !stem || !filename)
                {
                    continue;
                }

                // Never stage SparkRuntime.dll inside Modules/; it lives beside the executable.
                if (*filename == "SparkRuntime.dll")
                {
                    continue;
                }
                if (!config.includeEditor && IsEditorName(*filename))
                {
                    continue;
                }
                if (!config.includeDevConsole && IsDevConsoleName(*filename))
                {
                    continue;
                }

                std::string normalizedStem = *stem;
                if (config.platform != PackagePlatform::WindowsX64 && normalizedStem.size() > 3 &&
                    normalizedStem.starts_with("lib"))
                {
                    normalizedStem.erase(0, 3);
                }

                if (!required.empty() && required.find(*stem) == required.end() &&
                    required.find(normalizedStem) == required.end())
                {
                    continue;
                }

                ManifestEntry me;
                me.sourcePath = *sourcePath;
                me.relativePath = "Modules/" + *filename;
                me.sizeBytes = std::filesystem::file_size(entry.path(), ec);
                me.isExecutable = (config.platform != PackagePlatform::WindowsX64);
                manifest.push_back(std::move(me));
                ++moduleCount;
                foundModules.insert(*stem);
                foundModules.insert(normalizedStem);

                // Stage companion <Module>.sparkabi sidecar alongside the module binary.
                std::filesystem::path sidecar = entry.path();
                sidecar += ".sparkabi";
                if (std::filesystem::is_regular_file(sidecar, ec))
                {
                    if (const auto sidecarSource = ToManifestPath(sidecar, result))
                    {
                        ManifestEntry sidecarEntry;
                        sidecarEntry.sourcePath = *sidecarSource;
                        sidecarEntry.relativePath = "Modules/" + *filename + ".sparkabi";
                        sidecarEntry.sizeBytes = std::filesystem::file_size(sidecar, ec);
                        manifest.push_back(std::move(sidecarEntry));
                    }
                }
                ec.clear();
            }

            for (const auto& req : config.requiredModules)
            {
                if (foundModules.find(req) == foundModules.end())
                {
                    result.errorMessage = "Required game module not found: " + req;
                    SPARK_LOG_ERROR(Spark::LogCategory::Core, "GamePackager: %s", result.errorMessage.c_str());
                    return false;
                }
            }

            if (moduleCount == 0)
            {
                result.errorMessage = "No game module binaries found in: " + config.moduleDirectory;
                SPARK_LOG_ERROR(Spark::LogCategory::Core, "GamePackager: %s", result.errorMessage.c_str());
                return false;
            }

            return true;
        }

        void CollectAssets(const PackageConfig& config, std::vector<ManifestEntry>& manifest,
                           PackageResult& result) const
        {
            CollectDirectory(config.assetDirectory, "Assets", config.includeEditor, manifest, result);
        }

        void CollectDataFiles(const PackageConfig& config, std::vector<ManifestEntry>& manifest,
                              PackageResult& result) const
        {
            CollectDirectory(config.dataDirectory, "Data", config.includeEditor, manifest, result);
        }

        void CollectDirectory(const std::string& sourceDir, const std::string& destPrefix, bool includeEditor,
                              std::vector<ManifestEntry>& manifest, PackageResult& result) const
        {
            if (sourceDir.empty())
            {
                return;
            }

            std::error_code ec;
            const std::filesystem::path sourceRoot = FileUtils::PathFromUtf8(sourceDir);
            if (!std::filesystem::exists(sourceRoot, ec))
            {
                result.warnings.push_back("Directory not found: " + sourceDir);
                return;
            }

            for (const auto& entry : std::filesystem::recursive_directory_iterator(sourceRoot, ec))
            {
                if (!entry.is_regular_file(ec))
                {
                    continue;
                }

                auto relPath = std::filesystem::relative(entry.path(), sourceRoot, ec);
                const std::optional<std::string> sourcePath = ToManifestPath(entry.path(), result);
                const std::optional<std::string> relative = FileUtils::TryPathToUtf8(relPath);
                if (!sourcePath || !relative)
                {
                    continue;
                }

                const std::string normalizedRel = NormalizeRelativePath(*relative);
                if (!includeEditor && IsEditorRelativePath(normalizedRel))
                {
                    continue;
                }

                ManifestEntry me;
                me.sourcePath = *sourcePath;
                me.relativePath = std::string(destPrefix).append("/").append(normalizedRel);
                me.sizeBytes = std::filesystem::file_size(entry.path(), ec);
                manifest.push_back(std::move(me));
            }
        }

        /// UTF-8 manifest spelling of a scanned file. Only a Windows name that is not
        /// well-formed UTF-16 has none; it is reported, since the package will lack it.
        static std::optional<std::string> ToManifestPath(const std::filesystem::path& path, PackageResult& result)
        {
            std::optional<std::string> utf8 = FileUtils::TryPathToUtf8(path);
            if (!utf8)
            {
                result.warnings.emplace_back("Skipped a file whose name is not valid Unicode");
            }
            return utf8;
        }

        void FilterExcludes(std::vector<ManifestEntry>& manifest, const std::vector<std::string>& patterns) const
        {
            manifest.erase(std::remove_if(manifest.begin(), manifest.end(),
                                          [&patterns](const ManifestEntry& entry)
                                          {
                                              for (const auto& pattern : patterns)
                                              {
                                                  if (entry.relativePath.find(pattern) != std::string::npos)
                                                  {
                                                      return true;
                                                  }
                                              }
                                              return false;
                                          }),
                           manifest.end());
        }

        static std::string FormatSize(uint64_t bytes)
        {
            if (bytes < 1024)
            {
                return std::to_string(bytes) + " B";
            }
            if (bytes < uint64_t{1024} * 1024)
            {
                return std::to_string(bytes / 1024) + " KB";
            }
            if (bytes < 1024ULL * 1024 * 1024)
            {
                return std::to_string(bytes / (uint64_t{1024} * 1024)) + " MB";
            }
            return std::to_string(bytes / (1024ULL * 1024 * 1024)) + " GB";
        }

        bool m_initialized = false;
        uint32_t m_packageCount = 0;
        PackageResult m_lastResult;
    };

} // namespace Spark::Build
