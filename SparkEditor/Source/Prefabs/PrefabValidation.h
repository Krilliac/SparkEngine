/** @file PrefabValidation.h
 * @brief Stateless prefab authoring guards shared by editing, persistence and headless tests.
 */
#pragma once

#include "PrefabAsset.h"
#include <string_view>
#include <unordered_set>
#include <cmath>
#include <cstddef>
#include <optional>
#include <type_traits>

namespace SparkEditor
{
    /// Borrows its input and performs no allocation. Safe on any thread with immutable input.
    inline bool IsFinitePrefabProperty(const PrefabPropertyValue& value)
    {
        if (value.valueless_by_exception())
        {
            return false;
        }
        return std::visit(
            [](const auto& property)
            {
                using T = std::decay_t<decltype(property)>;
                if constexpr (std::is_floating_point_v<T>)
                {
                    return std::isfinite(property);
                }
                else if constexpr (std::is_same_v<T, XMFLOAT3>)
                {
                    return std::isfinite(property.x) && std::isfinite(property.y) && std::isfinite(property.z);
                }
                else if constexpr (std::is_same_v<T, XMFLOAT4>)
                {
                    return std::isfinite(property.x) && std::isfinite(property.y) && std::isfinite(property.z) &&
                           std::isfinite(property.w);
                }
                else
                {
                    return true;
                }
            },
            value);
    }

    /// Parent lookup returns nullopt for a missing or ambiguous entity. No references escape.
    /// Depth is bounded by the number of scene objects, rejecting cycles without allocation.
    /// Invoke on the scene owner thread, or provide an immutable snapshot to the lookup.
    template <typename ParentLookup>
    bool HasValidPrefabParentChain(uint64_t entityId, size_t objectCount, ParentLookup lookup, uint64_t invalidId = 0)
    {
        if (entityId == invalidId)
        {
            return false;
        }
        for (size_t remaining = objectCount; entityId != invalidId; --remaining)
        {
            if (remaining == 0)
            {
                return false;
            }
            const std::optional<uint64_t> parent = lookup(entityId);
            if (!parent)
            {
                return false;
            }
            entityId = *parent;
        }
        return true;
    }

    namespace PrefabTextFormat
    {
        // Load, save and instantiate share the same bounds. Check before rendering or publishing.
        inline constexpr long long kMaxPrefabComponents = 4096;
        inline constexpr long long kMaxPrefabProperties = 4096;

        inline bool Validate(const std::string& prefabName, const std::vector<SerializedComponent>& components,
                             std::string& reason)
        {
            reason.clear();
            if (prefabName.empty() || components.size() > kMaxPrefabComponents)
            {
                reason = "the prefab name is empty or the component count exceeds the limit";
                return false;
            }
            std::unordered_set<std::string_view> componentTypes;
            for (const auto& component : components)
            {
                if (component.typeName.empty() || !componentTypes.insert(component.typeName).second ||
                    component.properties.size() > kMaxPrefabProperties)
                {
                    reason = "component types must be unique and non-empty and property counts must fit the limit";
                    return false;
                }
                for (const auto& [name, value] : component.properties)
                {
                    if (name.empty() || !IsFinitePrefabProperty(value))
                    {
                        reason =
                            "component '" + component.typeName + "' has an empty property name or non-finite value";
                        return false;
                    }
                }
            }
            return true;
        }
    } // namespace PrefabTextFormat
} // namespace SparkEditor
