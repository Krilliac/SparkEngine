/**
 * @file EditorPanelHelp.h
 * @brief Context help for the last focused SparkEditor panel.
 */
#pragma once

#include "SparkUI/Runtime.h"
#include "SparkUI/Widgets.h"

#include <imgui.h>
#include <string>
#include <string_view>

namespace SparkEditor
{
    namespace PanelHelp
    {
        // Use EditorPanelFactory keys for both lookup and navigation. ImGui window IDs differ.
        struct Topic
        {
            std::string_view key;
            const char* title;
            const char* example;
            const char* tip;
            const char* action;
            const char* nextPanel;
        };

        inline constexpr Topic topics[] = {
            {"Hierarchy", "Hierarchy", "In Platformer Kit, type Coin in Filter by name and select Coin 1.",
             "Clear the filter to see the rest of the scene. The Inspector keeps your selection.", "Open Inspector",
             "Inspector"},
            {"Inspector", "Inspector",
             "Select a prop, expand Transform and increase Position X by 0.5. Press Enter to apply the edit.",
             "Press F5 to try the change before saving. Back in the editor, Shift+F5 stops the game.",
             "Open Scene View", "SceneView"},
            {"SceneView", "Scene View",
             "Select a prop in Hierarchy. In Scene View, choose Move (W) and drag one axis to move the prop.",
             "If the handles are hidden, turn on Show gizmos. Use Inspector to enter an exact position.",
             "Open Inspector", "Inspector"},
            {"GameView", "Game View",
             "Choose 1280x720 and enable Lock AR. Resize the panel to check the framing at 16:9.",
             "Press F5 to try the open project in a separate game window. Play Control shows its status.",
             "Open Play Control", "PlayControl"},
            {"PlayControl", "Play Control",
             "Open a starter and press F5. Check the module name and process ID under Project.",
             "Return to the editor and press Shift+F5 to stop that game. Manual games and servers keep running.",
             "Open Engine Console", "Console"},
            {"Console", "Engine Console",
             "After a failed launch, set Log Level to ERROR and turn off Auto Scroll to read the first error.",
             "Return to INFO to see the messages leading up to the failure. Clear the search if lines are missing.",
             "Open Play Control", "PlayControl"},
            {"Search", "Search",
             "In Platformer Kit, choose Entities and search for Coin. Click Coin 1 to select it in the scene.",
             "Switch to All to include component types and asset files in your results.", "Open Inspector",
             "Inspector"},
            {"UndoHistory", "Undo History",
             "Before moving a group of objects, open Checkpoints, enter Before move and choose Capture.",
             "Checkpoints live in memory until you close or switch scenes. Save the scene to keep your edits.",
             "Open Hierarchy", "Hierarchy"},
            {"AssetBrowser", "Asset Browser",
             "Choose a folder under Assets. Click Import, enter the path to a PNG file and confirm the destination.",
             "Double-click a .spkmat file in the grid to open it in Material Editor.", "Open Material Editor",
             "MaterialEditor"},
            {"MaterialEditor", "Material Editor",
             "Open a PBR material and compare Roughness at 0.2 and 0.8. Watch the highlight soften in the preview.",
             "With Material Editor focused, Ctrl+S saves the selected editable material.", "Open Asset Browser",
             "AssetBrowser"},
            {"SceneStats", "Scene Statistics",
             "Expand Entity Statistics, then Component Breakdown. Type Transform to narrow the list to that type.",
             "Use Search with the Components filter to find individual entities that carry a component.", "Open Search",
             "Search"},
            {"Profiler", "Performance Profiler",
             "Choose Start Profiling, move around Scene View for a few seconds, then choose Stop Profiling.",
             "Review the sample in Overview. Check Scene Statistics for the number of objects in the scene.",
             "Open Scene Statistics", "SceneStats"},
            {"ProjectSettings", "Project Settings",
             "On the Graphics tab, check Window Width, Window Height and VSync before testing your project.",
             "For a 16:9 layout, compare the framing in Game View with Lock AR enabled.", "Open Game View", "GameView"},
            {"GameModuleSelector", "Game Module Selector",
             "Use the radio button beside a module. Check the Selected name under Launch before choosing Launch Game.",
             "The checkboxes control which modules go into the startup file when you choose Save Module Manifest.",
             "Open Play Control", "PlayControl"},
            {"ScriptEditor", "Script Editor",
             "Enable Hot Reload, then press F5. Save an .as module already loaded from Assets/Scripts.",
             "If the edit fails to compile, check Output for the error. Correct the script and save it again.",
             "Open Play Control", "PlayControl"},
            {"BuildCook", "Build & Cook",
             "Open a project, choose a build profile and review the Output directory before choosing Build.",
             "Read Build Log for the first failed step. Cook Only processes assets separately.",
             "Open Project Settings", "ProjectSettings"},
        };

        inline constexpr Topic fallback = {
            {},
            "Getting started",
            "Open Hierarchy and select a prop. In Inspector, change its position and press F5 to try the scene.",
            "Use the Window menu to reopen a panel. Focus a panel and press F1 for help.",
            "Open Hierarchy",
            "Hierarchy"};

        inline const Topic& FindTopic(std::string_view key)
        {
            for (const auto& topic : topics)
            {
                if (topic.key == key)
                {
                    return topic;
                }
            }
            return fallback;
        }
    } // namespace PanelHelp

    /// @brief Draw on the editor UI thread. Navigation callbacks run after the help window ends.
    /// @param open Set false on close or navigation.
    /// @param lastFocusedPanel Factory key of the last focused panel, or empty for general help.
    /// @param openPanel Show and focus the panel identified by the supplied key.
    /// @param openFirstPlay Start the First playable scene guide.
    template <typename OpenPanel, typename OpenGuide>
    inline void RenderPanelHelp(bool& open, const std::string& lastFocusedPanel, OpenPanel&& openPanel,
                                OpenGuide&& openFirstPlay)
    {
        if (!open)
        {
            return;
        }

        namespace Ui = Spark::Ui;
        const auto& topic = PanelHelp::FindTopic(lastFocusedPanel);
        bool navigate = false;
        bool guide = false;
        ImGui::SetNextWindowSize(ImVec2(Ui::Em(25.0f), 0.0f));
        if (ImGui::Begin("Panel Help", &open, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoDocking))
        {
            Ui::SubHeader(topic.title);
            ImGui::PushTextWrapPos();
            ImGui::TextUnformatted(topic.example);
            ImGui::Spacing();
            Ui::SecondaryText("%s", topic.tip);
            ImGui::PopTextWrapPos();
            ImGui::Spacing();

            const ImVec2 buttonSize(ImGui::GetContentRegionAvail().x, 0.0f);
            navigate = Ui::PrimaryButton(topic.action, buttonSize);
            guide = Ui::SecondaryButton("First playable scene", buttonSize);
        }
        ImGui::End();

        if (navigate || guide)
        {
            open = false;
            if (navigate)
            {
                openPanel(topic.nextPanel);
            }
            else
            {
                openFirstPlay();
            }
        }
    }
} // namespace SparkEditor
