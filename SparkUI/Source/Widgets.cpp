/**
 * @file Widgets.cpp
 * @brief Spark UI widget kit implementation.
 */

#include "SparkUI/Widgets.h"

#include "RuntimeState.h"
#include "SparkUI/Brand.h"
#include "SparkUI/Color.h"
#include "SparkUI/Fonts.h"
#include "SparkUI/Glyphs.h"
#include "SparkUI/Runtime.h"
#include "SparkUI/Style.h"
#include "SparkUI/TokenAudit.h"

#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <cstdarg>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <ranges>
#include <string>
#include <string_view>

#include <imgui_internal.h>

namespace Spark::Ui
{
    namespace
    {
        constexpr std::size_t kFormatBufferSize = 1024;
        constexpr float kPropertyGridStackEm = 14.5f;

        struct FormatBuffer
        {
            char text[kFormatBufferSize] = {};
        };

        FormatBuffer FormatV(const char* fmt, va_list args)
        {
            FormatBuffer buffer;
            if (fmt != nullptr)
            {
                std::vsnprintf(buffer.text, sizeof(buffer.text), fmt, args);
            }
            return buffer;
        }

        /// "icon  label" (or the label alone) into @p out.
        void JoinIconLabel(char* out, std::size_t size, const char* icon, const char* label)
        {
            if (icon != nullptr && icon[0] != '\0')
            {
                std::snprintf(out, size, "%s  %s", icon, label != nullptr ? label : "");
            }
            else
            {
                std::snprintf(out, size, "%s", label != nullptr ? label : "");
            }
        }

        void ItemTooltip(const char* text)
        {
            if (text != nullptr && text[0] != '\0' && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled) &&
                ImGui::BeginTooltip())
            {
                ImGui::PushTextWrapPos(Em(30.0f));
                ImGui::TextUnformatted(text);
                ImGui::PopTextWrapPos();
                ImGui::EndTooltip();
            }
        }

        /// Per-context focus ring state: ImGui's nav cursor colour while it is hidden for a frame.
        struct FocusRingState
        {
            ImVec4 hiddenColour{};
            bool hiding = false;
        };

        ImGuiID FocusRingOwnerId()
        {
            return ImHashStr("SparkUi.FocusRing");
        }

        void DestroyFocusRingState(ImGuiContext*, ImGuiContextHook* hook)
        {
            // Adopt the state InstallFocusRing released to the context so it is freed exactly once.
            std::unique_ptr<FocusRingState> owned(static_cast<FocusRingState*>(hook->UserData));
            hook->UserData = nullptr;
        }

        /// NewFramePost: make ImGui's own 2 px cursor transparent for this frame.
        void HideNativeNavCursor(ImGuiContext* ctx, ImGuiContextHook* hook)
        {
            auto* state = static_cast<FocusRingState*>(hook->UserData);
            if (state == nullptr)
            {
                return;
            }
            ImVec4& colour = ctx->Style.Colors[ImGuiCol_NavCursor];
            state->hiding = colour.w > 0.0f;
            if (state->hiding)
            {
                state->hiddenColour = colour;
                colour.w = 0.0f;
            }
        }

        /// EndFramePre: restore the cursor colour and draw the token-width ring around the nav item.
        void DrawTokenFocusRing(ImGuiContext* ctx, ImGuiContextHook* hook)
        {
            auto* state = static_cast<FocusRingState*>(hook->UserData);
            if (state == nullptr || !state->hiding)
            {
                return;
            }
            ImVec4& colour = ctx->Style.Colors[ImGuiCol_NavCursor];
            if (colour.w == 0.0f)
            {
                // Still the transparent value set at NewFrame; a theme applied mid-frame wins.
                colour = state->hiddenColour;
            }
            state->hiding = false;

            ImGuiContext& g = *ctx;
            ImGuiWindow* window = g.NavWindow;
            if (!g.NavCursorVisible || g.NavId == 0 || !g.NavIdIsAlive || window == nullptr || !window->Active ||
                window->Hidden || window->SkipRefresh || window->DC.NavHideHighlightOneFrame ||
                (g.NavIdItemFlags & ImGuiItemFlags_NoNav) != 0)
            {
                return;
            }
            const ImGuiNavLayer layer = g.NavLayer;
            ImRect item = ImGui::WindowRectRelToAbs(window, window->NavRectRel[layer]);
            item.ClipWith(layer == ImGuiNavLayer_Main ? window->InnerClipRect : window->Rect());
            if (item.GetWidth() <= 0.0f || item.GetHeight() <= 0.0f)
            {
                return;
            }
            const float thickness = std::max(1.0f, Px(ActiveTokens().metrics.focusRing));
            const float offset = Px(1.0f) + thickness * 0.5f;
            const ImVec2 min(item.Min.x - offset, item.Min.y - offset);
            const ImVec2 max(item.Max.x + offset, item.Max.y + offset);
            // Like ImGui's own cursor, the ring may extend past the window clip rectangle.
            ImDrawList* drawList = window->DrawList;
            drawList->PushClipRect(ImVec2(min.x - thickness, min.y - thickness),
                                   ImVec2(max.x + thickness, max.y + thickness), false);
            drawList->AddRect(min, max, ImGui::GetColorU32(colour), Px(ActiveTokens().metrics.rFrame) + offset, 0,
                              thickness);
            drawList->PopClipRect();
        }

        float CurrentFontWidth(std::string_view text)
        {
            return text.empty() ? 0.0f : ImGui::CalcTextSize(text.data(), text.data() + text.size()).x;
        }

        // The same four marks are used at body and small text sizes. Use the audited foreground
        // colour on a reserved strip beside the label so the pattern cannot obscure the text.
        void DrawStatusPattern(Status s, ImVec2 origin, float side)
        {
            ImDrawList* draw = ImGui::GetWindowDrawList();
            const ImU32 ink = Col(StatusTextRole(s));
            const float stroke = std::max(Px(1.0f), side * 0.12f);
            const auto point = [=](float x, float y) { return ImVec2(origin.x + x * side, origin.y + y * side); };
            switch (s)
            {
            case Status::Info:
                for (int i = 0; i < 3; ++i)
                {
                    draw->AddCircleFilled(point(0.2f + static_cast<float>(i) * 0.3f, 0.5f), stroke, ink);
                }
                break;
            case Status::Success:
                draw->AddLine(point(0.1f, 0.35f), point(0.9f, 0.35f), ink, stroke);
                draw->AddLine(point(0.1f, 0.65f), point(0.9f, 0.65f), ink, stroke);
                break;
            case Status::Warning:
                draw->AddLine(point(0.1f, 0.85f), point(0.5f, 0.15f), ink, stroke);
                draw->AddLine(point(0.5f, 0.85f), point(0.9f, 0.15f), ink, stroke);
                break;
            case Status::Error:
                draw->AddLine(point(0.15f, 0.15f), point(0.85f, 0.85f), ink, stroke);
                draw->AddLine(point(0.15f, 0.85f), point(0.85f, 0.15f), ink, stroke);
                break;
            case Status::Neutral:
                break;
            }
        }

        /// Rounded pill at the cursor, reserved as one item.
        void Pill(Status s, const char* label, bool chip)
        {
            const Role ink = StatusTextRole(s);
            const Role fill = StatusFillRole(s);
            const Role border = chip ? ink : Role::BorderSubtle;
            const ImVec2 padding(Px(6.0f), Px(2.0f));
            const char* text = label != nullptr ? label : "";
            const bool showLabel = s != Status::Neutral && StatusLabels();
            const bool showPattern = s != Status::Neutral && StatusPatterns();
            char prefix[64];
            std::snprintf(prefix, sizeof(prefix), "%s%s%s%s", chip ? StatusGlyph(s) : "", chip ? "  " : "",
                          showLabel ? StatusWord(s) : "", showLabel ? "  " : "");
            const float prefixWidth = ImGui::CalcTextSize(prefix).x;
            const ImVec2 textSize = ImGui::CalcTextSize(text);
            const float patternWidth = showPattern ? textSize.y + Em(0.2f) : 0.0f;
            const ImVec2 size(textSize.x + prefixWidth + patternWidth + padding.x * 2.0f,
                              textSize.y + padding.y * 2.0f);
            const ImVec2 min = ImGui::GetCursorScreenPos();
            const ImVec2 max(min.x + size.x, min.y + size.y);
            ImDrawList* drawList = ImGui::GetWindowDrawList();
            const float radius = chip ? size.y * 0.5f : Px(3.0f);
            drawList->AddRectFilled(min, max, Col(fill), radius);
            drawList->AddRect(min, max, Col(border, 0.6f), radius, 0, std::max(1.0f, Px(1.0f)));
            ImVec2 cursor(min.x + padding.x, min.y + padding.y);
            if (showPattern)
            {
                DrawStatusPattern(s, cursor, textSize.y);
                cursor.x += patternWidth;
            }
            if (prefixWidth > 0.0f)
            {
                drawList->AddText(cursor, Col(ink), prefix);
                cursor.x += prefixWidth;
            }
            drawList->AddText(cursor, Col(ink), text);
            ImGui::Dummy(size);
        }
    } // namespace

    // --- scoped helpers ----------------------------------------------------------------------

    ScopedRoleColor::ScopedRoleColor(ImGuiCol idx, Role r, float alphaMul)
    {
        ImGui::PushStyleColor(idx, ColV(r, alphaMul));
    }

    ScopedRoleColor::~ScopedRoleColor()
    {
        ImGui::PopStyleColor();
    }

    ScopedDisabled::ScopedDisabled(bool disabled, const char* reasonTooltip)
        : m_disabled(disabled), m_reason(reasonTooltip)
    {
        if (m_disabled)
        {
            ImGui::BeginDisabled(true);
        }
    }

    ScopedDisabled::~ScopedDisabled()
    {
        if (m_disabled)
        {
            ImGui::EndDisabled();
            ItemTooltip(m_reason);
        }
    }

    ScopedPrimaryButtonColors::ScopedPrimaryButtonColors()
    {
        ImGui::PushStyleColor(ImGuiCol_Button, ColV(Role::AccentFill));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ColV(Role::AccentFillHover));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ColV(Role::AccentFillActive));
        ImGui::PushStyleColor(ImGuiCol_Text, ColV(Role::TextOnAccent));
    }

    ScopedPrimaryButtonColors::~ScopedPrimaryButtonColors()
    {
        ImGui::PopStyleColor(4);
    }

    // --- text --------------------------------------------------------------------------------

    void TextRole(Role r, const char* fmt, ...)
    {
        va_list args;
        va_start(args, fmt);
        ImGui::PushStyleColor(ImGuiCol_Text, ColV(r));
        ImGui::TextV(fmt, args);
        ImGui::PopStyleColor();
        va_end(args);
    }

    void SecondaryText(const char* fmt, ...)
    {
        va_list args;
        va_start(args, fmt);
        ImGui::PushStyleColor(ImGuiCol_Text, ColV(Role::TextSecondary));
        ImGui::TextV(fmt, args);
        ImGui::PopStyleColor();
        va_end(args);
    }

    void MonoText(const char* fmt, ...)
    {
        va_list args;
        va_start(args, fmt);
        {
            ScopedFont mono(FontRole::Mono);
            ImGui::TextV(fmt, args);
        }
        va_end(args);
    }

    void StatusText(Status s, const char* fmt, ...)
    {
        va_list args;
        va_start(args, fmt);
        ImGui::PushStyleColor(ImGuiCol_Text, ColV(StatusTextRole(s)));
        if (s != Status::Neutral && StatusPatterns())
        {
            const float side = ImGui::GetTextLineHeight();
            DrawStatusPattern(s, ImGui::GetCursorScreenPos(), side);
            ImGui::Dummy(ImVec2(side, side));
            ImGui::SameLine(0.0f, Em(0.2f));
        }
        ImGui::TextUnformatted(StatusGlyph(s));
        ImGui::SameLine(0.0f, Em(0.4f));
        if (s != Status::Neutral && StatusLabels())
        {
            ImGui::TextUnformatted(StatusWord(s));
            ImGui::SameLine(0.0f, Em(0.4f));
        }
        ImGui::TextV(fmt, args);
        ImGui::PopStyleColor();
        va_end(args);
    }

    void KeyValue(const char* key, const char* fmt, ...)
    {
        va_list args;
        va_start(args, fmt);
        const FormatBuffer value = FormatV(fmt, args);
        va_end(args);
        ImGui::PushStyleColor(ImGuiCol_Text, ColV(Role::TextSecondary));
        ImGui::TextUnformatted(key != nullptr ? key : "");
        ImGui::PopStyleColor();
        ImGui::SameLine(0.0f, Em(0.6f));
        ScopedFont mono(FontRole::Mono);
        ImGui::TextUnformatted(value.text);
    }

    void HelpMarker(const char* text)
    {
        ImGui::PushStyleColor(ImGuiCol_Text, ColV(Role::TextSecondary));
        ImGui::TextUnformatted(Glyph::kCircleQuestion);
        ImGui::PopStyleColor();
        ItemTooltip(text);
    }

    void KeyHint(const char* keys)
    {
        ScopedFont smallFont(FontRole::Small);
        ImGui::PushStyleColor(ImGuiCol_Text, ColV(Role::TextSecondary));
        ImGui::TextUnformatted(keys != nullptr ? keys : "");
        ImGui::PopStyleColor();
    }

    // --- text fitting ------------------------------------------------------------------------

    std::string FitTextToWidth(std::string_view text, float maxWidth, EllipsisPosition where)
    {
        constexpr ImWchar kEllipsisCodePoint = 0x2026;
        ImFont* font = ImGui::GetFont();
        const std::string_view ellipsis =
            font != nullptr && font->IsGlyphInFont(kEllipsisCodePoint) ? "\xe2\x80\xa6" : "...";
        return FitTextToWidth(text, maxWidth, CurrentFontWidth, where, ellipsis);
    }

    bool TruncatedText(std::string_view text, float maxWidth, Role r, const char* tooltip, EllipsisPosition where)
    {
        const float width = maxWidth > 0.0f ? maxWidth : ImGui::GetContentRegionAvail().x;
        const std::string shown = FitTextToWidth(text, width, where);
        const bool shortened = shown != text;
        ImGui::PushStyleColor(ImGuiCol_Text, ColV(r));
        ImGui::TextUnformatted(shown.data(), shown.data() + shown.size());
        ImGui::PopStyleColor();
        if (tooltip != nullptr)
        {
            ItemTooltip(tooltip);
        }
        else if (shortened && !text.empty() && ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip) &&
                 ImGui::BeginTooltip())
        {
            ImGui::PushTextWrapPos(Em(30.0f));
            ImGui::TextUnformatted(text.data(), text.data() + text.size());
            ImGui::PopTextWrapPos();
            ImGui::EndTooltip();
        }
        return shortened;
    }

    // --- structure ---------------------------------------------------------------------------

    bool SectionHeader(const char* label, const char* icon, bool defaultOpen)
    {
        char text[256];
        if (icon != nullptr && icon[0] != '\0')
        {
            std::snprintf(text, sizeof(text), "%s  %s###%s", icon, label != nullptr ? label : "",
                          label != nullptr ? label : "");
        }
        else
        {
            std::snprintf(text, sizeof(text), "%s", label != nullptr ? label : "");
        }
        ScopedFont strong(FontRole::Strong);
        ImGui::PushStyleColor(ImGuiCol_Header, ColV(Role::SurfaceRaised));
        ImGui::PushStyleColor(ImGuiCol_HeaderHovered, ColV(Role::SurfaceHover));
        ImGui::PushStyleColor(ImGuiCol_HeaderActive, ColV(Role::SurfaceSelected));
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, Px2(8.0f, 5.0f));
        ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_SpanAvailWidth;
        if (defaultOpen)
        {
            flags |= ImGuiTreeNodeFlags_DefaultOpen;
        }
        const bool open = ImGui::CollapsingHeader(text, flags);
        const ImVec2 hMin = ImGui::GetItemRectMin();
        const ImVec2 hMax = ImGui::GetItemRectMax();
        ImGui::GetWindowDrawList()->AddLine(ImVec2(hMin.x, hMax.y - 1.0f), ImVec2(hMax.x, hMax.y - 1.0f),
                                            Col(Role::BorderSubtle, 0.85f));
        ImGui::PopStyleVar();
        ImGui::PopStyleColor(3);
        return open;
    }

    void SubHeader(const char* label)
    {
        ScopedFont strong(FontRole::Strong);
        ImGui::SeparatorText(label != nullptr ? label : "");
    }

    bool BeginPropertyGrid(const char* id, float labelFraction, float labelMinEm)
    {
        Detail::RuntimeState* state = Detail::CurrentState();
        if (state == nullptr)
        {
            return false;
        }
        const float available = ImGui::GetContentRegionAvail().x;
        if (available < Em(kPropertyGridStackEm))
        {
            ImGui::PushID(id);
            state->grids.push_back(Detail::PropertyGridFrame{true});
            return true;
        }
        if (!ImGui::BeginTable(id, 2,
                               ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_BordersInnerH |
                                   ImGuiTableFlags_NoSavedSettings))
        {
            return false;
        }
        const float labelWidth = std::max(available * std::clamp(labelFraction, 0.1f, 0.9f), Em(labelMinEm));
        ImGui::TableSetupColumn("label", ImGuiTableColumnFlags_WidthFixed, labelWidth);
        ImGui::TableSetupColumn("value", ImGuiTableColumnFlags_WidthStretch);
        state->grids.push_back(Detail::PropertyGridFrame{false});
        return true;
    }

    void PropertyLabel(const char* label, const char* tooltip)
    {
        Detail::RuntimeState* state = Detail::CurrentState();
        const bool stacked = state == nullptr || state->grids.empty() || state->grids.back().stacked;
        if (!stacked)
        {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::AlignTextToFramePadding();
        }
        ImGui::PushStyleColor(ImGuiCol_Text, ColV(Role::TextSecondary));
        ImGui::TextUnformatted(label != nullptr ? label : "");
        ImGui::PopStyleColor();
        ItemTooltip(tooltip);
        if (!stacked)
        {
            ImGui::TableSetColumnIndex(1);
        }
        ImGui::SetNextItemWidth(-FLT_MIN);
    }

    void EndPropertyGrid()
    {
        Detail::RuntimeState* state = Detail::CurrentState();
        if (state == nullptr || state->grids.empty())
        {
            return;
        }
        const bool stacked = state->grids.back().stacked;
        state->grids.pop_back();
        if (stacked)
        {
            ImGui::PopID();
        }
        else
        {
            ImGui::EndTable();
        }
    }

    bool BeginDataTable(const char* id, int columns, ImGuiTableFlags extra)
    {
        return ImGui::BeginTable(id, columns,
                                 ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_Resizable |
                                     ImGuiTableFlags_ScrollY | extra);
    }

    void TableNumber(const char* fmt, ...)
    {
        va_list args;
        va_start(args, fmt);
        const FormatBuffer value = FormatV(fmt, args);
        va_end(args);
        ScopedFont mono(FontRole::Mono);
        const float width = ImGui::CalcTextSize(value.text).x;
        const float available = ImGui::GetContentRegionAvail().x;
        if (available > width)
        {
            ImGui::SetCursorPosX(ImGui::GetCursorPosX() + available - width);
        }
        ImGui::TextUnformatted(value.text);
    }

    void VerticalSeparator()
    {
        ImGui::SeparatorEx(ImGuiSeparatorFlags_Vertical);
    }

    // --- panel toolbar -----------------------------------------------------------------------

    bool BeginPanelToolbar(const char* id)
    {
        const float height = ImGui::GetFrameHeight() + Px(4.0f) * 2.0f;
        ImGui::PushStyleColor(ImGuiCol_ChildBg, ColV(Role::SurfaceSunken));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, Px2(6.0f, 4.0f));
        const bool visible = ImGui::BeginChild(id, ImVec2(0.0f, height), ImGuiChildFlags_AlwaysUseWindowPadding,
                                               ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        ImGui::PopStyleVar();
        ImGui::PopStyleColor();
        if (!visible)
        {
            ImGui::EndChild();
        }
        return visible;
    }

    void EndPanelToolbar()
    {
        const ImVec2 winPos = ImGui::GetWindowPos();
        const ImVec2 winSize = ImGui::GetWindowSize();
        ImGui::GetWindowDrawList()->AddLine(ImVec2(winPos.x, winPos.y + winSize.y - 1.0f),
                                            ImVec2(winPos.x + winSize.x, winPos.y + winSize.y - 1.0f),
                                            Col(Role::BorderSubtle, 0.9f));
        ImGui::EndChild();
    }

    bool SearchField(const char* id, char* buf, std::size_t bufSize, const char* hint)
    {
        char hintText[160];
        JoinIconLabel(hintText, sizeof(hintText), Glyph::kMagnifyingGlass, hint);
        ImGui::PushID(id);
        ImGui::SetNextItemWidth(-FLT_MIN);
        const bool changed = ImGui::InputTextWithHint("##search", hintText, buf, bufSize);
        ImGui::PopID();
        return changed;
    }

    bool SearchField(const char* id, ImGuiTextFilter& filter, const char* hint)
    {
        if (SearchField(id, filter.InputBuf, sizeof(filter.InputBuf), hint))
        {
            filter.Build();
            return true;
        }
        return false;
    }

    bool ClearableSearchField(const char* id, char* buf, std::size_t bufSize, const char* hint)
    {
        return ClearableSearchField(id, buf, bufSize, hint, nullptr);
    }

    bool ClearableSearchField(const char* id, char* buf, std::size_t bufSize, const char* hint,
                              SearchFieldNavigation* navigation)
    {
        if (navigation)
        {
            *navigation = {};
        }
        if (buf == nullptr || bufSize == 0)
        {
            return false;
        }
        ImGui::PushID(id);
        const float side = std::max(Px(24.0f), ImGui::GetFrameHeight());
        const float gap = ImGui::GetStyle().ItemInnerSpacing.x;
        const bool showClear = buf[0] != '\0' && ImGui::GetContentRegionAvail().x > side + gap + Em(2.0f);
        char hintText[160];
        JoinIconLabel(hintText, sizeof(hintText), Glyph::kMagnifyingGlass, hint);
        ImGui::SetNextItemWidth(showClear ? -(side + gap) : -FLT_MIN);
        ImGuiInputTextFlags flags = ImGuiInputTextFlags_EscapeClearsAll;
        ImGuiInputTextCallback callback = nullptr;
        if (navigation)
        {
            // CallbackHistory makes a single-line editor own both arrow keys during native navigation.
            flags |= ImGuiInputTextFlags_CallbackHistory | ImGuiInputTextFlags_EnterReturnsTrue;
            callback = [](ImGuiInputTextCallbackData* data)
            {
                if (data->EventFlag == ImGuiInputTextFlags_CallbackHistory)
                {
                    static_cast<SearchFieldNavigation*>(data->UserData)->history = data->EventKey;
                }
                return 0;
            };
        }
        const bool result = ImGui::InputTextWithHint("##search", hintText, buf, bufSize, flags, callback, navigation);
        bool changed = result;
        if (navigation)
        {
            // Enter can deactivate the input in this frame. Sample the editor before drawing the clear button.
            navigation->active = ImGui::IsItemActive();
            navigation->submitted = result;
            changed = ImGui::IsItemEdited();
        }
        if (showClear)
        {
            ImGui::SameLine(0.0f, gap);
            if (IconButton("##clear", Glyph::kXmark, "Clear filter (Esc)"))
            {
                if (navigation)
                {
                    *navigation = {};
                    navigation->cleared = true;
                }
                buf[0] = '\0';
                changed = true;
            }
        }
        ImGui::PopID();
        return changed;
    }

    bool IconButton(const char* id, const char* icon, const char* tooltip, bool selected, bool enabled)
    {
        const float side = std::max(Px(24.0f), ImGui::GetFrameHeight());
        ImGui::PushID(id);
        if (!enabled)
        {
            ImGui::BeginDisabled(true);
        }
        if (selected)
        {
            ImGui::PushStyleColor(ImGuiCol_Button, ColV(Role::SurfaceSelected));
            ImGui::PushStyleColor(ImGuiCol_Text, ColV(Role::AccentText));
        }
        const bool clicked = ImGui::Button(icon != nullptr ? icon : "", ImVec2(side, side));
        if (selected)
        {
            ImGui::PopStyleColor(2);
        }
        if (!enabled)
        {
            ImGui::EndDisabled();
        }
        ItemTooltip(tooltip);
        ImGui::PopID();
        return clicked && enabled;
    }

    bool SegmentedControl(const char* id, const char* const* labels, int count, int* current)
    {
        if (labels == nullptr || current == nullptr || count <= 0)
        {
            return false;
        }
        bool changed = false;
        ImGui::PushID(id);
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0.0f, ImGui::GetStyle().ItemSpacing.y));
        for (int i = 0; i < count; ++i)
        {
            if (i > 0)
            {
                ImGui::SameLine();
            }
            const bool selected = *current == i;
            if (selected)
            {
                ImGui::PushStyleColor(ImGuiCol_Button, ColV(Role::SurfaceSelected));
                ImGui::PushStyleColor(ImGuiCol_Text, ColV(Role::TextPrimary));
            }
            ImGui::PushID(i);
            if (ImGui::Button(labels[i] != nullptr ? labels[i] : "") && !selected)
            {
                *current = i;
                changed = true;
            }
            ImGui::PopID();
            if (selected)
            {
                ImGui::PopStyleColor(2);
            }
        }
        ImGui::PopStyleVar();
        ImGui::PopID();
        return changed;
    }

    bool DrawQuickChips(std::span<QuickFilterChip> chips, bool exclusive)
    {
        const auto& style = ImGui::GetStyle();
        ChipFlow flow{ImGui::GetContentRegionAvail().x, style.ItemSpacing.x};
        const float padding = 2.0f * style.FramePadding.x;
        std::optional<std::size_t> clicked;
        for (std::size_t i = 0; i < chips.size(); ++i)
        {
            const auto& chip = chips[i];
            if (chip.label.empty() || !(flow.width > padding))
            {
                continue;
            }
            // A visible mark also conveys selection when the accent cannot be distinguished.
            // Reserve the mark on inactive buttons too, so clicking does not reflow the row.
            const float mark = ImGui::CalcTextSize("+ ").x;
            const std::string shown = FitTextToWidth(chip.label, flow.width - padding - mark);
            if (shown.empty())
            {
                continue;
            }
            const float width = std::ceil(ImGui::CalcTextSize(shown.c_str()).x + padding + mark);
            const auto x = flow.Place(width);
            if (!x)
            {
                continue;
            }
            if (*x > 0)
            {
                ImGui::SameLine();
            }
            ImGui::PushID(static_cast<int>(i));
            const std::string label = (chip.active ? "+ " + shown : shown) + "###QuickChip";
            const ImVec2 size(width, 0);
            if (chip.active ? PrimaryButton(label.c_str(), size) : SecondaryButton(label.c_str(), size))
            {
                clicked = i;
            }
            if (shown != chip.label && ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))
            {
                ImGui::SetTooltip("%s", std::string(chip.label).c_str());
            }
            ImGui::PopID();
        }
        return clicked && ToggleChip(chips, *clicked, exclusive);
    }

    void ToolbarSeparator()
    {
        ImGui::SameLine();
        VerticalSeparator();
        ImGui::SameLine();
    }

    bool SliderWithValue(const char* id, float* value, float minValue, float maxValue, const char* valueFormat,
                         float sliderWidth, const char* tooltip)
    {
        if (value == nullptr || valueFormat == nullptr)
        {
            return false;
        }
        ImGui::PushID(id);
        const float frameHeight = ImGui::GetFrameHeight();
        ImGui::SetNextItemWidth(sliderWidth > 0.0f ? sliderWidth : Em(6.0f));
        // An empty display format keeps the track free of text. ImGui then skips its own rounding
        // and Ctrl+Click text entry (which would parse that format), so the value is snapped to the
        // number the label prints below.
        const bool changed = ImGui::SliderFloat("##track", value, minValue, maxValue, "",
                                                ImGuiSliderFlags_NoInput | ImGuiSliderFlags_AlwaysClamp);
        bool hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip);

        char label[64] = {};
        std::snprintf(label, sizeof(label), valueFormat, static_cast<double>(*value));
        if (changed)
        {
            char* end = nullptr;
            const float snapped = std::strtof(label, &end);
            if (end != label && std::isfinite(snapped))
            {
                *value = std::clamp(snapped, std::min(minValue, maxValue), std::max(minValue, maxValue));
                std::snprintf(label, sizeof(label), valueFormat, static_cast<double>(*value));
            }
        }

        ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
        {
            ScopedFont mono(FontRole::Mono);
            // Reserve the widest label of the range so neighbours do not shift while dragging; the
            // number is right-aligned in that slot so its digits stay put.
            char bound[64] = {};
            std::snprintf(bound, sizeof(bound), valueFormat, static_cast<double>(minValue));
            float slotWidth = ImGui::CalcTextSize(bound).x;
            std::snprintf(bound, sizeof(bound), valueFormat, static_cast<double>(maxValue));
            slotWidth = std::max(slotWidth, ImGui::CalcTextSize(bound).x);
            const float labelWidth = ImGui::CalcTextSize(label).x;
            slotWidth = std::max(slotWidth, labelWidth);

            const ImVec2 slot = ImGui::GetCursorScreenPos();
            ImGui::Dummy(ImVec2(slotWidth, frameHeight));
            hovered = hovered || ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip);
            const ImVec2 textPos(slot.x + slotWidth - labelWidth, slot.y + (frameHeight - ImGui::GetFontSize()) * 0.5f);
            ImGui::GetWindowDrawList()->AddText(textPos, Col(Role::TextPrimary), label);
        }
        if (hovered && tooltip != nullptr && tooltip[0] != '\0')
        {
            ImGui::SetTooltip("%s", tooltip);
        }
        ImGui::PopID();
        return changed;
    }

    // --- buttons -----------------------------------------------------------------------------

    bool PrimaryButton(const char* label, ImVec2 size)
    {
        ScopedPrimaryButtonColors colours;
        return ImGui::Button(label, size);
    }

    bool SecondaryButton(const char* label, ImVec2 size)
    {
        return ImGui::Button(label, size);
    }

    bool DangerButton(const char* label, ImVec2 size)
    {
        // Hover and press tint the opaque ErrorFill instead of laying a translucent colour over
        // whatever surface is behind the button, so the audited label contrast holds everywhere.
        const Tokens& tokens = ActiveTokens();
        const float alpha = ImGui::GetStyle().Alpha;
        ImVec4 hovered = ToImVec4(DangerTintFill(tokens, kDangerHoverTint));
        ImVec4 pressed = ToImVec4(DangerTintFill(tokens, kDangerPressTint));
        hovered.w *= alpha;
        pressed.w *= alpha;
        ImGui::PushStyleColor(ImGuiCol_Button, ColV(Role::ErrorFill));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, hovered);
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, pressed);
        ImGui::PushStyleColor(ImGuiCol_Text, ColV(Role::ErrorText));
        const bool clicked = ImGui::Button(label, size);
        ImGui::PopStyleColor(4);
        return clicked;
    }

    // --- feedback ----------------------------------------------------------------------------

    void StatusChip(Status s, const char* label, const char* tooltip)
    {
        Pill(s, label, true);
        ItemTooltip(tooltip);
    }

    void Badge(const char* label, Status s)
    {
        ScopedFont smallFont(FontRole::Small);
        Pill(s, label, false);
    }

    bool DrawHudPill(ImDrawList* drawList, OverlayRect& row, std::string_view label, bool highlighted)
    {
        if (!drawList || !row.Valid() || label.empty())
        {
            return false;
        }
        const char* end = label.data() + label.size();
        const ImVec2 size = ImGui::CalcTextSize(label.data(), end);
        const ImVec2 pad = Px2(8.0f, 4.0f);
        const auto pill = FitHudPill(row, size.x, size.y, pad.x, pad.y);
        if (!pill)
        {
            return false;
        }
        const ImVec2 min(row.x, row.y);
        const ImVec2 max(row.x + pill->width, row.y + pill->height);
        const float rounding = pill->height * 0.5f;
        drawList->AddRectFilled(min, max, Col(highlighted ? Role::SurfaceSelected : Role::SurfaceOverlay), rounding);
        drawList->AddRect(min, max, Col(highlighted ? Role::AccentFill : Role::BorderSubtle), rounding);
        drawList->AddText(ImVec2(row.x + pad.x, row.y + pad.y), Col(Role::TextPrimary), label.data(), end);
        const float advance = std::min(row.width, pill->width + Px(5.0f));
        row.x += advance;
        row.width -= advance;
        return true;
    }

    std::optional<AxisTip> DrawAxisTriad(ImDrawList* drawList, OverlayRect bounds, const ViewAxes& axes,
                                         bool interactive)
    {
        if (!drawList || !bounds.Valid())
        {
            return std::nullopt;
        }
        const ScopedFont font(FontRole::MonoSmall);
        const float cap = std::max(Px(8.0f), Em(0.65f));
        const auto tips = ProjectAxisTriad(axes, bounds, cap + Px(3.0f));
        if (!tips)
        {
            return std::nullopt;
        }
        const ImVec2 center(bounds.x + bounds.width * 0.5f, bounds.y + bounds.height * 0.5f);
        const float radius = std::min(bounds.width, bounds.height) * 0.5f;
        drawList->AddCircleFilled(center, radius, Col(Role::SurfaceOverlay));
        drawList->AddCircle(center, radius, Col(Role::BorderSubtle));
        const ImVec2 mouse = ImGui::GetIO().MousePos;
        const auto capRadius = [cap](const AxisTip& tip) { return tip.positive ? cap : cap * 0.56f; };
        const AxisTip* hovered = nullptr;
        // Hit-test front to back, draw back to front. A head-on pair must not issue two commands.
        if (interactive)
        {
            for (const auto& tip : std::views::reverse(*tips))
            {
                if (std::hypot(mouse.x - tip.x, mouse.y - tip.y) <= capRadius(tip))
                {
                    hovered = &tip;
                    break;
                }
            }
        }
        constexpr Role roles[] = {Role::AxisX, Role::AxisY, Role::AxisZ};
        constexpr const char* labels[] = {"X", "Y", "Z"};
        for (const AxisTip& tip : *tips)
        {
            const ImVec2 p(tip.x, tip.y);
            const ImU32 ink = Col(roles[tip.axis], tip.depth > 0.25f ? 0.65f : 1.0f);
            drawList->AddLine(center, p, ink, tip.positive ? Px(2.0f) : Px(1.0f));
        }
        for (const AxisTip& tip : *tips)
        {
            const ImVec2 p(tip.x, tip.y);
            const float r = capRadius(tip);
            drawList->AddCircleFilled(p, r, Col(Role::SurfaceRaised));
            drawList->AddCircle(p, r, Col(roles[tip.axis]), 0, Px(1.5f));
            if (tip.positive)
            {
                const char* label = labels[tip.axis];
                const ImVec2 size = ImGui::CalcTextSize(label);
                drawList->AddText(ImVec2(p.x - size.x * 0.5f, p.y - size.y * 0.5f), Col(Role::TextPrimary), label);
            }
            if (&tip == hovered)
            {
                drawList->AddCircle(p, r + Px(2.0f), Col(Role::BorderFocus));
                ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                ImGui::SetTooltip("View from %s%s", tip.positive ? "+" : "-", labels[tip.axis]);
            }
        }
        if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        {
            return *hovered;
        }
        return std::nullopt;
    }

    bool Banner(Status s, const char* message, bool dismissible)
    {
        const ImGuiStyle& style = ImGui::GetStyle();
        const ImVec2 padding(Px(10.0f), Px(8.0f));
        const float width = ImGui::GetContentRegionAvail().x;
        char lead[96];
        std::snprintf(lead, sizeof(lead), "%s  %s", StatusGlyph(s), StatusWord(s));
        const float leadWidth = ImGui::CalcTextSize(lead).x + Em(0.6f);
        const float closeWidth = dismissible ? ImGui::GetFrameHeight() + style.ItemInnerSpacing.x : 0.0f;
        const float wrapWidth = std::max(Em(4.0f), width - padding.x * 2.0f - leadWidth - closeWidth);
        const ImVec2 messageSize = ImGui::CalcTextSize(message != nullptr ? message : "", nullptr, false, wrapWidth);
        const float height = std::max(messageSize.y, ImGui::GetFrameHeight()) + padding.y * 2.0f;

        const ImVec2 min = ImGui::GetCursorScreenPos();
        const ImVec2 max(min.x + width, min.y + height);
        ImDrawList* drawList = ImGui::GetWindowDrawList();
        const float rounding = Px(ActiveTokens().metrics.rFrame);
        drawList->AddRectFilled(min, max, Col(StatusFillRole(s)), rounding);
        drawList->AddRectFilled(min, ImVec2(min.x + Px(3.0f), max.y), Col(StatusTextRole(s)), rounding,
                                ImDrawFlags_RoundCornersLeft);

        const float textY =
            min.y + padding.y + (std::max(messageSize.y, ImGui::GetFrameHeight()) - messageSize.y) * 0.5f;
        drawList->AddText(ImVec2(min.x + padding.x, textY), Col(StatusTextRole(s)), lead);
        drawList->AddText(ImGui::GetFont(), ImGui::GetFontSize(), ImVec2(min.x + padding.x + leadWidth, textY),
                          Col(Role::TextPrimary), message != nullptr ? message : "", nullptr, wrapWidth);

        bool dismissed = false;
        if (dismissible)
        {
            const float side = ImGui::GetFrameHeight();
            ImGui::SetCursorScreenPos(ImVec2(max.x - padding.x - side, min.y + (height - side) * 0.5f));
            ImGui::PushID(message != nullptr ? message : "banner");
            dismissed = IconButton("dismiss", Glyph::kXmark, "Dismiss");
            ImGui::PopID();
        }
        ImGui::SetCursorScreenPos(min);
        ImGui::Dummy(ImVec2(width, height));
        return dismissed;
    }

    bool EmptyState(const char* icon, const char* title, const char* hint, const char* actionLabel)
    {
        const float width = ImGui::GetContentRegionAvail().x;
        const float availHeight = ImGui::GetContentRegionAvail().y;
        const bool compact = availHeight > 0.0f && availHeight < Em(10.5f);
        const auto centered = [&](float itemWidth)
        {
            if (width > itemWidth)
            {
                ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (width - itemWidth) * 0.5f);
            }
        };
        ImGui::Dummy(ImVec2(0.0f, compact ? Em(0.45f) : Em(1.5f)));
        if (icon != nullptr && icon[0] != '\0')
        {
            ScopedFont large(FontRole::H1, FontSize(FontRole::H1) * (compact ? 1.15f : 1.6f));
            centered(ImGui::CalcTextSize(icon).x);
            ImGui::PushStyleColor(ImGuiCol_Text, ColV(Role::TextSecondary));
            ImGui::TextUnformatted(icon);
            ImGui::PopStyleColor();
        }
        if (title != nullptr)
        {
            ScopedFont strong(FontRole::Strong);
            centered(ImGui::CalcTextSize(title).x);
            ImGui::TextUnformatted(title);
        }
        if (hint != nullptr)
        {
            const float wrap = std::min(width, Em(compact ? 36.0f : 28.0f));
            const ImVec2 hintSize = ImGui::CalcTextSize(hint, nullptr, false, wrap);
            centered(hintSize.x);
            ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + wrap);
            ImGui::PushStyleColor(ImGuiCol_Text, ColV(Role::TextSecondary));
            ImGui::TextUnformatted(hint);
            ImGui::PopStyleColor();
            ImGui::PopTextWrapPos();
        }
        bool clicked = false;
        if (actionLabel != nullptr)
        {
            ImGui::Dummy(ImVec2(0.0f, Em(compact ? 0.25f : 0.5f)));
            const ImGuiStyle& style = ImGui::GetStyle();
            centered(ImGui::CalcTextSize(actionLabel, nullptr, true).x + style.FramePadding.x * 2.0f);
            clicked = PrimaryButton(actionLabel);
        }
        return clicked;
    }

    void UnavailableFeature(const char* feature, const char* reason)
    {
        ImGui::PushStyleColor(ImGuiCol_Text, ColV(Role::TextSecondary));
        ImGui::TextUnformatted(Glyph::kLock);
        ImGui::PopStyleColor();
        ImGui::SameLine(0.0f, Em(0.5f));
        {
            ScopedFont strong(FontRole::Strong);
            ImGui::Text("%s is unavailable", feature != nullptr ? feature : "This feature");
        }
        if (reason != nullptr)
        {
            ImGui::PushTextWrapPos(0.0f);
            SecondaryText("%s", reason);
            ImGui::PopTextWrapPos();
        }
    }

    void ProgressIndeterminate(const char* id, ImVec2 size)
    {
        ImGui::PushID(id);
        const float width = size.x > 0.0f ? size.x : ImGui::GetContentRegionAvail().x;
        const float height = size.y > 0.0f ? size.y : Px(4.0f);
        const ImVec2 min = ImGui::GetCursorScreenPos();
        const ImVec2 max(min.x + width, min.y + height);
        ImDrawList* drawList = ImGui::GetWindowDrawList();
        const float rounding = height * 0.5f;
        drawList->AddRectFilled(min, max, Col(Role::SurfaceSunken), rounding);
        if (ReduceMotion())
        {
            // Static stripes: conveys "working" without movement.
            const float stripe = std::max(Px(6.0f), height * 2.0f);
            drawList->PushClipRect(min, max, true);
            for (float x = min.x - height; x < max.x; x += stripe * 2.0f)
            {
                drawList->AddQuadFilled(ImVec2(x, max.y), ImVec2(x + height, min.y), ImVec2(x + height + stripe, min.y),
                                        ImVec2(x + stripe, max.y), Col(Role::AccentFill, 0.55f));
            }
            drawList->PopClipRect();
        }
        else
        {
            const float segment = width * 0.3f;
            const float period = 1.4f;
            const float phase = std::fmod(static_cast<float>(ImGui::GetTime()), period) / period;
            const float start = min.x - segment + (width + segment) * phase;
            drawList->PushClipRect(min, max, true);
            drawList->AddRectFilled(ImVec2(start, min.y), ImVec2(start + segment, max.y), Col(Role::AccentFill),
                                    rounding);
            drawList->PopClipRect();
        }
        ImGui::Dummy(ImVec2(width, height));
        ImGui::PopID();
    }

    bool ConfirmDestructive(const char* popupId, const char* title, const char* body, const char* confirmLabel)
    {
        const ImGuiViewport* viewport = ImGui::GetMainViewport();
        ImGui::SetNextWindowPos(viewport->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
        bool confirmed = false;
        if (ImGui::BeginPopupModal(popupId, nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar))
        {
            {
                ScopedFont strong(FontRole::H2);
                ImGui::TextUnformatted(title != nullptr ? title : "");
            }
            if (body != nullptr)
            {
                ImGui::PushTextWrapPos(Em(28.0f));
                ImGui::TextUnformatted(body);
                ImGui::PopTextWrapPos();
            }
            ImGui::Dummy(ImVec2(0.0f, Px(8.0f)));
            if (ImGui::IsWindowAppearing())
            {
                ImGui::SetKeyboardFocusHere();
            }
            const bool cancelled = SecondaryButton("Cancel");
            ImGui::SetItemDefaultFocus();
            ImGui::SameLine();
            confirmed = DangerButton(confirmLabel != nullptr ? confirmLabel : "Delete");
            if (cancelled || confirmed || ImGui::IsKeyPressed(ImGuiKey_Escape, false))
            {
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }
        return confirmed;
    }

    void InstallFocusRing(ImGuiContext* ctx)
    {
        if (ctx == nullptr)
        {
            return;
        }
        const ImGuiID owner = FocusRingOwnerId();
        for (const ImGuiContextHook& hook : ctx->Hooks)
        {
            if (hook.Owner == owner && hook.Type == ImGuiContextHookType_Shutdown)
            {
                return;
            }
        }
        // The context owns the state from here on; DestroyFocusRingState frees it at shutdown.
        FocusRingState* state = std::make_unique<FocusRingState>().release();
        const auto add = [&](ImGuiContextHookType type, ImGuiContextHookCallback callback)
        {
            ImGuiContextHook hook;
            hook.Type = type;
            hook.Owner = owner;
            hook.Callback = callback;
            hook.UserData = state;
            ImGui::AddContextHook(ctx, &hook);
        };
        add(ImGuiContextHookType_NewFramePost, &HideNativeNavCursor);
        add(ImGuiContextHookType_EndFramePre, &DrawTokenFocusRing);
        add(ImGuiContextHookType_Shutdown, &DestroyFocusRingState);
    }

    // --- brand -------------------------------------------------------------------------------

    BrandBandStyle ChooseBrandBandStyle(const Tokens& t) noexcept
    {
        std::array<Rgba, std::size(kBrandGradientStops)> stops{};
        for (std::size_t i = 0; i < stops.size(); ++i)
        {
            stops[i] = Hex(kBrandGradientStops[i]);
        }
        constexpr std::array kInks = {Role::TextOnAccent, Role::TextPrimary};
        BrandBandStyle style;
        style.ink = MostReadableRole(t, stops, kInks, &style.worstContrast);
        if (style.worstContrast < TextContrastMinimum(t.appearance))
        {
            style.gradient = false;
            style.ink = Role::TextPrimary;
            style.worstContrast = ContrastRatio(Get(t, Role::TextPrimary), Get(t, Role::SurfaceRaised));
        }
        return style;
    }

    HeroBannerStyle ChooseHeroBannerStyle(const Tokens& t) noexcept
    {
        HeroBannerStyle style;
        const Rgba raised = Get(t, Role::SurfaceRaised);
        std::array<Rgba, std::size(kBrandGradientStops)> banner{};
        if (t.appearance == Appearance::HighContrast)
        {
            style.gradient = false;
            banner.fill(raised);
        }
        else
        {
            for (std::size_t i = 0; i < banner.size(); ++i)
            {
                banner[i] = Composite(WithAlpha(Hex(kBrandGradientStops[i]), style.washAlpha), raised);
            }
        }
        const auto worstContrast = [&](Role role)
        {
            float worst = FLT_MAX;
            for (const Rgba& colour : banner)
            {
                worst = std::min(worst, ContrastRatio(Get(t, role), colour));
            }
            return worst;
        };
        // Secondary ink is preferred for the version line; when its measured contrast falls short
        // it is replaced by primary ink rather than tolerated.
        style.captionContrast = worstContrast(Role::TextSecondary);
        if (style.captionContrast < kHeroCaptionContrastMinimum)
        {
            style.caption = Role::TextPrimary;
            style.captionContrast = worstContrast(Role::TextPrimary);
        }
        return style;
    }

    // --- cards -------------------------------------------------------------------------------

    bool BeginCard(const char* id, ImVec2 size, bool selected)
    {
        const Metrics& metrics = ActiveTokens().metrics;
        ImGui::PushStyleColor(ImGuiCol_ChildBg, ColV(selected ? Role::SurfaceSelected : Role::SurfaceRaised));
        ImGui::PushStyleColor(ImGuiCol_Border, ColV(selected ? Role::AccentFill : Role::BorderSubtle));
        ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, Px(metrics.rCard));
        ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, selected ? Px(2.0f) : Px(1.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, Px2(12.0f, 10.0f));
        const bool visible = ImGui::BeginChild(id, size, ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollbar);
        ImGui::PopStyleVar(3);
        ImGui::PopStyleColor(2);
        const bool clicked = visible && ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows) &&
                             ImGui::IsMouseClicked(ImGuiMouseButton_Left);
        if (Detail::RuntimeState* state = Detail::CurrentState())
        {
            state->cardClicked.push_back(clicked);
        }
        return visible;
    }

    bool IsCardClicked()
    {
        const Detail::RuntimeState* state = Detail::CurrentState();
        return state != nullptr && !state->cardClicked.empty() && state->cardClicked.back();
    }

    void EndCard()
    {
        if (Detail::RuntimeState* state = Detail::CurrentState(); state != nullptr && !state->cardClicked.empty())
        {
            state->cardClicked.pop_back();
        }
        ImGui::EndChild();
    }
} // namespace Spark::Ui
