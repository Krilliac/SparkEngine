/// @file ViewportHud.h
/// Pure labels and shared snapping increments for the Scene View toolbar and gizmos.
#pragma once

#include <cmath>
#include <cstdio>

namespace SparkEditor
{
    enum class ViewportTool
    {
        Move,
        Rotate,
        Scale
    };

    inline constexpr float kRotationSnapDegrees = 15.0f;
    inline constexpr float kScaleSnap = 0.1f;

    struct ViewportHud
    {
        const char* tool = "Translate";
        char snap[48] = "Snap off";
        char camera[48] = "Speed --";
        char timing[64] = "-- FPS  /  -- ms";
    };

    inline ViewportHud FormatViewportHud(ViewportTool tool, bool snap, float step, float speed, float fps)
    {
        ViewportHud hud;
        switch (tool)
        {
        case ViewportTool::Move:
            if (snap && std::isfinite(step) && step > 0.0f)
            {
                std::snprintf(hud.snap, sizeof(hud.snap), "Grid %.3g m", static_cast<double>(step));
            }
            break;
        case ViewportTool::Rotate:
            hud.tool = "Rotate";
            if (snap)
            {
                std::snprintf(hud.snap, sizeof(hud.snap), "Angle %.0f deg", static_cast<double>(kRotationSnapDegrees));
            }
            break;
        case ViewportTool::Scale:
            hud.tool = "Scale";
            if (snap)
            {
                std::snprintf(hud.snap, sizeof(hud.snap), "Step %.1f", static_cast<double>(kScaleSnap));
            }
            break;
        }
        if (std::isfinite(speed) && speed > 0.0f)
        {
            std::snprintf(hud.camera, sizeof(hud.camera), "Speed %.1f m/s", static_cast<double>(speed));
        }
        if (std::isfinite(fps) && fps > 0.0f)
        {
            std::snprintf(hud.timing, sizeof(hud.timing), "%.0f FPS  /  %.1f ms", static_cast<double>(fps),
                          1000.0 / static_cast<double>(fps));
        }
        return hud;
    }
} // namespace SparkEditor
