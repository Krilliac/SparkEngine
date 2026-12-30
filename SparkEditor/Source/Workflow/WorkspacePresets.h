/// @file WorkspacePresets.h
/// Immutable panel assignments and pixel budgets for explicit workspace changes.
#pragma once

#include "SparkUI/WorkspaceLayout.h"

namespace SparkEditor
{
    struct WorkspacePreset
    {
        const char* name;
        const char* center;
        const char* right;
        const char* bottom;
        std::array<float, 3> columns; // hierarchy, document, inspector
        std::array<float, 2> rows;    // document, tools

        [[nodiscard]] constexpr bool Shows(std::string_view key) const noexcept
        {
            return key == "Hierarchy" || key == center || key == right || key == bottom;
        }
    };

    inline constexpr std::array<WorkspacePreset, 4> kWorkspacePresets{{
        {"Scene Authoring", "SceneView", "Inspector", "AssetBrowser", {18, 60, 22}, {75, 25}},
        {"Material & LookDev", "MaterialEditor", "Inspector", "AssetBrowser", {16, 56, 28}, {70, 30}},
        {"Level Streaming & World", "SceneView", "LevelStreaming", "AssetBrowser", {20, 50, 30}, {78, 22}},
        {"Gameplay & Profiling", "GameView", "Inspector", "Profiler", {16, 62, 22}, {62, 38}},
    }};

    struct WorkspaceExtents
    {
        float left, right, bottom;
    };

    /// Input excludes the fixed toolbar and splitters. Refuse impossible layouts so the
    /// caller can use the existing compact dock policy on small displays.
    [[nodiscard]] inline std::optional<WorkspaceExtents> MeasureWorkspace(const WorkspacePreset& preset,
                                                                          Spark::Ui::OverlayRect area, float scale)
    {
        const auto columns = Spark::Ui::FitPanes(area, false, preset.columns, {220 * scale, 320 * scale, 280 * scale});
        const auto rows = Spark::Ui::FitPanes(area, true, preset.rows, {200 * scale, 160 * scale});
        if (!columns || !rows)
        {
            return std::nullopt;
        }
        return WorkspaceExtents{(*columns)[0], (*columns)[2], (*rows)[1]};
    }
} // namespace SparkEditor
