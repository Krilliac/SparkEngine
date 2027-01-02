/**
 * @file UndoHistoryPanel.cpp
 * @brief Implementation of the undo history panel
 * @author Spark Engine Team
 * @date 2025
 */

#include "UndoHistoryPanel.h"
#include "UndoHistoryCheckpoints.h"
#include "../Core/EditorIcons.h"
#include "../../../SparkEngine/Source/Utils/Validate.h"
#include "SparkUI/Runtime.h"
#include "SparkUI/Widgets.h"
#include "Utils/LogMacros.h"
#include <imgui.h>
#include <string>

namespace SparkEditor
{

    UndoHistoryPanel::UndoHistoryPanel(UndoRedoManager* undoRedoManager)
        : EditorPanel("Undo History", "UndoHistory"), m_undoRedoManager(undoRedoManager),
          m_checkpoints(std::make_unique<UndoHistoryCheckpoints>())
    {
    }

    UndoHistoryPanel::~UndoHistoryPanel() = default;

    void UndoHistoryPanel::SetDocument(EditorDocument* document)
    {
        if (m_checkpoints->SetDocument(document))
        {
            m_checkpointName[0] = '\0';
            m_selectedCheckpoint = 0;
            ++m_sceneId; // Never reuse text input or confirmation state from a closed scene.
        }
    }

    bool UndoHistoryPanel::Initialize()
    {
        SPARK_TRACE_ENTER(Spark::LogCategory::Editor);
        SPARK_LOG_INFO(Spark::LogCategory::Editor, "Initializing Undo History panel");
        m_isInitialized = true;
        return true;
    }

    void UndoHistoryPanel::Update(float /*deltaTime*/) {}

    void UndoHistoryPanel::Render()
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

        ImGui::PushID(m_sceneId);
        const bool locked = m_undoRedoManager &&
                            (m_undoRedoManager->IsTransientSessionActive() || m_undoRedoManager->IsTransactionActive());
        if (locked)
        {
            Spark::Ui::Banner(Spark::Ui::Status::Info, "Finish the current play session or edit to use history.");
        }
        if (ImGui::BeginTabBar("##HistoryPages"))
        {
            if (ImGui::BeginTabItem(ICON_FA_HISTORY " Commands"))
            {
                ImGui::BeginDisabled(locked);
                RenderToolbar();
                ImGui::Separator();
                RenderHistoryList();
                ImGui::EndDisabled();
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem(ICON_FA_BOOKMARK " Checkpoints"))
            {
                if (!m_checkpoints->Bound() || m_undoRedoManager != &UndoRedoManager::GetInstance())
                {
                    Spark::Ui::EmptyState(ICON_FA_BOOKMARK, "Open a scene to use checkpoints.");
                }
                else if (!locked)
                {
                    RenderCheckpoints();
                }
                ImGui::EndTabItem();
            }
            ImGui::EndTabBar();
        }
        ImGui::PopID();

        EndPanel();
    }

    void UndoHistoryPanel::Shutdown()
    {
        SetDocument(nullptr);
    }

    void UndoHistoryPanel::RenderCheckpoints()
    {
        namespace Ui = Spark::Ui;
        auto& points = *m_checkpoints;
        ImGui::PushTextWrapPos();
        Ui::SecondaryText("Checkpoints stay in memory until you close or switch scenes.");
        ImGui::PopTextWrapPos();
        ImGui::SetNextItemWidth(-Ui::Em(6.0f));
        const bool enter = ImGui::InputTextWithHint("##CheckpointName", "Checkpoint name", m_checkpointName,
                                                    sizeof(m_checkpointName), ImGuiInputTextFlags_EnterReturnsTrue);
        ImGui::SameLine();
        if ((Ui::PrimaryButton("Capture") || enter) && points.Capture(m_checkpointName))
        {
            m_selectedCheckpoint = points.Count() - 1;
            m_checkpointName[0] = '\0';
        }
        if (!points.Error().empty())
        {
            Ui::Banner(Ui::Status::Error, points.Error().c_str());
        }
        if (!points.Count())
        {
            Ui::EmptyState(ICON_FA_BOOKMARK, "No checkpoints yet", "Name this scene state before making edits.");
            return;
        }

        ImGui::Separator();
        ImGui::SetNextItemWidth(-1.0f);
        if (ImGui::BeginCombo("##Checkpoints", points.Name(m_selectedCheckpoint).c_str()))
        {
            for (size_t i = 0; i < points.Count(); ++i)
            {
                if (ImGui::Selectable(points.Name(i).c_str(), i == m_selectedCheckpoint))
                {
                    m_selectedCheckpoint = i;
                    points.Compare(i);
                }
                if (i == m_selectedCheckpoint)
                {
                    ImGui::SetItemDefaultFocus();
                }
            }
            ImGui::EndCombo();
        }
        if (Ui::SecondaryButton("Compare"))
        {
            points.Compare(m_selectedCheckpoint);
        }
        ImGui::SameLine();
        constexpr const char* restorePopup = "##RestoreCheckpoint";
        constexpr const char* removePopup = "##RemoveCheckpoint";
        const bool ready = points.HasPreview(m_selectedCheckpoint) && points.ChangeCount() != 0;
        {
            Ui::ScopedDisabled disabled(!ready, "Compare a changed scene before restoring.");
            if (Ui::SecondaryButton("Restore"))
            {
                ImGui::OpenPopup(restorePopup);
            }
        }
        ImGui::SameLine();
        if (Ui::IconButton("Remove", ICON_FA_TRASH, "Remove this checkpoint"))
        {
            ImGui::OpenPopup(removePopup);
        }
        if (Ui::ConfirmDestructive(restorePopup, "Restore checkpoint?",
                                   "Replace the current scene and selection. You can undo the restore. "
                                   "Any existing redo steps will be discarded.",
                                   "Restore"))
        {
            points.Restore(m_selectedCheckpoint, true);
        }
        if (Ui::ConfirmDestructive(removePopup, "Remove checkpoint?",
                                   "The scene and undo history will stay unchanged. This checkpoint will be lost.",
                                   "Remove") &&
            points.Remove(m_selectedCheckpoint))
        {
            m_selectedCheckpoint = 0;
            return;
        }
        RenderComparison();
    }

    void UndoHistoryPanel::RenderComparison()
    {
        namespace Ui = Spark::Ui;
        const auto& points = *m_checkpoints;
        if (!points.HasPreview(m_selectedCheckpoint))
        {
            Ui::SecondaryText("Compare to see the latest changes.");
            return;
        }
        if (points.ChangeCount() == 0)
        {
            Ui::StatusText(Ui::Status::Success, "The scene matches this checkpoint.");
            return;
        }
        Ui::SecondaryText("Showing %zu of %zu changes", points.Changes().size(), points.ChangeCount());
        if (Ui::BeginDataTable("##CheckpointDiff", 3))
        {
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableSetupColumn("Object / field");
            ImGui::TableSetupColumn("Checkpoint");
            ImGui::TableSetupColumn("Current");
            ImGui::TableHeadersRow();
            for (const auto& change : points.Changes())
            {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                Ui::TruncatedText(change.entity);
                Ui::TruncatedText(change.field, 0.0f, Ui::Role::TextSecondary);
                ImGui::TableNextColumn();
                Ui::TruncatedText(change.before.empty() ? "(empty)" : change.before);
                ImGui::TableNextColumn();
                Ui::TruncatedText(change.after.empty() ? "(empty)" : change.after, 0.0f, Ui::Role::WarningText);
            }
            ImGui::EndTable();
        }
    }

    void UndoHistoryPanel::RenderToolbar()
    {
        if (!Spark::Ui::BeginPanelToolbar("##UndoHistoryToolbar"))
        {
            return;
        }

        bool canUndo = m_undoRedoManager && m_undoRedoManager->CanUndo();
        bool canRedo = m_undoRedoManager && m_undoRedoManager->CanRedo();

        if (Spark::Ui::IconButton("Undo", ICON_FA_UNDO, canUndo ? "Undo" : "Nothing to undo.", false, canUndo))
        {
            m_undoRedoManager->Undo();
        }

        ImGui::SameLine();

        if (Spark::Ui::IconButton("Redo", ICON_FA_REDO, canRedo ? "Redo" : "Nothing to redo.", false, canRedo))
        {
            m_undoRedoManager->Redo();
        }

        Spark::Ui::ToolbarSeparator();

        constexpr const char* kClearPopupId = "Clear undo history?##UndoHistoryPanel";
        const bool hasHistory = canUndo || canRedo;
        if (Spark::Ui::IconButton("Clear", ICON_FA_TRASH,
                                  hasHistory ? "Clear undo history" : "Undo history is already empty.", false,
                                  hasHistory))
        {
            ImGui::OpenPopup(kClearPopupId);
        }
        if (Spark::Ui::ConfirmDestructive(kClearPopupId, "Clear undo history?",
                                          "Every undo and redo step is discarded. This cannot be undone.", "Clear") &&
            hasHistory && !m_undoRedoManager->IsTransientSessionActive())
        {
            m_undoRedoManager->Clear();
        }

        ImGui::SameLine();
        ImGui::Checkbox("Auto-scroll", &m_autoScroll);
        Spark::Ui::EndPanelToolbar();
    }

    void UndoHistoryPanel::RenderHistoryList()
    {
        if (!m_undoRedoManager)
        {
            Spark::Ui::EmptyState(ICON_FA_HISTORY, "No undo/redo manager available",
                                  "Undo history appears here once the editor wires in its undo manager.");
            return;
        }

        const auto& undoStack = m_undoRedoManager->GetUndoStack();
        const auto& redoStack = m_undoRedoManager->GetRedoStack();
        const size_t currentIndex = m_undoRedoManager->GetCurrentIndex();
        size_t destination = currentIndex;

        if (undoStack.empty() && redoStack.empty())
        {
            Spark::Ui::EmptyState(ICON_FA_HISTORY, "No edits yet", "Changes you make in the editor are listed here.");
            return;
        }

        ImGui::BeginChild("HistoryList", ImVec2(0, 0), true);

        // The current position is marked by the selection highlight; the success colour only reinforces it.
        bool isAtInitial = (currentIndex == 0);
        {
            const Spark::Ui::ScopedRoleColor current(ImGuiCol_Text, isAtInitial ? Spark::Ui::Role::SuccessText
                                                                                : Spark::Ui::Role::TextPrimary);
            if (ImGui::Selectable(ICON_FA_HOME " Initial State", isAtInitial))
            {
                destination = 0;
            }
        }

        // Undo stack entries (executed commands)
        for (size_t i = 0; i < undoStack.size(); ++i)
        {
            const bool isCurrent = (i + 1 == currentIndex);

            std::string label = ICON_FA_EDIT " " + undoStack[i]->GetDescription();
            ImGui::PushID(static_cast<int>(i));
            {
                const Spark::Ui::ScopedRoleColor current(ImGuiCol_Text, isCurrent ? Spark::Ui::Role::SuccessText
                                                                                  : Spark::Ui::Role::TextPrimary);
                if (ImGui::Selectable(label.c_str(), isCurrent))
                {
                    destination = i + 1;
                }
            }

            if (isCurrent && m_autoScroll)
            {
                ImGui::SetScrollHereY();
            }
            ImGui::PopID();
        }

        // Redo stack entries (secondary text and a "(redo)" suffix, shown in reverse since they're future commands)
        if (!redoStack.empty())
        {
            const Spark::Ui::ScopedRoleColor future(ImGuiCol_Text, Spark::Ui::Role::TextSecondary);
            size_t index = currentIndex;
            for (auto it = redoStack.rbegin(); it != redoStack.rend(); ++it)
            {
                std::string label = ICON_FA_REDO " " + (*it)->GetDescription() + " (redo)";
                ImGui::PushID(static_cast<int>(index++));
                if (ImGui::Selectable(label.c_str(), false))
                {
                    destination = index;
                }
                ImGui::PopID();
            }
        }

        // Status line
        ImGui::Separator();
        Spark::Ui::SecondaryText("Commands: %zu | Redo available: %zu", undoStack.size(), redoStack.size());

        ImGui::EndChild();

        // Replaying commands can replace the registry and invalidate stack iterators.
        if (destination != currentIndex)
        {
            m_undoRedoManager->UndoToIndex(destination);
        }
    }

} // namespace SparkEditor
