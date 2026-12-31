/**
 * @file LauncherApp.cpp
 * @brief Standalone SparkLauncher state, actions and editor-spawn logic (drawing is in LauncherViews.cpp).
 * @author Spark Engine Team
 * @date 2025
 */

#include "LauncherApp.h"

#include "Utils/FolderDialog.h"

#include <imgui.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <filesystem>
#include <functional>
#include <future>
#include <system_error>
#include <utility>

namespace fs = std::filesystem;

namespace SparkLauncher
{
    namespace
    {
        // Copies all of @p text or nothing: truncating UTF-8 could split a character
        // and leave the buffer undecodable.
        template <std::size_t N> bool CopyWhole(const std::string& text, char (&buffer)[N])
        {
            if (text.size() >= N)
            {
                return false;
            }
            std::memcpy(buffer, text.c_str(), text.size() + 1);
            return true;
        }
    } // namespace

    // The worker has no UI or backend dependencies. Only the phase is read before future::get().
    struct LauncherApp::Creation
    {
        std::atomic<const char*> phase{"Step 1 of 4   Checking the template and destination"};
        TemplateScenePreview preview;
        NewProjectValidation validation;
        RecentHistory::List projects;
        fs::path projectFile;
        std::string error;
        std::future<void> work;

        void Run(SparkEditor::ProjectManager& manager, const NewProjectForm& form, const fs::path& templates,
                 const std::string& directory, const fs::path& recentFile, const RecentHistory::List& cached)
        {
            // Never authorize writes from a gallery snapshot. Both source and destination can change.
            const auto folder = PathFromUtf8(directory);
            if (!folder)
            {
                preview.blockingError = "Choose a template with a valid UTF-8 folder name.";
            }
            else
            {
                preview = InspectTemplateScene(templates / *folder);
            }
            validation = NewProjectValidation::Inspect(form, preview);
            if (!validation.IsValid())
            {
                return;
            }

            projects = RecentHistory::Snapshot(recentFile, cached);
            phase = "Step 2 of 4   Creating the project from the template";
            const auto& root = validation.projectRoot;
            if (!manager.CreateProjectFromTemplate(form.name, PathToUtf8(root), directory))
            {
                error = manager.GetLastCreateError();
                if (!error.empty())
                {
                    error += "\n";
                }
                error += "Recheck the template and choose a writable parent folder before trying again.";
                return;
            }

            phase = "Step 3 of 4   Checking the project file and updating recent projects";
            auto filename = root.filename();
            filename += ".sparkproject";
            projectFile = root / filename;
            std::error_code ec;
            if (!fs::is_regular_file(fs::symlink_status(projectFile, ec)) || ec)
            {
                error = "The project folder was created. Check the missing or unreadable file at " +
                        PathToUtf8(projectFile) + " before opening it from Projects.";
            }
            // Finish merging history even if the window closes while the project is being copied.
            RecentHistory::RecordOpen(projects, manager);
            if (!WriteLauncherRecentProjects(recentFile, projects))
            {
                std::fprintf(stderr, "SparkLauncher: could not save recent projects\n");
            }
        }
    };

    LauncherApp::LauncherApp() = default;
    LauncherApp::~LauncherApp()
    {
        if (m_creation && m_creation->work.valid())
        {
            m_creation->work.wait();
        }
    }

    bool LauncherApp::Initialize()
    {
        if (m_creation)
        {
            return false;
        }
        m_projectManager = std::make_unique<SparkEditor::ProjectManager>();
        if (!m_projectManager->Initialize())
        {
            ReportStatus("Failed to initialize ProjectManager", true);
            return false;
        }
        m_engineDirectory = PathToUtf8(GetLauncherExecutablePath().parent_path());
        const auto recentDirectory = PathFromUtf8(SparkEditor::ProjectManager::GetEditorDataDirectory());
        if (recentDirectory)
        {
            m_recentProjectsFile = *recentDirectory / "RecentProjects.json";
        }
        LoadTemplates();
        DefaultNewProjectLocation();
        RefreshRecentProjects();
        return true;
    }

    void LauncherApp::LoadTemplates()
    {
        m_templates.clear();
        m_selectedTemplate = 0;
        m_viewState.templateNavigation.selected = -1;
        const fs::path templatesDir = FindLauncherTemplatesDirectory(GetLauncherExecutablePath(), fs::current_path());
        if (templatesDir.empty())
        {
            return;
        }
        // ProjectManager normally runs its own search (including SPARK_ENGINE_ROOT).
        // Always materialize the package the gallery actually discovered.
        m_templatesDirectory = templatesDir;
        m_projectManager->SetEngineRoot(PathToUtf8(m_templatesDirectory));
        // The error_code forms: a directory that cannot be listed, or an entry whose type cannot
        // be read, ends or skips the scan instead of throwing out of Initialize.
        std::error_code error;
        for (fs::directory_iterator it(templatesDir, error), end; !error && it != end; it.increment(error))
        {
            std::error_code typeError;
            if (!it->is_directory(typeError) || typeError)
            {
                continue;
            }
            auto entry = ReadTemplateEntry(it->path());
            if (entry)
            {
                m_templates.push_back(std::move(*entry));
            }
        }
        std::sort(m_templates.begin(), m_templates.end(),
                  [](const TemplateEntry& a, const TemplateEntry& b) { return a.displayName < b.displayName; });
        RefreshTemplatePreview();
    }

    void LauncherApp::DefaultNewProjectLocation()
    {
#ifdef _WIN32
        const char* home = std::getenv("USERPROFILE");
#else
        const char* home = std::getenv("HOME");
#endif
        // getenv returns active-code-page text on Windows, which fs::path(const char*)
        // decodes; the ImGui buffer holds UTF-8.
        fs::path base = home ? fs::path(home) / "SparkProjects" : fs::current_path();
        if (!CopyWhole(PathToUtf8(base), m_form.location))
        {
            m_form.location[0] = '\0';
        }
    }

    void LauncherApp::DrawUI()
    {
        if (m_creation)
        {
            PollCreation();
            if (!m_shouldClose)
            {
                DrawLauncher(*this);
            }
            return;
        }
        // Another window may have created, moved or deleted projects while the launcher was in
        // the background: re-check the cached list when focus comes back.
        const bool focusLost = ImGui::GetIO().AppFocusLost;
        if (m_appFocusLost && !focusLost)
        {
            RefreshRecentProjects();
            m_previewCache.Clear();
            if (m_activeView == LauncherView::NewProject)
            {
                LoadTemplatePreview();
            }
        }
        m_appFocusLost = focusLost;

        DrawLauncher(*this);
    }

    void LauncherApp::ReportStatus(std::string message, bool isError)
    {
        m_statusMessage = std::move(message);
        m_statusIsError = isError;
        m_statusTime = std::chrono::steady_clock::now();
    }

    void LauncherApp::SetActiveView(LauncherView view)
    {
        if (!m_creation && m_activeView != view)
        {
            m_activeView = view;
            if (m_activeView == LauncherView::NewProject)
            {
                LoadTemplatePreview();
            }
        }
    }

    void LauncherApp::ClearStatus()
    {
        m_statusMessage.clear();
        m_statusIsError = false;
    }

    void LauncherApp::RefreshRecentProjects()
    {
        m_viewState.projectNavigation.selected = -1;
        m_recentProjects = ReadLauncherRecentProjects(m_recentProjectsFile);
        RefreshProjectPreviews();
    }

    void LauncherApp::RefreshProjectPreviews()
    {
        m_projectPreviews.clear();
        m_projectPreviews.reserve(m_recentProjects.size());
        const SparkEditor::EngineVersion version{EDITOR_VERSION_MAJOR, EDITOR_VERSION_MINOR, EDITOR_VERSION_PATCH};
        const std::string expected = version.ToString();
        for (auto& project : m_recentProjects)
        {
            const ProjectPreview preview = InspectProjectPreview(project.path, project.engineVersion, expected);
            project.valid = preview.health == ProjectHealth::Healthy || preview.health == ProjectHealth::SdkMismatch;
            m_projectPreviews.push_back(preview);
        }
    }

    bool LauncherApp::OpenAndRemember(const std::string& path, const std::string& originalPath)
    {
        if (m_creation)
        {
            return false;
        }
        auto projects = RecentHistory::Snapshot(m_recentProjectsFile, m_recentProjects);
        if (!m_projectManager->OpenProject(path))
        {
            ReportStatus("Failed to open " + path, true);
            return false;
        }
        if (!originalPath.empty() && originalPath != path)
        {
            m_projectManager->RemoveRecentProject(originalPath);
            RecentHistory::Erase(projects, originalPath);
        }
        RememberCurrentProject(std::move(projects));
        return true;
    }

    void LauncherApp::RememberCurrentProject(RecentHistory::List projects)
    {
        RecentHistory::RecordOpen(projects, *m_projectManager);
        m_viewState.projectNavigation.selected = -1;
        m_recentProjects = std::move(projects);
        RefreshProjectPreviews();
        PersistRecentProjects();
    }

    void LauncherApp::PersistRecentProjects()
    {
        if (!WriteLauncherRecentProjects(m_recentProjectsFile, m_recentProjects))
        {
            std::fprintf(stderr, "SparkLauncher: could not save recent projects\n");
        }
    }

    void LauncherApp::OpenExistingProject()
    {
        std::string folder;
        if (!SparkEditor::Utils::BrowseForFolder(folder, "Select Project Folder"))
        {
            return;
        }
        const auto folderPath = PathFromUtf8(folder);
        if (!folderPath)
        {
            ReportStatus(folderPath.error(), true);
            return;
        }
        // A project directory contains a single .sparkproject file.
        const fs::path chosen = FindLauncherProjectFile(*folderPath);
        if (chosen.empty())
        {
            ReportStatus("No .sparkproject file found in " + folder, true);
        }
        else if (OpenAndRemember(PathToUtf8(chosen)))
        {
            SpawnTarget(chosen, LaunchTarget::Editor);
        }
    }

    void LauncherApp::OpenRecentProject(const SparkEditor::RecentProject& project, LaunchTarget target)
    {
        const SparkEditor::EngineVersion version{EDITOR_VERSION_MAJOR, EDITOR_VERSION_MINOR, EDITOR_VERSION_PATCH};
        const auto preview = InspectProjectPreview(project.path, project.engineVersion, version.ToString());
        if (preview.health != ProjectHealth::Healthy && preview.health != ProjectHealth::SdkMismatch)
        {
            ReportStatus(std::string(ProjectHealthLabel(preview.health)) + ": " + project.path, true);
            RefreshRecentProjects();
            return;
        }
        // ProjectManager stores recent-project paths as UTF-8 text.
        auto projectFile = PathFromUtf8(project.path);
        if (!projectFile)
        {
            ReportStatus(projectFile.error() + ": " + project.path, true);
            return;
        }
        if (target == LaunchTarget::Editor && !OpenAndRemember(project.path))
        {
            RefreshRecentProjects();
            return;
        }
        SpawnTarget(*projectFile, target);
        if (target != LaunchTarget::Editor)
        {
            RefreshRecentProjects();
        }
    }

    void LauncherApp::LocateRecentProject(const SparkEditor::RecentProject& project)
    {
        // Refresh replaces the vector that may own the supplied reference.
        const std::string originalPath = project.path;
        const std::string projectName = project.name;
        std::string folder;
        if (!SparkEditor::Utils::BrowseForFolder(folder, "Locate Project Folder"))
        {
            return;
        }
        const auto folderPath = PathFromUtf8(folder);
        if (!folderPath)
        {
            ReportStatus(folderPath.error(), true);
            return;
        }
        const fs::path chosen = FindLauncherProjectFile(*folderPath);
        if (chosen.empty())
        {
            ReportStatus("No .sparkproject file found in " + folder, true);
            return;
        }
        const std::string chosenText = PathToUtf8(chosen);
        if (OpenAndRemember(chosenText, originalPath))
        {
            ReportStatus("Located " + projectName + " at " + chosenText, false);
        }
    }

    void LauncherApp::RemoveRecentProject(const std::string& path)
    {
        if (m_creation)
        {
            return;
        }
        auto projects = RecentHistory::Snapshot(m_recentProjectsFile, m_recentProjects);
        m_projectManager->RemoveRecentProject(path);
        RecentHistory::Erase(projects, path);
        m_viewState.projectNavigation.selected = -1;
        m_recentProjects = std::move(projects);
        RefreshProjectPreviews();
        PersistRecentProjects();
    }

    void LauncherApp::SelectTemplate(int index)
    {
        if (!m_creation && index >= 0 && index < static_cast<int>(m_templates.size()) && index != m_selectedTemplate)
        {
            m_selectedTemplate = index;
            m_viewState.projectError.clear();
            LoadTemplatePreview();
        }
    }

    void LauncherApp::RefreshTemplatePreview()
    {
        m_viewState.projectError.clear();
        m_previewCache.Clear();
        LoadTemplatePreview();
    }

    void LauncherApp::LoadTemplatePreview()
    {
        m_scenePreview = {};
        if (m_selectedTemplate < 0 || static_cast<std::size_t>(m_selectedTemplate) >= m_templates.size())
        {
            return;
        }
        const auto folder = PathFromUtf8(m_templates[static_cast<std::size_t>(m_selectedTemplate)].directoryName);
        if (!folder)
        {
            m_scenePreview.blockingError = "Choose a template with a valid UTF-8 folder name.";
            return;
        }
        m_scenePreview = m_previewCache.Get(m_templatesDirectory / *folder);
    }

    NewProjectValidation LauncherApp::ValidateNewProject() const
    {
        return NewProjectValidation::Inspect(m_form, m_scenePreview);
    }

    void LauncherApp::BrowseNewProjectLocation()
    {
        std::string folder;
        if (SparkEditor::Utils::BrowseForFolder(folder, "Select Parent Folder"))
        {
            m_viewState.projectError.clear();
            if (!CopyWhole(folder, m_form.location))
            {
                m_form.location[0] = '\0';
                m_viewState.focusProjectLocation = true;
                m_viewState.projectError = "Choose a shorter folder path for this project.";
            }
        }
    }

    void LauncherApp::CreateNewProject()
    {
        if (m_creation || m_selectedTemplate < 0 || static_cast<std::size_t>(m_selectedTemplate) >= m_templates.size())
        {
            return;
        }
        ClearStatus();
        m_viewState.projectError.clear();
        m_previewCache.Clear();
        try
        {
            auto creation = std::make_unique<Creation>();
            const auto& directory = m_templates[static_cast<std::size_t>(m_selectedTemplate)].directoryName;
            // std::async copies the inputs. The manager alone is lent to the task until get() or shutdown.
            creation->work =
                std::async(std::launch::async, &Creation::Run, creation.get(), std::ref(*m_projectManager), m_form,
                           m_templatesDirectory, directory, m_recentProjectsFile, m_recentProjects);
            m_creation = std::move(creation);
        }
        catch (const std::exception& exception)
        {
            m_viewState.projectError = std::string("Could not start creation. Try again. ") + exception.what();
        }
    }

    const char* LauncherApp::CreationProgress() const noexcept
    {
        return m_creation ? m_creation->phase.load() : nullptr;
    }

    void LauncherApp::ShowCreatedProject(std::string error)
    {
        m_recentProjects = std::move(m_creation->projects);
        RefreshProjectPreviews();
        m_viewState.search = {};
        m_viewState.projectCategory = GalleryCategory::All;
        m_viewState.projectNavigation = {};
        m_viewState.hideMissing = false;
        m_activeView = LauncherView::Projects;
        ReportStatus(std::move(error), true);
    }

    void LauncherApp::PollCreation()
    {
        auto& task = *m_creation;
        if (!task.work.valid())
        {
            // The project is committed. A launch failure must retry Open, never submit the copy again.
            if (!SpawnTarget(task.projectFile, LaunchTarget::Editor))
            {
                ShowCreatedProject("Project created at " + PathToUtf8(task.projectFile) + ". " + m_statusMessage +
                                   ". Choose Open to try launching again.");
            }
            m_creation.reset();
            return;
        }
        if (task.work.wait_for(std::chrono::seconds::zero()) != std::future_status::ready)
        {
            return;
        }
        try
        {
            task.work.get();
            m_scenePreview = std::move(task.preview);
            const auto& validation = task.validation;
            if (validation.IsValid() && task.error.empty())
            {
                // Present this phase before the UI thread asks the OS to start SparkEditor.
                task.phase = "Step 4 of 4   Opening SparkEditor";
                return;
            }
            m_viewState.focusProjectName = !validation.nameError.empty();
            m_viewState.focusProjectLocation = !m_viewState.focusProjectName && !validation.locationError.empty();
            m_viewState.projectError = task.error.empty() ? validation.templateError : std::move(task.error);
        }
        catch (const std::exception& exception)
        {
            m_viewState.projectError = std::string("Check the project folder before trying again. ") + exception.what();
        }
        catch (...)
        {
            m_viewState.projectError = "Creation stopped unexpectedly. Check the project folder before trying again.";
        }
        if (!task.projectFile.empty())
        {
            ShowCreatedProject(std::exchange(m_viewState.projectError, {}));
        }
        m_creation.reset();
    }

    bool LauncherApp::SpawnTarget(const fs::path& projectFile, LaunchTarget target)
    {
        // This runs inside the ImGui frame with nothing above it to catch: a
        // filesystem or encoding exception from an unusual project path must end as a
        // status message, not std::terminate.
        try
        {
            const fs::path ownPath = GetLauncherExecutablePath();
            if (ownPath.empty())
            {
                ReportStatus("Could not determine launcher path", true);
                return false;
            }
            auto request = BuildLaunchRequest(ownPath.parent_path(), projectFile, target);
            if (!request)
            {
                ReportStatus(request.error(), true);
                return false;
            }
            auto launched = LaunchDetached(*request);
            if (!launched)
            {
                ReportStatus(launched.error(), true);
                return false;
            }
        }
        catch (const std::exception& exception)
        {
            ReportStatus(std::string("Could not launch ") + LaunchTargetName(target) + ": " + exception.what(), true);
            return false;
        }
        ReportStatus(std::string(LaunchTargetName(target)) + " started", false);
        m_shouldClose = target != LaunchTarget::DedicatedServer;
        return true;
    }
} // namespace SparkLauncher
