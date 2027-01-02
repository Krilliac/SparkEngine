/**
 * @file VisualScriptAttachment.h
 * @brief Attaches a visual script to an entity in the editor document.
 */
#pragma once

#include "EditorDocument.h"

namespace SparkEditor
{
    /// The graph publisher has already written the files. Never replace a user's script.
    inline bool AttachVisualScript(EditorDocument& document, const std::string& name, const std::string& path,
                                   std::string& error)
    {
        error.clear();
        const auto id = document.GetSelectedEntity();
        if (id == entt::null || document.GetSelectionCount() != 1)
        {
            error = "Select one object in the Hierarchy first.";
            return false;
        }
        if (!name.starts_with("VS_") || name.size() <= 3 || name.size() > 67 ||
            name.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_") !=
                std::string::npos ||
            path != "Assets/Scripts/" + name + ".as")
        {
            error = "Use a project visual script from Assets/Scripts.";
            return false;
        }

        auto& registry = document.GetWorld()->GetRegistry();
        if (const auto* existing = registry.try_get<::Script>(id))
        {
            if (existing->scriptPath == path && existing->className == name && existing->enabled &&
                (existing->moduleName.empty() || existing->moduleName == name))
            {
                return true;
            }
            error = "This object already has a Script. Select another object or review the existing Script.";
            return false;
        }

        const auto before = document.Capture();
        if (!before.empty())
        {
            registry.emplace<::Script>(id, ::Script{path, name, name, true, false});
            if (document.RecordApplied(before, "Attach visual script"))
            {
                return true;
            }
            registry.remove<::Script>(id);
        }
        error = "Could not record the change. The scene is unchanged.";
        return false;
    }
} // namespace SparkEditor
