/**
 * @file LauncherGallery.h
 * @brief Shared, headless discovery and keyboard rules for the launcher galleries.
 */
#pragma once

#include "LauncherTemplates.h"
#include "SparkUI/TextFilter.h"

#include <array>
#include <cstddef>
#include <limits>
#include <string_view>

namespace SparkLauncher
{
    struct BuiltinTemplate
    {
        std::string_view directory;
        std::string_view label;
    };

    inline constexpr std::array<BuiltinTemplate, 10> kBuiltinTemplates{{
        {"Blank3D", "Blank 3D"},
        {"Cinematic", "Skyrail Express"},
        {"EmptyProject", "Empty Project"},
        {"FPSStarter", "FPS Starter"},
        {"MMOStarter", "MMO Starter"},
        {"MultiplayerArena", "Multiplayer Arena"},
        {"PlatformerKit", "Platformer Kit"},
        {"RPGStarter", "RPG Starter"},
        {"ThirdPersonStarter", "Third Person Starter"},
        {"TopDownStarter", "Top Down Starter"},
    }};

    [[nodiscard]] constexpr std::size_t BuiltinTemplateIndex(std::string_view directory)
    {
        for (std::size_t i = 0; i < kBuiltinTemplates.size(); ++i)
        {
            if (directory == kBuiltinTemplates[i].directory)
            {
                return i;
            }
        }
        return kBuiltinTemplates.size();
    }

    /// Human-readable labels for shipped default names. Preserve authored titles
    /// and the directory key used for project creation, filtering and captures.
    [[nodiscard]] inline std::string_view TemplateTitle(const TemplateEntry& entry)
    {
        const auto index = BuiltinTemplateIndex(entry.directoryName);
        if (index < kBuiltinTemplates.size() && entry.displayName == entry.directoryName)
        {
            return kBuiltinTemplates[index].label;
        }
        return entry.displayName;
    }

    /// Borrowed label backed by the entry or static storage. No allocation or thread affinity.
    [[nodiscard]] inline std::string_view TemplateCategory(const TemplateEntry& entry)
    {
        return entry.genre.empty() ? std::string_view("Starter") : std::string_view(entry.genre);
    }

    inline constexpr std::string_view kTemplateSdkBadge = "Pure SDK";

    /// Borrowed input, allocation-free ASCII case folding. Non-ASCII bytes retain their identity.
    [[nodiscard]] inline bool TemplateMatchesFilter(const TemplateEntry& entry, std::string_view query)
    {
        return Spark::Ui::ContainsIgnoreCase(TemplateTitle(entry), query) ||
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

    /// Immutable, allocation-free category predicates. Borrowed text is never retained.
    enum class GalleryCategory
    {
        All,
        Action3D,
        RpgMmo,
        StrategyRacing,
        Starter
    };

    inline constexpr std::array<std::string_view, 5> kGalleryCategoryLabels{"All", "3D Action", "RPG & MMO",
                                                                            "Strategy & Racing", "Starter"};

    [[nodiscard]] inline GalleryCategory CategoryForText(std::string_view text) noexcept
    {
        const auto has = [text](std::string_view term) { return Spark::Ui::ContainsIgnoreCase(text, term); };
        if (has("rpg") || has("mmo"))
        {
            return GalleryCategory::RpgMmo;
        }
        if (has("strategy") || has("rts") || has("racing"))
        {
            return GalleryCategory::StrategyRacing;
        }
        if (has("action") || has("fps") || has("first-person") || has("third-person") || has("platformer") ||
            has("open-world") || has("first person") || has("third person") || has("firstperson") ||
            has("thirdperson") || has("arena"))
        {
            return GalleryCategory::Action3D;
        }
        return GalleryCategory::Starter;
    }

    [[nodiscard]] inline GalleryCategory TemplateGalleryCategory(const TemplateEntry& entry) noexcept
    {
        const GalleryCategory genre = CategoryForText(entry.genre);
        return genre == GalleryCategory::Starter ? CategoryForText(entry.gameModule) : genre;
    }

    [[nodiscard]] inline bool TemplateMatchesFilter(const TemplateEntry& entry, std::string_view query,
                                                    GalleryCategory category)
    {
        return (category == GalleryCategory::All || TemplateGalleryCategory(entry) == category) &&
               TemplateMatchesFilter(entry, query);
    }

    [[nodiscard]] inline bool ProjectMatchesFilter(std::string_view name, std::string_view path, bool valid,
                                                   bool hideMissing, std::string_view query, GalleryCategory category,
                                                   GalleryCategory projectCategory)
    {
        return (category == GalleryCategory::All || category == projectCategory) &&
               ProjectMatchesFilter(name, path, valid, hideMissing, query);
    }

    enum class ProjectHealth
    {
        Healthy,
        MissingDirectory,
        MissingProjectManifest,
        SdkMismatch,
        ReparseOrUnsafePath
    };

    /// Pure snapshot values. Any thread, trivially copyable/movable, no allocation or retained references.
    struct ProjectHealthFacts
    {
        bool safePath = true;
        bool directoryExists = true;
        bool manifestExists = true;
        bool sdkMatches = true;
    };

    [[nodiscard]] inline ProjectHealth ClassifyProjectHealth(ProjectHealthFacts facts) noexcept
    {
        if (!facts.safePath)
        {
            return ProjectHealth::ReparseOrUnsafePath;
        }
        if (!facts.directoryExists)
        {
            return ProjectHealth::MissingDirectory;
        }
        if (!facts.manifestExists)
        {
            return ProjectHealth::MissingProjectManifest;
        }
        return facts.sdkMatches ? ProjectHealth::Healthy : ProjectHealth::SdkMismatch;
    }

    [[nodiscard]] inline std::string_view ProjectHealthLabel(ProjectHealth health) noexcept
    {
        switch (health)
        {
        case ProjectHealth::Healthy:
            return "Healthy";
        case ProjectHealth::MissingDirectory:
            return "Missing folder";
        case ProjectHealth::MissingProjectManifest:
            return "Missing manifest";
        case ProjectHealth::SdkMismatch:
            return "SDK mismatch";
        case ProjectHealth::ReparseOrUnsafePath:
            return "Unsafe path";
        }
        return "Unsafe path";
    }

    /// Cached by LauncherApp at refresh, never performs filesystem work during drawing.
    struct ProjectPreview
    {
        ProjectHealth health = ProjectHealth::ReparseOrUnsafePath;
        GalleryCategory category = GalleryCategory::Starter;
    };

    enum class GalleryCommand
    {
        Up,
        Down,
        Home,
        End,
        Activate,
        Cancel,
        FocusSearch
    };

    /// Borrowed frame facts copied by value. Any thread, trivial copy/move, no allocation or shared state.
    struct GalleryKeyboardContext
    {
        bool focused = false;
        bool popupOpen = false;
        bool searching = false;
        bool textInput = false;
        bool itemActive = false;
        bool modifierHeld = false;
        bool controlFocused = false;
    };

    /// UI-thread callers sample ImGui first. Pure, allocation-free policy retains no input references.
    [[nodiscard]] inline bool CanNavigateGallery(GalleryKeyboardContext context) noexcept
    {
        return context.focused && !context.popupOpen && !context.modifierHeld && !context.controlFocused &&
               (context.searching || (!context.textInput && !context.itemActive));
    }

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
            case GalleryCommand::Home:
                selected = last < 0 ? -1 : 0;
                break;
            case GalleryCommand::End:
                selected = last;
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
