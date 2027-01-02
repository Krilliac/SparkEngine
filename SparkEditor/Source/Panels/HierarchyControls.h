/// @file HierarchyControls.h
/// Renderer-free ImGui controls shared by the Hierarchy and Inspector.
#pragma once

#include <cstdint>
#include "HierarchyQuery.h"
#include "../Core/EditorIcons.h"
#include "SparkUI/Fonts.h"
#include "SparkUI/Runtime.h"
#include "SparkUI/Widgets.h"
#include <imgui.h>
#include <algorithm>
#include <cstdio>

namespace SparkEditor::Outliner
{
    namespace Ui = Spark::Ui;

    struct Visual
    {
        const char* icon;
        Ui::Role ink;
    };

    inline Visual Style(Scope scope)
    {
        switch (scope)
        {
        case Scope::Camera:
            return {ICON_FA_CAMERA, Ui::Role::InfoText};
        case Scope::Light:
            return {ICON_FA_SUN, Ui::Role::WarningText};
        case Scope::Spawn:
            return {ICON_FA_FLAG, Ui::Role::SuccessText};
        case Scope::Audio:
            return {ICON_FA_VOLUME_UP, Ui::Role::InfoText};
        case Scope::Sprite:
            return {ICON_FA_IMAGE, Ui::Role::AccentText};
        case Scope::Mesh:
            return {ICON_FA_CUBE, Ui::Role::AccentText};
        case Scope::Entity:
            return {ICON_FA_DOT_CIRCLE, Ui::Role::TextSecondary};
        case Scope::Hidden:
            return {ICON_FA_EYE_SLASH, Ui::Role::WarningText};
        case Scope::All:
            return {ICON_FA_SITEMAP, Ui::Role::TextSecondary};
        }
        return {ICON_FA_SITEMAP, Ui::Role::TextSecondary};
    }

    inline void ScopeMenu(Scope& current)
    {
        for (auto scope : {Scope::All, Scope::Mesh, Scope::Light, Scope::Camera, Scope::Sprite, Scope::Audio,
                           Scope::Spawn, Scope::Entity, Scope::Hidden})
        {
            if (scope == Scope::Mesh || scope == Scope::Hidden)
            {
                ImGui::Separator();
            }
            const std::string label = std::string(Style(scope).icon) + "  " + Title(scope);
            if (ImGui::MenuItem(label.c_str(), nullptr, current == scope))
            {
                current = scope;
            }
        }
    }

    enum class Action : std::uint8_t
    {
        NoAction,
        Create,
        Duplicate,
        Rename,
        DeleteEntity,
        Reveal,
        ToggleEye,
        SelectParent
    };

    inline constexpr const char* kScope = "##EntityScopeMenu";
    inline constexpr const char* kActions = "##EntityActions";
    inline constexpr const char* kNew = ICON_FA_PLUS " New###CreateEntity";
    inline constexpr const char* kReveal = ICON_FA_CROSSHAIRS " Reveal###RevealEntity";
    inline constexpr const char* kShow = ICON_FA_EYE_SLASH " Show###Visibility";
    inline constexpr const char* kHide = ICON_FA_EYE " Hide###Visibility";

    inline float ButtonWidth(const char* label)
    {
        return ImGui::CalcTextSize(label, nullptr, true).x + 2 * ImGui::GetStyle().FramePadding.x;
    }

    inline Action Toolbar(Scope& scope, bool selected, bool matches)
    {
        const float width = ImGui::GetContentRegionAvail().x;
        const float icon = std::max(Ui::Px(24), ImGui::GetFrameHeight());
        const float gap = ImGui::GetStyle().ItemSpacing.x;
        const std::string scopeLabel =
            std::string(ICON_FA_FILTER " ") + Title(scope) + " " ICON_FA_CHEVRON_DOWN "###Scope";
        const float filterW = ButtonWidth(scopeLabel.c_str());
        const float revealW = ButtonWidth(kReveal);
        const float newW = ButtonWidth(kNew);
        const bool inlineEdits = width >= newW + 3 * icon + revealW + filterW + 5 * gap;
        const bool showNew = inlineEdits || width >= newW + icon + revealW + filterW + 3 * gap;
        const bool showScope = width >= 2 * icon + gap;
        const bool showReveal = width >= 3 * icon + 2 * gap;
        Action action = Action::NoAction;
        if (showNew)
        {
            if (Ui::SecondaryButton(kNew))
            {
                action = Action::Create;
            }
            ImGui::SameLine();
        }

        if (inlineEdits)
        {
            if (Ui::IconButton("Duplicate", ICON_FA_COPY, "Duplicate entity (Ctrl+D)", false, matches))
            {
                action = Action::Duplicate;
            }
            ImGui::SameLine();
            if (Ui::IconButton("Rename", ICON_FA_EDIT, "Rename entity (F2)", false, matches))
            {
                action = Action::Rename;
            }
            ImGui::SameLine();
            if (Ui::IconButton("Delete", ICON_FA_TRASH, "Delete entity (Del)", false, matches))
            {
                action = Action::DeleteEntity;
            }
        }
        else if (Ui::IconButton("Actions", ICON_FA_ELLIPSIS, "Entity actions and filters"))
        {
            ImGui::OpenPopup(kActions);
        }

        if (ImGui::BeginPopup(kActions))
        {
            if (ImGui::MenuItem(ICON_FA_PLUS "  New entity"))
            {
                action = Action::Create;
            }
            if (ImGui::MenuItem(ICON_FA_CROSSHAIRS "  Reveal selection", nullptr, false, selected))
            {
                action = Action::Reveal;
            }
            if (ImGui::BeginMenu(ICON_FA_FILTER "  Filter by type or visibility"))
            {
                ScopeMenu(scope);
                ImGui::EndMenu();
            }
            ImGui::Separator();
            if (selected && !matches)
            {
                Ui::SecondaryText("Selection outside this filter");
            }
            if (ImGui::MenuItem(ICON_FA_COPY "  Duplicate", "Ctrl+D", false, matches))
            {
                action = Action::Duplicate;
            }
            if (ImGui::MenuItem(ICON_FA_EDIT "  Rename", "F2", false, matches))
            {
                action = Action::Rename;
            }
            if (ImGui::MenuItem(ICON_FA_TRASH "  Delete", "Del", false, matches))
            {
                action = Action::DeleteEntity;
            }
            ImGui::EndPopup();
        }

        if (showScope)
        {
            ImGui::SameLine();
            const float right = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
            const float available = ImGui::GetContentRegionAvail().x;
            const bool scopeText = available >= filterW + (showReveal ? icon + gap : 0.f);
            const float scopeW = scopeText ? filterW : icon;
            if (showReveal)
            {
                const bool revealText = available >= revealW + scopeW + gap;
                ImGui::SetCursorPosX(right - scopeW - gap - (revealText ? revealW : icon));
                if (revealText)
                {
                    ImGui::BeginDisabled(!selected);
                    if (selected && !matches)
                    {
                        ImGui::PushStyleColor(ImGuiCol_Text, Ui::ColV(Ui::Role::WarningText));
                    }
                    if (Ui::SecondaryButton(kReveal) && selected)
                    {
                        action = Action::Reveal;
                    }
                    if (selected && !matches)
                    {
                        ImGui::PopStyleColor();
                    }
                    ImGui::EndDisabled();
                    ImGui::SetItemTooltip("Reveal the selection and clear filters");
                }
                else if (Ui::IconButton("RevealEntity", ICON_FA_CROSSHAIRS, "Reveal selection and clear filters",
                                        selected && !matches, selected))
                {
                    action = Action::Reveal;
                }
                ImGui::SameLine();
            }
            ImGui::SetCursorPosX(right - scopeW);
            if (scope != Scope::All)
            {
                ImGui::PushStyleColor(ImGuiCol_Text, Ui::ColV(Ui::Role::AccentText));
            }
            bool opened = scopeText ? Ui::SecondaryButton(scopeLabel.c_str())
                                    : Ui::IconButton("Scope", ICON_FA_FILTER, Title(scope), scope != Scope::All);
            if (scope != Scope::All)
            {
                ImGui::PopStyleColor();
            }
            if (opened)
            {
                ImGui::OpenPopup(kScope);
            }
            if (scopeText)
            {
                ImGui::SetItemTooltip("Filter by type or visibility");
            }
        }
        if (ImGui::BeginPopup(kScope))
        {
            ScopeMenu(scope);
            ImGui::EndPopup();
        }
        return action;
    }

    inline bool Search(char* buffer, std::size_t size, Ui::SearchFieldNavigation& events)
    {
        const auto& io = ImGui::GetIO();
        // Ctrl+F belongs to the global Search panel. Do not intercept another widget's editing keys.
        const bool focus = ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows) && io.KeyCtrl && !io.KeyAlt &&
                           !io.KeyShift && !io.KeySuper && !io.WantTextInput && !ImGui::IsAnyItemActive() &&
                           !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup) &&
                           ImGui::IsKeyPressed(ImGuiKey_L, false);
        const char* hint =
            ImGui::GetContentRegionAvail().x >= Ui::Em(16.f) ? "Name, type or #ID    Ctrl+L" : "Name, type or #ID";
        ImGui::BeginGroup();
        if (focus)
        {
            ImGui::SetKeyboardFocusHere();
        }
        const bool changed = Ui::ClearableSearchField("##HierarchySearch", buffer, size, hint, &events);
        ImGui::EndGroup();
        if (focus)
        {
            ImGui::SetScrollHereY(0.f);
        }
        ImGui::SetItemTooltip("Ctrl+L to search. Combine words and #ID. Up / Down cycle matches, Enter selects.");
        return changed;
    }

    template <typename Document>
    bool NavigateSearch(Document* owner, ::World* world, const Ui::SearchFieldNavigation& events, View& view)
    {
        const int step = events.history == ImGuiKey_UpArrow ? -1 : events.history == ImGuiKey_DownArrow ? 1 : 0;
        const auto& io = ImGui::GetIO();
        if (!owner || !world || events.cleared || (!events.submitted && (!step || !events.active)) || io.KeyCtrl ||
            io.KeyAlt || io.KeyShift || io.KeySuper || ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup))
        {
            return false;
        }
        const auto selected = owner->GetSelectedEntity();
        const auto target = view.Navigate(selected, step);
        if (!Select(owner, world, selected, target))
        {
            return false;
        }
        view.Reveal(*world, target);
        return true;
    }

    inline void Header(const View& view, Scope scope, bool outside)
    {
        const Ui::ScopedFont mono(Ui::FontRole::MonoSmall);
        const float height = std::max(Ui::Px(22), ImGui::GetTextLineHeight() + Ui::Px(4));
        const float width = std::max(1.f, ImGui::GetContentRegionAvail().x);
        const auto origin = ImGui::GetCursorScreenPos();
        const float pad = Ui::Px(7);
        const float y = origin.y + (height - ImGui::GetFontSize()) * .5f;
        auto* dl = ImGui::GetWindowDrawList();
        dl->AddRectFilled(origin, {origin.x + width, origin.y + height}, Ui::Col(Ui::Role::SurfaceSunken));
        char count[88]{};
        if (view.filtered)
        {
            std::snprintf(count, sizeof(count), "%zu / %zu   %s", view.hits.size(), view.total,
                          scope == Scope::All ? "matches" : Title(scope));
        }
        else
        {
            std::snprintf(count, sizeof(count), ICON_FA_SITEMAP "  %zu %s", view.total,
                          view.total == 1 ? "entity" : "entities");
        }
        const char* right = outside ? "Selection filtered" : "Type    " ICON_FA_EYE;
        const float rightW = ImGui::CalcTextSize(right).x;
        if (width >= rightW + ImGui::CalcTextSize(count).x + pad * 3)
        {
            dl->AddText({origin.x + width - rightW - pad, y},
                        Ui::Col(outside ? Ui::Role::WarningText : Ui::Role::TextSecondary), right);
        }
        const auto shown = Ui::FitTextToWidth(count, width - pad * 2);
        dl->AddText({origin.x + pad, y}, Ui::Col(view.filtered ? Ui::Role::AccentText : Ui::Role::TextSecondary),
                    shown.c_str());
        ImGui::Dummy({width, height});
        if (view.filtered)
        {
            ImGui::SetItemTooltip("Up / Down cycle results in the search box. Enter selects a match.");
        }
    }

    /// The mouse-down ends any live Inspector gesture. Do not take the visibility snapshot until
    /// the same eye receives the release, after that panel has had a frame to settle its own undo.
    inline bool EyeButton(::EntityID& pressed, ::EntityID id, bool hovered)
    {
        if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        {
            pressed = id;
        }
        if (pressed != id)
        {
            return false;
        }
        // Keep ownership through a drag outside the eye so that gesture cannot reparent a row.
        if (!ImGui::IsMouseReleased(ImGuiMouseButton_Left))
        {
            return false;
        }
        pressed = entt::null;
        return hovered;
    }

    inline void OpenBranch(const View& view, ::EntityID id)
    {
        if (view.filtered)
        {
            // Searches show matching paths without changing manually collapsed branches.
            ImGui::SetNextItemStorageID(ImGui::GetID("##SearchExpansion"));
            ImGui::SetNextItemOpen(true);
        }
        else if (view.expand.contains(id))
        {
            ImGui::SetNextItemOpen(true);
        }
    }

    /// A pending field commit may restore the registry. Resolve the target again after the flush.
    template <typename Owner> bool ApplyIdentity(Owner* owner, ::World* world, ::EntityID expected, Action action)
    {
        if (!owner || !world || owner->GetWorld() != world || owner->GetSelectedEntity() != expected ||
            !world->GetRegistry().valid(expected))
        {
            return false;
        }
        if (action == Action::SelectParent)
        {
            return Select(owner, world, expected, Parent(*world, expected));
        }
        if (action == Action::ToggleEye)
        {
            return ToggleVisibility(owner, world, expected);
        }
        return false;
    }

    /// Semantic tile, title and count share a measured column. Keep the action outside its clip area.
    inline Action Identity(const ::World& world, ::EntityID id, std::size_t attached)
    {
        const auto kind = Kind(world, id);
        const auto visual = Style(kind);
        const auto eye = Visibility(world, id);
        const auto name = Label(world, id);
        const ImVec2 origin = ImGui::GetCursorScreenPos();
        const float width = std::max(1.f, ImGui::GetContentRegionAvail().x);
        const float pad = Ui::Px(9);
        const float icon = std::max(Ui::Px(24), ImGui::GetFrameHeight());
        const float tile = Ui::Px(34);
        const char* actionText = eye.visible ? kHide : kShow;
        const bool textButton = width >= ButtonWidth(actionText) + Ui::Em(12) + tile + 4 * pad;
        const float actionW = !eye.available ? 0.f : textButton ? ButtonWidth(actionText) : icon;
        const bool showTile = width >= tile + actionW + Ui::Em(7) + 4 * pad;
        const float textX = origin.x + pad + (showTile ? tile + pad : 0.f);
        const float actionX = origin.x + width - pad - actionW;
        const float textW = std::max(1.f, actionX - textX - (eye.available ? pad : 0.f));
        const auto lineHeight = [](Ui::FontRole role)
        {
            const Ui::ScopedFont font(role);
            return ImGui::GetTextLineHeight();
        };
        const float titleH = lineHeight(Ui::FontRole::H2);
        const float metaH = lineHeight(Ui::FontRole::MonoSmall);
        const float gap = Ui::Px(4);
        const float height = std::max({tile, icon, titleH + gap + metaH}) + pad * 2;
        const ImVec2 end(origin.x + width, origin.y + height);
        const float mid = origin.y + height * .5f;
        ImDrawList* draw = ImGui::GetWindowDrawList();
        draw->AddRectFilled(origin, end, Ui::Col(Ui::Role::SurfaceRaised), Ui::Px(5));
        draw->AddRect(origin, end, Ui::Col(Ui::Role::BorderSubtle), Ui::Px(5));
        draw->AddRectFilled(origin, {origin.x + Ui::Px(3), end.y}, Ui::Col(Ui::Role::AccentFill), Ui::Px(4),
                            ImDrawFlags_RoundCornersLeft);
        if (showTile)
        {
            const ImVec2 lo(origin.x + pad, mid - tile * .5f);
            draw->AddRectFilled(lo, {lo.x + tile, lo.y + tile}, Ui::Col(Ui::Role::SurfaceSunken), Ui::Px(4));
            const auto size = ImGui::CalcTextSize(visual.icon);
            draw->AddText({lo.x + (tile - size.x) * .5f, mid - size.y * .5f}, Ui::Col(visual.ink), visual.icon);
        }
        const float titleY = mid - (titleH + gap + metaH) * .5f;
        ImGui::SetCursorScreenPos({textX, titleY});
        {
            const Ui::ScopedFont title(Ui::FontRole::H2);
            Ui::TruncatedText(name, textW, Ui::Role::TextPrimary);
        }
        ImGui::SetCursorScreenPos({textX, titleY + titleH + gap});
        {
            const Ui::ScopedFont mono(Ui::FontRole::MonoSmall);
            char detail[96]{};
            std::snprintf(detail, sizeof(detail), "%s #%u   /   %zu %s", Title(kind), static_cast<uint32_t>(id),
                          attached, attached == 1 ? "component" : "components");
            char compact[64]{};
            std::snprintf(compact, sizeof(compact), "%s #%u", Title(kind), static_cast<uint32_t>(id));
            const bool full = ImGui::CalcTextSize(detail).x <= textW;
            Ui::TruncatedText(full ? detail : compact, textW, Ui::Role::TextSecondary, full ? nullptr : detail);
        }

        Action action = Action::NoAction;
        if (eye.available)
        {
            ImGui::SetCursorScreenPos({actionX, mid - icon * .5f});
            if (textButton)
            {
                if (Ui::SecondaryButton(actionText))
                {
                    action = Action::ToggleEye;
                }
                ImGui::SetItemTooltip("%s", eye.visible ? "Hide entity" : "Show entity");
            }
            else if (Ui::IconButton("Visibility", eye.visible ? ICON_FA_EYE : ICON_FA_EYE_SLASH,
                                    eye.visible ? "Hide entity" : "Show entity", !eye.visible))
            {
                action = Action::ToggleEye;
            }
        }
        ImGui::SetCursorScreenPos(origin);
        ImGui::Dummy({width, height});

        const auto parent = Parent(world, id);
        if (parent != entt::null)
        {
            const char* parentText = ICON_FA_LEVEL_UP_ALT " Parent###Parent";
            if (width >= ButtonWidth(parentText) + Ui::Em(5))
            {
                if (Ui::SecondaryButton(parentText))
                {
                    action = Action::SelectParent;
                }
                ImGui::SetItemTooltip("Select parent");
            }
            else if (Ui::IconButton("Parent", ICON_FA_LEVEL_UP_ALT, "Select parent"))
            {
                action = Action::SelectParent;
            }
            ImGui::SameLine();
            ImGui::AlignTextToFramePadding();
            Ui::TruncatedText(Label(world, parent), 0.f, Ui::Role::TextSecondary);
        }
        return action;
    }
} // namespace SparkEditor::Outliner
