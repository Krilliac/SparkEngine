/** @file PrefabProjectFiles.h
 * @brief Project prefab creation on the editor thread. Borrows the asset for the duration
 * of the write, owns the pinned directory and allocates at most one rendered document.
 */
#pragma once

#include "PrefabTextFormat.h"
#include "../Panels/AssetImportDirectory.h"
#include "Utils/FileUtils.h"
#include "Utils/SaveFileDurability.h"

#include <filesystem>
#include <sstream>
#include <string_view>

namespace SparkEditor::PrefabProjectFiles
{
    namespace fs = std::filesystem;

    /// A new prefab's name is both an ImGui label and a portable file stem.
    inline bool ValidName(std::string_view name)
    {
        return !name.empty() && name.front() != ' ' && name.size() <= 255 - std::string_view(".sparkprefab").size() &&
               Spark::FileUtils::IsValidUtf8(name) && AssetBrowserDetail::SafeRelativeAssetPath(name) &&
               name.find_first_of("/\\:*?\"<>|") == std::string_view::npos && !name.contains("##") &&
               !Spark::SaveFileDurability::IsWindowsReservedDeviceName(name);
    }

    inline bool SafeDirectory(const fs::path& directory)
    {
        return directory.is_absolute() && directory != directory.root_path() &&
               !Spark::SaveFileDurability::HasUnsafePathComponents(directory, true) &&
               !Spark::SaveFileDurability::PathContainsLinkOrReparseEscape(directory);
    }

    /// First publication is exclusive, including for files skipped or rejected by the project sweep.
    /// Never promote a failed or partial write into the manager's in-memory library.
    inline bool SaveNew(PrefabAsset& prefab, const fs::path& directory, std::string& error)
    {
        if (!SafeDirectory(directory))
        {
            error = "Open a project with a local Prefabs folder without links.";
            return false;
        }
        if (!ValidName(prefab.GetName()))
        {
            error = "Use a portable file name without outer spaces, a final dot, reserved punctuation or ##.";
            return false;
        }
        if (!PrefabTextFormat::Validate(prefab.GetName(), prefab.GetComponents(), error))
        {
            return false;
        }
        auto text = PrefabTextFormat::Render(prefab.GetName(), prefab.GetComponents());
        const auto bytes = text.size();
        if (bytes > PrefabAsset::kMaxPrefabFileBytes)
        {
            error = "The prefab exceeds the file size limit.";
            return false;
        }

        std::error_code ec;
        fs::create_directories(directory, ec);
        const auto leaf = AssetBrowserDetail::PathFromUtf8(prefab.GetName() + ".sparkprefab");
        const auto target = directory / leaf;
        if (ec || leaf.empty() || !SafeDirectory(directory))
        {
            error = "Could not prepare the project's Prefabs folder.";
            return false;
        }
        // A missing primary may still have a recoverable previous version.
        const auto backup = fs::symlink_status(Spark::SaveFileDurability::BackupPathFor(target), ec);
        if (backup.type() != fs::file_type::not_found)
        {
            error = "A backup may exist for that name. Choose a different name.";
            return false;
        }
        std::istringstream source(std::move(text));
        AssetBrowserDetail::AssetImportDirectory destination(directory.parent_path(), directory);
        if (!destination.WriteNew(source, leaf, bytes))
        {
            error = "Could not create the prefab. Choose an unused name and check folder access.";
            return false;
        }
        prefab.SetFilePath(AssetBrowserDetail::PathToUtf8(target));
        prefab.SetModified(false);
        return true;
    }
} // namespace SparkEditor::PrefabProjectFiles
