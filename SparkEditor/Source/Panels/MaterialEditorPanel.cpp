/**
 * @file MaterialEditorPanel.cpp
 * @brief Visual material and shader property editor — core lifecycle and UI
 * @author Spark Engine Team
 * @date 2025
 *
 * Contains: constructor, Initialize, Update, Render, Shutdown, HandleEvent,
 * HasUnsavedChanges,
 * GetSelectedMaterial, RenderToolbar, RenderMaterialList.
 *
 * File loading/saving lives in MaterialEditorFiles.cpp.
 * Parameter/texture editing lives in MaterialEditorParameters.cpp.
 * Preview, render state, and default materials live in MaterialEditorPreview.cpp.
 */

#include "MaterialEditorPanel.h"
#include "MaterialAuthoring.h"
#include "../Core/EditorIcons.h"
#include "../Utils/ImGuiUtils.h"
#include "../../../SparkEngine/Source/Utils/Validate.h"
#include "Utils/FileUtils.h"
#include "Utils/LogMacros.h"
#include <imgui.h>
#include <iostream>
#include <algorithm>
#include <array>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <optional>

#include "SparkUI/Runtime.h"
#include "SparkUI/Widgets.h"

namespace SparkEditor
{

    // ========================================================================
    // Construction / Lifecycle
    // ========================================================================

    MaterialEditorPanel::MaterialEditorPanel() : EditorPanel("Material Editor", "material_editor_panel")
    {
        SetSize(900.0f, 650.0f);
    }

    void MaterialEditorPanel::ResetForProject(const std::string& assets)
    {
        SetTextureRoot(assets);
        LoadDefaultMaterials();
        m_selectedMaterialIndex = m_materials.empty() ? -1 : 0;
        m_searchFilter[0] = '\0';
        std::snprintf(m_draftName, sizeof(m_draftName), "NewMaterial");
        m_draftShader = 0;
        m_reloadDelay = 0.0f;
        SetModified(false);
    }

    bool MaterialEditorPanel::Initialize()
    {
        SPARK_TRACE_ENTER(Spark::LogCategory::Editor);
        SPARK_LOG_INFO(Spark::LogCategory::Editor, "Initializing Material Editor panel");

        SetIcon(ICON_FA_PALETTE);

        PopulateAvailableShaders();

        LoadDefaultMaterials();
        if (m_selectedMaterialIndex < 0 && !m_materials.empty())
        {
            m_selectedMaterialIndex = 0;
        }

        m_isInitialized = true;
        return true;
    }

    void MaterialEditorPanel::PopulateAvailableShaders()
    {
        m_availableShaders.clear();

        // Enumerate the shader tree that actually ships instead of advertising fixed filenames. The staged
        // layout puts shaders next to the executable (bin/<config>/Shaders); a source-tree run finds them
        // under SparkEngine/Shaders. Every entry therefore names a file the engine can load.
        const std::array<std::filesystem::path, 2> roots = {std::filesystem::path("Shaders"),
                                                            std::filesystem::path("SparkEngine/Shaders")};
        for (const auto& root : roots)
        {
            std::error_code rootError;
            if (!std::filesystem::is_directory(root, rootError) || rootError)
            {
                continue;
            }

            std::error_code walkError;
            std::filesystem::recursive_directory_iterator it(
                root, std::filesystem::directory_options::skip_permission_denied, walkError);
            const std::filesystem::recursive_directory_iterator end;
            for (; !walkError && it != end; it.increment(walkError))
            {
                std::error_code entryError;
                if (!it->is_regular_file(entryError) || entryError)
                {
                    continue;
                }
                if (it->path().extension() != ".hlsl")
                {
                    continue;
                }

                // info.path is handed to narrow std::string shader loading. A name the
                // Windows ANSI code page cannot spell has no such path, and
                // path::string() throws for it (which ended the scan): skip it. Name and
                // description are ImGui text, so UTF-8.
                if (!Spark::FileUtils::TryPathToNarrow(it->path()))
                {
                    continue;
                }

                ShaderInfo info;
                info.name = Spark::FileUtils::TryPathToUtf8(it->path().stem()).value_or("?");
                info.path = it->path().generic_string();
                info.description = Spark::FileUtils::TryPathToUtf8(it->path().parent_path()).value_or(info.path);
                m_availableShaders.push_back(std::move(info));
            }

            if (!m_availableShaders.empty())
            {
                break;
            }
        }

        std::sort(m_availableShaders.begin(), m_availableShaders.end(),
                  [](const ShaderInfo& a, const ShaderInfo& b) { return a.name < b.name; });

        if (m_availableShaders.empty())
        {
            SPARK_LOG_WARN(Spark::LogCategory::Editor,
                           "Material Editor found no .hlsl files under Shaders/ or SparkEngine/Shaders; the shader "
                           "picker will be empty");
        }
        else
        {
            SPARK_LOG_INFO(Spark::LogCategory::Editor, "Material Editor found %zu shader(s)",
                           m_availableShaders.size());
        }
    }

    void MaterialEditorPanel::Update(float deltaTime)
    {
        m_reloadDelay -= deltaTime;
        if (m_reloadDelay <= 0.0f)
        {
            m_reloadDelay = 0.75f;
            RefreshSelectedMaterial();
        }
        m_previewYaw = MaterialPreview::AdvanceYaw(m_previewYaw, deltaTime, m_previewRotationSpeed, m_previewRotate,
                                                   Spark::Ui::ReduceMotion());
    }

    void MaterialEditorPanel::Render()
    {
        if (!IsVisible())
        {
            return;
        }

        const bool expanded = BeginPanel();
        SetFocused(expanded && ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows));
        if (expanded)
        {
            RenderToolbar();
            if (!m_materialError.empty())
            {
                Spark::Ui::StatusText(Spark::Ui::Status::Error, "%s", m_materialError.c_str());
            }
            ImGui::Separator();

            // Three-column UE5/Unity Material Workspace:
            // [Material Library (185px)] | [2-Column Parameter Inspector] | [Always-Visible Live PBR Sphere Stage (230px)]
            const float totalW = ImGui::GetContentRegionAvail().x;
            const float listWidth = Spark::Ui::Px(184.0f);
            const bool showDockedPreview = totalW >= Spark::Ui::Px(620.0f);
            const float previewWidth = showDockedPreview ? Spark::Ui::Px(236.0f) : 0.0f;
            const float spacingX = ImGui::GetStyle().ItemSpacing.x;
            const float centerWidth =
                showDockedPreview ? std::max(Spark::Ui::Px(180.0f), totalW - listWidth - previewWidth - spacingX * 2.0f)
                                  : 0.0f;
            const float availableHeight = ImGui::GetContentRegionAvail().y;

            ImGui::BeginChild("MaterialListRegion", ImVec2(listWidth, availableHeight), true);
            RenderMaterialList();
            ImGui::EndChild();

            ImGui::SameLine();

            ImGui::BeginChild("MaterialEditorRegion", ImVec2(centerWidth, availableHeight), true);
            MaterialDefinition* selected = GetSelectedMaterial();
            if (selected != nullptr)
            {
                // Material Identity Card
                {
                    Spark::Ui::ScopedRoleColor nameColour(ImGuiCol_Text, Spark::Ui::Role::AccentText);
                    ImGui::Text("%s  %s", ICON_FA_PALETTE, selected->name.c_str());
                }
                if (selected->isModified)
                {
                    ImGui::SameLine();
                    Spark::Ui::TextRole(Spark::Ui::Role::WarningText, "(unsaved)");
                }
                if (selected->isBuiltIn)
                {
                    ImGui::SameLine();
                    Spark::Ui::Badge("built-in");
                }
                ImGui::Separator();

                RenderShaderSelector();
                ImGui::Separator();

                if (ImGui::BeginTabBar("MaterialTabs"))
                {
                    if (ImGui::BeginTabItem(ICON_FA_SLIDERS " Parameters"))
                    {
                        RenderParameterEditor();
                        ImGui::EndTabItem();
                    }
                    if (ImGui::BeginTabItem(ICON_FA_IMAGE " Textures"))
                    {
                        RenderTextureSlots();
                        ImGui::EndTabItem();
                    }
                    if (ImGui::BeginTabItem(ICON_FA_COG " Render State"))
                    {
                        RenderRenderStateEditor();
                        ImGui::EndTabItem();
                    }
                    if (!showDockedPreview && ImGui::BeginTabItem(ICON_FA_EYE " Preview"))
                    {
                        RenderPreview();
                        ImGui::EndTabItem();
                    }
                    ImGui::EndTabBar();
                }
            }
            else
            {
                Spark::Ui::EmptyState(ICON_FA_PALETTE, "No material selected",
                                      "Select a material from the list or create a new one.");
            }
            ImGui::EndChild();

            if (showDockedPreview)
            {
                ImGui::SameLine();
                ImGui::BeginChild("MaterialLivePreviewDock", ImVec2(previewWidth, availableHeight), true);
                if (selected != nullptr)
                {
                    RenderPreview();
                }
                else
                {
                    Spark::Ui::SecondaryText("No preview active");
                }
                ImGui::EndChild();
            }
        }
        EndPanel();
    }

    void MaterialEditorPanel::Shutdown()
    {
        SPARK_LOG_INFO(Spark::LogCategory::Editor, "Shutting down Material Editor panel");
        m_materials.clear();
        m_availableShaders.clear();
        m_previewAlbedo = {};
        m_previewMesh = {};
        m_selectedMaterialIndex = -1;
        m_isInitialized = false;
        m_searchFilter[0] = '\0';
        m_materialError.clear();
        SetModified(false);
    }

    bool MaterialEditorPanel::HandleEvent(const std::string& eventType, void* eventData)
    {
        if (eventType == "OpenMaterial" && eventData != nullptr)
        {
            const auto* path = static_cast<const std::string*>(eventData);
            OpenMaterial(*path);
            return true;
        }
        if (eventType == "CreateMaterial" && eventData != nullptr)
        {
            const auto* name = static_cast<const std::string*>(eventData);
            return CreateMaterial(*name, "Shaders/StandardPBR.hlsl");
        }
        if (eventType == "SaveMaterial")
        {
            return SaveMaterial();
        }
        if (eventType == "AssetDeleted" && eventData != nullptr)
        {
            const auto* path = static_cast<const std::string*>(eventData);
            auto it = std::find_if(m_materials.begin(), m_materials.end(),
                                   [&](const MaterialDefinition& mat) { return mat.filePath == *path; });
            if (it != m_materials.end())
            {
                if (it->isModified)
                {
                    // External removal must not discard in-memory work, or overwrite a replacement on save.
                    it->pendingFirstSave = true;
                    m_materialError = "The file was removed. Your unsaved material is still in the list.";
                    return true;
                }
                RemoveMaterial(static_cast<int>(std::distance(m_materials.begin(), it)));
                return true;
            }
        }
        return false;
    }

    // ========================================================================
    // Public API
    // ========================================================================

    void MaterialEditorPanel::RemoveMaterial(int index)
    {
        m_materials.erase(m_materials.begin() + index);
        if (m_selectedMaterialIndex == index)
        {
            m_selectedMaterialIndex = -1;
        }
        else if (m_selectedMaterialIndex > index)
        {
            --m_selectedMaterialIndex;
        }
        SetModified(HasUnsavedChanges());
        m_materialError.clear();
        NotifyStateChange();
    }

    bool MaterialEditorPanel::HasUnsavedChanges() const
    {
        for (const auto& mat : m_materials)
        {
            if (mat.isModified)
            {
                return true;
            }
        }
        return false;
    }

    bool MaterialEditorPanel::CanSaveSelection() const
    {
        if (m_selectedMaterialIndex < 0 || static_cast<std::size_t>(m_selectedMaterialIndex) >= m_materials.size())
        {
            return false;
        }
        const auto& selected = m_materials[m_selectedMaterialIndex];
        return selected.isModified && !selected.isBuiltIn;
    }

    // ========================================================================
    // Toolbar
    // ========================================================================

    void MaterialEditorPanel::RenderToolbar()
    {
        // Save button
        const bool canSave = CanSaveSelection();
        if (!canSave)
        {
            ImGui::BeginDisabled();
        }
        if (ImGui::Button(ICON_FA_SAVE " Save"))
        {
            SaveMaterial();
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        {
            ImGui::SetTooltip("Save the current material (Ctrl+S)");
        }
        if (!canSave)
        {
            ImGui::EndDisabled();
        }

        ImGui::SameLine();

        // Create new material button
        if (ImGui::Button(ICON_FA_PLUS " New"))
        {
            ImGui::OpenPopup("CreateMaterialPopup");
        }
        if (ImGui::IsItemHovered())
        {
            ImGui::SetTooltip("Create a new material");
        }

        // Create material popup
        if (ImGui::BeginPopup("CreateMaterialPopup"))
        {
            ImGui::Text(ICON_FA_PALETTE " Create New Material");
            ImGui::Separator();
            if (ImGui::IsWindowAppearing())
            {
                ImGui::SetKeyboardFocusHere();
            }
            constexpr auto nameFlags = ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll;
            const bool enter = ImGui::InputText("Name", m_draftName, sizeof(m_draftName), nameFlags);
            const char* nameError = MaterialNameError(m_draftName);
            if (nameError)
            {
                ImGui::TextWrapped("%s", nameError);
            }

            // The shader list is enumerated from disk, so it can legitimately be empty.
            if (m_availableShaders.empty())
            {
                ImGui::TextWrapped("No shaders found under Shaders/ or SparkEngine/Shaders.");
            }
            else
            {
                if (m_draftShader >= static_cast<int>(m_availableShaders.size()))
                {
                    m_draftShader = 0;
                }

                if (ImGui::BeginCombo("Shader", m_availableShaders[m_draftShader].name.c_str()))
                {
                    for (int i = 0; i < static_cast<int>(m_availableShaders.size()); ++i)
                    {
                        bool isSelected = (i == m_draftShader);
                        if (ImGui::Selectable(m_availableShaders[i].name.c_str(), isSelected))
                        {
                            m_draftShader = i;
                        }
                        if (ImGui::IsItemHovered())
                        {
                            ImGui::SetTooltip("%s", m_availableShaders[i].description.c_str());
                        }
                        if (isSelected)
                        {
                            ImGui::SetItemDefaultFocus();
                        }
                    }
                    ImGui::EndCombo();
                }
            }

            const bool canCreate = !m_availableShaders.empty() && !nameError;
            ImGui::BeginDisabled(!canCreate);
            if ((Spark::Ui::PrimaryButton("Create", Spark::Ui::Px2(120, 0)) || enter) && canCreate &&
                CreateMaterial(m_draftName, m_availableShaders[m_draftShader].path))
            {
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndDisabled();
            ImGui::SameLine();
            if (ImGui::Button("Cancel", Spark::Ui::Px2(120, 0)))
            {
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }

        // Keep preview controls reachable when the editor is docked in a narrow column.
        if (ImGui::GetContentRegionAvail().x > Spark::Ui::Em(26.0f))
            SparkEditor::VerticalSeparator();
        ImGui::TextUnformatted("Shape");
        ImGui::SameLine();
        int shape = static_cast<int>(m_previewShape);
        ImGui::SetNextItemWidth(Spark::Ui::Em(7.0f));
        if (ImGui::Combo("##PreviewShape", &shape, MaterialPreview::kShapes.data(),
                         static_cast<int>(MaterialPreview::kShapes.size())))
            m_previewShape = static_cast<MaterialPreview::Shape>(shape);

        ImGui::SameLine();
        if (ImGui::GetContentRegionAvail().x < Spark::Ui::Em(14.0f))
            ImGui::NewLine();
        ImGui::TextUnformatted("Lighting");
        ImGui::SameLine();
        int lighting = static_cast<int>(m_previewLighting);
        ImGui::SetNextItemWidth(Spark::Ui::Em(9.0f));
        if (ImGui::Combo("##PreviewLighting", &lighting, MaterialPreview::kLights.data(),
                         static_cast<int>(MaterialPreview::kLights.size())))
            m_previewLighting = static_cast<MaterialPreview::Lighting>(lighting);

        ImGui::SameLine();
        if (ImGui::GetContentRegionAvail().x < Spark::Ui::Em(6.0f))
            ImGui::NewLine();
        const bool reduced = Spark::Ui::ReduceMotion();
        ImGui::BeginDisabled(reduced);
        ImGui::Checkbox("Rotate", &m_previewRotate);
        ImGui::EndDisabled();
        if (reduced && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("Reduce Motion is on. Drag the preview to turn it manually.");
    }

    // ========================================================================
    // Material List
    // ========================================================================

    void MaterialEditorPanel::RenderMaterialList()
    {
        ImGui::Text(ICON_FA_PALETTE " Materials");
        ImGui::Separator();

        Spark::Ui::ClearableSearchField("##MaterialSearch", m_searchFilter, sizeof(m_searchFilter),
                                        "Name, shader or path");
        ImGui::Spacing();

        bool anyVisible = false;
        for (int i = 0; i < static_cast<int>(m_materials.size()); ++i)
        {
            const auto& mat = m_materials[i];
            if (!MatchesMaterialSearch(mat, m_searchFilter))
            {
                continue;
            }
            anyVisible = true;

            // Build display label with generous left inset for the accent bar + inline color swatch dot
            std::string label = "      " + mat.name;
            if (mat.isModified)
            {
                label += " *";
            }

            const bool isSelected = (m_selectedMaterialIndex == i);
            const float rowHeight = ImGui::GetTextLineHeight() + Spark::Ui::Px(8.0f);
            ImGui::PushID(i);
            ImGui::PushStyleColor(ImGuiCol_Header, Spark::Ui::ColV(Spark::Ui::Role::SurfaceSelected));
            ImGui::PushStyleColor(ImGuiCol_HeaderHovered, Spark::Ui::ColV(Spark::Ui::Role::SurfaceHover));
            ImGui::PushStyleColor(ImGuiCol_HeaderActive, Spark::Ui::ColV(Spark::Ui::Role::SurfaceSelected));
            if (ImGui::Selectable(label.c_str(), isSelected, ImGuiSelectableFlags_None, ImVec2(0.0f, rowHeight)))
            {
                m_selectedMaterialIndex = i;
                m_materialError.clear();
            }
            ImGui::PopStyleColor(3);
            {
                const ImVec2 rMin = ImGui::GetItemRectMin();
                const ImVec2 rMax = ImGui::GetItemRectMax();
                ImDrawList* dl = ImGui::GetWindowDrawList();

                if (isSelected)
                {
                    dl->AddRect(rMin, rMax, Spark::Ui::Col(Spark::Ui::Role::AccentFill, 0.72f), Spark::Ui::Px(3.0f));
                    dl->AddRectFilled(rMin, ImVec2(rMin.x + Spark::Ui::Px(3.0f), rMax.y),
                                      Spark::Ui::Col(Spark::Ui::Role::AccentFill), Spark::Ui::Px(2.0f),
                                      ImDrawFlags_RoundCornersLeft);
                }

                float sr = 0.78f;
                float sg = 0.78f;
                float sb = 0.80f;
                for (const auto& p : mat.parameters)
                {
                    if (p.name == "albedoColor" || p.name == "baseColor")
                    {
                        sr = std::clamp(p.floatValues[0], 0.0f, 1.0f);
                        sg = std::clamp(p.floatValues[1], 0.0f, 1.0f);
                        sb = std::clamp(p.floatValues[2], 0.0f, 1.0f);
                        break;
                    }
                }
                const ImVec2 dotCenter(rMin.x + Spark::Ui::Px(13.0f), (rMin.y + rMax.y) * 0.5f);
                const float dotR = Spark::Ui::Px(4.5f);
                dl->AddCircleFilled(dotCenter, dotR,
                                    IM_COL32(static_cast<int>(sr * 255.0f), static_cast<int>(sg * 255.0f),
                                             static_cast<int>(sb * 255.0f), 255),
                                    14);
                dl->AddCircle(dotCenter, dotR, Spark::Ui::Col(Spark::Ui::Role::BorderStrong, 0.85f), 14);
            }
            ImGui::PopID();

            // Finish using the borrowed row before any action that may reallocate the library.
            if (ImGui::BeginPopupContextItem())
            {
                const bool duplicate = ImGui::MenuItem(ICON_FA_COPY " Duplicate");
                bool remove = false;
                if (!mat.isBuiltIn && mat.isModified)
                {
                    if (ImGui::BeginMenu(ICON_FA_TRASH " Remove from list"))
                    {
                        remove = ImGui::MenuItem("Discard unsaved changes and remove");
                        ImGui::EndMenu();
                    }
                }
                else if (!mat.isBuiltIn)
                {
                    remove = ImGui::MenuItem(ICON_FA_TRASH " Remove from list");
                }
                const bool save = ImGui::MenuItem(ICON_FA_SAVE " Save", nullptr, false,
                                                  mat.isModified && !mat.isBuiltIn);
                ImGui::EndPopup();

                if (duplicate)
                {
                    MaterialDefinition copy = mat;
                    copy.name = MaterialNameError(mat.name) ? "Material (Copy)" : mat.name + " (Copy)";
                    AddDraft(std::move(copy));
                    break;
                }
                if (remove)
                {
                    RemoveMaterial(i);
                    break;
                }
                if (save)
                {
                    m_selectedMaterialIndex = i;
                    SaveMaterial();
                    break;
                }
            }

            if (ImGui::IsItemHovered())
            {
                ImGui::BeginTooltip();
                ImGui::Text("Shader: %s", mat.shaderPath.c_str());
                ImGui::Text("Path: %s", mat.filePath.c_str());
                ImGui::Text("Parameters: %d", static_cast<int>(mat.parameters.size()));
                ImGui::Text("Textures: %d", static_cast<int>(mat.textureSlots.size()));
                ImGui::EndTooltip();
            }
        }
        if (!anyVisible && m_searchFilter[0] != '\0' &&
            Spark::Ui::EmptyState(ICON_FA_SEARCH, "No matching materials", "Try a different name, shader or path.",
                                  "Clear search"))
        {
            m_searchFilter[0] = '\0';
        }
    }

    // ========================================================================
    // Utility
    // ========================================================================

    MaterialDefinition* MaterialEditorPanel::GetSelectedMaterial()
    {
        if (m_selectedMaterialIndex >= 0 && m_selectedMaterialIndex < static_cast<int>(m_materials.size()))
        {
            return &m_materials[m_selectedMaterialIndex];
        }
        return nullptr;
    }

} // namespace SparkEditor
