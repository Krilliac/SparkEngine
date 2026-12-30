#pragma once

#include "LauncherGallery.h"
#include "SparkUI/Widgets.h"

#include <array>
#include <cstddef>
#include <imgui.h>

namespace SparkLauncher
{
    /// Consume an explicit focus request once, even when this form starts below the fold.
    template <std::size_t N> bool ProjectInput(const char* id, char (&text)[N], bool& focus, bool reflow)
    {
        if (focus)
        {
            ImGui::SetKeyboardFocusHere();
        }
        const bool changed = ImGui::InputText(id, text, N);
        if (focus || (reflow && ImGui::IsItemActive() && !ImGui::IsItemVisible()))
        {
            ImGui::SetScrollHereY(0.25f);
            focus = false;
        }
        return changed;
    }

    // Render on the UI thread, then filter the list and pass this frame's input to GalleryKeyboard.
    template <std::size_t N>
    Spark::Ui::SearchFieldNavigation GallerySearch(const char* id, std::array<char, N>& text,
                                                   GalleryNavigation& navigation, const char* hint)
    {
        const bool focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
                             !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup);
        const auto& io = ImGui::GetIO();
        if (focused && io.KeyCtrl && !io.KeyAlt && !io.KeyShift && !io.KeySuper &&
            ImGui::IsKeyPressed(ImGuiKey_F, false))
        {
            (void)navigation.Apply(GalleryCommand::FocusSearch, 0);
        }
        ImGui::BeginGroup();
        const bool reveal = navigation.focusSearch;
        if (reveal)
        {
            ImGui::SetKeyboardFocusHere();
            navigation.focusSearch = false;
        }
        Spark::Ui::SearchFieldNavigation search;
        if (Spark::Ui::ClearableSearchField(id, text.data(), text.size(), hint, &search))
        {
            navigation.selected = -1;
        }
        ImGui::EndGroup();
        if (reveal)
        {
            ImGui::SetScrollHereY(0.0f);
        }
        if (focused && (search.active || (!io.WantTextInput && !ImGui::IsAnyItemActive())) &&
            ImGui::IsKeyPressed(ImGuiKey_Escape, false))
        {
            text[0] = '\0';
            (void)navigation.Apply(GalleryCommand::Cancel, 0);
        }
        return search;
    }

    // The two galleries share this routing. A focused button, input or popup keeps its own action.
    [[nodiscard]] inline bool GalleryKeyboard(GalleryNavigation& navigation, std::size_t count,
                                              const Spark::Ui::SearchFieldNavigation& search)
    {
        const auto& io = ImGui::GetIO();
        const bool searching = search.active || search.submitted;
        const bool otherControl = search.cleared || (!search.active && ImGui::IsAnyItemActive()) ||
                                  (!searching && io.NavVisible && ImGui::IsAnyItemFocused());
        const GalleryKeyboardContext context{ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows),
                                             ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup),
                                             searching,
                                             io.WantTextInput,
                                             ImGui::IsAnyItemActive(),
                                             io.KeyCtrl || io.KeyAlt || io.KeyShift || io.KeySuper,
                                             otherControl};
        if (!CanNavigateGallery(context))
        {
            return false;
        }

        // During editing only consume the text widget's own callbacks. Home/End belong to its caret.
        if (searching)
        {
            if (search.history == ImGuiKey_UpArrow)
            {
                (void)navigation.Apply(GalleryCommand::Up, count);
            }
            else if (search.history == ImGuiKey_DownArrow)
            {
                (void)navigation.Apply(GalleryCommand::Down, count);
            }
            return search.submitted && navigation.Apply(GalleryCommand::Activate, count);
        }
        if (ImGui::IsKeyPressed(ImGuiKey_UpArrow))
        {
            (void)navigation.Apply(GalleryCommand::Up, count);
        }
        if (ImGui::IsKeyPressed(ImGuiKey_DownArrow))
        {
            (void)navigation.Apply(GalleryCommand::Down, count);
        }
        if (ImGui::IsKeyPressed(ImGuiKey_Home))
        {
            (void)navigation.Apply(GalleryCommand::Home, count);
        }
        if (ImGui::IsKeyPressed(ImGuiKey_End))
        {
            (void)navigation.Apply(GalleryCommand::End, count);
        }
        return (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false)) &&
               navigation.Apply(GalleryCommand::Activate, count);
    }
} // namespace SparkLauncher
