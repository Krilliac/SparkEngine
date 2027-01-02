/**
 * @file MaterialEditorPreview.cpp
 * @brief Preview rendering, render state editing, and default material setup
 * @author Spark Engine Team
 * @date 2025
 *
 * Contains: RenderRenderStateEditor, RenderPreview, LoadDefaultMaterials,
 * PopulateDefaultPBRParameters.
 */

#include "MaterialEditorPanel.h"
#include "MaterialPreview.h"
#include "MaterialPreviewTexture.h"
#include "MaterialEditorMaterialParser.h"
#include "../Core/EditorIcons.h"
#include "Utils/LogMacros.h"
#include <imgui.h>
#include <algorithm>
#include <cmath>
#include <iostream>

#include "SparkUI/Runtime.h"
#include "SparkUI/Widgets.h"

namespace SparkEditor
{

    // ========================================================================
    // Render State Editor
    // ========================================================================

    void MaterialEditorPanel::RenderRenderStateEditor()
    {
        MaterialDefinition* selected = GetSelectedMaterial();
        if (selected == nullptr)
        {
            return;
        }

        ImGui::Text(ICON_FA_COG " Render State Configuration");
        ImGui::Separator();
        ImGui::Spacing();

        if (selected->isBuiltIn)
        {
            ImGui::BeginDisabled();
        }

        MaterialRenderState& state = selected->renderState;

        // Blend mode
        const char* blendNames[] = {"Opaque", "Alpha Blend", "Additive", "Multiply", "Custom"};
        int currentBlend = static_cast<int>(state.blendMode);
        ImGui::SetNextItemWidth(Spark::Ui::Px(200.0f));
        if (ImGui::Combo("Blend Mode", &currentBlend, blendNames, 5))
        {
            SPARK_LOG_DEBUG(Spark::LogCategory::Editor, "MaterialEditor: blend mode changed to '%s'",
                            blendNames[currentBlend]);
            state.blendMode = static_cast<MaterialRenderState::BlendMode>(currentBlend);
            selected->isModified = true;
            SetModified(true);
        }

        // Alpha clip threshold (visible for alpha modes)
        if (state.blendMode == MaterialRenderState::BlendMode::AlphaBlend ||
            state.blendMode == MaterialRenderState::BlendMode::Custom)
        {
            ImGui::SetNextItemWidth(Spark::Ui::Px(200.0f));
            if (ImGui::SliderFloat("Alpha Clip Threshold", &state.alphaClipThreshold, 0.0f, 1.0f, "%.2f"))
            {
                selected->isModified = true;
                SetModified(true);
            }
        }

        ImGui::Spacing();

        // Cull mode
        const char* cullNames[] = {"Back", "Front", "None"};
        int currentCull = static_cast<int>(state.cullMode);
        ImGui::SetNextItemWidth(Spark::Ui::Px(200.0f));
        if (ImGui::Combo("Cull Mode", &currentCull, cullNames, 3))
        {
            SPARK_LOG_DEBUG(Spark::LogCategory::Editor, "MaterialEditor: cull mode changed to '%s'",
                            cullNames[currentCull]);
            state.cullMode = static_cast<MaterialRenderState::CullMode>(currentCull);
            selected->isModified = true;
            SetModified(true);
        }

        ImGui::Spacing();

        // Depth settings
        if (ImGui::Checkbox("Depth Write", &state.depthWrite))
        {
            selected->isModified = true;
            SetModified(true);
        }
        if (ImGui::IsItemHovered())
        {
            ImGui::SetTooltip("Whether this material writes to the depth buffer");
        }

        if (ImGui::Checkbox("Depth Test", &state.depthTest))
        {
            selected->isModified = true;
            SetModified(true);
        }
        if (ImGui::IsItemHovered())
        {
            ImGui::SetTooltip("Whether this material tests against the depth buffer");
        }

        ImGui::Spacing();

        // Shadow settings
        if (ImGui::Checkbox("Cast Shadows", &state.castShadows))
        {
            selected->isModified = true;
            SetModified(true);
        }

        if (ImGui::Checkbox("Receive Shadows", &state.receiveShadows))
        {
            selected->isModified = true;
            SetModified(true);
        }

        ImGui::Spacing();

        // Render queue
        ImGui::SetNextItemWidth(Spark::Ui::Px(200.0f));
        if (ImGui::InputInt("Render Queue", &state.renderQueue, 100, 500))
        {
            state.renderQueue = std::clamp(state.renderQueue, 0, 5000);
            selected->isModified = true;
            SetModified(true);
        }
        if (ImGui::IsItemHovered())
        {
            ImGui::SetTooltip("Sorting order: 0-999=Background, 1000-1999=Geometry, "
                              "2000-2999=AlphaTest, 3000-3999=Transparent, 4000+=Overlay");
        }

        if (selected->isBuiltIn)
        {
            ImGui::EndDisabled();
        }
    }

    // ========================================================================
    // Preview
    // ========================================================================

    namespace
    {
        // Reserve once for the whole mesh. ImGui may reset the base index during PrimReserve on 16-bit backends.
        bool DrawPreviewMesh(ImDrawList& draw, const MaterialPreview::Mesh& mesh, ImVec2 origin, float radius)
        {
            if (mesh.indices.empty() || (sizeof(ImDrawIdx) == 2 && !(draw.Flags & ImDrawListFlags_AllowVtxOffset) &&
                                         draw._VtxCurrentIdx + mesh.vertices.size() >= 65536))
            {
                return false;
            }

            const auto white = ImGui::GetFontTexUvWhitePixel();
            const float alpha = ImGui::GetStyle().Alpha;
            draw.PrimReserve(static_cast<int>(mesh.indices.size()), static_cast<int>(mesh.vertices.size()));
            const auto base = draw._VtxCurrentIdx;
            for (const auto index : mesh.indices)
            {
                draw.PrimWriteIdx(static_cast<ImDrawIdx>(base + index));
            }
            for (const auto& v : mesh.vertices)
            {
                const ImVec2 position(origin.x + v.x * radius, origin.y - v.y * radius);
                draw.PrimWriteVtx(position, white, IM_COL32(v.r, v.g, v.b, static_cast<int>(v.a * alpha)));
            }
            return true;
        }
    } // namespace

    void MaterialEditorPanel::RenderPreview()
    {
        const auto* selected = GetSelectedMaterial();
        if (!selected)
        {
            return;
        }

        ImGui::TextUnformatted(ICON_FA_EYE " Material Preview");
        ImGui::Separator();
        const float size = std::min(ImGui::GetContentRegionAvail().x, Spark::Ui::Px(280.0f));
        if (size <= 0.0f)
        {
            return;
        }
        const ImVec2 start = ImGui::GetCursorScreenPos();
        ImGui::InvisibleButton("##Turntable", ImVec2(size, size));
        if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left))
        {
            m_previewRotate = false;
            const float turn = 2.0f * std::numbers::pi_v<float>;
            m_previewYaw = std::fmod(m_previewYaw + turn * ImGui::GetIO().MouseDelta.x / size, turn);
        }
        if (ImGui::IsItemHovered())
        {
            ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
        }

        const auto* slot = MaterialPreview::AlbedoSlot(*selected);
        const bool hasTexture = slot && !slot->texturePath.empty();
        if (ImGui::IsItemVisible())
        {
            if (hasTexture && selected->projectAssetsRoot == m_textureRoot)
            {
                MaterialPreview::RefreshAlbedo(m_previewAlbedo, m_textureRoot, slot->texturePath, ImGui::GetTime());
            }
            else
            {
                m_previewAlbedo = {};
            }

            MaterialPreview::BuildMesh(m_previewMesh, *selected, m_previewShape, m_previewLighting, m_previewYaw,
                                       &m_previewAlbedo.image);
            using Spark::Ui::Col;
            using Spark::Ui::Role;
            auto& draw = *ImGui::GetWindowDrawList();
            const ImVec2 end(start.x + size, start.y + size);
            const float rounding = Spark::Ui::Px(6.0f);
            draw.AddRectFilled(start, end, Col(Role::SurfaceSunken), rounding);
            draw.AddRectFilledMultiColor(start, ImVec2(end.x, start.y + size * 0.55f), Col(Role::SurfaceRaised, 0.45f),
                                         Col(Role::SurfaceRaised, 0.45f), Col(Role::SurfaceSunken, 0.0f),
                                         Col(Role::SurfaceSunken, 0.0f));
            draw.AddRect(start, end, Col(Role::BorderSubtle), rounding);
            const ImVec2 center(start.x + size * 0.5f, start.y + size * 0.47f);
            const float radius = size * 0.36f;
            const float ground = m_previewShape == MaterialPreview::Shape::Plane ? 0.8f : 1.0f;
            const float opacity = m_previewMesh.vertices.empty() ? 0.0f : m_previewMesh.vertices.front().a / 255.0f;
            if (selected->renderState.castShadows && m_previewLighting != MaterialPreview::Lighting::Unlit)
            {
                for (int layer = 1; layer <= 8; ++layer)
                {
                    const float spread = static_cast<float>(layer) / 8.0f;
                    draw.AddEllipseFilled(ImVec2(center.x, center.y + ground * radius),
                                          ImVec2(radius * (0.42f + spread * 0.5f), radius * (0.04f + spread * 0.14f)),
                                          Col(Role::ModalScrim, 0.11f * opacity), 0.0f, 48);
                }
            }
            if (!DrawPreviewMesh(draw, m_previewMesh, center, radius))
            {
                Spark::Ui::StatusText(Spark::Ui::Status::Warning, "Preview unavailable");
            }
        }

        ImGui::Spacing();
        const auto pbr = ExtractPbrParameters(*selected);
        Spark::Ui::KeyValue("Metallic", "%.2f", static_cast<double>(pbr.metallic));
        Spark::Ui::KeyValue("Roughness", "%.2f", static_cast<double>(pbr.roughness));
        if (hasTexture && !m_previewAlbedo.image.Valid())
        {
            Spark::Ui::StatusText(Spark::Ui::Status::Warning, "Albedo unavailable");
            if (ImGui::IsItemHovered())
            {
                ImGui::SetTooltip(
                    "Using base color. Preview requires an image in this project up to 8 MiB and 2048 x 2048.");
            }
        }
        else
        {
            Spark::Ui::SecondaryText("%s", hasTexture ? "CPU preview with albedo" : "CPU preview");
            if (ImGui::IsItemHovered())
            {
                ImGui::SetTooltip("PBR values and albedo only. Custom shaders and other maps are not evaluated.");
            }
        }


        if (Spark::Ui::ReduceMotion())
        {
            Spark::Ui::SecondaryText("Drag to rotate");
        }
        else
        {
            const float width = std::max(Spark::Ui::Em(4.0f), ImGui::GetContentRegionAvail().x - Spark::Ui::Em(5.2f));
            Spark::Ui::SliderWithValue("##PreviewRotSpeed", &m_previewRotationSpeed, 0.0f, 180.0f, "%.0f deg/s", width,
                                       "Preview turntable speed");
        }
    }

    // ========================================================================
    // Default Materials & Parameters
    // ========================================================================

    void MaterialEditorPanel::LoadDefaultMaterials()
    {
        SPARK_LOG_INFO(Spark::LogCategory::Editor, "MaterialEditor: loading default materials");
        m_materials.clear();

        // Standard PBR
        {
            MaterialDefinition mat;
            mat.name = "Standard PBR";
            mat.shaderPath = "Shaders/StandardPBR.hlsl";
            mat.filePath = "Engine/Materials/StandardPBR.spkmat";
            mat.isBuiltIn = true;
            mat.isModified = false;
            PopulateDefaultPBRParameters(mat);
            m_materials.push_back(std::move(mat));
        }

        // Unlit
        {
            MaterialDefinition mat;
            mat.name = "Unlit";
            mat.shaderPath = "Shaders/Unlit.hlsl";
            mat.filePath = "Engine/Materials/Unlit.spkmat";
            mat.isBuiltIn = true;
            mat.isModified = false;

            ShaderParameter color;
            color.name = "baseColor";
            color.displayName = "Base Color";
            color.type = ShaderParamType::Color;
            color.group = "Surface";
            color.floatValues[0] = 1.0f;
            color.floatValues[1] = 1.0f;
            color.floatValues[2] = 1.0f;
            color.floatValues[3] = 1.0f;
            color.tooltip = "Base color of the material";
            mat.parameters.push_back(color);

            ShaderParameter opacity;
            opacity.name = "opacity";
            opacity.displayName = "Opacity";
            opacity.type = ShaderParamType::Float;
            opacity.group = "Surface";
            opacity.floatValues[0] = 1.0f;
            opacity.minValue = 0.0f;
            opacity.maxValue = 1.0f;
            opacity.tooltip = "Overall opacity of the material";
            mat.parameters.push_back(opacity);

            TextureSlot albedoSlot;
            albedoSlot.name = "Albedo";
            albedoSlot.bindSlot = 0;
            mat.textureSlots.push_back(albedoSlot);

            m_materials.push_back(std::move(mat));
        }

        // Transparent
        {
            MaterialDefinition mat;
            mat.name = "Transparent";
            mat.shaderPath = "Shaders/Transparent.hlsl";
            mat.filePath = "Engine/Materials/Transparent.spkmat";
            mat.isBuiltIn = true;
            mat.isModified = false;
            mat.renderState.blendMode = MaterialRenderState::BlendMode::AlphaBlend;
            mat.renderState.depthWrite = false;
            mat.renderState.renderQueue = 3000;

            PopulateDefaultPBRParameters(mat);

            // Override opacity default
            ShaderParameter* opacityParam = mat.FindParameter("opacity");
            if (opacityParam != nullptr)
            {
                opacityParam->floatValues[0] = 0.5f;
            }

            m_materials.push_back(std::move(mat));
        }

        // Emissive
        {
            MaterialDefinition mat;
            mat.name = "Emissive";
            mat.shaderPath = "Shaders/Emissive.hlsl";
            mat.filePath = "Engine/Materials/Emissive.spkmat";
            mat.isBuiltIn = true;
            mat.isModified = false;

            PopulateDefaultPBRParameters(mat);

            // Set emission defaults
            ShaderParameter* emissionColor = mat.FindParameter("emissionColor");
            if (emissionColor != nullptr)
            {
                emissionColor->floatValues[0] = 1.0f;
                emissionColor->floatValues[1] = 0.8f;
                emissionColor->floatValues[2] = 0.3f;
                emissionColor->floatValues[3] = 1.0f;
            }
            ShaderParameter* emissionIntensity = mat.FindParameter("emissionIntensity");
            if (emissionIntensity != nullptr)
            {
                emissionIntensity->floatValues[0] = 5.0f;
            }

            m_materials.push_back(std::move(mat));
        }

        // Toon
        {
            MaterialDefinition mat;
            mat.name = "Toon";
            mat.shaderPath = "Shaders/Toon.hlsl";
            mat.filePath = "Engine/Materials/Toon.spkmat";
            mat.isBuiltIn = true;
            mat.isModified = false;

            ShaderParameter color;
            color.name = "albedoColor";
            color.displayName = "Albedo Color";
            color.type = ShaderParamType::Color;
            color.group = "Surface";
            color.floatValues[0] = 0.9f;
            color.floatValues[1] = 0.3f;
            color.floatValues[2] = 0.3f;
            color.floatValues[3] = 1.0f;
            color.tooltip = "Main color of the toon material";
            mat.parameters.push_back(color);

            ShaderParameter steps;
            steps.name = "shadingSteps";
            steps.displayName = "Shading Steps";
            steps.type = ShaderParamType::Int;
            steps.group = "Toon";
            steps.intValue = 3;
            steps.minValue = 1.0f;
            steps.maxValue = 8.0f;
            steps.tooltip = "Number of discrete shading levels";
            mat.parameters.push_back(steps);

            ShaderParameter outlineWidth;
            outlineWidth.name = "outlineWidth";
            outlineWidth.displayName = "Outline Width";
            outlineWidth.type = ShaderParamType::Float;
            outlineWidth.group = "Toon";
            outlineWidth.floatValues[0] = 0.02f;
            outlineWidth.minValue = 0.0f;
            outlineWidth.maxValue = 0.1f;
            outlineWidth.step = 0.001f;
            outlineWidth.tooltip = "Width of the cel-shading outline";
            mat.parameters.push_back(outlineWidth);

            ShaderParameter outlineColor;
            outlineColor.name = "outlineColor";
            outlineColor.displayName = "Outline Color";
            outlineColor.type = ShaderParamType::Color;
            outlineColor.group = "Toon";
            outlineColor.floatValues[0] = 0.0f;
            outlineColor.floatValues[1] = 0.0f;
            outlineColor.floatValues[2] = 0.0f;
            outlineColor.floatValues[3] = 1.0f;
            outlineColor.tooltip = "Color of the cel-shading outline";
            mat.parameters.push_back(outlineColor);

            TextureSlot albedoSlot;
            albedoSlot.name = "Albedo";
            albedoSlot.bindSlot = 0;
            mat.textureSlots.push_back(albedoSlot);

            TextureSlot rampSlot;
            rampSlot.name = "Shading Ramp";
            rampSlot.bindSlot = 1;
            rampSlot.wrapU = TextureSlot::WrapMode::Clamp;
            rampSlot.wrapV = TextureSlot::WrapMode::Clamp;
            mat.textureSlots.push_back(rampSlot);

            m_materials.push_back(std::move(mat));
        }

        // Water
        {
            MaterialDefinition mat;
            mat.name = "Water";
            mat.shaderPath = "Shaders/Water.hlsl";
            mat.filePath = "Engine/Materials/Water.spkmat";
            mat.isBuiltIn = true;
            mat.isModified = false;
            mat.renderState.blendMode = MaterialRenderState::BlendMode::AlphaBlend;
            mat.renderState.cullMode = MaterialRenderState::CullMode::None;
            mat.renderState.depthWrite = false;
            mat.renderState.renderQueue = 3000;

            ShaderParameter waterColor;
            waterColor.name = "albedoColor";
            waterColor.displayName = "Water Color";
            waterColor.type = ShaderParamType::Color;
            waterColor.group = "Surface";
            waterColor.floatValues[0] = 0.1f;
            waterColor.floatValues[1] = 0.4f;
            waterColor.floatValues[2] = 0.6f;
            waterColor.floatValues[3] = 0.7f;
            waterColor.tooltip = "Base color and opacity of the water surface";
            mat.parameters.push_back(waterColor);

            ShaderParameter waveSpeed;
            waveSpeed.name = "waveSpeed";
            waveSpeed.displayName = "Wave Speed";
            waveSpeed.type = ShaderParamType::Float;
            waveSpeed.group = "Animation";
            waveSpeed.floatValues[0] = 1.0f;
            waveSpeed.minValue = 0.0f;
            waveSpeed.maxValue = 10.0f;
            waveSpeed.tooltip = "Speed of wave animation";
            mat.parameters.push_back(waveSpeed);

            ShaderParameter waveHeight;
            waveHeight.name = "waveHeight";
            waveHeight.displayName = "Wave Height";
            waveHeight.type = ShaderParamType::Float;
            waveHeight.group = "Animation";
            waveHeight.floatValues[0] = 0.2f;
            waveHeight.minValue = 0.0f;
            waveHeight.maxValue = 5.0f;
            waveHeight.tooltip = "Maximum wave displacement height";
            mat.parameters.push_back(waveHeight);

            ShaderParameter fresnel;
            fresnel.name = "fresnelPower";
            fresnel.displayName = "Fresnel Power";
            fresnel.type = ShaderParamType::Float;
            fresnel.group = "Surface";
            fresnel.floatValues[0] = 3.0f;
            fresnel.minValue = 0.0f;
            fresnel.maxValue = 10.0f;
            fresnel.tooltip = "Controls edge transparency falloff";
            mat.parameters.push_back(fresnel);

            TextureSlot normalSlot;
            normalSlot.name = "Normal Map";
            normalSlot.bindSlot = 0;
            mat.textureSlots.push_back(normalSlot);

            TextureSlot foamSlot;
            foamSlot.name = "Foam";
            foamSlot.bindSlot = 1;
            mat.textureSlots.push_back(foamSlot);

            m_materials.push_back(std::move(mat));
        }

        SPARK_LOG_INFO(Spark::LogCategory::Editor, "MaterialEditor: loaded %d default materials",
                       static_cast<int>(m_materials.size()));
    }

    void MaterialEditorPanel::PopulateDefaultPBRParameters(MaterialDefinition& material)
    {
        InitializeStandardPBRParameters(material);
    }

} // namespace SparkEditor
