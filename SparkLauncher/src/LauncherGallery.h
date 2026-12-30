/**
 * @file LauncherGallery.h
 * @brief Shared, headless discovery and keyboard rules for the launcher galleries.
 */
#pragma once

#include "LauncherTemplates.h"
#include "SparkUI/TextFilter.h"

#include <cstddef>
#include <limits>
#include <string_view>

namespace SparkLauncher
{
    /// Borrowed label backed by the entry or static storage. No allocation or thread affinity.
    [[nodiscard]] inline std::string_view TemplateCategory(const TemplateEntry& entry)
    {
        return entry.genre.empty() ? std::string_view("Starter") : std::string_view(entry.genre);
    }

    inline constexpr std::string_view kTemplateSdkBadge = "Pure SDK";

    /// Borrowed input, allocation-free ASCII case folding. Non-ASCII bytes retain their identity.
    [[nodiscard]] inline bool TemplateMatchesFilter(const TemplateEntry& entry, std::string_view query)
    {
        return Spark::Ui::ContainsIgnoreCase(entry.displayName, query) ||
               Spark::Ui::ContainsIgnoreCase(entry.description, query) ||
               Spark::Ui::ContainsIgnoreCase(TemplateCategory(entry), query) ||
               Spark::Ui::ContainsIgnoreCase(entry.directoryName, query) ||
               Spark::Ui::ContainsIgnoreCase(entry.gameModule, query) ||
               Spark::Ui::ContainsIgnoreCase(kTemplateSdkBadge, query);
    }

    [[nodiscard]] inline bool ProjectMatchesFilter(std::string_view name, std::string_view path, bool valid,
                                                   bool hideMissing, std::string_view query)
    {
        return (!hideMissing || valid) &&
               (Spark::Ui::ContainsIgnoreCase(name, query) || Spark::Ui::ContainsIgnoreCase(path, query));
    }

    enum class GalleryCommand
    {
        Up,
        Down,
        Activate,
        Cancel,
        FocusSearch
    };

    /**
     * @brief Owning value state for the visible gallery. UI thread when used by LauncherApp.
     * Trivially copyable/movable, allocation-free and independently usable from any thread.
     * Selection never wraps. Filter edits reset it; refreshes clamp it before activation.
     */
    struct GalleryNavigation
    {
        int selected = -1;
        bool focusSearch = false;

        /// Return true only for activation of a currently visible item. No retained input references.
        [[nodiscard]] bool Apply(GalleryCommand command, std::size_t count)
        {
            if (command == GalleryCommand::FocusSearch)
            {
                focusSearch = true;
                return false;
            }
            constexpr auto maxIndex = (std::numeric_limits<int>::max)();
            const int last =
                count == 0 ? -1
                           : static_cast<int>(count - 1 > static_cast<std::size_t>(maxIndex) ? maxIndex : count - 1);
            if (selected > last)
            {
                selected = last;
                if (command == GalleryCommand::Activate)
                {
                    // A refresh invalidated the original target. Never open a different project.
                    return false;
                }
            }
            if (selected < -1)
            {
                selected = -1;
            }
            switch (command)
            {
            case GalleryCommand::Up:
                if (last >= 0)
                {
                    selected = selected <= 0 ? 0 : selected - 1;
                }
                break;
            case GalleryCommand::Down:
                if (last >= 0 && selected < last)
                {
                    ++selected;
                }
                break;
            case GalleryCommand::Activate:
                return selected >= 0 && selected <= last;
            case GalleryCommand::Cancel:
                selected = -1;
                focusSearch = false;
                break;
            case GalleryCommand::FocusSearch:
                break;
            }
            return false;
        }
    };
} // namespace SparkLauncher
