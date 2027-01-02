"""Guard the editor's user-visible distinction between preview and gameplay."""

from pathlib import Path
import re
import unittest


ROOT = Path(__file__).resolve().parents[2]


def source(path: str) -> str:
    return (ROOT / path).read_text(encoding="utf-8")


def has_copy(test: unittest.TestCase, path: str, text: str) -> None:
    test.assertTrue(text in source(path), f"missing user-facing copy in {path}: {text}")


def project_toggle_pattern(condition: str) -> str:
    return (r"\bif\s*\(\s*" + re.escape(condition) + r"\s*\)\s*\{\s*StopProject\(\);\s*\}"
            r"\s*else\s*\{\s*PlayProject\(\);\s*\}")


class EditorPlayTruthTests(unittest.TestCase):
    def test_project_toggle_rejects_changed_control_flow(self) -> None:
        for condition in ("io.KeyShift", "playing"):
            pattern = project_toggle_pattern(condition)
            for branches in (
                "{ PlayProject(); } else { StopProject(); }",
                "{ if (ready) StopProject(); } else { PlayProject(); }",
                "{ StopProject(); } else { PlayProject(); StopProject(); }",
            ):
                with self.subTest(condition=condition, branches=branches):
                    self.assertNotRegex(f"if ({condition}) {branches}", pattern)

    def test_play_toolbar_discloses_preview_and_non_gameplay_counters(self) -> None:
        path = "SparkEditor/Source/Panels/PlayModeToolbarPanel.cpp"
        has_copy(self, path, "State preview only: no gameplay systems tick here.")
        has_copy(self, path, "Play Control > Launch Game")
        has_copy(self, path, "Preview state frames")
        has_copy(self, path, "Preview state rate")

    def test_global_play_entries_run_the_project_and_keep_manual_options(self) -> None:
        registry = source("SparkEditor/Source/Core/EditorCommandRegistry.cpp")
        for label, action, shortcut in (
            ("Play Project", "PlayProject()", "F5"),
            ("Stop Project", "StopProject()", "Shift+F5"),
            ("Open Play Control", 'SetPanelVisible("PlayControl", true)', "F6"),
        ):
            self.assertIn(f'"{label}", "Command", [this]() {{ {action}; }}, "{shortcut}"',
                          " ".join(registry.split()))
        ui = source("SparkEditor/Source/Core/EditorUI.cpp")
        shortcuts = ui.split("if (ImGui::IsKeyPressed(ImGuiKey_F5, false)", 1)[1]
        f5, rest = shortcuts.split("if (ImGui::IsKeyPressed(ImGuiKey_F6)", 1)
        self.assertIn("!io.WantTextInput", f5)
        self.assertRegex(f5, project_toggle_pattern("io.KeyShift"))
        self.assertNotIn("TogglePlayMode", f5)
        f6 = rest.split("}", 1)[0]
        self.assertIn('SetPanelVisible("PlayControl", true)', f6)
        self.assertNotIn("TogglePlayMode", f6)
        play = ui.split("void EditorUI::PlayProject()", 1)[1].split("void EditorUI::StopProject()", 1)[0]
        self.assertIn("Stop the state preview before playing.", play)
        self.assertIn("controls->PlayProject(m_playSnapshot,", play)
        self.assertNotIn("TogglePlayMode", play)

    def test_real_game_launcher_remains_separate(self) -> None:
        path = "SparkEditor/Source/Panels/PlayControlPanel.cpp"
        has_copy(self, path, "In-editor play is not offered")
        has_copy(self, path, "Shift+F5 leaves manual games and servers running.")
        has_copy(self, path, 'ImGui::Button("Launch Game")')
        has_copy(self, "SparkEditor/Source/Panels/PlayControlLaunch.cpp", "PlayControlPanel::LaunchGame()")
        has_copy(self, "SparkEditor/Source/Utils/EditorProcessLaunch.cpp", 'L" -game "')
        project = source("SparkEditor/Source/Panels/PlayControlProject.cpp")
        self.assertIn('L" -playScene "', project)
        self.assertIn("LaunchOwnedEditorProcess(engine, command, root)", project)
        stop = project.split("void PlayControlPanel::StopProject()", 1)[1]
        self.assertIn("m_projectProcess.Stop()", stop)
        self.assertNotIn("StopAll(", stop)

    def test_game_view_calls_out_the_preview(self) -> None:
        path = "SparkEditor/Source/Panels/GameViewPanel.cpp"
        has_copy(self, path, "State preview only (no gameplay)")
        has_copy(self, path, "Click for simulated HUD input")

    def test_toolbar_plays_and_stops_the_project_without_starting_preview(self) -> None:
        for path in (
            "SparkEditor/Source/Core/EditorUI.h",
            "SparkEditor/Source/Core/EditorUI.cpp",
            "SparkEditor/Source/Core/EditorMenuBar.cpp",
            "SparkEditor/Source/Core/EditorCommandRegistry.cpp",
        ):
            self.assertIsNone(re.search(r"\bm_playMode\b", source(path)), f"duplicated play state remains in {path}")
        menu = source("SparkEditor/Source/Core/EditorMenuBar.cpp")
        toolbar = menu.split("void EditorUI::RenderToolbarPlayControls", 1)[1].split(
            "void EditorUI::RenderToolbarSnapControls", 1)[0]
        self.assertIn('ICON_FA_STOP "##StopProject"', toolbar)
        self.assertIn('ICON_FA_PLAY "##PlayProject"', toolbar)
        self.assertRegex(toolbar, project_toggle_pattern("playing"))
        self.assertIn("Play current scene in SparkEngine (F5)", toolbar)
        options = toolbar.split('ImGui::Button("Options (F6)##OpenPlayControlLabel")', 1)[1]
        self.assertIn('SetPanelVisible("PlayControl", true)', options)
        self.assertIn('StatusChip(Ui::Status::Warning, "Preview"', toolbar)
        self.assertNotIn("TogglePlayMode", toolbar)

    def test_debug_panels_do_not_promise_state_preview_runtime_data(self) -> None:
        for panel, truth in (
            ("AIDebugPanel.cpp", "State preview does not tick AI"),
            ("AIEditorPanel.cpp", "State preview does not tick AI"),
            ("AudioMixerPanel.cpp", "State preview does not run game audio"),
            ("CoroutineDebugPanel.cpp", "State preview does not run game coroutines"),
            ("ScriptEditorPanel.cpp", "State preview does not execute game scripts"),
            ("StreamingPanel.cpp", "State preview does not stream game areas"),
            ("VRConfigPanel.cpp", "State preview does not update VR tracking"),
        ):
            has_copy(self, f"SparkEditor/Source/Panels/{panel}", truth)


class EditorDocumentWiringTests(unittest.TestCase):
    def test_hierarchy_and_inspector_wiring_is_platform_neutral(self) -> None:
        ui = source("SparkEditor/Source/Core/EditorUI.cpp")
        rewire = ui.split("void EditorUI::RewirePanelsToWorld()", 1)[1].split(
            "bool EditorUI::SaveCurrentScene", 1)[0]

        self.assertIn('m_panels.find("Hierarchy")', rewire)
        self.assertIn("hierarchy->SetSelectionSink(this)", rewire)
        self.assertIn('m_panels.find("Inspector")', rewire)
        self.assertIn("inspector->SetEditorUI(this)", rewire)

        windows_graphics = ui.split("void EditorUI::SetGraphicsDevice", 1)[1].split(
            "void EditorUI::HandleKeyboardShortcuts", 1)[0]
        self.assertNotIn("SetEditorUI", windows_graphics)


if __name__ == "__main__":
    unittest.main()
