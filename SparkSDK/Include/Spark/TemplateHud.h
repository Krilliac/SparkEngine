#pragma once

#if defined(SPARK_HAS_IMGUI) && __has_include(<imgui.h>)
#ifndef SPARK_TEMPLATES_HUD_DEFINED
#define SPARK_TEMPLATES_HUD_DEFINED

#include <Spark/UiTheme.h>
#include <imgui.h>

#include <algorithm>
#include <initializer_list>
#include <utility>

namespace Spark::Templates::Hud
{
    // The legacy runtime declares the same names directly in Hud without checking
    // the guard. Keep separate definitions so mixed includes work in either order.
    namespace Sdk
    {
        [[nodiscard]] inline ImU32 ApplyAlpha(ImU32 color, float alphaScale)
        {
            ImVec4 c = ImGui::ColorConvertU32ToFloat4(color);
            c.w = std::clamp(c.w * alphaScale, 0.0f, 1.0f);
            return ImGui::ColorConvertFloat4ToU32(c);
        }

        struct OverlayPalette
        {
            float scale = 1.0f;
            ImU32 text = Spark::Ui::Sdk::kFallbackSuccess;
            ImU32 muted = Spark::Ui::Sdk::kFallbackSuccess;
            ImU32 accent = Spark::Ui::Sdk::kFallbackWarning;
            ImU32 success = Spark::Ui::Sdk::kFallbackSuccess;
            ImU32 warn = Spark::Ui::Sdk::kFallbackWarning;
            ImU32 error = Spark::Ui::Sdk::kFallbackError;
            ImU32 info = Spark::Ui::Sdk::kFallbackSuccess;
            ImU32 surface = Spark::Ui::Sdk::kFallbackTextOnAccent;
            ImU32 barBack = Spark::Ui::Sdk::kFallbackTextOnAccent;

            [[nodiscard]] float Px(float logical) const { return logical * scale; }
        };

        [[nodiscard]] inline OverlayPalette CurrentPalette()
        {
            using Spark::Ui::Sdk::Color;
            using Spark::Ui::Sdk::UiRole;

            OverlayPalette p{};
            const Spark::Ui::Sdk::SparkUiRuntimeBlock* block = Spark::Ui::Sdk::Runtime();
            p.scale = (block != nullptr && block->scale > 0.0f) ? block->scale : 1.0f;
            p.text = Color(UiRole::Text, Spark::Ui::Sdk::kFallbackSuccess);
            p.muted = Color(UiRole::TextSecondary, p.text);
            p.accent = Color(UiRole::Accent, Spark::Ui::Sdk::kFallbackWarning);
            p.success = Color(UiRole::Success, Spark::Ui::Sdk::kFallbackSuccess);
            p.warn = Color(UiRole::Warning, Spark::Ui::Sdk::kFallbackWarning);
            p.error = Color(UiRole::Error, Spark::Ui::Sdk::kFallbackError);
            p.info = Color(UiRole::Info, p.accent);
            p.surface = ApplyAlpha(Color(UiRole::SurfaceOverlay, Spark::Ui::Sdk::kFallbackTextOnAccent), 0.86f);
            p.barBack = ApplyAlpha(p.text, 0.16f);
            return p;
        }

        inline void DrawCard(ImDrawList* dl, const OverlayPalette& p, const ImVec2& minPos, const ImVec2& maxPos,
                             ImU32 borderAccent)
        {
            if (!dl)
                return;
            dl->AddRectFilled(minPos, maxPos, p.surface, p.Px(6.0f));
            dl->AddRect(minPos, maxPos, ApplyAlpha(borderAccent, 0.45f), p.Px(6.0f));
        }

        inline void DrawProgressBar(ImDrawList* dl, const OverlayPalette& p, const ImVec2& minPos, float width,
                                    float height, float ratio, ImU32 fillCol)
        {
            if (!dl || width <= 0.0f || height <= 0.0f)
                return;
            const float clamped = std::clamp(ratio, 0.0f, 1.0f);
            const ImVec2 maxPos(minPos.x + width, minPos.y + height);
            dl->AddRectFilled(minPos, maxPos, p.barBack, p.Px(3.0f));
            if (clamped > 0.0f)
            {
                dl->AddRectFilled(minPos, ImVec2(minPos.x + width * clamped, maxPos.y), fillCol, p.Px(3.0f));
            }
        }

        inline void DrawControlsLegend(ImDrawList* dl, const OverlayPalette& p, const ImGuiViewport* vp,
                                       const char* title,
                                       std::initializer_list<std::pair<const char*, const char*>> bindings,
                                       bool visible)
        {
            if (!dl || !vp || vp->Size.x <= 0.0f || vp->Size.y <= 0.0f)
                return;

            const float margin = p.Px(18.0f);
            if (!visible)
            {
                const float pillW = p.Px(148.0f);
                const float pillH = p.Px(30.0f);
                const ImVec2 minPos(vp->Pos.x + margin, vp->Pos.y + vp->Size.y - margin - pillH);
                const ImVec2 maxPos(minPos.x + pillW, minPos.y + pillH);
                DrawCard(dl, p, minPos, maxPos, p.accent);
                dl->AddText(Spark::Ui::Sdk::HudFont(), p.Px(12.0f),
                            ImVec2(minPos.x + p.Px(12.0f), minPos.y + p.Px(8.0f)), p.muted, "[F1] Controls");
                return;
            }

            const float rowH = p.Px(18.0f);
            const float cardW = p.Px(270.0f);
            const float cardH = p.Px(38.0f) + rowH * static_cast<float>(bindings.size());
            const ImVec2 minPos(vp->Pos.x + margin, vp->Pos.y + vp->Size.y - margin - cardH);
            const ImVec2 maxPos(minPos.x + cardW, minPos.y + cardH);
            DrawCard(dl, p, minPos, maxPos, p.accent);

            dl->AddText(Spark::Ui::Sdk::HudFontBold(), p.Px(13.0f),
                        ImVec2(minPos.x + p.Px(12.0f), minPos.y + p.Px(10.0f)), p.accent,
                        title ? title : "CONTROLS [F1]");

            float y = minPos.y + p.Px(32.0f);
            for (const auto& [key, action] : bindings)
            {
                dl->AddText(Spark::Ui::Sdk::HudFontBold(), p.Px(12.0f), ImVec2(minPos.x + p.Px(12.0f), y), p.text,
                            key ? key : "");
                dl->AddText(Spark::Ui::Sdk::HudFont(), p.Px(12.0f), ImVec2(minPos.x + p.Px(108.0f), y), p.muted,
                            action ? action : "");
                y += rowH;
            }
        }
    } // namespace Sdk

    using namespace Sdk;
} // namespace Spark::Templates::Hud

#endif // SPARK_TEMPLATES_HUD_DEFINED
#endif // SPARK_HAS_IMGUI && __has_include(<imgui.h>)
