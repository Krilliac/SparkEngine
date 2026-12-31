/**
 * @file InspectorPanelAssets.cpp
 * @brief Find and repair missing asset references throughout the active World.
 */

#include "InspectorPanel.h"
#include "AssetBrowserPathUtils.h"
#include "HierarchyQuery.h"
#include "../AssetPipeline/EditorAssetDrag.h"
#include "../CommandHistory.h"
#include "../Core/EditorUI.h"
#include "../Core/ProjectManager.h"
#include "SparkUI/Runtime.h"
#include "SparkUI/Widgets.h"
#include <imgui.h>
#include <optional>
#include <utility>

namespace SparkEditor
{
    namespace
    {
        struct AssetAction
        {
            MissingWorldAsset issue;
            std::string replacement; // Empty for Select.
        };

        std::optional<AssetAction> RenderAssetRows(const ::World& world, const std::vector<MissingWorldAsset>& missing,
                                                   std::string& message)
        {
            namespace Ui = Spark::Ui;
            std::optional<AssetAction> action;
            if (ImGui::BeginChild("##MissingAssetRows", ImVec2(0.0f, Ui::Em(10)), ImGuiChildFlags_Borders))
            {
                ImGuiListClipper rows;
                rows.Begin(static_cast<int>(missing.size()));
                while (rows.Step())
                {
                    for (int index = rows.DisplayStart; index < rows.DisplayEnd; ++index)
                    {
                        const auto& issue = missing[index];
                        ImGui::PushID(static_cast<int>(issue.entity));
                        ImGui::PushID(issue.field.c_str());
                        ImGui::BeginGroup();
                        if (ImGui::SmallButton("Select"))
                        {
                            action = AssetAction{issue, {}};
                        }
                        ImGui::SameLine();
                        const char* slot = issue.kind == EditorAssetKind::Mesh ? "Mesh" : "Material";
                        Ui::TruncatedText(std::string(slot) + " / " + Outliner::Label(world, issue.entity) + " #" +
                                          std::to_string(static_cast<uint32_t>(issue.entity)));
                        Ui::TruncatedText(issue.reference, 0.0f, Ui::Role::WarningText);
                        ImGui::EndGroup();
                        if (ImGui::BeginDragDropTarget())
                        {
                            if (const auto* payload = ImGui::AcceptDragDropPayload(kAssetDragPayloadType))
                            {
                                std::string replacement;
                                if (DecodeAssetDragPayload(payload->Data, payload->DataSize, issue.kind, replacement))
                                {
                                    action = AssetAction{issue, std::move(replacement)};
                                }
                                else
                                {
                                    message = "Drop an asset of the same type as the missing file.";
                                }
                            }
                            ImGui::EndDragDropTarget();
                        }
                        ImGui::PopID();
                        ImGui::PopID();
                    }
                }
            }
            ImGui::EndChild();
            return action;
        }
    } // namespace

    void InspectorPanel::RenderMissingWorldAssets(::World& world)
    {
        if (!ImGui::CollapsingHeader("Find missing assets"))
        {
            return;
        }
        const bool opened = ImGui::IsItemToggledOpen();
        const std::string project = ProjectManager::GetActiveProjectPath();
        if (project.empty())
        {
            ImGui::TextWrapped("Open a project to check its mesh and material files.");
            return;
        }

        const bool refresh = ImGui::SmallButton("Rescan");
        ImGui::SameLine();
        if (ImGui::SmallButton("Asset Browser"))
        {
            m_editorUI->SetPanelVisible("AssetBrowser", true);
        }

        // Avoid filesystem work on ordinary redraws. Refresh after imports or other external file changes.
        const auto revision = Spark::Editor::CommandHistory::GetInstance().GetEditSequence();
        if (opened || refresh || m_assetScanProject != project || m_assetScanRevision != revision)
        {
            if (opened || refresh)
            {
                m_relinkMessage.clear();
            }
            m_assetScanProject = project;
            m_assetScanRevision = revision;
            m_missingAssets =
                FindMissingWorldAssets(world, AssetBrowserDetail::PathFromUtf8(project), &m_assetScanComplete);
        }
        if (!m_relinkMessage.empty())
        {
            ImGui::TextWrapped("%s", m_relinkMessage.c_str());
        }
        if (!m_assetScanComplete)
        {
            ImGui::TextWrapped(
                "Some project references could not be checked. Verify the project folder and asset paths.");
        }
        if (m_missingAssets.empty())
        {
            if (m_assetScanComplete)
            {
                ImGui::TextWrapped("No missing project meshes or materials.");
            }
            return;
        }

        ImGui::TextWrapped("Missing files (%zu). Drop a replacement from the Asset Browser onto a row.",
                           m_missingAssets.size());
        // Flushing a pending gesture or recording a drop can synchronously rewire the Inspector
        // and clear the results. Carry only an owned action beyond the render pass.
        const auto action = RenderAssetRows(world, m_missingAssets, m_relinkMessage);
        if (!action)
        {
            return;
        }
        FlushPendingWorldEdit();
        if (m_editorUI->GetWorld() != &world || project != ProjectManager::GetActiveProjectPath() ||
            !world.GetRegistry().valid(action->issue.entity))
        {
            m_assetScanProject.clear();
            return;
        }
        if (action->replacement.empty())
        {
            m_editorUI->SetSelectedEntity(action->issue.entity);
            m_attachedFilter[0] = '\0';
            return;
        }
        const auto result = RelinkWorldAsset(
            world, AssetBrowserDetail::PathFromUtf8(project), action->issue, action->replacement,
            [this]() { return m_editorUI->CaptureDocumentSnapshot(); }, WorldEditCommitter());
        m_assetScanProject.clear();
        m_relinkMessage = result == AssetDropResult::Applied
                              ? "Relinked to " + action->replacement + ". Undo restores the old path."
                              : "Could not relink. Check the current reference and drop an existing project asset.";
    }
} // namespace SparkEditor
