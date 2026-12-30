/**
 * @file VisualScriptDemoWorld.h
 * @brief Fail-fast builder for the visual-script demo world (script validation, spawn, rollback).
 *
 * The module shell (Main.cpp) owns one DemoWorld per load. It is kept separate
 * from the IModule so the load-rejection and rollback contract can be driven
 * directly by SparkTests against a real World and AngelScriptEngine.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#ifndef ENTT_ENTITY_FWD
namespace entt
{
    enum class entity : std::uint32_t;
}
#endif
using EntityID = entt::entity;

#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

class World;
class AngelScriptEngine;

namespace Spark
{
    class IEngineContext;
}

namespace Spark::VisualScriptDemo
{
    /// Read-only topology summary of one visual-script graph asset for the live node inspector HUD.
    struct ScriptGraphSummary
    {
        std::string className;
        std::string fileName;
        uint32_t configuredInstances{0};
        uint32_t nodeCount{0};
        uint32_t connectionCount{0};
        uint32_t variableCount{0};
        uint32_t sourceLineCount{0};
        bool hasTopology{false};
        bool hasOnStart{false};
        bool hasOnUpdate{false};
        std::string keyOperations;
    };

    /**
     * @brief Loads the five-script manifest and builds (or rolls back) the demo's 11 script entities.
     *
     * Every failure is fail-fast: it leaves no VS_ entity, no attached script
     * instance and no world bound to the script API by this builder, and it
     * records an actionable diagnostic that names the script file (and the
     * source line when the fault has one) in GetLastError().
     */
    class DemoWorld
    {
      public:
        /**
         * @param world        Live ECS world the demo entities are created in (must outlive this object).
         * @param scriptEngine Initialized AngelScript engine (must outlive this object).
         * @param context      Host context whose SDK logger (Spark::ModuleLog) receives progress and failure
         *                     lines; nullptr keeps the builder silent. GetLastError() records failures either way.
         */
        DemoWorld(World& world, AngelScriptEngine& scriptEngine, Spark::IEngineContext* context = nullptr);

        /// Destroys any entities still owned by this builder.
        ~DemoWorld();

        DemoWorld(const DemoWorld&) = delete;
        DemoWorld& operator=(const DemoWorld&) = delete;

        /**
         * @brief Select the first search root holding the complete manifest, then compile and validate every script.
         * @param searchPaths Candidate script directories, in priority order.
         * @return false (with GetLastError() set) on a missing file, compile error or bad selfEntity placeholder.
         */
        bool LoadScripts(std::span<const std::filesystem::path> searchPaths);

        /**
         * @brief Spawn all demo entities, bind each validated script to its entity and call Start().
         *
         * If the host has detached this world, restart fails without disturbing the previous scene.
         * Otherwise it destroys the previous entities and binds the world to the AngelScript API.
         * A partial demo is a failure:
         * every entity created by this call is destroyed and the world binding
         * made here is released before returning false.
         */
        bool Spawn();

        /// Yield to a host camera and recover when it leaves the world.
        void EnsureStageCamera();

        /**
         * @brief Hot-reload the five scripts from GetScriptRoot() into the running demo, keeping entity state.
         *
         * Re-reads and validates every manifest file exactly as LoadScripts()
         * does (compile, declared class, one selfEntity placeholder) before any
         * live module is touched; any failure returns false with a "<file>:<line>"
         * diagnostic in GetLastError() and changes nothing. Then each spawned
         * entity's per-entity module is recompiled from its bound new source with
         * AngelScriptEngine::HotReloadModuleFromSource(): fields carry across by
         * the engine's hot-reload state rules, Start() is not re-run, and a later
         * Spawn() uses the new sources. A new constructor that faults leaves that
         * entity without a script (engine rule R8); the others still reload and
         * the call returns false naming it. Game thread only.
         */
        bool ReloadScripts();

        /// Per-class carried/defaulted/dropped field counts and notes from the last ReloadScripts() that validated.
        const std::string& GetReloadSummary() const { return m_reloadSummary; }

        /// Detach and destroy every entity this builder created (reverse creation order), kit props included.
        void DestroyEntities();

        /// Script entities currently owned by the builder, in creation order.
        const std::vector<EntityID>& GetEntities() const { return m_entities; }

        /// Check both the host world and the lifetime tag before reading a cached entity ID.
        [[nodiscard]] bool Owns(EntityID entity) const;

        /// Script-less stage props and any camera created by the last successful Spawn().
        const std::vector<EntityID>& GetKitProps() const { return m_kitProps; }
        /// Game-thread diagnostic. Counts live owned meshes, excludes script entities and cameras, allocates nothing.
        std::size_t GetLiveKitPropCount() const;

        /// Script directory chosen by the last successful LoadScripts().
        const std::filesystem::path& GetScriptRoot() const { return m_scriptRoot; }

        /// Diagnostic for the most recent failure (empty after a success).
        const std::string& GetLastError() const { return m_lastError; }

        /// Read-only graph topology summaries in manifest order, for the live node inspector HUD.
        const std::vector<ScriptGraphSummary>& GetGraphSummaries() const { return m_graphSummaries; }

      private:
        /// Read, compile and check every manifest file under @p root; fills @p sources by class name.
        bool ReadAndValidateScripts(const std::filesystem::path& root,
                                    std::unordered_map<std::string, std::string>& sources);
        void RefreshGraphSummaries(const std::filesystem::path& root,
                                   const std::unordered_map<std::string, std::string>& sources);
        bool AttachScript(EntityID entity, const std::string& className);
        void PlaceKitProps();
        void SyncContacts();

        struct Contact
        {
            uint32_t coin{UINT32_MAX};
            uint32_t lamp{UINT32_MAX};
            bool collected{false};
        };
        std::array<Contact, 5> m_contacts{};
        uint32_t m_player{UINT32_MAX};
        void Fail(const std::string& message);

        World& m_world;
        AngelScriptEngine& m_scriptEngine;
        Spark::IEngineContext* m_context;
        std::filesystem::path m_scriptRoot;
        std::unordered_map<std::string, std::string> m_scriptSources;
        std::vector<ScriptGraphSummary> m_graphSummaries;
        std::vector<EntityID> m_entities;
        std::vector<EntityID> m_kitProps;
        // The ECS owner probes hold the only strong references after Spawn returns.
        std::weak_ptr<void> m_sceneLifetime;
        uint32_t m_stageCamera{UINT32_MAX};
        std::string m_lastError;
        std::string m_reloadSummary;
    };
} // namespace Spark::VisualScriptDemo
