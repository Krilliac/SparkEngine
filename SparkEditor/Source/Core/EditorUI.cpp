/**
 * @file EditorUI.cpp
 * @brief Core editor UI system — lifecycle, rendering dispatch, layout, commands
 *
 * Panel creation is in EditorPanelFactory.cpp.
 * Menu bar and toolbar rendering are in EditorMenuBar.cpp.
 */

#include "EditorUI.h"
#include "EditorDockLayout.h"
#include "Engine/ECS/Components/CoreComponents.h"
#include "SceneManager/ReflectedSceneSerializer.h" // Spark::SaveWorld/LoadWorld — full-fidelity scene round-trip (C4)
#include "EditorTheme.h"
#include "EditorFonts.h"
#include "EditorIcons.h"
#include <SparkUI/Fonts.h>
#include <SparkUI/Glyphs.h>
#include <SparkUI/Runtime.h>
#include <SparkUI/Widgets.h>
#include "Core/FaultIsolation.h"
#include "Utils/SparkConsole.h"
#include "Utils/Validate.h"
#include "Utils/LogMacros.h"
#include "../Panels/SceneViewPanel.h"
#include "../Panels/BasicMaterialEditorPanel.h"
#include "../Panels/ConsolePanel.h"
#include "../Panels/AssetAuditGraph.h"
#include "../Panels/HierarchyPanel.h"
#include "../Panels/SelectionManager.h"
#include "TutorialSystem.h"
#include "../Panels/InspectorPanel.h"
#include "../Panels/AssetBrowserPanel.h"
#include "../Panels/GameViewPanel.h"
#include "../Panels/CinematicSequencerPanel.h"
#include "../Panels/PlayControlPanel.h"
#include "../Panels/ScriptEditorPanel.h"
#include "EditorPanelHelp.h"
#include "Utils/SaveFileDurability.h"
#include "../Panels/WeaponEditorPanel.h"
#include "../Panels/FPSToolsPanel.h"
#include "../Panels/ProjectBrowserPanel.h"
#include "../Panels/DebugVisualizerPanel.h"
#include "../Panels/ObjectPlacementPanel.h"
#include "../Panels/BuildCookPanel.h"
#include "../Panels/GameModuleSelectorPanel.h"
#include "../Utils/EditorProcessLaunch.h"
#include "../Panels/SpriteEditorPanel.h"
#include "../Panels/TilemapEditorPanel.h"
#include "../Panels/SpriteAnimationEditorPanel.h"
#include "../Panels/Physics2DPanel.h"
#include "../Panels/UndoHistoryPanel.h"
#include "../Panels/SceneStatisticsPanel.h"
#include "../Panels/PrefabEditorPanel.h"
#include "../Panels/VisualScriptPanel.h"
#include "VisualScriptAttachment.h"
#include "../Panels/SearchPanel.h"
#include "../Panels/DedicatedServerPanel.h"
#include "../Panels/MaterialEditorPanel.h"
#include "../Panels/PlayModeToolbarPanel.h"
#include "../Panels/DialogueEditorPanel.h"
#include "../Panels/AIEditorPanel.h"
#include "../Panels/SplineEditorPanel.h"
#include "../Panels/ParticleEditorPanel.h"
#include "../Panels/EventMonitorPanel.h"
#include "../Panels/SaveSystemPanel.h"
#include "../Panels/LocalizationPanel.h"
#include "../Panels/WeatherFogPanel.h"
#include "../Terrain/TerrainEditor.h"
#include "../Profiler/PerformanceProfiler.h"
#include "EditorCrashHandler.h"
#include "EditorPluginManager.h"
#include "EditorApplication.h"
#include "../Workflow/BuiltinWorkflows.h"
#include <imgui.h>
#include <imgui_internal.h>
#include <iostream>
#include <algorithm>
#include <memory>
#include <filesystem>
#include <fstream>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <limits>
#include <stdexcept>
#include <utility>

#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#else
#include <unistd.h>
#endif

namespace SparkEditor
{
    namespace
    {
        std::filesystem::path PathFromUtf8(std::string_view value)
        {
#ifdef _WIN32
            if (value.empty())
                return {};
            if (value.size() > static_cast<size_t>(std::numeric_limits<int>::max()))
                throw std::runtime_error("UTF-8 path is too long");
            const int sourceLength = static_cast<int>(value.size());
            const int wideLength =
                MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), sourceLength, nullptr, 0);
            if (wideLength <= 0)
                throw std::runtime_error("Path is not valid UTF-8");
            std::wstring wide(static_cast<size_t>(wideLength), L'\0');
            if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), sourceLength, wide.data(),
                                    wideLength) != wideLength)
                throw std::runtime_error("Could not convert UTF-8 path");
            return std::filesystem::path(wide);
#else
            return std::filesystem::path(value);
#endif
        }

        std::string PathToUtf8(const std::filesystem::path& value)
        {
            const std::u8string utf8 = value.generic_u8string();
            return {reinterpret_cast<const char*>(utf8.data()), utf8.size()};
        }

        std::string FormatRecoveryCapturedTime(int64_t capturedUnixMilliseconds)
        {
            if (capturedUnixMilliseconds <= 0)
            {
                return "Unknown time";
            }

            const auto seconds =
                std::chrono::duration_cast<std::chrono::seconds>(std::chrono::milliseconds(capturedUnixMilliseconds))
                    .count();
            const std::time_t timestamp = static_cast<std::time_t>(seconds);
            std::tm localTime{};
#ifdef _WIN32
            if (localtime_s(&localTime, &timestamp) != 0)
                return "Unknown time";
#else
            if (localtime_r(&timestamp, &localTime) == nullptr)
            {
                return "Unknown time";
            }
#endif

            char buffer[64]{};
            if (std::strftime(buffer, sizeof(buffer), "%Y-%m-%d %H:%M:%S", &localTime) == 0)
            {
                return "Unknown time";
            }
            return buffer;
        }
    } // namespace

    EditorUI::EditorUI()
    {
        m_crashHandler = &EditorCrashHandler::GetInstance();
        m_notificationManager = std::make_unique<EditorNotificationManager>();

        // Every document mutation recorded by EditorDocument feeds crash
        // recovery the same way; every snapshot restore re-points the panels.
        m_document.SetHooks(
            [this](const std::string& description)
            {
                auto& history = Spark::Editor::CommandHistory::GetInstance();
                RecordRecoveryOperation(description);
                m_recoveryCaptureGate.NoteNewMutation();
                m_lastObservedEditSequence = history.GetEditSequence();
                m_lastObservedUndoDepth = history.UndoCount();
                m_lastObservedRedoDepth = history.RedoCount();
                CaptureRecoveryIfDue(true);
                m_recoveryCaptureRequested = false;
            },
            [this]()
            {
                RewirePanelsToWorld();
                ::World* world = m_document.GetWorld();
                m_playModeManager.SetRegistry(&world->GetRegistry(), static_cast<uint32_t>(world->GetEntityCount()));
            });
    }

    EditorUI::~EditorUI()
    {
        Spark::Editor::CommandHistory::GetInstance().RemoveChangeListener(m_recoveryHistoryListener);
        m_recoveryHistoryListener = 0;
        if (m_isInitialized)
        {
            Shutdown();
        }
    }

    bool EditorUI::Initialize(const EditorConfig& config)
    {
        SPARK_TRACE_ENTER(Spark::LogCategory::Editor);
        auto& console = Spark::SimpleConsole::GetInstance();
        console.LogInfo("Initializing Enhanced EditorUI with full configuration...");

        try
        {
            m_config = std::unique_ptr<EditorConfig>(new EditorConfig(config));

            // Stand up all subsystem managers and create panels
            InitializeManagers(config);

            // Play-in-editor must restore the complete reflected document, not
            // just the small legacy binary component subset.
            m_playModeManager.SetSnapshotCallbacks(
                [this](std::vector<uint8_t>& data)
                {
                    const std::string json = m_document.Capture();
                    data.assign(json.begin(), json.end());
                    if (data.empty())
                    {
                        return false;
                    }
                    m_selectedEntityBeforePlay = m_document.GetSelectedEntity();
                    m_sceneModifiedBeforePlay = m_sceneModified;
                    return Spark::Editor::CommandHistory::GetInstance().BeginTransientSession();
                },
                [this](const std::vector<uint8_t>& data)
                {
                    // The snapshot callback above produced this text in-process.
                    // Restore preserves the World object's address and all
                    // pre-play command objects. Commands capture this World and
                    // stable entity IDs; replacing it via SwapWorld used to
                    // discard the entire document undo history on every Stop.
                    const std::string json(data.begin(), data.end());
                    if (!m_document.Restore(json, m_selectedEntityBeforePlay))
                    {
                        Spark::Editor::CommandHistory::GetInstance().RollbackTransientSession();
                        return false;
                    }
                    m_sceneModified = m_sceneModifiedBeforePlay;
                    Spark::Editor::CommandHistory::GetInstance().RollbackTransientSession();
                    return true;
                });

            Spark::Editor::PlayModeCallbacks playCallbacks;
            playCallbacks.onExitPlay = []()
            {
                auto& history = Spark::Editor::CommandHistory::GetInstance();
                // keepChangesOnStop intentionally skips the restore callback.
                if (history.IsTransientSessionActive())
                {
                    history.CommitTransientSession();
                }
            };
            m_playModeManager.SetCallbacks(playCallbacks);

            // Register command palette actions (after panels are created)
            InitializeCommandPalette();

            // Register built-in editor workflows (Build, Scene, etc.)
            RegisterBuiltinWorkflows();

            // Wire project-opened / project-closed callbacks into panels
            WireCallbacks();
            if (!config.testMode && !m_preferences.lastLayout.empty())
            {
                if (!LoadLayout(m_preferences.lastLayout))
                {
                    console.LogWarning("Could not restore layout " + m_preferences.lastLayout +
                                       ". Using default panels.");
                }
            }
            else if (!config.testMode && !m_preferences.workspacePreset.empty())
            {
                for (const auto& preset : kWorkspacePresets)
                {
                    if (m_preferences.workspacePreset == preset.name)
                    {
                        SelectWorkspace(preset, true);
                        break;
                    }
                }
            }

            // Honour --project before deciding whether the browser is needed.
            // This value was previously parsed and then ignored.
            // Bounded CI launches use testMode to suppress interactive browser
            // UI, but an explicit project path must still exercise the real
            // project-open path.  Keeping the browser guard below testMode
            // preserves unattended startup while making --project meaningful
            // for executable smoke tests.
            if (m_projectManager && !config.projectPath.empty() && config.projectPath != ".")
            {
                std::string openError;
                if (!m_projectManager->OpenProject(config.projectPath, &openError))
                {
                    console.LogWarning("Could not open startup project: " +
                                       (openError.empty() ? config.projectPath : openError));
                }
                else if (!openError.empty())
                {
                    console.LogWarning(openError);
                }
            }

            // Show project browser on startup if no project is loaded (skip in test mode)
            if (!config.testMode && m_projectManager && !m_projectManager->HasOpenProject())
            {
                if (m_projectBrowserPanel)
                {
                    m_projectBrowserPanel->ShowBrowser();
                }
            }

            // Preferences back the Appearance window, the Start page and the recent-scene list. EditorApplication
            // read them once and handed them over through AdoptPreferences(); a test-mode launch keeps the defaults
            // in memory and never writes the user's file, whatever was adopted.
            if (config.testMode)
            {
                m_persistPreferences = false;
            }

            // Apply startup theme (CLI --theme override, else Ember Studio — matches hi-fi design)
            const std::string themeName = config.startupTheme.empty() ? "Ember Studio" : config.startupTheme;
            console.LogInfo("Applying theme: " + themeName);
            ApplyTheme(themeName);
            console.LogSuccess("Theme applied");

            // The Start page opens on first run and while "Show at startup" stays on; never in test mode.
            if (!config.testMode && m_preferences.showStartPage)
            {
                m_startPage.Open();
            }

            m_isInitialized = true;
            SPARK_LOG_INFO(Spark::LogCategory::Editor, "EditorUI initialized successfully");
            console.LogSuccess("Enhanced EditorUI initialized successfully");
            return true;
        }
        catch (const std::exception& e)
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Editor, "EditorUI::Initialize exception: %s", e.what());
            console.LogError("Exception in EditorUI::Initialize: " + std::string(e.what()));
            return false;
        }
        catch (...)
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Editor, "EditorUI::Initialize unknown exception");
            console.LogError("Unknown exception in EditorUI::Initialize");
            return false;
        }
    }

    void EditorUI::InitializeManagers(const EditorConfig& /*config*/)
    {
        auto& console = Spark::SimpleConsole::GetInstance();
        console.LogInfo("Using enhanced initialization for production use");

        // Crash handler
        console.LogInfo("Initializing crash handler...");
        // Crash artefacts belong under the per-user editor data directory, not in
        // whatever directory the editor happened to be launched from.
        const std::string crashDirectory = ProjectManager::GetEditorDataDirectory() + "/Crashes";
        if (m_crashHandler && m_crashHandler->Initialize(crashDirectory))
        {
            console.LogSuccess("Crash handler initialized successfully");
        }
        else
        {
            console.LogWarning("Crash handler initialization failed");
        }

        // Project manager + browser panel
        console.LogInfo("Initializing project manager...");
        m_projectManager = std::make_unique<ProjectManager>();
        if (m_projectManager->Initialize())
        {
            console.LogSuccess("Project manager initialized");
        }
        else
        {
            console.LogWarning("Project manager initialization failed");
        }
        m_recoveryStore =
            std::make_unique<EditorRecoveryStore>(PathFromUtf8(ProjectManager::GetEditorDataDirectory()) / "Crashes");
        if (m_recoveryHistoryListener == 0)
        {
            // ICommand execution can replace the World or run before the rest
            // of a document mutation finishes. Defer serialization until Update.
            m_recoveryHistoryListener =
                Spark::Editor::CommandHistory::GetInstance().OnChange([this]() { RequestRecoveryCapture(); });
        }
        m_projectBrowserPanel = std::make_shared<ProjectBrowserPanel>(m_projectManager.get());
        m_projectBrowserPanel->SetOpenProjectRequestHandler([this](const std::string& projectPath)
                                                            { return RequestOpenProject(projectPath); });
        m_projectBrowserPanel->SetCreateProjectRequestHandler(
            [this](const std::string& projectName, const std::string& parentDirectory, ProjectTemplate templateType,
                   const std::string& description)
            { return RequestCreateProject(projectName, parentDirectory, templateType, description); });
        m_projectBrowserPanel->Initialize();

        // Undo/redo — the editor uses the single process-wide
        // UndoRedoManager::GetInstance() (wrapped by CommandHistory), which is
        // the history SwapWorld() clears before freeing the old World. No
        // per-EditorUI instance: a second history would silently miss that
        // clear and its commands could dangle into a freed World.
        console.LogInfo("Undo/redo: using process-wide CommandHistory singleton");

        // Prefab manager
        console.LogInfo("Initializing prefab manager...");
        m_prefabManager = std::make_unique<PrefabManager>();
        m_prefabManager->Initialize();
        console.LogSuccess("Prefab manager initialized");

        // Layout manager — disk-backed panel state persistence
        console.LogInfo("Initializing layout manager...");
        m_layoutManager = std::make_unique<EditorLayoutManager>();
        const std::string layoutDirectory =
            (std::filesystem::path(ProjectManager::GetEditorDataDirectory()) / "Layouts").string();
        if (m_layoutManager->Initialize(layoutDirectory))
        {
            console.LogSuccess("Layout manager initialized (dir=" + layoutDirectory + ")");
        }
        else
        {
            console.LogWarning("Layout manager initialization failed — layouts will not persist");
        }

        // Selection manager — centralized editor selection singleton.
        // HierarchyPanel mirrors its selection state into this singleton
        // (NotifySelectionChanged → SelectionManager::SelectMultiple) and
        // InspectorPanel observes it (OnSelectionChanged → SetInspected
        // ObjectByID). Both keys are now uint64_t after the EntityId
        // widening, so no narrowing conversion is required. Initialize
        // the manager BEFORE any panel's Initialize() call so that the
        // panels can register their callbacks against a live singleton.
        console.LogInfo("Initializing selection manager...");
        SelectionManager::GetInstance().Initialize();
        console.LogSuccess("Selection manager initialized");

        // Tutorial system — registers built-in tutorial sequences on
        // Initialize(). Update() is ticked from EditorUI::Update to drive
        // the auto-advance timers.
        console.LogInfo("Initializing tutorial system...");
        TutorialSystem::GetInstance().Initialize();
        console.LogSuccess("Tutorial system initialized (" +
                           std::to_string(TutorialSystem::GetInstance().GetAvailableTutorials().size()) +
                           " tutorials registered)");

        // Asset audit graph — editor-facing dependency / unused / size
        // budgeting graph. Not to be confused with
        // AssetPipeline::AssetDependencyGraph (build-system topological
        // graph); both classes coexist and serve different purposes.
        console.LogInfo("Initializing asset audit graph...");
        AssetAuditGraph::GetInstance().Initialize();
        console.LogSuccess("Asset audit graph initialized");

        // Command palette
        console.LogInfo("Initializing command palette...");
        m_commandPalette = std::make_unique<CommandPalette>();
        console.LogSuccess("Command palette initialized");

        // Collaborative editing session
        console.LogInfo("Initializing collaborative edit session...");
        m_collabSession = std::make_unique<CollaborativeEditSession>();
        console.LogSuccess("Collaborative edit session initialized");

        // Live edit bridge (editor → AreaServer)
        console.LogInfo("Initializing live edit bridge...");
        m_liveEditBridge = std::make_unique<LiveEditBridge>();
        console.LogSuccess("Live edit bridge initialized");

        // Editor panels
        console.LogInfo("Creating editor panels...");
        CreatePanels();
        console.LogSuccess("Panels created successfully");
    }

    void EditorUI::WireCallbacks()
    // NOTE: Intentionally exceeds 50-line guideline — linear event subscription wiring
    {
        if (!m_projectManager)
        {
            Spark::SimpleConsole::GetInstance().LogWarning("WireCallbacks: projectManager is null, skipping");
            return;
        }

        // Material activation keeps the browser independent of panel ownership.
        auto browserIt = m_panels.find("AssetBrowser");
        auto materialIt = m_panels.find("MaterialEditor");
        if (browserIt != m_panels.end() && materialIt != m_panels.end())
        {
            auto browser = std::dynamic_pointer_cast<AssetBrowserPanel>(browserIt->second);
            auto material = std::dynamic_pointer_cast<MaterialEditorPanel>(materialIt->second);
            if (browser && material)
            {
                browser->SetOnMaterialOpened(
                    [weakMaterial = std::weak_ptr<MaterialEditorPanel>(material)](const std::string& path)
                    {
                        if (auto panel = weakMaterial.lock())
                        {
                            panel->OpenMaterial(path);
                        }
                    });
            }
        }

        m_projectManager->SetOnProjectOpened(
            [this](const ProjectInfo& project)
            {
                // GameViewPanel's built-in overlay is specifically an FPS HUD
                // simulator. Do not leak its weapons, bots, and capture point
                // into Empty, RPG, platformer, or other template previews.
                if (auto gameViewIt = m_panels.find("GameView"); gameViewIt != m_panels.end())
                {
                    if (auto* gameView = dynamic_cast<GameViewPanel*>(gameViewIt->second.get()))
                    {
                        gameView->SetFPSHUDPreviewEnabled(project.hasTemplateIdentity &&
                                                          project.templateType == ProjectTemplate::FirstPerson);
                    }
                }

                // This callback runs only after the project has opened. Do not discard drafts
                // in the request, confirmation or close paths, where opening can still fail.
                const auto root = PathFromUtf8(project.path);
                if (const auto it = m_panels.find("MaterialEditor"); it != m_panels.end())
                {
                    if (auto* material = dynamic_cast<MaterialEditorPanel*>(it->second.get()))
                    {
                        material->ResetForProject(m_projectManager->GetProjectAssetsPath());
                    }
                }
                if (const auto it = m_panels.find("VisualScript"); it != m_panels.end())
                {
                    if (auto* graph = dynamic_cast<VisualScriptPanel*>(it->second.get()))
                    {
                        graph->ResetForProject();
                    }
                }
                if (const auto it = m_panels.find("CinematicSequencer"); it != m_panels.end())
                {
                    if (auto* sequencer = dynamic_cast<CinematicSequencerPanel*>(it->second.get()))
                    {
                        sequencer->ResetForProject(root);
                    }
                }
                if (const auto it = m_panels.find("PrefabEditor"); it != m_panels.end())
                {
                    if (auto* prefabs = dynamic_cast<PrefabEditorPanel*>(it->second.get()))
                    {
                        prefabs->ResetForProject();
                    }
                }

                // Update asset browser path
                auto it = m_panels.find("AssetBrowser");
                if (it != m_panels.end())
                {
                    auto* assetBrowser = dynamic_cast<AssetBrowserPanel*>(it->second.get());
                    if (assetBrowser)
                    {
                        assetBrowser->SetProjectPath(m_projectManager->GetProjectAssetsPath());
                    }
                }

                // Project prefabs live in <project>/Prefabs: SavePrefab writes there and the
                // project's prefabs are loaded now, each through the version gate and .bak recovery.
                if (m_prefabManager)
                {
                    std::vector<std::string> prefabDiagnostics;
                    const size_t loadedPrefabs =
                        m_prefabManager->OpenProjectPrefabs(root / "Prefabs", prefabDiagnostics);
                    auto& console = Spark::SimpleConsole::GetInstance();
                    for (const std::string& diagnostic : prefabDiagnostics)
                    {
                        console.LogWarning(diagnostic);
                    }
                    if (loadedPrefabs > 0)
                    {
                        console.LogInfo("Loaded " + std::to_string(loadedPrefabs) + " project prefab(s)");
                    }
                }

                // Open the project's last scene through the live reflected
                // World path. Pointing at the file without loading it left the
                // previous hard-coded Soldier World active and Ctrl+S then
                // overwrote the new project's scene.
                const std::string relativeScene =
                    !project.lastOpenedScene.empty() ? project.lastOpenedScene : project.defaultScene;
                if (!relativeScene.empty())
                {
                    if (!OpenScene(relativeScene))
                    {
                        NewSceneNow();
                        ShowNotification("Project scene was missing, unsafe, or unreadable; opened a fresh scene",
                                         "warning");
                    }
                }
                else
                {
                    NewSceneNow();
                }

                OfferMatchingRecoveryForCurrentProject();
                ShowNotification("Project opened: " + project.name, "success");
            });

        m_projectManager->SetOnProjectClosed(
            [this](const ProjectInfo& project)
            {
                ClearPendingRecoveryOffer();
                if (auto gameViewIt = m_panels.find("GameView"); gameViewIt != m_panels.end())
                {
                    if (auto* gameView = dynamic_cast<GameViewPanel*>(gameViewIt->second.get()))
                    {
                        gameView->SetFPSHUDPreviewEnabled(false);
                    }
                }

                ResetWorldAfterProjectClose();
                if (m_prefabManager)
                {
                    m_prefabManager->SetProjectPrefabDirectory({});
                }

                auto it = m_panels.find("AssetBrowser");
                if (it != m_panels.end())
                {
                    if (auto* assetBrowser = dynamic_cast<AssetBrowserPanel*>(it->second.get()))
                    {
                        assetBrowser->ClearProject();
                    }
                }
                if (const auto materialPanel = m_panels.find("MaterialEditor"); materialPanel != m_panels.end())
                {
                    if (auto* material = dynamic_cast<MaterialEditorPanel*>(materialPanel->second.get()))
                    {
                        material->SetTextureRoot({});
                    }
                }
                ShowNotification("Project closed: " + project.name, "info");
            });

        // Wire SceneViewPanel to show peer overlays
        auto svIt = m_panels.find("SceneView");
        if (svIt != m_panels.end())
        {
            auto* sceneView = dynamic_cast<SceneViewPanel*>(svIt->second.get());
            if (sceneView && m_collabSession)
            {
                sceneView->SetCollabSession(m_collabSession.get());
            }
        }

        // Wire HierarchyPanel selection to collaborative session for peer presence
        auto hierIt2 = m_panels.find("Hierarchy");
        if (hierIt2 != m_panels.end())
        {
            auto* hierarchy = dynamic_cast<HierarchyPanel*>(hierIt2->second.get());
            if (hierarchy && m_collabSession)
            {
                hierarchy->RegisterSelectionCallback(
                    [this](const std::vector<ObjectID>& selectedObjects)
                    {
                        if (!m_collabSession || !m_collabSession->IsConnected())
                        {
                            return;
                        }

                        // Broadcast the first selected object as the local selection
                        if (!selectedObjects.empty())
                        {
                            m_collabSession->SetLocalSelection(std::to_string(selectedObjects[0]));
                        }
                        else
                        {
                            m_collabSession->SetLocalSelection("");
                        }
                    });

                hierarchy->RegisterObjectOperationCallback(
                    [this](const std::string& operation, ObjectID objectId)
                    {
                        if (!m_collabSession || !m_collabSession->IsConnected())
                        {
                            return;
                        }

                        // Map object operations to EditMessage types
                        EditMessage edit;
                        edit.sourceEditor = m_collabSession->GetLocalPeerID();
                        edit.nodeId = std::to_string(objectId);

                        if (operation == "create")
                        {
                            edit.type = EditMessageType::NodeAdded;
                        }
                        else if (operation == "delete")
                        {
                            edit.type = EditMessageType::NodeRemoved;
                        }
                        else if (operation == "duplicate")
                        {
                            edit.type = EditMessageType::NodeAdded;
                        }
                        else if (operation == "rename")
                        {
                            edit.type = EditMessageType::NodeRenamed;
                        }
                        else if (operation == "move")
                        {
                            edit.type = EditMessageType::NodeMoved;
                        }
                        else
                        {
                            return;
                        }

                        m_collabSession->BroadcastEdit(edit);

                        // Also push to live server if connected
                        if (m_liveEditBridge && m_liveEditBridge->IsConnected())
                        {
                            m_liveEditBridge->PushEdit(edit);
                        }
                    });
            }
        }
    }

    void EditorUI::Update(float deltaTime)
    {
        if (!m_isInitialized)
        {
            return;
        }

        // Input handling (scene shortcuts, play mode, transform tools)
        ProcessSceneShortcuts();
        ProcessGlobalHotkeys();
        UpdatePlayScene();

        // Tick notification lifetimes and remove expired ones
        m_notificationManager->Update(deltaTime);

        // Tick tutorial auto-advance timers so active tutorials progress.
        SPARK_GUARDED_UPDATE("TutorialSystem", "Editor", { TutorialSystem::GetInstance().Update(deltaTime); });

        // Tick only the editor preview state machine; gameplay runs in a separate process.
        m_playModeManager.Update(deltaTime);
        if (auto it = m_panels.find("GameView"); it != m_panels.end())
        {
            if (auto* gameView = dynamic_cast<GameViewPanel*>(it->second.get()))
            {
                gameView->SetPlaying(m_playModeManager.IsPlaying());
            }
        }

        // Update stats
        UpdateStats(deltaTime);

        // Update collaborative editing session (processes incoming messages, broadcasts presence)
        SPARK_GUARDED_UPDATE("CollabSession", "Editor", {
            if (m_collabSession)
                m_collabSession->Update(deltaTime);
        });

        // Flush pending live edits to AreaServer
        SPARK_GUARDED_UPDATE("LiveEditBridge", "Editor", {
            if (m_liveEditBridge)
                m_liveEditBridge->Update();
        });

        // Handle keyboard shortcuts for undo/redo, command palette, search
        HandleKeyboardShortcuts();

        // SceneView, Hierarchy, Inspector, and keyboard undo/redo all use the
        // shared CommandHistory. Observe its monotonic sequence after input so
        // every document mutation is captured by this UI-owned World thread.
        ObserveDocumentHistoryForRecovery();
    }

    void EditorUI::ProcessSceneShortcuts()
    {
        ImGuiIO& io = ImGui::GetIO();

        // A focused material owns Ctrl+S, including when its current row is already clean.
        if (io.KeyCtrl && !io.KeyAlt && !io.KeySuper && !io.WantTextInput &&
            !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup))
        {
            if (ImGui::IsKeyPressed(ImGuiKey_N, false))
            {
                NewScene();
            }
            else if (ImGui::IsKeyPressed(ImGuiKey_O, false))
            {
                ShowOpenSceneDialog();
            }
            else if (!io.KeyShift && ImGui::IsKeyPressed(ImGuiKey_S, false))
            {
                const auto it = m_panels.find("MaterialEditor");
                if (it != m_panels.end())
                {
                    auto* panel = dynamic_cast<MaterialEditorPanel*>(it->second.get());
                    if (panel && panel->IsVisible() && panel->IsFocused())
                    {
                        if (panel->CanSaveSelection() && panel->SaveMaterial())
                        {
                            ShowNotification("Material saved", "info", 1.5f);
                        }
                        return;
                    }
                }
                SaveScene();
            }
        }
    }

    void EditorUI::ProcessGlobalHotkeys()
    {
        ImGuiIO& io = ImGui::GetIO();

        if (io.KeyCtrl && io.KeyShift && !io.KeyAlt && !io.KeySuper)
        {
            if (io.WantTextInput || ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup) ||
                (m_commandPalette && m_commandPalette->IsOpen()))
            {
                return;
            }
            for (int key = 1; key <= 12; ++key)
            {
                if (!ImGui::IsKeyPressed(static_cast<ImGuiKey>(ImGuiKey_F1 + key - 1), false))
                {
                    continue;
                }
                const auto action = FindEditorShortcut(m_preferences, key);
                if (!action)
                {
                    return;
                }
                switch (*action)
                {
                case EditorShortcut::Play:
                    PlayProject();
                    break;
                case EditorShortcut::Stop:
                    StopProject();
                    break;
                case EditorShortcut::PlayControl:
                    SetPanelVisible("PlayControl", true);
                    break;
                case EditorShortcut::SaveScene:
                    SaveScene();
                    break;
                case EditorShortcut::Appearance:
                    OpenAppearanceWindow();
                    break;
                case EditorShortcut::UndoHistory:
                    SetPanelVisible("UndoHistory", true);
                    break;
                case EditorShortcut::AssetBrowser:
                    SetPanelVisible("AssetBrowser", true);
                    break;
                case EditorShortcut::FirstPlayableScene:
                    StartFirstPlayGuide();
                    break;
                case EditorShortcut::Count:
                    break;
                }
                return;
            }
        }

        if (ImGui::IsKeyPressed(ImGuiKey_F5, false) && !io.WantTextInput)
        {
            if (io.KeyShift)
            {
                StopProject();
            }
            else
            {
                PlayProject();
            }
        }

        if (ImGui::IsKeyPressed(ImGuiKey_F6) && !io.WantTextInput)
        {
            SetPanelVisible("PlayControl", true);
            ShowNotification("Play Control opened — Launch Game runs actual gameplay", "info", 3.0f);
        }

#ifdef _WIN32
        // F4: Reload all shaders. The editor-owned GraphicsEngine is currently
        // attached only on the D3D11/Windows path; other editor backends do not
        // expose m_graphics yet.
        if (ImGui::IsKeyPressed(ImGuiKey_F4) && !io.WantTextInput)
        {
            const bool reloaded = m_graphics && m_graphics->Console_ReloadShaders();
            ShowNotification(reloaded ? "Shaders reloaded" : "Shader reload failed", reloaded ? "success" : "error",
                             2.0f);
        }
#endif

        // W/E/R: Transform tool shortcuts (only when not typing and not in game view)
        bool gameViewCapturing = false;
        {
            auto gvIt = m_panels.find("GameView");
            if (gvIt != m_panels.end())
            {
                auto* gv = dynamic_cast<GameViewPanel*>(gvIt->second.get());
                if (gv)
                {
                    gameViewCapturing = gv->IsCursorCaptured();
                }
            }
        }
        if (!io.WantTextInput && !io.WantCaptureKeyboard && !gameViewCapturing)
        {
            if (ImGui::IsKeyPressed(ImGuiKey_W) && !ImGui::IsMouseDown(ImGuiMouseButton_Right))
            {
                SetTransformTool(TransformTool::Move);
            }
            else if (ImGui::IsKeyPressed(ImGuiKey_E) && !ImGui::IsMouseDown(ImGuiMouseButton_Right))
            {
                SetTransformTool(TransformTool::Rotate);
            }
            else if (ImGui::IsKeyPressed(ImGuiKey_R) && !ImGui::IsMouseDown(ImGuiMouseButton_Right))
            {
                SetTransformTool(TransformTool::Scale);
            }
        }
    }

    void EditorUI::Render()
    // NOTE: Intentionally exceeds 50-line guideline — linear rendering pipeline dispatch
    {
        SPARK_TRACE_ENTER(Spark::LogCategory::Editor);
        if (!m_isInitialized)
        {
            return;
        }

        // Loading docking settings from a Window-menu callback used to happen
        // while ##SparkEditorDockSpace was inside ImGui::Begin().  Rebuilding
        // the dock tree mid-frame dropped the inactive tab in each dock (for
        // example Scene View beside Game View and Asset Browser beside the
        // Console).  Apply the queued settings before beginning any window.
        if (!m_pendingLayoutIniPath.empty())
        {
            ImGui::LoadIniSettingsFromDisk(m_pendingLayoutIniPath.c_str());
            m_pendingLayoutIniPath.clear();
        }

        // The status bar reserves its strip of the viewport work area before the dockspace host sizes itself.
        if (m_preferences.showStatusBar)
        {
            RenderStatusBar();
        }

        // === Full-screen DockSpace ===
        ImGuiViewport* viewport = ImGui::GetMainViewport();
        ImGui::SetNextWindowPos(viewport->WorkPos);
        ImGui::SetNextWindowSize(viewport->WorkSize);
        ImGui::SetNextWindowViewport(viewport->ID);

        // No ImGuiWindowFlags_MenuBar: the menus live in the viewport's main menu bar (BeginMainMenuBar), which
        // already reserves its strip of the work area. A host menu bar here was an empty, scale-sized band between
        // the menus and the toolbar.
        const ImGuiWindowFlags dockspaceFlags = ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoTitleBar |
                                                ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize |
                                                ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBringToFrontOnFocus |
                                                ImGuiWindowFlags_NoNavFocus;

        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
        ImGui::Begin("##SparkEditorDockSpace", nullptr, dockspaceFlags);
        ImGui::PopStyleVar(3);

        ImGuiID dockspaceId = ImGui::GetID("SparkDockSpace");
        ImGui::DockSpace(dockspaceId, ImVec2(0.0f, 0.0f), ImGuiDockNodeFlags_None);
        ImVec2 toastAreaMin(0.0f, 0.0f);
        ImVec2 toastAreaSize(0.0f, 0.0f);

        // Preserve a dock tree loaded from ImGui settings. A reset remains an
        // explicit destructive action, while a new workspace is still seeded.
        const auto dockSize = ImGui::GetMainViewport()->WorkSize;
        if ((m_firstFrame || m_defaultDockLayoutResetRequested) &&
            Spark::Ui::OverlayRect{0, 0, dockSize.x, dockSize.y}.Valid())
        {
            if (NeedsDefaultEditorDockLayout(dockspaceId, m_defaultDockLayoutResetRequested))
            {
                SetupDefaultDockLayout(dockspaceId);
            }
            m_firstFrame = false;
            m_defaultDockLayoutResetRequested = false;
        }

        // The dock tree follows the UI scale: a tree built, saved or restored from imgui.ini at another scale
        // (Ctrl+=, a move to a monitor with a different DPI) would otherwise clip the toolbar buttons and squeeze
        // the side docks. The toolbar strip is refitted exactly; other docks only grow to their scaled minimum.
        {
            const std::string hierarchyWindow = PanelDockWindowName("Hierarchy");
            const std::string inspectorWindow = PanelDockWindowName("Inspector");
            const std::string consoleWindow = PanelDockWindowName("Console");
            const auto nameOrNull = [](const std::string& name) { return name.empty() ? nullptr : name.c_str(); };
            FitEditorDockTree({nameOrNull(hierarchyWindow), nameOrNull(inspectorWindow), nameOrNull(consoleWindow)},
                              Spark::Ui::Scale());
        }

        // Toasts sit over the central dock (scene / Start page), not over editable side-dock fields.
        if (const ImGuiDockNode* central = ImGui::DockBuilderGetCentralNode(dockspaceId))
        {
            toastAreaMin = central->Pos;
            toastAreaSize = central->Size;
        }

        // Menu bar is rendered inside the dockspace window
        RenderMainMenuBar();

        ImGui::End(); // End dockspace window

        // Render toolbar, panels, Start page, notifications, then the windows and modals above them
        RenderToolbar();
        RenderPanels();
        RenderStartPage();
        RenderFirstPlayGuide(toastAreaMin.x, toastAreaMin.y);
        m_notificationManager->Render(toastAreaMin.x, toastAreaMin.y, toastAreaSize.x, toastAreaSize.y);
        RenderNotificationHistory();
        RenderAppearanceWindow();
        for (const auto& [key, panel] : m_panels)
        {
            if (panel && panel->IsVisible() && panel->IsFocused())
            {
                m_helpPanel = key;
                break;
            }
        }
        const auto& keys = ImGui::GetIO();
        if (!keys.KeyCtrl && !keys.KeyAlt && !keys.KeyShift && !keys.KeySuper && !keys.WantTextInput &&
            !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup) && ImGui::IsKeyPressed(ImGuiKey_F1, false))
        {
            m_showPanelHelp = !m_showPanelHelp;
        }
        RenderPanelHelp(
            m_showPanelHelp, m_helpPanel, [this](const char* key) { SetPanelVisible(key, true); },
            [this]() { StartFirstPlayGuide(); });
        RenderDroppedAssets();
        RenderModalDialogs();
        RenderRecoveryModal();

        // Render project browser modal (on top of everything)
        SPARK_WARN_IF(Spark::LogCategory::Editor, m_projectBrowserPanel == nullptr,
                      "Project browser panel is null during render");
        if (m_projectBrowserPanel && m_projectBrowserPanel->IsModalActive())
        {
            m_projectBrowserPanel->Render();
        }

        // Render command palette overlay (on top of everything)
        SPARK_WARN_IF(Spark::LogCategory::Editor, m_commandPalette == nullptr, "Command palette is null during render");
        if (m_commandPalette)
        {
            m_commandPalette->Render();
        }

        if (m_showDemoWindow)
        {
            ImGui::ShowDemoWindow(&m_showDemoWindow);
        }
        if (m_recoveryCaptureRequested)
        {
            // Panel commands are emitted during Render, after Update's normal
            // capture boundary. Persist only after all widgets have finished.
            ObserveDocumentHistoryForRecovery();
        }
    }

    void EditorUI::SetupDefaultDockLayout(ImGuiID dockspaceId)
    {
        SPARK_LOG_INFO(Spark::LogCategory::Editor, "Setting up default dock layout");
        const auto [dockToolbar, dockLeft, dockRight, dockBottom, dockCenter] = BuildEditorDockLayout(
            dockspaceId, ImGui::GetMainViewport()->WorkSize, Spark::Ui::Scale(), m_workspacePreset);
        m_leftDockId = dockLeft;
        m_rightDockId = dockRight;
        m_bottomDockId = dockBottom;
        m_centreDockId = dockCenter;

        // Derive dock names from the live panels. Pre-docking secondary tool, inspector, and diagnostic
        // panels into their natural home slots ensures opening them later tabs cleanly into the workspace
        // instead of spawning floating windows at (0, 0) over the Hierarchy and Scene View.
        auto dockPanel = [this](const char* key, ImGuiID node)
        {
            const std::string dockName = PanelDockWindowName(key);
            if (!dockName.empty() && node != 0)
            {
                ImGui::DockBuilderDockWindow(dockName.c_str(), node);
            }
        };

        for (const auto& [key, panel] : m_panels)
        {
            if (!panel || (m_workspacePreset && m_workspacePreset->Shows(key)) || key == "Hierarchy" ||
                key == "Inspector" || key == "SceneView" || key == "GameView" || key == "Console" ||
                key == "AssetBrowser")
            {
                continue;
            }
            const ImGuiID preferred = ResolvePreferredDockNode(key, panel->GetCategory());
            if (preferred != 0)
            {
                const std::string dockName = "###" + panel->GetID();
                ImGui::DockBuilderDockWindow(dockName.c_str(), preferred);
            }
        }

        // Dock each panel once. The preset chooses the visible tools. Keep the other
        // primary windows docked in their usual places for later use via the Window menu.
        dockPanel("Hierarchy", dockLeft);
        if (m_workspacePreset)
        {
            dockPanel(m_workspacePreset->center, dockCenter);
            dockPanel(m_workspacePreset->right, dockRight);
            dockPanel(m_workspacePreset->bottom, dockBottom);
        }
        const auto dockRemaining = [&](const char* key, ImGuiID node)
        {
            if (!m_workspacePreset || !m_workspacePreset->Shows(key))
            {
                dockPanel(key, node);
            }
        };
        dockRemaining("Inspector", dockRight);
        dockRemaining("SceneView", dockCenter);
        dockRemaining("GameView", dockCenter);
        ImGui::DockBuilderDockWindow(EditorStartPage::kWindowName, dockCenter);
        ImGui::DockBuilderDockWindow(EditorToolbarWindowName, dockToolbar);
        dockRemaining("Console", dockBottom);
        dockRemaining("AssetBrowser", dockBottom);

        ImGui::DockBuilderFinish(dockspaceId);
    }

    ImGuiID EditorUI::ResolvePreferredDockNode(const std::string& panelKey, PanelCategory category) const
    {
        const auto liveDockOf = [this](const char* anchorKey, ImGuiID cached) -> ImGuiID
        {
            if (const auto it = m_panels.find(anchorKey); it != m_panels.end() && it->second)
            {
                const std::string winName = "###" + it->second->GetID();
                if (const ImGuiWindow* window = ImGui::FindWindowByName(winName.c_str()))
                {
                    if (window->DockId != 0)
                    {
                        return window->DockId;
                    }
                }
            }
            return cached;
        };

        if (panelKey == "Hierarchy")
        {
            return liveDockOf("Hierarchy", m_leftDockId);
        }

        if (panelKey == "SceneView" || panelKey == "GameView" || panelKey == "MaterialEditor" ||
            panelKey == "BasicMaterialEditor" || panelKey == "VisualScript" || panelKey == "PrefabEditor" ||
            panelKey == "SpriteEditor" || panelKey == "TilemapEditor" || panelKey == "SpriteAnimationEditor" ||
            panelKey == "UIDesigner" || panelKey == "CinematicSequencer" || panelKey == "DialogueEditor" ||
            panelKey == "SplineEditor" || panelKey == "ParticleEditor")
        {
            return liveDockOf("SceneView", m_centreDockId);
        }

        if (panelKey == "Console" || panelKey == "AssetBrowser" || panelKey == "Profiler" ||
            panelKey == "UndoHistory" || panelKey == "SceneStatistics" || panelKey == "Search" ||
            panelKey == "EventMonitor" || panelKey == "Collaboration" || panelKey == "AIDebug" ||
            panelKey == "ScriptDebug" || panelKey == "DedicatedServer")
        {
            return liveDockOf("Console", m_bottomDockId);
        }

        if (category == PanelCategory::Viewport)
        {
            return liveDockOf("SceneView", m_centreDockId);
        }
        if (category == PanelCategory::Debug)
        {
            return liveDockOf("Console", m_bottomDockId);
        }
        return liveDockOf("Inspector", m_rightDockId);
    }

    std::string EditorUI::PanelDockWindowName(const char* panelKey) const
    {
        const auto it = m_panels.find(panelKey);
        if (it == m_panels.end() || !it->second)
        {
            return {};
        }
        return "###" + it->second->GetID();
    }

    void EditorUI::Shutdown()
    {
        SPARK_TRACE_ENTER(Spark::LogCategory::Editor);
        auto& console = Spark::SimpleConsole::GetInstance();
        console.LogInfo("Shutting down EditorUI...");
        Spark::Editor::CommandHistory::GetInstance().RemoveChangeListener(m_recoveryHistoryListener);
        m_recoveryHistoryListener = 0;

        // Retire play/simulate while every document callback and panel is
        // still alive. This restores or commits the active snapshot and closes
        // the process-wide transient undo session before any World is replaced.
        StopPlayModeForDocumentTransition();

        // A normal shutdown is still a healthy UI-thread boundary. Persist one
        // last immutable snapshot while the project manager and live World are
        // both available; a pending restore choice or invalid record remains
        // untouched by CaptureRecoveryIfDue's guards.
        CaptureRecoveryIfDue(true);

        // Shutdown panels using vector iteration since unordered_map doesn't have rbegin/rend
        std::vector<std::pair<std::string, std::shared_ptr<EditorPanel>>> panelVector(m_panels.begin(), m_panels.end());
        for (auto it = panelVector.rbegin(); it != panelVector.rend(); ++it)
        {
            try
            {
                if (it->second)
                {
                    console.LogInfo("Shutting down " + it->first + " panel");
                    it->second->Shutdown();
                    it->second->EditorPanel::Shutdown();
                    console.LogSuccess(it->first + " panel shutdown complete");
                }
            }
            catch (const std::exception& e)
            {
                console.LogError("Exception shutting down " + it->first + " panel: " + std::string(e.what()));
            }
        }
        m_panels.clear();
        console.LogInfo("All panels shutdown and cleared");

        // Shutdown project browser
        if (m_projectBrowserPanel)
        {
            m_projectBrowserPanel->Shutdown();
            m_projectBrowserPanel->EditorPanel::Shutdown();
            m_projectBrowserPanel.reset();
        }

        // Shutdown project manager
        if (m_projectManager)
        {
            console.LogInfo("Shutting down project manager...");
            m_projectManager->SetOnProjectOpened({});
            m_projectManager->SetOnProjectClosed({});
            m_projectManager->Shutdown();
            m_projectManager.reset();
            console.LogSuccess("Project manager shutdown complete");
        }

        // Shutdown prefab manager
        if (m_prefabManager)
        {
            console.LogInfo("Shutting down prefab manager...");
            m_prefabManager->Shutdown();
            m_prefabManager.reset();
            console.LogSuccess("Prefab manager shutdown complete");
        }

        // Disconnect live edit bridge
        if (m_liveEditBridge)
        {
            console.LogInfo("Shutting down live edit bridge...");
            m_liveEditBridge->Disconnect();
            m_liveEditBridge.reset();
            console.LogSuccess("Live edit bridge shutdown complete");
        }

        // Disconnect collaborative session
        if (m_collabSession)
        {
            console.LogInfo("Shutting down collaborative edit session...");
            m_collabSession->Disconnect();
            m_collabSession.reset();
            console.LogSuccess("Collaborative edit session shutdown complete");
        }

        // Shutdown asset audit graph singleton
        console.LogInfo("Shutting down asset audit graph...");
        AssetAuditGraph::GetInstance().Shutdown();
        console.LogSuccess("Asset audit graph shutdown complete");

        // Shutdown tutorial system singleton
        console.LogInfo("Shutting down tutorial system...");
        TutorialSystem::GetInstance().Shutdown();
        console.LogSuccess("Tutorial system shutdown complete");

        // Shutdown selection manager singleton
        console.LogInfo("Shutting down selection manager...");
        SelectionManager::GetInstance().Shutdown();
        console.LogSuccess("Selection manager shutdown complete");

        // Shutdown layout manager
        if (m_layoutManager)
        {
            console.LogInfo("Shutting down layout manager...");
            m_layoutManager->Shutdown();
            m_layoutManager.reset();
            console.LogSuccess("Layout manager shutdown complete");
        }

        // Retire the document World through the same SwapWorld() funnel as
        // OpenScene()/init: the process-lifetime CommandHistory singleton
        // outlives this EditorUI, so its commands (which may close over raw
        // entities of the document World) must be cleared BEFORE the World is freed —
        // otherwise a later editor re-init could Undo into freed memory.
        // m_panels is already empty here, so the rewire step is a no-op.
        SwapWorld(nullptr);

        // Reset other systems (the undo/redo history is the process-lifetime
        // singleton, already cleared via SwapWorld(nullptr) above)
        m_commandPalette.reset();

        // Note: Don't shutdown crash handler here as it's managed elsewhere

        m_isInitialized = false;
        SPARK_LOG_INFO(Spark::LogCategory::Editor, "EditorUI shutdown complete");
        console.LogSuccess("EditorUI shutdown complete");
    }


    void EditorUI::RenderStatusBar()
    // NOTE: Intentionally exceeds the 60-line guideline -- one linear left-to-right layout of the bar.
    {
        namespace Ui = Spark::Ui;
        const bool previewing = m_playModeManager.IsInPlayMode();
        const float height = Ui::Px(26.0f);
        const ImGuiWindowFlags flags = ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse |
                                       ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing;

        // The whole bar turns ember while play preview runs, so the mode is visible from anywhere on screen.
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,
                            ImVec2(Ui::Px(8.0f), std::max(0.0f, (height - ImGui::GetFrameHeight()) * 0.5f)));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
        ImGui::PushStyleColor(ImGuiCol_WindowBg, Ui::ColV(previewing ? Ui::Role::AccentFill : Ui::Role::SurfaceSunken));
        const bool open =
            ImGui::BeginViewportSideBar("##SparkStatusBar", ImGui::GetMainViewport(), ImGuiDir_Down, height, flags);
        ImGui::PopStyleColor();
        ImGui::PopStyleVar(2);

        if (open)
        {
            const ImVec2 barPos = ImGui::GetWindowPos();
            ImGui::GetWindowDrawList()->AddLine(barPos, ImVec2(barPos.x + ImGui::GetWindowWidth(), barPos.y),
                                                Ui::Col(Ui::Role::BorderSubtle));

            if (ImGui::BeginTable("##statusLayout", 2,
                                  ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_NoSavedSettings |
                                      ImGuiTableFlags_NoPadOuterX))
            {
                ImGui::TableSetupColumn("context", ImGuiTableColumnFlags_WidthStretch);
                ImGui::TableSetupColumn("metrics", ImGuiTableColumnFlags_WidthFixed);
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);

                // Left: mode, workspace link state, active project, and open scene document.
                if (previewing)
                {
                    ImGui::AlignTextToFramePadding();
                    Ui::ScopedFont strong(Ui::FontRole::Strong);
                    Ui::TextRole(Ui::Role::TextOnAccent, ICON_FA_PLAY " PREVIEW%s",
                                 m_playModeManager.IsPaused() ? "  (paused)" : "");
                }
                else
                {
                    Ui::Badge("EDIT");
                    if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))
                    {
                        ImGui::SetTooltip("Editing the scene. The bar turns ember while play preview runs.");
                    }
                }

                ImGui::SameLine();
                if (m_engineConnected)
                {
                    Ui::StatusChip(Ui::Status::Success, "Connected", "Live engine runtime bridge connected");
                }
                else
                {
                    Ui::Badge("Standalone");
                    if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))
                    {
                        ImGui::SetTooltip("Local standalone authoring mode (use Play Control / F5 to launch runtime)");
                    }
                }

                if (m_projectManager && m_projectManager->HasOpenProject())
                {
                    const std::string projectBadge =
                        std::string(ICON_FA_FOLDER "  ") + m_projectManager->GetCurrentProject().name;
                    const std::string projectTooltip = "Project: " + m_projectManager->GetCurrentProject().name;
                    ImGui::SameLine();
                    Ui::Badge(projectBadge.c_str());
                    if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))
                    {
                        ImGui::SetTooltip("%s", projectTooltip.c_str());
                    }
                }

                const bool sceneModified = IsSceneModified();
                const std::string sceneTooltip =
                    "Scene: " + (m_currentScenePath.empty() ? m_currentSceneName : m_currentScenePath) +
                    (sceneModified ? " (unsaved changes)" : "");
                ImGui::SameLine();
                if (sceneModified)
                {
                    const std::string dirtyLabel = m_currentSceneName + " *";
                    Ui::StatusChip(Ui::Status::Warning, dirtyLabel.c_str(), sceneTooltip.c_str());
                }
                else
                {
                    const std::string cleanLabel = std::string(ICON_FA_CUBE "  ") + m_currentSceneName;
                    Ui::Badge(cleanLabel.c_str());
                    if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))
                    {
                        ImGui::SetTooltip("%s", sceneTooltip.c_str());
                    }
                }

                if (!previewing && m_commandPalette)
                {
                    ImGui::SameLine();
                    if (ImGui::SmallButton(ICON_FA_TERMINAL " Cmd (Ctrl+P)"))
                    {
                        m_commandPalette->Open();
                    }
                    if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))
                    {
                        ImGui::SetTooltip("Execute editor command or jump to panel (Ctrl+P)");
                    }
                }

                ImGui::TableSetColumnIndex(1);
                RenderStatusBarMetrics();
                ImGui::EndTable();
            }
        }
        ImGui::End();
    }

    void EditorUI::RenderStatusBarMetrics()
    {
        namespace Ui = Spark::Ui;
        // U+F0F3 bell; EditorIcons.h has no name for it and the icon font merges the whole F000-F8FF range.
        constexpr const char* kBellGlyph = "\xef\x83\xb3";
        const bool previewing = m_playModeManager.IsInPlayMode();
        const Ui::Role quietRole = previewing ? Ui::Role::TextOnAccent : Ui::Role::TextSecondary;

        const ::World* world = GetWorld();
        const ::EntityID selected = GetSelectedEntity();
        const int liveObjectCount = world ? static_cast<int>(world->GetEntityCount()) : m_sceneObjectCount;
        const int liveSelectedCount = world && selected != entt::null && world->GetRegistry().valid(selected) ? 1 : 0;
        static constexpr const char* kToolNames[] = {"Move", "Rotate", "Scale"};

        if (!previewing)
        {
#ifdef _WIN32
            int msaa = 1;
            if (const auto svIt = m_panels.find("SceneView"); svIt != m_panels.end() && svIt->second)
            {
                if (const auto* sv = dynamic_cast<const SceneViewPanel*>(svIt->second.get()))
                {
                    msaa = sv->GetMSAASampleCount();
                }
            }
            char rhiLabel[32] = {};
            if (msaa > 1)
                std::snprintf(rhiLabel, sizeof(rhiLabel), "D3D11 · %dx MSAA", msaa);
            else
                std::snprintf(rhiLabel, sizeof(rhiLabel), "D3D11");
            Ui::Badge(rhiLabel);
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))
            {
                ImGui::SetTooltip("Hardware Direct3D 11 studio viewport backend active");
            }
#else
            Ui::Badge("OpenGL");
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))
            {
                ImGui::SetTooltip("OpenGL studio viewport backend active");
            }
#endif
            ImGui::SameLine();
            Ui::VerticalSeparator();
            ImGui::SameLine();
        }

        ImGui::AlignTextToFramePadding();
        {
            Ui::ScopedFont mono(Ui::FontRole::Mono);
            Ui::TextRole(quietRole, "%s  %d obj  %d sel", kToolNames[static_cast<int>(m_currentTool)], liveObjectCount,
                         liveSelectedCount);
        }

        // FPS below 30 is a warning and below 15 an error. Glyph and word carry it as well as colour, so the signal
        // survives colour-vision deficiencies and the ember preview bar, where every label is TextOnAccent.
        const float fps = m_stats.frameTime > 0.001f ? 1000.0f / m_stats.frameTime : 0.0f;
        Ui::Status fpsStatus = Ui::Status::Neutral;
        if (fps < 15.0f)
        {
            fpsStatus = Ui::Status::Error;
        }
        else if (fps < 30.0f)
        {
            fpsStatus = Ui::Status::Warning;
        }
        Ui::Role fpsRole = previewing ? Ui::Role::TextOnAccent : Ui::Role::TextPrimary;
        if (!previewing && fpsStatus != Ui::Status::Neutral)
        {
            fpsRole = Ui::StatusTextRole(fpsStatus);
        }
        ImGui::SameLine();
        Ui::VerticalSeparator();
        ImGui::SameLine();
        {
            Ui::ScopedFont mono(Ui::FontRole::Mono);
            if (fpsStatus == Ui::Status::Neutral)
            {
                Ui::TextRole(fpsRole, "%3.0f FPS", fps);
            }
            else
            {
                Ui::TextRole(fpsRole, "%s %3.0f FPS %s", Ui::StatusGlyph(fpsStatus), fps,
                             fpsStatus == Ui::Status::Error ? "very low" : "low");
            }
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))
            {
                ImGui::SetTooltip("Frame #%llu, %d assets in the database",
                                  static_cast<unsigned long long>(m_frameNumber), m_assetDatabaseSize);
            }
            ImGui::SameLine();
            Ui::TextRole(quietRole, "%5.1f ms", m_stats.frameTime);
        }

        ImGui::SameLine();
        Ui::VerticalSeparator();
        ImGui::SameLine();
        const std::size_t unread = m_notificationManager->GetUnreadCount();
        char bellLabel[32];
        if (unread > 0)
        {
            std::snprintf(bellLabel, sizeof(bellLabel), "%s %zu##bell", kBellGlyph, unread);
        }
        else
        {
            std::snprintf(bellLabel, sizeof(bellLabel), "%s##bell", kBellGlyph);
        }
        // On the ember preview bar the theme's hover and pressed surfaces would sit under TextOnAccent ink; the accent
        // fill states are the surfaces that ink is specified against.
        const Ui::Role hoverRole = previewing ? Ui::Role::AccentFillHover : Ui::Role::SurfaceHover;
        const Ui::Role activeRole = previewing ? Ui::Role::AccentFillActive : Ui::Role::SurfaceSelected;
        {
            Ui::ScopedRoleColor buttonColor(ImGuiCol_Button, Ui::Role::SurfaceHover, 0.0f);
            Ui::ScopedRoleColor hoverColor(ImGuiCol_ButtonHovered, hoverRole);
            Ui::ScopedRoleColor activeColor(ImGuiCol_ButtonActive, activeRole);
            Ui::ScopedRoleColor textColor(ImGuiCol_Text, unread > 0 && !previewing ? Ui::Role::AccentText : quietRole);
            if (ImGui::SmallButton(bellLabel))
            {
                ImGui::OpenPopup("##notificationHistory");
            }
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))
        {
            if (unread > 0)
            {
                ImGui::SetTooltip("%zu unread notifications", unread);
            }
            else
            {
                ImGui::SetTooltip("Notifications");
            }
        }
        if (ImGui::BeginPopup("##notificationHistory"))
        {
            m_notificationManager->RenderHistory();
            ImGui::EndPopup();
        }

        ImGui::SameLine();
        char scaleLabel[32];
        std::snprintf(scaleLabel, sizeof(scaleLabel), "%.0f%%##uiScale", Ui::UserScale() * 100.0f);
        {
            Ui::ScopedRoleColor buttonColor(ImGuiCol_Button, Ui::Role::SurfaceHover, 0.0f);
            Ui::ScopedRoleColor hoverColor(ImGuiCol_ButtonHovered, hoverRole);
            Ui::ScopedRoleColor activeColor(ImGuiCol_ButtonActive, activeRole);
            Ui::ScopedRoleColor textColor(ImGuiCol_Text, quietRole);
            if (ImGui::SmallButton(scaleLabel))
            {
                StepUiScale(0);
            }
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))
        {
            ImGui::SetTooltip("UI scale %.1f%% (display %.0f%%). Click to reset to 100%%; Ctrl+= and Ctrl+- step it.",
                              Ui::UserScale() * 100.0f, Ui::DpiScale() * 100.0f);
        }
    }

    bool EditorUI::QueueTakeRender(const std::string& name, bool gif)
    {
        const auto it = m_panels.find("GameView");
        auto* game = it == m_panels.end() ? nullptr : dynamic_cast<GameViewPanel*>(it->second.get());
        // A failed project scene load falls back to a fresh world with a camera.
        // Never publish that fallback as the requested scene.
        if (!game || name.empty() || m_currentScenePath.empty() || !m_projectManager ||
            !m_projectManager->HasOpenProject())
        {
            return false;
        }
        SetPanelVisible("GameView", true);
        game->QueueTake(name, gif);
        m_takeRequested = true;
        m_takeSucceeded = false;
        m_takeError.clear();
        return true;
    }

    void EditorUI::RenderPanels()
    {
        if (m_takeRequested)
        {
            auto* game = dynamic_cast<GameViewPanel*>(m_panels.at("GameView").get());
            game->RenderQueuedTakeFrame();
            const auto status = game->RecordingStatus();
            if (status.active)
            {
                return;
            }
            m_takeRequested = false;
            m_takeSucceeded =
                status.succeeded && status.written > 0 && !status.dropped && game->RecordingError().empty();
            if (m_takeSucceeded)
            {
                SPARK_LOG_INFO(Spark::LogCategory::Editor, "Saved take with %llu frames",
                               static_cast<unsigned long long>(status.written));
            }
            else
            {
                const auto error = !status.error.empty() ? status.error : game->RecordingError();
                m_takeError = error.empty() ? "Game View unavailable" : error;
                SPARK_LOG_ERROR(Spark::LogCategory::Editor, "Take export failed: %s",
                                error.empty() ? "Game View unavailable" : error.c_str());
            }
            return;
        }
        if (auto it = m_panels.find("CinematicSequencer");
            it != m_panels.end() && it->second && !it->second->IsVisible())
        {
            if (auto* panel = dynamic_cast<CinematicSequencerPanel*>(it->second.get()))
            {
                panel->Stop();
            }
        }
        if (auto it = m_panels.find("GameView"); it != m_panels.end() && it->second && !it->second->IsVisible())
        {
            if (auto* game = dynamic_cast<GameViewPanel*>(it->second.get()))
            {
                game->StopCapture();
            }
        }

        // Resolve before iterating: tab priority must not depend on panel map order.
        if (m_pendingFocusPanel == "GameView" || m_pendingFocusPanel == "VisualScript" ||
            m_pendingFocusPanel == "PrefabEditor" || m_pendingFocusPanel == "CinematicSequencer")
        {
            if (auto it = m_panels.find("SceneView"); it != m_panels.end())
            {
                if (auto* scene = dynamic_cast<SceneViewPanel*>(it->second.get()))
                {
                    scene->CancelStartupFocus();
                }
            }
        }

        static float lastUpdateTime = 0.0f;
        static auto lastClock = std::chrono::steady_clock::now();

        auto now = std::chrono::steady_clock::now();
        float deltaTime = std::chrono::duration<float>(now - lastClock).count();
        lastClock = now;

#ifdef _WIN32
        // The viewport is the only thing that measures what was actually
        // submitted, so hand its counts to the statistics panel before the
        // panels render. Done every frame rather than at re-wire time because
        // the numbers change with the camera and the document.
        //
        // Windows-only: SceneViewPanel's D3D11 render path (and therefore
        // GetLastRenderStats) exists only under _WIN32, so on other platforms
        // SceneStatisticsPanel::HasRenderStats() stays false and the panel shows
        // no draw counts. Stable-v1 ships Windows only; this is a real gap on any
        // other host, not an oversight in this block.
        {
            auto sceneViewIt = m_panels.find("SceneView");
            auto sceneStatsIt = m_panels.find("SceneStats");
            if (sceneViewIt != m_panels.end() && sceneStatsIt != m_panels.end())
            {
                auto* sceneView = dynamic_cast<SceneViewPanel*>(sceneViewIt->second.get());
                auto* sceneStats = dynamic_cast<SceneStatisticsPanel*>(sceneStatsIt->second.get());
                if (sceneView && sceneStats)
                    sceneStats->SetRenderStats(sceneView->GetLastRenderStats());
            }
        }
#endif

        for (auto& [name, panel] : m_panels)
        {
            if (panel && panel->IsVisible())
            {
                SPARK_GUARDED_UPDATE("EditorPanel:Update", "Editor", { panel->Update(deltaTime); });
                // Auto-dock newly opened panels that lack a saved dock node (e.g. from older imgui.ini files)
                // into their preferred category workspace slot so they never float over (0, 0).
                const std::string winLookup = "###" + panel->GetID();
                const ImGuiWindow* existingWin = ImGui::FindWindowByName(winLookup.c_str());
                if (existingWin == nullptr || (existingWin->DockId == 0 && !existingWin->WasActive))
                {
                    const ImGuiID targetDock = ResolvePreferredDockNode(name, panel->GetCategory());
                    if (targetDock != 0)
                    {
                        ImGui::SetNextWindowDockID(targetDock, ImGuiCond_Appearing);
                    }
                }
                const bool focus = m_pendingFocusPanel == name;
                if (focus)
                {
                    ImGui::SetNextWindowFocus();
                }
                SPARK_GUARDED_UPDATE("EditorPanel:Render", "Editor", { panel->Render(); });
                if (focus)
                {
                    // DockBuilder selects a default tab when it creates the dock. Apply an
                    // explicit panel request to the live tab bar after the first layout pass.
                    if (auto* window = ImGui::FindWindowByName(winLookup.c_str()))
                    {
                        if (window->DockNode && window->DockNode->TabBar)
                        {
                            window->DockNode->TabBar->NextSelectedTabId = window->TabId;
                        }
                        if (window->WasActive)
                        {
                            m_pendingFocusPanel.clear();
                        }
                    }
                    else
                    {
                        m_pendingFocusPanel.clear();
                    }
                }
            }
        }
    }

    void EditorUI::RenderModalDialogs()
    {
        RenderUnsavedChangesDialog();
        RenderLayoutDialogs();

        if (m_currentDialog.isOpen)
        {
            ImGui::OpenPopup(m_currentDialog.title.c_str());

            if (ImGui::BeginPopupModal(m_currentDialog.title.c_str(), &m_currentDialog.isOpen))
            {
                if (m_currentDialog.content)
                {
                    m_currentDialog.content();
                }

                ImGui::Separator();

                for (const auto& [buttonName, callback] : m_currentDialog.buttons)
                {
                    if (ImGui::Button(buttonName.c_str()))
                    {
                        if (callback)
                        {
                            callback();
                        }
                        m_currentDialog.isOpen = false;
                    }
                    ImGui::SameLine();
                }

                ImGui::EndPopup();
            }
        }
    }

    std::string EditorUI::UnsavedProjectAssets(DocumentTransitionAction action, std::string* firstPanel) const
    {
        if (action != DocumentTransitionAction::OpenProject && action != DocumentTransitionAction::CreateProject &&
            action != DocumentTransitionAction::Exit)
        {
            return {};
        }
        std::string names;
        const auto add = [&](const char* panel, const std::string& title)
        {
            if (names.empty() && firstPanel)
            {
                *firstPanel = panel;
            }
            if (!names.empty())
            {
                names += ", ";
            }
            names += title;
        };
        if (auto it = m_panels.find("MaterialEditor"); it != m_panels.end())
        {
            auto* materials = dynamic_cast<MaterialEditorPanel*>(it->second.get());
            if (materials && materials->HasUnsavedChanges())
            {
                add("MaterialEditor", "Material Editor");
            }
        }
        for (const char* key : {"VisualScript", "CinematicSequencer"})
        {
            auto it = m_panels.find(key);
            if (it != m_panels.end() && it->second && it->second->IsModified())
            {
                add(key, std::string_view(key) == "VisualScript" ? "Visual Script" : "Cinematic Sequencer");
            }
        }
        if (m_prefabManager)
        {
            for (const auto& name : m_prefabManager->GetPrefabNames())
            {
                auto* asset = m_prefabManager->GetPrefab(name);
                if (asset && asset->IsModified())
                {
                    add("PrefabEditor", "Prefab Editor");
                    break;
                }
            }
        }
        return names;
    }

    void EditorUI::RenderUnsavedChangesDialog()
    {
        if (!m_documentTransitionGuard.HasPending())
        {
            return;
        }

        std::string reviewPanel;
        const auto assets = UnsavedProjectAssets(m_documentTransitionGuard.GetPending(), &reviewPanel);
        const char* popupTitle = assets.empty() ? "Unsaved Scene Changes" : "Unsaved Project Changes";
        ImGui::OpenPopup(popupTitle);
        ImGui::SetNextWindowSize(ImVec2(Spark::Ui::Em(34.0f), 0.0f), ImGuiCond_Appearing);
        if (!ImGui::BeginPopupModal(popupTitle, nullptr, ImGuiWindowFlags_AlwaysAutoResize))
        {
            return;
        }

        if (!assets.empty())
        {
            ImGui::TextWrapped("Unsaved edits in %s. Return to these panels to save them.", assets.c_str());
            if (ImGui::Button("Review edits"))
            {
                m_documentTransitionGuard.Resolve(UnsavedChangesDecision::Cancel);
                ClearPendingProjectTransition();
                ImGui::CloseCurrentPopup();
                SetPanelVisible(reviewPanel, true);
                ImGui::EndPopup();
                return;
            }
        }
        if (IsSceneModified())
        {
            ImGui::TextWrapped("%s has unsaved changes.", m_currentSceneName.c_str());
        }
        ImGui::Separator();

        const ImVec2 decisionButtonSize(Spark::Ui::Em(8.0f), 0.0f);
        if (assets.empty() && ImGui::Button("Save", decisionButtonSize))
        {
            if (SaveScene())
            {
                const auto action = m_documentTransitionGuard.Resolve(UnsavedChangesDecision::Save, true);
                ImGui::CloseCurrentPopup();
                ExecuteDocumentTransition(action);
            }
            else
            {
                m_documentTransitionGuard.Resolve(UnsavedChangesDecision::Save, false);
            }
            // A failed save deliberately leaves both the modal and pending
            // action intact so the user can retry, Discard, or Cancel.
        }
        if (assets.empty())
        {
            ImGui::SameLine();
        }
        if (ImGui::Button(assets.empty() ? "Discard" : "Continue without saving",
                          assets.empty() ? decisionButtonSize : ImVec2{}))
        {
            const auto action = m_documentTransitionGuard.Resolve(UnsavedChangesDecision::Discard);
            SuppressRecoveryAfterExplicitDocumentDiscard();
            ImGui::CloseCurrentPopup();
            ExecuteDocumentTransition(action);
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel", decisionButtonSize) || ImGui::IsKeyPressed(ImGuiKey_Escape))
        {
            m_documentTransitionGuard.Resolve(UnsavedChangesDecision::Cancel);
            ClearPendingProjectTransition();
            ImGui::CloseCurrentPopup();
        }

        ImGui::EndPopup();
    }

    void EditorUI::QueueDroppedAsset(const std::filesystem::path& path)
    {
        if (!m_projectManager || !m_projectManager->HasOpenProject())
        {
            ShowNotification("Open a project before importing assets.", "warning", 4.f);
            return;
        }
        if (m_pendingDrops.size() >= 64)
        {
            ShowNotification("Only the first 64 files were queued. Drop the rest separately.", "warning", 5.f);
            return;
        }
        try
        {
            if (m_pendingDrops.empty())
            {
                m_dropProject = ProjectManager::GetActiveProjectPath();
                m_dropFolder.clear();
                m_dropPopupRequested = true;
            }
            m_pendingDrops.push_back(PathToUtf8(path));
        }
        catch (const std::exception&)
        {
            ShowNotification("Could not read a dropped filename.", "error", 5.f);
        }
    }

    void EditorUI::RenderDroppedAssets()
    {
        if (m_pendingDrops.empty())
        {
            return;
        }
        const auto it = m_panels.find("AssetBrowser");
        auto* browser = it == m_panels.end() ? nullptr : dynamic_cast<AssetBrowserPanel*>(it->second.get());
        const bool available = browser && m_dropProject == ProjectManager::GetActiveProjectPath() &&
                               !browser->GetProjectPath().empty() && !browser->GetCurrentFolder().empty();
        const char* title = "Import assets";
        if (m_dropPopupRequested)
        {
            if (!available)
            {
                ShowNotification("Choose an asset folder in the open project and drop the files again.", "warning",
                                 5.f);
                m_pendingDrops.clear();
                return;
            }
            if (ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup))
            {
                return;
            }
            m_dropFolder = browser->GetCurrentFolder();
            SetPanelVisible("AssetBrowser", true);
            ImGui::OpenPopup(title);
            m_dropPopupRequested = false;
        }
        if (!ImGui::BeginPopupModal(title, nullptr, ImGuiWindowFlags_AlwaysAutoResize))
        {
            if (!ImGui::IsPopupOpen(title))
            {
                m_pendingDrops.clear();
            }
            return;
        }
        const bool unchanged = available && browser->GetCurrentFolder() == m_dropFolder;
        const float width = std::min(34.f * ImGui::GetFontSize(), 0.8f * ImGui::GetIO().DisplaySize.x);
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + width);
        ImGui::Text("Copy %zu file(s) into", m_pendingDrops.size());
        ImGui::TextUnformatted(m_dropFolder.c_str());
        ImGui::PopTextWrapPos();
        if (ImGui::BeginChild("Files", ImVec2(width, 7.f * ImGui::GetTextLineHeightWithSpacing()),
                              ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar))
        {
            for (const auto& path : m_pendingDrops)
            {
                ImGui::TextUnformatted(path.c_str());
            }
        }
        ImGui::EndChild();
        if (!unchanged)
        {
            ImGui::TextUnformatted("Destination changed. Cancel and drop the files again.");
        }
        ImGui::BeginDisabled(!unchanged);
        const bool importNow = ImGui::Button("Import");
        ImGui::EndDisabled();
        ImGui::SameLine();
        const bool cancelled = ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape, false);
        if (cancelled || (importNow && unchanged))
        {
            if (!cancelled && importNow && unchanged)
            {
                const bool ok = browser->ImportDroppedFiles(m_pendingDrops);
                ShowNotification(browser->GetLastOperationMessage(), ok ? "success" : "warning", 6.f);
            }
            m_pendingDrops.clear();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    bool EditorUI::NeedsPreviewCamera() const
    {
        if (!m_projectManager || !m_projectManager->HasOpenProject() || !GetWorld())
        {
            return false;
        }
        const auto& project = m_projectManager->GetCurrentProject();
        if (!project.hasTemplateIdentity || project.templateType != ProjectTemplate::Empty)
        {
            return false;
        }
        auto& registry = GetWorld()->GetRegistry();
        for (auto id : registry.view<::NameComponent, ::Camera, ::Transform>())
        {
            if (registry.get<::NameComponent>(id).name == "Preview Camera")
            {
                return false;
            }
        }
        return true;
    }

    void EditorUI::StartFirstPlayGuide()
    {
        auto& tutorial = TutorialSystem::GetInstance();
        tutorial.StopTutorial();
        TutorialSequence guide;
        guide.name = "First playable scene";
        guide.description = "Try a change in a running starter project.";
        const auto add = [&](const char* action, const char* text, const char* panel = "") {
            guide.steps.push_back({TutorialStepType::WaitForAction, panel, text, TooltipPosition::Bottom, action, 0.f});
        };
        add("open", "Open a starter project. Platformer Kit has coins you can move and collect.");
        add("select", "Choose a prop in Hierarchy, then use the current selection. In Platformer Kit, try Coin 1.",
            "Hierarchy");
        add("edit", "In Inspector, adjust the X position a little. Press Enter to commit the edit.", "Inspector");
        add("launch", "Press F5 to launch the game with your unsaved changes. Look for the prop you moved.");
        add("stop", "Switch back to the editor. Press Shift+F5 to stop this game.");
        add("finish", "Your edit stays in the scene. Ctrl+Z undoes the edit. Ctrl+S saves it.");
        tutorial.RegisterTutorial(std::move(guide));
        tutorial.StartTutorial("First playable scene");
        m_startPage.Close();
        m_guideSequence = Spark::Editor::CommandHistory::GetInstance().GetEditSequence();
        SetPanelVisible("Hierarchy", true);
        SetPanelVisible("Inspector", true);
    }

    void EditorUI::RenderFirstPlayGuide(float sceneLeft, float sceneTop)
    {
        auto& tutorial = TutorialSystem::GetInstance();
        if (tutorial.GetCurrentTutorialName() != "First playable scene")
        {
            return;
        }
        const auto* step = tutorial.GetCurrentStep();
        if (!step)
        {
            return;
        }
        const auto index = tutorial.GetCurrentStepIndex();
        const bool project = m_projectManager && m_projectManager->HasOpenProject();
        const auto selected = GetSelectedEntity();
        const auto sequence = Spark::Editor::CommandHistory::GetInstance().GetEditSequence();
        if (index && !project)
        {
            tutorial.GoToStep(0);
            return;
        }
        const auto& action = step->requiredAction;
        auto* pose = GetWorld() && selected != entt::null && GetWorld()->GetRegistry().valid(selected)
                         ? GetWorld()->GetComponent<::Transform>(selected)
                         : nullptr;
        if (action == "edit" && (!pose || selected != m_guideSelection))
        {
            tutorial.GoToStep(1);
            return;
        }
        const bool needsPreview = action == "select" && NeedsPreviewCamera();
        if (action == "stop" && !IsProjectPlaying() && ProjectControls() && ProjectControls()->ProjectFailed())
        {
            ShowNotification(ProjectControls()->GetProjectStatus(), "error", 6.f);
            tutorial.GoToStep(3);
            return;
        }
        if ((action == "open" && project) ||
            (action == "edit" && pose && pose->position.x != m_guidePositionX && sequence != m_guideSequence &&
             IsSceneModified()) ||
            (action == "launch" && IsProjectPlaying() && !m_playSnapshot.empty() &&
             m_playSnapshot != m_guidePreviousSession) ||
            (action == "stop" && !IsProjectPlaying() && ProjectControls() && !ProjectControls()->ProjectFailed()))
        {
            if (action == "edit")
            {
                m_guidePreviousSession = m_playSnapshot;
            }
            m_guideSequence = sequence;
            tutorial.AdvanceStep();
            return;
        }

        bool open = true;
        // Keep the Hierarchy and Inspector accessible throughout the exercise.
        ImGui::SetNextWindowPos(ImVec2(sceneLeft + ImGui::GetFontSize(), sceneTop + 5.f * ImGui::GetFontSize()),
                                ImGuiCond_Appearing);
        ImGui::SetNextWindowSize(ImVec2(22.f * ImGui::GetFontSize(), 0.f), ImGuiCond_Appearing);
        if (ImGui::Begin("First playable scene", &open, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoDocking))
        {
            const float width = 20.f * ImGui::GetFontSize();
            ImGui::Text("Step %u of %u", index + 1, tutorial.GetTotalSteps());
            ImGui::ProgressBar(float(index + 1) / float(tutorial.GetTotalSteps()), ImVec2(width, 0.f), "");
            ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + width);
            ImGui::TextUnformatted(
                needsPreview
                    ? "Open the Empty starter's preview scene to edit a prop. Your blank scene is kept separate."
                    : step->message.c_str());
            ImGui::PopTextWrapPos();
            ImGui::Spacing();
            if (action == "open" && ImGui::Button("Open project"))
            {
                ShowOpenProjectDialog();
            }
            if (needsPreview && ImGui::Button("Open RuntimePreview"))
            {
                std::string preview;
                if (m_projectManager->ResolveProjectScenePath("Scenes/RuntimePreview.sparkscene", preview))
                {
                    RequestOpenScenePath(preview);
                }
                else
                {
                    ShowNotification(
                        "No preview scene is installed for this project. Choose Platformer Kit to follow the guide.",
                        "warning", 7.f);
                    ShowNewProjectDialog();
                }
            }
            if (action == "select" && !needsPreview && GetWorld())
            {
                if (ImGui::Button("Show hierarchy"))
                {
                    SetPanelVisible("Hierarchy", true);
                }
                auto& registry = GetWorld()->GetRegistry();
                const auto choose = [&](::EntityID entity)
                {
                    SetSelectedEntity(entity);
                    m_guideSelection = entity;
                    m_guidePositionX = registry.get<::Transform>(entity).position.x;
                    m_guideSequence = sequence;
                    tutorial.AdvanceStep();
                };
                for (auto entity : registry.view<::NameComponent, ::Transform>())
                {
                    if (registry.get<::NameComponent>(entity).name == "Coin 1")
                    {
                        if (ImGui::Button("Select Coin 1"))
                        {
                            choose(entity);
                        }
                        break;
                    }
                }
                if (pose && ImGui::Button("Use current selection"))
                {
                    choose(selected);
                }
            }
            if (action == "edit" && pose)
            {
                if (const auto* name = GetWorld()->GetComponent<::NameComponent>(selected))
                {
                    ImGui::TextWrapped("Editing %s", name->name.c_str());
                }
                if (ImGui::Button("Show inspector"))
                {
                    SetPanelVisible("Inspector", true);
                }
                if (ImGui::Button("Move X by +0.5 m"))
                {
                    const auto before = m_document.Capture();
                    const float previous = pose->position.x;
                    pose->position.x += 0.5f;
                    if (!m_document.RecordApplied(before, "Move selected object along X"))
                    {
                        pose->position.x = previous;
                    }
                }
            }
            if (action == "launch" && ImGui::Button("Play (F5)"))
            {
                PlayProject();
            }
            if (action == "stop" && ImGui::Button("Stop (Shift+F5)"))
            {
                StopProject();
            }
            if (action == "finish" && ImGui::Button("Finish"))
            {
                tutorial.AdvanceStep();
            }
            if (action != "finish")
            {
                ImGui::SameLine();
                if (ImGui::Button("End guide"))
                {
                    open = false;
                }
            }
        }
        ImGui::End();
        if (!open)
        {
            tutorial.StopTutorial();
        }
    }

    void EditorUI::RenderStartPage()
    {
        if (!m_startPage.IsOpen())
        {
            return;
        }

        // Join the centre dock node. A dock tree loaded from settings never ran SetupDefaultDockLayout, so fall
        // back to the node the Scene view lives in.
        ImGuiID dockId = m_centreDockId;
        if (dockId == 0)
        {
            if (const auto it = m_panels.find("SceneView"); it != m_panels.end() && it->second)
            {
                const std::string sceneWindow = "###" + it->second->GetID();
                if (const ImGuiWindow* window = ImGui::FindWindowByName(sceneWindow.c_str()))
                {
                    dockId = window->DockId;
                }
            }
        }

        const StartPageResult result = m_startPage.Draw(m_preferences, dockId);
        if (result.preferencesChanged)
        {
            SavePreferences();
        }

        switch (result.action)
        {
        case StartPageAction::FirstPlay:
            StartFirstPlayGuide();
            break;
        case StartPageAction::OpenScene:
            ShowOpenSceneDialog();
            break;
        case StartPageAction::NewScene:
            NewScene();
            break;
        case StartPageAction::OpenProjectFolder:
            ShowOpenProjectDialog();
            break;
        case StartPageAction::ResetLayout:
            ResetToDefaultLayout();
            break;
        case StartPageAction::OpenRecentScene:
            RequestOpenScenePath(result.recentScene);
            break;
        case StartPageAction::None:
            break;
        }
    }

    void EditorUI::RenderAppearanceWindow()
    {
        if (m_appearanceWindow.Draw(m_preferences))
        {
            CommitPreferenceChange();
        }
    }

    void EditorUI::RenderNotificationHistory()
    {
        namespace Ui = Spark::Ui;
        constexpr const char* kPopup = "Notifications###SparkNotificationHistory";
        if (m_notificationHistoryRequested)
        {
            m_notificationHistoryRequested = false;
            ImGui::OpenPopup(kPopup);
        }
        ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
        if (ImGui::BeginPopup(kPopup))
        {
            {
                Ui::ScopedFont strong(Ui::FontRole::Strong);
                ImGui::TextUnformatted("Notifications");
            }
            ImGui::Separator();
            m_notificationManager->RenderHistory();
            ImGui::EndPopup();
        }
    }

    void EditorUI::CommitPreferenceChange()
    {
        EditorAppearanceWindow::ApplyPreferences(m_preferences);
        m_currentTheme = EditorTheme::GetCurrentThemeName();
        SavePreferences();
    }

    void EditorUI::RenderLayoutDialogs()
    // NOTE: Intentionally exceeds the 60-line guideline -- the two layout prompts read top to bottom.
    {
        namespace Ui = Spark::Ui;

        constexpr const char* kSaveAsPopup = "Save Layout As###SparkLayoutSaveAs";
        if (m_saveLayoutAsRequested)
        {
            m_saveLayoutAsRequested = false;
            m_layoutNameError.clear();
            ImGui::OpenPopup(kSaveAsPopup);
        }
        ImGui::SetNextWindowSize(ImVec2(Ui::Em(26.0f), 0.0f), ImGuiCond_Appearing);
        if (ImGui::BeginPopupModal(kSaveAsPopup, nullptr, ImGuiWindowFlags_AlwaysAutoResize))
        {
            ImGui::TextUnformatted("Layout name");
            if (ImGui::IsWindowAppearing())
            {
                ImGui::SetKeyboardFocusHere();
            }
            ImGui::SetNextItemWidth(-FLT_MIN);
            const bool submitted = ImGui::InputText("##layoutName", m_layoutNameBuffer, sizeof(m_layoutNameBuffer),
                                                    ImGuiInputTextFlags_EnterReturnsTrue);
            const std::string name(m_layoutNameBuffer);
            const bool valid = EditorLayoutManager::IsValidLayoutName(name);
            const bool exists = valid && m_layoutManager && m_layoutManager->HasLayout(name);
            ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + Ui::Em(24.0f));
            if (!name.empty() && !valid)
            {
                Ui::StatusText(Ui::Status::Error,
                               "Use up to %zu characters, none of \\ / : * ? \" < > |, and no leading space or "
                               "trailing dot or space.",
                               EditorLayoutManager::kMaxLayoutNameLength);
            }
            else if (exists)
            {
                Ui::StatusText(Ui::Status::Warning, "A layout named \"%s\" exists and will be replaced.", name.c_str());
            }
            if (!m_layoutNameError.empty())
            {
                Ui::StatusText(Ui::Status::Error, "%s", m_layoutNameError.c_str());
            }
            ImGui::PopTextWrapPos();
            ImGui::Separator();

            bool save = submitted && valid;
            {
                Ui::ScopedDisabled disabled(!valid, "Enter a layout name first");
                save |= Ui::PrimaryButton(exists ? "Replace" : "Save");
            }
            ImGui::SameLine();
            const bool cancel = Ui::SecondaryButton("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape, false);
            if (save)
            {
                if (SaveLayout(name, "Saved from the toolbar"))
                {
                    Notify(NotificationSeverity::Success, "Layout saved", name);
                    m_layoutNameBuffer[0] = '\0';
                    ImGui::CloseCurrentPopup();
                }
                else
                {
                    m_layoutNameError = m_layoutManager && !m_layoutManager->GetLastError().empty()
                                            ? m_layoutManager->GetLastError()
                                            : "The layout could not be written to the layout folder.";
                }
            }
            else if (cancel)
            {
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }

        constexpr const char* kDeletePopup = "##SparkLayoutDelete";
        if (m_deleteLayoutRequested)
        {
            m_deleteLayoutRequested = false;
            ImGui::OpenPopup(kDeletePopup);
        }
        if (m_layoutPendingDelete.empty())
        {
            return;
        }
        const std::string body =
            "Delete the saved layout \"" + m_layoutPendingDelete + "\"? Its panel arrangement cannot be restored.";
        if (Ui::ConfirmDestructive(kDeletePopup, "Delete layout?", body.c_str(), "Delete"))
        {
            if (m_layoutManager && m_layoutManager->DeleteLayout(m_layoutPendingDelete))
            {
                Notify(NotificationSeverity::Success, "Layout deleted", m_layoutPendingDelete);
                if (m_preferences.lastLayout == m_layoutPendingDelete)
                {
                    m_preferences.lastLayout.clear();
                    SavePreferences();
                }
            }
            else
            {
                Notify(NotificationSeverity::Error, "Layout not deleted",
                       m_layoutManager ? m_layoutManager->GetLastError() : std::string());
            }
            m_layoutPendingDelete.clear();
        }
        else if (!ImGui::IsPopupOpen(kDeletePopup))
        {
            // Cancelled or dismissed with Esc.
            m_layoutPendingDelete.clear();
        }
    }

    void EditorUI::AdoptPreferences(EditorPreferences prefs, bool persist)
    {
        m_preferences = std::move(prefs);
        m_persistPreferences = persist;
        Spark::Ui::SetStatusCues(m_preferences.statusLabels, m_preferences.statusPatterns);
    }

    void EditorUI::FollowSystemAppearance()
    {
        if (m_preferences.appearance != "system")
        {
            return;
        }
        EditorTheme::SetAppearanceOverride(EditorAppearanceWindow::AppearanceOverrideFor(m_preferences.appearance));
        m_currentTheme = EditorTheme::GetCurrentThemeName();
    }

    void EditorUI::SavePreferences()
    {
        if (!m_persistPreferences)
        {
            return;
        }
        std::string error;
        if (!SaveEditorPreferences(EditorPreferencesPath(), m_preferences, &error))
        {
            Spark::SimpleConsole::GetInstance().LogWarning("Editor preferences were not saved: " + error);
        }
    }

    void EditorUI::RememberRecentScene(const std::string& scenePath)
    {
        if (scenePath.empty())
        {
            return;
        }
        PushRecentScene(m_preferences, scenePath);
        SavePreferences();
    }

    void EditorUI::StepUiScale(int direction)
    {
        // Ctrl+0 and the status-bar reset return to Auto: the display scale with a 100 % user factor.
        m_preferences.uiScale =
            direction == 0 ? 0.0f : EditorAppearanceWindow::StepUserScale(m_preferences.uiScale, direction);
        // Only the user factor: a display-scale change queued for the same frame keeps its pending value.
        Spark::Ui::RequestUserScale(m_preferences.uiScale > 0.0f ? m_preferences.uiScale : 1.0f);
        SavePreferences();
    }

    void EditorUI::UpdateStats(float deltaTime)
    {
        auto now = std::chrono::steady_clock::now();
        auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(now - m_lastStatsUpdate);

        if (elapsed.count() >= 500)
        {                                            // Update every 500ms
            m_stats.frameTime = deltaTime * 1000.0f; // Convert to ms
            m_stats.visiblePanels = 0;
            m_stats.totalPanels = static_cast<int>(m_panels.size());

            for (const auto& [name, panel] : m_panels)
            {
                if (panel && panel->IsVisible())
                {
                    m_stats.visiblePanels++;
                }
            }

            m_stats.lastUpdate = now;
            m_lastStatsUpdate = now;
        }
    }

    // Simple implementations for interface methods
    bool EditorUI::IsPanelVisible(const std::string& panelName) const
    {
        auto it = m_panels.find(panelName);
        return (it != m_panels.end() && it->second) ? it->second->IsVisible() : false;
    }

    void EditorUI::SetPanelVisible(const std::string& panelName, bool visible)
    {
        if (visible && panelName == "Appearance")
        {
            OpenAppearanceWindow();
            return;
        }
        if (visible && panelName == "PanelHelp")
        {
            m_showPanelHelp = true;
            return;
        }
        if (visible && panelName == "FirstPlay")
        {
            StartFirstPlayGuide();
            return;
        }
        auto it = m_panels.find(panelName);
        if (it != m_panels.end() && it->second)
        {
            it->second->SetVisible(visible);
            if (visible)
            {
                m_pendingFocusPanel = panelName;
            }
        }
    }

    bool EditorUI::SaveLayout(const std::string& layoutName, const std::string& description)
    {
        SPARK_LOG_INFO(Spark::LogCategory::Editor, "Saving layout: %s", layoutName.c_str());
        // Implementation for saving ImGui docking layout
        try
        {
            if (!m_layoutManager || !m_layoutManager->IsInitialized())
            {
                return false;
            }

            for (const auto& [name, panel] : m_panels)
            {
                if (panel)
                {
                    m_layoutManager->SetPanelVisible(name, panel->IsVisible());
                    float width = 0.0f;
                    float height = 0.0f;
                    float x = 0.0f;
                    float y = 0.0f;
                    panel->GetSize(width, height);
                    panel->GetPosition(x, y);
                    m_layoutManager->SetPanelSize(name, width, height);
                    m_layoutManager->SetPanelPosition(name, x, y);
                }
            }
            if (!m_layoutManager->SaveCurrentLayout(layoutName, description))
            {
                Spark::SimpleConsole::GetInstance().LogError(m_layoutManager->GetLastError());
                return false;
            }

            const std::filesystem::path filePath =
                std::filesystem::path(m_layoutManager->GetLayoutDirectory()) / (layoutName + ".ini");

            // Save ImGui settings to specific file
            ImGui::SaveIniSettingsToDisk(filePath.string().c_str());
            if (!std::filesystem::exists(filePath))
            {
                return false;
            }

            // Save layout metadata
            std::ofstream metaFile(filePath.string() + ".meta");
            if (metaFile.is_open())
            {
                metaFile << "name=" << layoutName << "\n";
                metaFile << "description=" << description << "\n";
                auto now = std::chrono::system_clock::now();
                auto time_t = std::chrono::system_clock::to_time_t(now);
                metaFile << "created=" << time_t << "\n";
            }
            if (!metaFile.good())
            {
                return false;
            }

            // The toolbar Layout dropdown shows the layout last saved or loaded.
            m_workspacePreset = nullptr;
            m_preferences.workspacePreset.clear();
            m_preferences.lastLayout = layoutName;
            SavePreferences();
            return true;
        }
        catch (const std::exception&)
        {
            return false;
        }
    }

    bool EditorUI::LoadLayout(const std::string& layoutName)
    {
        SPARK_LOG_INFO(Spark::LogCategory::Editor, "Loading layout: %s", layoutName.c_str());
        // Implementation for loading ImGui docking layout
        try
        {
            if (!m_layoutManager)
            {
                return false;
            }
            if (!m_layoutManager->LoadLayout(layoutName))
            {
                // A damaged or newer-version layout changes nothing; say why instead of failing silently.
                Spark::SimpleConsole::GetInstance().LogError(m_layoutManager->GetLastError());
                return false;
            }

            const std::filesystem::path filePath =
                std::filesystem::path(m_layoutManager->GetLayoutDirectory()) / (layoutName + ".ini");

            if (!std::filesystem::exists(filePath))
            {
                SPARK_LOG_WARN(Spark::LogCategory::Editor, "Layout file not found: %s", filePath.string().c_str());
                return false;
            }

            for (const std::string& panelName : m_layoutManager->GetRegisteredPanels())
            {
                SetPanelVisible(panelName, m_layoutManager->IsPanelVisible(panelName));
            }

            // Loading an ini file rebuilds ImGui's dock tree.  Queue it for
            // the start of the next frame so no dockspace/window is active.
            m_pendingLayoutIniPath = filePath.string();
            m_workspacePreset = nullptr;
            m_defaultDockLayoutResetRequested = false;

            if (m_preferences.lastLayout != layoutName || !m_preferences.workspacePreset.empty())
            {
                m_preferences.workspacePreset.clear();
                m_preferences.lastLayout = layoutName;
                SavePreferences();
            }

            return true;
        }
        catch (const std::exception&)
        {
            return false;
        }
    }

    void EditorUI::ResetToDefaultLayout()
    {
        SPARK_LOG_INFO(Spark::LogCategory::Editor, "Resetting to default layout");
        // Keep one canonical visibility policy for first launch and reset.
        m_workspacePreset = nullptr;
        SetDefaultPanelVisibility();

        // Re-apply the current theme instead of resetting to bare defaults
        ApplyTheme(m_currentTheme);

        // Force the destructive default rebuild on the next frame. Startup
        // initialization itself preserves any saved ImGui dock tree.
        m_defaultDockLayoutResetRequested = true;

        if (!m_preferences.lastLayout.empty() || !m_preferences.workspacePreset.empty())
        {
            m_preferences.workspacePreset.clear();
            m_preferences.lastLayout.clear();
            SavePreferences();
        }
    }

    void EditorUI::ApplyTheme(const std::string& themeName)
    {
        SPARK_LOG_INFO(Spark::LogCategory::Editor, "Applying theme: %s", themeName.c_str());

        if (!EditorTheme::ApplyTheme(themeName))
        {
            SPARK_LOG_WARN(Spark::LogCategory::Editor, "Theme '%s' not found, falling back to ImGui dark",
                           themeName.c_str());
            // Fallback to basic ImGui dark style
            ImGui::StyleColorsDark();
        }
        m_currentTheme = EditorTheme::GetCurrentThemeName();
    }

    void EditorUI::ShowNotification(const std::string& message, const std::string& type, float duration)
    {
        m_notificationManager->Show(message, type, duration);
    }

    void EditorUI::Notify(NotificationSeverity severity, std::string title, std::string body, float seconds)
    {
        m_notificationManager->Notify(severity, std::move(title), std::move(body), seconds);
    }

    std::string EditorUI::ExecuteCommand(const std::string& command)
    {
        // Simple command parsing
        std::vector<std::string> parts;
        std::string current;
        for (char c : command)
        {
            if (c == ' ')
            {
                if (!current.empty())
                {
                    parts.push_back(current);
                    current.clear();
                }
            }
            else
            {
                current += c;
            }
        }
        if (!current.empty())
        {
            parts.push_back(current);
        }

        if (parts.empty())
        {
            return "Empty command";
        }

        auto it = m_commands.find(parts[0]);
        if (it != m_commands.end())
        {
            std::vector<std::string> args(parts.begin() + 1, parts.end());
            return it->second(args);
        }

        return "Unknown command: " + parts[0];
    }

    void EditorUI::RegisterCommand(const std::string& name,
                                   std::function<std::string(const std::vector<std::string>&)> handler,
                                   const std::string&)
    {
        if (name.empty() || !handler)
        {
            return;
        }
        m_commands[name] = handler;
    }

    void EditorUI::SetFrameNumber(uint64_t frameNumber)
    {
        m_frameNumber = frameNumber;
    }

    UIStats EditorUI::GetStats() const
    {
        return m_stats;
    }

    void EditorUI::SetEngineConnected(bool connected)
    {
        m_engineConnected = connected;
    }

    void EditorUI::UpdateAssetDatabaseInfo(int assetCount, size_t memoryUsage)
    {
        m_assetDatabaseSize = assetCount;
        m_assetMemoryUsage = memoryUsage;
    }

    void EditorUI::UpdateSceneInfo(int objectCount, int selectedCount)
    {
        m_sceneObjectCount = objectCount;
        m_selectedObjectCount = selectedCount;
    }

    bool EditorUI::HasRecoveryData()
    {
        return m_recoveryController.Snapshot() != nullptr;
    }

    std::string EditorUI::GetCanonicalActiveProjectIdentity() const
    {
        if (!m_projectManager || !m_projectManager->HasOpenProject())
        {
            return {};
        }

        const std::string activeProjectPath = ProjectManager::GetActiveProjectPath();
        if (activeProjectPath.empty())
        {
            return {};
        }

        try
        {
            std::error_code pathError;
            const std::filesystem::path canonicalProject =
                std::filesystem::weakly_canonical(PathFromUtf8(activeProjectPath), pathError);
            if (pathError || canonicalProject.empty() || !std::filesystem::is_directory(canonicalProject, pathError) ||
                pathError)
            {
                return {};
            }
            return PathToUtf8(canonicalProject.lexically_normal());
        }
        catch (...)
        {
            // Project identity must never fall back to the process working
            // directory: a failed canonicalization means no recovery capture.
            return {};
        }
    }

    std::string EditorUI::GetProjectRelativeCurrentScenePath() const
    {
        const std::string projectIdentity = GetCanonicalActiveProjectIdentity();
        if (projectIdentity.empty() || m_currentScenePath.empty())
        {
            return {};
        }

        try
        {
            const std::filesystem::path projectRoot = PathFromUtf8(projectIdentity);
            std::filesystem::path scenePath = PathFromUtf8(m_currentScenePath);
            if (scenePath.is_relative())
            {
                scenePath = projectRoot / scenePath;
            }

            std::error_code pathError;
            scenePath = std::filesystem::weakly_canonical(scenePath, pathError);
            if (pathError)
            {
                return {};
            }

            const std::filesystem::path relative =
                std::filesystem::relative(scenePath, projectRoot, pathError).lexically_normal();
            if (pathError || relative.empty() || relative.is_absolute() || *relative.begin() == "..")
            {
                return {};
            }
            return PathToUtf8(relative);
        }
        catch (...)
        {
            return {};
        }
    }

    void EditorUI::RecordRecoveryOperation(const std::string& description)
    {
        if (description.empty())
        {
            return;
        }

        m_recentRecoveryOperations.push_back(description);
        while (m_recentRecoveryOperations.size() > kMaxRecoveryOperations)
        {
            m_recentRecoveryOperations.pop_front();
        }

        if (m_crashHandler)
        {
            m_crashHandler->RecordOperation(description);
        }
    }

    void EditorUI::ResetRecoveryCaptureTracking()
    {
        auto& history = Spark::Editor::CommandHistory::GetInstance();
        m_lastCapturedSequence = history.GetEditSequence();
        m_lastObservedEditSequence = history.GetEditSequence();
        m_lastObservedUndoDepth = history.UndoCount();
        m_lastObservedRedoDepth = history.RedoCount();
        m_lastRecoveryCapture = std::chrono::steady_clock::time_point{};
        m_recentRecoveryOperations.clear();
        m_recoveryCaptureGate.ResetForNewDocument();
        m_recoveryWriteFailureShown = false;
    }

    void EditorUI::ObserveDocumentHistoryForRecovery()
    {
        if (!GetWorld())
        {
            return;
        }

        auto& history = Spark::Editor::CommandHistory::GetInstance();
        const uint64_t sequence = history.GetEditSequence();
        const size_t undoDepth = history.UndoCount();
        const size_t redoDepth = history.RedoCount();
        if (sequence != m_lastObservedEditSequence)
        {
            m_recoveryCaptureGate.NoteNewMutation();
            const bool wasUndo = undoDepth < m_lastObservedUndoDepth && redoDepth > m_lastObservedRedoDepth;
            std::string description = wasUndo ? history.GetRedoDescription() : history.GetUndoDescription();
            if (description.empty())
            {
                description = wasUndo ? history.GetUndoDescription() : history.GetRedoDescription();
            }
            RecordRecoveryOperation(description);

            m_lastObservedEditSequence = sequence;
            m_lastObservedUndoDepth = undoDepth;
            m_lastObservedRedoDepth = redoDepth;
            CaptureRecoveryIfDue(true);
            m_recoveryCaptureRequested = false;
            return;
        }

        m_lastObservedUndoDepth = undoDepth;
        m_lastObservedRedoDepth = redoDepth;
        CaptureRecoveryIfDue(m_recoveryCaptureRequested);
        m_recoveryCaptureRequested = false;
    }

    void EditorUI::CaptureRecoveryIfDue(bool force)
    {
        if (!GetWorld() || !m_projectManager || !m_projectManager->HasOpenProject() || !m_recoveryStore ||
            m_recoveryController.Snapshot() || !m_recoveryCaptureGate.AllowsCapture() || m_recoveryRecordInvalid ||
            !IsSceneModified())
        {
            return;
        }

        auto& history = Spark::Editor::CommandHistory::GetInstance();
        if (history.IsTransientSessionActive())
        {
            // Simulated edits must never replace the author's durable recovery.
            return;
        }
        const uint64_t editSequence = history.GetEditSequence();
        const auto now = std::chrono::steady_clock::now();
        if (!force && editSequence == m_lastCapturedSequence && now - m_lastRecoveryCapture < kRecoveryCaptureInterval)
        {
            return;
        }

        PersistRecoverySnapshotOnUiThread(editSequence);
    }

    bool EditorUI::PersistRecoverySnapshotOnUiThread(uint64_t editSequence)
    {
        const std::string projectIdentity = GetCanonicalActiveProjectIdentity();
        if (projectIdentity.empty() || !GetWorld() || !m_recoveryStore)
        {
            return false;
        }

        try
        {
            EditorRecoverySnapshot metadata;
            metadata.projectIdentity = projectIdentity;
            metadata.projectRelativeScene = GetProjectRelativeCurrentScenePath();
            metadata.sceneDisplayName = m_currentSceneName.empty() ? "Untitled" : m_currentSceneName;
            metadata.recentOperations.assign(m_recentRecoveryOperations.begin(), m_recentRecoveryOperations.end());
            metadata.dirtySequence = editSequence;
            metadata.capturedUnixMilliseconds = std::chrono::duration_cast<std::chrono::milliseconds>(
                                                    std::chrono::system_clock::now().time_since_epoch())
                                                    .count();

            std::string error;
            const EditorRecoverySnapshot snapshot =
                CaptureRecoverySnapshotOnCallingThread(*GetWorld(), std::move(metadata));
            if (!m_recoveryStore->Save(snapshot, error))
            {
                if (!m_recoveryWriteFailureShown)
                {
                    ShowNotification("Recovery snapshot was not saved: " + error, "warning", 5.0f);
                    m_recoveryWriteFailureShown = true;
                }
                return false;
            }

            m_lastCapturedSequence = editSequence;
            m_lastRecoveryCapture = std::chrono::steady_clock::now();
            m_recoveryWriteFailureShown = false;
            return true;
        }
        catch (const std::exception& error)
        {
            if (!m_recoveryWriteFailureShown)
            {
                ShowNotification("Recovery snapshot was not saved: " + std::string(error.what()), "warning", 5.0f);
                m_recoveryWriteFailureShown = true;
            }
            return false;
        }
    }

    void EditorUI::OfferMatchingRecoveryForCurrentProject()
    {
        ClearPendingRecoveryOffer();
        if (!m_recoveryStore)
        {
            return;
        }

        const std::string projectIdentity = GetCanonicalActiveProjectIdentity();
        if (projectIdentity.empty())
        {
            return;
        }

        EditorRecoveryLoadResult loaded = m_recoveryStore->LoadForProject(projectIdentity);
        if ((loaded.state == EditorRecoveryLoadState::Primary || loaded.state == EditorRecoveryLoadState::Backup) &&
            loaded.snapshot)
        {
            m_recoveryController.Offer(std::move(*loaded.snapshot), loaded.state == EditorRecoveryLoadState::Backup);
            return;
        }

        if (loaded.state == EditorRecoveryLoadState::Invalid)
        {
            m_recoveryRecordInvalid = true;
            ShowNotification("Recovery record was retained but could not be read: " + loaded.error, "warning", 6.0f);
        }
    }

    void EditorUI::ClearPendingRecoveryOffer()
    {
        // This is a project transition, not a user discard: the controller is
        // state-only and the on-disk record deliberately remains untouched.
        m_recoveryController.DismissAfterDiscard();
        m_lastRenderedRecoveryDialogState = EditorRecoveryDialogState::Hidden;
        m_recoveryRecordInvalid = false;
    }

    void EditorUI::SuppressRecoveryAfterExplicitDocumentDiscard()
    {
        // A discard in the unsaved-changes dialog is an explicit choice about
        // the current document. Never recreate that document's recovery data
        // during shutdown. A pending recovery offer is a separate explicit
        // choice and must remain until the user restores or discards it there.
        m_recoveryCaptureGate.SuppressAfterExplicitDiscard();
        if (!m_recoveryStore || m_recoveryController.Snapshot())
        {
            return;
        }

        const std::string projectIdentity = GetCanonicalActiveProjectIdentity();
        if (projectIdentity.empty())
        {
            return;
        }

        std::string error;
        if (!m_recoveryStore->ClearForProject(projectIdentity, error))
        {
            ShowNotification("Discarded document will not be re-captured, but matching recovery cleanup failed: " +
                                 error,
                             "warning", 6.0f);
        }
    }

    bool EditorUI::RestorePendingRecovery()
    {
        const EditorRecoverySnapshot* snapshot = m_recoveryController.Snapshot();
        if (!snapshot)
        {
            return false;
        }
        if (!m_recoveryStore)
        {
            m_recoveryController.SetRestoreFailure("Recovery storage is not available");
            return false;
        }

        const std::string projectIdentity = GetCanonicalActiveProjectIdentity();
        if (projectIdentity.empty())
        {
            m_recoveryController.SetRestoreFailure("Open the matching project before restoring recovery data");
            return false;
        }
        if (snapshot->projectIdentity != projectIdentity)
        {
            m_recoveryController.SetRestoreFailure("Recovery data belongs to a different project and was not restored");
            return false;
        }

        std::string restoreError;
        std::unique_ptr<::World> restored = DeserializeRecoverySnapshotIntoFreshWorld(*snapshot, restoreError);
        if (!restored)
        {
            m_recoveryController.SetRestoreFailure(restoreError);
            return false;
        }

        std::string restoredScenePath;
        std::string sceneName = "Recovered Scene";
        if (!snapshot->projectRelativeScene.empty())
        {
            try
            {
                const std::filesystem::path relativeScene = PathFromUtf8(snapshot->projectRelativeScene);
                std::filesystem::path resolvedScene;
                std::string pathError;
                if (!ResolvePathInsideProject(PathFromUtf8(projectIdentity), relativeScene, resolvedScene, pathError))
                {
                    m_recoveryController.SetRestoreFailure("Recovery scene path is outside the active project: " +
                                                           pathError);
                    return false;
                }
                restoredScenePath = PathToUtf8(resolvedScene);
                const std::string derivedSceneName = PathToUtf8(relativeScene.stem());
                if (!derivedSceneName.empty())
                {
                    sceneName = derivedSceneName;
                }
            }
            catch (const std::exception& exception)
            {
                m_recoveryController.SetRestoreFailure("Recovery scene path could not be resolved: " +
                                                       std::string(exception.what()));
                return false;
            }
        }

        const std::vector<std::string> previousOperations = snapshot->recentOperations;

        // Swap only after the complete recovery document was deserialized in a
        // fresh World. A parse or project-boundary failure above leaves the
        // current World, panels, history, and on-disk record intact.
        SwapWorld(std::move(restored));
        m_currentScenePath = restoredScenePath;
        // Snapshot display text is intentionally never used as a path or save
        // name. The actual document name is derived from a contained relative
        // scene, or a fixed safe name for an unsaved recovered document.
        m_currentSceneName = sceneName;
        m_sceneModified = true;
        m_recentRecoveryOperations.assign(previousOperations.begin(), previousOperations.end());
        while (m_recentRecoveryOperations.size() > kMaxRecoveryOperations)
        {
            m_recentRecoveryOperations.pop_front();
        }
        RecordRecoveryOperation("Restore recovery: " + sceneName);

        m_recoveryController.DismissAfterRestore();
        if (m_pluginManager)
        {
            m_pluginManager->NotifySceneLoad(m_currentScenePath.empty() ? m_currentSceneName : m_currentScenePath);
        }

        std::string cleanupError;
        if (!m_recoveryStore->ClearForProject(projectIdentity, cleanupError))
        {
            ShowNotification("Recovered document restored; recovery cleanup failed: " + cleanupError, "warning", 6.0f);
        }

        // The recovered World is intentionally dirty until the user saves it.
        // Re-capture immediately after clearing the consumed record so a crash
        // in this unsaved restored session still has a durable snapshot.
        CaptureRecoveryIfDue(true);
        return true;
    }

    bool EditorUI::DiscardPendingRecovery()
    {
        const EditorRecoverySnapshot* snapshot = m_recoveryController.Snapshot();
        if (!snapshot)
        {
            return false;
        }
        if (!m_recoveryStore)
        {
            m_recoveryController.SetRestoreFailure("Recovery storage is not available");
            return false;
        }

        const std::string projectIdentity = GetCanonicalActiveProjectIdentity();
        if (projectIdentity.empty() || snapshot->projectIdentity != projectIdentity)
        {
            m_recoveryController.SetRestoreFailure("Recovery data does not match the active project");
            return false;
        }

        std::string error;
        if (!m_recoveryStore->ClearForProject(projectIdentity, error))
        {
            m_recoveryController.SetRestoreFailure("Recovery record could not be discarded: " + error);
            return false;
        }

        m_recoveryController.DismissAfterDiscard();
        ShowNotification("Recovery snapshot discarded", "info");
        return true;
    }

    void EditorUI::ClearMatchingRecoveryAfterSuccessfulSave()
    {
        // A pending restore is an explicit decision the user has not made
        // yet. Saving the newly opened base document must not silently erase
        // that snapshot.
        if (!m_recoveryStore || m_recoveryController.Snapshot())
        {
            return;
        }

        const std::string projectIdentity = GetCanonicalActiveProjectIdentity();
        if (projectIdentity.empty())
        {
            return;
        }

        std::string error;
        if (!m_recoveryStore->ClearForProject(projectIdentity, error))
        {
            ShowNotification("Scene saved, but matching recovery data could not be cleared: " + error, "warning", 6.0f);
        }
        else
        {
            // A successful save is durable user data, so it is now safe to
            // resume captures after clearing an unreadable old recovery record.
            m_recoveryRecordInvalid = false;
        }
    }

    void EditorUI::RenderRecoveryModal()
    {
        constexpr const char* popupTitle = "Unsaved Recovery Available";
        const EditorRecoveryDialogState state = m_recoveryController.State();
        if (state == EditorRecoveryDialogState::Hidden)
        {
            m_lastRenderedRecoveryDialogState = EditorRecoveryDialogState::Hidden;
            return;
        }

        const EditorRecoverySnapshot* snapshot = m_recoveryController.Snapshot();
        if (!snapshot)
        {
            m_lastRenderedRecoveryDialogState = EditorRecoveryDialogState::Hidden;
            return;
        }

        // Open exactly once for each controller state transition; continually
        // opening the popup would steal focus from Restore/Discard buttons.
        if (state != m_lastRenderedRecoveryDialogState)
        {
            ImGui::OpenPopup(popupTitle);
            m_lastRenderedRecoveryDialogState = state;
        }

        const ImVec2 center = ImGui::GetMainViewport()->GetCenter();
        ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
        ImGui::SetNextWindowSize(ImVec2(Spark::Ui::Em(40.0f), 0.0f), ImGuiCond_Appearing);
        if (!ImGui::BeginPopupModal(popupTitle, nullptr, ImGuiWindowFlags_AlwaysAutoResize))
        {
            return;
        }

        ImGui::TextUnformatted("SparkEditor found an unsaved recovery snapshot for this project.");
        ImGui::Spacing();
        ImGui::Text("Scene: %s", snapshot->sceneDisplayName.c_str());
        const std::string capturedTime = FormatRecoveryCapturedTime(snapshot->capturedUnixMilliseconds);
        ImGui::Text("Captured: %s", capturedTime.c_str());
        if (m_recoveryController.UsesBackup())
        {
            Spark::Ui::StatusText(Spark::Ui::Status::Warning, "Using the last known-good backup snapshot");
        }
        if (!snapshot->recentOperations.empty())
        {
            ImGui::Spacing();
            ImGui::TextDisabled("Last operation");
            ImGui::TextWrapped("%s", snapshot->recentOperations.back().c_str());
        }

        if (state == EditorRecoveryDialogState::RestoreFailed)
        {
            ImGui::Spacing();
            ImGui::Separator();
            const std::string error(m_recoveryController.Error());
            Spark::Ui::StatusText(Spark::Ui::Status::Error, "Restore failed");
            ImGui::TextWrapped("%s", error.c_str());
        }

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::TextDisabled("Recovery is never restored automatically.");

        const ImVec2 recoveryButtonSize(Spark::Ui::Em(11.0f), 0.0f);
        if (ImGui::Button("Restore", recoveryButtonSize))
        {
            if (RestorePendingRecovery())
            {
                ImGui::CloseCurrentPopup();
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("Discard", recoveryButtonSize))
        {
            if (DiscardPendingRecovery())
            {
                ImGui::CloseCurrentPopup();
            }
        }
        ImGui::EndPopup();
    }

    bool EditorUI::ImportLayout(const std::string& filePath)
    {
        try
        {
            std::ifstream file(filePath);
            if (!file.is_open())
            {
                return false;
            }

            std::string content((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
            file.close();

            if (content.empty())
            {
                return false;
            }

            // Extract layout name from file content or use filename
            std::string layoutName = filePath;
            auto lastSlash = layoutName.find_last_of("/\\");
            if (lastSlash != std::string::npos)
            {
                layoutName = layoutName.substr(lastSlash + 1);
            }
            auto lastDot = layoutName.find_last_of('.');
            if (lastDot != std::string::npos)
            {
                layoutName = layoutName.substr(0, lastDot);
            }

            // Use layout manager to apply the imported layout
            if (m_layoutManager)
            {
                m_layoutManager->SaveCurrentLayout(layoutName, "Imported layout");
                return m_layoutManager->LoadLayout(layoutName);
            }

            return false;
        }
        catch (...)
        {
            return false;
        }
    }

    bool EditorUI::ExportLayout(const std::string& filePath)
    {
        try
        {
            std::ofstream file(filePath);
            if (!file.is_open())
            {
                return false;
            }

            // Export current layout state
            file << "{\n";
            file << "  \"layout\": {\n";
            file << "    \"version\": 1,\n";

            // Export panel visibility states
            file << "    \"panels\": {\n";
            bool first = true;
            for (const auto& [name, panel] : m_panels)
            {
                if (!panel)
                {
                    continue;
                }
                if (!first)
                {
                    file << ",\n";
                }
                file << "      \"" << name << "\": { \"visible\": " << (panel->IsVisible() ? "true" : "false") << " }";
                first = false;
            }
            file << "\n    }\n";
            file << "  }\n}\n";

            file.close();
            return true;
        }
        catch (...)
        {
            return false;
        }
    }

    void EditorUI::ShowModalDialog(const std::string& title, std::function<void()> content,
                                   const std::unordered_map<std::string, std::function<void()>>& buttons)
    {
        m_currentDialog.title = title;
        m_currentDialog.content = content;
        m_currentDialog.buttons = buttons;
        m_currentDialog.isOpen = true;
    }

    // ------------------------------------------------------------------
    // Project operations
    // ------------------------------------------------------------------
    void EditorUI::ShowNewProjectDialog()
    {
        if (m_projectBrowserPanel)
        {
            m_projectBrowserPanel->ShowNewProject();
        }
    }

    void EditorUI::ShowOpenProjectDialog()
    {
        if (m_projectBrowserPanel)
        {
            m_projectBrowserPanel->ShowOpenProject();
        }
    }

    void EditorUI::ShowProjectBrowser()
    {
        if (m_projectBrowserPanel)
        {
            m_projectBrowserPanel->ShowBrowser();
        }
    }

    bool EditorUI::RequestOpenProject(const std::string& projectPath)
    {
        if (projectPath.empty() || m_documentTransitionGuard.HasPending())
        {
            return false;
        }

        m_pendingProjectPath = projectPath;
        if (!m_documentTransitionGuard.Request(
                DocumentTransitionAction::OpenProject,
                IsSceneModified() || !UnsavedProjectAssets(DocumentTransitionAction::OpenProject).empty()))
        {
            return m_documentTransitionGuard.GetPending() == DocumentTransitionAction::OpenProject;
        }
        return ExecuteDocumentTransition(DocumentTransitionAction::OpenProject);
    }

    bool EditorUI::RequestCreateProject(const std::string& projectName, const std::string& parentDirectory,
                                        ProjectTemplate templateType, const std::string& description)
    {
        if (projectName.empty() || parentDirectory.empty() || m_documentTransitionGuard.HasPending())
        {
            return false;
        }

        m_pendingProjectName = projectName;
        m_pendingProjectParentDirectory = parentDirectory;
        m_pendingProjectTemplate = templateType;
        m_pendingProjectDescription = description;
        if (!m_documentTransitionGuard.Request(
                DocumentTransitionAction::CreateProject,
                IsSceneModified() || !UnsavedProjectAssets(DocumentTransitionAction::CreateProject).empty()))
        {
            return m_documentTransitionGuard.GetPending() == DocumentTransitionAction::CreateProject;
        }
        return ExecuteDocumentTransition(DocumentTransitionAction::CreateProject);
    }

    bool EditorUI::RequestDocumentTransition(DocumentTransitionAction action)
    {
        if (!m_documentTransitionGuard.Request(action, IsSceneModified() || !UnsavedProjectAssets(action).empty()))
        {
            return false;
        }
        return ExecuteDocumentTransition(action);
    }

    bool EditorUI::ExecuteDocumentTransition(DocumentTransitionAction action)
    {
        switch (action)
        {
        case DocumentTransitionAction::NewScene:
            NewSceneNow();
            return true;
        case DocumentTransitionAction::OpenSceneDialog:
            ShowOpenSceneDialogNow();
            return true;
        case DocumentTransitionAction::OpenScenePath:
        {
            const std::string scenePath = m_pendingScenePath;
            m_pendingScenePath.clear();
            if (!OpenScene(scenePath))
            {
                Notify(NotificationSeverity::Error, "Scene not opened", scenePath);
                return false;
            }
            return true;
        }
        case DocumentTransitionAction::OpenProject:
        {
            const std::string projectPath = m_pendingProjectPath;
            ClearPendingProjectTransition();
            std::string openError;
            if (!m_projectManager || !m_projectManager->OpenProject(projectPath, &openError))
            {
                ShowNotification("Failed to open project: " + (openError.empty() ? projectPath : openError), "error",
                                 8.0f);
                return false;
            }
            // Opened from the retained .bak: say why, so the user knows the primary was damaged.
            if (!openError.empty())
            {
                ShowNotification(openError, "warning", 8.0f);
            }
            return true;
        }
        case DocumentTransitionAction::CreateProject:
        {
            const std::string projectName = m_pendingProjectName;
            const std::string parentDirectory = m_pendingProjectParentDirectory;
            const ProjectTemplate templateType = m_pendingProjectTemplate;
            const std::string description = m_pendingProjectDescription;
            ClearPendingProjectTransition();
            if (!m_projectManager ||
                !m_projectManager->CreateProject(projectName, parentDirectory, templateType, description))
            {
                auto reason = m_projectManager ? m_projectManager->GetLastCreateError() : std::string{};
                if (reason.empty())
                {
                    reason = "Choose a new project name and a writable parent folder.";
                }
                ShowNotification("Could not create " + projectName + ". " + reason, "error", 8.f);
                return false;
            }
            return true;
        }
        case DocumentTransitionAction::Exit:
            m_exitRequested = true;
            return true;
        case DocumentTransitionAction::None:
            return false;
        }
        return false;
    }

    void EditorUI::ClearPendingProjectTransition()
    {
        m_pendingScenePath.clear();
        m_pendingProjectPath.clear();
        m_pendingProjectName.clear();
        m_pendingProjectParentDirectory.clear();
        m_pendingProjectDescription.clear();
        m_pendingProjectTemplate = ProjectTemplate::Blank3D;
    }

    bool EditorUI::RequestExitWithConfirmation()
    {
        if (m_exitRequested)
        {
            return true;
        }
        return RequestDocumentTransition(DocumentTransitionAction::Exit);
    }

    void EditorUI::NewScene()
    {
        RequestDocumentTransition(DocumentTransitionAction::NewScene);
    }

    void EditorUI::RequestOpenScenePath(const std::string& path)
    {
        if (path.empty() || m_documentTransitionGuard.HasPending())
        {
            return;
        }
        m_pendingScenePath = path;
        RequestDocumentTransition(DocumentTransitionAction::OpenScenePath);
    }

    void EditorUI::NewSceneNow()
    {
        auto fresh = std::make_unique<::World>();

        const ::EntityID lightEntity = fresh->CreateEntity("Directional Light");
        auto& lightTransform = fresh->AddComponent<::Transform>(lightEntity);
        lightTransform.position = {0.0f, 10.0f, 0.0f};
        lightTransform.rotation = {50.0f, -30.0f, 0.0f};
        auto& light = fresh->AddComponent<::LightComponent>(lightEntity);
        light.type = ::LightComponent::Type::Directional;

        const ::EntityID groundEntity = fresh->CreateEntity("Ground");
        auto& groundTransform = fresh->AddComponent<::Transform>(groundEntity);
        groundTransform.scale = {10.0f, 0.1f, 10.0f};
        fresh->AddComponent<::MeshRenderer>(groundEntity).meshPath = "__spark_primitive_ground__.obj";

        const ::EntityID cameraEntity = fresh->CreateEntity("Main Camera");
        auto& cameraTransform = fresh->AddComponent<::Transform>(cameraEntity);
        cameraTransform.position = {0.0f, 3.0f, -8.0f};
        cameraTransform.rotation = {15.0f, 0.0f, 0.0f};
        fresh->AddComponent<::Camera>(cameraEntity).isMainCamera = true;

        SwapWorld(std::move(fresh));
        SelectPrimaryWorldEntity();
        m_currentScenePath.clear();
        m_currentSceneName = "Untitled";
        m_sceneModified = false;
        Spark::Editor::CommandHistory::GetInstance().MarkSaved();
        RecordRecoveryOperation("New Scene");
        if (m_pluginManager)
        {
            m_pluginManager->NotifySceneLoad("Untitled");
        }
        ShowNotification("New scene created", "success");
    }

    void EditorUI::ResetWorldAfterProjectClose()
    {
        SwapWorld(std::make_unique<::World>());
        m_currentScenePath.clear();
        m_currentSceneName = "Untitled";
        m_sceneModified = false;
        Spark::Editor::CommandHistory::GetInstance().MarkSaved();
    }

    bool EditorUI::SaveScene()
    {
        if (!m_projectManager || !m_projectManager->HasOpenProject())
        {
            ShowNotification("Open a project first before saving a scene", "warning");
            return false;
        }
        const std::string targetPath = m_currentScenePath.empty()
                                           ? PathToUtf8(PathFromUtf8(m_projectManager->GetProjectScenesPath()) /
                                                        (m_currentSceneName + ".sparkscene"))
                                           : m_currentScenePath;
        if (!SaveCurrentScene(targetPath))
        {
            ShowNotification("Failed to save scene", "error");
            return false;
        }
        ShowNotification("Scene saved: " + m_currentSceneName, "success");
        return true;
    }

    PlayControlPanel* EditorUI::ProjectControls()
    {
        auto it = m_panels.find("PlayControl");
        return it == m_panels.end() ? nullptr : dynamic_cast<PlayControlPanel*>(it->second.get());
    }

    bool EditorUI::IsProjectPlaying()
    {
        auto* controls = ProjectControls();
        return controls && controls->IsProjectRunning();
    }

    bool EditorUI::PublishPlayScene(std::string& error)
    {
        namespace fs = std::filesystem;
        try
        {
            std::string contents;
            // EmptyProject intentionally ships a separate camera scene. The blank
            // authoring document and its history must stay untouched during preview.
            const auto& project = m_projectManager->GetCurrentProject();
            const auto* source = GetWorld();
            std::unique_ptr<::World> preview;
            if (project.hasTemplateIdentity && project.templateType == ProjectTemplate::Empty && source &&
                !source->GetEntityCount())
            {
                preview = std::make_unique<::World>(::World::EntityEventCleanupMode::Suppressed);
                std::string resolved;
                if (!m_projectManager->LoadProjectScene("Scenes/RuntimePreview.sparkscene", *preview, resolved, &error))
                {
                    return false;
                }
                source = preview.get();
            }
            if (!source || !Spark::TrySerializeWorld(*source, contents, &error))
            {
                if (error.empty())
                {
                    error = "Open a scene before playing.";
                }
                return false;
            }
            if (contents == m_lastPlayContents && !contents.empty())
            {
                return true;
            }

            fs::path file;
            if (!ResolvePathInsideProject(PathFromUtf8(m_playRoot), PathFromUtf8(m_playSnapshot), file, error))
            {
                return false;
            }
            std::error_code ec;
            if (!Spark::SaveFileDurability::WriteFileAtomically(file, contents, false, ec))
            {
                error = "Cannot update the play scene. Check free space and project permissions. " + ec.message();
                return false;
            }
            if (preview)
            {
                ShowNotification("Empty scene. Playing RuntimePreview. Open that scene to edit the preview.", "info",
                                 6.f);
            }
            m_lastPlayContents.swap(contents);
            return true;
        }
        catch (const std::exception& ex)
        {
            error = ex.what();
            return false;
        }
    }

    void EditorUI::ReleasePlayScene()
    {
        if (m_playSnapshot.empty())
        {
            return;
        }
        if (auto it = m_panels.find("ScriptEditor"); it != m_panels.end())
        {
            if (auto* scripts = dynamic_cast<ScriptEditorPanel*>(it->second.get()))
            {
                scripts->SyncPlayScripts({});
            }
        }
        if (auto it = m_panels.find("Profiler"); it != m_panels.end())
        {
            if (auto* profiler = dynamic_cast<PerformanceProfiler*>(it->second.get()))
            {
                profiler->SyncPlayPacing({});
            }
        }
        if (auto* controls = ProjectControls(); controls && controls->ProjectStopUnconfirmed())
        {
            // The OS handle was closed without a confirmed exit. Leave the last published
            // copy intact for that process, but detach it from all future document updates.
            m_playSnapshot.clear();
            m_lastPlayContents.clear();
            m_playPublishing = false;
            return;
        }
        std::filesystem::path file;
        std::string error;
        if (ResolvePathInsideProject(PathFromUtf8(m_playRoot), PathFromUtf8(m_playSnapshot), file, error))
        {
            std::error_code ec;
            std::filesystem::remove(file, ec);
            if (!ec)
            {
                std::filesystem::remove(file.parent_path() / "Reload.enabled", ec);
            }
            if (!ec)
            {
                std::filesystem::remove(file.parent_path() / "Reload.status", ec);
            }
            if (!ec)
            {
                std::filesystem::remove(file.parent_path() / "Pacing.enabled", ec);
            }
            if (!ec)
            {
                std::filesystem::remove(file.parent_path() / "Pacing.status", ec);
            }
            if (!ec)
            {
                std::filesystem::remove(file.parent_path() / "Scripts.status", ec);
            }
            if (!ec)
            {
                std::filesystem::remove(file.parent_path() / "Scripts.trusted", ec);
            }
            if (!ec)
            {
                std::filesystem::remove(file.parent_path(), ec); // Only our empty session directory.
            }
            if (ec)
            {
                Spark::SimpleConsole::GetInstance().LogWarning("Play snapshot cleanup: " + ec.message());
            }
        }
        m_playSnapshot.clear();
        m_playRoot.clear();
        m_lastPlayContents.clear();
        m_playSyncFailed = false;
    }

    void EditorUI::PlayProject()
    {
        auto* controls = ProjectControls();
        if (!controls || !m_projectManager || !m_projectManager->HasOpenProject())
        {
            SetPanelVisible("PlayControl", true);
            ShowNotification("Open a project for F5, or choose a module in Play Control.", "warning", 5.0f);
            return;
        }
        if (IsProjectPlaying())
        {
            ShowNotification("Game already running. Shift+F5 stops it.", "info", 3.0f);
            return;
        }
        if (NeedsPreviewCamera() && GetWorld()->GetEntityCount())
        {
            ShowNotification("The bundled Empty starter needs a camera named Preview Camera. "
                             "Open Scenes/RuntimePreview.sparkscene or add that camera.",
                             "warning", 7.f);
        }
        if (controls->ProjectStopUnconfirmed())
        {
            ShowNotification(controls->GetProjectStatus(), "error", 6.0f);
            return;
        }
        if (Spark::Editor::CommandHistory::GetInstance().IsTransientSessionActive())
        {
            ShowNotification("Stop the state preview before playing.", "warning", 4.0f);
            return;
        }

        ReleasePlayScene();
        try
        {
            namespace fs = std::filesystem;
            m_playRoot = ProjectManager::GetActiveProjectPath();
            const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
            fs::path session;
            std::string error;
            if (!ResolvePathInsideProject(PathFromUtf8(m_playRoot), fs::path(".spark") / "Play" / std::to_string(stamp),
                                          session, error))
            {
                throw std::runtime_error(error);
            }
            if (!fs::create_directories(session))
            {
                throw std::runtime_error("Play folder already exists. Retry F5.");
            }
            m_playSnapshot = PathToUtf8(session / "Current.sparkscene");
            if (!PublishPlayScene(error))
            {
                throw std::runtime_error(error);
            }
            m_playPublishing = true;
            controls->PlayProject(m_playSnapshot, m_projectManager->GetCurrentProject());
            const bool launched = controls->IsProjectRunning();
            ShowNotification(controls->GetProjectStatus(), launched ? "info" : "error", 5.0f);
            if (!launched)
            {
                SetPanelVisible("PlayControl", true);
                ReleasePlayScene();
            }
        }
        catch (const std::exception& ex)
        {
            ShowNotification(std::string("Cannot start game. ") + ex.what(), "error", 6.0f);
            if (!IsProjectPlaying())
            {
                ReleasePlayScene();
            }
        }
    }

    void EditorUI::StopProject()
    {
        // Never send a replacement document to a process still closing.
        m_playPublishing = false;
        if (auto* controls = ProjectControls(); controls && controls->IsProjectRunning())
        {
            controls->StopProject();
            ShowNotification(controls->GetProjectStatus(), controls->ProjectStopUnconfirmed() ? "error" : "info", 5.0f);
        }
        if (!IsProjectPlaying())
        {
            ReleasePlayScene();
        }
    }

    void EditorUI::UpdatePlayScene()
    {
        if (m_playSnapshot.empty())
        {
            return;
        }
        const auto now = std::chrono::steady_clock::now();
        if (now < m_nextPlaySync)
        {
            return;
        }
        m_nextPlaySync = now + std::chrono::milliseconds(250);
        if (!IsProjectPlaying())
        {
            ReleasePlayScene();
            return;
        }
        if (!m_playPublishing)
        {
            return;
        }
        if (m_playRoot != ProjectManager::GetActiveProjectPath())
        {
            StopProject();
            return;
        }
        if (Spark::Editor::CommandHistory::GetInstance().IsTransientSessionActive())
        {
            return;
        }
        std::string error;
        if (auto it = m_panels.find("ScriptEditor"); it != m_panels.end())
        {
            if (auto* scripts = dynamic_cast<ScriptEditorPanel*>(it->second.get()))
            {
                scripts->SyncPlayScripts(PathFromUtf8(m_playSnapshot).parent_path());
            }
        }
        if (auto it = m_panels.find("Profiler"); it != m_panels.end())
        {
            if (auto* profiler = dynamic_cast<PerformanceProfiler*>(it->second.get()))
            {
                profiler->SyncPlayPacing(PathFromUtf8(m_playSnapshot).parent_path());
            }
        }
        // Command changes wake the publisher. The slower fallback also picks
        // up direct panel edits that bypass history without copying idle worlds at 4 Hz.
        if (!m_playDirty && now < m_nextPlayHeartbeat)
        {
            return;
        }
        if (!m_playDirty && m_projectManager->GetCurrentProject().templateType == ProjectTemplate::Empty &&
            GetWorld() && !GetWorld()->GetEntityCount())
        {
            m_nextPlayHeartbeat = now + std::chrono::seconds(2);
            return;
        }
        m_playDirty = false;
        m_nextPlayHeartbeat = now + std::chrono::seconds(2);
        const bool failed = !PublishPlayScene(error);
        if (failed != m_playSyncFailed)
        {
            ShowNotification(failed ? "Play sync paused. " + error : "Play sync resumed.", failed ? "error" : "info",
                             5.0f);
        }
        m_playSyncFailed = failed;
    }

    void EditorUI::StopPlayModeForDocumentTransition()
    {
        StopProject();
        if (m_playModeManager.IsInPlayMode())
        {
            m_playModeManager.ExitPlayMode();
        }
    }

    void EditorUI::SwapWorld(std::unique_ptr<::World> newWorld)
    {
        StopPlayModeForDocumentTransition();

        // Clear the command history BEFORE the outgoing World is freed. Commands
        // may close over raw entities/components of the old World (e.g.
        // LambdaCommands), so a later Undo/Redo would re-execute against a freed
        // World -- use-after-free. Clearing first makes that impossible.
        Spark::Editor::CommandHistory::GetInstance().Clear();

        // Install the new document. The previous World is freed here, after the
        // history that could reference it has already been cleared.
        if (auto it = m_panels.find("UndoHistory"); it != m_panels.end())
        {
            if (auto* history = dynamic_cast<UndoHistoryPanel*>(it->second.get()))
            {
                history->SetDocument(nullptr);
            }
        }
        m_document.ReplaceWorld(std::move(newWorld));
        ResetRecoveryCaptureTracking();

        // SceneView/Hierarchy cache a raw ::World*; re-point them at the new
        // World (also clears the now-foreign selection) so nothing dangles.
        RewirePanelsToWorld();

        ::World* world = GetWorld();
        m_playModeManager.SetRegistry(world ? &world->GetRegistry() : nullptr,
                                      world ? static_cast<uint32_t>(world->GetEntityCount()) : 0u);
    }

    void EditorUI::SetTransformTool(TransformTool tool)
    {
        m_currentTool = tool;

        // The viewport gizmo is the consumer: without this push the toolbar,
        // hotkeys and command palette only changed a status-bar label.
        auto sceneViewIt = m_panels.find("SceneView");
        if (sceneViewIt == m_panels.end())
        {
            return;
        }
        auto* sceneView = dynamic_cast<SceneViewPanel*>(sceneViewIt->second.get());
        if (!sceneView)
        {
            return;
        }

        switch (tool)
        {
        case TransformTool::Move:
            sceneView->SetGizmoMode(SceneViewPanel::GizmoMode::Move);
            break;
        case TransformTool::Rotate:
            sceneView->SetGizmoMode(SceneViewPanel::GizmoMode::Rotate);
            break;
        case TransformTool::Scale:
            sceneView->SetGizmoMode(SceneViewPanel::GizmoMode::Scale);
            break;
        }
    }

    void EditorUI::RewirePanelsToWorld()
    {
        if (auto it = m_panels.find("BuildCook"); it != m_panels.end())
        {
            if (auto* build = dynamic_cast<BuildCookPanel*>(it->second.get()))
            {
                build->SetExportProvider(
                    [this](StandaloneExport::Request& request, std::string& error)
                    {
                        if (!m_projectManager || !m_projectManager->HasOpenProject() || m_currentScenePath.empty() ||
                            IsSceneModified())
                        {
                            error = "Open a project and save the scene before exporting.";
                            return false;
                        }
                        const auto dirty = UnsavedProjectAssets(DocumentTransitionAction::Exit);
                        if (!dirty.empty())
                        {
                            error = "Save changes before exporting in " + dirty + ".";
                            return false;
                        }
                        const auto module = m_panels.find("GameModuleSelector");
                        auto* selector = module == m_panels.end()
                                             ? nullptr
                                             : dynamic_cast<GameModuleSelectorPanel*>(module->second.get());
                        if (!selector)
                        {
                            error = "The Game Module Selector is unavailable.";
                            return false;
                        }
                        const auto& project = m_projectManager->GetCurrentProject();
                        if (!selector->SelectProjectModule(project, error) ||
                            !FindEngineExecutable(request.engine, error))
                        {
                            return false;
                        }
                        request.module = PathFromUtf8(selector->GetLaunchSelectionPath());
                        request.projectRoot = PathFromUtf8(project.path);
                        request.scene = PathFromUtf8(m_currentScenePath);
                        if (request.scene.is_relative())
                        {
                            request.scene = request.projectRoot / request.scene;
                        }
                        return true;
                    });
            }
        }
        if (auto it = m_panels.find("VisualScript"); it != m_panels.end())
        {
            if (auto* panel = dynamic_cast<VisualScriptPanel*>(it->second.get()))
            {
                panel->SetAttachHandler([this](const std::string& name, const std::string& path, std::string& error)
                                        { return AttachVisualScript(m_document, name, path, error); });
            }
        }
        if (auto it = m_panels.find("UndoHistory"); it != m_panels.end())
        {
            if (auto* history = dynamic_cast<UndoHistoryPanel*>(it->second.get()))
            {
                history->SetDocument(&m_document);
            }
        }
        auto& console = Spark::SimpleConsole::GetInstance();

        // SceneView caches a raw ::World* — re-point it at the current
        // document World (used both for the initial seed wiring in
        // SetGraphicsDevice() and for OpenScene(), which replaces that World).
        auto svIt = m_panels.find("SceneView");
        if (svIt != m_panels.end())
        {
            auto* sceneView = dynamic_cast<SceneViewPanel*>(svIt->second.get());
            if (sceneView)
            {
                sceneView->SetWorld(GetWorld());
            }
        }

        // Hierarchy caches a raw ::World* too.
        auto hierarchyIt = m_panels.find("Hierarchy");
        if (hierarchyIt != m_panels.end())
        {
            auto* hierarchy = dynamic_cast<HierarchyPanel*>(hierarchyIt->second.get());
            if (hierarchy)
            {
                hierarchy->SetWorld(GetWorld());
                // Selection is a document concern, not a graphics-device
                // concern. This also keeps hierarchy actions functional in
                // headless/Linux/device-initialization-failure modes.
                hierarchy->SetSelectionSink(this);
            }
        }

        // Inspector reads the current World and selection through EditorUI.
        // Keep this document wiring platform-neutral: it does not depend on a
        // graphics device and must also work in the Linux/OpenGL editor.
        auto inspectorIt = m_panels.find("Inspector");
        if (inspectorIt != m_panels.end())
        {
            if (auto* inspector = dynamic_cast<InspectorPanel*>(inspectorIt->second.get()))
            {
                inspector->ResetForWorldChange();
                inspector->SetEditorUI(this);
            }
        }

        auto gameViewIt = m_panels.find("GameView");
        if (gameViewIt != m_panels.end())
        {
            if (auto* gameView = dynamic_cast<GameViewPanel*>(gameViewIt->second.get()))
            {
                gameView->SetWorld(GetWorld());
            }
        }

        if (auto it = m_panels.find("CinematicSequencer"); it != m_panels.end() && gameViewIt != m_panels.end())
        {
            auto sequencer = std::dynamic_pointer_cast<CinematicSequencerPanel>(it->second);
            auto game = std::dynamic_pointer_cast<GameViewPanel>(gameViewIt->second);
            if (sequencer && game)
            {
                sequencer->Stop();
                sequencer->SetProjectRoot(PathFromUtf8(ProjectManager::GetActiveProjectPath()));
                std::weak_ptr<GameViewPanel> view = game;
                std::weak_ptr<CinematicSequencerPanel> source = sequencer;
                sequencer->SetCameraCallbacks(
                    [view]() -> std::optional<CinematicCameraPose>
                    {
                        if (auto target = view.lock())
                        {
                            return target->CaptureCamera();
                        }
                        return std::nullopt;
                    },
                    [view](std::optional<CinematicCameraPose> pose)
                    {
                        if (auto target = view.lock())
                        {
                            target->PreviewCamera(pose);
                        }
                    });
                game->SetTimelineSource(
                    [source]() -> std::optional<CinematicTimeline>
                    {
                        if (auto panel = source.lock())
                        {
                            return panel->GetTimeline();
                        }
                        return std::nullopt;
                    });
            }
        }

        // SceneStatistics counts the live document instead of sample data.
        auto sceneStatsIt = m_panels.find("SceneStats");
        if (sceneStatsIt != m_panels.end())
        {
            if (auto* sceneStats = dynamic_cast<SceneStatisticsPanel*>(sceneStatsIt->second.get()))
            {
                sceneStats->SetWorld(GetWorld());
            }
        }

        // Search enumerates the live document and the project's real asset tree,
        // and hands a hit back to the editor's selection.
        auto searchIt = m_panels.find("Search");
        if (searchIt != m_panels.end())
        {
            if (auto* search = dynamic_cast<SearchPanel*>(searchIt->second.get()))
            {
                search->SetWorld(GetWorld());
                search->SetSelectionHandler([this](uint32_t id) { SetSelectedEntity(static_cast<::EntityID>(id)); });
                const std::string projectPath = ProjectManager::GetActiveProjectPath();
                if (!projectPath.empty())
                {
                    search->SetAssetRoot(projectPath + "/Assets");
                }
            }
        }

        // ObjectPlacement creates entities in the live document rather than
        // reporting a placement it never made.
        auto placementIt = m_panels.find("ObjectPlacement");
        if (placementIt != m_panels.end())
        {
            if (auto* placement = dynamic_cast<ObjectPlacementPanel*>(placementIt->second.get()))
            {
                placement->SetEntityCreator([this](const std::string& name) { return CreateDocumentEntity(name); });
            }
        }

        // Inspector reads EditorUI::GetWorld()/GetSelectedEntity() live each
        // frame — no re-wire needed.

        // The previously-selected entity belongs to the old World; clear both
        // the World selection and the legacy SelectionManager singleton so
        // Inspector never falls through to a stale empty legacy SceneObject ID.
        m_document.ClearSelection();
        SelectionManager::GetInstance().ResetForSceneChange();

        console.LogSuccess("Panels rewired to current World");
    }

    void EditorUI::SelectPrimaryWorldEntity()
    {
        ::World* world = GetWorld();
        if (!world)
        {
            return;
        }
        entt::registry& registry = world->GetRegistry();
        ::EntityID fallbackFirst = entt::null;
        ::EntityID firstHeroMesh = entt::null;

        for (auto&& [entity] : registry.storage<entt::entity>().each())
        {
            if (fallbackFirst == entt::null)
            {
                fallbackFirst = entity;
            }
            const ::NameComponent* nc = world->GetComponent<::NameComponent>(entity);
            const std::string name = nc ? nc->name : std::string{};
            if (name == "Soldier")
            {
                SetSelectedEntity(entity);
                return;
            }
            if (firstHeroMesh == entt::null && world->GetComponent<::MeshRenderer>(entity) != nullptr &&
                name.find("Ground") == std::string::npos && name.find("Platform") == std::string::npos &&
                name.find("Floor") == std::string::npos)
            {
                firstHeroMesh = entity;
            }
        }

        if (firstHeroMesh != entt::null)
        {
            SetSelectedEntity(firstHeroMesh);
        }
        else if (fallbackFirst != entt::null)
        {
            SetSelectedEntity(fallbackFirst);
        }
    }

    bool EditorUI::SaveCurrentScene(const std::string& path)
    {
        if (path.empty())
        {
            return false;
        }

        if (!GetWorld())
        {
            return false;
        }

        if (Spark::Editor::CommandHistory::GetInstance().IsTransientSessionActive())
        {
            Spark::SimpleConsole::GetInstance().LogWarning("Stop the transient state preview before saving the scene.");
            return false;
        }

        try
        {
            const bool insideOpenProject = m_projectManager && m_projectManager->HasOpenProject();
            std::string resolvedPath = path;
            if (insideOpenProject)
            {
                std::filesystem::path containedPath;
                std::string pathError;
                if (!ResolvePathInsideProject(PathFromUtf8(ProjectManager::GetActiveProjectPath()), PathFromUtf8(path),
                                              containedPath, pathError))
                {
                    Spark::SimpleConsole::GetInstance().LogError("Refusing to save scene outside the open project: " +
                                                                 pathError);
                    return false;
                }
                resolvedPath = PathToUtf8(containedPath);
            }

            // Containment is established above before any directory creation
            // or file write. weakly_canonical resolves existing symlinks and
            // junctions, so a lexical path cannot redirect a project save.
            const std::filesystem::path targetFsPath = PathFromUtf8(resolvedPath);
            std::error_code targetEc;
            if (std::filesystem::exists(targetFsPath, targetEc) &&
                (std::filesystem::is_directory(targetFsPath, targetEc) ||
                 !std::filesystem::is_regular_file(targetFsPath, targetEc)))
            {
                Spark::SimpleConsole::GetInstance().LogError(
                    "Refusing to save scene: target path is a directory or non-regular file: " + resolvedPath);
                return false;
            }

            auto parentPath = targetFsPath.parent_path();
            if (!parentPath.empty())
            {
                std::filesystem::create_directories(parentPath);
            }

            // Full-fidelity save via the reflection-driven scene serializer
            // (replaces the old lossy names-only JSON writer). The live ECS
            // World is the single source of truth for scene content.
            std::string saveError;
            if (!Spark::SaveWorld(*GetWorld(), resolvedPath, &saveError))
            {
                auto& console = Spark::SimpleConsole::GetInstance();
                console.LogError("Failed to save scene (Spark::SaveWorld): " + saveError);
                return false;
            }

            // The document is on disk either way, so it is no longer dirty. Reporting failure here
            // would leave the document permanently modified and make callers such as the menu bar
            // and --save-scene claim a save failed for a file that exists.
            m_sceneModified = false;
            Spark::Editor::CommandHistory::GetInstance().MarkSaved();

            if (insideOpenProject)
            {
                if (auto it = m_panels.find("BuildCook"); it != m_panels.end())
                {
                    if (auto* build = dynamic_cast<BuildCookPanel*>(it->second.get()))
                    {
                        build->ResetScriptConsent();
                    }
                }
                m_currentScenePath = resolvedPath;

                if (m_projectManager && m_projectManager->HasOpenProject() &&
                    !m_projectManager->RecordOpenedScene(resolvedPath))
                {
                    Spark::SimpleConsole::GetInstance().LogWarning(
                        "Scene saved, but project last-opened-scene metadata was not updated: " + resolvedPath);
                }

                // A project-owned scene has reached durable storage and the
                // document is marked clean above, so only its matching valid
                // recovery record may now be removed. A pending recovery offer
                // is intentionally preserved until Restore or Discard.
                ClearMatchingRecoveryAfterSuccessfulSave();
            }
            auto& console = Spark::SimpleConsole::GetInstance();
            console.LogSuccess("Scene saved to: " + resolvedPath);
            RememberRecentScene(resolvedPath);

            // Notify plugins of the scene save
            if (m_pluginManager)
            {
                m_pluginManager->NotifySceneSave(resolvedPath);
            }

            return true;
        }
        catch (const std::exception& e)
        {
            auto& console = Spark::SimpleConsole::GetInstance();
            console.LogError("Failed to save scene: " + std::string(e.what()));
            return false;
        }
    }

    bool EditorUI::OpenScene(const std::string& path)
    {
        auto& console = Spark::SimpleConsole::GetInstance();

        if (path.empty())
        {
            return false;
        }

        // Load into a fresh World first so a failed/partial load never
        // corrupts the World currently being edited.
        auto fresh = std::make_unique<::World>();
        std::string loadedPath = path;
        std::string loadError;
        const bool loaded = m_projectManager && m_projectManager->HasOpenProject()
                                ? m_projectManager->LoadProjectScene(path, *fresh, loadedPath, &loadError)
                                : Spark::LoadWorld(*fresh, path, &loadError);
        if (!loaded)
        {
            console.LogError("Failed to open scene: " + (loadError.empty() ? path : loadError));
            return false;
        }

        // SwapWorld clears the undo/redo history, installs the new World, and
        // rewires the caching panels in one step -- so no stale command can
        // reference the freed old World (use-after-free).
        SwapWorld(std::move(fresh));
        SelectPrimaryWorldEntity();

        m_currentScenePath = loadedPath;
        m_currentSceneName = PathToUtf8(PathFromUtf8(loadedPath).stem());
        m_sceneModified = false;
        Spark::Editor::CommandHistory::GetInstance().MarkSaved();

        if (m_projectManager && m_projectManager->HasOpenProject() && !m_projectManager->RecordOpenedScene(loadedPath))
        {
            console.LogWarning("Scene opened, but project last-opened-scene metadata was not updated: " + loadedPath);
        }

        console.LogSuccess("Scene opened from: " + loadedPath);
        RememberRecentScene(loadedPath);

        if (m_pluginManager)
        {
            m_pluginManager->NotifySceneLoad(loadedPath);
        }

        return true;
    }

#ifdef _WIN32
    void EditorUI::SetGraphicsDevice(ID3D11Device* device, ID3D11DeviceContext* context)
    {
        auto& console = Spark::SimpleConsole::GetInstance();

        // Attach a GraphicsEngine to the editor's own device (no swapchain —
        // the editor drives its own render targets). This lets SceneViewPanel
        // (and any future panel) render a Spark::World via the shared
        // Spark::RenderWorldBasic() basic-shader path.
        m_graphics = std::make_unique<GraphicsEngine>();
        if (FAILED(m_graphics->InitializeFromDevice(device, context)))
        {
            console.LogError(
                "EditorUI: GraphicsEngine::InitializeFromDevice failed — Scene View will not render geometry");
            m_graphics.reset();
        }
        else
        {
            console.LogSuccess("EditorUI: GraphicsEngine attached to editor device");
        }

        // Create the single live ECS World (the document being edited) and seed
        // it with the demo entity, moved here from SceneViewPanel (Unit C1).
        // This is the shared World that Hierarchy/Inspector/Save (C2/C3/C4)
        // will operate on.
        if (!GetWorld())
        {
            // Build the studio architectural courtyard showcase on a local World,
            // then install it via SwapWorld so initial startup shares the exact
            // history-clear + panel-rewire path as OpenScene().
            auto fresh = std::make_unique<::World>();

            const ::EntityID sunEntity = fresh->CreateEntity("Directional Light");
            auto& sunTransform = fresh->AddComponent<::Transform>(sunEntity);
            sunTransform.position = {4.0f, 8.5f, -4.5f};
            sunTransform.rotation = {48.0f, -34.0f, 0.0f};
            fresh->AddComponent<::LightComponent>(sunEntity).type = ::LightComponent::Type::Directional;

            const ::EntityID camEntity = fresh->CreateEntity("Main Camera");
            auto& camTransform = fresh->AddComponent<::Transform>(camEntity);
            camTransform.position = {-3.8f, 2.4f, -5.2f};
            camTransform.rotation = {16.0f, 32.0f, 0.0f};
            fresh->AddComponent<::Camera>(camEntity).isMainCamera = true;

            struct StudioPrimitiveSeed
            {
                const char* name;
                const char* meshPath;
                DirectX::XMFLOAT3 position;
                DirectX::XMFLOAT3 scale;
            };
            static constexpr std::array<StudioPrimitiveSeed, 4> kStudioPrimitives = {{
                {"Courtyard Platform", "__spark_primitive_Cube.obj", {0.0f, -0.06f, 0.0f}, {8.0f, 0.12f, 8.0f}},
                {"Soldier", "__spark_primitive_Cube.obj", {0.0f, 0.65f, 0.0f}, {1.10f, 1.30f, 1.10f}},
                {"Calibration Sphere", "__spark_primitive_Sphere.obj", {-2.15f, 0.55f, 0.65f}, {1.10f, 1.10f, 1.10f}},
                {"Architectural Pillar",
                 "__spark_primitive_Cylinder.obj",
                 {2.15f, 1.00f, 0.85f},
                 {0.72f, 2.00f, 0.72f}},
            }};

            ::EntityID heroEntity = entt::null;
            for (const StudioPrimitiveSeed& seed : kStudioPrimitives)
            {
                const ::EntityID entity = fresh->CreateEntity(seed.name);
                auto& transform = fresh->AddComponent<::Transform>(entity);
                transform.position = seed.position;
                transform.scale = seed.scale;
                fresh->AddComponent<::MeshRenderer>(entity).meshPath = seed.meshPath;
                if (std::string_view(seed.name) == "Soldier")
                {
                    heroEntity = entity;
                }
            }

            SwapWorld(std::move(fresh));
            if (heroEntity != entt::null)
            {
                SetSelectedEntity(heroEntity);
            }

            m_currentScenePath.clear();
            m_currentSceneName = "Untitled";
            m_sceneModified = false;
            Spark::Editor::CommandHistory::GetInstance().MarkSaved();
        }

        auto it = m_panels.find("SceneView");
        if (it != m_panels.end())
        {
            auto* sceneView = dynamic_cast<SceneViewPanel*>(it->second.get());
            if (sceneView)
            {
                sceneView->SetDevice(device, context);
                sceneView->SetGraphics(m_graphics.get());
                sceneView->SetSelectionSink(
                    this); // W9: viewport gizmo/duplicate/align/focus read the document selection
                console.LogSuccess("Graphics device passed to Scene View panel");
            }
        }

        auto gameViewIt = m_panels.find("GameView");
        if (gameViewIt != m_panels.end())
        {
            if (auto* gameView = dynamic_cast<GameViewPanel*>(gameViewIt->second.get()))
            {
                gameView->SetDevice(device, context);
                gameView->SetGraphics(m_graphics.get());
                gameView->SetWorld(GetWorld());
                console.LogSuccess("Graphics device passed to Game View panel");
            }
        }

        auto profilerIt = m_panels.find("Profiler");
        if (profilerIt != m_panels.end())
        {
            if (auto* profiler = dynamic_cast<PerformanceProfiler*>(profilerIt->second.get()))
                profiler->SetDevice(device, context);
        }

        // Wire the Basic Materials panel to the editor's GraphicsEngine
        // (texture thumbnails + save-time basic-material cache invalidation).
        auto bmIt = m_panels.find("BasicMaterialEditor");
        if (bmIt != m_panels.end())
        {
            if (auto* basicMat = dynamic_cast<BasicMaterialEditorPanel*>(bmIt->second.get()))
                basicMat->SetGraphics(m_graphics.get());
        }

        auto assetBrowserIt = m_panels.find("AssetBrowser");
        if (assetBrowserIt != m_panels.end())
        {
            if (auto* assetBrowser = dynamic_cast<AssetBrowserPanel*>(assetBrowserIt->second.get()))
                assetBrowser->SetGraphics(m_graphics.get());
        }

        // Wire document-backed panels while preserving the primary selected entity.
        const ::EntityID preservedSelection = GetSelectedEntity();
        RewirePanelsToWorld();
        if (preservedSelection != entt::null && GetWorld() && GetWorld()->GetRegistry().valid(preservedSelection))
        {
            SetSelectedEntity(preservedSelection);
        }
    }
#endif
    void EditorUI::HandleKeyboardShortcuts()
    {
        ImGuiIO& io = ImGui::GetIO();

        // Don't process shortcuts if command palette is open (it handles its own input)
        if (m_commandPalette && m_commandPalette->IsOpen())
        {
            return;
        }

        // One owner for history shortcuts across all panels. Do not replay held keys or
        // interrupt a rename, drag or confirmation dialog with a document mutation.
        if (ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup))
        {
            return;
        }
        if (io.KeyCtrl && !io.KeyAlt && !io.KeySuper && !io.WantTextInput && !ImGui::IsAnyItemActive())
        {
            auto& history = Spark::Editor::CommandHistory::GetInstance();
            const bool pressedZ = ImGui::IsKeyPressed(ImGuiKey_Z, false);
            const bool pressedY = ImGui::IsKeyPressed(ImGuiKey_Y, false);
            if (pressedZ && !io.KeyShift && history.CanUndo())
            {
                const auto description = history.GetUndoDescription();
                if (history.Undo())
                {
                    ShowNotification("Undo: " + description, "info", 1.5f);
                }
            }
            else if (((pressedY && !io.KeyShift) || (pressedZ && io.KeyShift)) && history.CanRedo())
            {
                const auto description = history.GetRedoDescription();
                if (history.Redo())
                {
                    ShowNotification("Redo: " + description, "info", 1.5f);
                }
            }
        }

        // Ctrl+P: Command Palette
        if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_P))
        {
            if (m_commandPalette)
            {
                m_commandPalette->Toggle();
            }
        }

        // Ctrl+F: Search Panel
        if (io.KeyCtrl && !m_appearanceWindow.OwnsSearch() && ImGui::IsKeyPressed(ImGuiKey_F))
        {
            SetPanelVisible("Search", true);
        }

        // Ctrl+= / Ctrl+- / Ctrl+0: UI scale up, down, back to 100 % (keypad +/- too).
        if (io.KeyCtrl && !io.WantTextInput)
        {
            if (ImGui::IsKeyPressed(ImGuiKey_Equal, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadAdd, false))
            {
                StepUiScale(1);
            }
            else if (ImGui::IsKeyPressed(ImGuiKey_Minus, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadSubtract, false))
            {
                StepUiScale(-1);
            }
            else if (ImGui::IsKeyPressed(ImGuiKey_0, false) || ImGui::IsKeyPressed(ImGuiKey_Keypad0, false))
            {
                StepUiScale(0);
            }
        }
    }

} // namespace SparkEditor
