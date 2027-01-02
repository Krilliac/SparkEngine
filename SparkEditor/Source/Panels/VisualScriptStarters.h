/**
 * @file VisualScriptStarters.h
 * @brief Editable examples built from the same nodes and pins as the palette.
 */
#pragma once

#include <cstdint>
#include "VisualScriptNodeFactory.h"

namespace SparkEditor
{
    enum class VisualScriptStarter : std::uint8_t
    {
        Blank,
        StartMessage,
        MoveOnKey,
        ScoreOnKey
    };

    /// Editor commands only. The caller owns the returned graph and can edit every pin.
    inline Spark::Scripting::VisualScriptGraph MakeVisualScriptStarter(VisualScriptStarter starter)
    {
        using Spark::Scripting::PinKind;
        using Spark::Scripting::ScriptNode;
        using Spark::Scripting::ScriptNodeType;
        using Spark::Scripting::VisualScriptGraph;
        using Type = ScriptNodeType;

        VisualScriptGraph graph;
        graph.className = "VS_MyScript";
        const auto add = [&](Type type, float x, float y) -> ScriptNode&
        {
            const auto id = static_cast<uint32_t>(graph.nodes.size() + 1);
            return graph.nodes.emplace_back(MakeVisualScriptNode(type, id, x, y));
        };

        switch (starter)
        {
        case VisualScriptStarter::Blank:
            break;
        case VisualScriptStarter::StartMessage:
            graph.className = "VS_Welcome";
            graph.description = "Print a message when the game starts. Select Print Message to edit the text.";
            add(Type::OnStart, 20, 30);
            add(Type::PrintMessage, 260, 30).inputs[1].defaultString = "Ready to play!";
            graph.connections = {{1, 0, 2, 0}};
            break;
        case VisualScriptStarter::MoveOnKey:
            graph.className = "VS_Move";
            graph.description = "Move this object along X. Select On Key Press to set the key and Add to set the step.";
            add(Type::OnKeyPress, 20, 20).properties["key"] = "D";
            add(Type::GetSelf, 20, 120);
            add(Type::GetPosition, 20, 222);
            add(Type::BreakVector3, 230, 222);
            add(Type::Add, 430, 134).inputs[1].defaultValue[0] = 1.0f;
            add(Type::MakeVector3, 638, 200);
            add(Type::SetPosition, 638, 20);
            // Re-read the current position on every press. Preserve Y and Z.
            graph.connections = {{1, 0, 7, 0}, {2, 0, 7, 1}, {2, 0, 3, 0}, {3, 0, 4, 0}, {4, 0, 5, 0},
                                 {5, 0, 6, 0}, {4, 1, 6, 1}, {4, 2, 6, 2}, {6, 0, 7, 2}};
            break;
        case VisualScriptStarter::ScoreOnKey:
            graph.className = "VS_Score";
            graph.description = "Earn points on a key press. Edit Add to change the reward. The log shows the total.";
            graph.variables.push_back({"score", PinKind::Float, "0.0f"});
            add(Type::OnKeyPress, 20, 20).properties["key"] = "E";
            add(Type::GetVariable, 20, 132).properties["name"] = "score";
            add(Type::Add, 222, 132).inputs[1].defaultValue[0] = 10.0f;
            add(Type::SetVariable, 428, 20).properties["name"] = "score";
            add(Type::ToInt, 222, 246);
            add(Type::AppendString, 428, 218).inputs[0].defaultString = "Score: ";
            add(Type::PrintMessage, 638, 20);
            // The compiler evaluates a pure read at each statement, so the print observes the new score.
            graph.connections = {{1, 0, 4, 0}, {2, 0, 3, 0}, {3, 0, 4, 1}, {4, 0, 7, 0},
                                 {2, 0, 5, 0}, {5, 0, 6, 1}, {6, 0, 7, 1}};
            break;
        }
        return graph;
    }
} // namespace SparkEditor
