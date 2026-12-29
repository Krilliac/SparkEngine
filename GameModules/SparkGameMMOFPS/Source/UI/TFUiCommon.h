/**
 * @file TFUiCommon.h
 * @brief Shared ImGui helpers for the TERRAFRONT full-screen UIs
 *        (TFMapScreen / TFSpawnScreen): faction colors, centered text,
 *        pointy-top axial hex math.
 *
 * OWNERSHIP: ui agent (same as TFMapScreen/TFSpawnScreen). Header-only; all
 * ImGui-dependent content is compiled only under SPARK_HAS_IMGUI (the module's
 * ImGui rule) — safe to include from any UI translation unit.
 */
#pragma once

#include "Core/TFTypes.h"

#ifdef SPARK_HAS_IMGUI

#include "Spark/UiTheme.h" // Spark::Ui::Sdk::HudFont: the host's HUD face (dynamic, crisp at any size)

#include <imgui.h>
#include <algorithm>
#include <cmath>

namespace Terrafront::TFUi
{

    inline constexpr float kSqrt3 = 1.7320508f;
    inline constexpr float kPi = 3.14159265f;
    inline constexpr float kDeg2Rad = kPi / 180.0f;

    /// Effective UI scale of the host overlay (EngineSettings uiScale): the value the host publishes in its
    /// SparkUiRuntimeBlock, else the context's own font scale. Every TERRAFRONT screen multiplies its logical
    /// (100 %) geometry by this so text, panels and offsets grow together.
    inline float UiScale()
    {
        if (const Spark::Ui::Sdk::SparkUiRuntimeBlock* block = Spark::Ui::Sdk::Runtime();
            block != nullptr && block->scale > 0.0f)
        {
            return block->scale;
        }
        const ImGuiStyle& style = ImGui::GetStyle();
        return std::max(0.5f, style.FontScaleMain * style.FontScaleDpi);
    }

    /// Logical (100 %) pixels to screen pixels at the current UI scale.
    inline float Px(float logical)
    {
        return logical * UiScale();
    }

    using Role = Spark::Ui::Sdk::UiRole;

    // Resolve at draw time so theme changes take effect without rebuilding HUD state.
    // The draw list owns opacity (including pulse, distance and fade animations).
    inline ImU32 Ink(Role role, int opacity = 255)
    {
        using namespace Spark::Ui::Sdk;
        ImU32 fallback = ImGui::GetColorU32(ImGuiCol_Text);
        switch (role)
        {
        case Role::TextSecondary:
            fallback = ImGui::GetColorU32(ImGuiCol_TextDisabled);
            break;
        case Role::SurfaceOverlay:
            fallback = ImGui::GetColorU32(ImGuiCol_WindowBg);
            break;
        case Role::Accent:
            fallback = ImGui::GetColorU32(ImGuiCol_HeaderActive);
            break;
        case Role::Info:
            fallback = ImGui::GetColorU32(ImGuiCol_TextLink);
            break;
        case Role::Success:
            fallback = kFallbackSuccess;
            break;
        case Role::Warning:
            fallback = kFallbackWarning;
            break;
        case Role::Error:
            fallback = kFallbackError;
            break;
        case Role::TextOnAccent:
            fallback = kFallbackTextOnAccent;
            break;
        default:
            break;
        }
        return (Color(role, fallback) & ~IM_COL32_A_MASK) |
               (static_cast<ImU32>(std::clamp(opacity, 0, 255)) << IM_COL32_A_SHIFT);
    }

    inline ImU32 FadedInk(Role role, float alpha)
    {
        if (!std::isfinite(alpha))
            return Ink(role, 0);
        return Ink(role, static_cast<int>(std::clamp(alpha, 0.0f, 1.0f) * 255.0f + 0.5f));
    }

    inline ImVec4 Tint(Role role, float alpha = 1.0f)
    {
        ImVec4 tint = ImGui::ColorConvertU32ToFloat4(Ink(role));
        tint.w = alpha;
        return tint;
    }

    inline ImU32 FactionCol(FactionId f, float alpha = 1.0f)
    {
        float c[4];
        FactionColor(f, c);
        return ImGui::ColorConvertFloat4ToU32(ImVec4(c[0], c[1], c[2], alpha));
    }

    inline void AddTextCentered(ImDrawList* dl, float fontSize, ImVec2 center, ImU32 col, const char* text)
    {
        ImFont* font = Spark::Ui::Sdk::HudFont();
        ImVec2 sz = font->CalcTextSizeA(fontSize, 1e9f, 0.0f, text);
        dl->AddText(font, fontSize, ImVec2(center.x - sz.x * 0.5f, center.y - sz.y * 0.5f), col, text);
    }

    /// Axial (q,r) -> pixel offset for pointy-top hexes, screen y grows downward.
    /// regions.json uses r < 0 for north, which lands "up" on screen as intended.
    inline ImVec2 AxialToPixel(int q, int r, float size)
    {
        return ImVec2(size * kSqrt3 * (static_cast<float>(q) + static_cast<float>(r) * 0.5f),
                      size * 1.5f * static_cast<float>(r));
    }

    /// Pixel offset (relative to the axial origin) -> nearest axial hex (cube round).
    inline void PixelToAxial(float x, float y, float size, int& outQ, int& outR)
    {
        const float qf = (kSqrt3 / 3.0f * x - y / 3.0f) / size;
        const float rf = (2.0f / 3.0f * y) / size;
        float cx = qf, cz = rf, cy = -cx - cz;
        float rx = std::round(cx), ry = std::round(cy), rz = std::round(cz);
        const float dx = std::fabs(rx - cx), dy = std::fabs(ry - cy), dz = std::fabs(rz - cz);
        if (dx > dy && dx > dz)
            rx = -ry - rz;
        else if (dy > dz)
            ry = -rx - rz;
        else
            rz = -rx - ry;
        outQ = static_cast<int>(rx);
        outR = static_cast<int>(rz);
    }

    /// The 6 corners of a pointy-top hex centered at `c` (first corner straight up).
    inline void HexCorners(ImVec2 c, float size, ImVec2 out[6])
    {
        for (int i = 0; i < 6; ++i)
        {
            const float a = (-90.0f + 60.0f * static_cast<float>(i)) * kDeg2Rad;
            out[i] = ImVec2(c.x + size * std::cos(a), c.y + size * std::sin(a));
        }
    }

    /// Short display tag for a RegionDef tier string.
    inline const char* TierTag(const std::string& tier)
    {
        if (tier == "skyanchor")
            return "SKY";
        if (tier == "outpost")
            return "OUT";
        if (tier == "fort")
            return "FRT";
        if (tier == "facility")
            return "FAC";
        return "?";
    }

} // namespace Terrafront::TFUi

#endif // SPARK_HAS_IMGUI
