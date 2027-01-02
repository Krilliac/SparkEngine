/** @file TFAssetPaths.h @brief TerraFront content-root discovery and confined render/data asset resolution. */
#pragma once

#include "Core/TFTypes.h"

#include <Spark/NativeDiagnostics.h>

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>

namespace Terrafront
{
    struct ResolvedContentRoot
    {
        std::filesystem::path nativePath;
        std::string utf8Path;
    };

    struct ResolvedContentAssetPath
    {
        std::filesystem::path nativePath;
        std::string virtualPath;
        std::string cacheKey;
    };

    inline std::optional<ResolvedContentAssetPath> ResolveContentAssetPath(std::string_view contentRoot,
                                                                           std::string_view declaredPath)
    {
        if (contentRoot.empty() || declaredPath.empty())
            return std::nullopt;

        std::string confinedPath(declaredPath);
        const std::filesystem::path nativeDeclared = std::filesystem::u8path(confinedPath);
        if (nativeDeclared.is_absolute())
        {
            const std::filesystem::path nativeRoot = std::filesystem::u8path(std::string(contentRoot));
            const std::filesystem::path relative = nativeDeclared.lexically_relative(nativeRoot);
            if (relative.empty())
                return std::nullopt;
            const auto relativeUtf8 = relative.generic_u8string();
            confinedPath.assign(relativeUtf8.begin(), relativeUtf8.end());
        }
        std::string nativeUtf8;
        std::string virtualUtf8;
        if (!Spark::NativeDiagnostics::ResolveConfinedProjectAssetPath(contentRoot, confinedPath, nativeUtf8,
                                                                       virtualUtf8))
        {
            return std::nullopt;
        }
        return ResolvedContentAssetPath{std::filesystem::u8path(nativeUtf8), virtualUtf8, virtualUtf8};
    }

    /**
     * @brief Verify that `dir` contains a complete TerraFront content tree (models directory, primary
     *        continent scene, and core JSON data tables) so an incomplete working directory with only
     *        a partial `Assets/` folder never shadows the real project/package root.
     */
    inline bool HasTerrafrontContent(const std::filesystem::path& dir)
    {
        if (dir.empty())
            return false;

        namespace fs = std::filesystem;
        std::error_code ec;
        const fs::path modelsDir = dir / "Assets" / "Models" / "MMOFPS";
        if (!fs::is_directory(modelsDir, ec) || ec)
            return false;

        ec.clear();
        const fs::path sceneFile = dir / "Assets" / "Scenes" / "MMOFPS" / "cindral_wastes.scene";
        if (!fs::is_regular_file(sceneFile, ec) || ec)
            return false;

        ec.clear();
        const fs::path factionsFile = dir / "Assets" / "MMOFPS" / "Data" / "factions.json";
        return fs::is_regular_file(factionsFile, ec) && !ec;
    }

    /**
     * @brief Resolve the canonical project/content root for SparkGameMMOFPS even when launched from
     *        `<build>/bin/<Config>` or another staged subdirectory where bare `Assets/` is incomplete or absent.
     */
    inline std::optional<ResolvedContentRoot> ResolveModuleContentRoot(
        const std::filesystem::path& workingDirectory,
        const std::filesystem::path& executableDirectory =
            std::filesystem::u8path(Spark::NativeDiagnostics::GetExecutableDirectoryUtf8()))
    {
        namespace fs = std::filesystem;

        auto toUtf8 = [](const fs::path& p) -> std::string
        {
            const auto u8 = p.generic_u8string();
            return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
        };

        auto scanForMmofpsRoot = [&](fs::path startDir) -> fs::path
        {
            if (startDir.empty())
                return {};
            startDir = startDir.lexically_normal();
            for (int depth = 0; depth <= 6; ++depth)
            {
                if (HasTerrafrontContent(startDir))
                    return startDir;
                const fs::path parent = startDir.parent_path();
                if (parent.empty() || parent == startDir)
                    break;
                startDir = parent;
            }
            return {};
        };

        fs::path chosen;
        const std::string resolvedModuleRoot = Spark::NativeDiagnostics::ResolveModuleProjectRootUtf8(
            toUtf8(workingDirectory), toUtf8(executableDirectory));
        if (!resolvedModuleRoot.empty())
        {
            const fs::path moduleRootPath = fs::u8path(resolvedModuleRoot);
            if (HasTerrafrontContent(moduleRootPath))
            {
                chosen = moduleRootPath;
            }
        }

        if (chosen.empty())
        {
            chosen = scanForMmofpsRoot(workingDirectory);
        }
        if (chosen.empty())
        {
            chosen = scanForMmofpsRoot(executableDirectory);
        }
        if (chosen.empty() && !resolvedModuleRoot.empty())
        {
            chosen = fs::u8path(resolvedModuleRoot);
        }
        if (chosen.empty())
        {
            chosen = workingDirectory;
        }
        if (chosen.empty())
        {
            return std::nullopt;
        }

        std::error_code ec;
        fs::path canonicalRoot = fs::canonical(chosen, ec);
        if (ec || canonicalRoot.empty())
        {
            ec.clear();
            if (!workingDirectory.empty())
                canonicalRoot = fs::canonical(workingDirectory, ec);
        }
        if (ec || canonicalRoot.empty())
        {
            return std::nullopt;
        }

        return ResolvedContentRoot{canonicalRoot, toUtf8(canonicalRoot)};
    }

    /**
     * @brief Populate `ctx.contentRoot` and `ctx.contentRootUtf8` once if not yet resolved.
     */
    inline bool EnsureContextContentRoot(TFGameContext& ctx,
                                         const std::filesystem::path& executableDirectory = std::filesystem::u8path(
                                             Spark::NativeDiagnostics::GetExecutableDirectoryUtf8()))
    {
        if (!ctx.contentRoot.empty() && !ctx.contentRootUtf8.empty())
        {
            return true;
        }
        std::error_code ec;
        const std::filesystem::path workingDirectory = std::filesystem::current_path(ec);
        if (ec)
        {
            return false;
        }
        const auto resolved = ResolveModuleContentRoot(workingDirectory, executableDirectory);
        if (!resolved || resolved->nativePath.empty() || resolved->utf8Path.empty())
        {
            return false;
        }
        ctx.contentRoot = resolved->nativePath;
        ctx.contentRootUtf8 = resolved->utf8Path;
        return true;
    }

    /**
     * @brief Lexical guard for fallback `Assets/...` relative paths when no explicit `contentRoot` was supplied.
     */
    inline bool IsConfinedRelativeAssetsPath(std::string_view declaredPath)
    {
        if (declaredPath.empty())
        {
            return false;
        }
        const std::filesystem::path nativeDeclared = std::filesystem::u8path(std::string(declaredPath));
        if (nativeDeclared.empty() || nativeDeclared.is_absolute() || nativeDeclared.has_root_name() ||
            nativeDeclared.has_root_directory())
        {
            return false;
        }
        bool seenAssetsPrefix = false;
        bool seenChildComponent = false;
        for (const auto& part : nativeDeclared)
        {
            const std::string token = part.generic_string();
            if (token.empty() || token == "." || token == ".." || token.find(':') != std::string::npos)
            {
                return false;
            }
            if (!seenAssetsPrefix)
            {
                if (token != "Assets")
                {
                    return false;
                }
                seenAssetsPrefix = true;
            }
            else
            {
                seenChildComponent = true;
            }
        }
        return seenAssetsPrefix && seenChildComponent;
    }

    /**
     * @brief Fail-closed resolution of a project-relative `Assets/...` file path against `contentRoot`.
     *        Returns an empty `std::filesystem::path` whenever `declaredPath` escapes `Assets/`, contains
     *        parent traversal (`..`), names an absolute/drive path outside `contentRoot`, or does not exist.
     */
    inline std::filesystem::path ResolveContentFilesystemPath(std::string_view contentRoot,
                                                              std::string_view declaredPath)
    {
        if (declaredPath.empty())
        {
            return {};
        }
        if (!contentRoot.empty())
        {
            if (const auto resolved = ResolveContentAssetPath(contentRoot, declaredPath))
            {
                std::error_code fileEc;
                if (std::filesystem::is_regular_file(resolved->nativePath, fileEc) && !fileEc)
                {
                    return resolved->nativePath;
                }
            }
            return {};
        }

        if (!IsConfinedRelativeAssetsPath(declaredPath))
        {
            return {};
        }
        std::error_code ec;
        const std::filesystem::path cwd = std::filesystem::current_path(ec);
        if (ec || cwd.empty())
        {
            return {};
        }
        const auto cwdU8 = cwd.generic_u8string();
        const std::string cwdUtf8(reinterpret_cast<const char*>(cwdU8.data()), cwdU8.size());
        if (const auto resolved = ResolveContentAssetPath(cwdUtf8, declaredPath))
        {
            std::error_code fileEc;
            if (std::filesystem::is_regular_file(resolved->nativePath, fileEc) && !fileEc)
            {
                return resolved->nativePath;
            }
        }
        return {};
    }

    /**
     * @brief Convert a native filesystem path to the wide-string format expected by SceneManager / PlaceholderMesh.
     */
    inline std::wstring LoaderWidePathFromNative(const std::filesystem::path& nativePath)
    {
#if defined(_WIN32) || defined(_WIN64)
        return nativePath.wstring();
#else
        const std::string bytes = nativePath.string();
        return std::wstring(bytes.begin(), bytes.end());
#endif
    }
} // namespace Terrafront
