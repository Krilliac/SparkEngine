/**
 * @file PrefabManager.cpp
 * @brief Implementation of the PrefabManager
 * @author Spark Engine Team
 * @date 2025
 */

#include "PrefabManager.h"
#include "PrefabComponentFields.h"
#include "PrefabProjectFiles.h"
#include "PrefabTextFormat.h"
#include <iterator>
#include "Utils/SaveFileDurability.h"
#include "Utils/ContainerUtils.h"
#include "Utils/LogMacros.h"
#include "Utils/Validate.h"
#include <algorithm>
#include <cinttypes>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <string>
#include <system_error>
#include <utility>

namespace SparkEditor
{
    namespace
    {
        std::filesystem::path PathFromUtf8(const std::string& path)
        {
            return std::u8string(reinterpret_cast<const char8_t*>(path.data()), path.size());
        }

        std::string PathToUtf8(const std::filesystem::path& path)
        {
            const std::u8string utf8 = path.u8string();
            return {reinterpret_cast<const char*>(utf8.data()), utf8.size()};
        }

        /// Bytes PrefabAsset::TryLoad would read from @p path: 0 for a missing file, a symbolic
        /// link or a file over PrefabAsset::kMaxPrefabFileBytes, which it rejects unread.
        std::uintmax_t ReadablePrefabBytes(const std::filesystem::path& path)
        {
            std::error_code error;
            if (!std::filesystem::is_regular_file(std::filesystem::symlink_status(path, error)))
            {
                return 0;
            }
            const std::uintmax_t size = std::filesystem::file_size(path, error);
            return (error || size > PrefabAsset::kMaxPrefabFileBytes) ? 0 : size;
        }
    } // namespace

    bool PrefabManager::Initialize()
    {
        SPARK_TRACE_ENTER(Spark::LogCategory::Editor);
        CreateSamplePrefabs();
        return true;
    }

    void PrefabManager::Shutdown()
    {
        m_prefabs.clear();
        m_instances.clear();
    }

    PrefabAsset* PrefabManager::CreatePrefabFromEntity(uint64_t entityId, const std::string& prefabName)
    {
        SPARK_TRACE_ENTER(Spark::LogCategory::Editor);
        if (prefabName.empty() || (m_scene && !HasValidParentChain(*m_scene, static_cast<ObjectID>(entityId))))
        {
            return nullptr;
        }
        PrefabAsset prefab(prefabName);

        // Query the scene for the entity's transform and components
        if (m_scene)
        {
            auto objectId = static_cast<ObjectID>(entityId);
            SceneObject* obj = m_scene->FindObject(objectId);
            if (obj)
            {
                // Serialize the transform
                SerializedComponent transform;
                transform.typeName = "Transform";
                transform.properties["position"] = obj->transform.position;
                transform.properties["rotation"] = obj->transform.rotation;
                transform.properties["scale"] = obj->transform.scale;
                prefab.AddComponent(transform);

                // Serialize each component attached to the entity
                auto comps = m_scene->GetObjectComponents(objectId);
                for (auto* comp : comps)
                {
                    SerializedComponent sc;
                    const char* typeName = SceneComponentTypeName(comp->type);
                    PrefabComponentFields payload;
                    std::string error;
                    if (!typeName || !EncodeSceneComponentPayload(*comp, payload, error))
                    {
                        SPARK_LOG_ERROR(Spark::LogCategory::Editor, "Cannot encode prefab component: %s",
                                        error.c_str());
                        return nullptr;
                    }
                    sc.typeName = typeName;
                    sc.properties = std::move(payload.fields);
                    sc.properties["schema"] = static_cast<int>(SCENE_COMPONENT_SCHEMA_VERSION);
                    sc.properties["enabled"] = comp->enabled;
                    prefab.AddComponent(sc);
                }
            }
            else
            {
                SPARK_LOG_WARN(Spark::LogCategory::Editor, "Entity %llu not found in scene for prefab creation",
                               static_cast<unsigned long long>(entityId));
            }
        }

        // Fallback: always include a default transform if we have nothing
        if (prefab.GetComponents().empty())
        {
            SerializedComponent transform;
            transform.typeName = "Transform";
            transform.properties["position"] = XMFLOAT3{0.0f, 0.0f, 0.0f};
            transform.properties["rotation"] = XMFLOAT4{0.0f, 0.0f, 0.0f, 1.0f};
            transform.properties["scale"] = XMFLOAT3{1.0f, 1.0f, 1.0f};
            prefab.AddComponent(transform);
        }

        std::string validationError;
        if (!PrefabTextFormat::Validate(prefabName, prefab.GetComponents(), validationError))
        {
            return nullptr;
        }
        m_prefabs[prefabName] = std::move(prefab);
        SPARK_LOG_INFO(Spark::LogCategory::Editor, "Created prefab from entity %" PRIu64 ": '%s'", entityId,
                       prefabName.c_str());
        NotifyPrefabsChanged();
        return &m_prefabs[prefabName];
    }

    PrefabAsset* PrefabManager::CreateEmptyPrefab(const std::string& name)
    {
        if (name.empty() || m_prefabs.contains(name))
        {
            return nullptr;
        }
        PrefabAsset prefab(name);

        // Add a default Transform component
        SerializedComponent transform;
        transform.typeName = "Transform";
        transform.properties["position"] = XMFLOAT3{0.0f, 0.0f, 0.0f};
        transform.properties["rotation"] = XMFLOAT4{0.0f, 0.0f, 0.0f, 1.0f};
        transform.properties["scale"] = XMFLOAT3{1.0f, 1.0f, 1.0f};
        prefab.AddComponent(transform);

        m_prefabs[name] = std::move(prefab);
        NotifyPrefabsChanged();
        return &m_prefabs[name];
    }

    uint64_t PrefabManager::InstantiatePrefab(const std::string& prefabName)
    {
        auto it = m_prefabs.find(prefabName);
        if (it == m_prefabs.end())
        {
            SPARK_LOG_WARN(Spark::LogCategory::Editor, "Cannot instantiate unknown prefab: '%s'", prefabName.c_str());
            return 0;
        }

        std::string validationError;
        if (!PrefabTextFormat::Validate(it->second.GetName(), it->second.GetComponents(), validationError))
        {
            return 0;
        }

        // Create a scene object from the prefab data
        if (m_scene)
        {
            const ObjectID newId = m_scene->GetNextObjectID();
            if (newId == INVALID_OBJECT_ID)
            {
                return 0;
            }
            SceneObject obj;
            obj.id = newId;
            obj.name = prefabName;
            obj.active = true;

            // Stage all records before publishing the object. Never leave dangling type declarations.
            std::vector<Component> records;
            for (const auto& comp : it->second.GetComponents())
            {
                if (comp.typeName == "Transform")
                {
                    auto posIt = comp.properties.find("position");
                    if (posIt != comp.properties.end())
                    {
                        if (auto* val = std::get_if<XMFLOAT3>(&posIt->second))
                        {
                            obj.transform.position = *val;
                        }
                    }
                    auto rotIt = comp.properties.find("rotation");
                    if (rotIt != comp.properties.end())
                    {
                        if (auto* val = std::get_if<XMFLOAT4>(&rotIt->second))
                        {
                            obj.transform.rotation = *val;
                        }
                    }
                    auto scaleIt = comp.properties.find("scale");
                    if (scaleIt != comp.properties.end())
                    {
                        if (auto* val = std::get_if<XMFLOAT3>(&scaleIt->second))
                        {
                            obj.transform.scale = *val;
                        }
                    }
                    continue;
                }

                ComponentType componentType = ComponentType::CUSTOM;
                if (!TryParseSceneComponentTypeName(comp.typeName, componentType))
                {
                    SPARK_LOG_WARN(Spark::LogCategory::Editor,
                                   "Prefab '%s' component '%s' has no scene component type; not attached",
                                   prefabName.c_str(), comp.typeName.c_str());
                    continue;
                }
                if (Spark::ContainerUtils::Contains(obj.componentTypes, componentType))
                {
                    return 0;
                }

                Component record;
                record.objectID = newId;
                record.type = componentType;
                std::string error;
                if (auto enabled = comp.properties.find("enabled"); enabled != comp.properties.end())
                {
                    const auto* flag = std::get_if<bool>(&enabled->second);
                    if (!flag)
                    {
                        return 0;
                    }
                    record.enabled = *flag;
                }
                if (auto schema = comp.properties.find("schema"); schema != comp.properties.end())
                {
                    const auto* version = std::get_if<int>(&schema->second);
                    PrefabComponentFields payload;
                    payload.fields = comp.properties;
                    if (!version || *version != static_cast<int>(SCENE_COMPONENT_SCHEMA_VERSION) ||
                        !DecodeSceneComponentPayload(componentType, payload, record, error))
                    {
                        return 0;
                    }
                }
                else
                {
                    // Older templates (including samples) have only partial, unversioned fields.
                    if (!InitializeDefaultSceneComponentPayload(record, error))
                    {
                        return 0;
                    }
                    PrefabComponentFields defaults;
                    if (!EncodeSceneComponentPayload(record, defaults, error))
                    {
                        return 0;
                    }
                    defaults.fields["enabled"] = record.enabled;
                    defaults.fields["schema"] = static_cast<int>(SCENE_COMPONENT_SCHEMA_VERSION);
                    for (const auto& [key, value] : comp.properties)
                    {
                        if (key.starts_with("payload."))
                        {
                            return 0;
                        }
                        std::string name = key;
                        if (componentType == ComponentType::CAMERA)
                        {
                            if (key == "fov")
                            {
                                name = "fieldOfView";
                            }
                            else if (key == "nearClip")
                            {
                                name = "nearPlane";
                            }
                            else if (key == "farClip")
                            {
                                name = "farPlane";
                            }
                        }
                        if (key == "meshPath")
                        {
                            name = "meshAssetPath";
                        }
                        if (componentType == ComponentType::COLLIDER && key == "type")
                        {
                            if (const auto* shape = std::get_if<std::string>(&value))
                            {
                                if (*shape == "Capsule")
                                {
                                    defaults.fields["payload.type"] = std::to_string(Collider::CAPSULE);
                                }
                                else if (*shape == "Box")
                                {
                                    defaults.fields["payload.type"] = std::to_string(Collider::BOX);
                                }
                            }
                            continue;
                        }
                        auto field = defaults.fields.find("payload." + name);
                        if (field != defaults.fields.end() && field->second.index() == value.index())
                        {
                            field->second = value;
                        }
                    }
                    if (!DecodeSceneComponentPayload(componentType, defaults, record, error))
                    {
                        return 0;
                    }
                }
                obj.componentTypes.push_back(componentType);
                records.push_back(std::move(record));
            }

            m_scene->components.reserve(m_scene->components.size() + records.size());
            m_scene->objects.push_back(std::move(obj));
            m_scene->components.insert(m_scene->components.end(), std::make_move_iterator(records.begin()),
                                       std::make_move_iterator(records.end()));

            SPARK_LOG_INFO(Spark::LogCategory::Editor, "Instantiated prefab '%s' as entity %llu", prefabName.c_str(),
                           (unsigned long long)newId);
            // The scene allocates the lowest unused ID. A deleted object's stale overrides
            // must never migrate to a new instance that reuses the same ID.
            UnregisterInstance(newId);
            RegisterInstance(newId, prefabName);
            return newId;
        }

        // Fallback if no scene is set: use a counter
        static uint64_t nextFallbackId = 1000;
        uint64_t entityId = nextFallbackId++;
        SPARK_LOG_INFO(Spark::LogCategory::Editor, "Instantiated prefab '%s' as entity %llu (no scene)",
                       prefabName.c_str(), static_cast<unsigned long long>(entityId));
        RegisterInstance(entityId, prefabName);
        return entityId;
    }

    bool PrefabManager::SavePrefab(const std::string& name, const std::string& directory)
    {
        SPARK_TRACE_ENTER(Spark::LogCategory::Editor);
        auto it = m_prefabs.find(name);
        if (it == m_prefabs.end())
        {
            return false;
        }
        if (it->second.GetName() != name || !PrefabProjectFiles::ValidName(name))
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Editor,
                            "Prefab '%s' was not saved: its name is not a valid file name (no '/', '\\', ':', "
                            "control characters, '.' or '..'). Rename the prefab and save again",
                            name.c_str());
            return false;
        }

        const std::string fileName = name + ".sparkprefab";
        if (!directory.empty())
        {
            return it->second.Save(directory + "/" + fileName);
        }
        if (m_projectPrefabDirectory.empty())
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Editor,
                            "Prefab '%s' was not saved: no project is open. Open a project; prefabs are saved to "
                            "its Prefabs directory",
                            name.c_str());
            return false;
        }
        if (it->second.GetFilePath().empty())
        {
            std::string error;
            if (!PrefabProjectFiles::SaveNew(it->second, m_projectPrefabDirectory, error))
            {
                SPARK_LOG_ERROR(Spark::LogCategory::Editor, "Cannot save prefab '%s': %s", name.c_str(), error.c_str());
                return false;
            }
            return true;
        }

        // A loaded asset can update only its own project file. A mismatched embedded
        // name must never make Save overwrite a different prefab, even after a switch.
        const auto target = m_projectPrefabDirectory / PathFromUtf8(fileName);
        if (!PrefabProjectFiles::SafeDirectory(m_projectPrefabDirectory) ||
            Spark::SaveFileDurability::IsLinkOrReparsePoint(target) ||
            AssetBrowserDetail::PathFromUtf8(it->second.GetFilePath()) != target)
        {
            return false;
        }
        return it->second.Save(it->second.GetFilePath());
    }

    bool PrefabManager::CreateProjectPrefab(PrefabAsset prefab, std::string& error)
    {
        error.clear();
        const auto name = prefab.GetName();
        if (m_prefabs.contains(name))
        {
            error = "A prefab with that name is already loaded.";
            return false;
        }
        if (!PrefabProjectFiles::SaveNew(prefab, m_projectPrefabDirectory, error))
        {
            return false;
        }
        m_prefabs.emplace(name, std::move(prefab));
        NotifyPrefabsChanged();
        return true;
    }

    size_t PrefabManager::OpenProjectPrefabs(std::filesystem::path directory, std::vector<std::string>& diagnostics)
    {
        Shutdown();
        Initialize();
        SetProjectPrefabDirectory(std::move(directory));
        return LoadProjectPrefabs(diagnostics);
    }

    void PrefabManager::SetProjectPrefabDirectory(std::filesystem::path directory)
    {
        if (!directory.empty())
        {
            std::error_code ec;
            directory = std::filesystem::absolute(directory, ec).lexically_normal();
            if (ec)
            {
                directory.clear();
            }
        }
        if (directory != m_projectPrefabDirectory && !m_projectPrefabDirectory.empty())
        {
            // Retain pending edits, but don't offer clean files from a previous project.
            std::erase_if(m_prefabs, [](const auto& entry)
                          { return !entry.second.GetFilePath().empty() && !entry.second.IsModified(); });
            std::erase_if(m_instances,
                          [this](const auto& instance) { return !m_prefabs.contains(instance.sourcePrefabName); });
        }
        m_projectPrefabDirectory = std::move(directory);
    }

    size_t PrefabManager::LoadProjectPrefabs(std::vector<std::string>& diagnostics)
    {
        SPARK_TRACE_ENTER(Spark::LogCategory::Editor);
        std::error_code error;
        if (!PrefabProjectFiles::SafeDirectory(m_projectPrefabDirectory) ||
            !std::filesystem::is_directory(m_projectPrefabDirectory, error))
        {
            return 0; // no project open, or a project without prefabs
        }

        // The project is untrusted, so the listing is bounded too: a directory of millions of
        // prefab files must not become millions of loads (or diagnostics).
        std::vector<std::filesystem::path> files;
        bool tooManyFiles = false;
        for (std::filesystem::directory_iterator entry(m_projectPrefabDirectory, error), end; !error && entry != end;
             entry.increment(error))
        {
            // `.sparkprefab.bak` and `.sparkprefab.tmp` siblings have other extensions. Symbolic
            // links are kept so TryLoad names them in its rejection instead of dropping them silently.
            std::error_code typeError;
            const std::filesystem::file_status status = entry->symlink_status(typeError);
            if (typeError || entry->path().extension() != ".sparkprefab" ||
                !(std::filesystem::is_regular_file(status) || std::filesystem::is_symlink(status)))
            {
                continue;
            }
            if (files.size() == kMaxProjectPrefabFiles)
            {
                tooManyFiles = true;
                break;
            }
            files.push_back(entry->path());
        }
        if (error)
        {
            diagnostics.push_back("Could not list every project prefab in '" + PathToUtf8(m_projectPrefabDirectory) +
                                  "': " + error.message());
        }
        if (tooManyFiles)
        {
            diagnostics.push_back("'" + PathToUtf8(m_projectPrefabDirectory) + "' holds more than " +
                                  std::to_string(kMaxProjectPrefabFiles) + " prefab files; only the first " +
                                  std::to_string(kMaxProjectPrefabFiles) + " listed were considered");
        }
        std::sort(files.begin(), files.end());

        // Charge each file with every byte its load may read, the `.bak` included, so a sweep of
        // small damaged primaries cannot pull in large backups past the budget. budgetUsed never
        // exceeds kMaxProjectPrefabBytes, so the subtraction below cannot wrap.
        std::uintmax_t budgetUsed = 0;
        size_t overBudget = 0;
        size_t loaded = 0;
        for (const auto& file : files)
        {
            const std::uintmax_t cost =
                ReadablePrefabBytes(file) + ReadablePrefabBytes(Spark::SaveFileDurability::BackupPathFor(file));
            if (cost > kMaxProjectPrefabBytes - budgetUsed)
            {
                ++overBudget;
                continue;
            }
            budgetUsed += cost;

            std::string loadError;
            if (LoadPrefab(PathToUtf8(file), &loadError))
            {
                ++loaded;
            }
            if (!loadError.empty())
            {
                diagnostics.push_back(std::move(loadError));
            }
        }
        if (overBudget > 0)
        {
            diagnostics.push_back(std::to_string(overBudget) + " prefab file(s) in '" +
                                  PathToUtf8(m_projectPrefabDirectory) + "' were not loaded: together the project's " +
                                  "prefabs exceed the " + std::to_string(kMaxProjectPrefabBytes) + "-byte load budget");
        }
        return loaded;
    }

    PrefabAsset* PrefabManager::LoadPrefab(const std::string& filePath, std::string* error)
    {
        SPARK_TRACE_ENTER(Spark::LogCategory::Editor);
        PrefabAsset prefab;
        std::string loadError;
        const bool loaded = PrefabAsset::TryLoad(filePath, prefab, loadError);
        if (error)
        {
            *error = loadError;
        }
        if (!loaded)
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Editor, "%s", loadError.c_str());
            return nullptr;
        }

        std::string name = prefab.GetName();
        if (const auto previous = m_prefabs.find(name); previous != m_prefabs.end() && previous->second.IsModified())
        {
            const auto warning = "Kept unsaved edits to '" + name + "'. Save them before loading " + filePath;
            if (error)
            {
                *error = warning;
            }
            SPARK_LOG_WARN(Spark::LogCategory::Editor, "%s", warning.c_str());
            return nullptr;
        }
        m_prefabs[name] = std::move(prefab);
        NotifyPrefabsChanged();
        return &m_prefabs[name];
    }

    bool PrefabManager::DeletePrefab(const std::string& name)
    {
        auto it = m_prefabs.find(name);
        if (it == m_prefabs.end())
        {
            return false;
        }

        m_prefabs.erase(it);

        // Remove all instances of this prefab
        m_instances.erase(std::remove_if(m_instances.begin(), m_instances.end(),
                                         [&](const PrefabInstance& inst) { return inst.sourcePrefabName == name; }),
                          m_instances.end());

        NotifyPrefabsChanged();
        return true;
    }

    PrefabAsset* PrefabManager::GetPrefab(const std::string& name)
    {
        auto it = m_prefabs.find(name);
        return (it != m_prefabs.end()) ? &it->second : nullptr;
    }

    const PrefabAsset* PrefabManager::GetPrefab(const std::string& name) const
    {
        auto it = m_prefabs.find(name);
        return (it != m_prefabs.end()) ? &it->second : nullptr;
    }

    std::vector<std::string> PrefabManager::GetPrefabNames() const
    {
        std::vector<std::string> names;
        names.reserve(m_prefabs.size());
        for (const auto& [name, prefab] : m_prefabs)
        {
            names.push_back(name);
        }
        std::sort(names.begin(), names.end());
        return names;
    }


    void PrefabManager::NotifyPrefabsChanged()
    {
        if (m_onPrefabsChanged)
        {
            m_onPrefabsChanged();
        }
    }

    void PrefabManager::CreateSamplePrefabs()
    {
        // FPS Player prefab
        {
            PrefabAsset player("FPS Player");
            SerializedComponent transform;
            transform.typeName = "Transform";
            transform.properties["position"] = XMFLOAT3{0.0f, 1.8f, 0.0f};
            transform.properties["rotation"] = XMFLOAT4{0.0f, 0.0f, 0.0f, 1.0f};
            transform.properties["scale"] = XMFLOAT3{1.0f, 1.0f, 1.0f};
            player.AddComponent(transform);

            SerializedComponent camera;
            camera.typeName = "Camera";
            camera.properties["fov"] = 90.0f;
            camera.properties["nearClip"] = 0.1f;
            camera.properties["farClip"] = 1000.0f;
            player.AddComponent(camera);

            SerializedComponent rigidbody;
            rigidbody.typeName = "RigidBody";
            rigidbody.properties["mass"] = 80.0f;
            rigidbody.properties["isKinematic"] = false;
            player.AddComponent(rigidbody);

            SerializedComponent collider;
            collider.typeName = "Collider";
            collider.properties["type"] = std::string("Capsule");
            collider.properties["height"] = 1.8f;
            collider.properties["radius"] = 0.4f;
            player.AddComponent(collider);

            player.SetModified(false);
            m_prefabs["FPS Player"] = std::move(player);
        }

        // Point Light prefab
        {
            PrefabAsset light("Point Light");
            SerializedComponent transform;
            transform.typeName = "Transform";
            transform.properties["position"] = XMFLOAT3{0.0f, 3.0f, 0.0f};
            transform.properties["rotation"] = XMFLOAT4{0.0f, 0.0f, 0.0f, 1.0f};
            transform.properties["scale"] = XMFLOAT3{1.0f, 1.0f, 1.0f};
            light.AddComponent(transform);

            SerializedComponent lightComp;
            lightComp.typeName = "Light";
            lightComp.properties["color"] = XMFLOAT3{1.0f, 0.95f, 0.8f};
            lightComp.properties["intensity"] = 1.0f;
            lightComp.properties["range"] = 10.0f;
            lightComp.properties["castShadows"] = true;
            light.AddComponent(lightComp);

            light.SetModified(false);
            m_prefabs["Point Light"] = std::move(light);
        }

        // Weapon Pickup prefab
        {
            PrefabAsset pickup("Weapon Pickup");
            SerializedComponent transform;
            transform.typeName = "Transform";
            transform.properties["position"] = XMFLOAT3{0.0f, 0.5f, 0.0f};
            transform.properties["rotation"] = XMFLOAT4{0.0f, 0.0f, 0.0f, 1.0f};
            transform.properties["scale"] = XMFLOAT3{0.5f, 0.5f, 0.5f};
            pickup.AddComponent(transform);

            SerializedComponent mesh;
            mesh.typeName = "MeshRenderer";
            mesh.properties["meshPath"] = std::string("Models/WeaponPickup.fbx");
            mesh.properties["castShadows"] = true;
            pickup.AddComponent(mesh);

            SerializedComponent collider;
            collider.typeName = "Collider";
            collider.properties["type"] = std::string("Box");
            collider.properties["isTrigger"] = true;
            pickup.AddComponent(collider);

            pickup.SetModified(false);
            m_prefabs["Weapon Pickup"] = std::move(pickup);
        }

        // Crate prefab
        {
            PrefabAsset crate("Crate");
            SerializedComponent transform;
            transform.typeName = "Transform";
            transform.properties["position"] = XMFLOAT3{0.0f, 0.5f, 0.0f};
            transform.properties["rotation"] = XMFLOAT4{0.0f, 0.0f, 0.0f, 1.0f};
            transform.properties["scale"] = XMFLOAT3{1.0f, 1.0f, 1.0f};
            crate.AddComponent(transform);

            SerializedComponent mesh;
            mesh.typeName = "MeshRenderer";
            mesh.properties["meshPath"] = std::string("Models/Crate.fbx");
            mesh.properties["castShadows"] = true;
            crate.AddComponent(mesh);

            SerializedComponent rigidbody;
            rigidbody.typeName = "RigidBody";
            rigidbody.properties["mass"] = 25.0f;
            rigidbody.properties["isKinematic"] = false;
            crate.AddComponent(rigidbody);

            SerializedComponent collider;
            collider.typeName = "Collider";
            collider.properties["type"] = std::string("Box");
            collider.properties["isTrigger"] = false;
            crate.AddComponent(collider);

            crate.SetModified(false);
            m_prefabs["Crate"] = std::move(crate);
        }
    }

} // namespace SparkEditor
