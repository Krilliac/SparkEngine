/** @file PrefabAuthoring.h
 * @brief Single-entity .sparkprefab authoring on the editor thread, independent of ImGui.
 * The project library and document are borrowed. Work is limited to one detached template,
 * plus the document snapshots taken when committing an instance to history.
 */
#pragma once

#include "PrefabEntityFields.h"
#include "PrefabManager.h"
#include "PrefabSelectionDiff.h"
#include "Core/Reflection.h"

#include <bit>
#include <cmath>
#include <numbers>
#include <unordered_set>

namespace SparkEditor::PrefabTools
{
    namespace Detail
    {
        inline bool Reject(std::string& error, std::string reason)
        {
            error = std::move(reason);
            return false;
        }

        // Yaw * pitch * roll, the inverse of LocalDegrees. The Linux DirectX stubs
        // don't provide XMQuaternionRotationRollPitchYaw.
        inline XMFLOAT4 LocalQuaternion(const XMFLOAT3& degrees)
        {
            constexpr double half = std::numbers::pi / 360.0;
            const double sx = std::sin(degrees.x * half), cx = std::cos(degrees.x * half);
            const double sy = std::sin(degrees.y * half), cy = std::cos(degrees.y * half);
            const double sz = std::sin(degrees.z * half), cz = std::cos(degrees.z * half);
            return {static_cast<float>(sx * cy * cz + cx * sy * sz), static_cast<float>(cx * sy * cz - sx * cy * sz),
                    static_cast<float>(cx * cy * sz - sx * sy * cz), static_cast<float>(cx * cy * cz + sx * sy * sz)};
        }

        inline bool ReadTransform(const SerializedComponent* record, ::Transform& transform)
        {
            if (!record || record->properties.size() != 3)
            {
                return false;
            }
            const auto& props = record->properties;
            XMFLOAT4 rotation{};
            if (!props.contains("position") || !DecodeValue(props.at("position"), transform.position) ||
                !props.contains("scale") || !DecodeValue(props.at("scale"), transform.scale) ||
                !props.contains("rotation") || !DecodeValue(props.at("rotation"), rotation))
            {
                return false;
            }
            const auto degrees = LocalDegrees(rotation);
            if (!degrees)
            {
                return false;
            }
            transform.rotation = *degrees;
            return true;
        }

        inline bool SafeReference(const std::filesystem::path& root, std::string text)
        {
            if (text.empty())
            {
                return true;
            }
            std::replace(text.begin(), text.end(), '\\', '/');
            const auto path = AssetBrowserDetail::PathFromUtf8(text);
            return AssetBrowserDetail::SafeRelativeAssetPath(text) &&
                   text.find_first_of("*?\"<>|") == std::string::npos &&
                   !Spark::SaveFileDurability::HasUnsafePathComponents(path, true) &&
                   AssetBrowserDetail::IsConfinedAssetPath(root, root / path);
        }

        inline bool ValidateParts(const EntityParts& parts, const std::filesystem::path& root, std::string& error)
        {
            if (const auto& m = parts.mesh;
                m && (!SafeReference(root, m->meshPath) || !SafeReference(root, m->materialPath)))
            {
                return Reject(error, "Mesh and material paths must stay within the project.");
            }
            if (const auto& c = parts.camera;
                c && (c->fov <= 0 || c->fov >= 180 || c->nearPlane <= 0 || c->farPlane <= c->nearPlane))
            {
                return Reject(error, "Check the camera field of view and clipping planes.");
            }
            if (const auto& l = parts.light;
                l && (l->type < ::LightComponent::Type::Directional || l->type > ::LightComponent::Type::Spot ||
                      l->intensity < 0 || l->range <= 0 || l->spotAngle <= 0 || l->spotAngle > 180 ||
                      l->spotInnerAngle < 0 || l->spotInnerAngle > l->spotAngle || l->shadowMapResolution <= 0 ||
                      !std::has_single_bit(static_cast<unsigned>(l->shadowMapResolution))))
            {
                return Reject(error, "Check the light type, range, angles and shadow resolution.");
            }
            if (const auto& b = parts.body;
                b && (b->type < ::RigidBodyComponent::Type::Static || b->type > ::RigidBodyComponent::Type::Dynamic ||
                      (b->type == ::RigidBodyComponent::Type::Dynamic && b->mass <= 0) ||
                      b->motionQuality < ::RigidBodyComponent::MotionQuality::Discrete ||
                      b->motionQuality > ::RigidBodyComponent::MotionQuality::LinearCast || b->friction < 0 ||
                      b->restitution < 0 || b->restitution > 1 || b->angularDamping < 0 || b->linearDamping < 0))
            {
                return Reject(error, "Check the rigid body type, mass, damping and surface values.");
            }
            if (const auto& c = parts.collider;
                c && (c->shape < ::ColliderComponent::Shape::Box ||
                      c->shape > ::ColliderComponent::Shape::Heightfield || c->radius <= 0 || c->height <= 0 ||
                      c->halfExtents.x <= 0 || c->halfExtents.y <= 0 || c->halfExtents.z <= 0))
            {
                return Reject(error, "Check the collision shape and dimensions.");
            }
            if (const auto& s = parts.sprite; s && (!SafeReference(root, s->texturePath) || s->pixelsPerUnit <= 0 ||
                                                    s->textureWidth < 0 || s->textureHeight < 0))
            {
                return Reject(error, "Check the project texture path and sprite dimensions.");
            }
            if (const auto& a = parts.audio;
                a && (!SafeReference(root, a->soundName) || a->volume < 0 || a->volume > 2 || a->pitch <= 0 ||
                      a->pitch > 4 || a->minDistance < 0 || a->maxDistance < a->minDistance))
            {
                return Reject(error, "Check the sound reference, volume, pitch and distances.");
            }
            if (const auto& p = parts.particles; p && (p->emissionRate < 0 || p->lifetime <= 0 || p->startSize <= 0))
            {
                return Reject(error, "Check the emission rate, lifetime and particle size.");
            }
            return true;
        }

        /// Used for both outgoing and incoming templates. Never add an unsupported or
        /// malformed entity to the live registry, even briefly.
        inline bool Prepare(const PrefabAsset& asset, const std::filesystem::path& directory, ::Transform& transform,
                            EntityParts& parts, std::string& error)
        {
            if (!PrefabProjectFiles::SafeDirectory(directory))
            {
                return Reject(error, "Open a project with a local Prefabs folder without links.");
            }
            if (!PrefabProjectFiles::ValidName(asset.GetName()))
            {
                return Reject(error, "Use a portable prefab name without reserved characters or outer spaces.");
            }
            if (!PrefabTextFormat::Validate(asset.GetName(), asset.GetComponents(), error))
            {
                return false;
            }
            if (!ReadTransform(asset.GetComponent("Transform"), transform))
            {
                return Reject(error, "The prefab needs position, a nonzero rotation quaternion and scale.");
            }
            size_t decoded = 1;
            if (!parts.Each(
                    [&](const char* type, const char*, auto& component)
                    {
                        const auto* record = asset.GetComponent(type);
                        if (!record)
                        {
                            return true;
                        }
                        ++decoded;
                        return Decode(*record, component.emplace(), parts) ||
                               Reject(error, std::string("Unsupported or invalid fields in ") + type + ".");
                    }))
            {
                return false;
            }
            if (decoded != asset.GetComponents().size())
            {
                return Reject(error, "This prefab contains an unsupported component.");
            }
            const auto registered = [](const char* type) {
                return Spark::ComponentFactory::Get().IsRegistered(type) &&
                       Spark::TypeRegistry::Get().FindTypeByName(type);
            };
            if (!registered("Transform") || !parts.Each([&](const char*, const char* type, const auto& component)
                                                        { return !component || registered(type); }))
            {
                return Reject(error, "A component is unavailable for scene snapshots in this build.");
            }
            return ValidateParts(parts, directory.parent_path(), error);
        }

        inline std::string InstanceName(::World& world, const std::string& name)
        {
            std::unordered_set<std::string> names;
            for (const auto id : world.GetEntitiesWith<::NameComponent>())
            {
                names.insert(world.GetComponent<::NameComponent>(id)->name);
            }
            auto result = name;
            for (size_t n = 2; names.contains(result); ++n)
            {
                result = name + " " + std::to_string(n);
            }
            return result;
        }
    } // namespace Detail

    /// @brief Write the selected standalone entity as a new project asset without changing the scene or its history.
    inline bool SaveSelection(PrefabManager& manager, const EditorDocument& document, const std::string& name,
                              std::string& error)
    {
        error.clear();
        const auto* world = document.GetWorld();
        const auto id = document.GetSelectedEntity();
        if (!world || id == entt::null || document.GetSelectionCount() != 1)
        {
            return Detail::Reject(error, "Select one scene entity.");
        }
        const auto* source = world->GetComponent<::Transform>(id);
        if (!source || source->parent != entt::null || !source->children.empty())
        {
            return Detail::Reject(error, "Select a standalone entity with a transform and no parent or children.");
        }

        PrefabAsset asset(name);
        asset.AddComponent({"Transform",
                            {{"position", source->position},
                             {"rotation", Detail::LocalQuaternion(source->rotation)},
                             {"scale", source->scale}}});
        Detail::EntityParts parts;
        parts.Each(
            [&](const char* type, const char*, const auto& slot)
            {
                using Component = typename std::decay_t<decltype(slot)>::value_type;
                if (const auto* value = world->GetComponent<Component>(id))
                {
                    asset.AddComponent(Detail::Encode(type, *value));
                }
                return true;
            });

        // Count actual attached storages, including unregistered plugin types. Ignoring
        // those would produce a prefab with a silent loss of authoring data.
        size_t attached = 0;
        for (auto&& [key, storage] : world->GetRegistry().storage())
        {
            (void)key;
            if (storage.contains(id))
            {
                ++attached;
            }
        }
        if (attached != asset.GetComponents().size() + (world->GetComponent<::NameComponent>(id) ? 1u : 0u))
        {
            return Detail::Reject(error, "The selection contains an unsupported component. No prefab was saved.");
        }
        ::Transform checked;
        return Detail::Prepare(asset, manager.GetProjectPrefabDirectory(), checked, parts, error) &&
               manager.CreateProjectPrefab(std::move(asset), error);
    }

    /// @brief Insert one independently editable instance into the live world and select it as one undoable action.
    inline bool Instantiate(PrefabManager& manager, EditorDocument& document, const std::string& name,
                            std::string& error)
    {
        error.clear();
        auto* world = document.GetWorld();
        if (document.GetSelectionCount() > 1)
        {
            return Detail::Reject(error, "Select at most one object before instantiating a prefab.");
        }
        const auto* asset = manager.GetPrefab(name);
        const auto& directory = manager.GetProjectPrefabDirectory();
        if (!world || !asset || asset->GetName() != name)
        {
            return Detail::Reject(error, "Open a scene and select a prefab.");
        }
        if (!asset->GetFilePath().empty() &&
            AssetBrowserDetail::PathFromUtf8(asset->GetFilePath()).parent_path() != directory)
        {
            return Detail::Reject(error, "The selected prefab belongs to another project.");
        }

        Detail::EntityParts parts;
        ::Transform transform;
        if (!Detail::Prepare(*asset, directory, transform, parts, error))
        {
            return false;
        }
        if (parts.camera && parts.camera->isMainCamera)
        {
            for (const auto id : world->GetEntitiesWith<::Camera>())
            {
                if (world->GetComponent<::Camera>(id)->isMainCamera)
                {
                    parts.camera->isMainCamera = false;
                    break;
                }
            }
        }

        const auto before = document.Capture();
        if (before.empty())
        {
            return Detail::Reject(error, "Could not capture the scene for undo.");
        }
        const auto instanceName = Detail::InstanceName(*world, name);
        const auto created = world->CreateEntity(instanceName);
        world->AddComponent<::Transform>(created, std::move(transform));
        parts.Each(
            [&](const char*, const char*, auto& slot)
            {
                using Component = typename std::decay_t<decltype(slot)>::value_type;
                if (slot)
                {
                    world->AddComponent<Component>(created, std::move(*slot));
                }
                return true;
            });
        if (!document.RecordCreated(before, created, "Instantiate " + instanceName))
        {
            world->DestroyEntity(created);
            return Detail::Reject(error, "Could not record the prefab in scene history.");
        }
        return true;
    }
} // namespace SparkEditor::PrefabTools
