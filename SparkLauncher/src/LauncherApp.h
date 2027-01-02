/**
 * @file LauncherApp.h
 * @brief Standalone SparkLauncher — project browser that spawns SparkEditor.
 * @author Spark Engine Team
 * @date 2025
 *
 * LauncherApp owns the launcher's state (recent projects, templates, the New Project form, the
 * status message, the active page) and performs every action. LauncherViews draws that state.
 *
 * Thread affinity: public API on the UI thread only. The single creation task borrows the
 * launcher's ProjectManager exclusively until completion. LauncherApp joins it on close. The
 * references its accessors return stay valid until the next call that refreshes that state.
 */

#pragma once

#include "Core/ProjectManager.h"
#include "LauncherPaths.h"
#include "LauncherProcess.h"
#include "LauncherScenePreview.h"
#include "LauncherTemplates.h"
#include "LauncherViews.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cwctype>
#include <filesystem>
#include <memory>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace SparkLauncher
{
    // Shared with headless tests: ProjectManager writes its own cached list during
    // each operation, so capture other windows' changes before calling it.
    namespace RecentHistory
    {
        using List = std::vector<SparkEditor::RecentProject>;

        inline List Snapshot(const std::filesystem::path& file, const List& cached)
        {
            std::error_code ec;
            return std::filesystem::is_regular_file(file, ec) ? ReadLauncherRecentProjects(file) : cached;
        }

        inline void Erase(List& projects, const std::string& path)
        {
            const auto key = [](const std::string& text)
            {
                namespace fs = std::filesystem;
                const auto native = PathFromUtf8(text);
                if (!native)
                {
                    return fs::path{};
                }
                std::error_code ec;
                const auto absolute = fs::absolute(*native, ec);
                const auto canonical = ec ? *native : fs::weakly_canonical(absolute, ec);
                auto normalized = (ec ? *native : canonical).lexically_normal();
#if defined(_WIN32)
                auto wide = normalized.wstring();
                std::transform(wide.begin(), wide.end(), wide.begin(),
                               [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
                return fs::path(std::move(wide));
#else
                return normalized;
#endif
            };
            const auto target = key(path);
            std::erase_if(projects, [&](const auto& entry)
                          { return entry.path == path || (!target.empty() && key(entry.path) == target); });
        }

        inline void RecordOpen(List& projects, const SparkEditor::ProjectManager& manager)
        {
            const auto& current = manager.GetCurrentProject();
            SparkEditor::RecentProject opened{};
            // The manager preserves the normalized document path even when its
            // filename differs from the project's display name.
            const auto file = PathFromUtf8(manager.GetProjectFilePath());
            if (!file)
            {
                return;
            }
            opened.path = PathToUtf8(file->lexically_normal());
            opened.name = current.name.empty() ? PathToUtf8(file->stem()) : current.name;
            opened.engineVersion = current.engineVersion;
            if (opened.engineVersion.empty())
            {
                const SparkEditor::EngineVersion version{EDITOR_VERSION_MAJOR, EDITOR_VERSION_MINOR,
                                                         EDITOR_VERSION_PATCH};
                opened.engineVersion = version.ToString();
            }
            opened.lastOpened = static_cast<std::uint64_t>(
                std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch())
                    .count());
            opened.valid = true;
            Erase(projects, opened.path);
            projects.insert(projects.begin(), std::move(opened));
            if (projects.size() > kMaxLauncherRecentProjects)
            {
                projects.resize(kMaxLauncherRecentProjects);
            }
        }
    } // namespace RecentHistory

    /// @brief Page shown in the content area; the left rail selects it.
    enum class LauncherView
    {
        Projects,
        NewProject
    };

    /// @brief UTF-8 text buffers of the New Project form, bound to ImGui inputs.
    struct NewProjectForm
    {
        char name[256] = "MyProject";
        char location[1024] = "";
    };

    /// @brief Live validation of the New Project form, recomputed from the buffers every frame.
    struct NewProjectValidation : SparkEditor::ProjectDestination
    {
        std::string templateError; ///< Missing required files for the selected template.

        [[nodiscard]] static NewProjectValidation Inspect(const NewProjectForm& form,
                                                          const TemplateScenePreview& preview)
        {
            return {SparkEditor::ProjectManager::InspectProjectDestination(form.name, form.location),
                    preview.blockingError};
        }

        [[nodiscard]] bool IsValid() const { return ProjectDestination::IsValid() && templateError.empty(); }
        [[nodiscard]] const std::string& FirstError() const
        {
            return ProjectDestination::FirstError().empty() ? templateError : ProjectDestination::FirstError();
        }
    };

    class LauncherApp
    {
      public:
        LauncherApp();
        ~LauncherApp();

        /// @brief Initialize the ProjectManager, templates, form defaults and the recent list.
        /// @return False with StatusMessage() set when the ProjectManager cannot start.
        bool Initialize();
        /// @brief Draw one frame (refreshes the recent list when the window regains focus).
        void DrawUI();
        bool ShouldClose() const { return m_shouldClose; }

        // --- status ---
        /// @brief Latest action result; empty when there is nothing to report.
        const std::string& StatusMessage() const { return m_statusMessage; }
        bool StatusIsError() const { return m_statusIsError; }
        /// @brief When the current status message was set.
        std::chrono::steady_clock::time_point StatusTime() const { return m_statusTime; }
        /// @brief Report an action result in the status banner.
        void ReportStatus(std::string message, bool isError);
        /// @brief Remove the status banner.
        void ClearStatus();

        // --- pages ---
        LauncherView ActiveView() const { return m_activeView; }
        void SetActiveView(LauncherView view);
        LauncherViewState& ViewState() { return m_viewState; }
        /// @brief UTF-8 path of the directory holding the launcher (the engine install).
        const std::string& EngineDirectory() const { return m_engineDirectory; }

        // --- recent projects ---
        /// @brief Recent projects as of the last refresh or launcher action.
        const std::vector<SparkEditor::RecentProject>& RecentProjects() const { return m_recentProjects; }
        /// Refresh snapshot, returned by value. UI thread only, no allocation.
        [[nodiscard]] ProjectPreview RecentProjectPreview(std::size_t index) const
        {
            return index < m_projectPreviews.size() ? m_projectPreviews[index] : ProjectPreview{};
        }
        /// @brief Re-check which recent projects still exist and reload the cache.
        void RefreshRecentProjects();
        /// @brief Browse for a project folder, open it and start the editor on it.
        void OpenExistingProject();
        /// @brief Start @p target for a recent project (the editor also opens it in the ProjectManager).
        void OpenRecentProject(const SparkEditor::RecentProject& project, LaunchTarget target);
        /// @brief Browse for the new folder of a missing recent project and replace its entry.
        void LocateRecentProject(const SparkEditor::RecentProject& project);
        /// @brief Remove @p path from the recent list (files on disk are not touched).
        void RemoveRecentProject(const std::string& path);

        // --- new project ---
        const std::vector<TemplateEntry>& Templates() const { return m_templates; }
        int SelectedTemplate() const { return m_selectedTemplate; }
        /// @brief Select template @p index; out-of-range indices are ignored.
        void SelectTemplate(int index);
        /// UI thread. The returned snapshot is replaced on selection, recheck and submit.
        const TemplateScenePreview& SelectedScenePreview() const { return m_scenePreview; }
        /// Explicit recheck. Discard retained layouts even if file timestamps have not changed.
        void RefreshTemplatePreview();
        NewProjectForm& Form() { return m_form; }
        /// @brief Validate the form buffers (encoding, required fields, name characters, collisions).
        [[nodiscard]] NewProjectValidation ValidateNewProject() const;
        /// @brief Browse for the parent folder of the new project.
        void BrowseNewProjectLocation();
        /// @brief Submit once. DrawUI polls for completion and launches the editor on success.
        void CreateNewProject();
        /// @brief Current operation, or nullptr while idle. UI actions are suspended during creation.
        [[nodiscard]] const char* CreationProgress() const noexcept;

      private:
        struct Creation;
        void PollCreation();
        void ShowCreatedProject(std::string error);
        void LoadTemplates();
        void LoadTemplatePreview();
        void RefreshProjectPreviews();
        void DefaultNewProjectLocation();
        bool OpenAndRemember(const std::string& path, const std::string& originalPath = {});
        void RememberCurrentProject(RecentHistory::List projects);
        /// UI thread; atomically write the launcher's merged history.
        void PersistRecentProjects();
        /** Build and start @p target for @p projectFile. Reports every failure in the status line; never throws. */
        bool SpawnTarget(const std::filesystem::path& projectFile, LaunchTarget target);

        std::unique_ptr<SparkEditor::ProjectManager> m_projectManager;
        std::vector<SparkEditor::RecentProject> m_recentProjects;
        std::vector<ProjectPreview> m_projectPreviews;
        std::filesystem::path m_recentProjectsFile;
        std::filesystem::path m_templatesDirectory;
        TemplateScenePreview m_scenePreview;
        TemplatePreviewCache m_previewCache;
        std::vector<TemplateEntry> m_templates;
        int m_selectedTemplate = 0;
        NewProjectForm m_form;

        std::string m_engineDirectory;
        std::string m_statusMessage;
        bool m_statusIsError = false;
        std::chrono::steady_clock::time_point m_statusTime{};
        bool m_shouldClose = false;
        bool m_appFocusLost = false;
        LauncherView m_activeView = LauncherView::Projects;
        LauncherViewState m_viewState;
        std::unique_ptr<Creation> m_creation;
    };
} // namespace SparkLauncher
