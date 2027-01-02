/// @file SceneToolbar.h
/// Adaptive Scene View row. Only the view owns camera, selection and document mutations.
#pragma once

#include <cstdint>
#include "../Core/EditorIcons.h"
#include "SparkUI/Runtime.h"
#include "SparkUI/Widgets.h"
#include <imgui.h>
#include <algorithm>
#include <string>
#include <string_view>

namespace SparkEditor::SceneToolbar
{
    namespace Ui = Spark::Ui;

    enum class Action : std::uint8_t
    {
        NoAction,
        Frame,
        Return,
        Duplicate,
        Ground,
        Clear
    };

    struct Selection
    {
        std::string name;
        bool selected = false;
        bool transform = false;
        bool previousView = false;
    };

    inline constexpr const char* kCamera = ICON_FA_CAMERA " Camera";
    inline constexpr const char* kFrame = ICON_FA_CROSSHAIRS " Frame (F)###FocusSel";
    inline constexpr const char* kMore = "##SceneCommands";

    inline float RenderModeWidth()
    {
        return ImGui::CalcTextSize("Wireframe").x + ImGui::GetFrameHeight() + 2 * ImGui::GetStyle().FramePadding.x;
    }

    inline float ButtonWidth(const char* label)
    {
        return ImGui::CalcTextSize(label, nullptr, true).x + ImGui::GetStyle().FramePadding.x * 2;
    }

    struct Metrics
    {
        float icon = std::max(Ui::Px(24.f), ImGui::GetFrameHeight());
        float gap = ImGui::GetStyle().ItemSpacing.x;
        float frame = ButtonWidth(kFrame);
        // Six square icons, two combos, Camera, four separators and twelve gaps.
        float tools = 6 * icon + RenderModeWidth() + Ui::Em(5) + ButtonWidth(kCamera) + 4 + 12 * gap;
        float actions = frame + 4 * (icon + gap);
        float name = Ui::Em(9);
        float full = tools + name + actions + 2 * gap + Ui::Px(8);
    };

    inline Action Menu(const Selection& state)
    {
        Action action = Action::NoAction;
        ImGui::Separator();
        Ui::TruncatedText(state.name, Ui::Em(18), state.selected ? Ui::Role::AccentText : Ui::Role::TextSecondary);
        if (ImGui::MenuItem("Frame selection", "F", false, state.transform))
        {
            action = Action::Frame;
        }
        if (ImGui::MenuItem("Return to previous view", nullptr, false, state.previousView))
        {
            action = Action::Return;
        }
        if (ImGui::MenuItem("Duplicate", "Ctrl+D", false, state.selected))
        {
            action = Action::Duplicate;
        }
        if (ImGui::MenuItem("Align to ground", "End", false, state.transform))
        {
            action = Action::Ground;
        }
        if (ImGui::MenuItem("Clear selection", nullptr, false, state.selected))
        {
            action = Action::Clear;
        }
        return action;
    }

    // Controls renders the very same groups inline or stacked in a popup. The child
    // toolbar has no scrollbar, so the overflow trigger must remain the first item.
    template <typename Controls> Action Draw(const Selection& state, Controls&& controls)
    {
        const Metrics m;
        const float width = ImGui::GetContentRegionAvail().x;
        const bool full = width >= m.full;
        Action action = Action::NoAction;
        if (full)
        {
            controls(false);
        }
        else if (Ui::IconButton("SceneTools", ICON_FA_BARS, "Scene tools and selection"))
        {
            ImGui::OpenPopup(kMore);
        }

        if (ImGui::BeginPopup(kMore))
        {
            controls(true);
            action = Menu(state);
            ImGui::EndPopup();
        }

        if (!full && width < m.icon * 2 + m.gap)
        {
            return action;
        }

        ImGui::SameLine();
        const float available = ImGui::GetContentRegionAvail().x;
        const bool clear = full || available >= m.frame + m.gap + m.icon;
        const bool expanded = available >= m.frame;
        const float actions = full ? m.actions : (expanded ? m.frame : m.icon) + (clear ? m.gap + m.icon : 0.f);
        const float right = ImGui::GetCursorPosX() + available;
        const float nameWidth = std::min(available - actions - m.gap, Ui::Em(20));
        if (nameWidth >= Ui::Em(4))
        {
            const float labelWidth = std::min(nameWidth, ImGui::CalcTextSize(state.name.c_str()).x);
            ImGui::SetCursorPosX(right - actions - m.gap - labelWidth);
            ImGui::AlignTextToFramePadding();
            Ui::TruncatedText(state.name, nameWidth, state.selected ? Ui::Role::AccentText : Ui::Role::TextSecondary);
            ImGui::SameLine();
        }
        ImGui::SetCursorPosX(right - actions);

        if (expanded)
        {
            ImGui::BeginDisabled(!state.transform);
            if (Ui::SecondaryButton(kFrame) && state.transform)
            {
                action = Action::Frame;
            }
            ImGui::EndDisabled();
        }
        else if (Ui::IconButton("FocusSel", ICON_FA_CROSSHAIRS, "Frame Selection (F)", false, state.transform))
        {
            action = Action::Frame;
        }

        if (full)
        {
            ImGui::SameLine();
            if (Ui::IconButton("PreviousView", ICON_FA_HISTORY, "Return to previous view", false, state.previousView))
            {
                action = Action::Return;
            }
            ImGui::SameLine();
            if (Ui::IconButton("Duplicate", ICON_FA_COPY, "Duplicate (Ctrl+D)", false, state.selected))
            {
                action = Action::Duplicate;
            }
            ImGui::SameLine();
            if (Ui::IconButton("AlignGround", ICON_FA_ARROW_DOWN, "Align to Ground (End)", false, state.transform))
            {
                action = Action::Ground;
            }
        }
        if (clear)
        {
            ImGui::SameLine();
            if (Ui::IconButton("ClearSel", ICON_FA_TIMES, "Clear selection", false, state.selected))
            {
                action = Action::Clear;
            }
        }
        return action;
    }

    inline std::string Label(std::string_view name, unsigned id)
    {
        std::string display = name.empty() ? "Entity #" + std::to_string(id) : std::string(name);
        // Names are text, never widget IDs or filenames. Keep imported names on one row.
        std::replace_if(display.begin(), display.end(), [](unsigned char c) { return c < 32; }, ' ');
        return ICON_FA_MOUSE_POINTER "  " + display;
    }
} // namespace SparkEditor::SceneToolbar
