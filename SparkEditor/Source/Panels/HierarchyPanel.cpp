/**
 * @file HierarchyPanel.cpp
 * @brief Implementation of the Hierarchy panel
 * @author Spark Engine Team
 * @date 2025
 *
 * All scene mutations (create, delete, duplicate, rename, reparent) are
 * routed through CommandHistory so that every operation is undoable.
 */

#include "HierarchyPanel.h"
#include "HierarchyControls.h"
#include "SelectionManager.h"
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <iostream>

#include <imgui.h>

#include "../Core/EditorIcons.h"
#include "../Core/EditorUI.h"
#include "../CommandHistory.h"
#include "../Gizmos/SceneEditTools.h"
#include "Engine/ECS/Components.h"
#include "Engine/ECS/EntityPresetManager.h"
#include "Utils/ContainerUtils.h"
#include "../../../SparkEngine/Source/Utils/Validate.h"
#include "Utils/LogMacros.h"
#include "SparkUI/Fonts.h"
#include "SparkUI/Runtime.h"
#include "SparkUI/Widgets.h"

namespace SparkEditor
{

    HierarchyPanel::HierarchyPanel() : EditorPanel("Hierarchy", "hierarchy_panel") {}

    HierarchyPanel::~HierarchyPanel()
    {
        if (m_selectionMgrCallbackId != 0)
        {
            SelectionManager::GetInstance().RemoveCallback(m_selectionMgrCallbackId);
            m_selectionMgrCallbackId = 0;
        }
        m_selectionCallback = nullptr;
        m_objectOperationCallback = nullptr;
    }

    bool HierarchyPanel::Initialize()
    {
        SPARK_TRACE_ENTER(Spark::LogCategory::Editor);
        SPARK_LOG_INFO(Spark::LogCategory::Editor, "Initializing Hierarchy panel");

        if (m_selectionMgrCallbackId != 0)
        {
            SelectionManager::GetInstance().RemoveCallback(m_selectionMgrCallbackId);
            m_selectionMgrCallbackId = 0;
        }

        // Create a default scene so the panel works immediately
        ResetToDefault();

        // Subscribe to SelectionManager so external selection changes
        // (e.g. picking from the SceneView, AbilityEditor focus, scripted
        // tools) are reflected in the hierarchy view. Updates we apply
        // here are guarded by m_syncingFromSelectionManager so the
        // mirror-back inside NotifySelectionChanged does not loop.
        m_selectionMgrCallbackId = SelectionManager::GetInstance().OnSelectionChanged(
            [this](const SelectionChangedEvent& event)
            {
                if (m_syncingFromSelectionManager)
                {
                    return;
                }
                std::vector<ObjectID> incoming;
                incoming.reserve(event.current.size());
                for (auto entityId : event.current)
                {
                    incoming.push_back(static_cast<ObjectID>(entityId));
                }
                m_syncingFromSelectionManager = true;
                SetSelectedObjects(incoming);
                m_syncingFromSelectionManager = false;
            });

        m_isInitialized = true;
        return true;
    }

    void HierarchyPanel::Update(float /*deltaTime*/)
    {
        // Menu, palette and shortcut undo all run outside the legacy tree. Reconcile
        // its selection after any history change, regardless of which window has focus.
        const auto sequence = Spark::Editor::CommandHistory::GetInstance().GetEditSequence();
        if (!m_world && sequence != m_lastHistorySequence)
        {
            m_lastHistorySequence = sequence;
            m_needsSelectionUpdate = true;
            m_filterCacheDirty = true;
        }
        if (m_needsSelectionUpdate)
        {
            UpdateSelection();
            m_needsSelectionUpdate = false;
        }
    }

    void HierarchyPanel::Render()
    {
        SPARK_TRACE_ENTER(Spark::LogCategory::Editor);
        if (!IsVisible())
        {
            return;
        }

        if (BeginPanel())
        {
            if (m_world)
            {
                // Unit C2: World-backed mode — list/create/delete/select real
                // ECS entities. The legacy SceneFile tree below stays dormant
                // while a World is set.
                if (m_selectionSink && m_selectionSink->GetWorld() == m_world)
                {
                    RenderWorldToolbar();
                    RenderWorldHierarchy();
                }
                else
                {
                    Spark::Ui::SecondaryText("Waiting for the active scene.");
                }
            }
            else
            {
                RenderToolbar();
                RenderHierarchyTree();
            }
        }
        EndPanel();
    }

    void HierarchyPanel::Shutdown()
    {
        if (m_selectionMgrCallbackId != 0)
        {
            SelectionManager::GetInstance().RemoveCallback(m_selectionMgrCallbackId);
            m_selectionMgrCallbackId = 0;
        }
        m_selectionCallback = nullptr;
        m_objectOperationCallback = nullptr;
        m_world = nullptr;
        m_selectionSink = nullptr;
        m_renamingWorldEntity = entt::null;
        m_renameFocusPending = false;
        EditorPanel::Shutdown();
        std::cout << "Shutting down Hierarchy panel\n";
    }

    bool HierarchyPanel::HandleEvent(const std::string& /*eventType*/, void* /*eventData*/)
    {
        return false;
    }

    void HierarchyPanel::SetScene(SceneFile* scene)
    {
        if (m_scene != scene)
        {
            Spark::Editor::CommandHistory::GetInstance().Clear();
            m_expandedObjects.clear();
            m_renamingObject = INVALID_OBJECT_ID;
            m_scene = scene;
        }
        ClearSelection();
        m_filterCacheDirty = true;
    }

    void HierarchyPanel::SetWorld(::World* world)
    {
        // Restoring a snapshot can also replace the registry at the same World address.
        m_renamingWorldEntity = entt::null;
        m_renameFocusPending = false;
        m_requestedReveal = entt::null;
        m_worldDragSource = entt::null;
        if (m_world != world)
        {
            m_pressedEye = entt::null;
            m_lastWorldSelection = entt::null;
            m_worldScope = Outliner::Scope::All;
            SetSearchFilter("");
            m_renamingObject = INVALID_OBJECT_ID;
            m_draggedObject = INVALID_OBJECT_ID;
            m_isDragging = false;
            m_contextMenuObject = INVALID_OBJECT_ID;
            m_expandedObjects.clear();
            m_selectedObjects.clear();
            m_selectedSet.clear();
            m_lastClickedObject = INVALID_OBJECT_ID;
            m_filterCacheDirty = true;
        }
        m_world = world;
    }

    void HierarchyPanel::SetSelectedObjects(const std::vector<ObjectID>& objectIDs)
    {
        m_selectedObjects.clear();
        m_selectedSet.clear();
        m_selectedObjects.reserve(objectIDs.size());
        for (const ObjectID id : objectIDs)
        {
            if (id == INVALID_OBJECT_ID)
            {
                continue;
            }
            if (m_world)
            {
                if (id > UINT32_MAX)
                {
                    continue;
                }
                const auto entity = static_cast<::EntityID>(id);
                if (entity == entt::null || !m_world->GetRegistry().valid(entity))
                {
                    continue;
                }
            }
            if (m_selectedSet.insert(id).second)
            {
                m_selectedObjects.push_back(id);
            }
        }
        NotifySelectionChanged();
    }

    void HierarchyPanel::SelectObject(ObjectID objectID, bool addToSelection)
    {
        if (m_world && (objectID > UINT32_MAX || !m_world->GetRegistry().valid(static_cast<::EntityID>(objectID))))
        {
            return;
        }
        if (!addToSelection)
        {
            m_selectedObjects.clear();
            m_selectedSet.clear();
        }
        if (!Spark::ContainerUtils::Contains(m_selectedSet, objectID))
        {
            m_selectedObjects.push_back(objectID);
            m_selectedSet.insert(objectID);
        }
        m_lastClickedObject = objectID;
        SPARK_LOG_DEBUG(Spark::LogCategory::Editor, "Object selected: ID=%llu (total selected: %zu)",
                        (unsigned long long)objectID, m_selectedObjects.size());
        NotifySelectionChanged();
    }

    void HierarchyPanel::ClearSelection()
    {
        m_selectedObjects.clear();
        m_selectedSet.clear();
        m_lastClickedObject = INVALID_OBJECT_ID;
        NotifySelectionChanged();
    }

    bool HierarchyPanel::IsObjectSelected(ObjectID objectID) const
    {
        return m_selectedSet.count(objectID) > 0;
    }

    void HierarchyPanel::ExpandObject(ObjectID objectID)
    {
        m_expandedObjects.insert(objectID);
    }

    void HierarchyPanel::CollapseObject(ObjectID objectID)
    {
        m_expandedObjects.erase(objectID);
    }

    bool HierarchyPanel::IsObjectExpanded(ObjectID objectID) const
    {
        return m_expandedObjects.count(objectID) > 0;
    }

    void HierarchyPanel::FocusObject(ObjectID objectID)
    {
        // Expand all parents up to the root
        if (!m_scene)
        {
            return;
        }
        SceneObject* obj = m_scene->FindObject(objectID);
        if (!obj)
        {
            return;
        }

        ObjectID parentID = obj->transform.parentID;
        while (parentID != INVALID_OBJECT_ID)
        {
            ExpandObject(parentID);
            SceneObject* parent = m_scene->FindObject(parentID);
            if (!parent)
            {
                break;
            }
            parentID = parent->transform.parentID;
        }

        SelectObject(objectID);
    }

    void HierarchyPanel::RegisterSelectionCallback(std::function<void(const std::vector<ObjectID>&)> callback)
    {
        m_selectionCallback = std::move(callback);
    }

    void HierarchyPanel::RegisterObjectOperationCallback(std::function<void(const std::string&, ObjectID)> callback)
    {
        m_objectOperationCallback = std::move(callback);
    }

    void HierarchyPanel::SetSearchFilter(const std::string& searchText)
    {
        m_filterChanged = true;
        m_searchFilter = searchText;
        std::snprintf(m_searchBuffer, sizeof(m_searchBuffer), "%s", m_searchFilter.c_str());
        m_filterCacheDirty = true;
    }

    // ============================================================================
    // Private Methods
    // ============================================================================

    void HierarchyPanel::RenderToolbar()
    {
        if (!Spark::Ui::BeginPanelToolbar("##HierarchyToolbar"))
        {
            return;
        }

        if (Spark::Ui::IconButton("Create", ICON_FA_PLUS, "Create object"))
        {
            ImGui::OpenPopup("CreateObject");
        }
        ImGui::SameLine();
        if (Spark::Ui::IconButton("Delete", ICON_FA_TRASH, "Delete selected objects", false,
                                  !m_selectedObjects.empty()))
        {
            // Copy selection since deleting will modify it
            auto toDelete = m_selectedObjects;
            for (auto id : toDelete)
            {
                DeleteObject(id);
            }
        }
        ImGui::SameLine();

        // Undo/Redo buttons
        auto& history = Spark::Editor::CommandHistory::GetInstance();
        const bool canUndo = history.CanUndo();
        const bool canRedo = history.CanRedo();
        const std::string undoTooltip = canUndo ? "Undo: " + history.GetUndoDescription() : "Nothing to undo";
        const std::string redoTooltip = canRedo ? "Redo: " + history.GetRedoDescription() : "Nothing to redo";

        if (Spark::Ui::IconButton("Undo", ICON_FA_UNDO, undoTooltip.c_str(), false, canUndo))
        {
            history.Undo();
            m_needsSelectionUpdate = true;
            m_filterCacheDirty = true;
        }
        ImGui::SameLine();
        if (Spark::Ui::IconButton("Redo", ICON_FA_REDO, redoTooltip.c_str(), false, canRedo))
        {
            history.Redo();
            m_needsSelectionUpdate = true;
            m_filterCacheDirty = true;
        }
        Spark::Ui::ToolbarSeparator();
        RenderSearchBar();

        if (ImGui::BeginPopup("CreateObject"))
        {
            if (ImGui::MenuItem(ICON_FA_CUBE " Empty GameObject"))
            {
                CreateObject("Empty");
            }
            if (ImGui::BeginMenu(ICON_FA_CUBE " 3D Object"))
            {
                if (ImGui::MenuItem("Cube"))
                {
                    CreateObject("Cube");
                }
                if (ImGui::MenuItem("Sphere"))
                {
                    CreateObject("Sphere");
                }
                if (ImGui::MenuItem("Plane"))
                {
                    CreateObject("Plane");
                }
                ImGui::EndMenu();
            }
            if (ImGui::BeginMenu(ICON_FA_LIGHTBULB " Light"))
            {
                if (ImGui::MenuItem("Directional Light"))
                {
                    CreateObject("Directional Light");
                }
                if (ImGui::MenuItem("Point Light"))
                {
                    CreateObject("Point Light");
                }
                if (ImGui::MenuItem("Spot Light"))
                {
                    CreateObject("Spot Light");
                }
                ImGui::EndMenu();
            }
            if (ImGui::MenuItem(ICON_FA_CAMERA " Camera"))
            {
                CreateObject("Camera");
            }
            ImGui::EndPopup();
        }
        Spark::Ui::EndPanelToolbar();
    }

    void HierarchyPanel::RenderSearchBar()
    {
        if (Spark::Ui::ClearableSearchField("##HierarchySearch", m_searchBuffer, sizeof(m_searchBuffer),
                                            "Filter by name"))
        {
            SetSearchFilter(m_searchBuffer);
        }
    }

    void HierarchyPanel::RenderHierarchyTree()
    {
        ImGui::BeginChild("##HierarchyTree");

        if (!m_scene)
        {
            Spark::Ui::EmptyState(ICON_FA_SITEMAP, "No scene loaded", "Open or create a scene to list its objects.");
            ImGui::EndChild();
            return;
        }

        // EditorUI handles history shortcuts once. Leave rename and popup input to their widgets.
        if (m_renamingObject != INVALID_OBJECT_ID && !m_scene->FindObject(m_renamingObject))
        {
            m_renamingObject = INVALID_OBJECT_ID;
        }
        const auto& io = ImGui::GetIO();
        if (ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows) && m_renamingObject == INVALID_OBJECT_ID &&
            !io.WantTextInput && !ImGui::IsAnyItemActive() && !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup))
        {
            // Delete key
            if (ImGui::IsKeyPressed(ImGuiKey_Delete, false) && !m_selectedObjects.empty())
            {
                auto toDelete = m_selectedObjects;
                for (auto id : toDelete)
                {
                    DeleteObject(id);
                }
            }
            // F2 to rename
            if (!ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_F2, false) && m_selectedObjects.size() == 1)
            {
                m_renamingObject = m_selectedObjects[0];
                SceneObject* obj = m_scene->FindObject(m_renamingObject);
                if (obj)
                {
                    strncpy(m_renameBuffer, obj->name.c_str(), sizeof(m_renameBuffer) - 1);
                    m_renameBuffer[sizeof(m_renameBuffer) - 1] = '\0';
                }
            }
            // Ctrl+D to duplicate
            if (ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_D, false))
            {
                auto toDuplicate = m_selectedObjects;
                for (auto id : toDuplicate)
                {
                    DuplicateObject(id);
                }
            }
        }

        // Render root objects
        auto rootObjects = GetChildObjects(INVALID_OBJECT_ID);
        for (auto* obj : rootObjects)
        {
            if (!m_searchFilter.empty() && !ObjectOrDescendantPassesFilter(obj))
            {
                continue;
            }
            RenderObjectNode(obj, 0);
        }

        // Drop on empty space to unparent (make root)
        if (ImGui::BeginDragDropTarget())
        {
            if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("HIERARCHY_OBJECT"))
            {
                ObjectID draggedID = *static_cast<const ObjectID*>(payload->Data);
                SceneObject* draggedObj = m_scene->FindObject(draggedID);
                if (draggedObj && draggedObj->transform.parentID != INVALID_OBJECT_ID)
                {
                    MoveObject(draggedID, INVALID_OBJECT_ID);
                }
            }
            ImGui::EndDragDropTarget();
        }

        // Empty space context menu
        if (ImGui::IsWindowHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Right) && !ImGui::IsAnyItemHovered())
        {
            m_showEmptyContextMenu = true;
        }
        if (m_showEmptyContextMenu)
        {
            ImGui::OpenPopup("EmptyContextMenu");
            m_showEmptyContextMenu = false;
        }
        RenderEmptyContextMenu();

        ImGui::EndChild();
    }

    // ============================================================================
    // World-backed mode
    //
    // Every mutation on this path is undoable: create/delete go through
    // EditorUI::CreateDocumentEntity / DeleteSelectedDocumentEntity (World
    // snapshot LambdaCommands), reparent through ReparentWorldEntity,
    // duplicate through SceneEditTools::DuplicateEntity, and rename through
    // RenameWorldEntity — all of which execute on CommandHistory.
    // ============================================================================

    void HierarchyPanel::RenderWorldToolbar()
    {
        if (!Spark::Ui::BeginPanelToolbar("##WorldHierarchyToolbar"))
        {
            return;
        }

        const auto selected = m_selectionSink->GetSelectedEntity();
        const auto previous = m_worldScope;
        const bool matches = Outliner::Filter{m_worldScope, m_searchFilter}.Matches(*m_world, selected);
        const auto action = Outliner::Toolbar(m_worldScope, selected != entt::null, matches);
        if (previous != m_worldScope)
        {
            m_filterChanged = true;
        }
        if (action == Outliner::Action::Create)
        {
            ImGui::OpenPopup("CreateWorldEntityPopup");
        }
        else if (action == Outliner::Action::Reveal)
        {
            SetSearchFilter("");
            m_worldScope = Outliner::Scope::All;
            m_requestedReveal = selected;
        }
        else if (matches && action == Outliner::Action::Duplicate)
        {
            SceneEditTools::DuplicateEntity(*m_world, selected);
        }
        else if (matches && action == Outliner::Action::Rename)
        {
            BeginWorldEntityRename(selected);
        }
        else if (matches && action == Outliner::Action::DeleteEntity)
        {
            m_selectionSink->DeleteSelectedDocumentEntity();
        }

        if (ImGui::BeginPopup("CreateWorldEntityPopup"))
        {
            if (ImGui::MenuItem(ICON_FA_DOT_CIRCLE "  Empty Entity"))
            {
                if (m_selectionSink)
                {
                    m_selectionSink->CreateDocumentEntity("Empty");
                }
            }
            ImGui::Separator();
            if (ImGui::MenuItem(ICON_FA_CUBE "  Cube"))
            {
                if (m_selectionSink)
                {
                    m_selectionSink->CreateDocumentEntity("Cube");
                }
            }
            if (ImGui::MenuItem(ICON_FA_CIRCLE "  Sphere"))
            {
                if (m_selectionSink)
                {
                    m_selectionSink->CreateDocumentEntity("Sphere");
                }
            }
            if (ImGui::MenuItem(ICON_FA_VECTOR_SQUARE "  Plane"))
            {
                if (m_selectionSink)
                {
                    m_selectionSink->CreateDocumentEntity("Plane");
                }
            }
            ImGui::Separator();
            if (ImGui::MenuItem(ICON_FA_CAMERA "  Camera"))
            {
                if (m_selectionSink)
                {
                    m_selectionSink->CreateDocumentEntity("Camera");
                }
            }
            if (ImGui::MenuItem(ICON_FA_SUN "  Directional Light"))
            {
                if (m_selectionSink)
                {
                    m_selectionSink->CreateDocumentEntity("Directional Light");
                }
            }
            if (ImGui::MenuItem(ICON_FA_LIGHTBULB "  Point Light"))
            {
                if (m_selectionSink)
                {
                    m_selectionSink->CreateDocumentEntity("Point Light");
                }
            }
            if (ImGui::MenuItem(ICON_FA_FLAG "  FPS Spawn Point"))
            {
                if (m_selectionSink)
                {
                    m_selectionSink->CreateDocumentEntity("FPS Spawn Point");
                }
            }
            ImGui::EndPopup();
        }
        Spark::Ui::EndPanelToolbar();
    }

    void HierarchyPanel::BeginWorldEntityRename(::EntityID entity)
    {
        if (!m_world || entity == entt::null || !m_world->GetRegistry().valid(entity))
        {
            return;
        }
        m_renamingWorldEntity = entity;
        // An explicit row action can target a contextual ancestor of a search hit.
        if (!Outliner::Filter{m_worldScope, m_searchFilter}.Matches(*m_world, entity))
        {
            m_worldScope = Outliner::Scope::All;
            SetSearchFilter("");
        }
        m_requestedReveal = entity;
        m_renameFocusPending = true;
        const ::NameComponent* nc = m_world->GetComponent<::NameComponent>(entity);
        const std::string current = (nc && !nc->name.empty()) ? nc->name : std::string("Entity");
        std::snprintf(m_renameBuffer, sizeof(m_renameBuffer), "%s", current.c_str());
        m_initialWorldRename = m_renameBuffer;
    }

    void HierarchyPanel::RenameWorldEntity(::EntityID entity, const std::string& newName)
    {
        // An unchanged display fallback or truncated edit buffer must never replace the actual name.
        if (!m_world || newName == m_initialWorldRename)
        {
            return;
        }

        // Same undo surface as reparent/duplicate: a CommandHistory entry that
        // captures the entity id, never a component pointer.
        SceneEditTools::CommitEntityRename(*m_world, entity, newName);
    }

    namespace
    {
        /// Drag-and-drop payload type for World-backed hierarchy rows (raw uint32 entity id).
        constexpr const char* kWorldEntityPayload = "SPARK_WORLD_ENTITY";
    } // namespace

    void HierarchyPanel::RenderWorldHierarchy()
    {
        Spark::Ui::SearchFieldNavigation navigation;
        if (Outliner::Search(m_searchBuffer, sizeof(m_searchBuffer), navigation))
        {
            SetSearchFilter(m_searchBuffer);
        }

        const Outliner::Filter filter{m_worldScope, m_searchFilter};
        auto& registry = m_world->GetRegistry();
        if (m_renamingWorldEntity != entt::null && !filter.Matches(*m_world, m_renamingWorldEntity))
        {
            // Leaving an active rename via the filters commits it just like clicking another row.
            if (registry.valid(m_renamingWorldEntity) && !m_renameFocusPending)
            {
                RenameWorldEntity(m_renamingWorldEntity, m_renameBuffer);
            }
            m_renamingWorldEntity = entt::null;
            m_renameFocusPending = false;
        }

        // A selected entity outside the current results must not be edited by a stray Delete or F2.
        auto selected = m_selectionSink->GetSelectedEntity();
        if (ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows) && m_renamingWorldEntity == entt::null &&
            !navigation.active && !navigation.submitted && !ImGui::GetIO().WantTextInput && !ImGui::IsAnyItemActive() &&
            !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup) && filter.Matches(*m_world, selected))
        {
            if (ImGui::IsKeyPressed(ImGuiKey_Delete, false))
            {
                m_selectionSink->DeleteSelectedDocumentEntity();
            }
            else if (!ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_F2, false))
            {
                BeginWorldEntityRename(selected);
            }
            else if (ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_D, false))
            {
                SceneEditTools::DuplicateEntity(*m_world, selected);
            }
        }

        Outliner::View view(*m_world, filter);
        Outliner::NavigateSearch(m_selectionSink, m_world, navigation, view);
        selected = m_selectionSink->GetSelectedEntity();
        if (m_requestedReveal != entt::null)
        {
            view.Reveal(*m_world, m_requestedReveal);
            m_requestedReveal = entt::null;
        }
        else if (selected != m_lastWorldSelection)
        {
            view.Reveal(*m_world, selected);
        }

        const bool outside = selected != entt::null && !filter.Matches(*m_world, selected);
        Outliner::Header(view, m_worldScope, outside);
        if (!ImGui::BeginChild("##WorldHierarchyTree"))
        {
            ImGui::EndChild();
            m_requestedReveal = view.focus;
            m_worldDragSource = entt::null;
            m_pressedEye = entt::null;
            return;
        }
        ImGui::PushID(m_world);
        if (m_filterChanged && view.focus == entt::null)
        {
            ImGui::SetScrollY(0.f);
        }
        m_filterChanged = false;

        if (view.filtered && view.hits.empty())
        {
            if (Spark::Ui::EmptyState(ICON_FA_SEARCH, "No matching entities", "Try a name, type or #ID.",
                                      "Clear filters"))
            {
                SetSearchFilter("");
                m_worldScope = Outliner::Scope::All;
                m_requestedReveal = selected;
            }
        }
        else
        {
            for (const auto root : view.roots)
            {
                if (view.Contains(root))
                {
                    RenderWorldEntityNode(root, view);
                }
            }
        }

        // Remaining empty area doubles as an "unparent" drop target: dragging
        // a row here makes it a root entity.
        ImVec2 avail = ImGui::GetContentRegionAvail();
        avail.x = avail.x < 1.0f ? 1.0f : avail.x;
        avail.y = avail.y < 24.0f ? 24.0f : avail.y;
        ImGui::Dummy(avail);
        if (ImGui::BeginDragDropTarget())
        {
            if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(kWorldEntityPayload))
            {
                const auto dragged =
                    Outliner::ResolveDrop(*m_world, m_worldDragSource, payload->Data, payload->DataSize);
                if (dragged != entt::null)
                {
                    ReparentWorldEntity(dragged, entt::null);
                }
            }
            ImGui::EndDragDropTarget();
        }

        ImGui::PopID();
        ImGui::EndChild();
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
        {
            m_pressedEye = entt::null;
            m_worldDragSource = entt::null;
        }
        // Clicking a parent's disclosure arrow can remove a live rename box in the same frame.
        if (m_renamingWorldEntity != entt::null && !m_renameFocusPending && !view.renameDrawn)
        {
            if (!ImGui::IsKeyPressed(ImGuiKey_Escape))
            {
                RenameWorldEntity(m_renamingWorldEntity, m_renameBuffer);
            }
            m_renamingWorldEntity = entt::null;
        }
        m_lastWorldSelection = m_selectionSink->GetSelectedEntity();
        // Commit after the last row and drag target: RecordAppliedDocumentMutation rebuilds the registry.
        if (view.toggle != entt::null)
        {
            Outliner::ToggleVisibility(m_selectionSink, m_world, view.toggle);
        }
    }

    void HierarchyPanel::RenderWorldEntityNode(::EntityID entity, Outliner::View& view)
    {
        entt::registry& registry = m_world->GetRegistry();
        if (!registry.valid(entity))
        {
            return;
        }

        const auto selected = m_selectionSink->GetSelectedEntity();
        const auto label = Outliner::Label(*m_world, entity);

        // Copy the children list before recursing: a drop handled mid-walk
        // mutates the live vectors (ReparentWorldEntity), which must not
        // invalidate this node's iteration.
        std::vector<::EntityID> children;
        const ::Transform* t = m_world->GetComponent<::Transform>(entity);
        if (t)
        {
            for (::EntityID c : t->children)
            {
                if (registry.valid(c) && Outliner::Parent(*m_world, c) == entity && view.Contains(c))
                {
                    children.push_back(c);
                }
            }
        }
        const bool hasChildren = !children.empty();
        const bool hasParent = t && t->parent != entt::null && registry.valid(t->parent);

        ImGui::PushID(static_cast<int>(static_cast<uint32_t>(entity)));

        ImGuiTreeNodeFlags flags =
            ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_DefaultOpen;
        if (!hasChildren)
        {
            flags |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen;
        }
        if (entity == selected)
        {
            flags |= ImGuiTreeNodeFlags_Selected;
        }

        if (m_renamingWorldEntity == entity)
        {
            ImGui::SetNextItemWidth(-1.0f);
            // Focus once, on the frame the rename starts. Re-focusing every frame pins the widget
            // active forever, which is what made the focus-loss exit below impossible.
            const bool justFocused = m_renameFocusPending;
            if (m_renameFocusPending)
            {
                ImGui::SetKeyboardFocusHere();
                m_renameFocusPending = false;
            }

            const bool committed =
                ImGui::InputText("##WorldRename", m_renameBuffer, sizeof(m_renameBuffer),
                                 ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
            view.renameDrawn = true;
            if (view.focus == entity)
            {
                ImGui::SetScrollHereY(.5f);
            }
            const bool cancelled = ImGui::IsKeyPressed(ImGuiKey_Escape);
            if (committed)
            {
                RenameWorldEntity(entity, m_renameBuffer);
                m_renamingWorldEntity = entt::null;
            }
            else if (cancelled)
            {
                m_renamingWorldEntity = entt::null;
            }
            else if (!justFocused && !ImGui::IsItemActive())
            {
                // Clicked away without Enter: commit, matching the legacy scene-object path. Without
                // this branch the rename could only be left with Enter or Escape, and an entity that
                // became unreachable left m_renamingWorldEntity set for the rest of the session,
                // disabling the panel's Delete / F2 / Ctrl+D shortcuts.
                RenameWorldEntity(entity, m_renameBuffer);
                m_renamingWorldEntity = entt::null;
            }

            // The node's children must keep rendering while its label is being edited, so recurse
            // under a plain indent instead of returning early.
            if (hasChildren)
            {
                ImGui::Indent();
                for (::EntityID child : children)
                {
                    RenderWorldEntityNode(child, view);
                }
                ImGui::Unindent();
            }

            ImGui::PopID();
            return;
        }

        const auto kind = Outliner::Kind(*m_world, entity);
        const auto visual = Outliner::Style(kind);
        const auto eye = Outliner::Visibility(*m_world, entity);
        const bool isEntityVisible = eye.visible;
        const auto textRole =
            !isEntityVisible || view.Context(entity) ? Spark::Ui::Role::TextSecondary : Spark::Ui::Role::TextPrimary;

        // Subtle alternating Outliner row tint + active selection bar
        const ImVec2 rowStart = ImGui::GetCursorScreenPos();
        const float rowAvailW = ImGui::GetContentRegionAvail().x;
        const float rowH = ImGui::GetFrameHeight();
        {
            ImDrawList* bgDl = ImGui::GetWindowDrawList();
            const uint32_t rowParity = static_cast<uint32_t>(entity) & 1u;
            if (entity != selected && rowParity == 1u)
            {
                bgDl->AddRectFilled(ImVec2(ImGui::GetWindowPos().x, rowStart.y),
                                    ImVec2(ImGui::GetWindowPos().x + ImGui::GetWindowWidth(), rowStart.y + rowH),
                                    Spark::Ui::Col(Spark::Ui::Role::SurfaceRaised, 0.25f));
            }
        }

        const float rightEdge = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x;
        const float eyeSlotW = Spark::Ui::Px(22.0f);
        const bool drewEye = eye.available && rowAvailW > Spark::Ui::Em(9.0f);

        ImGui::PushStyleColor(ImGuiCol_Header, Spark::Ui::ColV(Spark::Ui::Role::SurfaceSelected));
        ImGui::PushStyleColor(ImGuiCol_HeaderHovered, Spark::Ui::ColV(Spark::Ui::Role::SurfaceHover));
        ImGui::PushStyleColor(ImGuiCol_HeaderActive, Spark::Ui::ColV(Spark::Ui::Role::SurfaceSelected));
        if (hasChildren)
        {
            Outliner::OpenBranch(view, entity);
        }
        const float labelOffset = ImGui::GetTreeNodeToLabelSpacing() + ImGui::CalcTextSize(visual.icon).x +
                                  ImGui::GetStyle().ItemInnerSpacing.x;
        const float nameWidth = rowAvailW - labelOffset - (drewEye ? eyeSlotW : 0.f) - Spark::Ui::Px(6.f);
        const std::string shown = Spark::Ui::FitTextToWidth(label, nameWidth);
        // Draw the label as data. A user name containing "##" must not be parsed as an ImGui ID.
        const bool nodeOpen = ImGui::TreeNodeEx("##world_node", flags | ImGuiTreeNodeFlags_AllowOverlap, " ");
        ImGui::PopStyleColor(3);
        if (view.focus == entity)
        {
            ImGui::SetScrollHereY(.5f);
        }
        if (shown != label && ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))
        {
            ImGui::SetTooltip("%s", label.c_str());
        }

        // Semantic colored entity icon, left focus bar, WCAG-AA Type pill, and clickable Eye visibility toggle
        {
            const ImVec2 itemMin = ImGui::GetItemRectMin();
            const ImVec2 itemMax = ImGui::GetItemRectMax();
            ImDrawList* dl = ImGui::GetWindowDrawList();

            // Draw semantic colored icon right after the tree arrow at full 1.0f contrast
            const float arrowWidth = ImGui::GetTreeNodeToLabelSpacing();
            const ImVec2 iconPos(itemMin.x + arrowWidth,
                                 itemMin.y + (itemMax.y - itemMin.y - ImGui::GetFontSize()) * 0.5f);
            dl->AddText(iconPos, Spark::Ui::Col(isEntityVisible ? visual.ink : Spark::Ui::Role::TextSecondary),
                        visual.icon);
            dl->AddText({itemMin.x + labelOffset, iconPos.y}, Spark::Ui::Col(textRole), shown.c_str());

            // Subtle bottom row hairline
            dl->AddLine(ImVec2(ImGui::GetWindowPos().x, itemMax.y),
                        ImVec2(ImGui::GetWindowPos().x + ImGui::GetWindowWidth(), itemMax.y),
                        Spark::Ui::Col(Spark::Ui::Role::BorderSubtle, 0.25f));

            if (entity == selected)
            {
                dl->AddRectFilled(ImVec2(ImGui::GetWindowPos().x, itemMin.y),
                                  ImVec2(ImGui::GetWindowPos().x + Spark::Ui::Px(3.0f), itemMax.y),
                                  Spark::Ui::Col(Spark::Ui::Role::AccentFill));
            }

            const float textWidth = ImGui::CalcTextSize(shown.c_str()).x;
            if (shown == label)
            {
                const Spark::Ui::ScopedFont monoSmall(Spark::Ui::FontRole::MonoSmall);
                const ImVec2 badgeSize = ImGui::CalcTextSize(Outliner::Title(kind));
                const ImVec2 pillPad = Spark::Ui::Px2(5.0f, 1.5f);
                const float pillW = badgeSize.x + pillPad.x * 2.0f;
                const float pillH = badgeSize.y + pillPad.y * 2.0f;
                const float pillX = rightEdge - eyeSlotW - pillW - Spark::Ui::Px(6.0f);
                if (pillX > itemMin.x + labelOffset + textWidth + Spark::Ui::Px(5))
                {
                    const float pillY = itemMin.y + (itemMax.y - itemMin.y - pillH) * 0.5f;
                    const ImVec2 pillMin(pillX, pillY);
                    const ImVec2 pillMax(pillX + pillW, pillY + pillH);
                    // Opaque SurfaceSunken pill + full 1.0f alpha semantic ink guarantees >= 5.66:1 WCAG AA
                    // contrast in Professional Light (and >= 7.5:1 in Dark / >= 10:1 in High Contrast).
                    dl->AddRectFilled(pillMin, pillMax, Spark::Ui::Col(Spark::Ui::Role::SurfaceSunken),
                                      Spark::Ui::Px(3.0f));
                    dl->AddRect(pillMin, pillMax, Spark::Ui::Col(Spark::Ui::Role::BorderSubtle, 0.85f),
                                Spark::Ui::Px(3.0f));
                    dl->AddText(ImVec2(pillMin.x + pillPad.x, pillMin.y + pillPad.y),
                                Spark::Ui::Col(isEntityVisible ? visual.ink : Spark::Ui::Role::TextSecondary),
                                Outliner::Title(kind));
                }
            }

            if (drewEye)
            {
                const char* eyeGlyph = isEntityVisible ? ICON_FA_EYE : ICON_FA_EYE_SLASH;
                const ImVec2 eyeSize = ImGui::CalcTextSize(eyeGlyph);
                const ImVec2 eyeMin(rightEdge - eyeSlotW, itemMin.y);
                const ImVec2 eyeMax(rightEdge, itemMax.y);
                const ImVec2 mouse = ImGui::GetIO().MousePos;
                const bool eyeHovered = ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) &&
                                        mouse.x >= eyeMin.x && mouse.x <= eyeMax.x && mouse.y >= eyeMin.y &&
                                        mouse.y <= eyeMax.y;
                dl->AddText(ImVec2(eyeMin.x + (eyeSlotW - eyeSize.x) * 0.5f,
                                   itemMin.y + (itemMax.y - itemMin.y - eyeSize.y) * 0.5f),
                            Spark::Ui::Col(eyeHovered ? Spark::Ui::Role::TextPrimary
                                                      : (isEntityVisible ? Spark::Ui::Role::TextSecondary
                                                                         : Spark::Ui::Role::TextDisabled)),
                            eyeGlyph);
                if (eyeHovered)
                {
                    ImGui::SetTooltip("%s", isEntityVisible ? "Hide entity" : "Show entity");
                }
                if (Outliner::EyeButton(m_pressedEye, entity, eyeHovered))
                {
                    view.toggle = entity;
                }
            }
        }

        const bool clickedInsideEyeSlot = drewEye && ImGui::GetIO().MousePos.x >= rightEdge - eyeSlotW;
        const bool rowClicked =
            ImGui::IsItemClicked(ImGuiMouseButton_Left) && !ImGui::IsItemToggledOpen() && !clickedInsideEyeSlot;
        const bool rowConfirmed =
            ImGui::IsItemFocused() && !ImGui::GetIO().WantTextInput &&
            (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false));
        if (rowClicked || rowConfirmed)
        {
            Outliner::Select(m_selectionSink, m_world, selected, entity);
        }

        if (rowClicked && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
        {
            BeginWorldEntityRename(entity);
        }

        // Drag source: carry the raw entity id.
        if (m_pressedEye == entt::null && ImGui::BeginDragDropSource())
        {
            m_worldDragSource = entity;
            const auto raw = static_cast<uint32_t>(entity);
            ImGui::SetDragDropPayload(kWorldEntityPayload, &raw, sizeof(raw));
            ImGui::TextUnformatted(label.c_str());
            ImGui::EndDragDropSource();
        }

        // Drop target: reparent the dragged entity under this one.
        if (ImGui::BeginDragDropTarget())
        {
            if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(kWorldEntityPayload))
            {
                const auto dragged =
                    Outliner::ResolveDrop(*m_world, m_worldDragSource, payload->Data, payload->DataSize);
                if (dragged != entt::null)
                {
                    ReparentWorldEntity(dragged, entity);
                }
            }
            ImGui::EndDragDropTarget();
        }

        // Context menu: explicit Set-Parent escape hatches.
        if (ImGui::BeginPopupContextItem("##WorldEntityCtx"))
        {
            if (eye.available &&
                ImGui::MenuItem(isEntityVisible ? ICON_FA_EYE " Hide entity" : ICON_FA_EYE_SLASH " Show entity"))
            {
                view.toggle = entity;
            }
            if (!hasParent)
            {
                ImGui::BeginDisabled();
            }
            if (ImGui::MenuItem(ICON_FA_LEVEL_UP_ALT " Unparent"))
            {
                ReparentWorldEntity(entity, entt::null);
            }
            if (!hasParent)
            {
                ImGui::EndDisabled();
            }
            const bool canParentToSelection = selected != entt::null && selected != entity && registry.valid(selected);
            if (!canParentToSelection)
            {
                ImGui::BeginDisabled();
            }
            if (ImGui::MenuItem(ICON_FA_SITEMAP " Set Parent: Selected Entity"))
            {
                ReparentWorldEntity(entity, selected);
            }
            if (!canParentToSelection)
            {
                ImGui::EndDisabled();
            }
            ImGui::Separator();
            if (ImGui::MenuItem(ICON_FA_EDIT " Rename", "F2"))
            {
                BeginWorldEntityRename(entity);
            }
            if (ImGui::MenuItem(ICON_FA_COPY " Duplicate", "Ctrl+D"))
            {
                SceneEditTools::DuplicateEntity(*m_world, entity);
            }
            ImGui::EndPopup();
        }

        if (nodeOpen && hasChildren)
        {
            for (::EntityID child : children)
            {
                RenderWorldEntityNode(child, view);
            }
            ImGui::TreePop();
        }

        ImGui::PopID();
    }

    void HierarchyPanel::ReparentWorldEntity(::EntityID child, ::EntityID newParent)
    {
        // Same undo surface as rename/duplicate; refuses cycles and no-ops.
        if (!m_world || !SceneEditTools::CommitEntityReparent(*m_world, child, newParent))
        {
            return;
        }

        SPARK_LOG_INFO(Spark::LogCategory::Editor, "Reparented ECS entity %u under %s", static_cast<uint32_t>(child),
                       newParent == entt::null ? "<root>" : std::to_string(static_cast<uint32_t>(newParent)).c_str());
    }

    void HierarchyPanel::RenderObjectNode(SceneObject* object, int depth)
    {
        if (!object)
        {
            return;
        }
        if (!m_showInactiveObjects && !object->active)
        {
            return;
        }

        auto children = GetChildObjects(object->id);
        bool hasChildren = !children.empty();

        ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_OpenOnArrow;
        if (!hasChildren)
        {
            flags |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen;
        }
        if (IsObjectSelected(object->id))
        {
            flags |= ImGuiTreeNodeFlags_Selected;
        }

        const char* icon = GetObjectIcon(object);

        ImGui::PushID(static_cast<int>(object->id));

        // Inline rename mode
        if (m_renamingObject == object->id)
        {
            ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
            ImGui::SetKeyboardFocusHere();
            if (ImGui::InputText("##Rename", m_renameBuffer, sizeof(m_renameBuffer),
                                 ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll))
            {
                std::string newName = m_renameBuffer;
                if (!newName.empty())
                {
                    RenameObject(m_renamingObject, newName);
                }
                m_renamingObject = INVALID_OBJECT_ID;
            }
            // Cancel on Escape or losing focus
            if (ImGui::IsKeyPressed(ImGuiKey_Escape))
            {
                m_renamingObject = INVALID_OBJECT_ID;
            }
            if (!ImGui::IsItemActive() && m_renamingObject == object->id)
            {
                // The input just lost focus without Enter -- commit
                std::string newName = m_renameBuffer;
                if (!newName.empty() && newName != object->name)
                {
                    RenameObject(m_renamingObject, newName);
                }
                m_renamingObject = INVALID_OBJECT_ID;
            }
        }
        else
        {
            // Grey out inactive objects
            if (!object->active)
            {
                ImGui::PushStyleColor(ImGuiCol_Text, Spark::Ui::ColV(Spark::Ui::Role::TextDisabled));
            }

            if (hasChildren && !m_searchFilter.empty())
            {
                ImGui::SetNextItemOpen(true);
            }
            bool nodeOpen;
            if (m_showObjectIDs)
            {
                nodeOpen = ImGui::TreeNodeEx("##node", flags, "%s %s [%llu]", icon, object->name.c_str(),
                                             (unsigned long long)object->id);
            }
            else
            {
                nodeOpen = ImGui::TreeNodeEx("##node", flags, "%s %s", icon, object->name.c_str());
            }

            // Selected rows carry a 2 px strip at the left edge in the focus colour. ImGuiCol_NavCursor
            // reads transparent mid-frame while the focus-ring hook owns the cursor, so use the token.
            if (IsObjectSelected(object->id))
            {
                const ImVec2 itemMin = ImGui::GetItemRectMin();
                const ImVec2 itemMax = ImGui::GetItemRectMax();
                ImGui::GetWindowDrawList()->AddRectFilled(
                    ImVec2(ImGui::GetWindowPos().x, itemMin.y),
                    ImVec2(ImGui::GetWindowPos().x + Spark::Ui::Px(2.0f), itemMax.y),
                    Spark::Ui::Col(Spark::Ui::Role::BorderFocus));
            }

            if (!object->active)
            {
                ImGui::PopStyleColor();
            }

            // Selection
            if (ImGui::IsItemClicked())
            {
                bool addToSelection = ImGui::GetIO().KeyCtrl;
                SelectObject(object->id, addToSelection);
            }

            // Double-click to rename
            if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
            {
                m_renamingObject = object->id;
                strncpy(m_renameBuffer, object->name.c_str(), sizeof(m_renameBuffer) - 1);
                m_renameBuffer[sizeof(m_renameBuffer) - 1] = '\0';
            }

            // Drag source
            if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID))
            {
                ObjectID dragID = object->id;
                ImGui::SetDragDropPayload("HIERARCHY_OBJECT", &dragID, sizeof(ObjectID));
                ImGui::Text("%s %s", icon, object->name.c_str());
                ImGui::EndDragDropSource();
            }

            // Drop target
            if (ImGui::BeginDragDropTarget())
            {
                if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("HIERARCHY_OBJECT"))
                {
                    ObjectID draggedID = *static_cast<const ObjectID*>(payload->Data);
                    if (draggedID != object->id)
                    {
                        MoveObject(draggedID, object->id);
                    }
                }
                ImGui::EndDragDropTarget();
            }

            // Context menu
            if (ImGui::BeginPopupContextItem("##ObjContext"))
            {
                RenderObjectContextMenu(object);
                ImGui::EndPopup();
            }

            // Render children
            if (nodeOpen && hasChildren)
            {
                for (auto* child : children)
                {
                    if (m_searchFilter.empty() || ObjectOrDescendantPassesFilter(child))
                    {
                        RenderObjectNode(child, depth + 1);
                    }
                }
                ImGui::TreePop();
            }
        }

        ImGui::PopID();
    }

    void HierarchyPanel::RenderObjectContextMenu(SceneObject* object)
    {
        if (!object)
        {
            return;
        }

        ImGui::Text("%s", object->name.c_str());
        ImGui::Separator();

        if (ImGui::MenuItem(ICON_FA_EDIT " Rename"))
        {
            m_renamingObject = object->id;
            strncpy(m_renameBuffer, object->name.c_str(), sizeof(m_renameBuffer) - 1);
            m_renameBuffer[sizeof(m_renameBuffer) - 1] = '\0';
        }
        if (ImGui::MenuItem(ICON_FA_COPY " Duplicate"))
        {
            DuplicateObject(object->id);
        }
        if (ImGui::MenuItem(ICON_FA_TRASH " Delete"))
        {
            DeleteObject(object->id);
        }

        ImGui::Separator();
        if (ImGui::BeginMenu(ICON_FA_PLUS " Create Child"))
        {
            if (ImGui::MenuItem("Empty"))
            {
                CreateObject("Empty", object->id);
            }
            if (ImGui::MenuItem("Cube"))
            {
                CreateObject("Cube", object->id);
            }
            if (ImGui::MenuItem("Sphere"))
            {
                CreateObject("Sphere", object->id);
            }
            ImGui::EndMenu();
        }

        if (object->transform.parentID != INVALID_OBJECT_ID)
        {
            if (ImGui::MenuItem(ICON_FA_LEVEL_UP_ALT " Unparent"))
            {
                MoveObject(object->id, INVALID_OBJECT_ID);
            }
        }
    }

    void HierarchyPanel::RenderEmptyContextMenu()
    {
        if (ImGui::BeginPopup("EmptyContextMenu"))
        {
            if (ImGui::MenuItem(ICON_FA_CUBE " Create Empty"))
            {
                CreateObject("Empty");
            }
            if (ImGui::BeginMenu(ICON_FA_CUBE " 3D Object"))
            {
                if (ImGui::MenuItem("Cube"))
                {
                    CreateObject("Cube");
                }
                if (ImGui::MenuItem("Sphere"))
                {
                    CreateObject("Sphere");
                }
                if (ImGui::MenuItem("Plane"))
                {
                    CreateObject("Plane");
                }
                ImGui::EndMenu();
            }

            ImGui::Separator();

            // Entity presets — pre-configured game objects for no-code workflows
            if (ImGui::BeginMenu(ICON_FA_MAGIC " Create From Preset"))
            {
                auto& presetMgr = Spark::ECS::EntityPresetManager::GetInstance();
                auto categories = presetMgr.GetPresetsByCategory();

                for (const auto& [category, presetNames] : categories)
                {
                    if (ImGui::BeginMenu(category.c_str()))
                    {
                        for (const auto& name : presetNames)
                        {
                            const auto* preset = presetMgr.FindPreset(name);
                            if (preset && ImGui::MenuItem(name.c_str()))
                            {
                                CreateObject(preset->name);
                            }
                            if (preset && ImGui::IsItemHovered())
                            {
                                ImGui::SetTooltip("%s", preset->description.c_str());
                            }
                        }
                        ImGui::EndMenu();
                    }
                }

                if (categories.empty())
                {
                    ImGui::TextDisabled("No presets registered");
                }

                ImGui::EndMenu();
            }

            ImGui::EndPopup();
        }
    }

    bool HierarchyPanel::HandleObjectDragDrop(SceneObject* draggedObject, SceneObject* targetObject)
    {
        if (!draggedObject || !targetObject || !m_scene)
        {
            return false;
        }

        // Prevent parenting to self
        if (draggedObject->id == targetObject->id)
        {
            return false;
        }

        // Prevent circular parenting: walk up from target to ensure dragged isn't an ancestor
        ObjectID checkID = targetObject->transform.parentID;
        while (checkID != INVALID_OBJECT_ID)
        {
            if (checkID == draggedObject->id)
            {
                return false; // would create cycle
            }
            SceneObject* parent = m_scene->FindObject(checkID);
            if (!parent)
            {
                break;
            }
            checkID = parent->transform.parentID;
        }

        MoveObject(draggedObject->id, targetObject->id);
        return true;
    }

    const char* HierarchyPanel::GetObjectIcon(const SceneObject* object) const
    {
        if (!object)
        {
            return ICON_FA_CUBE;
        }

        // Check component types first
        for (auto type : object->componentTypes)
        {
            if (type == ComponentType::CAMERA)
            {
                return ICON_FA_CAMERA;
            }
            if (type == ComponentType::LIGHT)
            {
                return ICON_FA_LIGHTBULB;
            }
            if (type == ComponentType::AUDIO_SOURCE)
            {
                return ICON_FA_VOLUME_UP;
            }
            if (type == ComponentType::PARTICLE_SYSTEM)
            {
                return ICON_FA_FIRE;
            }
        }

        // Fallback: check name for hints
        if (object->name.contains("Camera"))
        {
            return ICON_FA_CAMERA;
        }
        if (object->name.contains("Light"))
        {
            return ICON_FA_LIGHTBULB;
        }
        if (object->name.contains("Player"))
        {
            return ICON_FA_CROSSHAIRS;
        }

        return ICON_FA_CUBE;
    }

    std::vector<SceneObject*> HierarchyPanel::GetChildObjects(ObjectID parentID) const
    {
        std::vector<SceneObject*> children;
        if (!m_scene)
        {
            return children;
        }

        for (auto& obj : m_scene->objects)
        {
            if (obj.transform.parentID == parentID)
            {
                children.push_back(&obj);
            }
        }
        return children;
    }

    bool HierarchyPanel::PassesFilter(const SceneObject* object) const
    {
        return object && Spark::Ui::ContainsIgnoreCase(object->name, m_searchFilter);
    }

    bool HierarchyPanel::ObjectOrDescendantPassesFilter(const SceneObject* object) const
    {
        if (PassesFilter(object))
        {
            return true;
        }

        auto children = GetChildObjects(object->id);
        for (auto* child : children)
        {
            if (ObjectOrDescendantPassesFilter(child))
            {
                return true;
            }
        }
        return false;
    }

    // ============================================================================
    // Undoable Scene Mutations
    // ============================================================================

    ObjectID HierarchyPanel::CreateObject(const std::string& name, ObjectID parentID)
    {
        if (!m_scene)
        {
            return INVALID_OBJECT_ID;
        }

        ObjectID newID = m_scene->GetNextObjectID();
        SceneFile* capturedScene = m_scene;

        auto& history = Spark::Editor::CommandHistory::GetInstance();
        history.Execute(std::make_unique<Spark::Editor::LambdaCommand>(
            [capturedScene, newID, name, parentID]()
            {
                SceneObject obj;
                obj.id = newID;
                obj.name = name;
                obj.transform.parentID = parentID;
                capturedScene->objects.push_back(obj);

                // Add to parent's child list
                if (parentID != INVALID_OBJECT_ID)
                {
                    SceneObject* parent = capturedScene->FindObject(parentID);
                    if (parent)
                    {
                        parent->transform.childIDs.push_back(newID);
                    }
                }
            },
            [capturedScene, newID, parentID]()
            {
                // Remove from parent's child list
                if (parentID != INVALID_OBJECT_ID)
                {
                    SceneObject* parent = capturedScene->FindObject(parentID);
                    if (parent)
                    {
                        auto& children = parent->transform.childIDs;
                        children.erase(std::remove(children.begin(), children.end(), newID), children.end());
                    }
                }

                // Remove from objects
                auto& objs = capturedScene->objects;
                objs.erase(
                    std::remove_if(objs.begin(), objs.end(), [newID](const SceneObject& o) { return o.id == newID; }),
                    objs.end());
            },
            "Create Object '" + name + "'"));

        SelectObject(newID);
        SPARK_LOG_INFO(Spark::LogCategory::Editor, "Created object '%s' (ID=%llu, parent=%llu)", name.c_str(),
                       (unsigned long long)newID, (unsigned long long)parentID);
        NotifyObjectOperation("create", newID);
        return newID;
    }

    ObjectID HierarchyPanel::DuplicateObject(ObjectID objectID)
    {
        if (!m_scene)
        {
            return INVALID_OBJECT_ID;
        }

        SceneObject* original = m_scene->FindObject(objectID);
        if (!original)
        {
            return INVALID_OBJECT_ID;
        }

        ObjectID newID = m_scene->GetNextObjectID();
        SceneObject copyData = *original;
        copyData.id = newID;
        copyData.name = original->name + " (Copy)";
        copyData.transform.childIDs.clear(); // Don't copy children references

        SceneFile* capturedScene = m_scene;

        auto& history = Spark::Editor::CommandHistory::GetInstance();
        history.Execute(std::make_unique<Spark::Editor::LambdaCommand>(
            [capturedScene, copyData]()
            {
                capturedScene->objects.push_back(copyData);

                // Add to parent's child list if parented
                if (copyData.transform.parentID != INVALID_OBJECT_ID)
                {
                    SceneObject* parent = capturedScene->FindObject(copyData.transform.parentID);
                    if (parent)
                    {
                        parent->transform.childIDs.push_back(copyData.id);
                    }
                }
            },
            [capturedScene, newID, copyData]()
            {
                if (copyData.transform.parentID != INVALID_OBJECT_ID)
                {
                    SceneObject* parent = capturedScene->FindObject(copyData.transform.parentID);
                    if (parent)
                    {
                        auto& children = parent->transform.childIDs;
                        children.erase(std::remove(children.begin(), children.end(), newID), children.end());
                    }
                }

                auto& objs = capturedScene->objects;
                objs.erase(
                    std::remove_if(objs.begin(), objs.end(), [newID](const SceneObject& o) { return o.id == newID; }),
                    objs.end());
            },
            "Duplicate '" + original->name + "'"));

        SelectObject(newID);
        SPARK_LOG_INFO(Spark::LogCategory::Editor, "Duplicated object '%s' as ID=%llu", original->name.c_str(),
                       (unsigned long long)newID);
        NotifyObjectOperation("duplicate", newID);
        return newID;
    }

    void HierarchyPanel::DeleteObject(ObjectID objectID)
    {
        if (!m_scene)
        {
            return;
        }

        SceneObject* obj = m_scene->FindObject(objectID);
        if (!obj)
        {
            return;
        }

        // Recursively collect objectID plus every descendant so none of them
        // are left behind with transform.parentID pointing at a deleted,
        // no-longer-resolvable object (an orphan with a dead parent link).
        std::vector<ObjectID> subtreeIDs;
        std::function<void(ObjectID)> collectSubtree = [&](ObjectID id)
        {
            subtreeIDs.push_back(id);
            SceneObject* current = m_scene->FindObject(id);
            if (!current)
            {
                return;
            }
            for (ObjectID childID : current->transform.childIDs)
            {
                collectSubtree(childID);
            }
        };
        collectSubtree(objectID);

        // Capture full object state for undo
        SceneObject savedObj = *obj;
        SceneFile* capturedScene = m_scene;

        std::vector<SceneObject> savedSubtree;
        savedSubtree.reserve(subtreeIDs.size());
        for (ObjectID id : subtreeIDs)
        {
            SceneObject* subtreeObj = m_scene->FindObject(id);
            if (subtreeObj)
            {
                savedSubtree.push_back(*subtreeObj);
            }
        }

        // Also capture associated components for the whole subtree
        std::vector<Component> savedComponents;
        for (auto& c : m_scene->components)
        {
            if (Spark::ContainerUtils::Contains(subtreeIDs, c.objectID))
            {
                savedComponents.push_back(c);
            }
        }

        // Remove the whole subtree from selection, not just the root
        for (ObjectID id : subtreeIDs)
        {
            m_selectedSet.erase(id);
        }
        m_selectedObjects.erase(std::remove_if(m_selectedObjects.begin(), m_selectedObjects.end(),
                                               [&subtreeIDs](ObjectID id)
                                               { return Spark::ContainerUtils::Contains(subtreeIDs, id); }),
                                m_selectedObjects.end());

        auto& history = Spark::Editor::CommandHistory::GetInstance();
        history.Execute(std::make_unique<Spark::Editor::LambdaCommand>(
            [capturedScene, objectID, subtreeIDs]()
            {
                // Remove from parent child list
                SceneObject* toDelete = capturedScene->FindObject(objectID);
                if (toDelete && toDelete->transform.parentID != INVALID_OBJECT_ID)
                {
                    SceneObject* parent = capturedScene->FindObject(toDelete->transform.parentID);
                    if (parent)
                    {
                        auto& children = parent->transform.childIDs;
                        children.erase(std::remove(children.begin(), children.end(), objectID), children.end());
                    }
                }

                // Remove components for the whole subtree
                auto& comps = capturedScene->components;
                comps.erase(std::remove_if(comps.begin(), comps.end(), [&subtreeIDs](const Component& c)
                                           { return Spark::ContainerUtils::Contains(subtreeIDs, c.objectID); }),
                            comps.end());

                // Remove the whole subtree of objects
                auto& objs = capturedScene->objects;
                objs.erase(std::remove_if(objs.begin(), objs.end(), [&subtreeIDs](const SceneObject& o)
                                          { return Spark::ContainerUtils::Contains(subtreeIDs, o.id); }),
                           objs.end());

                // Observers may inspect the scene synchronously, including during redo.
                for (ObjectID id : subtreeIDs)
                {
                    SelectionManager::GetInstance().PurgeEntity(id);
                }
            },
            [capturedScene, savedObj, savedSubtree, savedComponents]()
            {
                // Re-add the whole subtree (each saved SceneObject already
                // carries its own childIDs list, so descendant linkage is
                // restored automatically)
                for (const auto& subtreeObj : savedSubtree)
                {
                    capturedScene->objects.push_back(subtreeObj);
                }

                // Re-add components
                for (const auto& c : savedComponents)
                {
                    capturedScene->components.push_back(c);
                }

                // Re-add the root to its original parent's child list
                if (savedObj.transform.parentID != INVALID_OBJECT_ID)
                {
                    SceneObject* parent = capturedScene->FindObject(savedObj.transform.parentID);
                    if (parent)
                    {
                        parent->transform.childIDs.push_back(savedObj.id);
                    }
                }
            },
            "Delete '" + savedObj.name + "'"));

        SPARK_LOG_INFO(Spark::LogCategory::Editor, "Deleted object '%s' (ID=%llu)", savedObj.name.c_str(),
                       (unsigned long long)objectID);
        NotifySelectionChanged();
        NotifyObjectOperation("delete", objectID);
    }

    void HierarchyPanel::RenameObject(ObjectID objectID, const std::string& newName)
    {
        if (!m_scene)
        {
            return;
        }
        SceneObject* obj = m_scene->FindObject(objectID);
        if (!obj)
        {
            return;
        }

        std::string oldName = obj->name;
        SceneFile* capturedScene = m_scene;

        auto& history = Spark::Editor::CommandHistory::GetInstance();
        history.Execute(std::make_unique<Spark::Editor::LambdaCommand>(
            [capturedScene, objectID, newName]()
            {
                SceneObject* o = capturedScene->FindObject(objectID);
                if (o)
                {
                    o->name = newName;
                }
            },
            [capturedScene, objectID, oldName]()
            {
                SceneObject* o = capturedScene->FindObject(objectID);
                if (o)
                {
                    o->name = oldName;
                }
            },
            "Rename '" + oldName + "' to '" + newName + "'"));

        SPARK_LOG_DEBUG(Spark::LogCategory::Editor, "Renamed object ID=%llu: '%s' -> '%s'",
                        (unsigned long long)objectID, oldName.c_str(), newName.c_str());
        NotifyObjectOperation("rename", objectID);
    }

    void HierarchyPanel::MoveObject(ObjectID objectID, ObjectID newParentID)
    {
        if (!m_scene)
        {
            return;
        }
        SceneObject* obj = m_scene->FindObject(objectID);
        if (!obj)
        {
            return;
        }

        // Prevent circular parenting
        if (newParentID != INVALID_OBJECT_ID)
        {
            ObjectID checkID = newParentID;
            while (checkID != INVALID_OBJECT_ID)
            {
                if (checkID == objectID)
                {
                    return; // Would create a cycle
                }
                SceneObject* parent = m_scene->FindObject(checkID);
                if (!parent)
                {
                    break;
                }
                checkID = parent->transform.parentID;
            }
        }

        ObjectID oldParentID = obj->transform.parentID;
        SceneFile* capturedScene = m_scene;

        auto& history = Spark::Editor::CommandHistory::GetInstance();
        history.Execute(std::make_unique<Spark::Editor::LambdaCommand>(
            [capturedScene, objectID, newParentID, oldParentID]()
            {
                SceneObject* o = capturedScene->FindObject(objectID);
                if (!o)
                {
                    return;
                }

                // Remove from old parent's child list
                if (oldParentID != INVALID_OBJECT_ID)
                {
                    SceneObject* oldParent = capturedScene->FindObject(oldParentID);
                    if (oldParent)
                    {
                        auto& children = oldParent->transform.childIDs;
                        children.erase(std::remove(children.begin(), children.end(), objectID), children.end());
                    }
                }

                // Set new parent
                o->transform.parentID = newParentID;

                // Add to new parent's child list
                if (newParentID != INVALID_OBJECT_ID)
                {
                    SceneObject* newParent = capturedScene->FindObject(newParentID);
                    if (newParent)
                    {
                        newParent->transform.childIDs.push_back(objectID);
                    }
                }
            },
            [capturedScene, objectID, newParentID, oldParentID]()
            {
                SceneObject* o = capturedScene->FindObject(objectID);
                if (!o)
                {
                    return;
                }

                // Remove from new parent's child list
                if (newParentID != INVALID_OBJECT_ID)
                {
                    SceneObject* newParent = capturedScene->FindObject(newParentID);
                    if (newParent)
                    {
                        auto& children = newParent->transform.childIDs;
                        children.erase(std::remove(children.begin(), children.end(), objectID), children.end());
                    }
                }

                // Restore old parent
                o->transform.parentID = oldParentID;

                if (oldParentID != INVALID_OBJECT_ID)
                {
                    SceneObject* oldParent = capturedScene->FindObject(oldParentID);
                    if (oldParent)
                    {
                        oldParent->transform.childIDs.push_back(objectID);
                    }
                }
            },
            "Reparent Object"));

        // Auto-expand the new parent
        if (newParentID != INVALID_OBJECT_ID)
        {
            ExpandObject(newParentID);
        }

        SPARK_LOG_DEBUG(Spark::LogCategory::Editor, "Reparented object ID=%llu: parent %llu -> %llu",
                        (unsigned long long)objectID, (unsigned long long)oldParentID, (unsigned long long)newParentID);
        NotifyObjectOperation("reparent", objectID);
    }

    void HierarchyPanel::UpdateSelection()
    {
        // Verify all selected objects still exist
        if (!m_world && !m_scene)
        {
            ClearSelection();
            return;
        }

        std::vector<ObjectID> validSelection;
        for (auto id : m_selectedObjects)
        {
            if (m_world ? (id <= UINT32_MAX && m_world->GetRegistry().valid(static_cast<::EntityID>(id)))
                        : m_scene->FindObject(id) != nullptr)
            {
                validSelection.push_back(id);
            }
        }

        if (validSelection.size() != m_selectedObjects.size())
        {
            SetSelectedObjects(validSelection);
        }
    }

    void HierarchyPanel::NotifySelectionChanged()
    {
        // Mirror our selection state into the editor-wide SelectionManager
        // singleton so that observers (InspectorPanel, gizmo system,
        // collaborative session, etc.) all see a single source of truth
        // instead of subscribing to each panel's private callback. The
        // m_syncingFromSelectionManager guard breaks the loop when the
        // mirror update is itself triggered by an external Select call.
        if (!m_syncingFromSelectionManager)
        {
            std::vector<EntityId> ids;
            ids.reserve(m_selectedObjects.size());
            for (auto id : m_selectedObjects)
            {
                ids.push_back(static_cast<EntityId>(id));
            }
            m_syncingFromSelectionManager = true;
            SelectionManager::GetInstance().SelectMultiple(ids);
            m_syncingFromSelectionManager = false;
        }

        if (m_selectionCallback)
        {
            m_selectionCallback(m_selectedObjects);
        }
    }

    void HierarchyPanel::NotifyObjectOperation(const std::string& operation, ObjectID objectID)
    {
        if (m_objectOperationCallback)
        {
            m_objectOperationCallback(operation, objectID);
        }
        m_needsSelectionUpdate = true;
        m_filterCacheDirty = true;
    }

    void HierarchyPanel::ResetToDefault()
    {
        // Every command on the undo/redo stack captured a raw SceneFile*
        // into the scene we are about to discard below (see the
        // LambdaCommand captures in DeleteObject/DuplicateObject/
        // RenameObject/MoveObject). Clear the history *before* freeing
        // m_ownedScene, otherwise a subsequent Ctrl+Z (Undo) re-executes a
        // stale command against a freed SceneFile -- use-after-free.
        Spark::Editor::CommandHistory::GetInstance().Clear();

        // Create an owned scene if none is set externally
        m_ownedScene = std::make_unique<SceneFile>();
        m_scene = m_ownedScene.get();

        m_scene->objects.clear();
        m_scene->components.clear();
        m_selectedObjects.clear();
        m_selectedSet.clear();
        m_expandedObjects.clear();
        m_filterCacheDirty = true;
        m_searchFilter.clear();
        m_searchBuffer[0] = '\0';

        // Populate with standard default objects
        CreateObject("Main Camera");
        CreateObject("Directional Light");
        CreateObject("Ground Plane");

        std::cout << "Scene hierarchy reset to default\n";
    }

    std::vector<std::string> HierarchyPanel::GetSceneObjects() const
    {
        std::vector<std::string> names;
        if (m_scene)
        {
            names.reserve(m_scene->objects.size());
            for (const auto& obj : m_scene->objects)
            {
                names.push_back(obj.name);
            }
        }
        return names;
    }

} // namespace SparkEditor
