/// @file Viewport.h
/// Stateless screen-space geometry for heads-up displays. No ImGui context required.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <optional>

namespace Spark::Ui
{
    /// Reject non-finite and enormous coordinates before draw-list tessellation or pixel rounding.
    [[nodiscard]] inline bool ValidDrawPoint(float x, float y) noexcept
    {
        constexpr float limit = 8388608.0f;
        return std::abs(x) < limit && std::abs(y) < limit;
    }

    struct OverlayRect
    {
        float x, y, width, height;

        [[nodiscard]] bool Valid() const noexcept
        {
            return ValidDrawPoint(x, y) && ValidDrawPoint(x + width, y + height) && x + width > x && y + height > y;
        }
    };

    /// Only emit whole pills. A rejected item consumes no space in the row.
    [[nodiscard]] inline std::optional<OverlayRect> FitHudPill(OverlayRect row, float textWidth, float textHeight,
                                                               float padX, float padY) noexcept
    {
        const OverlayRect box{row.x, row.y, textWidth + padX * 2.0f, textHeight + padY * 2.0f};
        if (!row.Valid() || !box.Valid() || !(textWidth > 0 && textHeight > 0 && padX >= 0 && padY >= 0) ||
            box.width > row.width || box.height > row.height)
        {
            return std::nullopt;
        }
        return box;
    }

    /// Rows are the three world unit axes in left-handed view space (translation excluded).
    using ViewAxes = std::array<std::array<float, 3>, 3>;
    struct AxisTip
    {
        float x, y, depth;
        std::size_t axis;
        bool positive;
    };
    using AxisTips = std::array<AxisTip, 6>;

    /// Reject missing or non-orthonormal camera bases before sorting. Bounds include both caps.
    [[nodiscard]] inline std::optional<AxisTips> ProjectAxisTriad(const ViewAxes& axes, OverlayRect bounds,
                                                                  float inset) noexcept
    {
        const float radius = std::min(bounds.width, bounds.height) * 0.5f - inset;
        if (!bounds.Valid() || !(inset >= 0 && radius > 0))
        {
            return std::nullopt;
        }

        AxisTips tips{};
        for (std::size_t i = 0; i < axes.size(); ++i)
        {
            const auto& v = axes[i];
            for (std::size_t j = 0; j <= i; ++j)
            {
                const auto& w = axes[j];
                const float dot = v[0] * w[0] + v[1] * w[1] + v[2] * w[2];
                if (!std::isfinite(dot) || std::abs(dot - (i == j ? 1.0f : 0.0f)) > 0.001f)
                {
                    return std::nullopt;
                }
            }
            for (std::size_t side = 0; side < 2; ++side)
            {
                const float sign = side == 0 ? 1.0f : -1.0f;
                tips[2 * i + side] = {bounds.x + bounds.width * 0.5f + sign * radius * std::clamp(v[0], -1.0f, 1.0f),
                                      bounds.y + bounds.height * 0.5f - sign * radius * std::clamp(v[1], -1.0f, 1.0f),
                                      sign * v[2], i, side == 0};
            }
        }
        std::sort(tips.begin(), tips.end(), [](const AxisTip& a, const AxisTip& b) { return a.depth > b.depth; });
        return tips;
    }
} // namespace Spark::Ui
