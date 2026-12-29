/**
 * @file ProjectAssetPath.h
 * @brief Canonical, project-confined asset path resolution for render-time loads.
 */

#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>

namespace Spark
{
    /** @brief Native path plus its canonical UTF-8 cache identity. */
    struct ResolvedProjectAssetPath
    {
        std::filesystem::path nativePath;
        std::string cacheKey;
    };

    /**
     * @brief Canonicalize a UTF-8 filesystem path without requiring its leaf to exist.
     *
     * Existing parents and links are resolved by std::filesystem::weakly_canonical.
     * This lower-level helper does not impose project containment; render-facing
     * callers should normally use ResolveProjectAssetPath instead.
     */
    std::optional<ResolvedProjectAssetPath> CanonicalizeFilesystemPath(std::string_view utf8Path);

    /**
     * @brief Resolve an Assets/... UTF-8 path beneath an explicit project root.
     *
     * Absolute/rooted paths and every `..` component are rejected. Existing
     * symlinks/reparse points that exist at check time are followed before a
     * component-wise containment check. The asset leaf may be absent, allowing
     * a later retry after import or file creation. Callers that open paths from
     * untrusted writers must still account for the usual path-check/open race.
     */
    std::optional<ResolvedProjectAssetPath> ResolveProjectAssetPath(std::string_view projectRootUtf8,
                                                                    std::string_view assetPathUtf8);

    /**
     * @brief Derive a canonical project root from an existing loaded scene path.
     *
     * The canonical scene must be inside a directory named `Scenes`, and that
     * directory's parent must contain an `Assets` directory. No current-working-
     * directory or executable-location fallback is used.
     */
    std::optional<std::string> DeriveProjectRootFromScenePath(std::string_view scenePathUtf8);

    /**
     * @brief Resolve a project root for `-game` modules when no `-scene` root was supplied.
     *
     * Walks up to 4 parent directories from @p currentDir and then @p executableDir,
     * preferring an ancestor that contains `Assets/Models` (or a non-empty `Assets`
     * directory) before falling back to an empty staged `Assets` directory.
     */
    inline std::string ResolveModuleProjectRoot(const std::filesystem::path& currentDir,
                                                const std::filesystem::path& executableDir = {})
    {
        namespace fs = std::filesystem;

        auto toUtf8 = [](const fs::path& p) -> std::string
        {
            const std::u8string u8 = p.generic_u8string();
            return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
        };

        auto directoryHasEntries = [](const fs::path& dir) -> bool
        {
            std::error_code ec;
            auto it = fs::directory_iterator(dir, ec);
            return !ec && it != fs::directory_iterator{};
        };

        auto scanAncestors = [&](fs::path startDir, bool requirePopulatedModelsOrAssets) -> std::string
        {
            std::error_code ec;
            if (startDir.empty())
            {
                return {};
            }
            startDir = startDir.lexically_normal();
            for (int depth = 0; depth <= 4; ++depth)
            {
                const fs::path assetsDir = startDir / "Assets";
                ec.clear();
                if (fs::is_directory(assetsDir, ec) && !ec)
                {
                    if (!requirePopulatedModelsOrAssets)
                    {
                        return toUtf8(startDir);
                    }
                    ec.clear();
                    if ((fs::is_directory(assetsDir / "Models", ec) && !ec) || directoryHasEntries(assetsDir))
                    {
                        return toUtf8(startDir);
                    }
                }
                const fs::path parent = startDir.parent_path();
                if (parent.empty() || parent == startDir)
                {
                    break;
                }
                startDir = parent;
            }
            return {};
        };

        if (std::string populatedFromCwd = scanAncestors(currentDir, true); !populatedFromCwd.empty())
        {
            return populatedFromCwd;
        }
        if (std::string populatedFromExe = scanAncestors(executableDir, true); !populatedFromExe.empty())
        {
            return populatedFromExe;
        }
        if (std::string fallbackFromCwd = scanAncestors(currentDir, false); !fallbackFromCwd.empty())
        {
            return fallbackFromCwd;
        }
        if (std::string fallbackFromExe = scanAncestors(executableDir, false); !fallbackFromExe.empty())
        {
            return fallbackFromExe;
        }
        return {};
    }

} // namespace Spark
