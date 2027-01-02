/**
 * @file AssetBrowserPanel.cpp
 * @brief Implementation of the Asset Browser panel
 * @author Spark Engine Team
 * @date 2025
 */

#include "AssetBrowserPanel.h"
#include "AssetBrowserPathUtils.h"
#include "AssetImportDirectory.h"
#include "../AssetPipeline/EditorAssetDrag.h"

#include "Graphics/GraphicsEngine.h"
#include <algorithm>
#include <cctype>
#include <filesystem>
#include <iostream>
#include <utility>

#include <imgui.h>

#include "../Core/EditorIcons.h"
#include "../Core/EditorFonts.h"
#include "../../../SparkEngine/Source/Utils/Validate.h"
#include "Utils/LogMacros.h"

namespace SparkEditor
{
    namespace
    {
        namespace fs = std::filesystem;
        using AssetBrowserDetail::PathFromUtf8;
        using AssetBrowserDetail::PathToUtf8;

        std::string CanonicalDirectoryString(const fs::path& path, std::error_code& ec)
        {
            if (path.empty() || !fs::is_directory(path, ec) || ec)
            {
                return {};
            }

            fs::path canonical = fs::weakly_canonical(path, ec);
            return ec ? std::string{} : PathToUtf8(canonical);
        }

        std::vector<fs::path> ChildDirectories(const fs::path& folder)
        {
            std::vector<fs::path> directories;
            std::error_code ec;
            for (fs::directory_iterator it(folder, fs::directory_options::skip_permission_denied, ec), end;
                 !ec && it != end; it.increment(ec))
            {
                std::error_code typeError;
                const fs::file_status linkStatus = it->symlink_status(typeError);
                if (!typeError && !fs::is_symlink(linkStatus) && it->is_directory(typeError) && !typeError)
                {
                    directories.push_back(it->path());
                }
            }
            std::sort(directories.begin(), directories.end(), [](const fs::path& lhs, const fs::path& rhs)
                      { return PathToUtf8(lhs.filename()) < PathToUtf8(rhs.filename()); });
            return directories;
        }
    } // namespace

    AssetBrowserPanel::AssetBrowserPanel() : EditorPanel("Asset Browser", "asset_browser_panel") {}

    bool AssetBrowserPanel::Initialize()
    {
        SPARK_TRACE_ENTER(Spark::LogCategory::Editor);
        SPARK_LOG_INFO(Spark::LogCategory::Editor, "Initializing Asset Browser panel");
        return true;
    }

    void AssetBrowserPanel::Update(float deltaTime)
    {
        m_watchDelay -= deltaTime;
        if (m_watchDelay > 0.0f || m_currentFolder.empty())
            return;
        m_watchDelay = 0.75f;
        std::error_code ec;
        const auto folder = PathFromUtf8(m_currentFolder);
        if (fs::last_write_time(folder, ec) != m_folderStamp || ec)
        {
            RefreshAssets();
            return;
        }
        if (!m_selectedAsset.empty() && m_preview.path == m_selectedAsset)
        {
            const auto stamp = fs::last_write_time(PathFromUtf8(m_selectedAsset), ec);
            if (ec)
                RefreshAssets();
            else if (m_previewStamp != stamp)
            {
                m_assetHealth.insert_or_assign(
                    m_selectedAsset,
                    AssetBrowserDetail::InspectAssetHealth(PathFromUtf8(m_projectPath), PathFromUtf8(m_selectedAsset)));
                m_previewStamp = stamp;
                m_preview = {};
            }
        }
    }

    void AssetBrowserPanel::Shutdown()
    {
        std::cout << "Shutting down Asset Browser panel\n";
    }

    bool AssetBrowserPanel::HandleEvent(const std::string&, void*)
    {
        return false;
    }

    bool AssetBrowserPanel::OpenAsset(const std::string& filePath)
    {
        std::error_code error;
        const auto candidate = PathFromUtf8(filePath);
        if (!IsContainedByProject(candidate))
        {
            SetOperationResult(false, "Cannot open an asset outside the active project");
            return false;
        }
        const auto path = std::filesystem::weakly_canonical(candidate, error);
        if (error || !IsContainedByProject(path) || !std::filesystem::is_regular_file(path, error) || error)
        {
            SetOperationResult(false, "Cannot open an asset outside the active project or a missing file");
            return false;
        }
        std::string extension = PathToUtf8(path.extension());
        std::transform(extension.begin(), extension.end(), extension.begin(),
                       [](unsigned char character) { return static_cast<char>(std::tolower(character)); });
        if (extension != ".spkmat" || !m_onMaterialOpened)
        {
            SetOperationResult(false, "No material editor is available for this asset");
            return false;
        }
        m_onMaterialOpened(PathToUtf8(path));
        SetOperationResult(true, "Material open requested");
        return true;
    }

    void AssetBrowserPanel::SetProjectPath(const std::string& projectPath)
    {
        SPARK_LOG_INFO(Spark::LogCategory::Editor, "Asset Browser: project path set to '%s'", projectPath.c_str());
        ClearProject();

        std::error_code ec;
        m_projectPath = CanonicalDirectoryString(PathFromUtf8(projectPath), ec);
        if (m_projectPath.empty())
        {
            SetOperationResult(false, "Asset root is missing or inaccessible");
            SPARK_LOG_ERROR(Spark::LogCategory::Editor, "Asset Browser rejected invalid asset root: %s",
                            projectPath.c_str());
            return;
        }

        m_currentFolder = m_projectPath;
        SetOperationResult(true, "Project assets ready");
        RefreshAssets();
    }

    void AssetBrowserPanel::ClearProject()
    {
        m_preview = {};
        m_projectPath.clear();
        m_currentFolder.clear();
        m_assets.clear();
        m_folders.clear();
        m_assetHealth.clear();
        m_searchBuffer[0] = '\0';
        m_importPath[0] = '\0';
        for (auto& chip : m_typeChips)
        {
            chip.active = false;
        }
        m_selectedAsset.clear();
        m_lastOperationMessage.clear();
        m_lastOperationSucceeded = false;
    }

    bool AssetBrowserPanel::NavigateToFolder(const std::string& folderPath)
    {
        std::error_code ec;
        const auto candidate = PathFromUtf8(folderPath);
        const std::string canonical = IsContainedByProject(candidate) ? CanonicalDirectoryString(candidate, ec) : "";
        if (canonical.empty() || !IsContainedByProject(PathFromUtf8(canonical)))
        {
            SetOperationResult(false, "Cannot leave the active project's Assets folder");
            return false;
        }

        m_currentFolder = canonical;
        m_selectedAsset.clear();
        SetOperationResult(true, {});
        RefreshAssets();
        return true;
    }

    void AssetBrowserPanel::RenderFolderTree()
    {
        ImGui::BeginChild("FolderTree");

        std::string rootLabel = std::string(ICON_FA_FOLDER) + "  Assets";
        ImGuiTreeNodeFlags rootFlags = ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_OpenOnArrow;
        if (m_currentFolder == m_projectPath && !m_projectPath.empty())
        {
            rootFlags |= ImGuiTreeNodeFlags_Selected;
        }

        const bool rootOpen = ImGui::TreeNodeEx((rootLabel + "###asset_root").c_str(), rootFlags);
        if (ImGui::IsItemClicked() && HasValidProjectRoot())
        {
            NavigateToFolder(m_projectPath);
        }

        if (rootOpen)
        {
            if (HasValidProjectRoot())
            {
                for (const auto& folder : ChildDirectories(PathFromUtf8(m_projectPath)))
                {
                    RenderFolderNode(folder);
                }
            }
            ImGui::TreePop();
        }

        if (!HasValidProjectRoot())
        {
            ImGui::TextDisabled("Open a project to browse assets");
        }

        ImGui::EndChild();
    }

    void AssetBrowserPanel::RenderFolderNode(const std::filesystem::path& folderPath)
    {
        if (!IsContainedByProject(folderPath))
        {
            return;
        }

        const auto children = ChildDirectories(folderPath);
        const bool isCurrentFolder = PathFromUtf8(m_currentFolder) == folderPath;
        std::string label = std::string(isCurrentFolder ? ICON_FA_FOLDER_OPEN : ICON_FA_FOLDER) + "  " +
                            PathToUtf8(folderPath.filename()) + "###" + PathToUtf8(folderPath);

        ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth;
        if (children.empty())
        {
            flags |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen;
        }
        if (isCurrentFolder)
        {
            flags |= ImGuiTreeNodeFlags_Selected;
        }

        const bool open = ImGui::TreeNodeEx(label.c_str(), flags);
        if (ImGui::IsItemClicked())
        {
            NavigateToFolder(PathToUtf8(folderPath));
        }

        if (open && !children.empty())
        {
            for (const auto& child : children)
            {
                RenderFolderNode(child);
            }
            ImGui::TreePop();
        }
    }

    void AssetBrowserPanel::RefreshAssets()
    {
        m_preview = {};
        m_assets.clear();
        m_folders.clear();
        m_assetHealth.clear();

        try
        {
            if (!HasValidProjectRoot())
            {
                m_selectedAsset.clear();
                return;
            }

            if (!IsContainedByProject(PathFromUtf8(m_currentFolder)) ||
                !std::filesystem::is_directory(PathFromUtf8(m_currentFolder)))
            {
                m_currentFolder = m_projectPath;
                m_selectedAsset.clear();
            }

            std::error_code stampError;
            m_folderStamp = fs::last_write_time(PathFromUtf8(m_currentFolder), stampError);
            for (const auto& entry : std::filesystem::directory_iterator(PathFromUtf8(m_currentFolder)))
            {
                if (entry.is_regular_file() && IsContainedByProject(entry.path()))
                {
                    const auto asset = PathToUtf8(entry.path());
                    m_assets.push_back(asset);
                    m_assetHealth.emplace(
                        asset, AssetBrowserDetail::InspectAssetHealth(PathFromUtf8(m_projectPath), entry.path()));
                }
                else if (!entry.is_symlink() && entry.is_directory() && IsContainedByProject(entry.path()))
                {
                    m_folders.push_back(PathToUtf8(entry.path()));
                }
            }

            const auto byFilename = [](const std::string& lhs, const std::string& rhs)
            { return PathToUtf8(PathFromUtf8(lhs).filename()) < PathToUtf8(PathFromUtf8(rhs).filename()); };
            std::sort(m_assets.begin(), m_assets.end(), byFilename);
            std::sort(m_folders.begin(), m_folders.end(), byFilename);
            if (!m_assetHealth.contains(m_selectedAsset))
            {
                m_selectedAsset.clear();
            }
        }
        catch (const std::exception& e)
        {
            SetOperationResult(false, std::string("Unable to read asset folder: ") + e.what());
            m_selectedAsset.clear();
            SPARK_LOG_ERROR(Spark::LogCategory::Editor, "Error refreshing assets: %s", e.what());
        }
    }

    bool AssetBrowserPanel::ImportAsset(const std::string& filePath)
    {
        if (!CopyAsset(filePath, false))
        {
            return false;
        }
        RefreshAssets();
        return true;
    }

    bool AssetBrowserPanel::ImportDroppedFiles(const std::vector<std::string>& filePaths)
    {
        if (filePaths.empty() || !HasValidProjectRoot())
        {
            SetOperationResult(false,
                               filePaths.empty() ? "No files dropped" : "Open a project before importing assets");
            return false;
        }

        const auto destination = PathFromUtf8(m_currentFolder);
        if (!IsContainedByProject(destination) || !AssetBrowserDetail::CompatibleDropNames(destination, filePaths))
        {
            SetOperationResult(false,
                               "Related files would use conflicting names. Drop the set in an empty asset folder.");
            return false;
        }
        std::size_t copied = 0;
        std::string previewAsset;
        bool hasMesh = false;
        std::string firstError;
        for (const auto& path : filePaths)
        {
            if (CopyAsset(path, true))
            {
                ++copied;
                const auto kind = AssetBrowserDetail::ClassifyAssetKind(PathToUtf8(PathFromUtf8(path).extension()));
                if ((!hasMesh && kind == AssetBrowserDetail::AssetKind::Mesh) ||
                    (previewAsset.empty() && kind == AssetBrowserDetail::AssetKind::Texture))
                {
                    previewAsset = m_selectedAsset;
                    hasMesh = kind == AssetBrowserDetail::AssetKind::Mesh;
                }
            }
            else if (firstError.empty())
            {
                firstError = PathToUtf8(PathFromUtf8(path).filename()) + " - " + m_lastOperationMessage;
            }
        }
        if (copied != 0)
        {
            // Prefer a model over its support files. Refresh once after all dropped dependencies.
            if (!previewAsset.empty())
            {
                m_selectedAsset = std::move(previewAsset);
            }
            RefreshAssets();
        }
        if (!firstError.empty() || filePaths.size() > 1)
        {
            std::string message = "Imported " + std::to_string(copied) + " of " + std::to_string(filePaths.size());
            if (!firstError.empty())
            {
                message += ". " + firstError;
            }
            SetOperationResult(copied == filePaths.size(), std::move(message));
        }
        return copied == filePaths.size();
    }

    bool AssetBrowserPanel::CopyAsset(const std::string& filePath, bool dropped)
    {
        const auto source = PathFromUtf8(filePath);
        if (source.empty() || (dropped && !source.is_absolute()))
        {
            SetOperationResult(false, "Choose a valid source file path");
            return false;
        }
        if (dropped && !AssetBrowserDetail::CanDropAsset(PathToUtf8(source.extension())))
        {
            SetOperationResult(false, "Unsupported file type for drop");
            return false;
        }

        const auto folder = PathFromUtf8(m_currentFolder);
        std::error_code ec;
        if (!IsContainedByProject(folder) || !fs::is_directory(folder, ec) || ec)
        {
            SetOperationResult(false, "Choose a folder inside the active project's Assets directory");
            return false;
        }
        if (!fs::is_regular_file(fs::symlink_status(source, ec)) || ec)
        {
            SetOperationResult(false, "Choose a regular file, not a folder or link");
            return false;
        }
        if (dropped && (fs::file_size(source, ec) == 0 || ec))
        {
            SetOperationResult(false, "The source is empty or unreadable");
            return false;
        }

        const auto target = AssetBrowserDetail::NewAssetPath(folder, source.filename());
        if (target.empty() || !IsContainedByProject(target))
        {
            SetOperationResult(false, "No safe destination name available");
            return false;
        }
        const AssetBrowserDetail::AssetImportDirectory destination(PathFromUtf8(m_projectPath), folder);
        if (!destination.CopyNew(source, target.filename()))
        {
            SetOperationResult(false, "Could not copy the file. Check folder permissions and free space.");
            return false;
        }
        OnAssetCreated(target);
        SetOperationResult(true, "Imported " + PathToUtf8(target.filename()));
        return true;
    }

    bool AssetBrowserPanel::CreateMaterialForAsset(const std::string& filePath)
    {
        const auto selected = PathFromUtf8(filePath);
        const auto root = PathFromUtf8(m_projectPath);
        const auto folder = PathFromUtf8(m_currentFolder);
        std::error_code ec;
        if (selected.parent_path() != folder || !IsContainedByProject(selected) ||
            !fs::is_regular_file(fs::symlink_status(selected, ec)) || ec)
        {
            SetOperationResult(false, "Select an asset from the active folder");
            return false;
        }

        // Validate map paths again at commit time. A stale preview must never authorize a write.
        const auto draft = AssetBrowserDetail::MatchMaterial(root, selected, m_assets);
        if (!draft.Ready())
        {
            SetOperationResult(false, draft.problem);
            return false;
        }
        const auto target = AssetBrowserDetail::NewAssetPath(folder, PathFromUtf8(draft.stem + ".json"));
        std::istringstream json(draft.Json());
        const AssetBrowserDetail::AssetImportDirectory destination(root, folder);
        if (target.empty() || !IsContainedByProject(target) || !destination.WriteNew(json, target.filename()))
        {
            SetOperationResult(false, "Could not create a new material in this folder");
            return false;
        }
        OnAssetCreated(target);
        SetOperationResult(true, "Created " + PathToUtf8(target.filename()) + ". Drag it to the material slot.");
        RefreshAssets();
        return true;
    }

    void AssetBrowserPanel::OnAssetCreated(const std::filesystem::path& path)
    {
        m_selectedAsset = PathToUtf8(path);
        // Imported files may have been negatively cached before this operation.
        if (m_graphics)
        {
            m_graphics->InvalidateBasicTexture(m_selectedAsset);
            if (AssetBrowserDetail::EqualAssetWord(PathToUtf8(path.extension()), ".json"))
            {
                const auto projectRoot = PathFromUtf8(m_projectPath).parent_path();
                m_graphics->InvalidateBasicMaterial(PathToUtf8(path.lexically_relative(projectRoot)),
                                                    PathToUtf8(projectRoot));
            }
        }
    }

    bool AssetBrowserPanel::HasValidProjectRoot() const
    {
        if (m_projectPath.empty())
        {
            return false;
        }
        std::error_code ec;
        const std::string canonical = CanonicalDirectoryString(PathFromUtf8(m_projectPath), ec);
        return !canonical.empty() && PathFromUtf8(canonical) == PathFromUtf8(m_projectPath);
    }

    bool AssetBrowserPanel::IsContainedByProject(const std::filesystem::path& candidate) const
    {
        return HasValidProjectRoot() && AssetBrowserDetail::IsConfinedAssetPath(PathFromUtf8(m_projectPath), candidate);
    }

    void AssetBrowserPanel::SetOperationResult(bool succeeded, std::string message)
    {
        m_lastOperationSucceeded = succeeded;
        m_lastOperationMessage = std::move(message);
    }

} // namespace SparkEditor
