/**
 * @file ProjectManager.h
 * @brief Project management system for the Spark Engine Editor
 * @author Spark Engine Team
 * @date 2025
 *
 * Handles project creation, loading, saving, and organization.
 * Projects use .sparkproject files and a standardized directory structure.
 */

#pragma once

#include <string>
#include <string_view>
#include <vector>
#include <span>
#include <memory>
#include <filesystem>
#include <functional>
#include <cstdint>
#include <mutex>

class World;

namespace Spark
{
    class LocalFileCache;
}

namespace SparkEditor
{

    /**
 * @brief Engine version info embedded in project files
 */
    struct EngineVersion
    {
        int major = 1;
        int minor = 0;
        int patch = 0;
        std::string ToString() const;
    };

    /**
 * @brief Project template types for new project creation
 */
    enum class ProjectTemplate : uint8_t
    {
        Empty = 0,           ///< Bare project with no assets or scenes
        FirstPerson = 1,     ///< FPS template with player controller and basic level
        ThirdPerson = 2,     ///< Third person template
        TopDown = 3,         ///< Top-down camera template
        Blank3D = 4,         ///< Single empty scene with default lighting
        MMO = 5,             ///< Bounded local MMO sample
        Platformer = 6,      ///< Side-scrolling platformer with jump mechanics, collectibles, checkpoints
        RPG = 7,             ///< RPG template with inventory, dialogue NPCs, quest system
        Cinematic = 8,       ///< Skyrail Express with an animated aircraft and tracking camera
        MultiplayerArena = 9 ///< Local split-keyboard team arena
    };

    /** @brief Immutable metadata for one built-in project template. */
    struct ProjectTemplateDescriptor
    {
        ProjectTemplate type;
        std::string_view stableId; ///< Persisted non-localized identity.
        std::string_view displayName;
        std::string_view description;
        std::string_view iconText;
        std::string_view packageDirectory; ///< Child directory of the resolved template root.
        std::string_view defaultScene;     ///< Project-relative reflected scene path.
        std::string_view genre;
        std::span<const std::string_view> features;
        bool sceneOnly = false;
    };

    /**
 * @brief Project information structure stored in .sparkproject files
 */
    struct ProjectInfo
    {
        std::string name;                 ///< Project name
        std::string path;                 ///< Project root directory
        std::string version;              ///< Project version
        std::string description;          ///< Project description
        std::string engineVersion;        ///< Engine version that created this project
        std::vector<std::string> scenes;  ///< Scene file paths (relative to project root)
        std::vector<std::string> modules; ///< Module names in this project
        std::string lastOpenedScene;      ///< Last opened scene path
        std::string defaultScene;         ///< Default scene loaded on play
        uint64_t lastModified = 0;        ///< Last modified timestamp (epoch seconds)
        uint64_t createdTime = 0;         ///< Creation timestamp (epoch seconds)
        ProjectTemplate templateType = ProjectTemplate::Blank3D;
        bool hasTemplateIdentity = false; ///< True only when templateType came from a registered stable ID.
    };

    /**
 * @brief Recent project entry for the project browser
 */
    struct RecentProject
    {
        std::string name;
        std::string path; ///< Full path to .sparkproject file
        std::string engineVersion;
        uint64_t lastOpened = 0;
        bool valid = true; ///< False if project directory no longer exists
    };

    /// Read-only result for the editor and launcher's UTF-8 project forms.
    struct ProjectDestination
    {
        std::filesystem::path projectRoot; ///< Absolute normalized destination when valid.
        std::string nameError;
        std::string locationError;

        [[nodiscard]] bool IsValid() const
        {
            return nameError.empty() && locationError.empty() && !projectRoot.empty();
        }
        [[nodiscard]] const std::string& FirstError() const { return nameError.empty() ? locationError : nameError; }
    };

    /**
 * @brief Project management system
 *
 * Handles project creation, loading, saving, and organization for the editor.
 * Persists recent projects list and editor preferences across sessions.
 */
    class ProjectManager
    {
      public:
        /// Newest .sparkproject "projectFileVersion" this build reads, and the one it writes.
        /// A document without the field is the legacy dialect and reads as this version.
        static constexpr uint64_t kProjectFileVersion = 1;
        /// Largest .sparkproject / spark.project.json (or its .bak) the editor reads. Project
        /// documents are small metadata; a larger file is rejected before it is read.
        static constexpr uint64_t kMaximumProjectDocumentBytes = 4ull * 1024ull * 1024ull;

        ProjectManager();
        /// [editor thread] Use a caller-selected recent-project history directory.
        /// The manager owns the path value, not the directory's lifetime.
        explicit ProjectManager(std::string editorDataDirectory);
        ~ProjectManager();

        bool Initialize();
        void Shutdown();

        // --- Project lifecycle ---
        /// Checks existing ancestors without creating them or probing write access.
        /// The result is a snapshot. Creation still checks the destination and owns all writes.
        [[nodiscard]] static ProjectDestination InspectProjectDestination(const std::string& name,
                                                                          std::string_view parentDirectory);
        bool CreateProject(const std::string& projectName, const std::string& parentDirectory,
                           ProjectTemplate templateType = ProjectTemplate::Blank3D,
                           const std::string& description = "");
        bool CreateProjectFromTemplate(const std::string& projectName, const std::string& projectPath,
                                       const std::string& templateName = "EmptyProject");
        /// @brief Open a .sparkproject (or a directory containing one) as the current project.
        /// @param error When non-null: on failure, an actionable reason (a projectFileVersion
        ///        newer than kProjectFileVersion, a damaged document and its unusable .bak, a
        ///        missing file). On success after recovering from the retained
        ///        `<file>.sparkproject.bak`, why the primary was rejected; otherwise cleared.
        /// @return true when the project is open; false leaves the previous project open.
        bool OpenProject(const std::string& sparkprojectPath, std::string* error = nullptr);
        /// @brief Why the most recent OpenProject() failed; empty after a successful open.
        /// @details Callers that did not pass an error string (or that run later, such as the
        ///          startup notification for --project) read the reason here. Each failure is also
        ///          logged as an error. [editor thread]
        const std::string& GetLastOpenError() const noexcept { return m_lastOpenError; }
        /// Last creation failure for the caller's form. Read only after creation completes.
        const std::string& GetLastCreateError() const noexcept { return m_lastCreateError; }
        bool SaveProject();
        /// Called only after the document transition has been accepted. Template metadata is read-only.
        [[nodiscard]] bool ShouldSaveProjectOnExit() const;
        /// @brief Resolve an existing scene only when it remains inside the open project root.
        bool ResolveProjectScenePath(const std::string& scenePath, std::string& resolvedPath) const;
        /// @brief Read and deserialize a contained scene from one verified file handle.
        /// @param error When non-null, set on failure to an actionable reason (containment,
        ///        read failure, or the scene's version/schema rejection).
        bool LoadProjectScene(const std::string& scenePath, ::World& world, std::string& resolvedPath,
                              std::string* error = nullptr) const;
        /// @brief Persist a successfully opened/saved scene as project-relative state.
        /// Rejects missing files and paths outside the current project root.
        bool RecordOpenedScene(const std::string& scenePath);
        void CloseProject();

        bool HasOpenProject() const { return m_hasOpenProject; }
        const ProjectInfo& GetCurrentProject() const { return m_currentProject; }

        /// @brief Process-wide path of the project currently open in the editor.
        ///
        /// Editor panels are factory-created independently of ProjectManager, so
        /// build/cook surfaces use this read-only accessor instead of guessing
        /// the project from the process working directory.
        static std::string GetActiveProjectPath();

        void SetEngineRoot(const std::string& engineRoot)
        {
            m_engineRoot = engineRoot;
            m_templateRootResolved = false;
            m_resolvedTemplateRoot.clear();
        }
        void SetFileCache(Spark::LocalFileCache* cache) { m_fileCache = cache; }

        // --- Recent projects (thread-safe via m_recentProjectsMutex) ---
        std::vector<RecentProject> GetRecentProjects() const
        {
            std::lock_guard<std::mutex> lock(m_recentProjectsMutex);
            return m_recentProjects;
        }
        void RefreshRecentProjects();
        void RemoveRecentProject(const std::string& path);
        void ClearRecentProjects();

        // --- Path helpers ---
        std::string GetProjectAssetsPath() const;
        std::string GetProjectScenesPath() const;
        std::string GetProjectScriptsPath() const;
        std::string GetProjectConfigPath() const;
        std::string GetProjectTempPath() const;
        std::string GetProjectFilePath() const; ///< Full path to .sparkproject file

        // --- Callbacks ---
        using ProjectCallback = std::function<void(const ProjectInfo&)>;
        void SetOnProjectOpened(ProjectCallback cb) { m_onProjectOpened = std::move(cb); }
        void SetOnProjectClosed(ProjectCallback cb) { m_onProjectClosed = std::move(cb); }

        // --- Static helpers ---
        /// [any thread, thread-safe] Static immutable built-in template catalog.
        static std::span<const ProjectTemplateDescriptor> GetProjectTemplateDescriptors() noexcept;
        /// [any thread, thread-safe] Returns nullptr for an invalid enum value.
        static const ProjectTemplateDescriptor* FindProjectTemplateDescriptor(ProjectTemplate t) noexcept;
        /// [any thread, thread-safe] Finds by stable ID or physical package directory.
        static const ProjectTemplateDescriptor* FindProjectTemplateDescriptor(std::string_view identity) noexcept;
        static std::string GetProjectTemplateName(ProjectTemplate t);
        static std::string GetProjectTemplateDescription(ProjectTemplate t);
        static std::string GetEditorDataDirectory(); ///< %APPDATA%/SparkEngine/Editor

      private:
        /// Parses into m_currentProject only after the version and structure checks pass, so a
        /// rejected document never replaces the loaded project. A damaged primary falls back to
        /// its retained .bak; a newer projectFileVersion fails closed without it.
        bool LoadProjectFile(const std::string& sparkprojectPath, std::string* error = nullptr);
        /// Writes through SaveFileDurability::WriteFileAtomically; @p retainBackup keeps the
        /// previous document as `<file>.bak`. It is ignored while the document at the target path
        /// is one LoadProjectFile rejected and recovered from its `.bak`, so the refresh never
        /// replaces the only good copy with the damaged document.
        bool SaveProjectFile(bool retainBackup = true);
        bool IsTemplatePackageFile(const std::string& filePath) const;

        /// @brief Template package root for this session, resolved once and cached.
        /// Empty when no template root could be located.
        const std::string& ResolvedTemplateRoot() const;
        bool CreateProjectFromTemplateInternal(const std::string& projectName, const std::string& projectPath,
                                               const std::string& templateName, const std::string& description,
                                               const std::string& resolvedTemplateRoot);
        bool CreateProjectStructure(const std::string& projectPath, const std::string& projectName,
                                    ProjectTemplate templateType);
        bool CreateDefaultScene(const std::string& scenePath, ProjectTemplate templateType);
        /// OpenProject() without the bookkeeping of m_lastOpenError and the failure log.
        bool TryOpenProject(const std::string& sparkprojectPath, std::string* error);
        /// Adds missing generated build files (never overwrites). Works past MAX_PATH on Windows;
        /// @p error receives the filesystem reason on failure.
        bool EnsureBuildScaffold(const std::string& projectPath, const std::string& projectName,
                                 std::string* error = nullptr);
        void CreateDefaultEditorSettings(const std::string& configPath);
        bool CopyTemplate(const std::string& templatePath, const std::string& destPath, const std::string& projectName);

        void LoadRecentProjectsList();
        void SaveRecentProjectsList();
        void AddToRecentProjects(const std::string& projectName, const std::string& sparkprojectPath);

        std::string GetRecentProjectsFilePath() const;

        std::string m_editorDataDirectory;
        ProjectInfo m_currentProject;
        // The project document is not required to share the display name.
        // Preserve the exact normalized file selected/created so SaveProject()
        // never silently renames a project after loading its metadata.
        std::string m_currentProjectFilePath;
        /// Normalized path of a document LoadProjectFile rejected and loaded from its `.bak`.
        /// Keyed by path, not by the open project, because it describes the file on disk and must
        /// survive the project rollbacks in Open/Create. Cleared by a clean load or a successful
        /// save of that path.
        std::string m_recoveredProjectFilePath;
        /// Reason the last OpenProject() failed; cleared by a successful open.
        std::string m_lastOpenError;
        std::string m_lastCreateError;
        std::vector<RecentProject> m_recentProjects;
        mutable std::mutex m_recentProjectsMutex; ///< Protects m_recentProjects from concurrent access
        std::string m_engineRoot;
        /// Cached result of ResolveTemplateRoot(m_engineRoot). That call walks up to eight ancestor
        /// directories of the executable and runs a directory_iterator over each candidate; the template
        /// root cannot change during a session, and SaveProjectFile() is on the hot path for every scene
        /// open and save, so it is resolved once.
        mutable std::string m_resolvedTemplateRoot;
        mutable bool m_templateRootResolved = false;
        bool m_hasOpenProject = false;
        bool m_isInitialized = false;

        ProjectCallback m_onProjectOpened;
        ProjectCallback m_onProjectClosed;

        Spark::LocalFileCache* m_fileCache = nullptr;

        static std::mutex s_activeProjectMutex;
        static std::string s_activeProjectPath;
    };

} // namespace SparkEditor
