/**
 * @file EditorCommandRegistry.cpp
 * @brief Command palette registration for the SparkEditor UI.
 *
 * Contains the EditorUI command-registration methods that populate the
 * CommandPalette with panel toggles, edit operations, scene commands,
 * and tool shortcuts. Split from EditorUI.cpp for maintainability —
 * these methods are data-driven registration and have no rendering
 * responsibilities.
 *
 * Follows the same sibling-file pattern as EditorMenuBar.cpp.
 */
#include "EditorUI.h"

#include "../Panels/SceneViewPanel.h"
#include "../Search/CommandPalette.h"
#include "../UndoRedo/UndoRedoManager.h"
#include "../Prefabs/PrefabManager.h"

#include <string>
#include <string_view>

namespace SparkEditor
{

    void EditorUI::InitializeCommandPalette()
    {
        if (!m_commandPalette)
        {
            return;
        }

        RegisterPanelToggleCommands();
        RegisterEditCommands();
        RegisterSceneCommands();
        RegisterToolCommands();
    }

    void EditorUI::RegisterPanelToggleCommands()
    {
        auto RegisterPanelToggle = [this](const std::string& panelKey, const std::string& displayName)
        {
            // Init-captures hold non-const strings, so moving the callback into std::function cannot throw.
            m_commandPalette->RegisterAction("Toggle " + displayName, "Panel",
                                             [this, key = panelKey]() { SetPanelVisible(key, !IsPanelVisible(key)); });
        };

        // Core panels
        RegisterPanelToggle("SceneView", "Scene View");
        RegisterPanelToggle("Console", "Console");
        RegisterPanelToggle("Hierarchy", "Hierarchy");
        RegisterPanelToggle("Inspector", "Inspector");
        RegisterPanelToggle("AssetBrowser", "Asset Browser");
        RegisterPanelToggle("GameView", "Game View");
        RegisterPanelToggle("Profiler", "Profiler");

        // FPS / gameplay panels
        RegisterPanelToggle("WeaponEditor", "Weapon Editor");
        RegisterPanelToggle("FPSTools", "FPS Tools");

        // 2D panels
        RegisterPanelToggle("SpriteEditor", "Sprite Editor");
        RegisterPanelToggle("TilemapEditor", "Tilemap Editor");
        RegisterPanelToggle("SpriteAnimEditor", "Sprite Animation Editor");
        RegisterPanelToggle("Physics2D", "Physics 2D");
        RegisterPanelToggle("Physics3D", "Physics 3D");

        // Editor utility panels
        RegisterPanelToggle("UndoHistory", "Undo History");
        RegisterPanelToggle("SceneStats", "Scene Statistics");
        RegisterPanelToggle("PrefabEditor", "Prefab Editor");
        RegisterPanelToggle("Search", "Search");

        // Domain-specific panels
        RegisterPanelToggle("DialogueEditor", "Dialogue Editor");
        RegisterPanelToggle("AIEditor", "AI Editor");
        RegisterPanelToggle("SplineEditor", "Spline Editor");
        RegisterPanelToggle("ParticleEditor", "Particle Editor");
        RegisterPanelToggle("EventMonitor", "Event Monitor");
        RegisterPanelToggle("SaveSystem", "Save System");
        RegisterPanelToggle("Localization", "Localization");
        RegisterPanelToggle("WeatherFog", "Weather & Fog");
        RegisterPanelToggle("CinematicSequencer", "Cinematic Sequencer");
        RegisterPanelToggle("ProjectSettings", "Project Settings");
    }

    void EditorUI::RegisterEditCommands()
    {
        // Undo / redo — route through the process-wide CommandHistory, the
        // same history every edit surface executes into and the one
        // SwapWorld() clears on scene replacement.
        m_commandPalette->RegisterAction(
            "Undo", "Command",
            []()
            {
                auto& history = Spark::Editor::CommandHistory::GetInstance();
                if (history.CanUndo())
                {
                    history.Undo();
                }
            },
            "Ctrl+Z");

        m_commandPalette->RegisterAction(
            "Redo", "Command",
            []()
            {
                auto& history = Spark::Editor::CommandHistory::GetInstance();
                if (history.CanRedo())
                {
                    history.Redo();
                }
            },
            "Ctrl+Y");

        // Layout commands
        m_commandPalette->RegisterAction("Reset Layout", "Layout", [this]() { ResetToDefaultLayout(); });
        m_commandPalette->RegisterAction("Save Layout", "Layout", [this]() { SaveLayout("Quick Save"); });
        m_commandPalette->RegisterAction("Save Layout As...", "Layout", [this]() { m_saveLayoutAsRequested = true; });

        // Prefab commands
        m_commandPalette->RegisterAction("Create Empty Prefab", "Command",
                                         [this]()
                                         {
                                             if (m_prefabManager)
                                             {
                                                 m_prefabManager->CreateEmptyPrefab("New Prefab");
                                                 SetPanelVisible("PrefabEditor", true);
                                                 ShowNotification("Created new prefab", "success");
                                             }
                                         });
    }

    void EditorUI::RegisterSceneCommands()
    {
        m_commandPalette->RegisterAction("New Scene", "Scene", [this]() { NewScene(); });

        m_commandPalette->RegisterAction("Save Scene", "Scene", [this]() { SaveScene(); });

        // F5 opens real-play controls. The old editor state machine only
        // advances preview counters, so it must not be advertised as gameplay.
        m_commandPalette->RegisterAction(
            "Open Play Control", "Command",
            [this]()
            {
                SetPanelVisible("PlayControl", true);
                ShowNotification("Play Control opened — select a module, then Launch Game", "info", 3.0f);
            },
            "F5");

        m_commandPalette->RegisterAction(
            "Open Play Control to stop games", "Command",
            [this]()
            {
                SetPanelVisible("PlayControl", true);
                ShowNotification("Play Control opened — use STOP ALL to stop game processes", "info", 3.0f);
            },
            "Shift+F5");
    }

    void EditorUI::RegisterToolCommands()
    {
        // Appearance commands edit the same preferences as View > Appearance, so a choice made here persists.
        for (const std::string_view family : EditorAppearanceWindow::kPaletteFamilies)
        {
            // Not const: a const capture turns the closure's move into a throwing copy.
            std::string palette(family);
            m_commandPalette->RegisterAction("Theme: " + palette, "Command",
                                             [this, palette]()
                                             {
                                                 m_preferences.palette = palette;
                                                 CommitPreferenceChange();
                                             });
        }
        struct AppearanceCommand
        {
            const char* label;
            const char* value;
        };
        static constexpr AppearanceCommand kAppearanceCommands[] = {{"Appearance: Dark", "dark"},
                                                                    {"Appearance: Light", "light"},
                                                                    {"Appearance: High Contrast", "hc"},
                                                                    {"Appearance: Match System", "system"}};
        for (const AppearanceCommand& command : kAppearanceCommands)
        {
            std::string value = command.value; // non-const for the same reason as the palette loop
            m_commandPalette->RegisterAction(command.label, "Command",
                                             [this, value]()
                                             {
                                                 m_preferences.appearance = value;
                                                 CommitPreferenceChange();
                                             });
        }
        m_commandPalette->RegisterAction("Appearance...", "Command", [this]() { OpenAppearanceWindow(); });
        m_commandPalette->RegisterAction("UI Scale: Increase", "Command", [this]() { StepUiScale(1); }, "Ctrl+=");
        m_commandPalette->RegisterAction("UI Scale: Decrease", "Command", [this]() { StepUiScale(-1); }, "Ctrl+-");
        m_commandPalette->RegisterAction("UI Scale: Reset to 100%", "Command", [this]() { StepUiScale(0); }, "Ctrl+0");
        m_commandPalette->RegisterAction("Toggle Status Bar", "Command",
                                         [this]()
                                         {
                                             m_preferences.showStatusBar = !m_preferences.showStatusBar;
                                             SavePreferences();
                                         });
        m_commandPalette->RegisterAction("Show Notifications", "Command", [this]() { OpenNotificationHistory(); });
        m_commandPalette->RegisterAction("Show Start Page", "Command", [this]() { OpenStartPage(); });

        // Transform tool commands
        m_commandPalette->RegisterAction(
            "Tool: Move", "Command", [this]() { SetTransformTool(TransformTool::Move); }, "W");
        m_commandPalette->RegisterAction(
            "Tool: Rotate", "Command", [this]() { SetTransformTool(TransformTool::Rotate); }, "E");
        m_commandPalette->RegisterAction(
            "Tool: Scale", "Command", [this]() { SetTransformTool(TransformTool::Scale); }, "R");

        m_commandPalette->RegisterAction("Toggle Snap", "Command",
                                         [this]()
                                         {
                                             const auto it = m_panels.find("SceneView");
                                             if (it != m_panels.end())
                                             {
                                                 if (auto* scene = dynamic_cast<SceneViewPanel*>(it->second.get()))
                                                 {
                                                     scene->ToggleSnap();
                                                 }
                                             }
                                         });
    }

} // namespace SparkEditor
