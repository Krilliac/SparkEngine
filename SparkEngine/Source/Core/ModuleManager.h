/**
 * @file ModuleManager.h
 * @brief Multi-module loader and lifecycle manager
 *
 * ModuleManager replaces GameModuleLoader with support for loading multiple
 * game/gameplay modules simultaneously. Each module is a DLL exporting the
 * mandatory SparkGetModuleCompatibility C descriptor followed by
 * CreateModule()/DestroyModule() (new API) or CreateGameModule()/
 * DestroyGameModule() (legacy API — wrapped via adapter).
 *
 * Modules are loaded from:
 *   1. A spark.modules.json manifest file
 *   2. A directory scan (fallback)
 *   3. Individual paths via LoadModule()
 *
 * Modules are initialized in load-order and shut down in reverse order.
 */

#pragma once

#include "Spark/IModule.h"
#include "Spark/IEngineContext.h"
#include "Core/Contracts.h"
#include "Core/ModuleSidecar.h"
#include <cstdint>
#include <atomic>
#include <string>
#include <string_view>
#include <vector>
#include <memory>

// Forward declaration for legacy adapter
class IGameModule;
using CreateGameModuleFn = IGameModule* (*)();
using DestroyGameModuleFn = void (*)(IGameModule*);

/**
 * @brief Metadata about a module DLL discovered on disk (before loading)
 *
 * Used by the editor's GameModuleSelectorPanel to show available modules
 * without actually loading them. Populated by DiscoverModules().
 */
struct DiscoveredModule
{
    std::string name;      ///< Module name (from ModuleInfo or filename)
    std::string path;      ///< Full path to the DLL/SO
    std::string version;   ///< Module version string
    bool isLoaded = false; ///< Whether this module is currently loaded

    /// Load-policy class from ModuleInfo (single-game-module policy applies to
    /// ModuleKind::Game). Only meaningful when kindKnown is true — legacy
    /// CreateGameModule()-only DLLs cannot be probed for a kind.
    Spark::ModuleKind kind = Spark::ModuleKind::Game;
    bool kindKnown = false; ///< True when kind came from an actual ModuleInfo probe
};

/**
 * @brief Manages the lifecycle of multiple dynamically loaded modules
 */
class ModuleManager
{
  public:
    /**
     * @brief Caller-owned, allocation-free progress for one serialized reload.
     *
     * The lifecycle thread writes; a watchdog may sample without acquiring any
     * engine, loader or registry lock. Keep this object alive until both the
     * reload and its observer finish. Non-copyable/non-movable atomic storage.
     * Each stage/timestamp pair is one atomic snapshot; total time is advisory
     * if sampled exactly as the next reload begins. No module state is exposed.
     */
    class ReloadDiagnostics final
    {
      public:
        enum class Stage : uint8_t
        {
            Idle,
            Preflight,
            SweepShadows,
            CopyImage,
            CopySidecar,
            LoadReplacement,
            ValidateSidecar,
            MapImage,
            InjectHostServices,
            CreateInstance,
            ValidateReplacement,
            InitializeReplacement,
            InitializeRegistrationScope,
            CallOnLoad,
            PublishInitialization,
            UnloadOutgoing,
            RemoveConsoleCommands,
            RemoveDetectorRules,
            RemoveSerializers,
            RemoveNetworkHandlers,
            ClearContext,
            DestroyInstance,
            UnmapImage,
            RefreshCrashIdentities,
            RemoveShadow,
            InstallReplacement,
            ResetFaults,
            SortModules,
            ReportSuccess,
            Complete,
            Failed
        };

        struct Snapshot
        {
            Stage stage;
            uint64_t stageMilliseconds;
            uint64_t totalMilliseconds;
        };

        explicit ReloadDiagnostics(bool traceStages = false) noexcept : m_traceStages(traceStages) {}
        Snapshot GetSnapshot() const noexcept;
        static const char* StageName(Stage stage) noexcept;

      private:
        friend class ModuleManager;
        void Begin() noexcept;
        void Mark(Stage stage) noexcept;
        std::atomic<uint64_t> m_stageAndTime{0};
        std::atomic<uint64_t> m_startedMilliseconds{0};
        const bool m_traceStages;
    };

    /** @brief Lifecycle callback counts for one new-style module, keyed by its exact ModuleInfo name. */
    struct ModuleLifecycleRecord
    {
        std::string module;
        std::string libraryPath;                          ///< Image path this manager last created it from
        Spark::ModuleKind kind = Spark::ModuleKind::Game; ///< Load-policy class from ModuleInfo
        uint64_t createModule = 0;
        uint64_t onLoad = 0;
        uint64_t onUpdate = 0;
        uint64_t onFixedUpdate = 0;
        uint64_t onRender = 0;
        uint64_t onUnload = 0;
        uint64_t destroyModule = 0;
        uint64_t faults = 0;
        uint64_t loadFailures = 0;
        uint64_t rollbacks = 0;
        std::string lastFaultReason;
    };

    /** @brief Successfully completed module lifecycle callbacks for one manager lifetime. */
    struct LifecycleEvidence
    {
        uint64_t initialized = 0;
        uint64_t updated = 0;
        uint64_t fixedUpdated = 0;
        uint64_t rendered = 0;
        uint64_t unloaded = 0;
        uint64_t faults = 0;       ///< Guarded callback dispatches that threw or were disabled
        uint64_t loadFailures = 0; ///< Modules whose OnLoad returned false or threw
        uint64_t rolledBack = 0;   ///< Initialized modules torn down via RollbackStartup()
        std::string lastFailureModule;
        std::string lastRollbackReason;
        std::vector<std::string> initializationOrder;
        std::vector<std::string> teardownOrder;
        std::vector<std::string> failedModules;
        std::vector<ModuleLifecycleRecord> modules;

        const ModuleLifecycleRecord* FindModule(std::string_view module) const
        {
            for (const auto& record : modules)
            {
                if (record.module == module)
                    return &record;
            }
            return nullptr;
        }

        /** @brief The single Game-kind record, or nullptr when there is none or more than one. */
        const ModuleLifecycleRecord* FindGameModule() const
        {
            const ModuleLifecycleRecord* game = nullptr;
            for (const auto& record : modules)
            {
                if (record.kind != Spark::ModuleKind::Game)
                    continue;
                if (game)
                    return nullptr;
                game = &record;
            }
            return game;
        }
    };

    enum class DiscoveryMode
    {
        ConservativeNameHints,
        CompatibleSidecars,
    };

    ModuleManager() = default;
    ~ModuleManager();

    ModuleManager(const ModuleManager&) = delete;
    ModuleManager& operator=(const ModuleManager&) = delete;

    /**
     * @brief Load a single module from a DLL path
     *
     * Tries the new API (CreateModule/DestroyModule) first, then falls back
     * to the legacy API (CreateGameModule/DestroyGameModule) with an adapter.
     *
     * @param path Path to the DLL/shared library
     * @return true if the module was loaded successfully
     */
    bool LoadModule(const std::string& path);

    /**
     * @brief Register an already-constructed in-process IModule instance
     *
     * Applies the exact same ModuleInfo validation, SDK version compatibility,
     * single-game-module policy, duplicate-name rejection, topological sort,
     * and owner-scoped lifecycle tracking as LoadModule(), without mapping a
     * native DLL/SO image from disk.
     *
     * @param instance    Non-null module instance
     * @param destroyFn   Optional destruction callback invoked on UnloadAll()
     * @param libraryPath Optional logical target/image path for lifecycle evidence
     * @return true if the module was accepted and registered
     */
    bool RegisterModuleInstance(Spark::IModule* instance, DestroyModuleFn destroyFn = nullptr,
                                std::string_view libraryPath = {});

    /**
     * @brief Load modules listed in a spark.modules.json manifest
     *
     * The manifest must be a regular file of at most 1 MiB. It is always read
     * directly from disk with a bounded read (never through LocalFileCache,
     * whose whole-file read is unbounded and would also serve a stale copy),
     * and a FIFO, device or symlink to one is refused before it is opened.
     *
     * @param manifestPath Path to the JSON manifest file
     * @return true if every listed module was loaded
     */
    bool LoadModulesFromManifest(const std::string& manifestPath);

    /**
     * @brief Scan a directory for module DLLs and load them
     *
     * Looks for DLLs matching common naming patterns (*Module*.dll, *Game*.dll).
     * This is the fallback when no manifest file is found.
     *
     * NOTE: the single-game-module policy still applies — the second Game-kind
     * module in the directory fails to load (loudly). Prefer the project
     * selector / -game / manifest paths; this bulk loader suits addon packs.
     *
     * @param directory Directory to scan
     * @return true if at least one module was loaded
     */
    bool LoadModulesFromDirectory(const std::string& directory);

    /**
     * @brief Enumerate module-DLL candidates in a directory WITHOUT loading them
     *
     * ConservativeNameHints applies the fallback engine-directory name/system
     * filters. CompatibleSidecars accepts any native library whose ABI sidecar
     * validates without mapping the image; this is intended for bounded project
     * build directories where targets commonly have names such as FPSStarter.
     *
     * @return Absolute paths of probable module DLLs, sorted by filename.
     */
    static std::vector<std::string> DiscoverModuleCandidates(const std::string& directory,
                                                             DiscoveryMode mode = DiscoveryMode::ConservativeNameHints);

    /** @brief Name of the loaded Game-kind module, or empty when none. */
    std::string GetGameModuleName() const;

    /** @brief Name of the initialized Game-kind module, or empty when none is usable. */
    std::string GetInitializedGameModuleName() const;

    /**
     * @brief Initialize all loaded modules (sorted by loadOrder)
     * @param context Engine context passed to each module's OnLoad()
     * @return true when every loaded module initialized successfully; false when
     *         the context is null, any module could not initialize, or the
     *         declared dependency graph names a module that is not loaded or
     *         contains a cycle (then no module is initialized)
     */
    bool InitializeAll(Spark::IEngineContext* context);

    /** @brief Call OnUpdate() on all modules in load order */
    void UpdateAll(float deltaTime);

    /** @brief Call OnFixedUpdate() on all modules in load order.
     *  Driven from the main loop via FixedTimestepAccumulator — before this
     *  existed, IModule::OnFixedUpdate was declared but NEVER invoked, so any
     *  module fixed-step simulation was silently dead. */
    void FixedUpdateAll(float fixedDeltaTime);

    /** @brief Call OnRender() on all modules in load order */
    void RenderAll();

    /** @brief Call OnImGui() on all modules in load order (between ImGui NewFrame/Render) */
    void ImGuiAll();

    /**
     * @brief Provide the host ImGui context + allocators for module injection.
     *
     * Set by the engine executable (game-mode ImGui layer) BEFORE modules are
     * loaded. On Windows each module DLL statically links its own ImGui object
     * code with a DLL-private GImGui; LoadModule passes this payload to the
     * module's exported SparkModuleInjectImGui() so all images share the one
     * exe-owned context (same pattern as SparkModuleInjectConsole).
     */
    static void SetImGuiInjection(void* context, void* allocFn, void* freeFn, void* userData);

    /** @brief Call OnResize() on all modules */
    void ResizeAll(int width, int height);

    /**
     * @brief Non-destructively ask every initialized module whether shutdown is safe.
     * @return false without changing module lifecycle state when any module vetoes.
     */
    bool CanShutdownAll();

    /**
     * @brief Shut down modules in reverse load order.
     * @return true when every initialized module passed CanUnload and shut down.
     * A false result leaves vetoing modules initialized and usable for retry.
     */
    bool ShutdownAll();

    /**
     * @brief Commit module shutdown after a successful CanShutdownAll preflight.
     *
     * This is the non-fallible phase of the two-phase shutdown contract. The
     * caller must not tick modules or otherwise mutate persistent state
     * between preflight and this call.
     */
    void ShutdownAllAfterPreflight();

    /**
     * @brief Roll back modules initialized by a host startup that cannot commit.
     *
     * A startup failure has no usable running state to preserve, so this
     * explicitly bypasses CanUnload vetoes while still invoking OnUnload in
     * reverse dependency order. Do not use this for a live host shutdown.
     */
    void RollbackStartup();

    /**
     * @brief Reload a specific module by name (for hot-reload)
     *
     * Shuts down the module, unloads the DLL, reloads it, and re-initializes.
     * The replacement is first copied to a unique shadow image, fully loaded,
     * and initialized. The working module is committed away only after that
     * staging succeeds, so validation/load/init failures preserve its instance
     * and state. The caller must provide the IEngineContext for staging.
     *
     * @param name Module name to reload
     * @param context Engine context for re-initialization
     * @param diagnostics Optional borrowed progress storage; null adds no clocks,
     *        allocations or logging. Reload calls retain main-thread affinity.
     * @return true if reload succeeded
     */
    bool ReloadModule(const std::string& name, Spark::IEngineContext* context,
                      ReloadDiagnostics* diagnostics = nullptr);

    /** @brief Unload shut-down modules and free their DLLs. Active modules are retained. */
    void UnloadAll();

    /** @brief Get a module by name, or nullptr if not found */
    Spark::IModule* GetModule(const std::string& name) const;

    /** @brief Get the first loaded module (convenience for single-module setups) */
    Spark::IModule* GetPrimaryModule() const;

    /** @brief Get the number of loaded modules */
    size_t GetModuleCount() const { return m_modules.size(); }

    /** @brief Get the number of modules whose OnLoad completed successfully. */
    size_t GetInitializedModuleCount() const;

    /** @brief Get cumulative successful callback counts for this manager lifetime. */
    LifecycleEvidence GetLifecycleEvidence() const { return m_lifecycleEvidence; }

    /**
     * @brief Get the evidence snapshot published by the last owning manager teardown.
     *
     * The snapshot remains available after the manager object has been destroyed,
     * allowing a platform entry point to report evidence only after normal engine
     * teardown has completed.
     */
    static LifecycleEvidence GetLastTeardownLifecycleEvidence();

    /**
     * @brief Publish this manager's evidence as the last-teardown snapshot now.
     *
     * For hosts that deliberately keep module images mapped until process exit
     * and therefore never run the destructor that normally publishes it.
     */
    void PublishLifecycleEvidence() const;

    /**
     * @brief Build-target name of a module image: its filename stem without the
     *        POSIX shared-library "lib" prefix (libSparkGameRTS.so -> SparkGameRTS).
     */
    static std::string LibraryTargetName(std::string_view libraryPath);

    /**
     * @brief Format the host's machine-readable lifecycle record for @p record.
     *
     * Produces `SPARK_MODULE_LIFECYCLE module=<target> create= load= update= fixed=
     * render= unload= destroy= faults=` (no newline), identifying the module by
     * LibraryTargetName(record.libraryPath) rather than its display name.
     */
    static std::string FormatLifecycleRecord(const ModuleLifecycleRecord& record);

    /**
     * @brief Format extended fault, failure, and rollback diagnostics for @p evidence.
     */
    static std::string FormatLifecycleDiagnostics(const LifecycleEvidence& evidence);

    /**
     * @brief Detailed reason from the most recent load operation.
     *
     * Empty after a successful LoadModule/LoadModulesFromManifest/
     * LoadModulesFromDirectory/ReloadModule call. The borrowed reference
     * remains valid only until the next load operation; ModuleManager load
     * calls are serialized.
     */
    const std::string& GetLastLoadError() const { return m_lastLoadError; }

    /**
     * @brief Check if any module entry exists, including one whose OnLoad failed.
     *
     * A module that fails OnLoad keeps its entry so its DLL stays mapped until
     * UnloadAll, so this answers "is a module image still held", not "is a
     * module usable". Frame loops must use HasInitializedModules() instead —
     * driving the module branch for a dead entry skips both the module's
     * rendering and the engine-only present path, leaving a frozen window.
     */
    bool HasModules() const { return !m_modules.empty(); }

    /** @brief Check whether at least one module completed OnLoad and can be ticked. */
    bool HasInitializedModules() const { return GetInitializedModuleCount() != 0; }

    /** @brief Get paths and names of all loaded modules for hot-reload watching */
    std::vector<std::pair<std::string, std::string>> GetModulePathsAndNames() const;

    /**
     * @brief Scan a directory for module DLLs without executing them
     *
     * Unloaded candidates use filename/unknown metadata. This method never
     * invokes DllMain, compatibility hooks, injection hooks, or factories.
     * Modules already loaded by this manager report their copied ModuleInfo.
     *
     * @param directory Directory to scan (defaults to executable directory)
     * @return List of discovered modules
     */
    std::vector<DiscoveredModule> DiscoverModules(const std::string& directory) const;

    /**
     * @brief Get info about all currently loaded modules
     * @return List of loaded module names, paths, and versions
     */
    std::vector<DiscoveredModule> GetLoadedModuleInfo() const;

  private:
    struct LoadedModule
    {
        std::string name;
        std::string path;
        void* libraryHandle = nullptr;
        Spark::IModule* instance = nullptr;
        CreateModuleFn createFn = nullptr;
        DestroyModuleFn destroyFn = nullptr;
        int loadOrder = 1000;
        bool initialized = false;
        uint64_t initializationSequence = 0;              ///< Monotonic sequence assigned on OnLoad success
        bool isLegacyAdapter = false;                     ///< True if wrapping IGameModule
        Spark::ModuleKind kind = Spark::ModuleKind::Game; ///< Load-policy class (one Game per process)
        std::string registrationOwner;                    ///< Unique registry owner for this module image
        std::string transientImagePath;                   ///< Shadow image removed after the module library is closed
        /// OnLoad ran and failed, or OnUnload threw. Callbacks registered outside the owner-scoped
        /// registries may still point into the image or object, so UnloadEntry never unmaps/destroys them.
        bool retainImage = false;
        bool retainInstance = false;
    };

    /** @brief True if an active (non-null instance) module with @p moduleName is already loaded. */
    bool HasActiveModuleNamed(std::string_view moduleName) const;

    /** @brief Shared reverse-initialization-order teardown for ShutdownAllAfterPreflight and RollbackStartup. */
    void TeardownInitializedModules(bool isRollback, std::string_view rollbackReason = {});

    /** @brief Sort modules by loadOrder */
    void SortModules();

    /** @brief Unload a single module entry */
    void UnloadEntry(LoadedModule& entry, ReloadDiagnostics* diagnostics = nullptr);
    /** @brief Remove host registry callbacks before an image can be unmapped. */
    void UnregisterModuleRegistrations(const LoadedModule& entry, ReloadDiagnostics* diagnostics = nullptr);

    ModuleLifecycleRecord& FindOrCreateLifecycleRecord(std::string_view module);

    std::vector<LoadedModule> m_modules;
    std::string m_lastLoadError;
    LifecycleEvidence m_lifecycleEvidence;
    uint64_t m_nextInitializationSequence = 0;
    bool m_inTeardown = false;
    bool m_inUnloadAll = false;
    bool m_publishTeardownLifecycleEvidence = true;
    /// False only for ReloadModule's staging manager, which validates the replacement against the live graph.
    bool m_validateDependencyGraph = true;
    /// Borrowed only by ReloadModule's stack-local staging manager; the caller
    /// owns diagnostics through staging-manager destruction. Never retained by
    /// the live manager. Null for ordinary loads/initialization.
    ReloadDiagnostics* m_reloadDiagnostics = nullptr;
};
