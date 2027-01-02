/**
 * @file LauncherScenePreview.h
 * @brief A read-only schematic of the scene copied into a new project.
 */
#pragma once

#include <cstddef>
#include <cstdint>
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

    /// Any thread. Bounded synchronous reads, owning return value. Always reads fresh on submit.
    /// Uses the same built-in descriptor as ProjectManager and the package document for other templates.
    [[nodiscard]] TemplateScenePreview InspectTemplateScene(const std::filesystem::path& package);

    /// UI thread only. Cache up to 16 parsed layouts for gallery navigation. Recheck path safety
    /// and scene metadata on selection. Explicit rechecks clear the cache, submission bypasses it.
    class TemplatePreviewCache
    {
      public:
        [[nodiscard]] TemplateScenePreview Get(const std::filesystem::path& package);
        void Clear() { m_entries.clear(); }

      private:
        struct Entry
        {
            std::filesystem::path package;
            std::filesystem::file_time_type modified;
            std::uintmax_t bytes;
            TemplateScenePreview preview;
        };
        std::vector<Entry> m_entries;
    };
} // namespace SparkLauncher
