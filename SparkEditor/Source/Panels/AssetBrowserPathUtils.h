/** @file AssetBrowserPathUtils.h
 * @brief Internal UTF-8 path conversions shared by the asset browser's file and UI paths.
 */
#pragma once
#include "AssetBrowserFilters.h"
#include "SparkUI/WorkspaceLayout.h"
#include <filesystem>
#include <string>
#include <string_view>
namespace SparkEditor::AssetBrowserDetail
{
    namespace fs = std::filesystem;
    inline std::string PathToUtf8(const fs::path& path) noexcept
    {
        try
        {
            const auto utf8 = path.generic_u8string();
            return {reinterpret_cast<const char*>(utf8.data()), utf8.size()};
        }
        catch (...)
        {
            return {};
        }
    }

    inline fs::path PathFromUtf8(std::string_view value) noexcept
    {
        if (value.empty() || value.find('\0') != std::string_view::npos)
        {
            return {};
        }
        try
        {
            const auto* begin = reinterpret_cast<const char8_t*>(value.data());
            return fs::path(std::u8string(begin, begin + value.size()));
        }
        catch (...)
        {
            return {};
        }
    }

    /// Borrowed path validation, allocation-free and safe on any thread.
    [[nodiscard]] inline bool SafeRelativeAssetPath(std::string_view path) noexcept
    {
        return Spark::Ui::ValidBreadcrumbPath(path);
    }

    /// Filesystem snapshot check. Allocates paths, owns no state, safe on any thread.
    /// Rejects traversal before canonicalization and resolves symlinks before comparing components.
    [[nodiscard]] inline bool IsConfinedAssetPath(const fs::path& root, const fs::path& candidate) noexcept
    {
        try
        {
            if (root.empty() || candidate.empty())
            {
                return false;
            }
            // Interpret both separators on every host so a Windows traversal cannot become
            // an innocuous-looking filename when a project is inspected on Linux.
            const auto candidateText = PathToUtf8(candidate);
            if (candidateText.empty())
            {
                return false;
            }
            std::string_view remaining = candidateText;
            while (!remaining.empty())
            {
                const auto end = remaining.find_first_of("/\\");
                const auto segment = remaining.substr(0, end);
                if (segment == "..")
                {
                    return false;
                }
                for (const auto character : segment)
                {
                    if (static_cast<unsigned char>(character) < 0x20u || character == 0x7f)
                    {
                        return false;
                    }
                }
                remaining.remove_prefix(end == std::string_view::npos ? remaining.size() : end + 1);
            }
            std::error_code error;
            if (!fs::is_directory(root, error) || error)
            {
                return false;
            }
            const auto canonicalRoot = fs::weakly_canonical(root, error);
            if (error)
            {
                return false;
            }
            const auto canonicalCandidate = fs::weakly_canonical(candidate, error);
            if (error)
            {
                return false;
            }
            const auto relative = canonicalCandidate.lexically_relative(canonicalRoot);
            if (relative.empty() || relative.is_absolute())
            {
                return false;
            }
            for (const auto& component : relative)
            {
                if (component == "..")
                {
                    return false;
                }
            }
            return true;
        }
        catch (...)
        {
            return false;
        }
    }

    /// Read file and .meta freshness once per browser refresh. Allocates filesystem paths only.
    /// Errors produce a health value. The source is never opened, read or modified.
    [[nodiscard]] inline AssetHealth InspectAssetHealth(const fs::path& root, const fs::path& asset) noexcept
    {
        AssetHealthFacts facts;
        facts.confined = IsConfinedAssetPath(root, asset);
        if (!facts.confined)
        {
            return ClassifyAssetHealth(facts);
        }
        try
        {
            std::error_code error;
            facts.exists = fs::exists(asset, error) && !error;
            facts.regular = fs::is_regular_file(asset, error) && !error;
            if (!facts.exists || !facts.regular)
            {
                return ClassifyAssetHealth(facts);
            }
            facts.bytes = fs::file_size(asset, error);
            if (error)
            {
                return AssetHealth::Missing;
            }
            const auto kind = ClassifyAssetKind(PathToUtf8(asset.extension()));
            facts.sidecarRequired = kind == AssetKind::Mesh || kind == AssetKind::Texture || kind == AssetKind::Audio;
            auto sidecar = asset;
            sidecar += ".meta";
            if (!IsConfinedAssetPath(root, sidecar))
            {
                return AssetHealth::UnsafePath;
            }
            facts.sidecarExists = fs::is_regular_file(sidecar, error) && !error;
            if (facts.sidecarExists)
            {
                const auto sourceTime = fs::last_write_time(asset, error);
                if (error)
                {
                    return AssetHealth::Missing;
                }
                const auto sidecarTime = fs::last_write_time(sidecar, error);
                if (error)
                {
                    return AssetHealth::MissingSidecar;
                }
                facts.sidecarStale = sidecarTime < sourceTime;
            }
            return ClassifyAssetHealth(facts);
        }
        catch (...)
        {
            return AssetHealth::Missing;
        }
    }

} // namespace SparkEditor::AssetBrowserDetail
