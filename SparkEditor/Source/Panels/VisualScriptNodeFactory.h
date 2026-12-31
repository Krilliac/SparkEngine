/**
 * @file VisualScriptNodeFactory.h
 * @brief Pin layouts shared by canvas placement and built-in starter graphs.
 */
#pragma once

#include "Engine/Scripting/VisualScriptCompiler.h"

#include <utility>

namespace SparkEditor
{
    inline Spark::Scripting::ScriptNode MakeVisualScriptNode(Spark::Scripting::ScriptNodeType type, uint32_t id,
                                                             float x, float y)
    {
        using namespace Spark::Scripting;
        ScriptNode node;
        node.id = id;
        node.type = type;
        node.editorX = x;
        node.editorY = y;

        // Set up default pins based on node type
        auto addInput = [&](PinKind kind, const std::string& defStr = "", float defVal = 0.0f)
        {
            ScriptPin pin;
            pin.kind = kind;
            pin.defaultValue[0] = defVal;
            pin.defaultString = defStr;
            node.inputs.push_back(std::move(pin));
        };
        auto addOutput = [&](PinKind kind)
        {
            ScriptPin pin;
            pin.kind = kind;
            node.outputs.push_back(std::move(pin));
        };

        // --- Pin setup by node type ---
        switch (type)
        {
        // Events: execution output (+ optional data outputs)
        case ScriptNodeType::OnStart:
        case ScriptNodeType::OnCustomEvent:
            addOutput(PinKind::Execution);
            break;
        case ScriptNodeType::OnUpdate:
            addOutput(PinKind::Execution);
            addOutput(PinKind::Float); // DeltaTime
            break;
        case ScriptNodeType::OnTriggerEnter:
        case ScriptNodeType::OnTriggerExit:
        case ScriptNodeType::OnCollision:
            addOutput(PinKind::Execution);
            addOutput(PinKind::Entity); // Other entity
            break;
        case ScriptNodeType::OnDamaged:
            addOutput(PinKind::Execution);
            addOutput(PinKind::Float); // Damage amount
            break;
        case ScriptNodeType::OnKeyPress:
            addOutput(PinKind::Execution);
            break;

        // Flow control
        case ScriptNodeType::Branch:
            addInput(PinKind::Execution);
            addInput(PinKind::Bool);       // Condition
            addOutput(PinKind::Execution); // True
            addOutput(PinKind::Execution); // False
            break;
        case ScriptNodeType::ForLoop:
            addInput(PinKind::Execution);
            addInput(PinKind::Int, "", 0.0f);  // Start
            addInput(PinKind::Int, "", 10.0f); // End
            addOutput(PinKind::Execution);     // Loop Body
            addOutput(PinKind::Int);           // Index
            addOutput(PinKind::Execution);     // Completed
            break;
        case ScriptNodeType::Sequence:
            addInput(PinKind::Execution);
            addOutput(PinKind::Execution); // Then 0
            addOutput(PinKind::Execution); // Then 1
            addOutput(PinKind::Execution); // Then 2
            break;
        case ScriptNodeType::DoNothing:
            addInput(PinKind::Execution);
            addOutput(PinKind::Execution);
            break;

        // Getters
        case ScriptNodeType::GetPosition:
            addInput(PinKind::Entity);
            addOutput(PinKind::Vector3);
            break;
        case ScriptNodeType::GetRotation:
            addInput(PinKind::Entity);
            addOutput(PinKind::Vector3);
            break;
        case ScriptNodeType::GetHealth:
            addInput(PinKind::Entity);
            addOutput(PinKind::Float);
            break;
        case ScriptNodeType::GetSpeed:
            addInput(PinKind::Entity);
            addOutput(PinKind::Float);
            break;
        case ScriptNodeType::GetEntityByName:
            addOutput(PinKind::Entity);
            break;
        case ScriptNodeType::GetSelf:
            addOutput(PinKind::Entity);
            break;
        case ScriptNodeType::GetKeyDown:
        case ScriptNodeType::GetKey:
            addOutput(PinKind::Bool);
            break;
        case ScriptNodeType::GetDeltaTime:
            addOutput(PinKind::Float);
            break;

        // Actions (all have Exec in → Exec out)
        case ScriptNodeType::SetPosition:
            addInput(PinKind::Execution);
            addInput(PinKind::Entity);
            addInput(PinKind::Vector3);
            addOutput(PinKind::Execution);
            break;
        case ScriptNodeType::SetRotation:
            addInput(PinKind::Execution);
            addInput(PinKind::Entity);
            addInput(PinKind::Vector3);
            addOutput(PinKind::Execution);
            break;
        case ScriptNodeType::SetHealth:
            addInput(PinKind::Execution);
            addInput(PinKind::Entity);
            addInput(PinKind::Float);
            addOutput(PinKind::Execution);
            break;
        case ScriptNodeType::ApplyForce:
            addInput(PinKind::Execution);
            addInput(PinKind::Entity);
            addInput(PinKind::Vector3);
            addOutput(PinKind::Execution);
            break;
        case ScriptNodeType::PlaySound:
            addInput(PinKind::Execution);
            addOutput(PinKind::Execution);
            break;
        case ScriptNodeType::PlayAnimation:
            addInput(PinKind::Execution);
            addOutput(PinKind::Execution);
            break;
        case ScriptNodeType::SpawnEntity:
            addInput(PinKind::Execution);
            addOutput(PinKind::Execution);
            addOutput(PinKind::Entity);
            break;
        case ScriptNodeType::DestroyEntity:
            addInput(PinKind::Execution);
            addInput(PinKind::Entity);
            addOutput(PinKind::Execution);
            break;
        case ScriptNodeType::PrintMessage:
            addInput(PinKind::Execution);
            addInput(PinKind::String, "Hello!");
            addOutput(PinKind::Execution);
            break;
        case ScriptNodeType::FireEvent:
            addInput(PinKind::Execution);
            addOutput(PinKind::Execution);
            break;

        // Math (pure — no execution pins)
        case ScriptNodeType::Add:
        case ScriptNodeType::Subtract:
        case ScriptNodeType::Multiply:
        case ScriptNodeType::Divide:
            addInput(PinKind::Float, "", 0.0f);
            addInput(PinKind::Float, "", 0.0f);
            addOutput(PinKind::Float);
            break;
        case ScriptNodeType::Negate:
        case ScriptNodeType::Abs:
            addInput(PinKind::Float, "", 0.0f);
            addOutput(PinKind::Float);
            break;
        case ScriptNodeType::Lerp:
        case ScriptNodeType::Clamp:
            addInput(PinKind::Float, "", 0.0f);
            addInput(PinKind::Float, "", 0.0f);
            addInput(PinKind::Float, "", 0.5f);
            addOutput(PinKind::Float);
            break;
        case ScriptNodeType::Random:
            addOutput(PinKind::Float);
            break;
        case ScriptNodeType::RandomRange:
            addInput(PinKind::Float, "", 0.0f);
            addInput(PinKind::Float, "", 1.0f);
            addOutput(PinKind::Float);
            break;
        case ScriptNodeType::Normalize:
            addInput(PinKind::Vector3);
            addOutput(PinKind::Vector3);
            break;
        case ScriptNodeType::DotProduct:
        case ScriptNodeType::Distance:
            addInput(PinKind::Vector3);
            addInput(PinKind::Vector3);
            addOutput(PinKind::Float);
            break;

        case ScriptNodeType::BreakVector3:
            addInput(PinKind::Vector3);
            addOutput(PinKind::Float); // X
            addOutput(PinKind::Float); // Y
            addOutput(PinKind::Float); // Z
            break;
        case ScriptNodeType::MakeVector3:
            addInput(PinKind::Float); // X
            addInput(PinKind::Float); // Y
            addInput(PinKind::Float); // Z
            addOutput(PinKind::Vector3);
            break;
        case ScriptNodeType::ToInt:
            addInput(PinKind::Float);
            addOutput(PinKind::Int);
            break;
        case ScriptNodeType::AppendString:
            addInput(PinKind::String);
            addInput(PinKind::Any); // Value appended as text
            addOutput(PinKind::String);
            break;

        // Logic
        case ScriptNodeType::Select:
            addInput(PinKind::Bool);  // Condition
            addInput(PinKind::Float); // A (condition true)
            addInput(PinKind::Float); // B (condition false)
            addOutput(PinKind::Float);
            break;
        case ScriptNodeType::And:
        case ScriptNodeType::Or:
            addInput(PinKind::Bool);
            addInput(PinKind::Bool);
            addOutput(PinKind::Bool);
            break;
        case ScriptNodeType::Not:
            addInput(PinKind::Bool);
            addOutput(PinKind::Bool);
            break;
        case ScriptNodeType::Equal:
        case ScriptNodeType::NotEqual:
        case ScriptNodeType::Greater:
        case ScriptNodeType::Less:
        case ScriptNodeType::GreaterEqual:
        case ScriptNodeType::LessEqual:
            addInput(PinKind::Float);
            addInput(PinKind::Float);
            addOutput(PinKind::Bool);
            break;

        // Variables
        case ScriptNodeType::GetVariable:
            addOutput(PinKind::Float); // Type resolved at compile time
            break;
        case ScriptNodeType::SetVariable:
            addInput(PinKind::Execution);
            addInput(PinKind::Float); // Value
            addOutput(PinKind::Execution);
            break;

        // Custom events & functions
        case ScriptNodeType::DefineCustomEvent:
            addOutput(PinKind::Execution);
            break;
        case ScriptNodeType::CallFunction:
            addInput(PinKind::Execution);
            addInput(PinKind::Float); // Argument (user can add more)
            addOutput(PinKind::Execution);
            addOutput(PinKind::Float); // Return value
            break;
        case ScriptNodeType::ReturnValue:
            addInput(PinKind::Execution);
            addInput(PinKind::Float); // Value to return
            break;

        // Comment (no pins, just a visual box)
        case ScriptNodeType::Comment:
            break;

        // Constants
        case ScriptNodeType::ConstFloat:
            addOutput(PinKind::Float);
            break;
        case ScriptNodeType::ConstInt:
            addOutput(PinKind::Int);
            break;
        case ScriptNodeType::ConstBool:
            addOutput(PinKind::Bool);
            break;
        case ScriptNodeType::ConstString:
            addOutput(PinKind::String);
            break;
        case ScriptNodeType::ConstVector3:
            addOutput(PinKind::Vector3);
            break;

        default:
            break;
        }

        return node;
    }
} // namespace SparkEditor
