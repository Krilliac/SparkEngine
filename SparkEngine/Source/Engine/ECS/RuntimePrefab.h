/**
 * @file RuntimePrefab.h
 * @brief Runtime prefab system for data-driven entity templates with serialization
 * @author Spark Engine Team
 * @date 2026
 *
 * Provides reusable entity templates (prefabs) that can be registered, cloned,
 * serialized, and instantiated at runtime. Each prefab holds a list of component
 * descriptors with string key-value properties. A global PrefabRegistry manages
 * lookup by name or numeric ID and handles spawning via the ECS.
 *
 * ## Architecture
 * ```
 * PrefabRegistry (singleton)
 *   ├── m_prefabs          (ID -> unique_ptr<RuntimePrefab>)
 *   ├── m_nameIndex        (name -> ID for fast lookup)
 *   └── SpawnEntity()      (creates ECS entity from prefab definition)
 *
 * RuntimePrefab (value object, one per template)
 *   ├── m_components       (ordered list of PrefabComponentData)
 *   ├── m_parent           (optional parent for nested prefabs)
 *   └── Serialize/Deserialize via BinaryWriter/BinaryReader
 * ```
 *
 * ## Usage
 * @code
 *   auto prefab = std::make_unique<Spark::ECS::RuntimePrefab>("EnemyGuard");
 *   prefab->AddComponent("Transform", {{"posX", "0"}, {"posY", "0"}});
 *   prefab->AddComponent("MeshRenderer", {{"mesh", "guard.fbx"}});
 *
 *   auto& registry = Spark::ECS::PrefabRegistry::GetInstance();
 *   uint32_t id = registry.RegisterPrefab(std::move(prefab));
 *   uint32_t entity = registry.SpawnEntity(id);
 * @endcode
 *
 * @see EntityArchetype.h, Components.h, Serializer.h
 */

#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <fstream>
#include <functional>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

// Full include required: the inline Serialize / Deserialize method
// bodies below call BinaryWriter / BinaryReader methods directly, so
// forward declarations are not sufficient.
#include "Utils/Serializer.h"

namespace Spark::ECS
{

    // =========================================================================
    // Data Structures
    // =========================================================================

    /**
     * @brief Serialized component descriptor within a prefab.
     *
     * Stores the component type name and a flat map of string properties.
     * The spawning code interprets these properties to configure real
     * ECS components on the newly created entity.
     */
    struct PrefabComponentData
    {
        std::string typeName; ///< Component type (e.g. "Transform", "MeshRenderer")

        /** @brief Property key-value pairs (e.g. {"posX", "10.0"}). */
        std::unordered_map<std::string, std::string> properties;
    };

    // =========================================================================
    // RuntimePrefab
    // =========================================================================

    /**
     * @class RuntimePrefab
     * @brief A reusable entity template holding component descriptors.
     *
     * Not a singleton — one instance per prefab definition. Supports nesting
     * via SetParent(), cloning, and binary serialization.
     */
    class RuntimePrefab
    {
      public:
        /**
         * @brief Construct a prefab with a logical name.
         * @param name Unique prefab name.
         */
        explicit RuntimePrefab(std::string name) : m_name(std::move(name)) {}

        // -----------------------------------------------------------------
        // Component management
        // -----------------------------------------------------------------

        /**
         * @brief Add a component descriptor to the prefab.
         * @param typeName Component type name.
         * @param properties Key-value properties for the component.
         */
        void AddComponent(std::string typeName, std::unordered_map<std::string, std::string> properties)
        {
            PrefabComponentData data;
            data.typeName = std::move(typeName);
            data.properties = std::move(properties);
            m_components.push_back(std::move(data));
        }

        /**
         * @brief Remove the first component matching the given type name.
         * @param typeName Component type to remove.
         * @return True if a component was found and removed.
         */
        bool RemoveComponent(const std::string& typeName)
        {
            auto it = std::find_if(m_components.begin(), m_components.end(),
                                   [&](const PrefabComponentData& c) { return c.typeName == typeName; });
            if (it != m_components.end())
            {
                m_components.erase(it);
                return true;
            }
            return false;
        }

        /**
         * @brief Check whether the prefab contains a component of the given type.
         * @param typeName Component type to search for.
         * @return True if present.
         */
        [[nodiscard]] bool HasComponent(const std::string& typeName) const
        {
            return std::any_of(m_components.begin(), m_components.end(),
                               [&](const PrefabComponentData& c) { return c.typeName == typeName; });
        }

        /** @brief Get the ordered list of component descriptors. */
        [[nodiscard]] const std::vector<PrefabComponentData>& GetComponents() const { return m_components; }

        /**
         * @brief Collect effective components including inherited parent prefab descriptors.
         *
         * Parent components are applied root-first; child components of the same type
         * override matching property keys and append new keys. Guarded against cyclic
         * parent chains (maximum hierarchy depth 32).
         */
        [[nodiscard]] std::vector<PrefabComponentData> GetEffectiveComponents() const
        {
            constexpr size_t kMaxParentDepth = 32;
            std::array<const RuntimePrefab*, kMaxParentDepth> lineage{};
            size_t lineageCount = 0;
            const RuntimePrefab* cursor = this;
            while (cursor != nullptr && lineageCount < kMaxParentDepth)
            {
                bool seen = false;
                for (size_t i = 0; i < lineageCount; ++i)
                {
                    if (lineage[i] == cursor)
                    {
                        seen = true;
                        break;
                    }
                }
                if (seen)
                {
                    break;
                }
                lineage[lineageCount++] = cursor;
                cursor = cursor->m_parent;
            }

            std::vector<PrefabComponentData> merged;
            for (size_t idx = lineageCount; idx > 0; --idx)
            {
                for (const auto& comp : lineage[idx - 1]->m_components)
                {
                    auto existing = std::find_if(merged.begin(), merged.end(), [&](const PrefabComponentData& c)
                                                 { return c.typeName == comp.typeName; });
                    if (existing != merged.end())
                    {
                        for (const auto& [k, v] : comp.properties)
                        {
                            existing->properties[k] = v;
                        }
                    }
                    else
                    {
                        merged.push_back(comp);
                    }
                }
            }
            return merged;
        }

        /** @brief Get the prefab name. */
        [[nodiscard]] std::string_view GetName() const { return m_name; }

        // -----------------------------------------------------------------
        // Nesting
        // -----------------------------------------------------------------

        /**
         * @brief Set a parent prefab for inheritance / nesting.
         * @param parent Non-owning pointer to the parent prefab (may be nullptr).
         */
        void SetParent(const RuntimePrefab* parent) { m_parent = parent; }

        /** @brief Get the parent prefab, or nullptr if none. */
        [[nodiscard]] const RuntimePrefab* GetParent() const { return m_parent; }

        // -----------------------------------------------------------------
        // Cloning
        // -----------------------------------------------------------------

        /**
         * @brief Create a deep copy of this prefab.
         * @return A new RuntimePrefab with the same name, components, and parent link.
         */
        [[nodiscard]] std::unique_ptr<RuntimePrefab> Clone() const
        {
            auto copy = std::make_unique<RuntimePrefab>(m_name);
            copy->m_components = m_components;
            copy->m_parent = m_parent;
            return copy;
        }

        // -----------------------------------------------------------------
        // Serialization
        // -----------------------------------------------------------------

        /**
         * @brief Write the prefab to a binary stream with a file header.
         * @param writer BinaryWriter to write into.
         */
        void Serialize(BinaryWriter& writer) const;

        /**
         * @brief Read a prefab from a binary stream, validating the header.
         *
         * Rejects a wrong magic, any version other than PrefabFileHeader::kVersion (a newer
         * writer's layout cannot be read by this build) and a truncated stream.
         *
         * @param reader BinaryReader to read from.
         * @param error Optional actionable diagnostic, cleared on success.
         * @return true when the prefab was replaced; false leaves this prefab untouched.
         */
        [[nodiscard]] bool Deserialize(BinaryReader& reader, std::string* error = nullptr);

      private:
        std::string m_name;                            ///< Unique prefab name.
        std::vector<PrefabComponentData> m_components; ///< Ordered component descriptors.
        const RuntimePrefab* m_parent = nullptr;       ///< Optional parent (non-owning).
    };

    // =========================================================================
    // Serialization (inline, depends on BinaryWriter/BinaryReader API)
    // =========================================================================

    /**
     * @brief Simple asset file header written before prefab data.
     */
    struct PrefabFileHeader
    {
        static constexpr uint32_t kMagic = 0x50524642; ///< "PRFB"
        static constexpr uint32_t kVersion = 1;
    };

    inline void RuntimePrefab::Serialize(BinaryWriter& writer) const
    {
        writer.Write<uint32_t>(PrefabFileHeader::kMagic);
        writer.Write<uint32_t>(PrefabFileHeader::kVersion);

        writer.WriteString(m_name);
        writer.Write<uint32_t>(static_cast<uint32_t>(m_components.size()));
        for (const auto& comp : m_components)
        {
            writer.WriteString(comp.typeName);
            writer.Write<uint32_t>(static_cast<uint32_t>(comp.properties.size()));
            for (const auto& [key, value] : comp.properties)
            {
                writer.WriteString(key);
                writer.WriteString(value);
            }
        }
    }

    inline bool RuntimePrefab::Deserialize(BinaryReader& reader, std::string* error)
    {
        if (error)
        {
            error->clear();
        }
        const auto reject = [error](std::string message)
        {
            if (error)
            {
                *error = std::move(message);
            }
            return false;
        };
        const uint32_t magic = reader.Read<uint32_t>();
        const uint32_t version = reader.Read<uint32_t>();
        if (reader.HasError())
        {
            return reject("Runtime prefab header is truncated; restore a complete prefab file.");
        }
        if (magic != PrefabFileHeader::kMagic)
        {
            return reject("Runtime prefab magic " + std::to_string(magic) +
                          " is invalid; expected PRFB (0x50524642). Open a runtime prefab file.");
        }
        if (version != PrefabFileHeader::kVersion)
        {
            return reject("Runtime prefab format version " + std::to_string(version) +
                          " is unsupported; this build reads and writes version " +
                          std::to_string(PrefabFileHeader::kVersion) +
                          ". Open the file with a SparkEngine build that supports its version.");
        }

        std::string name = reader.ReadString();
        const uint32_t compCount = reader.Read<uint32_t>();
        std::vector<PrefabComponentData> components;
        // The count is untrusted: stop at the first failed read instead of reserving or
        // looping over a corrupt value.
        for (uint32_t i = 0; i < compCount && !reader.HasError(); ++i)
        {
            PrefabComponentData comp;
            comp.typeName = reader.ReadString();
            const uint32_t propCount = reader.Read<uint32_t>();
            for (uint32_t j = 0; j < propCount && !reader.HasError(); ++j)
            {
                std::string key = reader.ReadString();
                std::string value = reader.ReadString();
                comp.properties[std::move(key)] = std::move(value);
            }
            components.push_back(std::move(comp));
        }
        if (reader.HasError())
        {
            return reject("Runtime prefab payload is truncated or malformed; restore a complete prefab file.");
        }

        m_name = std::move(name);
        m_components = std::move(components);
        return true;
    }

    // =========================================================================
    // PrefabRegistry
    // =========================================================================

    /**
     * @class PrefabRegistry
     * @brief Singleton registry that stores, retrieves, and spawns prefabs.
     *
     * Prefabs are registered with unique auto-incremented IDs and can be
     * looked up by either ID or name. SpawnEntity creates a new ECS entity
     * from a prefab definition.
     */
    class PrefabRegistry
    {
      public:
        /** @brief Get the singleton instance. */
        static PrefabRegistry& GetInstance()
        {
            static PrefabRegistry s;
            return s;
        }

        // -----------------------------------------------------------------
        // Registration
        // -----------------------------------------------------------------

        /**
         * @brief Register a prefab and take ownership.
         * @param prefab The prefab to register (moved).
         * @return Auto-assigned prefab ID.
         */
        uint32_t RegisterPrefab(std::unique_ptr<RuntimePrefab> prefab)
        {
            if (!prefab)
            {
                return 0;
            }

            uint32_t id = m_nextId++;
            std::string name(prefab->GetName());
            m_prefabs[id] = std::move(prefab);
            m_nameIndex[name] = id;
            return id;
        }

        // -----------------------------------------------------------------
        // Lookup
        // -----------------------------------------------------------------

        /**
         * @brief Retrieve a prefab by numeric ID.
         * @param id Prefab ID from RegisterPrefab().
         * @return Const pointer to the prefab, or nullptr.
         */
        [[nodiscard]] const RuntimePrefab* GetPrefab(uint32_t id) const
        {
            auto it = m_prefabs.find(id);
            return (it != m_prefabs.end()) ? it->second.get() : nullptr;
        }

        /**
         * @brief Retrieve a prefab by name.
         * @param name Prefab name.
         * @return Const pointer to the prefab, or nullptr.
         */
        [[nodiscard]] const RuntimePrefab* GetPrefab(std::string_view name) const
        {
            std::string key(name);
            auto it = m_nameIndex.find(key);
            if (it == m_nameIndex.end())
            {
                return nullptr;
            }
            return GetPrefab(it->second);
        }

        /**
         * @brief Remove a prefab by ID.
         * @param id Prefab ID to remove.
         * @return True if the prefab existed and was removed.
         */
        bool RemovePrefab(uint32_t id)
        {
            auto it = m_prefabs.find(id);
            if (it == m_prefabs.end())
            {
                return false;
            }

            // Remove from name index
            std::string name(it->second->GetName());
            m_nameIndex.erase(name);
            m_prefabs.erase(it);
            return true;
        }

        // -----------------------------------------------------------------
        // Spawning
        // -----------------------------------------------------------------

        /**
         * @brief Spawn a new ECS entity from a prefab ID.
         * @param prefabId Prefab to instantiate.
         * @return Entity ID (0 if prefab not found).
         */
        uint32_t SpawnEntity(uint32_t prefabId)
        {
            const auto* prefab = GetPrefab(prefabId);
            if (!prefab)
            {
                return 0;
            }
            return SpawnFromPrefab(*prefab);
        }

        /**
         * @brief Spawn a new ECS entity from a prefab name.
         * @param prefabName Prefab to instantiate.
         * @return Entity ID (0 if prefab not found).
         */
        uint32_t SpawnEntity(std::string_view prefabName)
        {
            const auto* prefab = GetPrefab(prefabName);
            if (!prefab)
            {
                return 0;
            }
            return SpawnFromPrefab(*prefab);
        }

        // -----------------------------------------------------------------
        // Queries
        // -----------------------------------------------------------------

        /** @brief Number of registered prefabs. */
        [[nodiscard]] uint32_t GetRegisteredCount() const { return static_cast<uint32_t>(m_prefabs.size()); }

        /** @brief Get the names of all registered prefabs. */
        [[nodiscard]] std::vector<std::string_view> GetAllPrefabNames() const
        {
            std::vector<std::string_view> names;
            names.reserve(m_prefabs.size());
            for (const auto& [id, prefab] : m_prefabs)
            {
                names.push_back(prefab->GetName());
            }
            return names;
        }

        /// Callback invoked by SpawnEntity to materialize an ECS entity in the active World.
        /// Receives the prefab name and effective (parent-merged) component descriptors, and
        /// returns the spawned entity ID (or std::nullopt to fall back to the standalone ID counter).
        using SpawnHandler =
            std::function<std::optional<uint32_t>(std::string_view, const std::vector<PrefabComponentData>&)>;

        /** @brief Bind or clear the ECS World spawn callback. */
        void SetSpawnHandler(SpawnHandler handler) { m_spawnHandler = std::move(handler); }

        // -----------------------------------------------------------------
        // File I/O
        // -----------------------------------------------------------------

        static constexpr uint32_t kRegistryMagic = 0x50525247; ///< "PRRG"
        static constexpr uint32_t kRegistryVersion = 1;

        /**
         * @brief Save all registered prefabs to a binary file in deterministic ID order.
         * @param path Output file path.
         */
        void SaveToFile(std::string_view path) const
        {
            if (path.empty())
            {
                return;
            }

            std::vector<uint32_t> sortedIds;
            sortedIds.reserve(m_prefabs.size());
            for (const auto& [id, prefab] : m_prefabs)
            {
                if (prefab)
                {
                    sortedIds.push_back(id);
                }
            }
            std::sort(sortedIds.begin(), sortedIds.end());

            BinaryWriter writer;
            writer.Write<uint32_t>(kRegistryMagic);
            writer.Write<uint32_t>(kRegistryVersion);
            writer.Write<uint32_t>(static_cast<uint32_t>(sortedIds.size()));
            for (uint32_t id : sortedIds)
            {
                m_prefabs.at(id)->Serialize(writer);
            }

            std::ofstream out(std::string(path), std::ios::binary | std::ios::trunc);
            if (!out.is_open())
            {
                return;
            }
            const auto& bytes = writer.GetBuffer();
            if (!bytes.empty())
            {
                out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
            }
        }

        /**
         * @brief Load prefabs from a binary file (either a multi-prefab PRRG archive or a single PRFB asset).
         * @param path Input file path.
         */
        void LoadFromFile(std::string_view path)
        {
            if (path.empty())
            {
                return;
            }

            std::ifstream in(std::string(path), std::ios::binary | std::ios::ate);
            if (!in.is_open())
            {
                return;
            }
            const std::streamoff fileSize = in.tellg();
            if (fileSize < 8)
            {
                return;
            }
            in.seekg(0, std::ios::beg);

            std::vector<uint8_t> bytes(static_cast<size_t>(fileSize));
            if (!in.read(reinterpret_cast<char*>(bytes.data()), fileSize))
            {
                return;
            }

            BinaryReader reader(bytes);
            const uint32_t magic = reader.Read<uint32_t>();
            if (reader.HasError())
            {
                return;
            }

            if (magic == PrefabFileHeader::kMagic)
            {
                // Single-prefab PRFB stream: rewind and deserialize one RuntimePrefab.
                BinaryReader singleReader(bytes);
                auto prefab = std::make_unique<RuntimePrefab>("LoadedPrefab");
                if (prefab->Deserialize(singleReader))
                {
                    if (auto existingIt = m_nameIndex.find(std::string(prefab->GetName()));
                        existingIt != m_nameIndex.end())
                    {
                        RemovePrefab(existingIt->second);
                    }
                    RegisterPrefab(std::move(prefab));
                }
                return;
            }

            const uint32_t version = reader.Read<uint32_t>();
            const uint32_t count = reader.Read<uint32_t>();
            if (reader.HasError() || magic != kRegistryMagic || version != kRegistryVersion)
            {
                return;
            }

            std::vector<std::unique_ptr<RuntimePrefab>> staged;
            for (uint32_t i = 0; i < count; ++i)
            {
                auto prefab = std::make_unique<RuntimePrefab>("");
                if (!prefab->Deserialize(reader))
                {
                    return;
                }
                staged.push_back(std::move(prefab));
            }

            for (auto& prefab : staged)
            {
                if (auto existingIt = m_nameIndex.find(std::string(prefab->GetName())); existingIt != m_nameIndex.end())
                {
                    RemovePrefab(existingIt->second);
                }
                RegisterPrefab(std::move(prefab));
            }
        }

        // -----------------------------------------------------------------
        // Console
        // -----------------------------------------------------------------

        /** @brief Human-readable status for the engine console. */
        [[nodiscard]] std::string Console_GetStatus() const
        {
            std::ostringstream oss;
            oss << "[PrefabRegistry] prefabs=" << m_prefabs.size();
            for (const auto& [id, prefab] : m_prefabs)
            {
                oss << "\n  [" << id << "] " << prefab->GetName() << " (" << prefab->GetComponents().size()
                    << " components)";
            }
            return oss.str();
        }

      private:
        PrefabRegistry() = default;
        PrefabRegistry(const PrefabRegistry&) = delete;
        PrefabRegistry& operator=(const PrefabRegistry&) = delete;

        /**
         * @brief Internal spawn helper — creates entity from effective prefab components.
         * @param prefab The prefab to instantiate.
         * @return Assigned entity ID.
         */
        uint32_t SpawnFromPrefab(const RuntimePrefab& prefab)
        {
            const std::vector<PrefabComponentData> effective = prefab.GetEffectiveComponents();
            if (m_spawnHandler)
            {
                if (const auto spawnedId = m_spawnHandler(prefab.GetName(), effective))
                {
                    return *spawnedId;
                }
            }
            return m_nextEntityId++;
        }

        std::unordered_map<uint32_t, std::unique_ptr<RuntimePrefab>> m_prefabs; ///< ID -> prefab.
        std::unordered_map<std::string, uint32_t> m_nameIndex;                  ///< Name -> ID.
        SpawnHandler m_spawnHandler;                                            ///< Optional active World spawner.
        uint32_t m_nextId = 1;                                                  ///< Next auto-assigned prefab ID.
        uint32_t m_nextEntityId = 1000; ///< Standalone fallback entity ID counter.
    };

} // namespace Spark::ECS
