/** @file LauncherPaths.h @brief SparkLauncher executable and template path discovery. */
#pragma once

#include <cstddef>
#include <filesystem>
#include <span>
#include <vector>

#include "Core/ProjectManager.h"
#include "LauncherGallery.h"

namespace SparkLauncher
{
    /** @brief Return the absolute path of the running SparkLauncher executable. */
    std::filesystem::path GetLauncherExecutablePath();

    /**
     * @brief Locate project templates for development and installed layouts.
     * @param executablePath Path to the launcher executable.
     * @param currentDirectory Process working directory used by development builds.
     */
    std::filesystem::path FindLauncherTemplatesDirectory(const std::filesystem::path& executablePath,
                                                         const std::filesystem::path& currentDirectory);

    inline constexpr std::size_t kMaxLauncherRecentProjectsBytes = std::size_t{1024} * 1024;
    inline constexpr std::size_t kMaxLauncherRecentProjects = 15;

    /**
     * @brief Read bounded, complete recent-project JSON; drop invalid entries and retain missing projects.
     * Thread affinity: any thread. Inputs are borrowed, results own their strings and move by value.
     * Allocations are bounded by the 1 MiB input and 15 result entries. No shared mutable state.
     */
    [[nodiscard]] std::vector<SparkEditor::RecentProject> ReadLauncherRecentProjects(const std::filesystem::path& file);

    /**
     * @brief Flush a uniquely created sibling .tmp and atomically replace the recent-project document.
     * Thread affinity: any thread; concurrent writers publish complete documents, last replacement wins.
     * Borrows inputs; allocates at most the bounded document. Failure preserves the old file and removes
     * this call's temporary file. Does not retain a backup or provide power-loss directory durability.
     */
    [[nodiscard]] bool WriteLauncherRecentProjects(const std::filesystem::path& file,
                                                   std::span<const SparkEditor::RecentProject> projects);

    /**
     * @brief Find exactly one readable, complete JSON-object .sparkproject in a directory.
     * Any thread; borrows the folder and returns an owning path. Allocates a bounded 4 MiB document.
     * Ambiguous directories, symlinks, and malformed candidates return an empty path.
     */
    [[nodiscard]] std::filesystem::path FindLauncherProjectFile(const std::filesystem::path& folder);

    /// Refresh-time bounded manifest inspection. Borrows inputs, returns a value snapshot.
    /// Any thread, no shared state. Filesystem and JSON allocations are bounded by the 4 MiB manifest.
    [[nodiscard]] ProjectPreview InspectProjectPreview(std::string_view path, std::string_view savedVersion,
                                                       std::string_view expectedVersion);

    /// Any thread, no ownership or allocations. True for finite positive device-pixel extents.
    [[nodiscard]] bool IsLauncherExtentUsable(float width, float height) noexcept;
    /// Any thread, no ownership or allocations. Invalid DPI factors become 1; finite factors clamp to [0.75, 3].
    [[nodiscard]] float SanitizeLauncherScale(float scale) noexcept;
} // namespace SparkLauncher
