/** @file LauncherTemplateGrid.h @brief Keyboard-accessible template viewport for the New Project page. */
#pragma once

#include "LauncherTemplateCaptures.h"
#include "LauncherViews.h"
#include "SparkUI/Widgets.h"
#include "SparkUI/Runtime.h"

#include <imgui.h>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>

namespace SparkLauncher
{
    /// UI thread only. The callback draws one card under a stable template ID.
    /// Reserve space for the preview and form, leaving the page itself scrollable on short screens.
    template <class DrawCard>
    bool DrawTemplateCards(TemplateGridState& previous, std::span<const int> visible, int selected, bool selectionMoved,
                           bool searchActive, DrawCard drawCard)
    {
        namespace Ui = Spark::Ui;
        if (selected < 0 || static_cast<std::size_t>(selected) >= visible.size())
        {
            previous = {};
            return false;
        }

        const auto& style = ImGui::GetStyle();
        const float width = std::floor(ImGui::GetContentRegionAvail().x);
        const float inset = std::ceil(Ui::Px(Ui::ActiveTokens().metrics.focusRing + 2.0f));
        const float cardWidth = Ui::Em(15.0f);
        // Give the screenshot room on an ordinary desktop. A short dock still
        // leaves room to navigate to the project inputs without a clipped card.
        const float pageHeight = ImGui::GetWindowHeight();
        const float ems = pageHeight >= Ui::Em(37.f) ? 11.75f : pageHeight >= Ui::Em(26.f) ? 9.f : 7.f;
        // Match ImGui's integer row advance at fractional desktop scales.
        const float cardHeight = std::floor(Ui::Em(ems));
        const float pitch = cardHeight + style.ItemSpacing.y;
        // All arguments here are already scaled to physical pixels.
        const int fullColumns =
            LauncherLayout::CardGridColumns(width - 2.0f * inset, cardWidth, style.ItemSpacing.x, 1.0f);
        if (!fullColumns || pitch <= 0.0f || cardHeight <= 0.0f)
        {
            return false;
        }

        const float totalRows = static_cast<float>(1 + (visible.size() - 1) / static_cast<std::size_t>(fullColumns));
        // CursorPosY is local and independent of page scroll. A stacked preview needs more space.
        const float reserve = Ui::Em(width >= Ui::Em(35.0f) ? 23.0f : 30.0f);
        const float space = ImGui::GetWindowHeight() - ImGui::GetCursorPosY() - style.WindowPadding.y - reserve;
        const float rows =
            std::clamp(std::floor((space - 2.0f * inset + style.ItemSpacing.y) / pitch), 1.0f, totalRows);
        const float height = std::ceil(rows * pitch - style.ItemSpacing.y + 2.0f * inset);
        // Measure the parent even when the entire child is clipped. Scrolling alone changes none
        // of these values. Remember the selection until its new row can actually be submitted.
        previous.reflow =
            previous.width > 0.0f && (width != previous.width || height != previous.height ||
                                      pitch != previous.rowPitch || ImGui::GetWindowHeight() != previous.pageHeight);
        previous.width = width;
        previous.height = height;
        previous.rowPitch = pitch;
        previous.pageHeight = ImGui::GetWindowHeight();
        previous.pendingReveal |= previous.reflow;
        const bool scroll = rows < totalRows;
        const auto flags = scroll ? ImGuiWindowFlags_AlwaysVerticalScrollbar
                                  : ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;
        const float top = ImGui::GetCursorPosY() - ImGui::GetScrollY();
        const bool clipped = top < 0.0f || top + height > ImGui::GetWindowHeight();
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(inset, inset));
        const bool show =
            ImGui::BeginChild("##TemplateCards", ImVec2(width, height),
                              ImGuiChildFlags_AlwaysUseWindowPadding | ImGuiChildFlags_NavFlattened, flags);
        ImGui::PopStyleVar();
        const bool galleryFocused = searchActive || ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows);
        const bool reveal = selectionMoved || (galleryFocused && previous.pendingReveal);
        if (show)
        {
            // Recompute after ImGui has reserved the scrollbar gutter.
            const float room = ImGui::GetContentRegionAvail().x;
            const int columns = LauncherLayout::CardGridColumns(room, cardWidth, style.ItemSpacing.x, 1.0f);
            if (columns > 0)
            {
                const int index = visible[static_cast<std::size_t>(selected)];
                if (reveal || previous.selected != selected || previous.templateIndex != index ||
                    (galleryFocused && previous.columns != columns) || ImGui::IsWindowAppearing())
                {
                    const float rowY = static_cast<float>(selected / columns) * pitch;
                    const float offset = ImGui::GetScrollY();
                    if (rowY < offset)
                    {
                        ImGui::SetScrollY(rowY);
                    }
                    else if (rowY > offset + (rows - 1.0f) * pitch)
                    {
                        ImGui::SetScrollY(rowY - (rows - 1.0f) * pitch);
                    }
                }
                previous.templateIndex = index;
                previous.selected = selected;
                previous.columns = columns;
                if (reveal)
                {
                    previous.pendingReveal = false;
                }
                const ImVec2 size(std::min(room, cardWidth), cardHeight);
                for (std::size_t i = 0; i < visible.size(); ++i)
                {
                    if (i % static_cast<std::size_t>(columns) != 0)
                    {
                        ImGui::SameLine();
                    }
                    ImGui::PushID(visible[i]);
                    drawCard(visible[i], size);
                    ImGui::PopID();
                }
            }
        }
        ImGui::EndChild();
        if (reveal && clipped)
        {
            ImGui::SetScrollHereY();
        }
        return true;
    }
} // namespace SparkLauncher

namespace SparkLauncher::Captures
{
    /// The only texture coordinates used by either renderer. The rounded clipping
    /// follows the UI surface, with no crop or theme tint applied to the image.
    inline bool Draw(std::uintptr_t texture, const ImVec2& slot)
    {
        const auto fit = Fit(slot.x, slot.y);
        if (!texture || fit.width < 1.f || fit.height < 1.f)
        {
            return false;
        }
        const auto origin = ImGui::GetCursorScreenPos();
        ImGui::Dummy(slot);
        if (ImGui::IsItemVisible())
        {
            namespace Ui = Spark::Ui;
            const ImVec2 start(origin.x + fit.x, origin.y + fit.y);
            const ImVec2 end(start.x + fit.width, start.y + fit.height);
            auto* draw = ImGui::GetWindowDrawList();
            const float radius = Ui::Px(Ui::ActiveTokens().metrics.rCard) * .6f;
            draw->AddImageRounded(static_cast<ImTextureID>(texture), start, end, ImVec2(0.f, 0.f), ImVec2(1.f, 1.f),
                                  ImGui::GetColorU32(IM_COL32_WHITE), radius);
            draw->AddRect(start, end, Ui::Col(Ui::Role::BorderSubtle), radius);
        }
        return true;
    }

    inline constexpr const char* kShowMap = "Show scene map###PreviewMode";
    inline constexpr const char* kShowCapture = "Show capture###PreviewMode";

    /// Stable keyboard target when the displayed surface changes. The preference
    /// survives switching through a template that has only one representation.
    inline void DrawSwitch(const Presentation& mode, bool& preferMap)
    {
        if (mode.canSwitch && Spark::Ui::SecondaryButton(mode.showCapture ? kShowMap : kShowCapture))
        {
            preferMap = mode.showCapture;
        }
    }
} // namespace SparkLauncher::Captures
