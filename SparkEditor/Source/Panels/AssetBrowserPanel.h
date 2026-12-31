/**
 * @file AssetBrowserPanel.h
 * @brief Asset browser panel for the Spark Engine Editor
 * @author Spark Engine Team
 * @date 2025
 */

#pragma once

#include "../Core/EditorPanel.h"
#include "AssetBrowserImport.h"
#include "SparkUI/QuickChips.h"
#include <array>
#include <filesystem>
#include <string>
#include <vector>
#include <memory>
#include <utility>
#include <unordered_map>

class GraphicsEngine;

namespace SparkEditor
{

    /**
 * @brief Asset browser panel
 * 
 * Shows project assets and allows browsing, importing, and managing assets.
 */
    class AssetBrowserPanel : public EditorPanel
    {
      public:
        /**
     * @brief Constructor
     */
        AssetBrowserPanel();

        /**
     * @brief Destructor
     */
        ~AssetBrowserPanel() override = default;

        /**
     * @brief Initialize the asset browser panel
     * @return true if initialization succeeded
     */
        bool Initialize() override;

        /**
     * @brief Update asset browser panel
     * @param deltaTime Time elapsed since last update
     */
        void Update(float deltaTime) override;

        /**
     * @brief Render asset browser panel
     */
        void Render() override;

        /**
     * @brief Shutdown the asset browser panel
     */
        void Shutdown() override;

        /**
     * @brief Handle panel events
     * @param eventType Event type
     * @param eventData Event data
     * @return true if event was handled
     */
        bool HandleEvent(const std::string& eventType, void* eventData) override;

        /**
     * @brief Set project path
     * @param projectPath Path to the project assets
     */
        void SetProjectPath(const std::string& projectPath);

        /**
         * @brief Forget the active project and every path/selection derived from it.
         *
         * Project-close handlers must call this so a later import cannot target the
         * assets directory of a project that is no longer open.
         */
        void ClearProject();

        /**
         * @brief Navigate to a directory contained by the active asset root.
         * @return true when the directory exists and is contained by the root.
         */
        bool NavigateToFolder(const std::string& folderPath);

        /**
         * @brief Import a file into the current folder of the active project.
         * @return true only when the file was copied successfully.
         */
        bool ImportAsset(const std::string& filePath);

        /// Copy confirmed external UTF-8 paths into the active browser folder on the editor thread.
        /// Successful copies remain selected on partial failure. Returns true only if all files copied.
        bool ImportDroppedFiles(const std::vector<std::string>& filePaths);

        /// Create a new basic material beside the selected mesh or texture using matching PBR maps.
        /// The input must be an absolute UTF-8 path inside the current folder.
        bool CreateMaterialForAsset(const std::string& filePath);

        /// @brief Request the editor for a .spkmat file inside the active asset root.
        bool OpenAsset(const std::string& filePath);

        /// @brief Connect material activation to the persistent material editor panel.
        void SetOnMaterialOpened(std::function<void(const std::string&)> callback)
        {
            m_onMaterialOpened = std::move(callback);
        }

        /// @brief Wire live basic-path cache invalidation after an import.
        void SetGraphics(GraphicsEngine* graphics) { m_graphics = graphics; }

        const std::string& GetProjectPath() const { return m_projectPath; }
        const std::string& GetCurrentFolder() const { return m_currentFolder; }
        const std::vector<std::string>& GetAssets() const { return m_assets; }
        const std::vector<std::string>& GetFolders() const { return m_folders; }
        const std::string& GetLastOperationMessage() const { return m_lastOperationMessage; }
        bool LastOperationSucceeded() const { return m_lastOperationSucceeded; }

      private:
        void RenderFolderTree();
        void RenderFolderNode(const std::filesystem::path& folderPath);
        void RenderAssetGrid();
        void RenderAssetDetails();
        void RefreshAssets();
        bool CopyAsset(const std::string& filePath, bool dropped);
        void OnAssetCreated(const std::filesystem::path& path);
        bool HasValidProjectRoot() const;
        bool IsContainedByProject(const std::filesystem::path& candidate) const;
        void SetOperationResult(bool succeeded, std::string message);

      private:
        std::string m_projectPath;
        std::string m_currentFolder;
        std::filesystem::file_time_type m_folderStamp{}, m_previewStamp{};
        float m_watchDelay = 0.0f;
        std::vector<std::string> m_assets;
        std::vector<std::string> m_folders;
        std::unordered_map<std::string, AssetBrowserDetail::AssetHealth> m_assetHealth;
        std::array<Spark::Ui::QuickFilterChip, 7> m_typeChips{{{"Mesh", false},
                                                               {"Material", false},
                                                               {"Texture", false},
                                                               {"Audio", false},
                                                               {"Prefab", false},
                                                               {"Scene", false},
                                                               {"Script", false}}};
        std::string m_selectedAsset;
        // Only the selection retains a bounded preview. Rebuild on selection or explicit refresh.
        AssetBrowserDetail::SelectionPreview m_preview;
        std::string m_lastOperationMessage;
        bool m_lastOperationSucceeded = false;
        float m_thumbnailSize = 64.0f;
        char m_searchBuffer[AssetBrowserDetail::kAssetSearchCapacity] = "";
        char m_importPath[512] = "";
        GraphicsEngine* m_graphics = nullptr; ///< Non-owning; owned by EditorUI.
        std::function<void(const std::string&)> m_onMaterialOpened;
    };

} // namespace SparkEditor
