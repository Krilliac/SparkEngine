/**
 * @file GameModuleSelectorProject.cpp
 * @brief Non-executing module discovery and project-specific selection.
 */

#include "GameModuleSelectorPanel.h"
#include "GameModuleSelectorProject.h"
#include "Core/ModuleManager.h"
#include "Core/ProjectManager.h"
#include "Utils/LogMacros.h"

namespace SparkEditor
{
    void GameModuleSelectorPanel::RefreshModuleList()
    {
        SPARK_LOG_DEBUG(Spark::LogCategory::Editor, "GameModuleSelectorPanel: refreshing module list");

        m_needsRefresh = false;
        m_refreshTimer = 0.0f;
        const std::string project = ProjectManager::GetActiveProjectPath();
        if (project != m_scannedProject)
        {
            m_scannedProject = project;
            m_launchSelectionPath.clear();
            m_explicitSelection = false;
            m_modules.clear();
        }

        // Preserve user state and any trusted metadata across refreshes.
        std::vector<ModuleEntry> previous = std::move(m_modules);
        m_modules.clear();

        const std::filesystem::path editorDirectory = LaunchContext::PathFromUtf8(GetEditorExecutableDirectory());
        const auto root = LaunchContext::PathFromUtf8(project);
        auto scanDirectories = LaunchContext::ModuleDiscoveryDirectories(editorDirectory, root);
        // A standalone starter can also ship the game beside spark.modules.json.
        if (!root.empty() && !LaunchContext::SamePath(root, editorDirectory))
        {
            scanDirectories.push_back(LaunchContext::CanonicalPath(root));
        }
        const auto starters = editorDirectory / "Starters";
        if (!root.empty() && LaunchContext::IsPathWithin(starters, editorDirectory))
        {
            scanDirectories.push_back(starters);
        }
        const auto candidates = LaunchContext::DiscoverUniqueModules(
            scanDirectories,
            [&](const std::filesystem::path& directory)
            {
                const bool editor = LaunchContext::SamePath(directory, editorDirectory);
                if (!editor && directory != starters && !LaunchContext::IsPathWithin(directory, root))
                {
                    return std::vector<std::string>{};
                }
                const auto mode = editor && !LaunchContext::SamePath(root, editorDirectory)
                                      ? ModuleManager::DiscoveryMode::ConservativeNameHints
                                      : ModuleManager::DiscoveryMode::CompatibleSidecars;
                auto found = ModuleManager::DiscoverModuleCandidates(LaunchContext::PathToUtf8(directory), mode);
                std::erase_if(found, [&](const std::string& file)
                              { return !LaunchContext::IsPathWithin(LaunchContext::PathFromUtf8(file), directory); });
                return found;
            });

        // Safe enumeration: sidecar validation never maps the library or runs
        // DllMain. The directory set above is fixed and bounded, so
        // project discovery remains cheap enough for the 5-second auto-refresh.
        for (const auto& candidate : candidates)
        {
            ModuleEntry mod;
            mod.path = LaunchContext::PathToUtf8(candidate);
            mod.name = LaunchContext::PathToUtf8(candidate.stem());
            mod.version = "?";
            mod.kindLabel = "?";
            mod.kindKnown = false;

            for (const auto& prev : previous)
            {
                if (prev.path == mod.path)
                {
                    mod = prev;
                    mod.path = LaunchContext::PathToUtf8(candidate);
                    break;
                }
            }

            m_modules.push_back(std::move(mod));
        }

        // Re-resolve the launch selection by path (indices may have shifted).
        // If a module was deleted or moved, clear both forms of selection so
        // neither launch surface can hold a stale DLL path.
        m_launchSelection = -1;
        const auto selected =
            LaunchContext::FindSelectedModuleIndex(candidates, LaunchContext::PathFromUtf8(m_launchSelectionPath));
        if (selected)
        {
            m_launchSelection = static_cast<int>(*selected);
            m_launchSelectionPath = m_modules[*selected].path;
        }
        else
        {
            m_launchSelectionPath.clear();
            m_explicitSelection = false;
        }

        // Previously known metadata is preserved by the path match above.
        // New or rebuilt unloaded DLLs intentionally remain unknown: obtaining
        // ModuleInfo would require calling the C++ factory inside the editor.
    }

    bool GameModuleSelectorPanel::SelectProjectModule(const ProjectInfo& project, std::string& error)
    {
        error.clear();
        const bool hadChoice = m_explicitSelection && m_scannedProject == ProjectManager::GetActiveProjectPath();
        RefreshModuleList();
        if (m_explicitSelection)
        {
            return true;
        }

        m_launchSelection = -1;
        m_launchSelectionPath.clear();
        if (hadChoice)
        {
            error = "The selected build is unavailable. Rebuild it or select another game in Game Module Selector.";
            return false;
        }

        std::vector<std::filesystem::path> paths;
        paths.reserve(m_modules.size());
        for (const ModuleEntry& module : m_modules)
        {
            paths.push_back(LaunchContext::PathFromUtf8(module.path));
        }
        std::filesystem::path starter;
        std::string_view target;
        if (project.hasTemplateIdentity && project.modules.size() == 1)
        {
            if (const auto* descriptor = ProjectManager::FindProjectTemplateDescriptor(project.templateType))
            {
                target = project.modules.front();
                starter = LaunchContext::PathFromUtf8(GetEditorExecutableDirectory()) / "Starters" /
                          ProjectPlay::NativeModule(descriptor->packageDirectory);
            }
        }
        const auto selected =
            ProjectPlay::SelectModule(LaunchContext::PathFromUtf8(m_scannedProject), paths, error, target, starter);
        if (!selected)
        {
            return false;
        }
        m_launchSelection = static_cast<int>(*selected);
        m_launchSelectionPath = m_modules[*selected].path;
        return true;
    }
} // namespace SparkEditor
