/**
 * @file PrefabEditorPanel.cpp
 * @brief Implementation of the prefab editor panel
 * @author Spark Engine Team
 * @date 2025
 */

#include "PrefabEditorPanel.h"
#include "../Prefabs/PrefabAuthoring.h"
#include "SparkUI/TextFilter.h"
#include "../Core/EditorIcons.h"
#include "Utils/LogMacros.h"
#include "../../../SparkEngine/Source/Utils/Validate.h"
#include <imgui.h>
#include <algorithm>
#include <cstdio>

#include "SparkUI/Runtime.h"
#include "SparkUI/Widgets.h"

namespace SparkEditor
{

    PrefabEditorPanel::PrefabEditorPanel(PrefabManager* prefabManager, EditorDocument* document)
        : EditorPanel("Prefab Editor", "PrefabEditor"), m_prefabManager(prefabManager), m_document(document)
    {
    }

    bool PrefabEditorPanel::Initialize()
    {
        SPARK_TRACE_ENTER(Spark::LogCategory::Editor);
        SPARK_LOG_INFO(Spark::LogCategory::Editor, "PrefabEditorPanel initialized");
        m_isInitialized = true;
        return true;
    }

    void PrefabEditorPanel::Update(float /*deltaTime*/) {}

    void PrefabEditorPanel::Render()
    {
        if (!m_isVisible)
        {
            return;
        }

        if (!BeginPanel())
        {
            EndPanel();
            return;
        }

        RenderToolbar();
        if (!m_status.empty())
        {
            ImGui::TextWrapped("%s", m_status.c_str());
        }
        ImGui::Separator();

        // Split view: prefab list on left, inspector on right
        const float width = ImGui::GetContentRegionAvail().x;
        const bool stacked = width < Spark::Ui::Px(520.f);
        const auto listSize =
            stacked ? ImVec2(0.f, ImGui::GetTextLineHeightWithSpacing() * 5.f) : ImVec2(width * .35f, 0.f);
        ImGui::BeginChild("PrefabList", listSize, true);
        RenderPrefabList();
        ImGui::EndChild();
        if (!stacked)
        {
            ImGui::SameLine();
        }
        ImGui::BeginChild("PrefabInspector", ImVec2(0, 0), true);
        RenderPrefabInspector();
        ImGui::EndChild();

        // Create dialog popup
        if (m_showCreateDialog)
        {
            ImGui::OpenPopup("Create Prefab");
            m_showCreateDialog = false;
            m_createDialogActive = true;
            m_dialogError.clear();
            m_newPrefabName[0] = '\0';
            if (m_fromSelection && m_document->GetSelectedEntity() != entt::null)
            {
                const auto* label =
                    m_document->GetWorld()->GetComponent<::NameComponent>(m_document->GetSelectedEntity());
                if (label && label->name.size() < sizeof(m_newPrefabName))
                {
                    std::copy(label->name.begin(), label->name.end(), m_newPrefabName);
                    m_newPrefabName[label->name.size()] = '\0';
                }
            }
        }

        if (ImGui::BeginPopupModal("Create Prefab", &m_createDialogActive, ImGuiWindowFlags_AlwaysAutoResize))
        {
            ImGui::TextUnformatted(m_fromSelection ? "Save one standalone entity in the project's Prefabs folder."
                                                   : "Create an empty template. Save it to keep it in the project.");
            ImGui::InputText("Name", m_newPrefabName, sizeof(m_newPrefabName));
            if (!m_dialogError.empty())
            {
                ImGui::TextWrapped("%s", m_dialogError.c_str());
            }

            if (Spark::Ui::PrimaryButton(m_fromSelection ? "Save Prefab" : "Create", Spark::Ui::Px2(120, 0)))
            {
                bool created = false;
                if (m_fromSelection)
                {
                    created = PrefabTools::SaveSelection(*m_prefabManager, *m_document, m_newPrefabName, m_dialogError);
                }
                else if (!PrefabProjectFiles::ValidName(m_newPrefabName) ||
                         !m_prefabManager->CreateEmptyPrefab(m_newPrefabName))
                {
                    m_dialogError = "Choose a new, portable file name.";
                }
                else
                {
                    created = true;
                }
                if (created)
                {
                    m_selectedPrefab = m_newPrefabName;
                    m_searchFilter.clear();
                    m_status = m_fromSelection ? "Saved Prefabs/" + m_selectedPrefab + ".sparkprefab" : "";
                    ImGui::CloseCurrentPopup();
                }
            }
            ImGui::SameLine();
            if (ImGui::Button("Cancel", Spark::Ui::Px2(120, 0)))
            {
                m_newPrefabName[0] = '\0';
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }

        EndPanel();
    }

    void PrefabEditorPanel::Shutdown() {}

    void PrefabEditorPanel::ResetForProject()
    {
        m_selectedPrefab.clear();
        m_componentToRemove.clear();
        m_searchFilter.clear();
        m_newPrefabName[0] = '\0';
        m_showCreateDialog = m_createDialogActive = m_fromSelection = false;
        m_dialogError.clear();
        m_status.clear();
    }

    void PrefabEditorPanel::RenderToolbar()
    {
        const auto fitNext = [](const char* label)
        {
            const float required =
                ImGui::CalcTextSize(label).x + ImGui::GetStyle().FramePadding.x * 2.f + ImGui::GetStyle().ItemSpacing.x;
            const float right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
            if (ImGui::GetItemRectMax().x + required <= right)
            {
                ImGui::SameLine();
            }
        };
        ImGui::BeginDisabled(!m_prefabManager);
        if (ImGui::Button(ICON_FA_PLUS " New"))
        {
            m_fromSelection = false;
            m_showCreateDialog = true;
        }
        ImGui::EndDisabled();
        const bool hasProject = m_prefabManager && !m_prefabManager->GetProjectPrefabDirectory().empty();
        fitNext("From Selection");
        ImGui::BeginDisabled(!hasProject || !m_document || m_document->GetSelectionCount() != 1);
        if (ImGui::Button("From Selection"))
        {
            m_fromSelection = true;
            m_showCreateDialog = true;
        }
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        {
            ImGui::SetTooltip("Open a project and select one entity without a parent or children.");
        }
        fitNext(ICON_FA_SAVE " Save");

        bool hasSelection =
            !m_selectedPrefab.empty() && m_prefabManager && m_prefabManager->GetPrefab(m_selectedPrefab);

        ImGui::BeginDisabled(!hasSelection);
        if (ImGui::Button(ICON_FA_SAVE " Save"))
        {
            m_status = m_prefabManager->SavePrefab(m_selectedPrefab)
                           ? "Saved Prefabs/" + m_selectedPrefab + ".sparkprefab"
                           : "Could not save. Check the project, file name and console.";
        }
        fitNext(ICON_FA_COPY " Duplicate");

        if (ImGui::Button(ICON_FA_COPY " Duplicate"))
        {
            const auto* source = m_prefabManager->GetPrefab(m_selectedPrefab);
            std::string newName = m_selectedPrefab + " (Copy)";
            for (size_t n = 2; m_prefabManager->GetPrefab(newName); ++n)
            {
                newName = m_selectedPrefab + " (Copy " + std::to_string(n) + ")";
            }
            if (source && PrefabProjectFiles::ValidName(newName))
            {
                if (auto* duplicate = m_prefabManager->CreateEmptyPrefab(newName))
                {
                    for (const auto& comp : source->GetComponents())
                    {
                        duplicate->AddComponent(comp);
                    }
                    m_selectedPrefab = newName;
                    m_status = "Save the copy to keep it in the project.";
                }
            }
            else
            {
                m_status = "The copy needs a shorter, portable name.";
            }
        }
        fitNext(ICON_FA_CUBE " Instantiate");

        ImGui::BeginDisabled(!hasProject || !m_document || !m_document->GetWorld());
        if (ImGui::Button(ICON_FA_CUBE " Instantiate"))
        {
            if (PrefabTools::Instantiate(*m_prefabManager, *m_document, m_selectedPrefab, m_status))
            {
                m_status = "Selected a new instance at its saved transform. Move it to separate overlapping objects.";
            }
        }
        ImGui::EndDisabled();
        fitNext(ICON_FA_TRASH " Delete");

        if (Spark::Ui::DangerButton(ICON_FA_TRASH " Delete"))
        {
            if (m_prefabManager)
            {
                SPARK_LOG_INFO(Spark::LogCategory::Editor, "PrefabEditorPanel: deleting prefab '%s'",
                               m_selectedPrefab.c_str());
                m_prefabManager->DeletePrefab(m_selectedPrefab);
                m_status = "Removed from the library. Saved files are unchanged.";
                m_selectedPrefab.clear();
            }
        }
        ImGui::EndDisabled();

        // Search filter
        if (ImGui::GetItemRectMax().x + Spark::Ui::Px(185.f) <=
            ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x)
        {
            ImGui::SameLine();
        }
        char filterBuf[128] = {};
        if (m_searchFilter.size() < sizeof(filterBuf))
        {
            std::copy(m_searchFilter.begin(), m_searchFilter.end(), filterBuf);
        }
        if (Spark::Ui::SearchField("PrefabFilter", filterBuf, sizeof(filterBuf), "Filter..."))
        {
            m_searchFilter = filterBuf;
        }
    }

    void PrefabEditorPanel::RenderPrefabList()
    {
        if (!m_prefabManager)
        {
            Spark::Ui::UnavailableFeature("Prefab library", "No prefab manager is attached to this panel.");
            return;
        }

        char countLabel[64];
        std::snprintf(countLabel, sizeof(countLabel), ICON_FA_CUBE " Prefabs (%zu)", m_prefabManager->GetPrefabCount());
        Spark::Ui::SubHeader(countLabel);

        auto names = m_prefabManager->GetPrefabNames();
        for (const auto& name : names)
        {
            if (!m_searchFilter.empty() && !Spark::Ui::ContainsIgnoreCase(name, m_searchFilter))
            {
                continue;
            }

            bool isSelected = (name == m_selectedPrefab);
            const auto* prefab = m_prefabManager->GetPrefab(name);

            std::string label = ICON_FA_CUBE " " + name;
            if (prefab && prefab->IsModified())
            {
                label += " *";
            }

            if (ImGui::Selectable(label.c_str(), isSelected))
            {
                m_selectedPrefab = name;
                m_status.clear();
            }

            // Tooltip with component list
            if (ImGui::IsItemHovered() && prefab)
            {
                ImGui::BeginTooltip();
                ImGui::Text("Components: %zu", prefab->GetComponents().size());
                for (const auto& comp : prefab->GetComponents())
                {
                    ImGui::BulletText("%s", comp.typeName.c_str());
                }
                ImGui::EndTooltip();
            }
        }
    }

    void PrefabEditorPanel::RenderPrefabInspector()
    {
        if (m_selectedPrefab.empty() || !m_prefabManager)
        {
            Spark::Ui::EmptyState(ICON_FA_CUBE, "Select a prefab to inspect");
            return;
        }

        auto* prefab = m_prefabManager->GetPrefab(m_selectedPrefab);
        if (!prefab)
        {
            Spark::Ui::StatusText(Spark::Ui::Status::Warning, "Prefab not found");
            return;
        }

        ImGui::Text(ICON_FA_SLIDERS " %s", prefab->GetName().c_str());
        if (prefab->IsModified())
        {
            ImGui::SameLine();
            Spark::Ui::TextRole(Spark::Ui::Role::WarningText, "(modified)");
        }
        ImGui::Separator();

        // Prefab info
        Spark::Ui::KeyValue("ID:", "%llu", static_cast<unsigned long long>(prefab->GetId()));
        if (!prefab->GetFilePath().empty())
        {
            Spark::Ui::KeyValue("Path:", "%s", prefab->GetFilePath().c_str());
        }
        ImGui::Spacing();
        RenderSelectionOverrides(*prefab);

        // Component editors. Removal is deferred until after the loop so the
        // vector is not mutated while it is being iterated.
        m_componentToRemove.clear();
        auto& components = prefab->GetComponents();
        for (size_t i = 0; i < components.size(); ++i)
        {
            ImGui::PushID(static_cast<int>(i));
            RenderComponentEditor(components[i]);
            ImGui::PopID();
        }

        if (!m_componentToRemove.empty())
        {
            if (prefab->RemoveComponent(m_componentToRemove))
            {
                SPARK_LOG_INFO(Spark::LogCategory::Editor, "PrefabEditorPanel: removed component '%s' from '%s'",
                               m_componentToRemove.c_str(), prefab->GetName().c_str());
            }
            m_componentToRemove.clear();
        }

        // Add component button
        ImGui::Spacing();
        if (ImGui::Button(ICON_FA_PLUS " Add Component", ImVec2(-1, 0)))
        {
            ImGui::OpenPopup("AddComponentPopup");
        }

        if (ImGui::BeginPopup("AddComponentPopup"))
        {
            PrefabTools::Detail::EntityParts defaults;
            defaults.Each(
                [&](const char* type, const char*, auto& slot)
                {
                    if (!prefab->HasComponent(type) && ImGui::MenuItem(type))
                    {
                        prefab->AddComponent(PrefabTools::Detail::Encode(type, slot.emplace()));
                    }
                    return true;
                });
            ImGui::EndPopup();
        }
    }

    void PrefabEditorPanel::RenderSelectionOverrides(const PrefabAsset& prefab)
    {
        if (!m_document || !Spark::Ui::SectionHeader("Selection overrides", ICON_FA_SLIDERS, true))
        {
            return;
        }

        const auto diff = PrefabTools::Compare(*m_document, prefab);
        if (!diff)
        {
            ImGui::TextWrapped("Select one scene entity and a prefab with a transform to compare local values.");
            return;
        }
        ImGui::TextWrapped("Compare %s (#%u) with %s", diff->name.c_str(), static_cast<unsigned>(diff->entity),
                           prefab.GetName().c_str());
        if (diff->invalid)
        {
            ImGui::TextWrapped("Resolve invalid transform values before reverting.");
            return;
        }
        if (diff->rows.empty())
        {
            ImGui::TextWrapped("No local transform overrides.");
            return;
        }

        ImGui::TextWrapped("Revert changes only the selected entity. Press Ctrl+Z to undo.");
        ImGui::PushID(static_cast<int>(diff->entity));
        ImGui::PushID(prefab.GetName().c_str());
        for (const auto& row : diff->rows)
        {
            const char* label = row.field == PrefabTools::Field::Position   ? "Position"
                                : row.field == PrefabTools::Field::Rotation ? "Rotation (deg)"
                                                                            : "Scale";
            ImGui::Separator();
            ImGui::TextUnformatted(label);
            ImGui::TextWrapped("Selected   %.6g, %.6g, %.6g", row.selection.x, row.selection.y, row.selection.z);
            ImGui::TextWrapped("Prefab     %.6g, %.6g, %.6g", row.source.x, row.source.y, row.source.z);
            const auto action = std::string("Revert ") + label;
            if (ImGui::Button(action.c_str()))
            {
                if (!PrefabTools::Revert(*m_document, prefab, *diff, row.field))
                {
                    ImGui::TextWrapped("The selection changed. Review the latest values.");
                }
                break;
            }
        }
        ImGui::PopID();
        ImGui::PopID();
    }
    void PrefabEditorPanel::RenderComponentEditor(SerializedComponent& component)
    {
        bool isOpen = Spark::Ui::SectionHeader(component.typeName.c_str());

        // Right-click context menu
        if (ImGui::BeginPopupContextItem())
        {
            if (component.typeName != "Transform" && ImGui::MenuItem(ICON_FA_TRASH " Remove Component"))
            {
                m_componentToRemove = component.typeName;
            }
            ImGui::EndPopup();
        }

        if (isOpen)
        {
            ImGui::Indent(Spark::Ui::Px(10.0f));
            if (component.properties.empty())
            {
                Spark::Ui::SecondaryText("(no properties)");
            }
            else if (Spark::Ui::BeginPropertyGrid("##ComponentProperties"))
            {
                for (auto& [name, value] : component.properties)
                {
                    RenderPropertyEditor(name, value);
                    if (ImGui::IsItemEdited())
                    {
                        if (auto* prefab = m_prefabManager->GetPrefab(m_selectedPrefab))
                        {
                            prefab->SetModified(true);
                        }
                    }
                }
                Spark::Ui::EndPropertyGrid();
            }
            ImGui::Unindent(Spark::Ui::Px(10.0f));
        }
    }

    void PrefabEditorPanel::RenderPropertyEditor(const std::string& name, PrefabPropertyValue& value)
    {
        ImGui::PushID(name.c_str());
        Spark::Ui::PropertyLabel(name.c_str());

        std::visit(
            [&](auto&& val)
            {
                using T = std::decay_t<decltype(val)>;
                if constexpr (std::is_same_v<T, bool>)
                {
                    ImGui::Checkbox(("##" + name).c_str(), &val);
                }
                else if constexpr (std::is_same_v<T, int>)
                {
                    ImGui::DragInt(("##" + name).c_str(), &val);
                }
                else if constexpr (std::is_same_v<T, float>)
                {
                    ImGui::DragFloat(("##" + name).c_str(), &val, 0.1f);
                }
                else if constexpr (std::is_same_v<T, double>)
                {
                    float fval = static_cast<float>(val);
                    if (ImGui::DragFloat(("##" + name).c_str(), &fval, 0.1f))
                    {
                        val = static_cast<double>(fval);
                    }
                }
                else if constexpr (std::is_same_v<T, std::string>)
                {
                    char buf[256] = {};
                    if (val.size() < sizeof(buf))
                    {
                        std::copy(val.begin(), val.end(), buf);
                    }
                    if (ImGui::InputText(("##" + name).c_str(), buf, sizeof(buf)))
                    {
                        val = buf;
                    }
                }
                else if constexpr (std::is_same_v<T, XMFLOAT3>)
                {
                    float v[3] = {val.x, val.y, val.z};
                    if (ImGui::DragFloat3(("##" + name).c_str(), v, 0.1f))
                    {
                        val = XMFLOAT3{v[0], v[1], v[2]};
                    }
                }
                else if constexpr (std::is_same_v<T, XMFLOAT4>)
                {
                    float v[4] = {val.x, val.y, val.z, val.w};
                    if (ImGui::DragFloat4(("##" + name).c_str(), v, 0.1f))
                    {
                        val = XMFLOAT4{v[0], v[1], v[2], v[3]};
                    }
                }
            },
            value);

        ImGui::PopID();
    }

} // namespace SparkEditor
