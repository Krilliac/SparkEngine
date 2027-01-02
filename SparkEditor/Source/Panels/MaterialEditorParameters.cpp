/**
 * @file MaterialEditorParameters.cpp
 * @brief Parameter and texture editing for the material editor
 * @author Spark Engine Team
 * @date 2025
 *
 * Contains: RenderShaderSelector, RenderParameterEditor, RenderParameterGroup,
 * RenderFloatParam, RenderVectorParam, RenderColorParam, RenderBoolParam,
 * RenderTextureParam, RenderTextureSlots, RenderTextureSlotEditor.
 */

#include "MaterialEditorPanel.h"
#include "MaterialEditorParameters.h"
#include "AssetBrowserPathUtils.h"
#include <filesystem>
#include "../Core/EditorIcons.h"
#include "Utils/ContainerUtils.h"
#include "Utils/LogMacros.h"
#include <imgui.h>
#include <algorithm>
#include <iostream>

#include "SparkUI/Runtime.h"
#include "SparkUI/Widgets.h"

namespace SparkEditor
{

    // ========================================================================
    // Shader Selector
    // ========================================================================

    void MaterialEditorPanel::RenderShaderSelector()
    {
        MaterialDefinition* selected = GetSelectedMaterial();
        if (selected == nullptr)
        {
            return;
        }

        ImGui::Text(ICON_FA_CODE " Shader");
        ImGui::SameLine();

        // Find current shader index
        int currentShaderIndex = -1;
        for (int i = 0; i < static_cast<int>(m_availableShaders.size()); ++i)
        {
            if (m_availableShaders[i].path == selected->shaderPath)
            {
                currentShaderIndex = i;
                break;
            }
        }

        const char* currentName = (currentShaderIndex >= 0) ? m_availableShaders[currentShaderIndex].name.c_str()
                                                            : selected->shaderPath.c_str();

        ImGui::SetNextItemWidth(-1.0f);
        if (selected->isBuiltIn)
        {
            ImGui::BeginDisabled();
        }
        if (ImGui::BeginCombo("##ShaderCombo", currentName))
        {
            for (int i = 0; i < static_cast<int>(m_availableShaders.size()); ++i)
            {
                bool isSelected = (i == currentShaderIndex);
                if (ImGui::Selectable(m_availableShaders[i].name.c_str(), isSelected))
                {
                    SPARK_LOG_INFO(Spark::LogCategory::Editor, "MaterialEditor: shader changed to '%s'",
                                   m_availableShaders[i].name.c_str());
                    selected->shaderPath = m_availableShaders[i].path;
                    selected->isModified = true;
                    SetModified(true);
                }
                if (ImGui::IsItemHovered())
                {
                    ImGui::SetTooltip("%s\n%s", m_availableShaders[i].description.c_str(),
                                      m_availableShaders[i].path.c_str());
                }
                if (isSelected)
                {
                    ImGui::SetItemDefaultFocus();
                }
            }
            ImGui::EndCombo();
        }
        if (selected->isBuiltIn)
        {
            ImGui::EndDisabled();
        }
    }

    // ========================================================================
    // Parameter Editor
    // ========================================================================

    void MaterialEditorPanel::RenderParameterEditor()
    {
        MaterialDefinition* selected = GetSelectedMaterial();
        if (selected == nullptr)
        {
            return;
        }

        if (selected->isBuiltIn)
        {
            Spark::Ui::TextRole(Spark::Ui::Role::WarningText, ICON_FA_LOCK " Built-in material (read-only)");
            ImGui::Spacing();
        }

        const auto summary = SummarizeMaterialChannels(*selected);
        Spark::Ui::StatusText(summary.validParameters ? Spark::Ui::Status::Success : Spark::Ui::Status::Error, "%s",
                              summary.validParameters ? "PBR parameters valid" : "Invalid PBR parameters");
        Spark::Ui::SecondaryText("%s | %s | %zu texture channels", summary.metallic ? "Metal" : "Dielectric",
                                 summary.emissive ? "Emissive" : "Emission off", summary.assignedTextures);
        ImGui::BeginDisabled(selected->isBuiltIn);
        static constexpr const char* presetNames[] = {"Dielectric", "Polished Metal", "Emissive"};
        for (int preset = 0; preset < 3; ++preset)
        {
            const auto& style = ImGui::GetStyle();
            const float width = ImGui::CalcTextSize(presetNames[preset]).x + 2 * style.FramePadding.x;
            if (preset > 0 && ImGui::GetItemRectMax().x + style.ItemSpacing.x + width <=
                                  ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x)
            {
                ImGui::SameLine();
            }
            if (ImGui::Button(presetNames[preset]) &&
                ApplyPbrParameters(*selected, PbrPreset(static_cast<MaterialPreset>(preset))))
            {
                if (preset == static_cast<int>(MaterialPreset::Emissive))
                {
                    if (auto* emission = selected->FindParameter("emissionColor");
                        emission != nullptr && emission->type == ShaderParamType::Color)
                    {
                        std::fill_n(emission->floatValues, 4, 1.0f);
                    }
                }
                SetModified(true);
            }
        }
        ImGui::EndDisabled();
        ImGui::Spacing();

        // Group parameters by their group name
        std::unordered_map<std::string, std::vector<ShaderParameter*>> groups;
        std::vector<std::string> groupOrder;

        for (auto& param : selected->parameters)
        {
            const std::string& group = param.group.empty() ? "General" : param.group;
            if (!Spark::ContainerUtils::Contains(groups, group))
            {
                groupOrder.push_back(group);
            }
            groups[group].push_back(&param);
        }

        for (const auto& groupName : groupOrder)
        {
            auto& params = groups[groupName];
            RenderParameterGroup(groupName, params);
        }
    }

    void MaterialEditorPanel::RenderParameterGroup(const std::string& groupName, std::vector<ShaderParameter*>& params)
    {
        if (Spark::Ui::SectionHeader(groupName.c_str()))
        {
            MaterialDefinition* selected = GetSelectedMaterial();
            const bool isReadOnly = (selected != nullptr && selected->isBuiltIn);

            if (isReadOnly)
            {
                ImGui::BeginDisabled();
            }

            if (Spark::Ui::BeginPropertyGrid(("##MatGrid_" + groupName).c_str(), 0.34f, 8.5f))
            {
                for (auto* param : params)
                {
                    ImGui::PushID(param->name.c_str());
                    const char* tip = param->tooltip.empty() ? nullptr : param->tooltip.c_str();
                    Spark::Ui::PropertyLabel(param->displayName.c_str(), tip);

                    switch (param->type)
                    {
                    case ShaderParamType::Float:
                        RenderFloatParam(*param);
                        break;
                    case ShaderParamType::Float2:
                    case ShaderParamType::Float3:
                    case ShaderParamType::Float4:
                        RenderVectorParam(*param);
                        break;
                    case ShaderParamType::Color:
                        RenderColorParam(*param);
                        break;
                    case ShaderParamType::Bool:
                        RenderBoolParam(*param);
                        break;
                    case ShaderParamType::Texture2D:
                    case ShaderParamType::TextureCube:
                        RenderTextureParam(*param);
                        break;
                    case ShaderParamType::Int:
                    {
                        int minVal = static_cast<int>(param->minValue);
                        int maxVal = static_cast<int>(param->maxValue);
                        if (ImGui::SliderInt("##val", &param->intValue, minVal, maxVal))
                        {
                            if (selected != nullptr)
                            {
                                selected->isModified = true;
                                SetModified(true);
                            }
                        }
                        break;
                    }
                    case ShaderParamType::Matrix4x4:
                        Spark::Ui::SecondaryText("[4x4 Matrix]");
                        break;
                    }

                    if (tip != nullptr && ImGui::IsItemHovered())
                    {
                        ImGui::SetTooltip("%s", tip);
                    }

                    ImGui::PopID();
                }
                Spark::Ui::EndPropertyGrid();
            }

            if (isReadOnly)
            {
                ImGui::EndDisabled();
            }
        }
    }

    void MaterialEditorPanel::RenderFloatParam(ShaderParameter& param)
    {
        MaterialDefinition* selected = GetSelectedMaterial();
        const float avail = ImGui::GetContentRegionAvail().x;
        const float trackW = std::max(Spark::Ui::Em(4.5f), avail - Spark::Ui::Em(4.4f));
        if (Spark::Ui::SliderWithValue("##fval", &param.floatValues[0], param.minValue, param.maxValue, "%.3f", trackW))
        {
            if (selected != nullptr)
            {
                selected->isModified = true;
                SetModified(true);
            }
        }
    }

    void MaterialEditorPanel::RenderVectorParam(ShaderParameter& param)
    {
        MaterialDefinition* selected = GetSelectedMaterial();
        bool changed = false;

        switch (param.type)
        {
        case ShaderParamType::Float2:
            changed = ImGui::SliderFloat2("##v2", param.floatValues, param.minValue, param.maxValue, "%.3f");
            break;
        case ShaderParamType::Float3:
            changed = ImGui::SliderFloat3("##v3", param.floatValues, param.minValue, param.maxValue, "%.3f");
            break;
        case ShaderParamType::Float4:
            changed = ImGui::SliderFloat4("##v4", param.floatValues, param.minValue, param.maxValue, "%.3f");
            break;
        default:
            break;
        }

        if (changed && selected != nullptr)
        {
            selected->isModified = true;
            SetModified(true);
        }
    }

    void MaterialEditorPanel::RenderColorParam(ShaderParameter& param)
    {
        MaterialDefinition* selected = GetSelectedMaterial();

        ImGuiColorEditFlags flags = ImGuiColorEditFlags_AlphaBar | ImGuiColorEditFlags_AlphaPreviewHalf |
                                    ImGuiColorEditFlags_PickerHueWheel | ImGuiColorEditFlags_Float;
        if (param.isHDR)
        {
            flags |= ImGuiColorEditFlags_HDR;
        }

        if (ImGui::ColorEdit4("##c4", param.floatValues, flags))
        {
            if (selected != nullptr)
            {
                selected->isModified = true;
                SetModified(true);
            }
        }
    }

    void MaterialEditorPanel::RenderBoolParam(ShaderParameter& param)
    {
        MaterialDefinition* selected = GetSelectedMaterial();

        if (ImGui::Checkbox("##bval", &param.boolValue))
        {
            if (selected != nullptr)
            {
                selected->isModified = true;
                SetModified(true);
            }
        }
    }

    void MaterialEditorPanel::RenderTextureParam(ShaderParameter& param)
    {
        MaterialDefinition* selected = GetSelectedMaterial();

        // Texture path input with browse button
        char pathBuf[256] = {};
        std::copy(param.texturePath.begin(),
                  param.texturePath.begin() +
                      std::min(param.texturePath.size(), static_cast<size_t>(sizeof(pathBuf) - 1)),
                  pathBuf);

        ImGui::SetNextItemWidth(std::max(Spark::Ui::Em(4.0f), ImGui::GetContentRegionAvail().x - Spark::Ui::Px(36.0f)));
        std::string inputId = "##TexPath_" + param.name;
        if (ImGui::InputText(inputId.c_str(), pathBuf, sizeof(pathBuf)))
        {
            param.texturePath = pathBuf;
            if (selected != nullptr)
            {
                selected->isModified = true;
                SetModified(true);
            }
        }

        ImGui::SameLine();
        std::string browseId = ICON_FA_FOLDER "##Browse_" + param.name;
        if (ImGui::Button(browseId.c_str()))
        {
            SPARK_LOG_DEBUG(Spark::LogCategory::Editor, "MaterialEditor: browse texture for '%s'", param.name.c_str());
            ImGui::OpenPopup(("TexBrowse_" + param.name).c_str());
        }
        if (ImGui::IsItemHovered())
        {
            ImGui::SetTooltip("Browse for texture asset");
        }

        // Texture selection popup
        if (ImGui::BeginPopup(("TexBrowse_" + param.name).c_str()))
        {
            ImGui::Text(ICON_FA_IMAGE " Select Texture for '%s'", param.displayName.c_str());
            ImGui::Separator();

            // Show current path
            if (!param.texturePath.empty())
            {
                Spark::Ui::KeyValue("Current:", "%s", param.texturePath.c_str());
            }
            else
            {
                Spark::Ui::StatusText(Spark::Ui::Status::Warning, "No texture assigned");
            }

            ImGui::Separator();

            // Common texture paths as quick-select options
            const char* commonTextures[] = {
                "Textures/Default/white.png",
                "Textures/Default/black.png",
                "Textures/Default/normal.png",
                "Textures/Default/checkerboard.png",
            };

            ImGui::Text("Default Textures:");
            for (const char* tex : commonTextures)
            {
                if (ImGui::Selectable(tex, param.texturePath == tex))
                {
                    param.texturePath = tex;
                    if (selected != nullptr)
                    {
                        selected->isModified = true;
                        SetModified(true);
                    }
                }
            }

            ImGui::Separator();
            if (ImGui::Button("Clear Texture"))
            {
                param.texturePath.clear();
                if (selected != nullptr)
                {
                    selected->isModified = true;
                    SetModified(true);
                }
                ImGui::CloseCurrentPopup();
            }

            ImGui::EndPopup();
        }
    }

    // ========================================================================
    // Texture Slots
    // ========================================================================

    void MaterialEditorPanel::RenderTextureSlots()
    {
        MaterialDefinition* selected = GetSelectedMaterial();
        if (selected == nullptr)
        {
            return;
        }

        ImGui::Text(ICON_FA_IMAGE " Texture Slots (%d)", static_cast<int>(selected->textureSlots.size()));
        ImGui::Separator();
        ImGui::Spacing();

        if (selected->isBuiltIn)
        {
            ImGui::BeginDisabled();
        }

        for (auto& slot : selected->textureSlots)
        {
            ImGui::PushID(slot.name.c_str());
            RenderTextureSlotEditor(slot);
            ImGui::PopID();
            ImGui::Spacing();
        }

        if (selected->isBuiltIn)
        {
            ImGui::EndDisabled();
        }
    }

    // File references may include the Assets/ prefix. Never fall back to the process's
    // current directory when a project closes or has no usable texture root.
    static MaterialTextureHealth InspectTexture(std::string_view assets, std::string_view reference)
    {
        namespace fs = std::filesystem;
        if (assets.empty() || !IsMaterialTexturePathSafe(reference))
        {
            return ClassifyMaterialTexture(reference, false, 0);
        }
        std::string local(reference);
        std::replace(local.begin(), local.end(), '\\', '/');
        if (local.starts_with("Assets/"))
        {
            local.erase(0, 7);
        }
        const auto root = AssetBrowserDetail::PathFromUtf8(assets);
        const auto relative = AssetBrowserDetail::PathFromUtf8(local);
        const auto path = root / relative;
        if (relative.empty() || !AssetBrowserDetail::IsConfinedAssetPath(root, path))
        {
            return MaterialTextureHealth::UnsafePath;
        }
        std::error_code error;
        if (!fs::is_regular_file(path, error) || error)
        {
            return MaterialTextureHealth::Missing;
        }
        const auto bytes = fs::file_size(path, error);
        return ClassifyMaterialTexture(reference, !error, bytes);
    }

    void MaterialEditorPanel::RenderTextureSlotEditor(TextureSlot& slot)
    {
        MaterialDefinition* selected = GetSelectedMaterial();

        if (ImGui::GetTime() >= m_nextTextureRefresh)
        {
            m_textureHealth.clear();
            m_nextTextureRefresh = ImGui::GetTime() + 1.0;
        }
        const auto [it, inserted] = m_textureHealth.try_emplace(slot.texturePath);
        if (inserted)
        {
            it->second = InspectTexture(m_textureRoot, slot.texturePath);
        }
        const auto health = it->second;
        const auto status = health == MaterialTextureHealth::Ready        ? Spark::Ui::Status::Success
                            : health == MaterialTextureHealth::Unassigned ? Spark::Ui::Status::Neutral
                                                                          : Spark::Ui::Status::Warning;
        Spark::Ui::StatusText(status, "%s", MaterialTextureHealthLabel(health));

        // Collapsing header for each slot
        std::string headerLabel = slot.name + " (Slot " + std::to_string(slot.bindSlot) + ")";
        if (slot.isAssigned)
        {
            headerLabel = ICON_FA_CHECK " " + headerLabel;
        }
        else
        {
            headerLabel = ICON_FA_TIMES " " + headerLabel;
        }

        if (Spark::Ui::SectionHeader(headerLabel.c_str(), nullptr, false))
        {
            ImGui::Indent(Spark::Ui::Px(8.0f));

            // Texture path
            char pathBuf[256] = {};
            std::copy(slot.texturePath.begin(),
                      slot.texturePath.begin() +
                          std::min(slot.texturePath.size(), static_cast<size_t>(sizeof(pathBuf) - 1)),
                      pathBuf);

            ImGui::Text("Texture:");
            ImGui::SameLine();
            ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - Spark::Ui::Px(70.0f));
            if (ImGui::InputText("##SlotTexture", pathBuf, sizeof(pathBuf)))
            {
                slot.texturePath = pathBuf;
                slot.isAssigned = !slot.texturePath.empty();
                if (selected != nullptr)
                {
                    selected->isModified = true;
                    SetModified(true);
                }
            }
            ImGui::SameLine();
            if (ImGui::Button(ICON_FA_FOLDER "##SlotBrowse"))
            {
                SPARK_LOG_DEBUG(Spark::LogCategory::Editor, "MaterialEditor: browse texture for slot '%s'",
                                slot.name.c_str());
            }

            // Clear button
            if (slot.isAssigned)
            {
                ImGui::SameLine();
                if (ImGui::Button(ICON_FA_TIMES "##SlotClear"))
                {
                    slot.texturePath.clear();
                    slot.isAssigned = false;
                    if (selected != nullptr)
                    {
                        selected->isModified = true;
                        SetModified(true);
                    }
                }
                if (ImGui::IsItemHovered())
                {
                    ImGui::SetTooltip("Clear texture assignment");
                }
            }

            // Filter mode
            const char* filterNames[] = {"Point", "Bilinear", "Trilinear", "Anisotropic"};
            int currentFilter = static_cast<int>(slot.filter);
            ImGui::SetNextItemWidth(Spark::Ui::Px(150.0f));
            if (ImGui::Combo("Filter", &currentFilter, filterNames, 4))
            {
                slot.filter = static_cast<TextureSlot::FilterMode>(currentFilter);
                if (selected != nullptr)
                {
                    selected->isModified = true;
                    SetModified(true);
                }
            }

            // Wrap modes
            const char* wrapNames[] = {"Repeat", "Clamp", "Mirror", "Border"};
            int currentWrapU = static_cast<int>(slot.wrapU);
            int currentWrapV = static_cast<int>(slot.wrapV);

            ImGui::SetNextItemWidth(Spark::Ui::Px(150.0f));
            if (ImGui::Combo("Wrap U", &currentWrapU, wrapNames, 4))
            {
                slot.wrapU = static_cast<TextureSlot::WrapMode>(currentWrapU);
                if (selected != nullptr)
                {
                    selected->isModified = true;
                    SetModified(true);
                }
            }

            ImGui::SetNextItemWidth(Spark::Ui::Px(150.0f));
            if (ImGui::Combo("Wrap V", &currentWrapV, wrapNames, 4))
            {
                slot.wrapV = static_cast<TextureSlot::WrapMode>(currentWrapV);
                if (selected != nullptr)
                {
                    selected->isModified = true;
                    SetModified(true);
                }
            }

            // Tiling and offset
            if (ImGui::DragFloat2("Tiling", &slot.tilingU, 0.01f, 0.01f, 100.0f, "%.2f"))
            {
                if (selected != nullptr)
                {
                    selected->isModified = true;
                    SetModified(true);
                }
            }
            if (ImGui::DragFloat2("Offset", &slot.offsetU, 0.01f, -10.0f, 10.0f, "%.3f"))
            {
                if (selected != nullptr)
                {
                    selected->isModified = true;
                    SetModified(true);
                }
            }

            ImGui::Unindent(Spark::Ui::Px(8.0f));
        }
    }

} // namespace SparkEditor
