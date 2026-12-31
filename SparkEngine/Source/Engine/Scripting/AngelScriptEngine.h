/**
 * @file AngelScriptEngine.h
 * @brief AngelScript virtual machine wrapper with hot-reload scripting support
 * @author Spark Engine Team
 * @date 2025
 *
 * Provides a high-level C++ wrapper around the AngelScript scripting engine,
 * enabling gameplay logic to be written in AngelScript and attached to ECS
 * entities at runtime. The system supports:
 *
 * - **Script compilation** from files or in-memory strings
 * - **Entity binding** — attach/detach script classes to ECS entities
 * - **Lifecycle callbacks** — Start(), Update(float), OnCollision(EntityID),
 *   OnTriggerEnter(EntityID), OnTriggerExit(EntityID)
 * - **Engine-owned contact dispatch** — ConnectEventBus() routes the physics
 *   CollisionEvent / TriggerEnterEvent / TriggerExitEvent (and authored
 *   TriggerVolumeComponent overlaps) to both participants' scripts
 * - **Engine API exposure** — math types, components, input, and utility
 *   functions are registered and callable from script code
 * - **Error reporting** — compilation and runtime errors are captured and
 *   retrievable via GetLastError()
 *
 * ## Typical workflow
 *
 * @code
 *   auto& engine = *EngineContext::Get()->GetScriptEngine();
 *   auto& world = *EngineContext::Get()->GetWorld();
 *
 *   // Compile a script file
 *   engine.CompileScriptFile("Assets/Scripts/EnemyAI.as");
 *
 *   // Attach the script class "EnemyBehavior" to an entity
 *   auto& script = world.AddComponent<Script>(enemyEntity);
 *   script.className = "EnemyBehavior";
 *   script.moduleName = "EnemyAI";
 *   engine.AttachScript(enemyEntity, "EnemyBehavior", "EnemyAI");
 *
 *   // The engine-owned ScriptRuntimeSystem dispatches lifecycle callbacks
 *   // during the Gameplay phase after the component is attached.
 * @endcode
 *
 * ## AngelScript API available to scripts
 *
 * A representative subset of the global functions callable from script code is
 * grouped below. This list is NOT exhaustive and function signatures are
 * omitted deliberately — the authoritative, always-current surface is whatever
 * RegisterGlobalFunctions() and AutoRegisterReflectedTypes() register in
 * AngelScriptEngine.cpp. Consult those two functions for exact declarations.
 *
 * - **Input:** print, getKeyDown, getKey
 * - **Entity lifecycle:** createEntity, destroyEntity, getEntityByName
 * - **Transform:** getTransform, getPosition/setPosition, getRotation/setRotation
 * - **Gameplay:** getHealth/setHealth, playSound, playAnimation
 * - **Physics:** getSpeed (live body speed), applyForce (Dynamic Jolt body)
 * - **Events/debug:** fireEvent (publishes Spark::ScriptEvent on the engine EventBus), debugTrace
 * - **Reflection-driven component access:** getComponentField, setComponentField, hasComponent
 *
 * @see Components.h (for EntityID and Transform), ECSWorld
 */

#pragma once

#ifdef SPARK_ANGELSCRIPT_SUPPORT
#include <angelscript.h>
#include <scriptstdstring/scriptstdstring.h>
#include <scriptbuilder/scriptbuilder.h>
#include <scriptarray/scriptarray.h>
#else
// Forward-declare / stub AngelScript types so the header compiles without the SDK.
struct asIScriptEngine;
struct asIScriptModule;
struct asIScriptObject;
struct asITypeInfo;
struct asIScriptContext;
struct asIScriptFunction;
struct asSMessageInfo;
#endif // SPARK_ANGELSCRIPT_SUPPORT

#include <filesystem>
#include <functional>
#include <unordered_map>
#include <unordered_set>
#include <memory>
#include <string>
#include <vector>
#include "../ECS/Components.h"
#include "../../Utils/EventBus.h"
#include "ScriptSandbox.h"

/**
 * @brief High-level AngelScript engine wrapper for gameplay scripting
 *
 * AngelScriptEngine manages the AngelScript virtual machine, script module
 * compilation, entity-script binding, and lifecycle callback dispatch. It
 * acts as the bridge between the C++ engine and AngelScript gameplay code.
 *
 * The engine uses a singleton pattern accessible via GetInstance(). Script
 * instances are tracked per-entity using EntityID keys, and each instance
 * maintains cached function pointers for Start(), Update(), and OnCollision()
 * to avoid repeated lookups.
 *
 * @note Initialize() must be called before any script operations.
 * @warning Script contexts are not thread-safe. All script calls must happen
 *          on the same thread (typically the main game loop thread).
 */
class AngelScriptEngine
{
  public:
    AngelScriptEngine() = default;
    ~AngelScriptEngine();
    AngelScriptEngine(const AngelScriptEngine&) = delete;
    AngelScriptEngine& operator=(const AngelScriptEngine&) = delete;
    AngelScriptEngine(AngelScriptEngine&&) = delete;
    AngelScriptEngine& operator=(AngelScriptEngine&&) = delete;

    /**
     * @brief Initialize the AngelScript engine and register the engine API
     *
     * Creates the AngelScript engine, registers the standard library (strings,
     * arrays), math types, component types, and global utility functions.
     *
     * @return true if initialization succeeded, false on failure
     */
    bool Initialize();

    /**
     * @brief Shut down the engine and release all script resources
     *
     * Detaches all entity scripts, releases all modules and contexts, and
     * destroys the AngelScript engine instance.
     */
    void Shutdown();

    // ========================================================================
    // Script Compilation
    // ========================================================================

    /**
     * @brief Compile a script from a file on disk
     *
     * Reads and compiles an AngelScript source file (.as). The module name
     * is derived from the filename. If compilation fails, the error is stored
     * and retrievable via GetLastError().
     *
     * @param scriptPath Path to the .as script file
     * @return true if compilation succeeded, false on error
     */
    bool CompileScriptFile(const std::string& scriptPath);

    /**
     * @brief Compile a script from an in-memory string
     *
     * Compiles AngelScript source code provided as a string. Useful for
     * runtime-generated scripts, console input, or testing.
     *
     * @param script     The AngelScript source code string
     * @param moduleName Unique name for the compiled module
     * @return true if compilation succeeded, false on error
     */
    bool CompileScriptFromString(const std::string& script, const std::string& moduleName);

    // ========================================================================
    // Entity Script Binding
    // ========================================================================

    /**
     * @brief Attach a script class instance to an ECS entity
     *
     * Creates an instance of the specified script class from the given module
     * and binds it to the entity. The script's Start(), Update(), and
     * OnCollision() methods (if present) are cached for fast dispatch.
     *
     * @param entity     The ECS entity ID to bind the script to
     * @param className  Name of the script class to instantiate
     * @param moduleName Name of the compiled module containing the class
     * @return true if the script was successfully attached, false on error
     */
    bool AttachScript(EntityID entity, const std::string& className, const std::string& moduleName);

    /**
     * @brief Detach and destroy a script instance from an entity
     *
     * Cleans up the script object, context, and cached method pointers
     * associated with the given entity.
     *
     * @param entity The ECS entity ID to detach the script from
     */
    void DetachScript(EntityID entity);

    // ========================================================================
    // Lifecycle Callback Dispatch
    // ========================================================================

    /**
     * @brief Dispatch the script's Start() method for an entity.
     *
     * Called by the engine-owned ScriptRuntimeSystem; game code should not
     * invoke lifecycle callbacks directly.
     * @param entity The entity whose script Start() should be invoked
     */
    void CallStart(EntityID entity);

    /**
     * @brief Dispatch the script's Update(float) method for an entity.
     *
     * Called by the engine-owned ScriptRuntimeSystem; game code should not
     * invoke lifecycle callbacks directly.
     * @param entity    The entity whose script Update() should be invoked
     * @param deltaTime Time elapsed since the last frame in seconds
     */
    void CallUpdate(EntityID entity, float deltaTime);

    /**
     * @brief Remove attached instances whose ECS entities no longer exist.
     *
     * The lifecycle script system calls this before iterating the live Script
     * components.  The operation is game-thread-only because script contexts
     * and the bound World are not thread-safe.
     */
    void PruneInvalidScripts(const World& world);

    /**
     * @brief Call the script's OnCollision(EntityID) method for an entity
     * @param entity The entity whose script OnCollision() should be invoked
     * @param other  The entity ID of the other object in the collision
     */
    void CallOnCollision(EntityID entity, EntityID other);

    /**
     * @brief Call the script's OnTriggerEnter(EntityID) method for an entity
     * @param entity The entity whose script OnTriggerEnter() should be invoked
     * @param other  The other participant: the trigger volume for the entering
     *               entity, or the entering entity for the trigger's own script
     */
    void CallOnTriggerEnter(EntityID entity, EntityID other);

    /**
     * @brief Call the script's OnTriggerExit(EntityID) method for an entity
     * @param entity The entity whose script OnTriggerExit() should be invoked
     * @param other  The other participant (see CallOnTriggerEnter())
     */
    void CallOnTriggerExit(EntityID entity, EntityID other);

    /**
     * @brief Dispatch engine contact events on @p bus to attached scripts.
     *
     * Subscribes to Spark::CollisionEvent, Spark::TriggerEnterEvent and
     * Spark::TriggerExitEvent. Each event is delivered to the scripts of both
     * participants — OnCollision / OnTriggerEnter / OnTriggerExit receives the
     * other entity — first to CollisionEvent::entityA or the entering entity,
     * then to the other one; an entity with no script, no matching method, a
     * faulted script, or (when a World is bound) a destroyed entity id is
     * skipped. Id 0 is the physics "no entity" sentinel (a body created outside
     * the ECS, such as terrain): it never receives a callback, and the other
     * participant's callback receives entt::null for it. Because entity 0 is
     * also the first entity a World creates, that entity's script never
     * receives contact callbacks. PhysicsSystem publishes these after each step and the
     * TriggerVolumeComponent bridge publishes authored overlaps, so scripts need
     * no game-module glue to receive them.
     *
     * Thread affinity: handlers run synchronously on the publishing thread, which
     * for physics is the game thread that steps the world (the same thread that
     * must run every other script call). Allocation: three subscriptions per
     * connection; dispatch itself allocates only what DispatchCallback does.
     *
     * Replaces any previous connection; nullptr disconnects. Shutdown() disconnects.
     * The bus must outlive the connection or be disconnected first (a handle that
     * outlives its bus is inert).
     *
     * @param bus Engine EventBus (EngineContext::GetEventBus()), or nullptr.
     */
    void ConnectEventBus(Spark::EventBus* bus);

    // ========================================================================
    // Error Handling and Singleton Access
    // ========================================================================

    /**
     * @brief Get the last error message from compilation or runtime
     * @return Error string, or empty string if no error has occurred
     */
    std::string GetLastError() const { return m_lastError; }

    /**
     * @brief Whether the entity's script was disabled by a runtime fault.
     *
     * A script exception or a sandbox budget termination in Start(),
     * Update(), or OnCollision() disables that entity's script: later
     * callbacks are skipped instead of re-running the fault every frame.
     * GetLastError() holds the diagnostic (callback, script section, line,
     * and function). Re-attaching the class — the hot-reload path — clears
     * the fault.
     *
     * @param entity Entity to query
     * @return true if a script is attached and currently faulted
     */
    bool IsScriptFaulted(EntityID entity) const;

    /** @brief Return the current attached-instance generation, or zero when absent. */
    uint64_t GetScriptGeneration(EntityID entity) const;

    /** @brief Return whether the attached instance has already received Start(). */
    bool IsScriptStarted(EntityID entity) const;

    /** @brief Number of currently attached script instances. */
    std::size_t GetAttachedScriptCount() const;

    /**
     * @brief Get the script execution sandbox
     * @return Pointer to the ScriptSandbox, or nullptr if not initialized
     */
    Spark::ScriptSandbox* GetSandbox() { return m_sandbox.get(); }

    /**
     * @brief Configure the script sandbox's security level and function
     *        allow/block lists.
     *
     * For the whitelist (Strict mode) or blacklist (Standard mode) to
     * actually gate which native functions get bound to the AngelScript
     * engine, this MUST be called before Initialize(): RegisterEngineAPI()
     * consults the sandbox's IsFunctionAllowed() exactly once per function,
     * at registration time (see RegisterGuardedFunction). A function that is
     * not allowed is simply never registered, so a script referencing it
     * fails at BuildModule() with an undefined-symbol compile error.
     *
     * Calling this AFTER Initialize() still updates the sandbox's settings
     * (useful for runtime limits), but cannot retroactively un-register any
     * function already bound to the AngelScript engine — AngelScript has no
     * API to unregister a single global function. A warning is logged in
     * that case.
     *
     * @param level            Security level to apply.
     * @param allowedFunctions Script-visible function names to whitelist (consulted in Strict mode).
     * @param blockedFunctions Script-visible function names to blacklist (consulted in Standard mode).
     */
    void ConfigureSandboxSecurity(Spark::ScriptSecurityLevel level,
                                  const std::vector<std::string>& allowedFunctions = {},
                                  const std::vector<std::string>& blockedFunctions = {});

    /**
     * @brief Entity whose script is executing on the calling thread.
     *
     * Resolved from the active AngelScript context, so it is correct inside a
     * native called from a script's constructor, Start(), Update() or
     * OnCollision(), including nested dispatch into another entity's script.
     * Used by fireEvent() to stamp ScriptEvent::sourceEntity.
     *
     * @return The executing script's entity, or entt::null when no script is running.
     */
    static EntityID GetExecutingEntity();

    /**
     * @brief Get the global singleton instance
     * @return Pointer to the AngelScriptEngine instance, or nullptr if not created
     */
    static AngelScriptEngine* GetInstance() { return s_instance; }

  private:
    static AngelScriptEngine* s_instance; ///< Singleton instance pointer

  public:
    /**
     * @brief Bind an ECS World for script API functions (createEntity, getTransform).
     *
     * The engine-owned ScriptRuntimeSystem rebinds the active World before each
     * gameplay tick, before any scripts call createEntity() or getTransform().
     *
     * @param world Non-owning pointer to the active World. Pass nullptr to unbind.
     */
    static void BindWorld(World* world, const void* owner = nullptr);

    /**
     * @brief Get the currently bound World pointer.
     * @return Pointer to the bound World, or nullptr if none is bound.
     */
    static World* GetBoundWorld();

    /**
     * @brief Resolve the active ECS World for script bindings.
     *
     * Prefers GetBoundWorld() when explicitly bound, falling back to
     * EngineContext::Get()->GetSystem<World>() when unbound.
     */
    static World* ResolveActiveScriptWorld();

    /**
     * @brief Get the active Update(float) deltaTime on the current engine instance.
     */
    static float GetCurrentDeltaTime() noexcept;

  private:
    asIScriptEngine* m_engine = nullptr;                         ///< The core AngelScript engine
    std::unordered_map<std::string, asIScriptModule*> m_modules; ///< Compiled script modules by name

    /**
     * @brief Per-entity script instance data
     *
     * Holds the AngelScript object, type info, execution context, and cached
     * method pointers for a single entity's attached script.
     */
    struct ScriptInstance
    {
        asIScriptObject* object = nullptr;                 ///< The instantiated script object
        asITypeInfo* typeInfo = nullptr;                   ///< Type metadata for the script class
        asIScriptContext* context = nullptr;               ///< Execution context for calling methods
        asIScriptFunction* startMethod = nullptr;          ///< Cached pointer to the Start() method
        asIScriptFunction* updateMethod = nullptr;         ///< Cached pointer to the Update(float) method
        asIScriptFunction* onCollisionMethod = nullptr;    ///< Cached pointer to the OnCollision(EntityID) method
        asIScriptFunction* onTriggerEnterMethod = nullptr; ///< Cached pointer to OnTriggerEnter(EntityID)
        asIScriptFunction* onTriggerExitMethod = nullptr;  ///< Cached pointer to OnTriggerExit(EntityID)
        std::string className;                             ///< Name of the script class
        std::string moduleName;                            ///< Name of the module containing the class
        bool faulted = false;                              ///< Disabled by a runtime fault until re-attached
        bool started = false;                              ///< Whether this instance has received Start()
        EntityID entity = entt::null;                      ///< Owning entity (context user data for GetExecutingEntity)
        uint64_t generation = 0;                           ///< Monotonic attachment generation
    };

    std::unordered_map<EntityID, ScriptInstance> m_entityScripts; ///< Active script instances by entity ID
    uint64_t m_nextScriptGeneration = 0;                          ///< Monotonic generation source for attachments
    std::string m_lastError;                                      ///< Last error message from AS engine
    std::string m_firstCompileError; ///< First compiler error of the current build (kept for diagnostics)
    float m_currentDeltaTime = 0.0f; ///< Active Update(float) deltaTime exposed via getDeltaTime()
    std::unique_ptr<Spark::ScriptSandbox> m_sandbox;               ///< Script execution sandbox
    std::vector<Spark::SubscriptionHandle> m_contactSubscriptions; ///< ConnectEventBus() subscriptions

    /// Which contact callback DispatchContact() delivers.
    enum class ContactCallback : uint8_t
    {
        Collision,
        TriggerEnter,
        TriggerExit
    };

    /**
     * @brief Deliver one contact event to both participants' scripts.
     * @param callback Callback to invoke
     * @param first    Participant dispatched first (collision entityA / entering entity)
     * @param second   Other participant (collision entityB / trigger volume)
     */
    void DispatchContact(ContactCallback callback, EntityID first, EntityID second);

    // Sandbox security configuration staged via ConfigureSandboxSecurity()
    // before Initialize() constructs m_sandbox and registers the engine API.
    bool m_sandboxConfigPending = false;
    Spark::ScriptSecurityLevel m_pendingSecurityLevel = Spark::ScriptSecurityLevel::Standard;
    std::vector<std::string> m_pendingAllowedFunctions;
    std::vector<std::string> m_pendingBlockedFunctions;

    // ========================================================================
    // Engine API Registration (called during Initialize)
    // ========================================================================

    /** @brief Register AngelScript standard library (strings, arrays, etc.) */
    void RegisterStandardLibrary();
    /** @brief Register the full Spark Engine API callable from scripts */
    void RegisterEngineAPI();
    /** @brief Register math types (Vector3, Matrix, etc.) */
    void RegisterMathTypes();
    /** @brief Register ECS component types (Transform, etc.) */
    void RegisterComponentTypes();
    /** @brief Register global utility functions (print, createEntity, etc.) */
    void RegisterGlobalFunctions();
    /** @brief Auto-register all reflected types from TypeRegistry as script-accessible types */
    void AutoRegisterReflectedTypes();

#ifdef SPARK_ANGELSCRIPT_SUPPORT
    /**
     * @brief Register a global function with the AngelScript engine, gated by
     *        the script sandbox's whitelist/blacklist.
     *
     * Every RegisterGlobalFunction call site in RegisterGlobalFunctions() and
     * AutoRegisterReflectedTypes() should route through this helper instead
     * of calling m_engine->RegisterGlobalFunction() directly. If m_sandbox is
     * set and IsFunctionAllowed(scriptVisibleName) is false at the current
     * security level, the function is simply not registered — a script
     * referencing it fails at BuildModule() time with an undefined-symbol
     * compile error. This gives Strict mode real whitelist enforcement with
     * a single call site instead of a per-call runtime dispatcher.
     *
     * @param declaration       AngelScript function declaration string.
     * @param scriptVisibleName The script-visible identifier used for sandbox
     *                          whitelist/blacklist lookups (must match the
     *                          function name as it appears in @p declaration).
     * @param fn                Native function pointer (wrap with asFUNCTION(...)).
     * @return true if registered, false if skipped by the sandbox or if
     *         RegisterGlobalFunction itself failed.
     */
    bool RegisterGuardedFunction(const char* declaration, const char* scriptVisibleName, const asSFuncPtr& fn);

    /**
     * @brief Record each class's declared execution context from its metadata.
     *
     * After a module builds, walks its object types and reads the metadata
     * annotation (`[server]` / `[client]` / `[shared]`) declared before each
     * class via CScriptBuilder, storing the result in m_classContexts keyed by
     * "module::class". Consulted by AttachScript to enforce the client/server
     * boundary. Classes with no such tag are left Shared.
     *
     * @param builder    The builder that just compiled @p moduleName (holds the metadata).
     * @param moduleName Name of the module whose classes were compiled.
     */
    void RecordModuleContexts(CScriptBuilder& builder, const std::string& moduleName);

    /**
     * @brief Run one lifecycle callback on an attached script instance.
     *
     * Skips faulted instances, runs under the sandbox line callback, and on
     * any non-finished result marks the instance faulted and records an
     * actionable diagnostic via DescribeScriptFault().
     *
     * @param instance     Script instance to dispatch to
     * @param method       Cached method to call (no-op when null)
     * @param callbackName Script-facing callback name for diagnostics (e.g. "Update()")
     * @param setArgs      Sets the call arguments after Prepare/SetObject (may be empty)
     */
    void DispatchCallback(ScriptInstance& instance, asIScriptFunction* method, const char* callbackName,
                          const std::function<void(asIScriptContext*)>& setArgs);

    /**
     * @brief Describe why an Execute() did not finish, with source location.
     * @param ctx        Context that just returned from Execute()
     * @param execResult Execute() return code
     * @param where      Who was running (e.g. "Script 'Enemy' Update()")
     * @return "<where> <reason> at <section>:<line>:<column> in '<function>'"
     */
    std::string DescribeScriptFault(asIScriptContext* ctx, int execResult, const std::string& where) const;

    /// How a script field's value crosses a hot reload (rules R3/R4, see HotReloadModule()).
    enum class FieldCarry : uint8_t
    {
        Bytes,     ///< Primitive, enum or registered POD value type: copied byte for byte.
        String,    ///< The registered `string` type: copied by value.
        NotCarried ///< Handle, script object, array or other reference type: keeps its constructor value.
    };

    /// One field of a script instance captured before hot reload detaches it.
    struct FieldSnapshot
    {
        std::string name;     ///< Field name.
        std::string typeDecl; ///< Type declaration; matched by text because type ids change on rebuild.
        FieldCarry carry = FieldCarry::NotCarried;
        std::vector<unsigned char> bytes; ///< Value for FieldCarry::Bytes.
        std::string text;                 ///< Value for FieldCarry::String.
    };

    /** @brief Snapshot every field of @p object that the hot-reload rules can carry. */
    std::vector<FieldSnapshot> CaptureFields(asIScriptObject* object) const;

    /**
     * @brief Copy snapshot values into a freshly constructed instance by name and type.
     * @param object   New instance (constructor already ran)
     * @param fields   Snapshot of the instance it replaces
     * @param location "module::Class" prefix for report notes
     */
    void RestoreFields(asIScriptObject* object, const std::vector<FieldSnapshot>& fields, const std::string& location);

    /**
     * @brief Shared body of HotReloadModule() and HotReloadModuleFromSource(): stage, commit, re-attach.
     * @param moduleName          Module to reload (its entity scripts are snapshotted and re-attached)
     * @param origin              Source description for the abort diagnostic (file path or "module '<name>' source")
     * @param includeRootFilePath Root script file path for confined #include resolution (empty when disallowed)
     * @param allowFileIncludes   Whether file-backed #include directives are permitted during staging
     * @param addSection          Adds the one source section to the staging builder; returns < 0 on failure
     */
    bool StageAndCommitReload(const std::string& moduleName, const std::string& origin,
                              const std::string& includeRootFilePath, bool allowFileIncludes,
                              const std::function<int(CScriptBuilder&)>& addSection);

    struct IncludeBuildContext
    {
        AngelScriptEngine* engine = nullptr;
        std::filesystem::path canonicalRoot;
        std::unordered_set<std::string> includedFiles;
        bool allowFileIncludes = false;
    };

    void ConfigureBuilderIncludes(CScriptBuilder& builder, IncludeBuildContext& includeCtx,
                                  const std::string& rootFilePath, bool allowFileIncludes);
    static int ScriptIncludeCallback(const char* include, const char* from, CScriptBuilder* builder, void* userParam);
#endif

    // ========================================================================
    // Hot-Reload Support
    // ========================================================================

  public:
    /// Outcome of the last HotReloadModule() call (field counts are summed over all instances).
    struct HotReloadReport
    {
        size_t instances = 0;           ///< Instances re-attached to the new module.
        size_t carried = 0;             ///< Fields that kept their value from the old instance.
        size_t defaulted = 0;           ///< Fields new in this version (constructor value).
        size_t dropped = 0;             ///< Old values discarded: field removed, retyped, or not carried.
        size_t failedAttaches = 0;      ///< Instances that could not be re-attached (entity left without a script).
        std::vector<std::string> notes; ///< One line per distinct dropped field or failed re-attach.
    };

    /**
     * @brief Recompile a module from its source file and re-attach its entity scripts, keeping their state.
     *
     * Hot-reload state rules (wiki: "Hot-reload state rules"):
     * - R1 The new source is compiled into a staging module first; if it fails,
     *      nothing changes and false is returned. The file is read only for
     *      that staging build, and the staged module is what gets committed,
     *      so a file rewritten or deleted after staging cannot fail the reload
     *      once live instances are detached.
     * - R2 A field whose name and type declaration match in the old and new
     *      class keeps the old instance's value.
     * - R3 Carried types: primitives, enums, `string`, and registered POD
     *      value types such as Vector3.
     * - R4 Handles, script-class objects, arrays and other reference types are
     *      not carried; they keep the value the new constructor gave them.
     * - R5 New fields keep their constructor value; removed and retyped fields
     *      are dropped and listed in the report.
     * - R6 The constructor runs, Start() is not called again; Update() and
     *      contact callbacks continue from the next dispatch.
     * - R7 A faulted instance comes back un-faulted, with its carried state.
     * - R8 An instance whose class is missing from the new module (or may not
     *      attach in the current script context) is left without a script,
     *      counted in failedAttaches and reported; the call returns false.
     *
     * Game thread only, like every script call. Allocates the snapshots and
     * report; not for per-frame use.
     *
     * @param moduleName Name of a module compiled with CompileScriptFile()
     * @return true only if recompilation and every re-attach succeeded
     */
    bool HotReloadModule(const std::string& moduleName);

    /**
     * @brief Recompile a module from in-memory source and re-attach its entity scripts, keeping their state.
     *
     * The HotReloadModule() counterpart for modules built with
     * CompileScriptFromString(), which have no source file to re-read. Same
     * rules R1-R8 and the same report; the source section is named after the
     * module, so diagnostics read "<module>:<line>" as they do for
     * CompileScriptFromString(). Game thread only; not for per-frame use.
     *
     * @param moduleName Name of an already compiled module
     * @param source     Complete new source of the module
     * @return true only if recompilation and every re-attach succeeded
     */
    bool HotReloadModuleFromSource(const std::string& moduleName, const std::string& source);

    /**
     * @brief Whether a compiled module declares a script class of the given name.
     *
     * Lets a caller validate a new source before committing a hot reload whose
     * re-attach would otherwise fail (rule R8).
     */
    bool HasScriptClass(const std::string& moduleName, const std::string& className) const;

    /** @brief Report of the last HotReloadModule() call (empty before the first). */
    const HotReloadReport& GetLastHotReloadReport() const { return m_lastHotReloadReport; }

    /**
     * @brief Get the source file of a module compiled with CompileScriptFile()
     * @param moduleName Module name
     * @return Absolute file path (resolved at compile time), or empty string if not found
     */
    std::string GetModuleFilePath(const std::string& moduleName) const;

    /// A file build must not discard a same-named module compiled from another source.
    bool HasCompiledModuleForPlay(const std::string& name) const { return m_modules.contains(name); }

    /// Snapshot because a successful reload can replace module entries.
    std::unordered_map<std::string, std::string> FileModulesForPlay() const
    {
        auto files = m_moduleFilePaths;
        std::erase_if(files, [this](const auto& entry) { return !m_modules.contains(entry.first); });
        return files;
    }

    /**
     * @brief Get all entity IDs that have scripts attached from a given module
     * @param moduleName Module name
     * @return Vector of entity IDs
     */
    std::vector<EntityID> GetEntitiesForModule(const std::string& moduleName) const;

    // ========================================================================
    // Script Execution Context (Client/Server)
    // ========================================================================

    /**
     * @brief Script execution context for multiplayer separation
     */
    enum class ScriptContext : uint8_t
    {
        Shared, ///< Runs on both client and server (default)
        Server, ///< Runs only on the dedicated server
        Client  ///< Runs only on the client
    };

    /**
     * @brief Set the current execution context
     *
     * Gates AttachScript by a script class's declared context. A class is
     * tagged in AngelScript source with a metadata annotation immediately
     * before its declaration, e.g. `[server] class SpawnController {...}` or
     * `[client] class Hud {...}`; untagged classes are Shared and always
     * attach. When the context is Server, attaching a class tagged [client]
     * is refused (AttachScript returns false), and vice-versa. This is the
     * server/client authority boundary: it prevents client-only logic from
     * running on the dedicated server and server-only logic from running on
     * clients.
     *
     * @param context The execution context
     */
    void SetScriptContext(ScriptContext context) { m_scriptContext = context; }

    /**
     * @brief Get the current execution context
     */
    ScriptContext GetScriptContext() const { return m_scriptContext; }

  private:
    ScriptContext m_scriptContext = ScriptContext::Shared;

    /// Maps module name -> source file path for hot-reload
    std::unordered_map<std::string, std::string> m_moduleFilePaths;

    HotReloadReport m_lastHotReloadReport; ///< Filled by HotReloadModule()

    /// Declared execution context per script class, keyed by "module::class".
    /// Populated at compile time from class metadata tags ([server]/[client]);
    /// classes with no recorded entry are treated as Shared.
    std::unordered_map<std::string, ScriptContext> m_classContexts;

    /**
     * @brief Look up a script class's declared execution context.
     * @param moduleName Module the class was compiled in.
     * @param className  Script class name.
     * @return The recorded ScriptContext, or ScriptContext::Shared if none.
     */
    ScriptContext GetClassContext(const std::string& moduleName, const std::string& className) const;

    /**
     * @brief True if a class with the given declared context may attach under
     *        the current m_scriptContext (Shared classes always may).
     */
    bool IsClassContextAllowed(ScriptContext classContext) const;

    /**
     * @brief Look up a script instance by entity ID
     * @param entity The entity to look up
     * @return Pointer to the ScriptInstance, or nullptr if not found
     */
    ScriptInstance* GetScriptInstance(EntityID entity);

    /**
     * @brief Cache lifecycle and contact method pointers for a script instance
     * @param instance The script instance to cache methods for
     */
    void CacheScriptMethods(ScriptInstance& instance);

    /**
     * @brief Release all resources held by a script instance
     * @param instance The script instance to clean up
     */
    void CleanupScriptInstance(ScriptInstance& instance);

    /**
     * @brief AngelScript message callback for compilation/runtime errors
     * @param msg  Message info from the AS engine
     * @param param User parameter (pointer to this engine instance)
     */
    static void MessageCallback(const asSMessageInfo* msg, void* param);

    /**
     * @brief Store an error message for retrieval via GetLastError()
     * @param error The error message string
     */
    void SetLastError(const std::string& error);
};

// ============================================================================
// Global Functions Callable from AngelScript
// ============================================================================

/**
 * @brief Print a message to the debug console (callable from AngelScript as `print()`)
 * @param message The message to print
 */
void ASPrint(const std::string& message);

/**
 * @brief Create a new ECS entity (callable from AngelScript as `createEntity()`)
 * @param name Human-readable name for the entity
 * @return The EntityID of the newly created entity
 */
EntityID ASCreateEntity(const std::string& name);

/**
 * @brief Script-side `Transform@` handle: names an entity, never points into ECS storage.
 *
 * A script may keep the handle past the entity's lifetime (in a global, across
 * frames). It therefore holds only the EntityID and re-resolves the entity's
 * Transform in the bound World (AngelScriptEngine::GetBoundWorld) on every
 * property access. When the World is unbound, the entity was destroyed or the
 * Transform removed, a read returns (0, 0, 0), a write is dropped, and the
 * executing script context gets a script exception; native memory is never
 * touched. EnTT entity ids carry a version, so a recycled slot does not match.
 *
 * - Thread affinity: game thread (script execution only).
 * - Ownership: AngelScript reference counting; created by ASGetTransform with
 *   one reference and destroyed by the last Release().
 * - Allocation: one small heap object per getTransform() call; per-access
 *   property reads and writes do not allocate.
 */
class ScriptTransformRef
{
  public:
    explicit ScriptTransformRef(EntityID entity) noexcept : m_entity(entity) {}
    ScriptTransformRef(const ScriptTransformRef&) = delete;
    ScriptTransformRef& operator=(const ScriptTransformRef&) = delete;

    void AddRef() noexcept;
    void Release() noexcept;

    /// True while the entity is alive in the bound World and has a Transform.
    bool IsValid() const noexcept;
    EntityID GetEntity() const noexcept { return m_entity; }

    DirectX::XMFLOAT3 GetPosition() const noexcept;
    void SetPosition(const DirectX::XMFLOAT3& value) noexcept;
    DirectX::XMFLOAT3 GetRotation() const noexcept;
    void SetRotation(const DirectX::XMFLOAT3& value) noexcept;
    DirectX::XMFLOAT3 GetScale() const noexcept;
    void SetScale(const DirectX::XMFLOAT3& value) noexcept;

  private:
    ~ScriptTransformRef() = default;

    /// The live Transform, or nullptr after raising a script exception.
    Transform* Resolve() const noexcept;

    EntityID m_entity;
    int m_refCount = 1; ///< Game-thread only, like every script call
};

/**
 * @brief Get a handle to an entity's Transform (callable from AngelScript as `getTransform()`)
 * @param entity The entity to query
 * @return A new handle (one reference, owned by the caller), or nullptr when the
 *         entity is not alive in the bound World or has no Transform
 */
ScriptTransformRef* ASGetTransform(EntityID entity);

/**
 * @brief Check if a key was pressed this frame (callable from AngelScript as `getKeyDown()`)
 * @param key Key name string (e.g., "W", "Space", "LeftShift")
 * @return true if the key was pressed this frame
 */
bool ASGetKeyDown(const std::string& key);

/**
 * @brief Check if a key is currently held down (callable from AngelScript as `getKey()`)
 * @param key Key name string (e.g., "W", "Space", "LeftShift")
 * @return true if the key is currently held
 */
bool ASGetKey(const std::string& key);

// ============================================================================
// Visual Script API — Entity manipulation functions for generated scripts
// ============================================================================

/** @brief Destroy an ECS entity (callable from AngelScript as `destroyEntity()`) */
void ASDestroyEntity(EntityID entity);

/** @brief Get entity position as Vector3 (callable as `getPosition()`) */
DirectX::XMFLOAT3 ASGetPosition(EntityID entity);

/** @brief Set entity position (callable as `setPosition()`) */
void ASSetPosition(EntityID entity, const DirectX::XMFLOAT3& pos);

/** @brief Get entity rotation as euler angles (callable as `getRotation()`) */
DirectX::XMFLOAT3 ASGetRotation(EntityID entity);

/** @brief Set entity rotation from euler angles (callable as `setRotation()`) */
void ASSetRotation(EntityID entity, const DirectX::XMFLOAT3& rot);

/** @brief Get entity health value (callable as `getHealth()`) */
float ASGetHealth(EntityID entity);

/** @brief Set entity health value (callable as `setHealth()`) */
void ASSetHealth(EntityID entity, float health);

/**
 * @brief Get entity linear speed in m/s (callable as `getSpeed()`)
 *
 * Reads the live Jolt body velocity through the entity's RigidBodyComponent,
 * falling back to the component's cached velocity before the body exists.
 * Returns 0 when the entity has no RigidBodyComponent in the bound World.
 */
float ASGetSpeed(EntityID entity);

/**
 * @brief Apply a world-space force (N) to an entity's physics body (callable as `applyForce()`)
 *
 * Accumulated on the entity's Dynamic Jolt body and integrated over the next
 * physics step (the body is woken). Ignored with a one-time warning when the
 * force is not finite, the entity has no RigidBodyComponent, is not Dynamic,
 * or PhysicsUpdateSystem has not yet created its body.
 */
void ASApplyForce(EntityID entity, const DirectX::XMFLOAT3& force);

/**
 * @brief Queue a one-shot sound on an entity (callable as `playSound()`)
 *
 * Appends a cue to the entity's ScriptAudioCues in the bound World (added on
 * first use); the next AudioUpdateSystem tick starts it, as a 3D sound at the
 * entity's current position when it has a Transform. Ignored with a one-time
 * warning when the entity is not alive in the bound World or the name is empty,
 * longer than 128 characters, or contains control characters. At most
 * ScriptAudioCues::kMaxPending cues wait per entity; further requests are
 * counted as dropped.
 */
void ASPlaySound(EntityID entity, const std::string& soundName);

/**
 * @brief Switch an entity's AnimationController to a clip (callable as `playAnimation()`)
 *
 * Sets currentAnimation, restarts playback from time 0 and marks it playing;
 * AnimationUpdateSystem advances it. Requesting the clip that is already
 * playing is a no-op, so scripts may call it every frame. Ignored with a
 * one-time warning when the entity has no AnimationController in the bound
 * World (none is created), the name is invalid (see ASPlaySound), or the
 * controller lists availableAnimations and the clip is not among them.
 */
void ASPlayAnimation(EntityID entity, const std::string& animName);

/** @brief Find an entity by name (callable as `getEntityByName()`) */
EntityID ASGetEntityByName(const std::string& name);

/**
 * @brief Fire a named event (callable as `fireEvent()`)
 *
 * Publishes Spark::ScriptEvent{eventName, executing entity} synchronously on
 * the EngineContext EventBus. Dropped with a one-time warning when the name is
 * empty or no EventBus is registered.
 */
void ASFireEvent(const std::string& eventName);

/** @brief Print a debug trace message (callable as `debugTrace()`) */
void ASDebugTrace(uint32_t nodeId, const std::string& nodeName, const std::string& output);

/** @brief Callback type for debug trace messages (editor hooks into this) */
using DebugTraceCallback = void (*)(uint32_t nodeId, const char* nodeName, const char* output);

/** @brief Return the EntityID of the currently executing script instance (callable as `getSelf()`) */
EntityID ASGetSelf();

/** @brief Return the active Update(float) deltaTime, or 0.0f outside Update (callable as `getDeltaTime()`) */
float ASGetDeltaTime();

/** @brief Set a callback to receive debug trace messages from running scripts */
void ASSetDebugTraceCallback(DebugTraceCallback callback);
