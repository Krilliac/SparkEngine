/// @file QuickChips.h
/// ImGui-free filter state and device-pixel measurements. Labels are borrowed by the caller.
#pragma once

#include "SparkUI/TextFilter.h"
#include "SparkUI/Viewport.h"

#include <span>

namespace Spark::Ui
{
    struct QuickFilterChip
    {
        std::string_view label;
        bool active = false;
    };

    enum class ChipMatch
    {
        Any,
        All
    };

    /// Tags match whole labels, with the same ASCII folding as free-text search.
    /// An unfiltered bar accepts every item, even one with no tags.
    [[nodiscard]] inline bool MatchesChips(std::span<const QuickFilterChip> chips,
                                           std::span<const std::string_view> tags,
                                           ChipMatch mode = ChipMatch::Any) noexcept
    {
        bool filtered = false;
        for (const auto& chip : chips)
        {
            if (!chip.active)
            {
                continue;
            }
            filtered = true;
            const bool found = std::any_of(
                tags.begin(), tags.end(), [&](std::string_view tag)
                { return !tag.empty() && tag.size() == chip.label.size() && ContainsIgnoreCase(tag, chip.label); });
            if ((mode == ChipMatch::Any && found) || (mode == ChipMatch::All && !found))
            {
                return found;
            }
        }
        return !filtered || mode == ChipMatch::All;
    }

    inline bool ToggleChip(std::span<QuickFilterChip> chips, std::size_t index, bool exclusive) noexcept
    {
        if (index >= chips.size() || chips[index].label.empty())
        {
            return false;
        }
        if (!exclusive)
        {
            chips[index].active = !chips[index].active;
            return true;
        }
        bool changed = false;
        for (std::size_t i = 0; i < chips.size(); ++i)
        {
            changed |= chips[i].active != (i == index);
            chips[i].active = i == index;
        }
        return changed;
    }

    /// Lay out a bar in one pass. Zero starts a new row, a positive offset continues
    /// the current row. Rejected controls consume no space.
    struct ChipFlow
    {
        float width;
        float gap;
        float used = 0.0f;

        [[nodiscard]] std::optional<float> Place(float itemWidth) noexcept
        {
            if (!ValidDrawPoint(width, gap) || !(gap >= 0 && itemWidth > 0 && itemWidth <= width))
            {
                return std::nullopt;
            }
            const float start = used > 0 && used + gap + itemWidth <= width ? used + gap : 0;
            used = start + itemWidth;
            return start;
        }
    };

    /// Invalid measurements have no drawable size. Clamp only valid positive scale factors.
    [[nodiscard]] inline float ControlScale(float dpi) noexcept
    {
        return std::isfinite(dpi) && dpi > 0 ? std::clamp(dpi, 0.75f, 3.0f) : 0.0f;
    }

    /// The font has already been scaled. Add six logical pixels of padding on each side.
    [[nodiscard]] inline float ShortcutBadgeWidth(float measuredPixels, float availablePixels, float dpi) noexcept
    {
        const float scale = ControlScale(dpi);
        const float width = std::ceil(measuredPixels + 12.0f * scale);
        return scale > 0 && measuredPixels > 0 && ValidDrawPoint(width, availablePixels) && width <= availablePixels
                   ? width
                   : 0;
    }

    [[nodiscard]] inline std::string FormatShortcut(std::string_view key, bool ctrl = false, bool shift = false,
                                                    bool alt = false)
    {
        if (key.empty() || std::any_of(key.begin(), key.end(), [](unsigned char c) { return c < 32 || c == 127; }))
        {
            return {};
        }
        std::string text;
        if (ctrl)
        {
            text += "Ctrl+";
        }
        if (shift)
        {
            text += "Shift+";
        }
        if (alt)
        {
            text += "Alt+";
        }
        return text.append(key);
    }
} // namespace Spark::Ui
