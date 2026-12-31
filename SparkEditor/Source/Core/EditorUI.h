/**
 * @file EditorUI.h
 * @brief Core UI management system for the Spark Engine Editor with advanced features
 * @author Spark Engine Team
 * @date 2025
 * 
 * This file defines the main UI controller that manages all editor panels,
 * layout, themes, and user interface interactions with enhanced logging,
 * crash handling, and comprehensive layout management.
 */

#pragma once

#include <imgui.h>
#include <chrono>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <vector>
#include <string>
#include <memory>
#include <unordered_map>
#include <functional>
#include <chrono>

#include "EditorDocument.h"
#include "EditorLogger.h"
#include "EditorAppearanceWindow.h"
#include "EditorLayoutManager.h"
#include "EditorNotificationManager.h"
#include "EditorPreferences.h"
#include "EditorStartPage.h"
#include "EditorCrashHandler.h"
#include "EditorRecovery.h"
#include "ProjectManager.h"
#include "../UndoRedo/UndoRedoManager.h"
#include "../CommandHistory.h"
#include "../Prefabs/PrefabManager.h"
#include "../Search/CommandPalette.h"
#include "Engine/Editor/PlayModeManager.h"
#include "../Communication/CollaborativeEditSession.h"
#include "../Communication/LiveEditBridge.h"
#include "Engine/ECS/Components.h"

#ifdef _WIN32
#include "Graphics/GraphicsEngine.h"
struct ID3D11Device;
struct ID3D11DeviceContext;
#endif

namespace SparkEditor
{
    class PlayControlPanel;
    struct WorkspacePreset;

    /// Destructive document operation waiting for unsaved-change confirmation.
    enum class DocumentTransitionAction
    {
        None,
        NewScene,
        OpenSceneDialog,
        OpenScenePath, ///< Open a known scene file (Start page recent scenes)
        OpenProject,
        CreateProject,
        Exit
    };

    enum class UnsavedChangesDecision
    {
        Save,
        Discard,
        Cancel
    };

    /// Small, UI-independent state machine used by every destructive document
    /// transition. Keeping the decision logic separate makes it possible to
    /// prove that Cancel and failed saves never release the pending action.
    class DocumentTransitionGuard
    {
      public:
        bool Request(DocumentTransitionAction action, bool documentDirty)
        {
            if (action == DocumentTransitionAction::None || m_pending != DocumentTransitionAction::None)
                return false;
            if (!documentDirty)
                return true;
            m_pending = action;
            return false;
        }

        DocumentTransitionAction Resolve(UnsavedChangesDecision decision, bool saveSucceeded = true)
        {
            if (m_pending == DocumentTransitionAction::None)
                return DocumentTransitionAction::None;
            if (decision == UnsavedChangesDecision::Cancel)
            {
                m_pending = DocumentTransitionAction::None;
                return DocumentTransitionAction::None;
            }
            if (decision == UnsavedChangesDecision::Save && !saveSucceeded)
                return DocumentTransitionAction::None;

            const DocumentTransitionAction ready = m_pending;
            m_pending = DocumentTransitionAction::None;
            return ready;
        }

        bool HasPending() const { return m_pending != DocumentTransitionAction::None; }
        DocumentTransitionAction GetPending() const { return m_pending; }

      private:
        DocumentTransitionAction m_pending = DocumentTransitionAction::None;
    };

    // Forward declarations
    enum class PanelCategory : uint8_t;
    class EditorPanel;
    class EditorPluginManager;
    class ProjectBrowserPanel;
    class HierarchyPanel;
    struct EditorConfig; // Forward declare instead of defining

    /**
 * @brief UI update statistics
 */
    struct UIStats
    {
        float frameTime = 0.0f;
        float averageFrameTime = 0.0f;
        int drawCalls = 0;
        size_t memoryUsage = 0;
        int visiblePanels = 0;
        int totalPanels = 0;
        float layoutSwitchTime = 0.0f;
        std::chrono::steady_clock::time_point lastUpdate;
    };

    /**
 * @brief Simple UI management system for the Spark Engine Editor
 */
    class EditorUI
    {
      public:
        EditorUI();
        ~EditorUI();

        bool Initialize(const EditorConfig& config);
        void Update(float deltaTime);
        void Render();
        void Shutdown();

        // Simple panel management
        bool IsPanelVisible(const std::string& panelName) const;
        void SetPanelVisible(const std::string& panelName, bool visible);
        bool QueueTakeRender(const std::string& name, bool gif);
        bool TakeRenderFinished() const { return m_takeSucceeded || !m_takeError.empty(); }
        bool TakeRenderSucceeded() const { return m_takeSucceeded; }
        const std::string& TakeRenderError() const { return m_takeError; }

        // Simple accessors
        EditorLayoutManager* GetLayoutManager() const { return m_layoutManager.get(); }
        EditorLogger* GetLogger() const { return m_logger.get(); }
        EditorCrashHandler* GetCrashHandler() const { return m_crashHandler; }
        ProjectManager* GetProjectManager() { return m_projectManager.get(); }
        /// @brief The single process-wide undo/redo history — the same
        /// UndoRedoManager singleton that Spark::Editor::CommandHistory wraps
        /// and that SwapWorld() clears before freeing the old World. All undo
        /// surfaces (Ctrl+Z, Edit menu, command palette, UndoHistory panel)
        /// MUST operate on this instance; a second private instance would be
        /// invisible to SwapWorld()'s history-clear and re-open the
        /// use-after-free window on scene replacement.
        UndoRedoManager* GetUndoRedoManager() { return &UndoRedoManager::GetInstance(); }
        PrefabManager* GetPrefabManager() { return m_prefabManager.get(); }
        CommandPalette* GetCommandPalette() { return m_commandPalette.get(); }
        CollaborativeEditSession* GetCollabSession() { return m_collabSession.get(); }
        LiveEditBridge* GetLiveEditBridge() { return m_liveEditBridge.get(); }

        /// @brief The single live ECS World being edited (the document). Owned by
        /// the EditorDocument member; panels (SceneView, Hierarchy, Inspector)
        /// hold a non-owning pointer to it via their own SetWorld().
        World* GetWorld() const { return m_document.GetWorld(); }

        /// @brief The currently selected ECS entity (Unit C2) — the
        /// document-level selection for World-backed panels (Hierarchy
        /// publishes it, Inspector (C3) consumes it). Distinct from the
        /// legacy SceneFile SelectionManager used by the dormant SceneFile
        /// hierarchy path. entt::null when nothing is selected.
        ::EntityID GetSelectedEntity() const { return m_document.GetSelectedEntity(); }
        void SetSelectedEntity(::EntityID e) { m_document.SetSelectedEntity(e); }

        /// @brief Set non-owning pointer to the plugin manager (owned by EditorApplication)
        void SetPluginManager(EditorPluginManager* pluginManager) { m_pluginManager = pluginManager; }

        // Project operations (triggered from menu bar)
        void QueueDroppedAsset(const std::filesystem::path& path);
        void ShowNewProjectDialog();
        void ShowOpenProjectDialog();
        void ShowProjectBrowser();
        /// Route project replacement through the unsaved-scene decision gate.
        /// A true result means the request either completed or is awaiting the
        /// user's Save/Discard/Cancel decision.
        bool RequestOpenProject(const std::string& projectPath);
        bool RequestCreateProject(const std::string& projectName, const std::string& parentDirectory,
                                  ProjectTemplate templateType, const std::string& description);

        /// @brief Active viewport transform tool. The main toolbar, the W/E/R
        /// hotkeys, the command palette and the Scene View toolbar all publish
        /// through SetTransformTool(), which is what the viewport gizmo reads.
        enum class TransformTool
        {
            Move,
            Rotate,
            Scale
        };

        /// @brief Select the transform tool and push it to the Scene View gizmo.
        void SetTransformTool(TransformTool tool);

        /// Document operations shared by menus, shortcuts, command palette,
        /// and World-backed panels. These are the only scene model the editor
        /// renders and serializes. The entity and snapshot operations forward
        /// to EditorDocument, which records them on CommandHistory.
        void NewScene();
        void ShowOpenSceneDialog();
        /// @brief Open @p path after the unsaved-changes check (Start page recent scenes).
        void RequestOpenScenePath(const std::string& path);
        bool SaveScene();
        bool CreateDocumentEntity(const std::string& name) { return m_document.CreateEntity(name); }
        bool DeleteSelectedDocumentEntity() { return m_document.DeleteSelected(); }
        std::string CaptureDocumentSnapshot() const { return m_document.Capture(); }
        bool RecordAppliedDocumentMutation(const std::string& before, const std::string& description)
        {
            return m_document.RecordApplied(before, description);
        }

        // Simple layout operations
        bool SaveLayout(const std::string& layoutName, const std::string& description = "");
        bool LoadLayout(const std::string& layoutName);
        void ResetToDefaultLayout();

        // Simple theme operations
        void ApplyTheme(const std::string& themeName);
        const std::string& GetCurrentTheme() const { return m_currentTheme; }

        // Notifications. duration / seconds <= 0 use the severity default (Info/Success 4 s, Warning 8 s);
        // errors stay until dismissed.
        void ShowNotification(const std::string& message, const std::string& type = "info", float duration = 0.0f);
        void Notify(NotificationSeverity severity, std::string title, std::string body = {}, float seconds = 0.0f);
        /// @brief Open the notification history (View > Notifications, the command palette); it does not need the
        ///        status bar, so toasts pushed off screen stay reachable while the bar is hidden.
        void OpenNotificationHistory() { m_notificationHistoryRequested = true; }

        // View > Appearance, Help > Welcome and the UI-scale shortcuts.
        void OpenAppearanceWindow() { m_appearanceWindow.Open(); }
        void OpenStartPage() { m_startPage.Open(); }
        /// @brief Grow (+1) or shrink (-1) the user UI scale one 12.5 % step; 0 resets it to 100 %.
        void StepUiScale(int direction);

        /// @brief Take the preferences EditorApplication read at startup (the only read of the file).
        /// @param prefs    Normalized preferences; EditorUI owns, edits and saves them from now on.
        /// @param persist  False in test mode, or when the file could not be read and must not be overwritten.
        /// @details Call before Initialize(), which applies them. Without this call the defaults apply and nothing
        ///          is saved.
        void AdoptPreferences(EditorPreferences prefs, bool persist);

        /// @brief Re-read the operating system appearance when the stored appearance is "system" (Match
        ///        Windows) and re-apply the palette. Called before NewFrame after Windows reports a change.
        void FollowSystemAppearance();

        // Simple command system
        std::string ExecuteCommand(const std::string& command);
        void RegisterCommand(const std::string& name,
                             std::function<std::string(const std::vector<std::string>&)> handler,
                             const std::string& description = "");

        // Simple engine status
        void SetFrameNumber(uint64_t frameNumber);
        UIStats GetStats() const;
        void SetEngineConnected(bool connected);
        bool IsEngineConnected() const { return m_engineConnected; }

        // Simple asset and scene info
        void UpdateAssetDatabaseInfo(int assetCount, size_t memoryUsage);
        void UpdateSceneInfo(int objectCount, int selectedCount);

        // Simple recovery
        bool HasRecoveryData();
        /** @brief UI-thread request to persist the next healthy document boundary. Owns no World or callback. */
        void RequestRecoveryCapture()
        {
            m_recoveryCaptureRequested = true;
            m_playDirty = true;
        }

        // Exit request (set by File > Exit)
        bool IsExitRequested() const { return m_exitRequested; }
        /// Request application shutdown through the same unsaved-document gate
        /// used by New/Open. Returns true only when shutdown may proceed now.
        bool RequestExitWithConfirmation();
        /// Cancel a confirmed exit when final project persistence fails.
        void ClearExitRequest() { m_exitRequested = false; }

#ifdef _WIN32
        // Pass graphics device to panels that need it (SceneView)
        void SetGraphicsDevice(ID3D11Device* device, ID3D11DeviceContext* context);

        /// @brief Get the editor's GraphicsEngine, attached to the editor's own
        /// D3D11 device via InitializeFromDevice() (no swapchain). Null until
        /// SetGraphicsDevice() has been called. Lets panels (SceneView) drive
        /// Spark::RenderWorldBasic() through the shared basic-shader path.
        GraphicsEngine* GetGraphics() { return m_graphics.get(); }
#endif

        // Scene management helpers
        bool SaveCurrentScene(const std::string& path);

        /// @brief Load a reflected scene JSON (as written by SaveCurrentScene)
        /// into a fresh ::World, make it the document World, and re-wire the
        /// caching panels (SceneView, Hierarchy) so they don't dangle a
        /// pointer to the old World. Returns false (leaving the current
        /// World untouched) if the load fails.
        bool OpenScene(const std::string& path);

        const std::string& GetCurrentSceneName() const { return m_currentSceneName; }
        bool IsSceneModified() const
        {
            // m_sceneModified is only flipped true on one menu path (GameObject
            // creation in EditorMenuBar.cpp) and is therefore unreliable on its
            // own. Every edit path that actually mutates the document --
            // hierarchy create/delete/duplicate/rename/reparent, Inspector
            // property edits, gizmo drags -- routes through
            // Spark::Editor::CommandHistory::Execute(), which maintains a
            // precise monotonic-sequence dirty flag (IsModified()) independent
            // of which UI surface triggered the command. OR the two together
            // so no edit path can under-report unsaved changes.
            return m_sceneModified || Spark::Editor::CommandHistory::GetInstance().IsModified();
        }

        // Simple file operations
        bool ImportLayout(const std::string& filePath);
        bool ExportLayout(const std::string& filePath);

        // Simple dialog
        void ShowModalDialog(const std::string& title, std::function<void()> content,
                             const std::unordered_map<std::string, std::function<void()>>& buttons);

      private:
        // Core systems
        std::unique_ptr<EditorLogger> m_logger;
        std::unique_ptr<EditorLayoutManager> m_layoutManager;
        EditorCrashHandler* m_crashHandler = nullptr;
        std::unique_ptr<ProjectManager> m_projectManager;
        std::shared_ptr<ProjectBrowserPanel> m_projectBrowserPanel;
        std::unique_ptr<PrefabManager> m_prefabManager;
        std::unique_ptr<CommandPalette> m_commandPalette;

        // Plugin manager (non-owning, owned by EditorApplication)
        EditorPluginManager* m_pluginManager = nullptr;

        // Panel management
        std::unordered_map<std::string, std::shared_ptr<EditorPanel>> m_panels;

        // Configuration - store as pointer to avoid incomplete type issues
        std::unique_ptr<EditorConfig> m_config;

        // UI state
        bool m_isInitialized = false;
        std::string m_currentTheme = "Ember Studio";
        bool m_showDemoWindow = false;
        bool m_firstFrame = true;
        bool m_defaultDockLayoutResetRequested = false;
        const WorkspacePreset* m_workspacePreset = nullptr; // Borrowed from kWorkspacePresets.

        // Appearance, Start page and the persisted preferences behind them, adopted from EditorApplication's single
        // startup read. Test-mode launches never write the preferences file (m_persistPreferences stays false), so
        // smoke runs cannot change user settings; neither does a session whose file could not be read.
        EditorPreferences m_preferences;
        bool m_persistPreferences = false;
        bool m_notificationHistoryRequested = false; ///< OpenNotificationHistory() was called; opens next Render()
        EditorAppearanceWindow m_appearanceWindow;
        EditorStartPage m_startPage;
        ImGuiID m_leftDockId = 0;        ///< Left dock node (Hierarchy)
        ImGuiID m_rightDockId = 0;       ///< Right dock node (Inspector & contextual tools)
        ImGuiID m_bottomDockId = 0;      ///< Bottom dock node (Console, Asset Browser, diagnostics)
        ImGuiID m_centreDockId = 0;      ///< Centre dock node (Scene View, Game View, Start, graph/material editors)
        std::string m_pendingFocusPanel; ///< Panel key to focus on next RenderPanels() pass

        // Toolbar Layout dropdown: Save Layout As and Delete run as top-level popups opened by these requests.
        bool m_saveLayoutAsRequested = false;
        bool m_deleteLayoutRequested = false;
        std::string m_layoutPendingDelete;
        char m_layoutNameBuffer[EditorLayoutManager::kMaxLayoutNameLength + 1] = {};
        std::string m_layoutNameError;
        // Dear ImGui docking settings must be loaded before any window is
        // begun for the frame.  Menu actions run while the dockspace window
        // is already active, so LoadLayout queues the ini file here and
        // Render consumes it at the start of the following frame.
        std::string m_pendingLayoutIniPath;
        uint64_t m_frameNumber = 0;

        // Statistics tracking
        mutable UIStats m_stats;
        std::chrono::steady_clock::time_point m_lastStatsUpdate;

        // Status tracking
        bool m_engineConnected = false;
        int m_sceneObjectCount = 0;
        int m_assetDatabaseSize = 0;
        size_t m_assetMemoryUsage = 0;

        // Notifications — owned EditorNotificationManager handles state + rendering.
        std::unique_ptr<EditorNotificationManager> m_notificationManager;

        // Dialog state
        struct ModalDialog
        {
            std::string title;
            std::function<void()> content;
            std::unordered_map<std::string, std::function<void()>> buttons;
            bool isOpen = false;
        };
        ModalDialog m_currentDialog;

        // Commands
        std::unordered_map<std::string, std::function<std::string(const std::vector<std::string>&)>> m_commands;

        // Performance metrics
        std::vector<float> m_frameTimeHistory;
        static constexpr size_t MAX_FRAME_HISTORY = 60;

        // Recovery records are captured only while a document World exists. A
        // valid pending snapshot blocks new captures until the user restores
        // or discards it, so an older recovery record cannot be silently
        // replaced before its explicit decision UI is shown.
        std::unique_ptr<EditorRecoveryStore> m_recoveryStore;
        uint64_t m_recoveryHistoryListener = 0;
        bool m_recoveryCaptureRequested = false;
        EditorRecoveryController m_recoveryController;
        EditorRecoveryCaptureGate m_recoveryCaptureGate;
        std::deque<std::string> m_recentRecoveryOperations;
        std::chrono::steady_clock::time_point m_lastRecoveryCapture{};
        uint64_t m_lastCapturedSequence = 0;
        uint64_t m_lastObservedEditSequence = 0;
        size_t m_lastObservedUndoDepth = 0;
        size_t m_lastObservedRedoDepth = 0;
        bool m_recoveryRecordInvalid = false;
        bool m_recoveryWriteFailureShown = false;
        EditorRecoveryDialogState m_lastRenderedRecoveryDialogState = EditorRecoveryDialogState::Hidden;
        static constexpr size_t kMaxRecoveryOperations = 50;
        static constexpr std::chrono::seconds kRecoveryCaptureInterval{30};

        // Additional member variable for selected objects count
        int m_selectedObjectCount = 0;

        /// @brief Authoritative state-preview manager (snapshot/time/counters; no gameplay-system tick)
        Spark::Editor::PlayModeManager m_playModeManager;

        TransformTool m_currentTool = TransformTool::Move;

        enum class TransformSpace
        {
            World,
            Local
        };
        TransformSpace m_transformSpace = TransformSpace::World;

        // The document: the single live ECS World being edited and the
        // selected entity (entt::null when nothing is selected). Panels that
        // display/manipulate scene content (SceneView, Hierarchy, Inspector)
        // are wired to its World via non-owning World* accessors; Hierarchy
        // publishes the selection and the Inspector consumes it.
        EditorDocument m_document;
        ::EntityID m_selectedEntityBeforePlay = entt::null;

#ifdef _WIN32
        // GraphicsEngine attached to the editor's own D3D11 device (via
        // InitializeFromDevice(), no swapchain) — lets SceneViewPanel drive
        // Spark::RenderWorldBasic() through the shared basic-shader path.
        std::unique_ptr<GraphicsEngine> m_graphics;
#endif

        // Collaborative editing — multi-user session management
        std::unique_ptr<CollaborativeEditSession> m_collabSession;

        // Live edit bridge — forwards edits to running AreaServer
        std::unique_ptr<LiveEditBridge> m_liveEditBridge;

        // Exit state
        bool m_exitRequested = false;
        bool m_takeRequested = false;
        bool m_takeSucceeded = false;
        std::string m_takeError;

        // Scene state
        std::string m_currentScenePath;
        std::string m_currentSceneName = "Untitled";
        bool m_sceneModified = false;
        bool m_sceneModifiedBeforePlay = false;
        DocumentTransitionGuard m_documentTransitionGuard;
        std::string m_pendingProjectPath;
        std::string m_pendingScenePath; ///< Scene for DocumentTransitionAction::OpenScenePath
        std::string m_pendingProjectName;
        std::string m_pendingProjectParentDirectory;
        std::string m_pendingProjectDescription;
        ProjectTemplate m_pendingProjectTemplate = ProjectTemplate::Blank3D;

        // Helper methods
        /// @brief Atomically replace the edited document World. Clears the
        /// undo/redo command history FIRST (so no queued command can reference
        /// the about-to-be-freed old World — prevents use-after-free on a later
        /// Undo/Redo), then installs newWorld in m_document, then calls
        /// RewirePanelsToWorld(). Both OpenScene() and the initial world
        /// creation in SetGraphicsDevice() route through it.
        void SwapWorld(std::unique_ptr<::World> newWorld);
        void StopPlayModeForDocumentTransition();
        PlayControlPanel* ProjectControls();
        bool IsProjectPlaying();
        void PlayProject();
        void StopProject();
        bool PublishPlayScene(std::string& error);
        void ReleasePlayScene();
        void UpdatePlayScene();
        std::string m_playRoot;
        std::string m_playSnapshot;
        std::string m_lastPlayContents;
        bool m_playSyncFailed = false;
        bool m_playPublishing = false;
        bool m_playDirty = false;
        std::chrono::steady_clock::time_point m_nextPlayHeartbeat{};
        std::chrono::steady_clock::time_point m_nextPlaySync{};
        bool RequestDocumentTransition(DocumentTransitionAction action);
        bool ExecuteDocumentTransition(DocumentTransitionAction action);
        void ClearPendingProjectTransition();
        void NewSceneNow();
        void ResetWorldAfterProjectClose();
        void ShowOpenSceneDialogNow();
        void RenderUnsavedChangesDialog();
        std::string UnsavedProjectAssets(DocumentTransitionAction action, std::string* firstPanel = nullptr) const;
        std::string GetCanonicalActiveProjectIdentity() const;
        std::string GetProjectRelativeCurrentScenePath() const;
        void RecordRecoveryOperation(const std::string& description);
        void ResetRecoveryCaptureTracking();
        void ObserveDocumentHistoryForRecovery();
        void CaptureRecoveryIfDue(bool force);
        bool PersistRecoverySnapshotOnUiThread(uint64_t editSequence);
        void OfferMatchingRecoveryForCurrentProject();
        void ClearPendingRecoveryOffer();
        void SuppressRecoveryAfterExplicitDocumentDiscard();
        bool RestorePendingRecovery();
        bool DiscardPendingRecovery();
        void ClearMatchingRecoveryAfterSuccessfulSave();
        void RenderRecoveryModal();

        /// @brief Wire document-backed panels to the current World and EditorUI.
        /// Re-points cached World pointers, clears stale selection, and gives
        /// selection consumers their platform-neutral EditorUI owner. Must be
        /// called any time the World is (re)assigned.
        void RewirePanelsToWorld();
        void SelectPrimaryWorldEntity();
        void RenderMainMenuBar();
        void RenderFileMenu();
        void RenderFileSceneItems();
        void RenderFileProjectItems();
        void RenderEditMenu();
        void RenderGameObjectMenu();
        void RenderGameObject3DSubMenu(const std::function<void(const std::string&)>& createObject);
        void RenderGameObject2DSubMenu();
        void RenderGameObjectVolumeSubMenu(const std::function<void(const std::string&)>& createObject);
        void RenderGameObjectSpecializedSubMenus(const std::function<void(const std::string&)>& createObject);
        // Window menu panels are now rendered dynamically by PanelCategory
        // in RenderWindowMenu() — no per-category submenu functions needed.
        void RenderWindowMenu();
        void RenderViewMenu();
        void RenderFPSToolsMenu();
        void RenderBuildMenu();
        void RenderHelpMenu();
        void RenderToolbar();
        void RenderToolbarQuickActions();
        void RenderToolbarTransformTools();
        void RenderToolbarPlayControls(float btnSize);
        void RenderToolbarSnapControls();
        void RenderToolbarRightCluster();
        void RenderToolbarLayoutMenu();
        void SelectWorkspace(const WorkspacePreset& preset, bool startup);
        ImGuiID ResolvePreferredDockNode(const std::string& panelKey, PanelCategory category) const;
        void RenderStatusBar();
        void RenderStatusBarMetrics();
        void RenderLayoutDialogs();
        void RenderStartPage();
        void StartFirstPlayGuide();
        void RenderFirstPlayGuide(float sceneLeft, float sceneTop);
        bool m_showPanelHelp = false;
        std::string m_helpPanel;
        void RenderDroppedAssets();
        std::vector<std::string> m_pendingDrops;
        std::string m_dropProject;
        std::string m_dropFolder;
        bool m_dropPopupRequested = false;
        uint64_t m_guideSequence = 0;
        ::EntityID m_guideSelection = entt::null;
        float m_guidePositionX = 0.f;
        std::string m_guidePreviousSession;
        bool NeedsPreviewCamera() const;
        void RenderAppearanceWindow();
        void RenderNotificationHistory();
        void SavePreferences();
        void CommitPreferenceChange();
        void RememberRecentScene(const std::string& scenePath);
        void RenderPanels();
        void RenderModalDialogs();
        void SetupDefaultDockLayout(ImGuiID dockspaceId);
        /// "###<panel id>" dock window name of the panel registered under @p panelKey; empty when there is none.
        std::string PanelDockWindowName(const char* panelKey) const;
        void UpdateStats(float deltaTime);
        void CreatePanels();
        void CreateCorePanels(
            const std::function<void(const std::string&, std::shared_ptr<EditorPanel>)>& registerPanel);
        void CreateToolAndContentPanels(
            const std::function<void(const std::string&, std::shared_ptr<EditorPanel>)>& registerPanel);
        void InitializePanelIcons();
        void InitializePanelCategories();
        void SetDefaultPanelVisibility();
        void InitializeCommandPalette();
        void HandleKeyboardShortcuts();

        // Initialize() helpers — split for readability
        void InitializeManagers(const EditorConfig& config);
        void WireCallbacks();

        // InitializeCommandPalette() helpers — grouped by domain
        void RegisterPanelToggleCommands();
        void RegisterEditCommands();
        void RegisterSceneCommands();
        void RegisterToolCommands();

        // Update() helpers — separate input from tick logic
        void ProcessSceneShortcuts();
        void ProcessGlobalHotkeys();
    };

} // namespace SparkEditor
