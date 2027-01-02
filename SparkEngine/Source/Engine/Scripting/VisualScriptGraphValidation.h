#pragma once

#include "VisualScriptEmitter.h"
#include "VisualScriptGraphIO.h"
#include <cmath>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace Spark::Scripting::Detail
{
    // The emitter diagnoses reachable cycles and functions with no entry. Keep a fallback for
    // execution cycles it cannot visit. Data dependencies only matter at their point of use.
    struct CompileValidation
    {
        bool hasExecutionCycle = false;
    };

    // Borrows immutable graph storage on the calling thread. Tooling-only O(nodes + links)
    // allocations and traversal. File I/O validates every pin and both kinds of cycle.
    inline std::optional<std::string> ValidateGraphBody(const std::vector<ScriptNode>& nodes,
                                                        const std::vector<ScriptConnection>& connections,
                                                        CompileValidation* compile = nullptr)
    {
        if (nodes.size() > 16384 || connections.size() > 65536)
        {
            return "Graph exceeds node or connection limit";
        }
        std::unordered_map<uint32_t, size_t> index;
        for (size_t i = 0; i < nodes.size(); ++i)
        {
            const auto& node = nodes[i];
            if (!index.emplace(node.id, i).second)
            {
                return "Duplicate node id " + std::to_string(node.id);
            }
            if (node.inputs.size() > 64 || node.outputs.size() > 64 || !std::isfinite(node.editorX) ||
                !std::isfinite(node.editorY))
            {
                return "Invalid node pin count or position";
            }
            for (const auto* pins : {&node.inputs, &node.outputs})
            {
                for (const auto& pin : *pins)
                {
                    if (static_cast<unsigned>(pin.kind) > static_cast<unsigned>(PinKind::Any))
                    {
                        return "Unknown pin kind";
                    }
                    for (float component : pin.defaultValue)
                    {
                        if (!std::isfinite(component))
                        {
                            return "Non-finite pin literal on node " + std::to_string(node.id);
                        }
                    }
                    const float literal = pin.defaultValue[0];
                    if ((pin.kind == PinKind::Int || pin.kind == PinKind::Entity) &&
                        (std::fabs(literal) > 16777216.0f || std::floor(literal) != literal ||
                         (pin.kind == PinKind::Entity && literal < 0.0f)))
                    {
                        return "Integer pin literal is outside the exact supported range";
                    }
                }
            }
        }
        // Execution and data links have separate dependency graphs. Mixing their directions
        // would reject legal data flowing from a statement to an earlier execution branch.
        std::vector<std::vector<size_t>> edges[2];
        std::vector<size_t> indegrees[2];
        const size_t kindCount = compile ? 1 : 2;
        for (size_t kind = 0; kind < kindCount; ++kind)
        {
            edges[kind].resize(nodes.size());
            indegrees[kind].resize(nodes.size());
        }
        for (const auto& connection : connections)
        {
            const auto from = index.find(connection.fromNode);
            const auto to = index.find(connection.toNode);
            if (from == index.end() || to == index.end())
            {
                return "Connection names a missing node";
            }
            const auto& source = nodes[from->second];
            const auto& target = nodes[to->second];
            if (connection.fromPin >= 64 || (!source.outputs.empty() && connection.fromPin >= source.outputs.size()))
            {
                return "Connection names a missing pin";
            }
            // A hand-built graph may route a declared event output to a statement without
            // reserving an input slot. The emitter follows the event and never indexes that slot.
            const bool hasInput = connection.toPin < target.inputs.size();
            const bool implicitEventInput = compile && !hasInput && !source.outputs.empty() &&
                                            source.outputs[connection.fromPin].kind == PinKind::Execution &&
                                            IsEventNode(source.type);
            if (!implicitEventInput && (connection.toPin >= 64 || (!target.inputs.empty() && !hasInput)))
            {
                return "Connection names a missing pin";
            }
            // Match VisualScriptEmitter::IsExecConnection, including nonzero
            // branch outputs on legacy graphs without metadata at either end.
            const bool execution = !source.outputs.empty()
                                       ? source.outputs[connection.fromPin].kind == PinKind::Execution
                                       : !hasInput || target.inputs[connection.toPin].kind == PinKind::Execution;
            if (!source.outputs.empty() && hasInput &&
                !VisualScriptGraphIO::ArePinKindsCompatible(source.outputs[connection.fromPin].kind,
                                                            target.inputs[connection.toPin].kind))
            {
                return "Connection has incompatible pin kinds";
            }
            if (compile && !execution)
            {
                continue;
            }
            const size_t kind = execution ? 0 : 1;
            edges[kind][from->second].push_back(to->second);
            ++indegrees[kind][to->second];
        }
        for (size_t kind = 0; kind < kindCount; ++kind)
        {
            std::vector<size_t> ready;
            ready.reserve(nodes.size());
            for (size_t i = 0; i < nodes.size(); ++i)
            {
                if (indegrees[kind][i] == 0)
                {
                    ready.push_back(i);
                }
            }
            for (size_t next = 0; next < ready.size(); ++next)
            {
                for (size_t target : edges[kind][ready[next]])
                {
                    if (--indegrees[kind][target] == 0)
                    {
                        ready.push_back(target);
                    }
                }
            }
            if (ready.size() != nodes.size())
            {
                if (compile)
                {
                    compile->hasExecutionCycle = true;
                    return std::nullopt;
                }
                return kind == 0 ? "Execution cycle in graph" : "Data cycle in graph";
            }
        }
        return std::nullopt;
    }
} // namespace Spark::Scripting::Detail
