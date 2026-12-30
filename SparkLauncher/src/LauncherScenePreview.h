/**
 * @file LauncherScenePreview.h
 * @brief A read-only schematic of the scene copied into a new project.
 */
#pragma once

#include <cstddef>
#include <filesystem>
#include <string>
#include <vector>

namespace SparkLauncher
{
    enum class SceneMarker
    {
        Mesh,
        Light,
        Camera,
        Other
    };

    struct ScenePoint
    {
        std::string name;
        SceneMarker marker;
        float x;
        float up; ///< Y in side view or Z in plan view.
    };

    struct TemplateScenePreview
    {
        std::string scene;
        std::string blockingError; ///< A required package input is missing or unsuitable for copying.
        std::string warning;       ///< A limited preview never disallows project creation.
        bool sideView = false;
        bool hasLayout = false; ///< An empty entities array is a valid, intentionally blank layout.
        std::size_t entityCount = 0;
        std::vector<ScenePoint> roots; ///< Root transforms only. Child coordinates are local to their parent.
    };

    /// UI thread on selection, explicit refresh and submit. Bounded synchronous reads, owning return value.
    /// Uses the same built-in descriptor as ProjectManager and the package document for other templates.
    [[nodiscard]] TemplateScenePreview InspectTemplateScene(const std::filesystem::path& package);
} // namespace SparkLauncher
