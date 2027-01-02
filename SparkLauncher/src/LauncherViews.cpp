/**
 * @file LauncherViews.cpp
 * @brief SparkLauncher drawing: Ember Signal style install, left rail, Projects and New Project pages.
 */

#include "LauncherViews.h"

#include "LauncherApp.h"
#include "LauncherBackend.h"
#include "LauncherGalleryInput.h"
#include "LauncherPaths.h"
#include "LauncherTemplateGrid.h"

#include "SparkUI/Brand.h"
#include "SparkUI/Fonts.h"
#include "SparkUI/Glyphs.h"
#include "SparkUI/Runtime.h"
#include "SparkUI/Widgets.h"

#include <imgui.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#ifndef SPARK_LAUNCHER_VERSION
#error "SPARK_LAUNCHER_VERSION must be supplied by the build system"
#endif

namespace SparkLauncher
{
    namespace
    {
        namespace Ui = Spark::Ui;
        using Ui::FontRole;
        using Ui::Role;
        using Ui::Status;

        /// Font Awesome 6 Free Solid glyphs the launcher draws beyond the kit's own (SparkUI/Glyphs.h).
        namespace Icon
        {
            constexpr const char* kFolderOpen = "\xef\x81\xbc"; ///< U+F07C
            constexpr const char* kPlus = "\xef\x81\xa7";       ///< U+F067
            constexpr const char* kRotate = "\xef\x8b\xb1";     ///< U+F2F1
            constexpr const char* kCube = "\xef\x86\xb2";       ///< U+F1B2
            constexpr const char* kCrosshairs = "\xef\x81\x9b"; ///< U+F05B
            constexpr const char* kGlobe = "\xef\x82\xac";      ///< U+F0AC
            constexpr const char* kUsers = "\xef\x83\x80";      ///< U+F0C0
            constexpr const char* kRunning = "\xef\x9c\x8c";    ///< U+F70C (person-running)
            constexpr const char* kDragon = "\xef\x9b\x95";     ///< U+F6D5
            constexpr const char* kCompass = "\xef\x85\x8e";    ///< U+F14E
            constexpr const char* kFilm = "\xef\x80\x88";       ///< U+F008
            constexpr const char* kBolt = "\xef\x83\xa7";       ///< U+F0E7
            constexpr const char* kTrashCan = "\xef\x8b\xad";   ///< U+F2ED
        } // namespace Icon

        // Menu and button labels (glyph + two spaces + words, the kit's icon-label spacing).
        constexpr const char* kMenuPlay = "\xef\x84\x9b  Play";                           // U+F11B gamepad
        constexpr const char* kMenuServer = "\xef\x88\xb3  Dedicated Server";             // U+F233 server
        constexpr const char* kMenuServices = "\xef\x9b\xbf  Service Topology";           // U+F6FF network-wired
        constexpr const char* kMenuCopyPath = "\xef\x83\x85  Copy Path";                  // U+F0C5 copy
        constexpr const char* kMenuRemove = "\xef\x8b\xad  Remove from list\xe2\x80\xa6"; // U+F2ED trash-can
        constexpr const char* kOpenExistingLabel = "Open Existing\xe2\x80\xa6";
        constexpr const char* kNewProjectLabel = "\xef\x81\xa7  New Project"; // U+F067 plus
        constexpr const char* kOpenLabel = "Open";
        constexpr const char* kLocateLabel = "Locate\xe2\x80\xa6";
        constexpr const char* kRemoveTooltip = "Remove from list\xe2\x80\xa6";
        constexpr const char* kBrowseLabel = "Browse\xe2\x80\xa6";
        constexpr const char* kRemovalPopupId = "##ConfirmRemoveRecentProject";

        // Logical (100 %) layout metrics of the launcher (spec section 4.3).
        constexpr float kComfortableBodyPx = 16.0f;
        constexpr float kRailWidthEm = 15.0f;
        constexpr float kRailHeaderHeight = 72.0f;
        constexpr float kRailLogoSize = 32.0f;
        constexpr float kRailMargin = 16.0f;
        constexpr float kNavRowHeight = 40.0f;
        constexpr float kNavRowInset = 8.0f;
        constexpr float kNavRowGap = 2.0f;
        constexpr float kNavAccentBarWidth = 3.0f;
        constexpr float kProjectRowHeightEm = 3.6f;
        constexpr float kProjectRowPadding = 12.0f;
        constexpr float kProjectMetaWidthEm = 9.0f;
        constexpr float kChipPaddingY = 2.0f; ///< Vertical padding of the kit's status chip (SparkUI Pill).
        constexpr float kCardItemSpacingY = 4.0f;
        constexpr float kSectionGap = 12.0f;
        constexpr int kCardDescriptionLines = 2;
        constexpr auto kSuccessBannerLifetime = std::chrono::seconds(6);
        using LauncherLayout::CodepointStarts;
        using LauncherLayout::kEllipsis;

        float TextWidth(std::string_view text)
        {
            return ImGui::CalcTextSize(text.data(), text.data() + text.size()).x;
        }

        /// @p text shortened in the middle ("C:/Users/.../Game.sparkproject") to fit @p maxWidth in
        /// the current font. Cuts only at code point boundaries.
        std::string MiddleEllipsis(std::string_view text, float maxWidth)
        {
            return LauncherLayout::MiddleEllipsis(text, maxWidth, TextWidth);
        }

        /// @p path shortened to fit @p maxWidth in the current font by dropping whole directory names
        /// ("D:/.../bin/Release"), so the cut never lands in the middle of a folder name.
        std::string EllipsizePath(std::string_view path, float maxWidth)
        {
            return LauncherLayout::EllipsizePath(path, maxWidth, TextWidth);
        }

        /// @p text cut at a code point boundary (with "...") so it wraps to at most @p maxLines
        /// lines of @p wrapWidth in the current font.
        std::string ClampToLines(std::string_view text, float wrapWidth, int maxLines)
        {
            if (text.empty() || !std::isfinite(wrapWidth) || wrapWidth <= 0.f || maxLines <= 0)
            {
                return {};
            }
            const float limit = ImGui::GetTextLineHeight() * static_cast<float>(maxLines) + 0.5f;
            const auto height = [wrapWidth](std::string_view candidate)
            { return ImGui::CalcTextSize(candidate.data(), candidate.data() + candidate.size(), false, wrapWidth).y; };
            if (height(text) <= limit)
            {
                return std::string(text);
            }
            const std::vector<std::size_t> starts = CodepointStarts(text);
            if (starts.empty() || height(kEllipsis) > limit || TextWidth(kEllipsis) > wrapWidth)
            {
                return {};
            }
            const auto build = [&](std::size_t keep)
            {
                std::string out(text.substr(0, starts[keep]));
                out += kEllipsis;
                return out;
            };
            std::size_t low = 0;
            std::size_t high = starts.size() - 1;
            while (low < high)
            {
                const std::size_t mid = (low + high + 1) / 2;
                if (height(build(mid)) <= limit)
                {
                    low = mid;
                }
                else
                {
                    high = mid - 1;
                }
            }
            return build(low);
        }

        void DrawGalleryCategories(GalleryCategory& category, GalleryNavigation& navigation)
        {
            std::array<Ui::QuickFilterChip, kGalleryCategoryLabels.size()> chips{};
            for (std::size_t index = 0; index < chips.size(); ++index)
            {
                chips[index] = {kGalleryCategoryLabels[index], static_cast<std::size_t>(category) == index};
            }
            if (Ui::DrawQuickChips(chips, true))
            {
                for (std::size_t index = 0; index < chips.size(); ++index)
                {
                    if (chips[index].active)
                    {
                        category = static_cast<GalleryCategory>(index);
                        navigation.selected = -1;
                        break;
                    }
                }
            }
        }

        void DrawGalleryShortcuts(const char* action)
        {
            const auto fits = [](const std::string& hint)
            { return Ui::ShortcutBadgeWidth(TextWidth(hint), ImGui::GetContentRegionAvail().x, Ui::Scale()) > 0; };
            const std::string search = Ui::FormatShortcut("F", true) + "   Search";
            const std::string full =
                std::string("Up / Down   Select     Enter   ") + action + "     " + search + "     Esc   Clear";
            const std::string extended = full + "     Home / End   First / Last";
            if (fits(extended))
            {
                Ui::KeyHint(extended.c_str());
            }
            else if (fits(full))
            {
                Ui::KeyHint(full.c_str());
            }
            else if (fits(search))
            {
                Ui::KeyHint(search.c_str());
            }
        }

        /// Local date and time of @p epochSeconds ("2026-10-14 09:30"), or "never".
        std::string FormatTimestamp(std::uint64_t epochSeconds)
        {
            if (epochSeconds == 0)
            {
                return "never";
            }
            const auto t = static_cast<std::time_t>(epochSeconds);
            std::tm tm{};
#ifdef _WIN32
            localtime_s(&tm, &t);
#else
            localtime_r(&t, &tm);
#endif
            char buf[64] = {};
            std::strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M", &tm);
            return buf;
        }

        /// "Opened 2 h ago" style age of @p epochSeconds relative to @p now.
        std::string OpenedAgo(std::uint64_t epochSeconds, std::time_t now)
        {
            if (epochSeconds == 0)
            {
                return "Never opened";
            }
            const double seconds = std::difftime(now, static_cast<std::time_t>(epochSeconds));
            if (seconds < 60.0)
            {
                return "Opened just now";
            }
            const auto minutes = static_cast<long long>(seconds / 60.0);
            if (minutes < 60)
            {
                return "Opened " + std::to_string(minutes) + " min ago";
            }
            const long long hours = minutes / 60;
            if (hours < 24)
            {
                return "Opened " + std::to_string(hours) + " h ago";
            }
            const long long days = hours / 24;
            if (days == 1)
            {
                return "Opened yesterday";
            }
            if (days < 30)
            {
                return "Opened " + std::to_string(days) + " days ago";
            }
            return "Opened " + FormatTimestamp(epochSeconds).substr(0, 10);
        }

        /// Genre glyph of a template card; unknown genres use the cube.
        const char* GenreIcon(std::string_view genre)
        {
            struct GenreGlyph
            {
                std::string_view genre;
                const char* glyph;
            };
            constexpr GenreGlyph kGenres[] = {
                {"fps", Icon::kCrosshairs},     {"mmo", Icon::kGlobe},    {"multiplayer arena", Icon::kUsers},
                {"platformer", Icon::kRunning}, {"rpg", Icon::kDragon},   {"adventure", Icon::kCompass},
                {"action", Icon::kBolt},        {"general", Icon::kCube}, {"cinematic", Icon::kFilm},
            };
            for (const GenreGlyph& entry : kGenres)
            {
                if (entry.genre.size() == genre.size() && Ui::ContainsIgnoreCase(genre, entry.genre))
                {
                    return entry.glyph;
                }
            }
            return Icon::kCube;
        }

        float ButtonWidth(const char* label)
        {
            return ImGui::CalcTextSize(label, nullptr, true).x + ImGui::GetStyle().FramePadding.x * 2.0f;
        }

        float IconButtonSide()
        {
            return std::max(Ui::Px(24.0f), ImGui::GetFrameHeight());
        }

        void HoverTooltip(const char* text)
        {
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
            {
                ImGui::SetTooltip("%s", text);
            }
        }

        // --- rail ---------------------------------------------------------------------------------

        /// Brand band: ember gradient (flat in High Contrast), logomark, product name and version, all in
        /// the ink that measures most readable on the band (Ui::ChooseBrandBandStyle).
        void DrawRailHeader(float width)
        {
            ImDrawList* drawList = ImGui::GetWindowDrawList();
            const ImVec2 origin = ImGui::GetCursorScreenPos();
            const float height = Ui::Px(kRailHeaderHeight);
            const float margin = Ui::Px(kRailMargin);
            const float logo = Ui::Px(kRailLogoSize);
            const Ui::BrandBandStyle band = Ui::ChooseBrandBandStyle(Ui::ActiveTokens());
            const ImVec2 bandMax(origin.x + width, origin.y + height);
            if (band.gradient)
            {
                Ui::DrawBrandGradient(drawList, origin, bandMax);
                Ui::DrawBrandGradient(drawList, ImVec2(origin.x, bandMax.y - Ui::Px(2.5f)), bandMax);
            }
            else
            {
                drawList->AddRectFilled(origin, bandMax, Ui::Col(Role::SurfaceRaised));
                drawList->AddLine(ImVec2(origin.x, bandMax.y - 1.0f), ImVec2(bandMax.x, bandMax.y - 1.0f),
                                  Ui::Col(Role::BorderStrong));
            }
            Ui::DrawLogomark(drawList, ImVec2(origin.x + margin + logo * 0.5f, origin.y + height * 0.5f), logo, false,
                             Ui::Col(band.ink));

            float titleHeight = 0.0f;
            float subtitleHeight = 0.0f;
            {
                Ui::ScopedFont title(FontRole::H1);
                titleHeight = ImGui::GetFontSize();
            }
            {
                Ui::ScopedFont subtitle(FontRole::MonoSmall);
                subtitleHeight = ImGui::GetFontSize();
            }
            const float gap = Ui::Px(2.0f);
            const float textX = origin.x + margin + logo + Ui::Px(12.0f);
            const float textY = origin.y + (height - titleHeight - gap - subtitleHeight) * 0.5f;
            Ui::ScopedRoleColor ink(ImGuiCol_Text, band.ink);
            {
                Ui::ScopedFont title(FontRole::H1);
                ImGui::SetCursorScreenPos(ImVec2(textX, textY));
                ImGui::TextUnformatted("Spark Engine");
            }
            {
                Ui::ScopedFont subtitle(FontRole::MonoSmall);
                ImGui::SetCursorScreenPos(ImVec2(textX, textY + titleHeight + gap));
                ImGui::TextUnformatted("Launcher \xc2\xb7 " SPARK_LAUNCHER_VERSION);
            }
            ImGui::SetCursorScreenPos(ImVec2(origin.x, origin.y + height + Ui::Px(kSectionGap)));
        }

        /// One navigation row; selected = raised fill, ember left bar and accent text.
        bool NavRow(const char* id, const char* icon, const char* label, const char* trailing, bool selected)
        {
            const float inset = Ui::Px(kNavRowInset);
            const ImVec2 cursor = ImGui::GetCursorScreenPos();
            const ImVec2 min(cursor.x + inset, cursor.y);
            const float width = ImGui::GetContentRegionAvail().x - inset * 2.0f;
            const float height = Ui::Px(kNavRowHeight);
            const ImVec2 max(min.x + width, min.y + height);

            ImGui::SetCursorScreenPos(min);
            const bool pressed = ImGui::InvisibleButton(id, ImVec2(width, height), ImGuiButtonFlags_EnableNav);
            const bool hovered = ImGui::IsItemHovered();

            ImDrawList* drawList = ImGui::GetWindowDrawList();
            const float rounding = Ui::Px(Ui::ActiveTokens().metrics.rFrame);
            if (selected)
            {
                drawList->AddRectFilled(min, max, Ui::Col(Role::SurfaceRaised), rounding);
                drawList->AddRectFilled(min, ImVec2(min.x + Ui::Px(kNavAccentBarWidth), max.y),
                                        Ui::Col(Role::AccentFill), rounding, ImDrawFlags_RoundCornersLeft);
            }
            else if (hovered)
            {
                drawList->AddRectFilled(min, max, Ui::Col(Role::SurfaceHover), rounding);
            }
            const ImU32 ink = Ui::Col(selected ? Role::AccentText : Role::TextPrimary);
            const float textY = min.y + (height - ImGui::GetFontSize()) * 0.5f;
            const float iconX = min.x + Ui::Px(kRailMargin);
            drawList->AddText(ImVec2(iconX, textY), ink, icon);
            drawList->AddText(ImVec2(iconX + Ui::Em(1.6f), textY), ink, label);
            if (trailing != nullptr)
            {
                drawList->AddText(ImVec2(max.x - Ui::Px(kProjectRowPadding) - TextWidth(trailing), textY),
                                  Ui::Col(Role::TextSecondary), trailing);
            }
            return pressed;
        }

        /// Appearance selector + engine install directory pinned to the bottom of the rail.
        void DrawRailFooter(const std::string& engineDirectory, float width)
        {
            const float margin = Ui::Px(kRailMargin);
            float labelHeight = 0.0f;
            float pathHeight = 0.0f;
            {
                Ui::ScopedFont small(FontRole::Small);
                labelHeight = ImGui::GetTextLineHeightWithSpacing();
            }
            {
                Ui::ScopedFont mono(FontRole::MonoSmall);
                pathHeight = ImGui::GetTextLineHeight();
            }
            const float themeBlockHeight = labelHeight + ImGui::GetFrameHeight() + Ui::Px(10.0f);
            const ImVec2 windowPos = ImGui::GetWindowPos();
            const float top =
                windowPos.y + ImGui::GetWindowHeight() - margin - themeBlockHeight - labelHeight - pathHeight;
            if (top < ImGui::GetCursorScreenPos().y)
            {
                return; // Window too short: the navigation keeps the space.
            }

            // Quick studio Appearance switcher (Dark / Light / High Contrast)
            ImGui::SetCursorScreenPos(ImVec2(windowPos.x + margin, top));
            {
                Ui::ScopedFont small(FontRole::Small);
                Ui::SecondaryText("Appearance");
            }
            ImGui::SetCursorScreenPos(ImVec2(windowPos.x + margin, top + labelHeight));
            {
                static constexpr const char* kAppearanceLabels[] = {"Dark", "Light", "HC"};
                const Ui::Appearance activeApp = Ui::ActiveTokens().appearance;
                int appIdx = (activeApp == Ui::Appearance::Light)          ? 1
                             : (activeApp == Ui::Appearance::HighContrast) ? 2
                                                                           : 0;
                if (Ui::SegmentedControl("##LauncherAppearance", kAppearanceLabels, 3, &appIdx))
                {
                    const Ui::Appearance chosen = (appIdx == 1)   ? Ui::Appearance::Light
                                                  : (appIdx == 2) ? Ui::Appearance::HighContrast
                                                                  : Ui::Appearance::Dark;
                    SetLauncherAppearance(chosen);
                }
            }

            const float engineTop = top + themeBlockHeight;
            ImGui::SetCursorScreenPos(ImVec2(windowPos.x + margin, engineTop));
            {
                Ui::ScopedFont small(FontRole::Small);
                Ui::SecondaryText("Engine");
            }
            // The path is cut at folder boundaries ("D:/.../bin/Release") and sits on a real item (with an
            // ID) so hovering it reliably shows the full path and clicking copies it.
            const ImVec2 pathPos(windowPos.x + margin, engineTop + labelHeight);
            Ui::ScopedFont mono(FontRole::MonoSmall);
            const std::string shown = EllipsizePath(engineDirectory, width - margin * 2.0f);
            const ImVec2 pathSize(std::max(1.0f, TextWidth(shown)), pathHeight);
            ImGui::SetCursorScreenPos(pathPos);
            if (ImGui::InvisibleButton("##EngineDirectory", pathSize, ImGuiButtonFlags_EnableNav))
            {
                ImGui::SetClipboardText(engineDirectory.c_str());
            }
            const bool hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort);
            ImGui::GetWindowDrawList()->AddText(pathPos, Ui::Col(Role::TextSecondary), shown.c_str());
            if (hovered || (ImGui::GetIO().NavVisible && ImGui::IsItemFocused()))
            {
                ImGui::SetTooltip("%s\nClick or press Enter to copy the path.", engineDirectory.c_str());
            }
        }

        void DrawRail(LauncherApp& app)
        {
            const float width = Ui::Em(kRailWidthEm);
            {
                Ui::ScopedRoleColor background(ImGuiCol_ChildBg, Role::SurfaceSunken);
                ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
                ImGui::BeginChild("##LauncherRail", ImVec2(width, 0.0f), ImGuiChildFlags_None,
                                  ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
                ImGui::PopStyleVar();
            }
            DrawRailHeader(width);

            char count[32];
            std::snprintf(count, sizeof(count), "%zu", app.RecentProjects().size());
            ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ImGui::GetStyle().ItemSpacing.x, Ui::Px(kNavRowGap)));
            if (NavRow("##NavProjects", Icon::kFolderOpen, "Projects", count,
                       app.ActiveView() == LauncherView::Projects))
            {
                app.SetActiveView(LauncherView::Projects);
            }
            if (NavRow("##NavNewProject", Icon::kPlus, "New Project", nullptr,
                       app.ActiveView() == LauncherView::NewProject))
            {
                app.SetActiveView(LauncherView::NewProject);
            }
            ImGui::PopStyleVar();
            DrawRailFooter(app.EngineDirectory(), width);

            // Crisp right vertical studio rail separator hairline
            const ImVec2 railPos = ImGui::GetWindowPos();
            const ImVec2 railSize = ImGui::GetWindowSize();
            ImGui::GetWindowDrawList()->AddLine(ImVec2(railPos.x + railSize.x - 1.0f, railPos.y),
                                                ImVec2(railPos.x + railSize.x - 1.0f, railPos.y + railSize.y),
                                                Ui::Col(Role::BorderSubtle));
            ImGui::EndChild();
        }

        // --- status ---------------------------------------------------------------------------------

        void DrawStatusBanner(LauncherApp& app)
        {
            if (app.StatusMessage().empty())
            {
                return;
            }
            const bool isError = app.StatusIsError();
            // Errors stay until dismissed; a success fades out of the way unless motion is reduced,
            // in which case it also waits for the user.
            if (!isError && !Ui::ReduceMotion() &&
                std::chrono::steady_clock::now() - app.StatusTime() >= kSuccessBannerLifetime)
            {
                app.ClearStatus();
                return;
            }
            if (Ui::Banner(isError ? Status::Error : Status::Success, app.StatusMessage().c_str(), true))
            {
                app.ClearStatus();
            }
            ImGui::Dummy(ImVec2(0.0f, Ui::Px(kSectionGap)));
        }

        // --- projects page --------------------------------------------------------------------------

        /// What a project row asked for this frame; run after the list so the cache is not
        /// refreshed while it is being iterated.
        struct RowAction
        {
            enum class Kind : std::uint8_t
            {
                None,
                Launch,
                Locate
            };
            Kind kind = Kind::None;
            LaunchTarget target = LaunchTarget::Editor;
            SparkEditor::RecentProject project;
        };

        void RequestRemoval(LauncherViewState& state, const SparkEditor::RecentProject& project)
        {
            state.pendingRemovalPath = project.path;
            state.pendingRemovalName = project.name;
            state.openRemovalConfirm = true;
        }

        void DrawRemovalConfirm(LauncherApp& app)
        {
            LauncherViewState& state = app.ViewState();
            if (state.openRemovalConfirm)
            {
                ImGui::OpenPopup(kRemovalPopupId);
                state.openRemovalConfirm = false;
            }
            if (!ImGui::IsPopupOpen(kRemovalPopupId))
            {
                return;
            }
            const std::string title = "Remove '" + state.pendingRemovalName + "' from recent projects?";
            if (Ui::ConfirmDestructive(kRemovalPopupId, title.c_str(), "Files on disk are not touched.", "Remove"))
            {
                app.RemoveRecentProject(state.pendingRemovalPath);
                state.pendingRemovalPath.clear();
                state.pendingRemovalName.clear();
            }
        }

        void DrawProjectsHeader(LauncherApp& app)
        {
            const float top = ImGui::GetCursorPosY();
            float titleHeight = 0.0f;
            {
                Ui::ScopedFont title(FontRole::H1);
                titleHeight = ImGui::GetFontSize();
                ImGui::TextUnformatted("Projects");
            }
            char count[32];
            std::snprintf(count, sizeof(count), "%zu", app.RecentProjects().size());
            ImGui::SameLine(0.0f, Ui::Px(10.0f));
            float badgeHeight = 0.0f;
            {
                Ui::ScopedFont small(FontRole::Small);
                badgeHeight = ImGui::GetFontSize() + Ui::Px(2.0f) * 2.0f;
            }
            ImGui::SetCursorPosY(top + std::max(0.0f, (titleHeight - badgeHeight) * 0.5f));
            Ui::Badge(count);

            const ImGuiStyle& style = ImGui::GetStyle();
            const float actionsWidth =
                ButtonWidth(kOpenExistingLabel) + style.ItemSpacing.x + ButtonWidth(kNewProjectLabel);
            ImGui::SameLine();
            ImGui::SetCursorPos(
                ImVec2(ImGui::GetCursorPosX() + std::max(0.0f, ImGui::GetContentRegionAvail().x - actionsWidth),
                       top + std::max(0.0f, (titleHeight - ImGui::GetFrameHeight()) * 0.5f)));
            if (Ui::SecondaryButton(kOpenExistingLabel))
            {
                app.OpenExistingProject();
            }
            ImGui::SameLine();
            if (Ui::PrimaryButton(kNewProjectLabel))
            {
                app.SetActiveView(LauncherView::NewProject);
            }
            ImGui::SetCursorPosY(top + std::max(titleHeight, ImGui::GetFrameHeight()) + Ui::Px(4.0f));
            Ui::SecondaryText("Open a recent workspace, launch a game runtime, or start from a template.");
            ImGui::Dummy(ImVec2(0.0f, Ui::Px(kSectionGap * 0.65f)));
        }

        Ui::SearchFieldNavigation DrawProjectsToolbar(LauncherApp& app)
        {
            Ui::SearchFieldNavigation search;
            LauncherViewState& state = app.ViewState();
            const float side = IconButtonSide();
            if (ImGui::BeginTable("##ProjectsToolbar", 2,
                                  ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_NoSavedSettings))
            {
                ImGui::TableSetupColumn("search", ImGuiTableColumnFlags_WidthStretch);
                ImGui::TableSetupColumn("refresh", ImGuiTableColumnFlags_WidthFixed, side);
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                search =
                    GallerySearch("##ProjectSearch", state.search, state.projectNavigation, "Search by name or path");
                ImGui::TableNextColumn();
                if (Ui::IconButton("##Refresh", Icon::kRotate, "Refresh: re-check which projects still exist"))
                {
                    app.RefreshRecentProjects();
                }
                ImGui::EndTable();
            }

            DrawGalleryCategories(state.projectCategory, state.projectNavigation);
            std::size_t missingCount = 0;
            for (const SparkEditor::RecentProject& rp : app.RecentProjects())
            {
                if (!rp.valid)
                {
                    ++missingCount;
                }
            }
            if (missingCount > 0)
            {
                if (ImGui::Checkbox("Hide missing", &state.hideMissing))
                {
                    state.projectNavigation.selected = -1;
                }
                ImGui::SameLine();
                if (ImGui::SmallButton("Prune Missing"))
                {
                    std::vector<std::string> stalePaths;
                    stalePaths.reserve(missingCount);
                    for (const SparkEditor::RecentProject& rp : app.RecentProjects())
                    {
                        if (!rp.valid)
                        {
                            stalePaths.push_back(rp.path);
                        }
                    }
                    for (const std::string& stale : stalePaths)
                    {
                        app.RemoveRecentProject(stale);
                    }
                }
                HoverTooltip("Remove missing project entries from the recent list (files on disk are untouched)");
            }
            ImGui::Dummy(ImVec2(0.0f, Ui::Px(6.0f)));
            return search;
        }

        /// One two-line project row. Returns what the user asked for (or Kind::None).
        RowAction DrawProjectRow(const SparkEditor::RecentProject& project, LauncherViewState& state, std::time_t now,
                                 bool selected, ProjectHealth health)
        {
            RowAction action;
            const ImGuiStyle& style = ImGui::GetStyle();
            const float width = ImGui::GetContentRegionAvail().x;
            const float height = Ui::Em(kProjectRowHeightEm);
            const ImVec2 min = ImGui::GetCursorScreenPos();
            const ImVec2 max(min.x + width, min.y + height);
            const float pad = Ui::Px(kProjectRowPadding);
            const bool rowHovered = ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(min, max);

            ImDrawList* drawList = ImGui::GetWindowDrawList();
            drawList->ChannelsSplit(2);
            drawList->ChannelsSetCurrent(1);

            // Columns, right to left: square secondary action, primary action, metadata, then name and
            // path. Every row uses the same columns whether or not its project still exists, so the
            // Missing chip sits under "Opened ...", "Locate..." under "Open" and the remove button
            // under the more-actions button.
            const float side = IconButtonSide();
            const LauncherLayout::ProjectRowColumns columns = LauncherLayout::ComputeProjectRowColumns(
                min.x, max.x, pad, style.ItemSpacing.x, Ui::Em(kProjectMetaWidthEm),
                std::max(ButtonWidth(kOpenLabel), ButtonWidth(kLocateLabel)), side);
            const float metaX = columns.metaX;
            const float iconTile = Ui::Px(34.0f);
            const float showTile = columns.textWidth > iconTile + pad * 2.5f;
            const float textX = showTile ? (columns.textX + iconTile + pad) : columns.textX;
            const float textWidth = showTile ? std::max(0.0f, columns.textWidth - iconTile - pad) : columns.textWidth;

            if (showTile)
            {
                const ImVec2 tileMin(columns.textX, min.y + (height - iconTile) * 0.5f);
                const ImVec2 tileMax(tileMin.x + iconTile, tileMin.y + iconTile);
                drawList->AddRectFilled(tileMin, tileMax, Ui::Col(Role::SurfaceSunken), Ui::Px(5.0f));
                drawList->AddRect(tileMin, tileMax,
                                  Ui::Col(project.valid ? Role::BorderStrong : Role::BorderSubtle, 0.65f),
                                  Ui::Px(5.0f));
                const char* projGlyph = project.valid ? Icon::kCube : Icon::kFolderOpen;
                const ImVec2 gSize = ImGui::CalcTextSize(projGlyph);
                drawList->AddText(
                    ImVec2(tileMin.x + (iconTile - gSize.x) * 0.5f, tileMin.y + (iconTile - gSize.y) * 0.5f),
                    Ui::Col(project.valid ? Role::AccentText : Role::WarningText), projGlyph);
            }

            float nameHeight = 0.0f;
            float pathHeight = 0.0f;
            {
                Ui::ScopedFont strong(FontRole::Strong);
                nameHeight = ImGui::GetFontSize();
            }
            {
                Ui::ScopedFont mono(FontRole::MonoSmall);
                pathHeight = ImGui::GetFontSize();
            }
            const float gap = Ui::Px(4.0f);
            const float top = min.y + (height - nameHeight - gap - pathHeight) * 0.5f;

            ImGui::SetCursorScreenPos(ImVec2(textX, top));
            {
                Ui::ScopedFont strong(FontRole::Strong);
                Ui::ScopedRoleColor ink(ImGuiCol_Text, project.valid ? Role::TextPrimary : Role::TextSecondary);
                const std::string name = MiddleEllipsis(project.name, textWidth);
                ImGui::TextUnformatted(name.c_str());
            }
            ImGui::SetCursorScreenPos(ImVec2(textX, top + nameHeight + gap));
            {
                Ui::ScopedFont mono(FontRole::MonoSmall);
                Ui::ScopedRoleColor ink(ImGuiCol_Text, Role::TextSecondary);
                if (textWidth > 0.0f)
                {
                    Ui::TruncatedText(project.path, textWidth, Role::TextSecondary, project.path.c_str(),
                                      Ui::EllipsisPosition::Middle);
                }
            }

            // Reserve the same metadata column for each health state.
            {
                Ui::ScopedFont small(FontRole::Small);
                ImGui::SetCursorScreenPos(ImVec2(metaX, top - Ui::Px(kChipPaddingY)));
                const std::string_view label = ProjectHealthLabel(health);
                const auto status = health == ProjectHealth::Healthy       ? Status::Success
                                    : health == ProjectHealth::SdkMismatch ? Status::Warning
                                                                           : Status::Error;
                const std::string tooltip =
                    health == ProjectHealth::Healthy ? OpenedAgo(project.lastOpened, now) : std::string(label);
                Ui::StatusChip(status, label.data(), tooltip.c_str());
            }
            if (!project.engineVersion.empty())
            {
                ImGui::SetCursorScreenPos(ImVec2(metaX, top + nameHeight + gap));
                Ui::Badge(project.engineVersion.c_str());
                HoverTooltip("Engine version the project was last saved with");
            }

            const float buttonY = min.y + (height - ImGui::GetFrameHeight()) * 0.5f;
            ImGui::SetCursorScreenPos(ImVec2(columns.primaryX, buttonY));
            if (project.valid)
            {
                if (Ui::PrimaryButton(kOpenLabel, ImVec2(columns.primaryWidth, 0.0f)))
                {
                    action.kind = RowAction::Kind::Launch;
                    action.target = LaunchTarget::Editor;
                }
                ImGui::SetCursorScreenPos(ImVec2(columns.secondaryX, buttonY));
                if (Ui::IconButton("##More", Ui::Glyph::kEllipsis, "More actions"))
                {
                    ImGui::OpenPopup("##ProjectActions");
                }
                if (ImGui::BeginPopup("##ProjectActions"))
                {
                    const auto launch = [&action](LaunchTarget target)
                    {
                        action.kind = RowAction::Kind::Launch;
                        action.target = target;
                    };
                    if (ImGui::MenuItem(kMenuPlay))
                    {
                        launch(LaunchTarget::Game);
                    }
                    if (ImGui::MenuItem(kMenuServer))
                    {
                        launch(LaunchTarget::DedicatedServer);
                    }
                    if (ImGui::MenuItem(kMenuServices))
                    {
                        launch(LaunchTarget::ServiceTopology);
                    }
                    ImGui::Separator();
                    if (ImGui::MenuItem(kMenuCopyPath))
                    {
                        ImGui::SetClipboardText(project.path.c_str());
                    }
                    ImGui::Separator();
                    if (ImGui::MenuItem(kMenuRemove))
                    {
                        RequestRemoval(state, project);
                    }
                    ImGui::EndPopup();
                }
                // Double-clicking the row (not one of its buttons) opens the editor, like "Open".
                if (rowHovered && !ImGui::IsAnyItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
                {
                    action.kind = RowAction::Kind::Launch;
                    action.target = LaunchTarget::Editor;
                }
            }
            else
            {
                if (Ui::SecondaryButton(kLocateLabel, ImVec2(columns.primaryWidth, 0.0f)))
                {
                    action.kind = RowAction::Kind::Locate;
                }
                ImGui::SetCursorScreenPos(ImVec2(columns.secondaryX, buttonY));
                if (Ui::IconButton("##Remove", Icon::kTrashCan, kRemoveTooltip))
                {
                    RequestRemoval(state, project);
                }
            }

            drawList->ChannelsSetCurrent(0);
            const float rounding = Ui::Px(Ui::ActiveTokens().metrics.rCard);
            drawList->AddRectFilled(min, max,
                                    Ui::Col(selected     ? Role::SurfaceSelected
                                            : rowHovered ? Role::SurfaceHover
                                                         : Role::SurfaceRaised),
                                    rounding);
            drawList->AddRect(min, max,
                              Ui::Col(rowHovered && project.valid ? Role::AccentFill : Role::BorderSubtle,
                                      rowHovered && project.valid ? 0.72f : 1.0f),
                              rounding, 0, std::max(1.0f, Ui::Px(1.0f)));
            if (selected || (rowHovered && project.valid))
            {
                drawList->AddRectFilled(min, ImVec2(min.x + Ui::Px(kNavAccentBarWidth), max.y),
                                        Ui::Col(Role::AccentFill), rounding, ImDrawFlags_RoundCornersLeft);
            }
            drawList->ChannelsMerge();

            ImGui::SetCursorScreenPos(min);
            ImGui::Dummy(ImVec2(width, height));
            if (action.kind != RowAction::Kind::None)
            {
                action.project = project;
            }
            return action;
        }

        void DrawProjectsPage(LauncherApp& app)
        {
            DrawRemovalConfirm(app);
            DrawProjectsHeader(app);

            const std::vector<SparkEditor::RecentProject>& projects = app.RecentProjects();
            if (projects.empty())
            {
                if (Ui::EmptyState(Icon::kFolderOpen, "No recent projects",
                                   "Start with a Pure SDK template, or use Open Existing to find your project folder.",
                                   "New Project"))
                {
                    app.SetActiveView(LauncherView::NewProject);
                }
                return;
            }

            const auto search = DrawProjectsToolbar(app);
            LauncherViewState& state = app.ViewState();
            const std::string_view filter(state.search.data());
            const std::time_t now = std::time(nullptr);
            RowAction requested;
            std::vector<std::size_t> visible;
            for (std::size_t index = 0; index < projects.size(); ++index)
            {
                const auto& project = projects[index];
                const ProjectPreview preview = app.RecentProjectPreview(index);
                if (ProjectMatchesFilter(project.name, project.path, project.valid, state.hideMissing, filter,
                                         state.projectCategory, preview.category))
                {
                    visible.push_back(index);
                }
            }
            const int previousSelection = state.projectNavigation.selected;
            if (GalleryKeyboard(state.projectNavigation, visible.size(), search))
            {
                const auto& project = projects[visible[static_cast<std::size_t>(state.projectNavigation.selected)]];
                requested.kind = project.valid ? RowAction::Kind::Launch : RowAction::Kind::Locate;
                requested.project = project;
            }
            const bool selectionMoved = state.projectNavigation.selected != previousSelection;
            DrawGalleryShortcuts("Open");
            std::size_t shown = 0;
            ImGui::BeginChild("##ProjectList", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None);
            if (app.StatusIsError() && ImGui::IsWindowAppearing())
            {
                ImGui::SetScrollY(0.0f);
            }
            for (const std::size_t index : visible)
            {
                const SparkEditor::RecentProject& project = projects[index];
                if (shown > 0)
                {
                    ImGui::Dummy(ImVec2(0.0f, Ui::Px(6.0f)));
                }
                ++shown;
                ImGui::PushID(project.path.c_str());
                const bool selected = state.projectNavigation.selected == static_cast<int>(shown - 1);
                RowAction action =
                    DrawProjectRow(project, state, now, selected, app.RecentProjectPreview(index).health);
                if (selected && selectionMoved)
                {
                    ImGui::SetScrollHereY();
                }
                if (action.kind != RowAction::Kind::None)
                {
                    requested = std::move(action);
                }
                ImGui::PopID();
            }
            if (shown == 0)
            {
                Ui::EmptyState(Ui::Glyph::kMagnifyingGlass, "No matching projects",
                               "Try another category or clear the search and missing-project filters.");
            }
            ImGui::EndChild();

            switch (requested.kind)
            {
            case RowAction::Kind::Launch:
                app.OpenRecentProject(requested.project, requested.target);
                break;
            case RowAction::Kind::Locate:
                app.LocateRecentProject(requested.project);
                break;
            case RowAction::Kind::None:
                break;
            }
        }

        // --- new project page -----------------------------------------------------------------------

        void TemplateDescriptionTooltip(const TemplateEntry& entry)
        {
            if (!entry.description.empty() && ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip) &&
                ImGui::BeginTooltip())
            {
                ImGui::PushTextWrapPos(Ui::Em(26.f));
                ImGui::TextUnformatted(entry.description.c_str());
                ImGui::PopTextWrapPos();
                ImGui::EndTooltip();
            }
        }

        void DrawTemplateCard(LauncherApp& app, int index, ImVec2 size)
        {
            const TemplateEntry& tpl = app.Templates()[static_cast<std::size_t>(index)];
            const ImVec2 origin = ImGui::GetCursorScreenPos();

            // Keyboard target under the card: navigation reaches it and Enter/Space selects. The kit's
            // focus ring (Ui::InstallFocusRing) is drawn just outside it, apart from the selection border.
            ImGui::SetNextItemAllowOverlap();
            if (ImGui::InvisibleButton("##Select", size, ImGuiButtonFlags_EnableNav))
            {
                app.SelectTemplate(index);
            }
            ImGui::SetCursorScreenPos(origin);

            const bool selected = index == app.SelectedTemplate();
            if (!Ui::BeginCard("##Card", size, selected))
            {
                Ui::EndCard();
                return;
            }
            if (Ui::IsCardClicked())
            {
                app.SelectTemplate(index);
            }
            ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,
                                ImVec2(ImGui::GetStyle().ItemSpacing.x, Ui::Px(kCardItemSpacingY)));
            const float contentWidth = ImGui::GetContentRegionAvail().x;
            float checkWidth = 0.0f;
            if (selected)
            {
                checkWidth = TextWidth(Ui::Glyph::kCircleCheck) + Ui::Px(6.0f);
                const ImVec2 cardMin = ImGui::GetWindowPos();
                const ImVec2 cardMax(cardMin.x + ImGui::GetWindowWidth(), cardMin.y + ImGui::GetWindowHeight());
                ImDrawList* cardDl = ImGui::GetWindowDrawList();
                cardDl->AddRectFilled(cardMin, ImVec2(cardMin.x + Ui::Px(kNavAccentBarWidth), cardMax.y),
                                      Ui::Col(Role::AccentFill), Ui::Px(Ui::ActiveTokens().metrics.rCard),
                                      ImDrawFlags_RoundCornersLeft);
                const ImVec2 checkPos(cardMax.x - Ui::Px(kProjectRowPadding) - TextWidth(Ui::Glyph::kCircleCheck),
                                      ImGui::GetCursorScreenPos().y);
                cardDl->AddText(checkPos, Ui::Col(Role::AccentText), Ui::Glyph::kCircleCheck);
            }
            {
                Ui::ScopedRoleColor ink(ImGuiCol_Text, selected ? Role::AccentText : Role::TextSecondary);
                ImGui::TextUnformatted(GenreIcon(tpl.genre));
            }
            ImGui::SameLine();
            {
                Ui::ScopedFont strong(FontRole::Strong);
                const std::string title =
                    MiddleEllipsis(TemplateTitle(tpl), std::max(0.0f, ImGui::GetContentRegionAvail().x - checkWidth));
                ImGui::TextUnformatted(title.c_str());
            }
            // The title, check and badges always live on the theme surface.
            // Reserve the badge row before fitting a complete, uncropped frame.
            float badgeHeight = 0.f;
            {
                Ui::ScopedFont small(FontRole::Small);
                badgeHeight = ImGui::GetTextLineHeight() + Ui::Px(kChipPaddingY) * 2.f;
            }
            const float gap = ImGui::GetStyle().ItemSpacing.y;
            const float height = ImGui::GetContentRegionAvail().y - badgeHeight - gap;
            const auto image = Backend_TemplateCapture(tpl.directoryName);
            if (Captures::Draw(image, ImVec2(contentWidth, height)))
            {
                TemplateDescriptionTooltip(tpl);
            }
            else
            {
                // Missing and custom templates keep the text-only discovery path.
                const float line = std::max(1.f, ImGui::GetTextLineHeight());
                const int lines = static_cast<int>(std::clamp(height / line, 1.f, 4.f));
                const auto description = ClampToLines(tpl.description, contentWidth, lines);
                const float bottom = ImGui::GetCursorPosY() + height + gap;
                Ui::ScopedRoleColor ink(ImGuiCol_Text, Role::TextSecondary);
                ImGui::PushTextWrapPos(0.f);
                ImGui::TextUnformatted(description.c_str());
                ImGui::PopTextWrapPos();
                TemplateDescriptionTooltip(tpl);
                ImGui::SetCursorPosY(std::max(bottom, ImGui::GetCursorPosY()));
            }
            const std::string_view category = TemplateCategory(tpl);
            const float badgeRoom = contentWidth - ImGui::GetStyle().ItemSpacing.x - Ui::Px(24.0f);
            const std::string badge = Ui::FitTextToWidth(category, badgeRoom - TextWidth(kTemplateSdkBadge.data()));
            if (!badge.empty())
            {
                Ui::Badge(badge.c_str(), Status::Neutral);
                if (badge != category)
                {
                    HoverTooltip(category.data());
                }
                ImGui::SameLine();
            }
            Ui::Badge(kTemplateSdkBadge.data(), Status::Info);
            HoverTooltip(tpl.gameModule.empty() ? "Starter built with the public Spark SDK" : tpl.gameModule.c_str());
            ImGui::PopStyleVar();
            Ui::EndCard();
        }

        bool DrawTemplateGrid(LauncherApp& app)
        {
            LauncherViewState& state = app.ViewState();
            const auto search = GallerySearch("##TemplateSearch", state.templateSearch, state.templateNavigation,
                                              "Search templates, categories or SDK");
            DrawGalleryCategories(state.templateCategory, state.templateNavigation);
            DrawGalleryShortcuts("Name project");
            std::vector<int> visible;
            for (std::size_t index = 0; index < app.Templates().size(); ++index)
            {
                if (TemplateMatchesFilter(app.Templates()[index], state.templateSearch.data(), state.templateCategory))
                {
                    visible.push_back(static_cast<int>(index));
                }
            }
            if (visible.empty())
            {
                state.templateGrid = {};
                state.templateNavigation.selected = -1;
                state.focusProjectName = state.focusProjectLocation = false;
                Ui::EmptyState(Ui::Glyph::kMagnifyingGlass, "No matching templates",
                               "Try a category or clear the filter to see every starter.");
                return false;
            }
            auto& nav = state.templateNavigation;
            const bool refiltered = nav.selected < 0;
            const auto selected = std::find(visible.begin(), visible.end(), app.SelectedTemplate());
            nav.selected = selected == visible.end() ? 0 : static_cast<int>(selected - visible.begin());
            const int previousSelection = nav.selected;
            if (GalleryKeyboard(nav, visible.size(), search))
            {
                state.focusProjectName = true;
            }
            const bool selectionMoved = nav.selected != previousSelection;
            if (nav.selected >= 0)
            {
                app.SelectTemplate(visible[static_cast<std::size_t>(nav.selected)]);
            }
            if (refiltered)
            {
                state.templateGrid = {};
            }
            return DrawTemplateCards(state.templateGrid, visible, nav.selected, selectionMoved,
                                     search.active && !search.submitted,
                                     [&](int index, ImVec2 size) { DrawTemplateCard(app, index, size); });
        }

        // A scale-preserving projection of authored root positions. Draw in double precision
        // through the fit so extreme but finite transform coordinates cannot overflow the span.
        void DrawSceneMap(const TemplateScenePreview& preview, const ImVec2& size)
        {
            const ImVec2 origin = ImGui::GetCursorScreenPos();
            const ImVec2 end(origin.x + size.x, origin.y + size.y);
            ImGui::Dummy(size);
            if (!ImGui::IsItemVisible())
            {
                return;
            }
            auto* draw = ImGui::GetWindowDrawList();
            const float radius = Ui::Px(4.0f);
            draw->AddRectFilled(origin, end, Ui::Col(Role::SurfaceSunken), radius);
            draw->AddRect(origin, end, Ui::Col(Role::BorderStrong), radius);
            if (preview.roots.empty())
            {
                const char* caption = !preview.hasLayout    ? "No preview"
                                      : preview.entityCount ? "No root positions"
                                                            : "Empty scene";
                const auto extent = ImGui::CalcTextSize(caption);
                if (extent.x < size.x)
                {
                    draw->AddText(ImVec2(origin.x + (size.x - extent.x) * 0.5f, origin.y + (size.y - extent.y) * 0.5f),
                                  Ui::Col(Role::TextSecondary), caption);
                }
                return;
            }

            double left = preview.roots.front().x;
            double right = left;
            double bottom = preview.roots.front().up;
            double top = bottom;
            for (const auto& point : preview.roots)
            {
                left = std::min<double>(left, point.x);
                right = std::max<double>(right, point.x);
                bottom = std::min<double>(bottom, point.up);
                top = std::max<double>(top, point.up);
            }
            const float pad = radius * 2.5f;
            const double scale = std::min((size.x - 2.0f * pad) / std::max(0.001, right - left),
                                          (size.y - 2.0f * pad) / std::max(0.001, top - bottom));
            const ImVec2 centre(origin.x + size.x * 0.5f, origin.y + size.y * 0.5f);
            const auto grid = Ui::Col(Role::BorderSubtle, 0.6f);
            for (int step = 1; step < 8; ++step)
            {
                const float x = origin.x + size.x * static_cast<float>(step) / 8.0f;
                draw->AddLine(ImVec2(x, origin.y + radius), ImVec2(x, end.y - radius), grid);
                if (step % 2 == 0)
                {
                    const float y = origin.y + size.y * static_cast<float>(step) / 8.0f;
                    draw->AddLine(ImVec2(origin.x + radius, y), ImVec2(end.x - radius, y), grid);
                }
            }
            const bool hovered = ImGui::IsItemHovered();
            const auto mouse = ImGui::GetMousePos();
            const ScenePoint* nearest = nullptr;
            float best = 4.0f * radius * radius;
            for (const auto& point : preview.roots)
            {
                const float x = centre.x + static_cast<float>((point.x - (left + right) * 0.5) * scale);
                const float y = centre.y - static_cast<float>((point.up - (bottom + top) * 0.5) * scale);
                const float d2 = (mouse.x - x) * (mouse.x - x) + (mouse.y - y) * (mouse.y - y);
                if (hovered && d2 <= best)
                {
                    nearest = &point;
                    best = d2;
                }
                if (point.marker == SceneMarker::Camera)
                {
                    draw->AddTriangleFilled(ImVec2(x, y - radius), ImVec2(x + radius, y + radius),
                                            ImVec2(x - radius, y + radius), Ui::Col(Role::AccentText));
                }
                else if (point.marker == SceneMarker::Light)
                {
                    draw->AddCircle(ImVec2(x, y), radius, Ui::Col(Role::WarningText), 0, Ui::Px(1.5f));
                }
                else if (point.marker == SceneMarker::Mesh)
                {
                    draw->AddRectFilled(ImVec2(x - radius * 0.7f, y - radius * 0.7f),
                                        ImVec2(x + radius * 0.7f, y + radius * 0.7f), Ui::Col(Role::InfoText),
                                        Ui::Px(1.0f));
                }
                else
                {
                    draw->AddCircleFilled(ImVec2(x, y), radius * 0.5f, Ui::Col(Role::TextSecondary));
                }
            }
            if (nearest)
            {
                ImGui::SetTooltip("%s\nX %.2f   %s %.2f", nearest->name.c_str(), nearest->x,
                                  preview.sideView ? "Y" : "Z", nearest->up);
            }
        }

        void DrawTemplatePreview(LauncherApp& app)
        {
            const auto& preview = app.SelectedScenePreview();
            const auto& entry = app.Templates()[static_cast<std::size_t>(app.SelectedTemplate())];
            const float room = ImGui::GetContentRegionAvail().x;
            const bool horizontal = room >= Ui::Em(35.0f);
            const bool hasRoom = room >= Ui::Em(7.0f);
            auto& preferMap = app.ViewState().preferSceneMap;
            const auto image = hasRoom ? Backend_TemplateCapture(entry.directoryName) : 0;
            const auto mode =
                Captures::Choose(image != 0, preview.hasLayout, !preview.blockingError.empty(), preferMap);
            Ui::SubHeader(mode.showCapture ? "Reference capture" : "Default scene layout");
            if (hasRoom)
            {
                const float width = horizontal ? std::min(Ui::Em(19.f), room * .42f) : std::min(room, Ui::Em(22.f));
                const ImVec2 slot(width, width * Captures::kHeight / Captures::kWidth);
                if (mode.showCapture)
                {
                    Captures::Draw(image, slot);
                    HoverTooltip("Reference image from the packaged template.");
                }
                else
                {
                    const ImVec2 fallback(horizontal ? Ui::Em(16.0f) : room, Ui::Em(7.5f));
                    DrawSceneMap(preview, mode.canSwitch ? slot : fallback);
                }
                if (horizontal)
                {
                    ImGui::SameLine();
                }
            }

            ImGui::BeginGroup();
            ImGui::PushTextWrapPos(0.0f);
            {
                Ui::ScopedFont strong(FontRole::Strong);
                const auto title =
                    MiddleEllipsis(TemplateTitle(entry), std::max(0.0f, ImGui::GetContentRegionAvail().x));
                ImGui::TextUnformatted(title.c_str());
            }
            if (mode.showCapture && !entry.description.empty())
            {
                const auto description =
                    ClampToLines(entry.description, ImGui::GetContentRegionAvail().x, kCardDescriptionLines);
                Ui::SecondaryText("%s", description.c_str());
                TemplateDescriptionTooltip(entry);
            }
            if (!preview.scene.empty())
            {
                Ui::MonoText("%s", preview.scene.c_str());
            }
            if (preview.hasLayout)
            {
                if (preview.entityCount == 0)
                {
                    if (mode.showCapture)
                    {
                        Ui::SecondaryText("The editable scene opens empty. The capture shows a runtime preview.");
                    }
                    else
                    {
                        Ui::SecondaryText("This scene opens empty. Add your first entity in the editor.");
                    }
                }
                else if (mode.showCapture)
                {
                    Ui::SecondaryText("Default scene    %zu entities    %zu root positions", preview.entityCount,
                                      preview.roots.size());
                }
                else
                {
                    Ui::SecondaryText("%s    %zu entities    %zu root positions",
                                      preview.sideView ? "Side view (X/Y)" : "Overhead (X/Z)", preview.entityCount,
                                      preview.roots.size());
                    Ui::SecondaryText(
                        "Squares mark meshes, rings mark lights, triangles mark cameras and dots mark other roots.");
                }
            }
            if (!preview.blockingError.empty())
            {
                Ui::StatusText(Status::Error, "%s", preview.blockingError.c_str());
            }
            else if (!preview.warning.empty())
            {
                Ui::StatusText(Status::Warning, "%s", preview.warning.c_str());
            }
            ImGui::PopTextWrapPos();
            if (mode.canSwitch)
            {
                const char* toggle = mode.showCapture ? Captures::kShowMap : Captures::kShowCapture;
                const float required =
                    ButtonWidth(toggle) + ImGui::GetStyle().ItemSpacing.x + ButtonWidth("Recheck template");
                const bool inlineActions = ImGui::GetContentRegionAvail().x >= required;
                Captures::DrawSwitch(mode, preferMap);
                if (inlineActions)
                {
                    ImGui::SameLine();
                }
            }
            if (Ui::SecondaryButton("Recheck template"))
            {
                app.RefreshTemplatePreview();
            }
            ImGui::EndGroup();
        }

        void DrawNewProjectForm(LauncherApp& app)
        {
            NewProjectForm& form = app.Form();
            NewProjectValidation validation = app.ValidateNewProject();
            const ImGuiStyle& style = ImGui::GetStyle();
            if (Ui::BeginPropertyGrid("##NewProjectForm"))
            {
                Ui::PropertyLabel("Name");
                auto& state = app.ViewState();
                if (ProjectInput("##Name", form.name, state.focusProjectName, state.templateGrid.reflow))
                {
                    state.projectError.clear();
                    validation = app.ValidateNewProject();
                }
                if (!validation.nameError.empty())
                {
                    ImGui::PushTextWrapPos(0.0f);
                    Ui::StatusText(Status::Error, "%s", validation.nameError.c_str());
                    ImGui::PopTextWrapPos();
                }

                Ui::PropertyLabel("Location");
                const float browseWidth = ButtonWidth(kBrowseLabel);
                const bool inlineBrowse = ImGui::GetContentRegionAvail().x > browseWidth + Ui::Em(8.0f);
                if (inlineBrowse)
                {
                    ImGui::SetNextItemWidth(-(browseWidth + style.ItemInnerSpacing.x));
                }
                if (ProjectInput("##Location", form.location, state.focusProjectLocation, state.templateGrid.reflow))
                {
                    state.projectError.clear();
                    validation = app.ValidateNewProject();
                }
                if (inlineBrowse)
                {
                    ImGui::SameLine(0.0f, style.ItemInnerSpacing.x);
                }
                if (Ui::SecondaryButton(kBrowseLabel))
                {
                    app.BrowseNewProjectLocation();
                    validation = app.ValidateNewProject();
                }
                if (!validation.locationError.empty())
                {
                    ImGui::PushTextWrapPos(0.0f);
                    Ui::StatusText(Status::Error, "%s", validation.locationError.c_str());
                    ImGui::PopTextWrapPos();
                }

                Ui::PropertyLabel("Project folder");
                ImGui::PushTextWrapPos(0.0f);
                if (validation.projectRoot.empty())
                {
                    Ui::SecondaryText("Enter a name and location to see the project folder.");
                }
                else
                {
                    Ui::MonoText("%s", PathToUtf8(validation.projectRoot).c_str());
                }
                ImGui::PopTextWrapPos();
                Ui::EndPropertyGrid();
            }

            ImGui::Dummy(ImVec2(0.0f, Ui::Px(kSectionGap)));
            if (!app.ViewState().projectError.empty())
            {
                ImGui::PushTextWrapPos(0.0f);
                Ui::StatusText(Status::Error, "%s", app.ViewState().projectError.c_str());
                ImGui::PopTextWrapPos();
            }
            Ui::ScopedDisabled disabled(!validation.IsValid(), validation.FirstError().c_str());
            const bool retry = validation.IsValid() && !app.ViewState().projectError.empty();
            if (Ui::PrimaryButton(retry ? "Try Again" : "Create Project"))
            {
                app.CreateNewProject();
            }
        }

        void DrawCreationProgress(LauncherApp& app, const char* phase)
        {
            const auto& entry = app.Templates()[static_cast<std::size_t>(app.SelectedTemplate())];
            ImGui::PushTextWrapPos(0.0f);
            {
                Ui::ScopedFont title(FontRole::H1);
                ImGui::TextUnformatted(app.Form().name);
            }
            Ui::SecondaryText("New project from %s", TemplateTitle(entry).data());
            ImGui::Dummy(ImVec2(0.0f, Ui::Px(kSectionGap)));
            Ui::StatusText(Status::Info, "%s", phase);
            if (ImGui::GetContentRegionAvail().x > 0.0f)
            {
                Ui::ProgressIndeterminate("##CreatingProject", ImVec2());
            }
            ImGui::Dummy(ImVec2(0.0f, Ui::Px(kSectionGap)));
            Ui::SecondaryText("Parent folder");
            Ui::MonoText("%s", app.Form().location);
            ImGui::PopTextWrapPos();
        }

        void DrawNewProjectPage(LauncherApp& app)
        {
            {
                Ui::ScopedFont title(FontRole::H1);
                ImGui::TextUnformatted("New Project");
            }
            ImGui::PushTextWrapPos(0.0f);
            Ui::SecondaryText("Pick a template, name the project and choose where to create it.");
            ImGui::PopTextWrapPos();

            if (app.Templates().empty())
            {
                Ui::Banner(Status::Error,
                           "No templates found in the development tree or installed SparkEngine share directory.");
                return;
            }
            Ui::SubHeader("Template");
            if (!DrawTemplateGrid(app))
            {
                return;
            }
            ImGui::Dummy(ImVec2(0.0f, Ui::Px(kSectionGap)));
            DrawTemplatePreview(app);
            ImGui::Dummy(ImVec2(0.0f, Ui::Px(kSectionGap)));
            Ui::SubHeader("Project");
            if (app.ViewState().focusProjectName || app.ViewState().focusProjectLocation)
            {
                ImGui::SetScrollHereY(0.15f);
            }
            DrawNewProjectForm(app);
        }
    } // namespace

    namespace
    {
        /// Ember tokens for @p appearance with the launcher's Comfortable metrics and body size.
        Ui::Tokens LauncherTokens(Spark::Ui::Appearance appearance)
        {
            Ui::Tokens tokens = Ui::GenerateTokens(Ui::BuiltinSeed(Ui::PaletteId::Ember), appearance);
            // The Comfortable profile replaces the spacing only; the appearance's focus ring width
            // (3 px in High Contrast) stays.
            const float focusRing = tokens.metrics.focusRing;
            tokens.metrics = Ui::MetricsFor(Ui::Density::Standard, Ui::MetricsProfile::Comfortable);
            tokens.metrics.focusRing = focusRing;
            tokens.type.body = kComfortableBodyPx;
            return tokens;
        }
    } // namespace

    void InstallLauncherStyle(float dpiScale, Spark::Ui::Appearance appearance)
    {
        ImGuiContext* context = ImGui::GetCurrentContext();
        if (context == nullptr)
        {
            return;
        }
        const Ui::Tokens tokens = LauncherTokens(appearance);
        Ui::Install(context, tokens, SanitizeLauncherScale(dpiScale), 1.0f, false);
        Ui::InstallFocusRing(context);

        const std::filesystem::path fontDirectory = Ui::FindFontDirectory(GetLauncherExecutablePath().parent_path());
        const Ui::FontSet fonts = Ui::LoadFontSet(*ImGui::GetIO().Fonts, fontDirectory, tokens.type.body);
        if (!fonts.diagnostic.empty())
        {
            std::fprintf(stderr, "SparkLauncher fonts: %s\n", fonts.diagnostic.c_str());
        }
    }

    void SetLauncherAppearance(Spark::Ui::Appearance appearance)
    {
        Ui::SetTokens(LauncherTokens(appearance));
    }

    void DrawLauncher(LauncherApp& app)
    {
        if (ImGui::GetCurrentContext() == nullptr)
        {
            return;
        }
        const ImGuiIO& io = ImGui::GetIO();
        if (!IsLauncherExtentUsable(io.DisplaySize.x, io.DisplaySize.y))
        {
            return;
        }
        const ImGuiViewport* viewport = ImGui::GetMainViewport();
        if (viewport == nullptr || !IsLauncherExtentUsable(viewport->WorkSize.x, viewport->WorkSize.y) ||
            !std::isfinite(viewport->WorkPos.x) || !std::isfinite(viewport->WorkPos.y))
        {
            return;
        }
        ImGui::SetNextWindowPos(viewport->WorkPos);
        ImGui::SetNextWindowSize(viewport->WorkSize);
        const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                                       ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings |
                                       ImGuiWindowFlags_NoBringToFrontOnFocus;

        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
        ImGui::Begin("SparkLauncher", nullptr, flags);
        ImGui::PopStyleVar();

        const char* progress = app.CreationProgress();
        {
            Ui::ScopedDisabled busy(progress != nullptr);
            DrawRail(app);
        }
        ImGui::SameLine(0.0f, 0.0f);

        // Use independent scroll state so progress is visible even after submitting below the fold.
        const char* content =
            app.ActiveView() == LauncherView::NewProject ? "##NewProjectContent" : "##LauncherContent";
        ImGui::BeginChild(progress ? "##CreationProgress" : content, ImVec2(0.0f, 0.0f),
                          ImGuiChildFlags_AlwaysUseWindowPadding);
        if (progress)
        {
            DrawCreationProgress(app, progress);
        }
        else
        {
            DrawStatusBanner(app);
            switch (app.ActiveView())
            {
            case LauncherView::Projects:
                DrawProjectsPage(app);
                break;
            case LauncherView::NewProject:
                DrawNewProjectPage(app);
                break;
            }
        }
        ImGui::EndChild();

        ImGui::End();
    }
} // namespace SparkLauncher
