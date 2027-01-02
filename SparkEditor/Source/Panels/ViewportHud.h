/// @file ViewportHud.h
/// Pure labels and shared snapping increments for the Scene View toolbar and gizmos.
#pragma once

#include <cstdint>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <limits>
#include <optional>
#include <span>

namespace SparkEditor
{
    enum class ViewportTool : std::uint8_t
    {
        Move,
        Rotate,
        Scale
    };

    inline constexpr float kRotationSnapDegrees = 15.0f;
    inline constexpr float kScaleSnap = 0.1f;

    enum class GridSeries : std::uint8_t
    {
        Binary,
        Decimal
    };

    /// A table avoids accumulating floating-point error on repeated up/down steps.
    inline constexpr std::array kBinaryGrid{0.0625f, 0.125f, 0.25f, 0.5f, 1.f, 2.f, 4.f, 8.f, 16.f, 32.f, 64.f};
    inline constexpr std::array kDecimalGrid{0.01f, 0.02f, 0.05f, 0.1f, 0.2f, 0.5f, 1.f,
                                             2.f,   5.f,   10.f,  20.f, 50.f, 100.f};

    [[nodiscard]] constexpr std::span<const float> GridSteps(GridSeries series) noexcept
    {
        if (series == GridSeries::Binary)
        {
            return kBinaryGrid;
        }
        if (series == GridSeries::Decimal)
        {
            return kDecimalGrid;
        }
        return {};
    }

    [[nodiscard]] inline std::optional<float> StepGrid(float current, GridSeries series, int direction) noexcept
    {
        const auto steps = GridSteps(series);
        const auto it = std::find(steps.begin(), steps.end(), current);
        if (it == steps.end())
        {
            return std::nullopt;
        }
        if (direction < 0 && it != steps.begin())
        {
            return *(it - 1);
        }
        if (direction > 0 && it + 1 != steps.end())
        {
            return *(it + 1);
        }
        return current;
    }

    [[nodiscard]] inline float ClampAngleSnap(float degrees) noexcept
    {
        return std::isfinite(degrees) ? std::clamp(degrees, 1.0f, 180.0f) : kRotationSnapDegrees;
    }

    struct CameraBookmark
    {
        std::array<float, 3> eye, target;
    };

    struct CameraOrbit
    {
        float yaw, pitch, distance;
    };

    /// Matches ComputeCameraMatrices' left-handed orbit. Use doubles before subtraction
    /// to reject unrepresentable distances and coincident points without overflowing float.
    [[nodiscard]] inline std::optional<CameraOrbit> BookmarkOrbit(const CameraBookmark& view) noexcept
    {
        const auto difference = [&](std::size_t i) { return static_cast<double>(view.target[i]) - view.eye[i]; };
        const double x = difference(0), y = difference(1), z = difference(2);
        const double horizontal = std::hypot(x, z);
        const double distance = std::hypot(horizontal, y);
        if (!(horizontal > 0 && distance > 0 && distance <= (std::numeric_limits<float>::max)()))
        {
            return std::nullopt;
        }
        return CameraOrbit{static_cast<float>(std::atan2(x, z)), static_cast<float>(std::atan2(-y, horizontal)),
                           static_cast<float>(distance)};
    }

    /// Ten session-local slots owned by a Scene View. Rejected saves preserve the previous view.
    class CameraBookmarks
    {
      public:
        static constexpr std::size_t kCount = 10;

        [[nodiscard]] bool Save(std::size_t slot, const CameraBookmark& view) noexcept
        {
            if (slot >= kCount || !BookmarkOrbit(view))
            {
                return false;
            }
            m_slots[slot] = view;
            return true;
        }

        [[nodiscard]] std::optional<CameraBookmark> Recall(std::size_t slot) const noexcept
        {
            return slot < kCount ? m_slots[slot] : std::nullopt;
        }

      private:
        std::array<std::optional<CameraBookmark>, kCount> m_slots{};
    };

    struct ViewportHud
    {
        const char* tool = "Translate";
        char snap[48] = "Snap off";
        char camera[48] = "Speed --";
        char timing[64] = "-- FPS  /  -- ms";
    };

    inline ViewportHud FormatViewportHud(ViewportTool tool, bool snap, float step, float speed, float fps,
                                         float angle = kRotationSnapDegrees)
    {
        ViewportHud hud;
        switch (tool)
        {
        case ViewportTool::Move:
            if (snap && std::isfinite(step) && step > 0.0f)
            {
                std::snprintf(hud.snap, sizeof(hud.snap), "Grid %.4g m", static_cast<double>(step));
            }
            break;
        case ViewportTool::Rotate:
            hud.tool = "Rotate";
            if (snap)
            {
                std::snprintf(hud.snap, sizeof(hud.snap), "Angle %.4g deg", static_cast<double>(ClampAngleSnap(angle)));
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
