/**
 * @file InspectorVectorControl.cpp
 * @brief Inspector XYZ drag control shared by the Transform and reflected Vector3 renderers.
 */

#include "InspectorPanel.h"
#include <imgui.h>
#include <imgui_internal.h> // ImGui::FindRenderedTextEnd: honour "##" hidden labels
#include <algorithm>
#include "SparkUI/Fonts.h"
#include "SparkUI/Runtime.h"
#include "SparkUI/Widgets.h"

namespace SparkEditor
{
    void InspectorPanel::DrawVec3Control(const char* label, float* values, float resetValue, float speed)
    {
        // Unreal Engine 5 Details-style recessed vector pills: dark frame tag with a razor-sharp
        // 3 px left axis stripe + letter reset button fused seamlessly to a monospace DragFloat.
        const Spark::Ui::Role axisRoles[] = {Spark::Ui::Role::AxisX, Spark::Ui::Role::AxisY, Spark::Ui::Role::AxisZ};
        const char* axes[] = {"X", "Y", "Z"};
        const char* fields[] = {"##X", "##Y", "##Z"};

        ImGui::PushID(label);
        const char* labelEnd = ImGui::FindRenderedTextEnd(label);
        if (labelEnd != label)
        {
            ImGui::TextUnformatted(label, labelEnd);
        }

        const ImGuiStyle& style = ImGui::GetStyle();
        const float available = ImGui::GetContentRegionAvail().x;
        const float tagWidth = std::max(Spark::Ui::Px(17.0f), ImGui::CalcTextSize("X").x + Spark::Ui::Px(8.0f));
        const float gap = Spark::Ui::Px(3.0f);
        const float rowFieldWidth = (available - 3.0f * tagWidth - 2.0f * gap) / 3.0f;

        const bool stacked = rowFieldWidth < Spark::Ui::Em(2.2f);
        const float fieldWidth = std::max(1.0f, stacked ? available - tagWidth : rowFieldWidth);
        const char* floatFmt = (fieldWidth < Spark::Ui::Em(3.8f)) ? "%.2f" : "%.3f";
        const float frameH = ImGui::GetFrameHeight();

        for (int axis = 0; axis < 3; ++axis)
        {
            if (axis != 0 && !stacked)
            {
                ImGui::SameLine(0.0f, gap);
            }
            {
                const Spark::Ui::ScopedRoleColor fill(ImGuiCol_Button, Spark::Ui::Role::SurfaceRaised);
                const Spark::Ui::ScopedRoleColor hover(ImGuiCol_ButtonHovered, Spark::Ui::Role::SurfaceHover);
                const Spark::Ui::ScopedRoleColor active(ImGuiCol_ButtonActive, Spark::Ui::Role::SurfaceSelected);
                const Spark::Ui::ScopedRoleColor letter(ImGuiCol_Text, axisRoles[axis]);
                ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, Spark::Ui::Px2(2.0f, style.FramePadding.y));
                if (ImGui::Button(axes[axis], ImVec2(tagWidth, frameH)))
                {
                    values[axis] = resetValue;
                }
                ImGui::PopStyleVar();

                // Left 3 px saturated axis indicator bar inside the reset tag
                const ImVec2 bMin = ImGui::GetItemRectMin();
                const ImVec2 bMax = ImGui::GetItemRectMax();
                ImGui::GetWindowDrawList()->AddRectFilled(bMin, ImVec2(bMin.x + Spark::Ui::Px(3.0f), bMax.y),
                                                          Spark::Ui::Col(axisRoles[axis]), style.FrameRounding,
                                                          ImDrawFlags_RoundCornersLeft);
            }
            if (ImGui::IsItemHovered())
            {
                ImGui::SetTooltip("Reset %s to %.3g", axes[axis], resetValue);
            }
            ImGui::SameLine(0.0f, 0.0f);
            {
                const Spark::Ui::ScopedFont mono(Spark::Ui::FontRole::Mono);
                ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, Spark::Ui::Px2(4.0f, style.FramePadding.y));
                ImGui::SetNextItemWidth(fieldWidth);
                ImGui::DragFloat(fields[axis], &values[axis], speed, 0.0f, 0.0f, floatFmt);
                ImGui::PopStyleVar();
            }
        }
        ImGui::PopID();
    }
} // namespace SparkEditor
