/** @file PrefabEntityFields.h
 * @brief Typed fields shared by selection capture and instantiation. Only authorable
 * data crosses the boundary. Runtime handles, caches and entity references stay local.
 */
#pragma once

#include "PrefabProjectFiles.h"
#include "Engine/ECS/Components.h"

#include <bit>
#include <optional>
#include <type_traits>

namespace SparkEditor::PrefabTools::Detail
{
    /// One detached entity, populated and validated before touching the document.
    struct EntityParts
    {
        std::optional<::MeshRenderer> mesh;
        std::optional<::LightComponent> light;
        std::optional<::Camera> camera;
        std::optional<::RigidBodyComponent> body;
        std::optional<::ColliderComponent> collider;
        std::optional<::SpawnPointComponent> spawn;
        std::optional<::SpriteRenderer> sprite;
        std::optional<::AudioSourceComponent> audio;
        std::optional<::ParticleEmitterComponent> particles;

        template <class Visit> bool Each(Visit visit)
        {
            return visit("MeshRenderer", "MeshRenderer", mesh) && visit("Light", "LightComponent", light) &&
                   visit("Camera", "Camera", camera) && visit("RigidBody", "RigidBodyComponent", body) &&
                   visit("Collider", "ColliderComponent", collider) &&
                   visit("SpawnPoint", "SpawnPointComponent", spawn) &&
                   visit("SpriteRenderer", "SpriteRenderer", sprite) &&
                   visit("AudioSource", "AudioSourceComponent", audio) &&
                   visit("ParticleSystem", "ParticleEmitterComponent", particles);
        }
    };

    /// Visit the same members in both directions, matching the properties the scene serializer persists.
    template <class C, class Field> void Fields(C& c, Field field)
    {
        using T = std::remove_const_t<C>;
        if constexpr (std::is_same_v<T, ::MeshRenderer>)
        {
            field("meshPath", c.meshPath);
            field("materialPath", c.materialPath);
            field("castShadows", c.castShadows);
            field("receiveShadows", c.receiveShadows);
            field("visible", c.visible);
            field("emissive", c.emissive);
            field("baseColorTint", c.baseColorTint);
        }
        else if constexpr (std::is_same_v<T, ::LightComponent>)
        {
            field("type", c.type);
            field("color", c.color);
            field("intensity", c.intensity);
            field("range", c.range);
            field("spotAngle", c.spotAngle);
            field("spotInnerAngle", c.spotInnerAngle);
            field("castShadows", c.castShadows);
            field("shadowMapResolution", c.shadowMapResolution);
        }
        else if constexpr (std::is_same_v<T, ::Camera>)
        {
            field("fov", c.fov);
            field("nearPlane", c.nearPlane);
            field("farPlane", c.farPlane);
            field("isMainCamera", c.isMainCamera);
        }
        else if constexpr (std::is_same_v<T, ::RigidBodyComponent>)
        {
            field("type", c.type);
            field("mass", c.mass);
            field("friction", c.friction);
            field("restitution", c.restitution);
            field("linearDamping", c.linearDamping);
            field("angularDamping", c.angularDamping);
            field("gravityFactor", c.gravityFactor);
            field("isTrigger", c.isTrigger);
            field("motionQuality", c.motionQuality);
        }
        else if constexpr (std::is_same_v<T, ::ColliderComponent>)
        {
            field("shape", c.shape);
            field("halfExtents", c.halfExtents);
            field("radius", c.radius);
            field("height", c.height);
            field("offset", c.offset);
        }
        else if constexpr (std::is_same_v<T, ::SpawnPointComponent>)
        {
            field("spawnTag", c.spawnTag);
            field("teamID", c.teamID);
            field("spawnRadius", c.spawnRadius);
            field("respawnDelay", c.respawnDelay);
            field("maxConcurrent", c.maxConcurrent);
            field("enabled", c.enabled);
            field("priority", c.priority);
        }
        else if constexpr (std::is_same_v<T, ::SpriteRenderer>)
        {
            field("texturePath", c.texturePath);
            field("color", c.color);
            field("sourceRect", c.sourceRect);
            field("pivot", c.pivot);
            field("pixelsPerUnit", c.pixelsPerUnit);
            field("sortingLayer", c.sortingLayer);
            field("orderInLayer", c.orderInLayer);
            field("flipX", c.flipX);
            field("flipY", c.flipY);
            field("visible", c.visible);
            field("textureWidth", c.textureWidth);
            field("textureHeight", c.textureHeight);
        }
        else if constexpr (std::is_same_v<T, ::AudioSourceComponent>)
        {
            field("soundName", c.soundName);
            field("volume", c.volume);
            field("pitch", c.pitch);
            field("minDistance", c.minDistance);
            field("maxDistance", c.maxDistance);
            field("is3D", c.is3D);
            field("loop", c.loop);
            field("playOnAwake", c.playOnAwake);
        }
        else if constexpr (std::is_same_v<T, ::ParticleEmitterComponent>)
        {
            field("effectName", c.effectName);
            field("autoPlay", c.autoPlay);
            field("emissionRate", c.emissionRate);
            field("lifetime", c.lifetime);
            field("startColor", c.startColor);
            field("startSize", c.startSize);
            field("startSpeed", c.startSpeed);
        }
    }

    template <class C> SerializedComponent Encode(const char* type, const C& source)
    {
        SerializedComponent record{type, {}};
        Fields(source,
               [&]<class T>(const char* key, const T& value)
               {
                   if constexpr (std::is_enum_v<T>)
                   {
                       record.properties.emplace(key, static_cast<int>(value));
                   }
                   else if constexpr (std::is_same_v<T, XMFLOAT2>)
                   {
                       record.properties.emplace(key, XMFLOAT3{value.x, value.y, 0.f});
                   }
                   else
                   {
                       record.properties.emplace(key, value);
                   }
               });
        return record;
    }

    template <class T> bool DecodeValue(const PrefabPropertyValue& property, T& value)
    {
        if constexpr (std::is_enum_v<T>)
        {
            const auto* number = std::get_if<int>(&property);
            if (!number)
            {
                return false;
            }
            value = static_cast<T>(*number);
        }
        else if constexpr (std::is_same_v<T, XMFLOAT2>)
        {
            const auto* pair = std::get_if<XMFLOAT3>(&property);
            if (!pair || pair->z != 0.f)
            {
                return false;
            }
            value = XMFLOAT2{pair->x, pair->y};
        }
        else
        {
            const auto* typed = std::get_if<T>(&property);
            if (!typed)
            {
                return false;
            }
            if constexpr (std::is_same_v<T, std::string>)
            {
                if (!Spark::FileUtils::IsValidUtf8(*typed) || Spark::SaveFileDurability::HasControlOrNullChars(*typed))
                {
                    return false;
                }
            }
            value = *typed;
        }
        return true;
    }

    /// The bundled templates use older, partial property sets. Only translate known aliases.
    inline bool TranslateSampleFields(SerializedComponent& record, EntityParts& parts)
    {
        auto& props = record.properties;
        if (record.typeName == "Camera")
        {
            for (const auto& [legacy, current] : {std::pair{"nearClip", "nearPlane"}, std::pair{"farClip", "farPlane"}})
            {
                if (auto node = props.extract(legacy); node)
                {
                    node.key() = current;
                    if (!props.insert(std::move(node)).inserted)
                    {
                        return false;
                    }
                }
            }
        }
        if (record.typeName == "RigidBody" && props.contains("isKinematic"))
        {
            const auto* flag = std::get_if<bool>(&props.at("isKinematic"));
            if (!flag || props.contains("type"))
            {
                return false;
            }
            const auto mode = *flag ? ::RigidBodyComponent::Type::Kinematic : ::RigidBodyComponent::Type::Dynamic;
            props.erase("isKinematic");
            props.emplace("type", static_cast<int>(mode));
        }
        if (record.typeName == "Collider")
        {
            if (auto node = props.extract("type"); node)
            {
                const auto* name = std::get_if<std::string>(&node.mapped());
                if (!name || (*name != "Box" && *name != "Capsule") || props.contains("shape"))
                {
                    return false;
                }
                const auto shape =
                    *name == "Box" ? ::ColliderComponent::Shape::Box : ::ColliderComponent::Shape::Capsule;
                props.emplace("shape", static_cast<int>(shape));
            }
            if (auto node = props.extract("isTrigger"); node)
            {
                const auto* trigger = std::get_if<bool>(&node.mapped());
                if (!trigger || (parts.body && parts.body->isTrigger != *trigger))
                {
                    return false;
                }
                if (*trigger && !parts.body)
                {
                    auto& body = parts.body.emplace();
                    body.type = ::RigidBodyComponent::Type::Static;
                    body.isTrigger = true;
                }
            }
        }
        return true;
    }

    template <class C> bool Decode(SerializedComponent record, C& value, EntityParts& parts)
    {
        if (!TranslateSampleFields(record, parts))
        {
            return false;
        }
        size_t applied = 0;
        Fields(value,
               [&](const char* key, auto& field)
               {
                   auto it = record.properties.find(key);
                   if (it != record.properties.end() && DecodeValue(it->second, field))
                   {
                       ++applied;
                   }
               });
        // Missing fields retain defaults for empty components and partial samples.
        // Unknown fields (including legacy SceneFile payloads) must never vanish silently.
        return applied == record.properties.size();
    }
} // namespace SparkEditor::PrefabTools::Detail
