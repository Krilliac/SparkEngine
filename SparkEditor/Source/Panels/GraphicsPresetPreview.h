/**
 * @file GraphicsPresetPreview.h
 * @brief Graphics quality comparison and explicit apply step in Project Settings.
 *        One view per panel, on the UI thread. Only Apply changes engine settings.
 */
#pragma once

#include "Core/GraphicsPresets.h"
#include "GraphicsPresetHardware.h"
#include "SparkUI/Runtime.h"
#include "SparkUI/Widgets.h"

#include <array>
#include <cstdio>
#include <string_view>

namespace SparkEditor
{
    /// @brief Compare the user's settings with an independently selected preset.
    class GraphicsPresetPreview
    {
      public:
        /// @return True only when Apply changed the configured quality settings.
        bool Draw(EngineSettings& settings)
        {
            using Spark::GraphicsPresets::ApplyPreset;
            using Spark::GraphicsPresets::Custom;
            using Spark::GraphicsPresets::DetectPreset;
            using Spark::GraphicsPresets::Tiers;
            if (!Spark::Ui::SectionHeader("Graphics quality"))
            {
                return false;
            }
            const int detected = DetectPreset(settings);
            const int current = settings.Rendering().qualityPreset == detected ? detected : Custom;
            if (m_preview < 0)
            {
                Refresh();
                m_preview = Suggested() >= 0 ? Suggested() : (current == Custom ? 2 : current);
            }
            DrawHardware();

            ImGui::Spacing();
            Spark::Ui::SecondaryText("Preset illustrations");
            ImGui::SameLine();
            Spark::Ui::HelpMarker("Illustrations compare texture detail and shadows. They are not game captures. "
                                  "The table shows requested settings. Effect support varies by renderer.");
            const float width = ImGui::GetContentRegionAvail().x;
            const int columns = width >= Spark::Ui::Em(30) ? 4 : (width >= Spark::Ui::Em(15) ? 2 : 1);
            if (ImGui::BeginTable("##presetOptions", columns, ImGuiTableFlags_SizingStretchSame))
            {
                for (int i = 0; i < Custom; ++i)
                {
                    ImGui::TableNextColumn();
                    ImGui::PushID(i);
                    ImGui::RadioButton(Tiers[i].name, &m_preview, i);
                    if (DrawIllustration(i, i == m_preview))
                    {
                        m_preview = i;
                    }
                    ImGui::PopID();
                }
                ImGui::EndTable();
            }

            ImGui::Spacing();
            DrawComparison(settings, current, m_preview);
            ImGui::Spacing();

            std::array<char, 48> action{};
            std::snprintf(action.data(), action.size(), "Apply %s", Tiers[m_preview].name);
            const bool applied = current == m_preview;
            bool changed = false;
            {
                Spark::Ui::ScopedDisabled disabled(applied, "Already configured");
                if (Spark::Ui::PrimaryButton(action.data()))
                {
                    changed = ApplyPreset(settings, m_preview);
                }
            }

            ImGui::PushTextWrapPos();
            Spark::Ui::SecondaryText("Save for the next game launch. Effect support varies by renderer. "
                                     "The editor viewport and display settings stay unchanged.");
            ImGui::PopTextWrapPos();
            return changed;
        }

      private:
        void Refresh()
        {
            m_adapters = DetectGraphicsAdapters();
            m_adapter = 0;
        }

        [[nodiscard]] int Suggested() const
        {
            return m_adapters.empty() ? -1
                                      : Spark::GraphicsPresets::RecommendPreset(m_adapters[m_adapter].dedicatedBytes);
        }

        void DrawHardware()
        {
            using Spark::GraphicsPresets::GiB;
            using Spark::GraphicsPresets::Tiers;
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted("Hardware estimate");
            ImGui::SameLine();
            Spark::Ui::HelpMarker("The adapter with the most reported VRAM is listed first. Selecting a GPU here "
                                  "only changes this estimate. The game chooses its device at launch.\n\n"
                                  "Dedicated VRAM guide\nLow under 4 GiB\nMedium from 4 GiB\nHigh from 8 GiB\n"
                                  "Ultra from 12 GiB\n\nThis does not measure performance.");
            if (ImGui::GetContentRegionAvail().x >= Spark::Ui::Em(18))
            {
                ImGui::SameLine();
            }
            if (Spark::Ui::SecondaryButton("Rescan"))
            {
                Refresh();
            }

            ImGui::PushTextWrapPos();
            if (m_adapters.empty())
            {
                Spark::Ui::SecondaryText("No GPU information available. Choose a preset manually.");
                ImGui::PopTextWrapPos();
                return;
            }

            if (m_adapters.size() == 1)
            {
                ImGui::TextUnformatted(m_adapters.front().name.c_str());
            }
            else
            {
                ImGui::SetNextItemWidth(-1.0f);
                if (ImGui::BeginCombo("##estimateAdapter", m_adapters[m_adapter].name.c_str()))
                {
                    for (std::size_t i = 0; i < m_adapters.size(); ++i)
                    {
                        ImGui::PushID(static_cast<int>(i));
                        if (ImGui::Selectable(m_adapters[i].name.c_str(), i == m_adapter))
                        {
                            m_adapter = i;
                        }
                        ImGui::PopID();
                    }
                    ImGui::EndCombo();
                }
            }

            const auto dedicatedBytes = m_adapters[m_adapter].dedicatedBytes;
            const int suggested = Spark::GraphicsPresets::RecommendPreset(dedicatedBytes);
            if (!dedicatedBytes || suggested < 0)
            {
                Spark::Ui::SecondaryText("Dedicated VRAM unknown. Choose a preset manually.");
            }
            else
            {
                Spark::Ui::TextRole(Spark::Ui::Role::AccentText, "%.2f GiB dedicated VRAM  /  Recommended %s",
                                    static_cast<double>(*dedicatedBytes) / GiB, Tiers[suggested].name);
            }
            ImGui::PopTextWrapPos();
        }

        // Compare the same tiled block in each illustration. Tile density follows
        // the texture cap. Draw a cast shadow only when the tier requests one.
        static bool DrawIllustration(int index, bool selected)
        {
            using Spark::Ui::Col;
            using Spark::Ui::Em;
            using Spark::Ui::Px;
            using Spark::Ui::Role;
            const auto& tier = Spark::GraphicsPresets::Tiers[index];
            const ImVec2 pos = ImGui::GetCursorScreenPos();
            const float width = std::max(Em(1), ImGui::GetContentRegionAvail().x);
            const float height = Em(3.3f);
            const bool clicked = ImGui::InvisibleButton("##swatch", ImVec2(width, height));
            if (!ImGui::IsItemVisible())
            {
                return clicked;
            }

            ImDrawList* draw = ImGui::GetWindowDrawList();
            const auto pt = [&](float x, float y) { return ImVec2(pos.x + width * x, pos.y + height * y); };
            draw->AddRectFilled(pos, pt(1, 1), Col(Role::SurfaceSunken));
            draw->AddCircleFilled(pt(0.78f, 0.27f), std::min(width, height) * 0.11f, Col(Role::AccentText));
            draw->AddTriangleFilled(pt(0.01f, 0.72f), pt(0.24f, 0.23f), pt(0.53f, 0.72f), Col(Role::Graph3, 0.5f));
            draw->AddTriangleFilled(pt(0.38f, 0.72f), pt(0.68f, 0.36f), pt(1, 0.72f), Col(Role::Graph3, 0.7f));
            draw->AddRectFilled(pt(0, 0.71f), pt(1, 1), Col(Role::SurfaceHover));
            if (tier.shadows)
            {
                draw->AddQuadFilled(pt(0.07f, 0.88f), pt(0.41f, 0.73f), pt(0.62f, 0.76f), pt(0.27f, 0.93f),
                                    Col(Role::SurfaceSunken));
            }
            draw->AddQuadFilled(pt(0.38f, 0.30f), pt(0.51f, 0.16f), pt(0.64f, 0.30f), pt(0.51f, 0.44f),
                                Col(Role::Graph2));
            draw->AddQuadFilled(pt(0.38f, 0.30f), pt(0.51f, 0.44f), pt(0.51f, 0.90f), pt(0.38f, 0.76f),
                                Col(Role::Graph1));
            draw->AddQuadFilled(pt(0.51f, 0.44f), pt(0.64f, 0.30f), pt(0.64f, 0.76f), pt(0.51f, 0.90f),
                                Col(Role::Graph2, 0.82f));

            const int tiles = tier.textureSize / Spark::GraphicsPresets::Tiers.front().textureSize;
            const auto line = [&](ImVec2 a, ImVec2 b) { draw->AddLine(a, b, Col(Role::SurfaceSunken, 0.5f), Px(1)); };
            for (int i = 1; i < tiles; ++i)
            {
                const float t = static_cast<float>(i) / tiles;
                line(pt(0.38f, 0.30f + 0.46f * t), pt(0.51f, 0.44f + 0.46f * t));
                line(pt(0.51f, 0.44f + 0.46f * t), pt(0.64f, 0.30f + 0.46f * t));
                line(pt(0.38f + 0.13f * t, 0.30f + 0.14f * t), pt(0.38f + 0.13f * t, 0.76f + 0.14f * t));
                line(pt(0.51f + 0.13f * t, 0.44f - 0.14f * t), pt(0.51f + 0.13f * t, 0.90f - 0.14f * t));
            }
            draw->AddRect(pos, pt(1, 1),
                          Col(selected || ImGui::IsItemHovered() ? Role::AccentText : Role::BorderStrong));
            return clicked;
        }

        static void DrawComparison(const EngineSettings& settings, int current, int preview)
        {
            using Spark::GraphicsPresets::Custom;
            using Spark::GraphicsPresets::Tiers;
            if (!ImGui::BeginTable("##qualityComparison", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp))
            {
                return;
            }

            const auto& g = settings.Graphics();
            const auto& r = settings.Rendering();
            const auto& tier = Tiers[preview];
            ImGui::TableSetupColumn("Requested", ImGuiTableColumnFlags_WidthStretch, 1.4f);
            ImGui::TableSetupColumn("Current", ImGuiTableColumnFlags_WidthStretch, 1.0f);
            ImGui::TableSetupColumn("Preview", ImGuiTableColumnFlags_WidthStretch, 1.0f);
            ImGui::TableHeadersRow();

            auto row = [](const char* label, const char* before, const char* after)
            {
                ImGui::TableNextColumn();
                Spark::Ui::SecondaryText("%s", label);
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(before);
                ImGui::TableNextColumn();
                const bool changed = std::string_view(before) != after;
                Spark::Ui::TextRole(changed ? Spark::Ui::Role::AccentText : Spark::Ui::Role::TextSecondary, "%s",
                                    after);
            };
            auto amount = [&](const char* label, int before, int after, const char* units)
            {
                std::array<char, 32> a{}, b{};
                std::snprintf(a.data(), a.size(), "%d%s", before, units);
                std::snprintf(b.data(), b.size(), "%d%s", after, units);
                row(label, before ? a.data() : "Off", after ? b.data() : "Off");
            };
            auto effect = [&](const char* label, bool renderer, bool postProcess, bool requested)
            { row(label, renderer != postProcess ? "Mixed" : (renderer ? "On" : "Off"), requested ? "On" : "Off"); };
            row("Quality", current == Custom ? "Custom" : Tiers[current].name, tier.name);
            amount("Texture limit", r.maxTextureSize, tier.textureSize, " px");
            amount("Filtering", r.anisotropicFiltering ? r.anisotropyLevel : 0,
                   tier.anisotropy > 1 ? tier.anisotropy : 0, "x AF");
            amount("MSAA", g.antiAliasing > 1 ? g.antiAliasing : 0, tier.msaa > 1 ? tier.msaa : 0, "x");
            static constexpr std::array<const char*, 4> shadowLabels{"Off", "Low", "Medium", "High"};
            const bool validShadow = g.shadowQuality >= 0 && g.shadowQuality < Custom;
            row("Shadow level", validShadow ? shadowLabels[g.shadowQuality] : "Other", shadowLabels[preview]);
            amount("Shadow map", r.shadows ? r.shadowMapSize : 0, tier.shadows ? tier.shadowSize : 0, " px");
            effect("Bloom", r.bloom, settings.PostProcess().bloomEnabled, tier.bloom);
            effect("SSAO", r.ssao, settings.SSAO().enabled, tier.ssao);
            effect("TAA", r.taa, settings.TAA().enabled, tier.taa);
            ImGui::EndTable();
        }

        std::vector<GraphicsPresetAdapter> m_adapters;
        std::size_t m_adapter = 0;
        int m_preview = -1;
    };
} // namespace SparkEditor
