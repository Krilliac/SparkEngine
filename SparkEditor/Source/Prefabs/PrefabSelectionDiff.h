/**
 * @file PrefabSelectionDiff.h
 * @brief Compares selected scene entities with their prefab definitions.
 */
#pragma once

#include "../Core/EditorDocument.h"
#include "PrefabValidation.h"

#include <algorithm>
#include <cstdint>
#include <cmath>
#include <numbers>
#include <optional>
#include <string>
#include <vector>

namespace SparkEditor::PrefabTools
{
    // The live editor uses Euler degrees. A SceneFile prefab stores a quaternion.
    // Decompose in the same yaw-pitch-roll order as ::Transform::GetLocalMatrix.
    inline std::optional<XMFLOAT3> LocalDegrees(const XMFLOAT4& q)
    {
        double x = q.x, y = q.y, z = q.z, w = q.w;
        const double length = std::sqrt(x * x + y * y + z * z + w * w);
        if (!std::isfinite(length) || length == 0.0)
        {
            return std::nullopt;
        }
        x /= length;
        y /= length;
        z /= length;
        w /= length;
        constexpr double degrees = 180.0 / std::numbers::pi;
        const double sine = std::clamp(2.0 * (w * x - y * z), -1.0, 1.0);
        const bool pole = std::abs(sine) > 1.0 - 1e-12;
        const double yaw = pole ? std::atan2(2.0 * (w * y - x * z), 1.0 - 2.0 * (y * y + z * z))
                                : std::atan2(2.0 * (w * y + x * z), 1.0 - 2.0 * (x * x + y * y));
        const double roll = pole ? 0.0 : std::atan2(2.0 * (w * z + x * y), 1.0 - 2.0 * (x * x + z * z));
        return XMFLOAT3{static_cast<float>(std::asin(sine) * degrees), static_cast<float>(yaw * degrees),
                        static_cast<float>(roll * degrees)};
    }

    enum class Field : std::uint8_t
    {
        Position,
        Rotation,
        Scale
    };

    struct Difference
    {
        Field field;
        XMFLOAT3 selection;
        XMFLOAT3 source;
    };

    struct Comparison
    {
        const ::World* world = nullptr;
        ::EntityID entity = entt::null;
        uint64_t prefabId = 0;
        std::string name;
        std::vector<Difference> rows;
        size_t invalid = 0;
    };

    inline bool Same(const XMFLOAT3& a, const XMFLOAT3& b)
    {
        return a.x == b.x && a.y == b.y && a.z == b.z;
    }

    // Equivalent rotations can have very different Euler representations.
    inline bool SameOrientation(const XMFLOAT3& a, const XMFLOAT3& b)
    {
        const auto matrix = [](const XMFLOAT3& p)
        {
            XMFLOAT4X4 m;
            XMStoreFloat4x4(&m, XMMatrixRotationRollPitchYaw(XMConvertToRadians(p.x), XMConvertToRadians(p.y),
                                                             XMConvertToRadians(p.z)));
            return m;
        };
        const auto ma = matrix(a), mb = matrix(b);
        for (int i = 0; i < 3; ++i)
        {
            for (int j = 0; j < 3; ++j)
            {
                if (!(std::abs(ma.m[i][j] - mb.m[i][j]) <= 1e-5f))
                {
                    return false;
                }
            }
        }
        return true;
    }

    // Compute against the live selection, never the counter IDs from a disconnected SceneFile.
    inline std::optional<Comparison> Compare(const EditorDocument& document, const PrefabAsset& prefab)
    {
        auto* world = document.GetWorld();
        const auto id = document.GetSelectedEntity();
        const auto* source = prefab.GetComponent("Transform");
        if (!world || !source || id == entt::null || document.GetSelectionCount() != 1)
        {
            return std::nullopt;
        }
        if (!source->properties.contains("position") && !source->properties.contains("rotation") &&
            !source->properties.contains("scale"))
        {
            return std::nullopt;
        }
        const auto* entity = world->GetComponent<::Transform>(id);
        if (!entity)
        {
            return std::nullopt;
        }
        Comparison diff;
        diff.world = world;
        diff.entity = id;
        diff.prefabId = prefab.GetId();
        if (const auto* label = world->GetComponent<::NameComponent>(id))
        {
            diff.name = label->name;
        }

        const auto add = [&](Field field, const char* key, const XMFLOAT3& current)
        {
            const auto it = source->properties.find(key);
            if (it == source->properties.end())
            {
                return;
            }
            std::optional<XMFLOAT3> candidate;
            if (field == Field::Rotation)
            {
                if (const auto* q = std::get_if<XMFLOAT4>(&it->second))
                {
                    candidate = LocalDegrees(*q);
                }
            }
            else if (const auto* v = std::get_if<XMFLOAT3>(&it->second))
            {
                candidate = *v;
            }
            if (!candidate || !IsFinitePrefabProperty(*candidate) || !IsFinitePrefabProperty(current))
            {
                ++diff.invalid;
                return;
            }
            const bool equal =
                field == Field::Rotation ? SameOrientation(current, *candidate) : Same(current, *candidate);
            if (!equal)
            {
                diff.rows.push_back({field, current, *candidate});
            }
        };
        add(Field::Position, "position", entity->position);
        add(Field::Rotation, "rotation", entity->rotation);
        add(Field::Scale, "scale", entity->scale);
        return diff;
    }

    // Re-check both sides before applying a displayed row. RecordApplied reloads the registry,
    // so neither a component pointer nor a reference to an ECS string may escape this call.
    inline bool Revert(EditorDocument& document, const PrefabAsset& prefab, const Comparison& displayed, Field field)
    {
        const auto now = Compare(document, prefab);
        if (!now || displayed.invalid != 0 || now->world != displayed.world || now->entity != displayed.entity ||
            now->prefabId != displayed.prefabId || now->invalid != 0)
        {
            return false;
        }
        const auto matches = [field](const Difference& row) { return row.field == field; };
        const auto a = std::find_if(displayed.rows.begin(), displayed.rows.end(), matches);
        const auto b = std::find_if(now->rows.begin(), now->rows.end(), matches);
        if (a == displayed.rows.end() || b == now->rows.end() || !Same(a->source, b->source) ||
            !Same(a->selection, b->selection))
        {
            return false;
        }
        const auto before = document.Capture();
        if (before.empty())
        {
            return false;
        }
        auto* transform = document.GetWorld()->GetComponent<::Transform>(now->entity);
        auto& value = field == Field::Position   ? transform->position
                      : field == Field::Rotation ? transform->rotation
                                                 : transform->scale;
        value = b->source;
        if (document.RecordApplied(before, "Revert prefab transform field"))
        {
            return true;
        }
        value = b->selection;
        return false;
    }
} // namespace SparkEditor::PrefabTools
