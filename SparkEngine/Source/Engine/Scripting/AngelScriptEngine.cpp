/**
 * @file AngelScriptEngine.cpp
 * @brief AngelScript virtual machine wrapper implementation
 *
 * All AngelScript API calls are guarded by SPARK_ANGELSCRIPT_SUPPORT.
 * When the define is absent, every public method logs a warning and
 * returns a safe default so the rest of the engine compiles and runs
 * without the AngelScript SDK.
 */

#include "AngelScriptEngine.h"
#include "Core/ModuleBindingSlot.h"
#include "../../Input/InputManager.h"
#include "../../Core/SparkEngine.h"
#include "../../Core/EngineContext.h"
#include "../../Core/Reflection.h"
#include "../../Utils/LogMacros.h"
#include "../../Utils/ScriptDiagnostic.h"
#include "../../Utils/Assert.h"
#include "../../Utils/FileUtils.h"
#include "../../Utils/Validate.h"
#include "../../Physics/PhysicsBody.h"
#include "../Events/EventSystem.h"
#include "../Modding/VirtualFileSystem.h"
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <random>
#include <sstream>
#include <iostream>
#include <new>
#include <algorithm>
#include <cctype>
#include <utility>

namespace fs = std::filesystem;

// ============================================================================
// Static singleton pointer
// ============================================================================

AngelScriptEngine* AngelScriptEngine::s_instance = nullptr;
namespace
{
    Spark::ModuleBindingSlot<World*> s_worldBindings;
}

void AngelScriptEngine::BindWorld(World* world, const void* owner)
{
    s_worldBindings.Set(owner, world);
}

World* AngelScriptEngine::GetBoundWorld()
{
    const auto* binding = s_worldBindings.Current();
    return binding ? *binding : nullptr;
}

World* AngelScriptEngine::ResolveActiveScriptWorld()
{
    if (World* bound = GetBoundWorld())
    {
        return bound;
    }
    auto* ctx = EngineContext::Get();
    return ctx ? ctx->GetSystem<World>() : nullptr;
}

float AngelScriptEngine::GetCurrentDeltaTime() noexcept
{
    return s_instance ? s_instance->m_currentDeltaTime : 0.0f;
}

AngelScriptEngine::~AngelScriptEngine()
{
    if (m_engine || !m_entityScripts.empty() || !m_contactSubscriptions.empty() || s_instance == this)
    {
        Shutdown();
    }
}

// ============================================================================
// Helper: log a warning to stderr (used by stubs and real paths alike)
// ============================================================================

static void LogWarning(const std::string& message)
{
    SPARK_LOG_WARN("Scripting", "%s", message.c_str());
}

static void LogError(const std::string& message)
{
    SPARK_LOG_ERROR("Scripting", "%s", message.c_str());
}

static void LogInfo(const std::string& message)
{
    SPARK_LOG_INFO("Scripting", "%s", message.c_str());
}

// ============================================================================
// Global functions callable from AngelScript
// ============================================================================

void ASPrint(const std::string& message)
{
    SPARK_LOG_INFO("Scripting", "[Script] %s", message.c_str());
}

EntityID ASCreateEntity(const std::string& name)
{
    if (name.empty())
    {
        LogWarning("ASCreateEntity: entity name should not be empty.");
    }

    auto* world = AngelScriptEngine::ResolveActiveScriptWorld();
    if (!world)
    {
        LogWarning("ASCreateEntity: no active World bound or registered in EngineContext.");
        return entt::null;
    }

    EntityID entity = world->CreateEntity(name);
    world->AddComponent<Transform>(entity);
    LogInfo("ASCreateEntity: created entity '" + name + "' (ID=" + std::to_string(static_cast<uint32_t>(entity)) +
            ").");
    return entity;
}

/**
 * @brief Convert a script key name string to a Windows virtual key code.
 *
 * Supports single-character keys ("W", "A", etc.), digits ("0"-"9"),
 * and named keys ("Space", "Enter", "Escape", "Shift", "Ctrl", "Alt",
 * "Tab", "F1"-"F12", "Up", "Down", "Left", "Right", "LeftShift", etc.).
 */
static int ScriptKeyNameToVK(const std::string& key)
{
    // InputManager keys on Win32 virtual-key codes on every platform (the SDL2
    // host translates SDL keycodes to VK_*, and Core/PlatformTypes.h defines
    // the VK_* values off Windows), so this mapping is platform-independent.
    // Upper-case the key name for case-insensitive matching
    std::string upper = key;
    std::transform(upper.begin(), upper.end(), upper.begin(),
                   [](unsigned char ch) { return static_cast<char>(std::toupper(ch)); });

    // Single character letter or digit
    if (upper.size() == 1)
    {
        char ch = upper[0];
        if (ch >= 'A' && ch <= 'Z')
        {
            return static_cast<int>(ch); // VK codes for A-Z match ASCII
        }
        if (ch >= '0' && ch <= '9')
        {
            return static_cast<int>(ch); // VK codes for 0-9 match ASCII
        }
    }

    // Named keys
    if (upper == "SPACE")
        return VK_SPACE;
    if (upper == "ENTER")
        return VK_RETURN;
    if (upper == "RETURN")
        return VK_RETURN;
    if (upper == "ESCAPE")
        return VK_ESCAPE;
    if (upper == "ESC")
        return VK_ESCAPE;
    if (upper == "TAB")
        return VK_TAB;
    if (upper == "SHIFT")
        return VK_SHIFT;
    if (upper == "LEFTSHIFT")
        return VK_LSHIFT;
    if (upper == "RIGHTSHIFT")
        return VK_RSHIFT;
    if (upper == "CTRL")
        return VK_CONTROL;
    if (upper == "CONTROL")
        return VK_CONTROL;
    if (upper == "LEFTCTRL")
        return VK_LCONTROL;
    if (upper == "RIGHTCTRL")
        return VK_RCONTROL;
    if (upper == "ALT")
        return VK_MENU;
    if (upper == "LEFTALT")
        return VK_LMENU;
    if (upper == "RIGHTALT")
        return VK_RMENU;
    if (upper == "UP")
        return VK_UP;
    if (upper == "DOWN")
        return VK_DOWN;
    if (upper == "LEFT")
        return VK_LEFT;
    if (upper == "RIGHT")
        return VK_RIGHT;
    if (upper == "BACKSPACE")
        return VK_BACK;
    if (upper == "DELETE")
        return VK_DELETE;
    if (upper == "INSERT")
        return VK_INSERT;
    if (upper == "HOME")
        return VK_HOME;
    if (upper == "END")
        return VK_END;
    if (upper == "PAGEUP")
        return VK_PRIOR;
    if (upper == "PAGEDOWN")
        return VK_NEXT;

    // Function keys F1-F12
    if (upper.size() >= 2 && upper[0] == 'F')
    {
        int num = std::atoi(upper.c_str() + 1);
        if (num >= 1 && num <= 12)
        {
            return VK_F1 + (num - 1);
        }
    }
    return 0;
}

bool ASGetKeyDown(const std::string& key)
{
    auto* input = EngineContext::Get() ? EngineContext::Get()->GetInput() : nullptr;
    if (!input)
    {
        return false;
    }

    int vk = ScriptKeyNameToVK(key);
    if (vk == 0)
    {
        return false;
    }

    return input->WasKeyPressed(vk);
}

bool ASGetKey(const std::string& key)
{
    auto* input = EngineContext::Get() ? EngineContext::Get()->GetInput() : nullptr;
    if (!input)
    {
        return false;
    }

    int vk = ScriptKeyNameToVK(key);
    if (vk == 0)
    {
        return false;
    }

    return input->IsKeyDown(vk);
}

// ============================================================================
// Visual Script API — Entity manipulation functions
// ============================================================================

void ASDestroyEntity(EntityID entity)
{
    auto* world = AngelScriptEngine::ResolveActiveScriptWorld();
    if (world && entity != entt::null && world->GetRegistry().valid(entity))
        world->DestroyEntity(entity);
}

namespace
{
    /// The active script World when @p entity is alive in it, else nullptr.
    World* FindBoundWorldFor(EntityID entity)
    {
        auto* world = AngelScriptEngine::ResolveActiveScriptWorld();
        if (!world || entity == entt::null || !world->GetRegistry().valid(entity))
            return nullptr;
        return world;
    }

    /// The entity's @p T in the bound World, or nullptr when the World, entity or
    /// component is missing. Checks liveness first: World::HasComponent and
    /// GetComponent treat a destroyed entity as a fatal precondition failure, and a
    /// script can name one (a stale id, or its own destroyEntity() target).
    template <typename T> T* FindScriptComponent(EntityID entity)
    {
        World* world = FindBoundWorldFor(entity);
        return world ? world->GetRegistry().try_get<T>(entity) : nullptr;
    }

    /// The entity's RigidBodyComponent in the bound World, or nullptr when the
    /// World, entity or component is missing.
    RigidBodyComponent* FindScriptRigidBody(EntityID entity)
    {
        return FindScriptComponent<RigidBodyComponent>(entity);
    }

    bool IsFiniteVector(const DirectX::XMFLOAT3& v)
    {
        return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
    }

    /// Longest sound or animation name a script may request.
    constexpr size_t kMaxScriptAssetNameLength = 128;

    /// Non-empty, bounded, and free of control characters (names end up in logs and asset lookups).
    bool IsValidScriptAssetName(const std::string& name)
    {
        if (name.empty() || name.size() > kMaxScriptAssetNameLength)
        {
            return false;
        }
        return std::none_of(name.begin(), name.end(), [](unsigned char ch) { return std::iscntrl(ch) != 0; });
    }
} // namespace

DirectX::XMFLOAT3 ASGetPosition(EntityID entity)
{
    const Transform* transform = FindScriptComponent<Transform>(entity);
    return transform ? transform->position : DirectX::XMFLOAT3{0.0f, 0.0f, 0.0f};
}

void ASSetPosition(EntityID entity, const DirectX::XMFLOAT3& pos)
{
    if (!IsFiniteVector(pos))
    {
        SPARK_LOG_ONCE(Spark::LogLevel::Warn, Spark::LogCategory::Scripting,
                       "[Script] setPosition ignored: position (%f, %f, %f) is not finite.", pos.x, pos.y, pos.z);
        return;
    }
    if (World* world = FindBoundWorldFor(entity))
    {
        auto& registry = world->GetRegistry();
        if (auto* transform = registry.try_get<Transform>(entity))
        {
            transform->position = pos;
            if (auto* renderer = registry.try_get<MeshRenderer>(entity))
            {
                renderer->worldMatrixDirty = true;
            }
        }
    }
}

DirectX::XMFLOAT3 ASGetRotation(EntityID entity)
{
    const Transform* transform = FindScriptComponent<Transform>(entity);
    return transform ? transform->rotation : DirectX::XMFLOAT3{0.0f, 0.0f, 0.0f};
}

void ASSetRotation(EntityID entity, const DirectX::XMFLOAT3& rot)
{
    if (!IsFiniteVector(rot))
    {
        SPARK_LOG_ONCE(Spark::LogLevel::Warn, Spark::LogCategory::Scripting,
                       "[Script] setRotation ignored: rotation (%f, %f, %f) is not finite.", rot.x, rot.y, rot.z);
        return;
    }
    if (World* world = FindBoundWorldFor(entity))
    {
        auto& registry = world->GetRegistry();
        if (auto* transform = registry.try_get<Transform>(entity))
        {
            transform->rotation = rot;
            if (auto* renderer = registry.try_get<MeshRenderer>(entity))
            {
                renderer->worldMatrixDirty = true;
            }
        }
    }
}

float ASGetHealth(EntityID entity)
{
    const HealthComponent* health = FindScriptComponent<HealthComponent>(entity);
    return health ? health->health : 0.0f;
}

void ASSetHealth(EntityID entity, float health)
{
    if (!std::isfinite(health))
    {
        SPARK_LOG_ONCE(Spark::LogLevel::Warn, Spark::LogCategory::Scripting,
                       "[Script] setHealth ignored: health value %f is not finite.", health);
        return;
    }
    if (auto* component = FindScriptComponent<HealthComponent>(entity))
    {
        const float maxHp =
            (std::isfinite(component->maxHealth) && component->maxHealth > 0.0f) ? component->maxHealth : 0.0f;
        component->SetHealth(std::clamp(health, 0.0f, maxHp));
    }
}

float ASGetSpeed(EntityID entity)
{
    const RigidBodyComponent* rb = FindScriptRigidBody(entity);
    if (!rb)
        return 0.0f;

    // Prefer the live simulation velocity; before PhysicsUpdateSystem has
    // created the body, fall back to the component's cached velocity.
    const auto* body = rb->physicsBodyHandle.As<PhysicsBody>();
    const DirectX::XMFLOAT3 velocity = body ? body->GetLinearVelocity() : rb->linearVelocity;
    return std::sqrt(velocity.x * velocity.x + velocity.y * velocity.y + velocity.z * velocity.z);
}

void ASApplyForce(EntityID entity, const DirectX::XMFLOAT3& force)
{
    if (!IsFiniteVector(force))
    {
        SPARK_LOG_ONCE(Spark::LogLevel::Warn, Spark::LogCategory::Scripting,
                       "[Script] applyForce ignored: force (%f, %f, %f) is not finite.", force.x, force.y, force.z);
        return;
    }

    RigidBodyComponent* rb = FindScriptRigidBody(entity);
    if (!rb)
    {
        SPARK_LOG_ONCE(Spark::LogLevel::Warn, Spark::LogCategory::Scripting,
                       "[Script] applyForce ignored: entity %u has no RigidBodyComponent in the bound World.",
                       static_cast<uint32_t>(entity));
        return;
    }

    // Only Dynamic bodies respond to forces; Static never moves and Kinematic
    // is driven by its Transform (see RigidBodyComponent).
    if (rb->type != RigidBodyComponent::Type::Dynamic)
    {
        SPARK_LOG_ONCE(Spark::LogLevel::Warn, Spark::LogCategory::Scripting,
                       "[Script] applyForce ignored: entity %u is not a Dynamic rigid body.",
                       static_cast<uint32_t>(entity));
        return;
    }

    auto* body = rb->physicsBodyHandle.As<PhysicsBody>();
    if (!body)
    {
        // PhysicsUpdateSystem creates the Jolt body on its first tick after the
        // component is added; a force issued before then has nothing to act on.
        SPARK_LOG_ONCE(Spark::LogLevel::Warn, Spark::LogCategory::Scripting,
                       "[Script] applyForce ignored: entity %u has no physics body yet.",
                       static_cast<uint32_t>(entity));
        return;
    }

    // Accumulated by Jolt and integrated over the next simulation step; the
    // body is woken if it was sleeping.
    body->ApplyForce(force);
}

// Scripts call playSound()/playAnimation() from Update() every frame (EnemyPatrol requests "walk" each tick), so
// both stay cheap and idempotent, and warn at most once per call site: they only record the request on the entity
// in the bound World, on the game thread that runs the script. AudioUpdateSystem and AnimationUpdateSystem act on
// it the next time their ECS phase runs.
void ASPlaySound(EntityID entity, const std::string& soundName)
{
    World* world = FindBoundWorldFor(entity);
    if (!world)
    {
        SPARK_LOG_ONCE(Spark::LogLevel::Warn, Spark::LogCategory::Scripting,
                       "[Script] playSound ignored: entity %u is not alive in the bound World.",
                       static_cast<uint32_t>(entity));
        return;
    }
    if (!IsValidScriptAssetName(soundName))
    {
        SPARK_LOG_ONCE(Spark::LogLevel::Warn, Spark::LogCategory::Scripting,
                       "[Script] playSound ignored on entity %u: the sound name must be 1-%zu printable characters.",
                       static_cast<uint32_t>(entity), kMaxScriptAssetNameLength);
        return;
    }

    auto& registry = world->GetRegistry();
    auto& cues = registry.get_or_emplace<ScriptAudioCues>(entity);
    ++cues.requested;
    if (cues.pending.size() >= ScriptAudioCues::kMaxPending)
    {
        ++cues.dropped;
        SPARK_LOG_ONCE(Spark::LogLevel::Warn, Spark::LogCategory::Scripting,
                       "[Script] playSound('%s') dropped on entity %u: %zu cues are already pending.",
                       soundName.c_str(), static_cast<uint32_t>(entity), ScriptAudioCues::kMaxPending);
        return;
    }

    ScriptAudioCues::Cue cue;
    cue.soundName = soundName;
    if (const Transform* transform = registry.try_get<Transform>(entity))
    {
        cue.position = transform->position;
        cue.positional = true;
    }
    cues.pending.push_back(std::move(cue));
}

void ASPlayAnimation(EntityID entity, const std::string& animName)
{
    World* world = FindBoundWorldFor(entity);
    AnimationController* controller = world ? world->GetRegistry().try_get<AnimationController>(entity) : nullptr;
    if (!controller)
    {
        // A controller is authored with the entity's clip list; creating one here would animate nothing.
        SPARK_LOG_ONCE(Spark::LogLevel::Warn, Spark::LogCategory::Scripting,
                       "[Script] playAnimation ignored: entity %u has no AnimationController in the bound World.",
                       static_cast<uint32_t>(entity));
        return;
    }
    if (!IsValidScriptAssetName(animName))
    {
        SPARK_LOG_ONCE(Spark::LogLevel::Warn, Spark::LogCategory::Scripting,
                       "[Script] playAnimation ignored on entity %u: the clip name must be 1-%zu printable characters.",
                       static_cast<uint32_t>(entity), kMaxScriptAssetNameLength);
        return;
    }
    const auto& clips = controller->availableAnimations;
    if (!clips.empty() && std::find(clips.begin(), clips.end(), animName) == clips.end())
    {
        SPARK_LOG_ONCE(Spark::LogLevel::Warn, Spark::LogCategory::Scripting,
                       "[Script] playAnimation('%s') ignored: entity %u does not list that clip.", animName.c_str(),
                       static_cast<uint32_t>(entity));
        return;
    }

    // Re-requesting the clip that is already playing (the per-frame "walk") must not restart it.
    if (controller->playing && controller->currentAnimation == animName)
    {
        return;
    }

    controller->currentAnimation = animName;
    controller->currentTime = 0.0f;
    controller->normalizedTime = 0.0f;
    controller->playing = true;
}

EntityID ASGetEntityByName(const std::string& name)
{
    auto* world = AngelScriptEngine::ResolveActiveScriptWorld();
    if (!world)
        return entt::null;

    // Search entities with NameComponent for matching name
    auto view = world->GetRegistry().view<NameComponent>();
    for (auto entity : view)
    {
        if (world->GetComponent<NameComponent>(entity)->name == name)
            return entity;
    }
    return entt::null;
}

EntityID ASGetSelf()
{
    return AngelScriptEngine::GetExecutingEntity();
}

float ASGetDeltaTime()
{
    return AngelScriptEngine::GetCurrentDeltaTime();
}

void ASFireEvent(const std::string& eventName)
{
    if (eventName.empty())
    {
        SPARK_LOG_ONCE(Spark::LogLevel::Warn, Spark::LogCategory::Scripting,
                       "[Script] fireEvent ignored: event name is empty.");
        return;
    }

    auto* ctx = EngineContext::Get();
    Spark::EventBus* bus = ctx ? ctx->GetEventBus() : nullptr;
    if (!bus)
    {
        SPARK_LOG_ONCE(Spark::LogLevel::Warn, Spark::LogCategory::Scripting,
                       "[Script] fireEvent('%s') dropped: no EventBus is registered on EngineContext.",
                       eventName.c_str());
        return;
    }

    // Published synchronously on the calling (game) thread, so subscribers see
    // the event before the script's callback returns.
    Spark::ScriptEvent event;
    event.eventName = eventName;
    event.sourceEntity = static_cast<uint32_t>(AngelScriptEngine::GetExecutingEntity());
    bus->Publish(event);
}

static DebugTraceCallback g_debugTraceCallback = nullptr;

void ASDebugTrace(uint32_t nodeId, const std::string& nodeName, const std::string& output)
{
    SPARK_LOG_INFO(Spark::LogCategory::Scripting, "[Trace] Node %u (%s): %s", nodeId, nodeName.c_str(), output.c_str());
    if (g_debugTraceCallback)
        g_debugTraceCallback(nodeId, nodeName.c_str(), output.c_str());
}

void ASSetDebugTraceCallback(DebugTraceCallback callback)
{
    g_debugTraceCallback = callback;
}

// ============================================================================
// Executing-entity query (shared by both the real and stub builds)
// ============================================================================

#ifdef SPARK_ANGELSCRIPT_SUPPORT
namespace
{
    /// asIScriptContext user-data slot holding a pointer to the executing
    /// script's EntityID ('SPEN'); distinct from slot 0 so add-ons keep theirs.
    constexpr asPWORD kExecutingEntityUserDataType = 0x5350454E;
} // namespace
#endif

EntityID AngelScriptEngine::GetExecutingEntity()
{
#ifdef SPARK_ANGELSCRIPT_SUPPORT
    asIScriptContext* active = asGetActiveContext();
    if (!active)
        return entt::null;
    const auto* entity = static_cast<const EntityID*>(active->GetUserData(kExecutingEntityUserDataType));
    return entity ? *entity : entt::null;
#else
    return entt::null;
#endif
}

// ============================================================================
// Fault state query (shared by both the real and stub builds)
// ============================================================================

bool AngelScriptEngine::IsScriptFaulted(EntityID entity) const
{
    auto it = m_entityScripts.find(entity);
    return it != m_entityScripts.end() && it->second.faulted;
}

// ============================================================================
// Sandbox security configuration (shared by both the real and stub builds —
// stages the level/whitelist/blacklist so Initialize() can apply them before
// RegisterEngineAPI() runs; see RegisterGuardedFunction).
// ============================================================================

void AngelScriptEngine::ConfigureSandboxSecurity(Spark::ScriptSecurityLevel level,
                                                 const std::vector<std::string>& allowedFunctions,
                                                 const std::vector<std::string>& blockedFunctions)
{
    m_pendingSecurityLevel = level;
    m_pendingAllowedFunctions = allowedFunctions;
    m_pendingBlockedFunctions = blockedFunctions;
    m_sandboxConfigPending = true;

    if (m_sandbox)
    {
        // Initialize() already registered the engine API through
        // RegisterGuardedFunction under the settings in force then, and
        // AngelScript cannot unregister a global function. Applying the new
        // level to the live sandbox would make it report a policy that is not
        // enforced, so the live sandbox is left alone (its function policy is
        // locked) and the configuration only takes effect at the next Initialize().
        LogError("ConfigureSandboxSecurity called after Initialize(): the engine API is already registered "
                 "under the previous security settings and cannot change at runtime. The new settings are "
                 "staged for the next Initialize(); call this before Initialize() instead.");
    }
}

// ============================================================================
// Client/server context enforcement (shared by both builds — pure lookup logic
// with no AngelScript dependency; the metadata that populates m_classContexts
// is recorded only in the real build, so under the stub every class is Shared).
// ============================================================================

AngelScriptEngine::ScriptContext AngelScriptEngine::GetClassContext(const std::string& moduleName,
                                                                    const std::string& className) const
{
    auto it = m_classContexts.find(moduleName + "::" + className);
    return it != m_classContexts.end() ? it->second : ScriptContext::Shared;
}

bool AngelScriptEngine::IsClassContextAllowed(ScriptContext classContext) const
{
    // Shared classes run everywhere. A tagged class only attaches when the
    // engine's current context matches its tag.
    if (classContext == ScriptContext::Shared)
    {
        return true;
    }
    return classContext == m_scriptContext;
}

// ============================================================================
// SPARK_ANGELSCRIPT_SUPPORT — real implementation
// ============================================================================

#ifdef SPARK_ANGELSCRIPT_SUPPORT

// -------------------------------------------------------------------------
// Initialize / Shutdown
// -------------------------------------------------------------------------

bool AngelScriptEngine::Initialize()
{
    SPARK_TRACE_ENTER(Spark::LogCategory::Scripting);
    SPARK_LOG_INFO(Spark::LogCategory::Scripting, "AngelScriptEngine initializing...");

    if (m_engine)
    {
        // A successful Initialize() always leaves this engine as GetInstance(), as the full
        // path below does. Another engine initialized and shut down since this one started
        // clears s_instance, and a caller re-initializing this still-running engine (a
        // lifecycle boot after an unfinished one) then published an engine GetInstance()
        // did not name.
        LogWarning("Already initialized.");
        s_instance = this;
        return true;
    }

    m_engine = asCreateScriptEngine();
    if (!m_engine)
    {
        SetLastError("Failed to create AngelScript engine.");
        LogError(m_lastError);
        return false;
    }

    // Set the message callback so compilation/runtime errors are captured.
    // Registration errors arrive through it too; the first one is kept for the
    // configuration probe below.
    m_engine->SetMessageCallback(asFUNCTION(MessageCallback), this, asCALL_CDECL);
    m_engine->SetEngineProperty(asEP_MAX_NESTED_CALLS, 128);
    m_engine->SetEngineProperty(asEP_MAX_STACK_SIZE, 256ULL * 1024);
    m_firstCompileError.clear();

    RegisterStandardLibrary();

    // Construct + configure the sandbox BEFORE the engine API is registered.
    // RegisterGlobalFunctions()/AutoRegisterReflectedTypes() (called from
    // RegisterEngineAPI() below) route every native function through
    // RegisterGuardedFunction, which consults m_sandbox->IsFunctionAllowed()
    // at registration time — a non-whitelisted function is simply never
    // bound to the AngelScript engine. That gate only works if m_sandbox
    // (and any pending whitelist/blacklist from ConfigureSandboxSecurity)
    // exists BEFORE registration runs; previously m_sandbox was constructed
    // one call AFTER RegisterEngineAPI(), so it was null at registration
    // time and Strict-mode whitelisting had no effect whatsoever.
    m_sandbox = std::make_unique<Spark::ScriptSandbox>();
    if (m_sandboxConfigPending)
    {
        m_sandbox->SetSecurityLevel(m_pendingSecurityLevel);
        for (const auto& name : m_pendingAllowedFunctions)
            m_sandbox->AddAllowedFunction(name);
        for (const auto& name : m_pendingBlockedFunctions)
            m_sandbox->AddBlockedFunction(name);
    }
    m_sandbox->RegisterConsoleCommands();

    RegisterEngineAPI();
    // The API is now bound under the sandbox's level and lists; freeze them so
    // `sandbox.level` or a late ConfigureSandboxSecurity() cannot report a
    // policy the registered functions do not follow.
    m_sandbox->LockFunctionPolicy();

    // AngelScript only reports a rejected native registration as "Invalid
    // configuration" when the first module builds, so every script would fail
    // later with a misleading per-module error. Build an empty probe module now
    // and fail closed with the registration diagnostic instead.
    asIScriptModule* probe = m_engine->GetModule("$config_probe", asGM_ALWAYS_CREATE);
    const int probeResult = probe ? probe->Build() : asERROR;
    if (probe)
    {
        probe->Discard();
    }
    if (probeResult < 0)
    {
        SetLastError("Script engine API registration is invalid on this platform: " + m_firstCompileError);
        LogError(m_lastError);
        m_engine->ShutDownAndRelease();
        m_engine = nullptr;
        return false;
    }

    const char* securityLevelStr = m_sandbox->GetSecurityLevel() == Spark::ScriptSecurityLevel::Unrestricted
                                       ? "Unrestricted"
                                   : m_sandbox->GetSecurityLevel() == Spark::ScriptSecurityLevel::Standard ? "Standard"
                                                                                                           : "Strict";
    LogInfo(std::string("Script sandbox initialized (security level: ") + securityLevelStr + ").");

    s_instance = this;
    LogInfo("Initialized successfully.");
    return true;
}

void AngelScriptEngine::Shutdown()
{
    SPARK_TRACE_ENTER(Spark::LogCategory::Scripting);
    SPARK_LOG_INFO(Spark::LogCategory::Scripting, "AngelScriptEngine shutting down...");

    // Stop contact dispatch before the instances it would call are released.
    ConnectEventBus(nullptr);

    // Detach and clean up every entity script.
    for (auto& [entityID, instance] : m_entityScripts)
    {
        CleanupScriptInstance(instance);
    }
    m_entityScripts.clear();
    m_modules.clear();
    m_moduleFilePaths.clear();
    m_classContexts.clear();
    m_currentDeltaTime = 0.0f;

    if (m_engine)
    {
        m_engine->ShutDownAndRelease();
        m_engine = nullptr;
    }

    if (s_instance == this)
    {
        s_instance = nullptr;
    }
    LogInfo("Shut down.");
}

// -------------------------------------------------------------------------
// Script Compilation
// -------------------------------------------------------------------------

namespace
{
    std::string NormalizeIncludeDedupKey(const fs::path& p)
    {
        std::string key = Spark::FileUtils::TryPathToUtf8(p).value_or("");
        std::replace(key.begin(), key.end(), '\\', '/');
#ifdef _WIN32
        std::transform(key.begin(), key.end(), key.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
#endif
        return key;
    }

    bool IsPathContainedInRoot(const fs::path& candidate, const fs::path& root)
    {
        if (root.empty() || candidate.empty())
            return false;

        auto rootIt = root.begin();
        auto candIt = candidate.begin();
        for (; rootIt != root.end(); ++rootIt, ++candIt)
        {
            if (candIt == candidate.end())
                return false;
#ifdef _WIN32
            const std::string a = Spark::FileUtils::TryPathToUtf8(*rootIt).value_or("");
            const std::string b = Spark::FileUtils::TryPathToUtf8(*candIt).value_or("");
            if (a.empty() || a.size() != b.size())
                return false;
            const bool eq = std::equal(a.begin(), a.end(), b.begin(), [](unsigned char ca, unsigned char cb)
                                       { return std::tolower(ca) == std::tolower(cb); });
            if (!eq)
                return false;
#else
            if (*rootIt != *candIt)
                return false;
#endif
        }
        return true;
    }
} // namespace

void AngelScriptEngine::ConfigureBuilderIncludes(CScriptBuilder& builder, IncludeBuildContext& includeCtx,
                                                 const std::string& rootFilePath, bool allowFileIncludes)
{
    includeCtx = IncludeBuildContext{};
    includeCtx.engine = this;
    includeCtx.allowFileIncludes = allowFileIncludes;

    if (allowFileIncludes && !rootFilePath.empty())
    {
        std::error_code ec;
        const fs::path parsedRootFile = Spark::FileUtils::PathFromUtf8(rootFilePath);
        const fs::path absFile = fs::absolute(parsedRootFile, ec);
        const fs::path effectiveFile = ec ? parsedRootFile : absFile;
        fs::path parentDir = effectiveFile.parent_path();
        if (parentDir.empty())
        {
            ec.clear();
            parentDir = fs::current_path(ec);
        }
        ec.clear();
        fs::path canonRoot = fs::weakly_canonical(parentDir, ec);
        includeCtx.canonicalRoot = ec ? parentDir.lexically_normal() : std::move(canonRoot);

        ec.clear();
        const fs::path canonFile = fs::weakly_canonical(effectiveFile, ec);
        includeCtx.includedFiles.insert(NormalizeIncludeDedupKey(ec ? effectiveFile.lexically_normal() : canonFile));
    }

    builder.SetIncludeCallback(&AngelScriptEngine::ScriptIncludeCallback, &includeCtx);
}

int AngelScriptEngine::ScriptIncludeCallback(const char* include, const char* from, CScriptBuilder* builder,
                                             void* userParam)
{
    auto* ctx = static_cast<IncludeBuildContext*>(userParam);
    const auto reject = [&](const std::string& reason) -> int
    {
        const char* section = (from && from[0] != '\0') ? from : "include";
        if (ctx && ctx->engine && ctx->engine->m_engine)
        {
            ctx->engine->m_engine->WriteMessage(section, 0, 0, asMSGTYPE_ERROR, reason.c_str());
        }
        else if (ctx && ctx->engine)
        {
            ctx->engine->SetLastError(reason);
        }
        return -1;
    };

    if (!ctx || !ctx->engine || !builder)
    {
        return -1;
    }

    if (ctx->engine->m_sandbox && ctx->engine->m_sandbox->GetSecurityLevel() == Spark::ScriptSecurityLevel::Strict)
    {
        return reject("#include directives are forbidden under ScriptSecurityLevel::Strict.");
    }

    if (!ctx->allowFileIncludes || ctx->canonicalRoot.empty())
    {
        return reject("#include directives are disabled for in-memory script compilation.");
    }

    const std::string incStr = include ? include : "";
    if (incStr.empty() || !Spark::IsVirtualPathSafe(incStr))
    {
        return reject("Rejected unsafe #include path '" + incStr + "'.");
    }

    fs::path baseDir = ctx->canonicalRoot;
    if (from && from[0] != '\0')
    {
        const fs::path fromPath = Spark::FileUtils::PathFromUtf8(from);
        if (fromPath.has_parent_path())
        {
            std::error_code fromEc;
            const fs::path canonFromDir = fs::weakly_canonical(fromPath.parent_path(), fromEc);
            if (!fromEc && IsPathContainedInRoot(canonFromDir, ctx->canonicalRoot))
            {
                baseDir = canonFromDir;
            }
        }
    }

    const fs::path relPath = Spark::FileUtils::PathFromUtf8(incStr).lexically_normal();
    const fs::path lexicalCandidate = (baseDir / relPath).lexically_normal();
    if (!IsPathContainedInRoot(lexicalCandidate, ctx->canonicalRoot))
    {
        return reject("#include path '" + incStr + "' escapes the script root directory.");
    }

    // Reject symlinks/reparse points along every relative component before opening.
    fs::path walk = baseDir;
    for (const auto& part : relPath)
    {
        if (part.empty() || part == ".")
            continue;
        walk /= part;
        std::error_code symEc;
        const fs::file_status symStatus = fs::symlink_status(walk, symEc);
        if (symEc || fs::is_symlink(symStatus))
        {
            return reject("Rejected missing or symlinked #include path '" + incStr + "'.");
        }
    }

    std::error_code canonEc;
    const fs::path canonicalCandidate = fs::weakly_canonical(lexicalCandidate, canonEc);
    if (canonEc || !IsPathContainedInRoot(canonicalCandidate, ctx->canonicalRoot))
    {
        return reject("#include path '" + incStr + "' resolves outside the script root directory.");
    }

    std::error_code statusEc;
    const fs::file_status status = fs::symlink_status(canonicalCandidate, statusEc);
    if (statusEc || fs::is_symlink(status) || !fs::is_regular_file(status))
    {
        return reject("#include target '" + incStr + "' is not a regular file.");
    }

    const std::string dedupKey = NormalizeIncludeDedupKey(canonicalCandidate);
    if (!ctx->includedFiles.insert(dedupKey).second)
    {
        return 0; // Already included in this module build.
    }

    constexpr std::uintmax_t kMaxIncludeFileBytes = 4ULL * 1024u * 1024u;
    std::error_code sizeEc;
    const std::uintmax_t reportedBytes = fs::file_size(canonicalCandidate, sizeEc);
    if (sizeEc || reportedBytes > kMaxIncludeFileBytes)
    {
        return reject("#include target '" + incStr + "' exceeds maximum allowed size (4 MiB).");
    }

    std::ifstream in(canonicalCandidate, std::ios::binary);
    if (!in.is_open())
    {
        return reject("Failed to open #include target '" + incStr + "'.");
    }

    std::string content;
    content.reserve(static_cast<size_t>(reportedBytes));
    char chunk[16384];
    while (in.read(chunk, sizeof(chunk)) || in.gcount() > 0)
    {
        const auto got = static_cast<size_t>(in.gcount());
        if (content.size() + got > kMaxIncludeFileBytes)
        {
            return reject("#include target '" + incStr + "' exceeds maximum allowed size (4 MiB).");
        }
        content.append(chunk, got);
        if (in.eof())
        {
            break;
        }
    }
    if (in.bad())
    {
        return reject("I/O error while reading #include target '" + incStr + "'.");
    }

    std::string sectionName = Spark::FileUtils::TryPathToUtf8(canonicalCandidate).value_or(incStr);
    std::replace(sectionName.begin(), sectionName.end(), '\\', '/');
    return builder->AddSectionFromMemory(sectionName.c_str(), content.c_str(),
                                         static_cast<unsigned int>(content.size()));
}

bool AngelScriptEngine::CompileScriptFile(const std::string& scriptPath)
{
    if (scriptPath.empty())
    {
        SetLastError("Script file path must not be empty.");
        LogError(m_lastError);
        return false;
    }
    if (!m_engine)
    {
        SetLastError("Engine not initialized.");
        return false;
    }

    // Derive module name from the filename stem without routing through Windows ANSI code page.
    fs::path path = Spark::FileUtils::PathFromUtf8(scriptPath);
    std::string moduleName = Spark::FileUtils::TryPathToUtf8(path.stem()).value_or("");
    if (moduleName.empty())
    {
        SetLastError("Invalid script file path '" + scriptPath + "'.");
        LogError(m_lastError);
        return false;
    }

    m_firstCompileError.clear();
    CScriptBuilder builder;
    IncludeBuildContext includeCtx;
    ConfigureBuilderIncludes(builder, includeCtx, scriptPath, true);

    int result = builder.StartNewModule(m_engine, moduleName.c_str());
    if (result < 0)
    {
        SetLastError("Failed to start new module '" + moduleName + "'.");
        LogError(m_lastError);
        // StartNewModule (asGM_ALWAYS_CREATE) discards any previous module of this name even on
        // failure; drop the stale pointer so AttachScript cannot dereference freed memory.
        m_modules.erase(moduleName);
        return false;
    }

    result = builder.AddSectionFromFile(scriptPath.c_str());
    if (result < 0)
    {
        SetLastError("Failed to add script section from file '" + scriptPath + "'.");
        LogError(m_lastError);
        // StartNewModule already discarded any previous module of this name; drop the stale pointer.
        m_modules.erase(moduleName);
        return false;
    }

    result = builder.BuildModule();
    if (result < 0)
    {
        SetLastError("Compilation failed for module '" + moduleName + "': " + m_firstCompileError);
        Spark::LogScriptCompileError(m_lastError, !m_firstCompileError.empty());
        // StartNewModule already discarded any previous module of this name; drop the stale pointer.
        m_modules.erase(moduleName);
        return false;
    }

    asIScriptModule* mod = m_engine->GetModule(moduleName.c_str());
    if (mod)
    {
        m_modules[moduleName] = mod;
    }

    // Recorded absolute so HotReloadModule() finds the file after the working directory changes.
    std::error_code absoluteError;
    const fs::path absolutePath = fs::absolute(path, absoluteError);
    m_moduleFilePaths[moduleName] = absoluteError ? scriptPath : absolutePath.lexically_normal().string();
    RecordModuleContexts(builder, moduleName);

    LogInfo("Compiled script file: " + scriptPath + " -> module '" + moduleName + "'.");
    return true;
}

bool AngelScriptEngine::CompileScriptFromString(const std::string& script, const std::string& moduleName)
{
    if (moduleName.empty())
    {
        SetLastError("Module name must not be empty.");
        LogError(m_lastError);
        return false;
    }
    if (script.empty())
    {
        SetLastError("Inline script source must not be empty.");
        LogError(m_lastError);
        return false;
    }
    if (!m_engine)
    {
        SetLastError("Engine not initialized.");
        return false;
    }

    m_firstCompileError.clear();
    CScriptBuilder builder;
    IncludeBuildContext includeCtx;
    ConfigureBuilderIncludes(builder, includeCtx, {}, false);

    // An in-memory compile supersedes any prior file-backed module of the same name.
    m_moduleFilePaths.erase(moduleName);

    int result = builder.StartNewModule(m_engine, moduleName.c_str());
    if (result < 0)
    {
        SetLastError("Failed to start new module '" + moduleName + "'.");
        LogError(m_lastError);
        // StartNewModule (asGM_ALWAYS_CREATE) discards any previous module of this name even on
        // failure; drop the stale pointer so AttachScript cannot dereference freed memory.
        m_modules.erase(moduleName);
        return false;
    }

    // The section is named after the module so compile and runtime diagnostics
    // read "<module>:<line>" instead of an anonymous "inline:<line>".
    result = builder.AddSectionFromMemory(moduleName.c_str(), script.c_str(), static_cast<unsigned int>(script.size()));
    if (result < 0)
    {
        SetLastError("Failed to add inline script section for module '" + moduleName + "'.");
        LogError(m_lastError);
        // StartNewModule already discarded any previous module of this name; drop the stale pointer.
        m_modules.erase(moduleName);
        return false;
    }

    result = builder.BuildModule();
    if (result < 0)
    {
        SetLastError("Compilation failed for module '" + moduleName + "': " + m_firstCompileError);
        Spark::LogScriptCompileError(m_lastError, !m_firstCompileError.empty());
        // StartNewModule already discarded any previous module of this name; drop the stale pointer.
        m_modules.erase(moduleName);
        return false;
    }

    asIScriptModule* mod = m_engine->GetModule(moduleName.c_str());
    if (mod)
    {
        m_modules[moduleName] = mod;
    }

    RecordModuleContexts(builder, moduleName);

    LogInfo("Compiled inline script -> module '" + moduleName + "'.");
    return true;
}

// -------------------------------------------------------------------------
// Client/server context metadata
// -------------------------------------------------------------------------

void AngelScriptEngine::RecordModuleContexts(CScriptBuilder& builder, const std::string& moduleName)
{
    asIScriptModule* mod = m_engine->GetModule(moduleName.c_str());
    if (!mod)
    {
        return;
    }

    const asUINT typeCount = mod->GetObjectTypeCount();
    for (asUINT i = 0; i < typeCount; ++i)
    {
        asITypeInfo* type = mod->GetObjectTypeByIndex(i);
        if (!type)
        {
            continue;
        }

        ScriptContext ctx = ScriptContext::Shared;
        for (const std::string& meta : builder.GetMetadataForType(type->GetTypeId()))
        {
            // Case-insensitive match against the recognised context tags.
            std::string tag;
            tag.reserve(meta.size());
            for (char c : meta)
            {
                tag.push_back((c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c);
            }

            if (tag == "server")
            {
                ctx = ScriptContext::Server;
            }
            else if (tag == "client")
            {
                ctx = ScriptContext::Client;
            }
            else if (tag == "shared")
            {
                ctx = ScriptContext::Shared;
            }
        }

        // Keyed by "module::class" so a recompile (hot-reload) refreshes the
        // record; a class that dropped its tag reverts to the Shared default.
        const std::string key = moduleName + "::" + type->GetName();
        if (ctx == ScriptContext::Shared)
        {
            m_classContexts.erase(key);
        }
        else
        {
            m_classContexts[key] = ctx;
        }
    }
}

// -------------------------------------------------------------------------
// Entity Script Binding
// -------------------------------------------------------------------------

bool AngelScriptEngine::AttachScript(EntityID entity, const std::string& className, const std::string& moduleName)
{
    if (className.empty() || moduleName.empty())
    {
        SetLastError("Class name and module name must not be empty.");
        LogError(m_lastError);
        return false;
    }
    if (!m_engine)
    {
        SetLastError("Engine not initialized.");
        return false;
    }

    // If this entity already has a script attached, detach it first.
    auto existingIt = m_entityScripts.find(entity);
    if (existingIt != m_entityScripts.end())
    {
        CleanupScriptInstance(existingIt->second);
        m_entityScripts.erase(existingIt);
    }

    // Look up the compiled module.
    auto modIt = m_modules.find(moduleName);
    if (modIt == m_modules.end())
    {
        SetLastError("Module '" + moduleName + "' not found.");
        LogError(m_lastError);
        return false;
    }
    asIScriptModule* mod = modIt->second;

    // Find the type info for the requested class.
    asITypeInfo* typeInfo = mod->GetTypeInfoByName(className.c_str());
    if (!typeInfo)
    {
        SetLastError("Class '" + className + "' not found in module '" + moduleName + "'.");
        LogError(m_lastError);
        return false;
    }

    // Enforce the client/server boundary: a class tagged [server]/[client]
    // (recorded at compile time in m_classContexts) must not attach when it
    // conflicts with the engine's current execution context. Shared/untagged
    // classes always attach. This is the multiplayer authority separation the
    // header advertises — without it, client-only logic could run on the
    // dedicated server and vice-versa.
    const ScriptContext classCtx = GetClassContext(moduleName, className);
    if (!IsClassContextAllowed(classCtx))
    {
        const char* classCtxStr = classCtx == ScriptContext::Server ? "[server]" : "[client]";
        SetLastError("Skipped attaching '" + className + "': its " + classCtxStr +
                     " context conflicts with the current script execution context.");
        LogInfo(m_lastError);
        return false;
    }

    // Find factory function (default constructor: "ClassName @ClassName()").
    std::string factoryDecl = className + " @" + className + "()";
    asIScriptFunction* factory = typeInfo->GetFactoryByDecl(factoryDecl.c_str());
    if (!factory)
    {
        SetLastError("No default factory for class '" + className + "'.");
        LogError(m_lastError);
        return false;
    }

    // Create a context and execute the factory.
    asIScriptContext* ctx = m_engine->CreateContext();
    if (!ctx)
    {
        SetLastError("Failed to create context for factory call.");
        LogError(m_lastError);
        return false;
    }

    // The constructor runs script-authored code just like Start()/Update()/
    // OnCollision() below — it must be wired to the same sandbox line
    // callback, or a malicious/runaway ctor runs with zero instruction,
    // time, or memory enforcement (Execute() previously ran with no
    // callback installed here).
    if (m_sandbox)
    {
        m_sandbox->BeginExecution(className + "::<ctor>");
        ctx->SetLineCallback(asFUNCTION(Spark::ScriptSandbox::LineCallback), m_sandbox.get(), asCALL_CDECL);
    }

    // The constructor may call natives such as fireEvent(); expose the entity
    // being attached for its duration. DispatchCallback repoints the slot at
    // the stored ScriptInstance before every later call.
    const EntityID attachingEntity = entity;
    ctx->SetUserData(const_cast<EntityID*>(&attachingEntity), kExecutingEntityUserDataType);
    ctx->Prepare(factory);
    int execResult = ctx->Execute();

    if (m_sandbox)
    {
        m_sandbox->EndExecution();
    }
    ctx->SetUserData(nullptr, kExecutingEntityUserDataType);

    if (execResult != asEXECUTION_FINISHED)
    {
        SetLastError(DescribeScriptFault(ctx, execResult, "Constructor of class '" + className + "'"));
        LogError(m_lastError);
        ctx->Release();
        return false;
    }

    // Retrieve the created object.
    void* retAddr = ctx->GetAddressOfReturnValue();
    if (!retAddr)
    {
        SetLastError("Factory returned no address for class '" + className + "'.");
        LogError(m_lastError);
        ctx->Release();
        return false;
    }
    asIScriptObject* obj = *static_cast<asIScriptObject**>(retAddr);
    if (!obj)
    {
        SetLastError("Factory returned null for class '" + className + "'.");
        LogError(m_lastError);
        ctx->Release();
        return false;
    }
    obj->AddRef();

    // Populate VisualScript's generated `uint selfEntity` field when present so
    // attached visual scripts address their own entity without string rewriting.
    const asUINT propCount = obj->GetPropertyCount();
    for (asUINT i = 0; i < propCount; ++i)
    {
        const char* propName = obj->GetPropertyName(i);
        if (propName && std::strcmp(propName, "selfEntity") == 0 && obj->GetPropertyTypeId(i) == asTYPEID_UINT32)
        {
            if (void* propAddr = obj->GetAddressOfProperty(i))
            {
                *static_cast<asDWORD*>(propAddr) = static_cast<asDWORD>(entity);
            }
            break;
        }
    }

    // Guard against re-entrant AttachScript(entity, ...) triggered inside the constructor.
    auto reentrantIt = m_entityScripts.find(entity);
    if (reentrantIt != m_entityScripts.end())
    {
        CleanupScriptInstance(reentrantIt->second);
        m_entityScripts.erase(reentrantIt);
    }

    // Build the ScriptInstance record.
    ScriptInstance instance;
    instance.object = obj;
    instance.typeInfo = typeInfo;
    instance.context = ctx;
    instance.className = className;
    instance.moduleName = moduleName;
    instance.entity = entity;
    instance.generation = ++m_nextScriptGeneration;

    CacheScriptMethods(instance);

    m_entityScripts[entity] = instance;
    LogInfo("Attached script '" + className + "' to entity " + std::to_string(static_cast<uint32_t>(entity)) + ".");
    return true;
}

void AngelScriptEngine::DetachScript(EntityID entity)
{
    auto it = m_entityScripts.find(entity);
    if (it != m_entityScripts.end())
    {
        CleanupScriptInstance(it->second);
        m_entityScripts.erase(it);
    }
}

// -------------------------------------------------------------------------
// Lifecycle Callback Dispatch
// -------------------------------------------------------------------------

void AngelScriptEngine::CallStart(EntityID entity)
{
    if (ScriptInstance* inst = GetScriptInstance(entity))
    {
        inst->started = true;
        DispatchCallback(*inst, inst->startMethod, "Start()", {});
    }
}

void AngelScriptEngine::CallUpdate(EntityID entity, float deltaTime)
{
    if (ScriptInstance* inst = GetScriptInstance(entity))
    {
        const float previousDeltaTime = m_currentDeltaTime;
        m_currentDeltaTime = std::isfinite(deltaTime) ? deltaTime : 0.0f;
        DispatchCallback(*inst, inst->updateMethod, "Update()",
                         [deltaTime](asIScriptContext* ctx) { ctx->SetArgFloat(0, deltaTime); });
        m_currentDeltaTime = previousDeltaTime;
    }
}

void AngelScriptEngine::PruneInvalidScripts(const World& world)
{
    for (auto it = m_entityScripts.begin(); it != m_entityScripts.end();)
    {
        if (!world.GetRegistry().valid(it->first))
        {
            CleanupScriptInstance(it->second);
            it = m_entityScripts.erase(it);
        }
        else
        {
            ++it;
        }
    }
}

uint64_t AngelScriptEngine::GetScriptGeneration(EntityID entity) const
{
    const auto it = m_entityScripts.find(entity);
    return it == m_entityScripts.end() ? 0 : it->second.generation;
}

bool AngelScriptEngine::IsScriptStarted(EntityID entity) const
{
    const auto it = m_entityScripts.find(entity);
    return it != m_entityScripts.end() && it->second.started;
}

std::size_t AngelScriptEngine::GetAttachedScriptCount() const
{
    return m_entityScripts.size();
}

void AngelScriptEngine::CallOnCollision(EntityID entity, EntityID other)
{
    if (ScriptInstance* inst = GetScriptInstance(entity))
    {
        DispatchCallback(*inst, inst->onCollisionMethod, "OnCollision()",
                         [other](asIScriptContext* ctx) { ctx->SetArgDWord(0, static_cast<asDWORD>(other)); });
    }
}

void AngelScriptEngine::CallOnTriggerEnter(EntityID entity, EntityID other)
{
    if (ScriptInstance* inst = GetScriptInstance(entity))
    {
        DispatchCallback(*inst, inst->onTriggerEnterMethod, "OnTriggerEnter()",
                         [other](asIScriptContext* ctx) { ctx->SetArgDWord(0, static_cast<asDWORD>(other)); });
    }
}

void AngelScriptEngine::CallOnTriggerExit(EntityID entity, EntityID other)
{
    if (ScriptInstance* inst = GetScriptInstance(entity))
    {
        DispatchCallback(*inst, inst->onTriggerExitMethod, "OnTriggerExit()",
                         [other](asIScriptContext* ctx) { ctx->SetArgDWord(0, static_cast<asDWORD>(other)); });
    }
}

void AngelScriptEngine::DispatchCallback(ScriptInstance& instance, asIScriptFunction* method, const char* callbackName,
                                         const std::function<void(asIScriptContext*)>& setArgs)
{
    if (instance.faulted || !method || !instance.context || !instance.object)
        return;

    // Snapshot everything needed across Execute() on the stack and pin the COM-style
    // context/object references: a callback may invoke fireEvent() whose subscribers
    // call DetachScript() or AttachScript() on this or other entities, invalidating
    // `instance` inside m_entityScripts while Execute() is still on the stack.
    const EntityID executingEntity = instance.entity;
    const uint64_t generation = instance.generation;
    const std::string className = instance.className;
    const std::string moduleName = instance.moduleName;
    const std::string where = "Script '" + className + "' (module '" + moduleName + "') " + callbackName;

    asIScriptContext* ctx = instance.context;
    asIScriptObject* obj = instance.object;
    ctx->AddRef();
    obj->AddRef();

    // A re-entrant dispatch into the same instance (script -> native -> Call*)
    // finds its context still executing; Prepare() refuses instead of
    // clobbering the outer call, so skip this callback without faulting.
    const int prepareResult = ctx->Prepare(method);
    if (prepareResult < 0)
    {
        SetLastError(where + " skipped: context could not be prepared (AngelScript code " +
                     std::to_string(prepareResult) + ").");
        LogError(m_lastError);
        obj->Release();
        ctx->Release();
        return;
    }
    ctx->SetObject(obj);
    void* previousUserData = ctx->SetUserData(const_cast<EntityID*>(&executingEntity), kExecutingEntityUserDataType);
    if (setArgs)
        setArgs(ctx);

    if (m_sandbox)
    {
        m_sandbox->BeginExecution(className + "::" + callbackName);
        ctx->SetLineCallback(asFUNCTION(Spark::ScriptSandbox::LineCallback), m_sandbox.get(), asCALL_CDECL);
    }

    const int result = ctx->Execute();

    if (m_sandbox)
    {
        m_sandbox->EndExecution();
    }

    ctx->SetUserData(previousUserData, kExecutingEntityUserDataType);

    if (result != asEXECUTION_FINISHED)
    {
        // Disable the instance only if the same attachment generation is still bound:
        // a detached script is already gone, and a newly attached replacement script
        // must not inherit the old instance's fault.
        const std::string diagnostic =
            DescribeScriptFault(ctx, result, where) + " Script disabled until it is re-attached or hot-reloaded.";
        auto it = m_entityScripts.find(executingEntity);
        if (it != m_entityScripts.end() && it->second.generation == generation)
        {
            it->second.faulted = true;
        }
        SetLastError(diagnostic);
        LogError(m_lastError);
    }

    obj->Release();
    ctx->Release();
}

std::string AngelScriptEngine::DescribeScriptFault(asIScriptContext* ctx, int execResult,
                                                   const std::string& where) const
{
    std::string reason;
    const char* section = nullptr;
    int line = 0;
    int column = 0;
    asIScriptFunction* function = nullptr;

    if (execResult == asEXECUTION_EXCEPTION)
    {
        const char* exception = ctx->GetExceptionString();
        reason = std::string("threw exception '") + (exception ? exception : "unknown") + "'";
        line = ctx->GetExceptionLineNumber(&column, &section);
        function = ctx->GetExceptionFunction();
    }
    else if (execResult == asEXECUTION_ABORTED)
    {
        reason = "was interrupted";
        if (m_sandbox && m_sandbox->WasTerminated())
        {
            const auto violations = m_sandbox->GetViolations();
            reason = "was terminated by sandbox";
            if (!violations.empty())
                reason += " (" + violations.back().details + ")";
        }
        // The aborted context keeps its call stack until the next Prepare(),
        // so the innermost frame still names the line that was running.
        line = ctx->GetLineNumber(0, &column, &section);
        function = ctx->GetFunction(0);
    }
    else
    {
        reason = "did not finish (AngelScript execution result " + std::to_string(execResult) + ")";
    }

    std::string description = where + " " + reason;
    if (section && line > 0)
    {
        description += " at " + std::string(section) + ":" + std::to_string(line) + ":" + std::to_string(column);
    }
    if (function)
    {
        description += std::string(" in '") + function->GetDeclaration(true, true) + "'";
    }
    return description + ".";
}

// -------------------------------------------------------------------------
// Engine API Registration
// -------------------------------------------------------------------------

void AngelScriptEngine::RegisterStandardLibrary()
{
    RegisterStdString(m_engine);
    RegisterScriptArray(m_engine, true);
}

void AngelScriptEngine::RegisterEngineAPI()
{
    RegisterMathTypes();
    RegisterComponentTypes();
    RegisterGlobalFunctions();
    AutoRegisterReflectedTypes();
}

namespace
{
    /// Script constructor Vector3(float x, float y, float z) (asCALL_CDECL_OBJLAST).
    void ConstructVector3(float x, float y, float z, DirectX::XMFLOAT3* self)
    {
        new (self) DirectX::XMFLOAT3(x, y, z);
    }

    float ASAbs(float x)
    {
        return std::fabs(x);
    }

    int ASRand()
    {
        thread_local std::mt19937 rng{std::random_device{}()};
        return static_cast<int>(rng() & 0x7FFFFFFFu);
    }

    DirectX::XMFLOAT3 ASNormalize(const DirectX::XMFLOAT3& v)
    {
        const float lenSq = v.x * v.x + v.y * v.y + v.z * v.z;
        if (!std::isfinite(lenSq) || lenSq <= 1e-12f)
        {
            return DirectX::XMFLOAT3{0.0f, 0.0f, 0.0f};
        }
        const float invLen = 1.0f / std::sqrt(lenSq);
        return DirectX::XMFLOAT3{v.x * invLen, v.y * invLen, v.z * invLen};
    }

    float ASDot(const DirectX::XMFLOAT3& a, const DirectX::XMFLOAT3& b)
    {
        const float d = a.x * b.x + a.y * b.y + a.z * b.z;
        return std::isfinite(d) ? d : 0.0f;
    }

    float ASDistance(const DirectX::XMFLOAT3& a, const DirectX::XMFLOAT3& b)
    {
        const float dx = a.x - b.x;
        const float dy = a.y - b.y;
        const float dz = a.z - b.z;
        const float lenSq = dx * dx + dy * dy + dz * dz;
        return (std::isfinite(lenSq) && lenSq >= 0.0f) ? std::sqrt(lenSq) : 0.0f;
    }
} // namespace

void AngelScriptEngine::RegisterMathTypes()
{
    // Register a lightweight Vector3 value type for script use. ALLFLOATS is
    // required for natives that return Vector3 by value (getPosition,
    // getRotation): on System V x86-64 (Linux/macOS) a three-float struct comes
    // back in XMM registers, and without the flag AngelScript refuses the
    // registration, which invalidates the whole engine configuration so that
    // no script can compile. Other ABIs ignore the flag.
    m_engine->RegisterObjectType("Vector3", sizeof(DirectX::XMFLOAT3),
                                 asOBJ_VALUE | asOBJ_POD | asGetTypeTraits<DirectX::XMFLOAT3>() |
                                     asOBJ_APP_CLASS_ALLFLOATS);
    m_engine->RegisterObjectProperty("Vector3", "float x", asOFFSET(DirectX::XMFLOAT3, x));
    m_engine->RegisterObjectProperty("Vector3", "float y", asOFFSET(DirectX::XMFLOAT3, y));
    m_engine->RegisterObjectProperty("Vector3", "float z", asOFFSET(DirectX::XMFLOAT3, z));
    // POD without a default constructor: `Vector3 v;` stays legal, and the visual script
    // compiler emits `Vector3(x, y, z)` for Vector3 literals.
    m_engine->RegisterObjectBehaviour("Vector3", asBEHAVE_CONSTRUCT, "void f(float, float, float)",
                                      asFUNCTION(ConstructVector3), asCALL_CDECL_OBJLAST);

    // Pure math intrinsics emitted by VisualScriptEmitNode (Abs, Random, RandomRange,
    // Normalize, DotProduct, Distance).
    m_engine->RegisterGlobalFunction("float abs(float)", asFUNCTION(ASAbs), asCALL_CDECL);
    m_engine->RegisterGlobalFunction("int rand()", asFUNCTION(ASRand), asCALL_CDECL);
    m_engine->RegisterGlobalFunction("Vector3 normalize(const Vector3 &in)", asFUNCTION(ASNormalize), asCALL_CDECL);
    m_engine->RegisterGlobalFunction("float dot(const Vector3 &in, const Vector3 &in)", asFUNCTION(ASDot),
                                     asCALL_CDECL);
    m_engine->RegisterGlobalFunction("float distance(const Vector3 &in, const Vector3 &in)", asFUNCTION(ASDistance),
                                     asCALL_CDECL);
}

void AngelScriptEngine::RegisterComponentTypes()
{
    // Register EntityID as a simple typedef (uint32).
    m_engine->RegisterTypedef("EntityID", "uint32");

    // `Transform@` is a reference-counted ScriptTransformRef that stores only the
    // EntityID; position/rotation/scale are virtual properties that re-resolve the
    // entity on every access. It must never be a raw pointer into ECS storage: a
    // script can keep the handle past destroyEntity() or World teardown.
    int result = m_engine->RegisterObjectType("Transform", 0, asOBJ_REF);
    const auto check = [&result](const char* what)
    {
        if (result < 0)
            LogError(std::string("Transform script type registration failed at '") + what +
                     "', AngelScript error code " + std::to_string(result));
    };
    check("type");
    result = m_engine->RegisterObjectBehaviour("Transform", asBEHAVE_ADDREF, "void f()",
                                               asMETHOD(ScriptTransformRef, AddRef), asCALL_THISCALL);
    check("addref");
    result = m_engine->RegisterObjectBehaviour("Transform", asBEHAVE_RELEASE, "void f()",
                                               asMETHOD(ScriptTransformRef, Release), asCALL_THISCALL);
    check("release");
    result = m_engine->RegisterObjectMethod("Transform", "bool isValid() const", asMETHOD(ScriptTransformRef, IsValid),
                                            asCALL_THISCALL);
    check("isValid");
    result = m_engine->RegisterObjectMethod("Transform", "EntityID get_entity() const property",
                                            asMETHOD(ScriptTransformRef, GetEntity), asCALL_THISCALL);
    check("entity");
    result = m_engine->RegisterObjectMethod("Transform", "Vector3 get_position() const property",
                                            asMETHOD(ScriptTransformRef, GetPosition), asCALL_THISCALL);
    check("get_position");
    result = m_engine->RegisterObjectMethod("Transform", "void set_position(const Vector3 &in) property",
                                            asMETHOD(ScriptTransformRef, SetPosition), asCALL_THISCALL);
    check("set_position");
    result = m_engine->RegisterObjectMethod("Transform", "Vector3 get_rotation() const property",
                                            asMETHOD(ScriptTransformRef, GetRotation), asCALL_THISCALL);
    check("get_rotation");
    result = m_engine->RegisterObjectMethod("Transform", "void set_rotation(const Vector3 &in) property",
                                            asMETHOD(ScriptTransformRef, SetRotation), asCALL_THISCALL);
    check("set_rotation");
    result = m_engine->RegisterObjectMethod("Transform", "Vector3 get_scale() const property",
                                            asMETHOD(ScriptTransformRef, GetScale), asCALL_THISCALL);
    check("get_scale");
    result = m_engine->RegisterObjectMethod("Transform", "void set_scale(const Vector3 &in) property",
                                            asMETHOD(ScriptTransformRef, SetScale), asCALL_THISCALL);
    check("set_scale");
}

bool AngelScriptEngine::RegisterGuardedFunction(const char* declaration, const char* scriptVisibleName,
                                                const asSFuncPtr& fn)
{
    if (m_sandbox && !m_sandbox->IsFunctionAllowed(scriptVisibleName))
    {
        SPARK_LOG_DEBUG(Spark::LogCategory::Scripting,
                        "Sandbox: excluding '%s' from script API (not permitted at the current security level).",
                        scriptVisibleName);
        return false;
    }

    int result = m_engine->RegisterGlobalFunction(declaration, fn, asCALL_CDECL);
    if (result < 0)
    {
        LogWarning(std::string("RegisterGlobalFunction failed for '") + scriptVisibleName + "' (decl: " + declaration +
                   "), AngelScript error code " + std::to_string(result));
        return false;
    }
    return true;
}

void AngelScriptEngine::RegisterGlobalFunctions()
{
    RegisterGuardedFunction("void print(const string &in)", "print", asFUNCTION(ASPrint));

    RegisterGuardedFunction("EntityID createEntity(const string &in)", "createEntity", asFUNCTION(ASCreateEntity));

    RegisterGuardedFunction("Transform@ getTransform(EntityID)", "getTransform", asFUNCTION(ASGetTransform));

    RegisterGuardedFunction("bool getKeyDown(const string &in)", "getKeyDown", asFUNCTION(ASGetKeyDown));

    RegisterGuardedFunction("bool getKey(const string &in)", "getKey", asFUNCTION(ASGetKey));

    // Visual Script API — entity manipulation
    RegisterGuardedFunction("void destroyEntity(EntityID)", "destroyEntity", asFUNCTION(ASDestroyEntity));
    RegisterGuardedFunction("Vector3 getPosition(EntityID)", "getPosition", asFUNCTION(ASGetPosition));
    RegisterGuardedFunction("void setPosition(EntityID, const Vector3 &in)", "setPosition", asFUNCTION(ASSetPosition));
    RegisterGuardedFunction("Vector3 getRotation(EntityID)", "getRotation", asFUNCTION(ASGetRotation));
    RegisterGuardedFunction("void setRotation(EntityID, const Vector3 &in)", "setRotation", asFUNCTION(ASSetRotation));
    RegisterGuardedFunction("float getHealth(EntityID)", "getHealth", asFUNCTION(ASGetHealth));
    RegisterGuardedFunction("void setHealth(EntityID, float)", "setHealth", asFUNCTION(ASSetHealth));
    RegisterGuardedFunction("float getSpeed(EntityID)", "getSpeed", asFUNCTION(ASGetSpeed));
    RegisterGuardedFunction("void applyForce(EntityID, const Vector3 &in)", "applyForce", asFUNCTION(ASApplyForce));
    RegisterGuardedFunction("void playSound(EntityID, const string &in)", "playSound", asFUNCTION(ASPlaySound));
    RegisterGuardedFunction("void playAnimation(EntityID, const string &in)", "playAnimation",
                            asFUNCTION(ASPlayAnimation));
    RegisterGuardedFunction("EntityID getSelf()", "getSelf", asFUNCTION(ASGetSelf));
    RegisterGuardedFunction("float getDeltaTime()", "getDeltaTime", asFUNCTION(ASGetDeltaTime));
    RegisterGuardedFunction("EntityID getEntityByName(const string &in)", "getEntityByName",
                            asFUNCTION(ASGetEntityByName));
    RegisterGuardedFunction("void fireEvent(const string &in)", "fireEvent", asFUNCTION(ASFireEvent));
    RegisterGuardedFunction("void debugTrace(uint, const string &in, const string &in)", "debugTrace",
                            asFUNCTION(ASDebugTrace));
}

// -------------------------------------------------------------------------
// Reflection-driven auto-registration
// -------------------------------------------------------------------------

namespace
{

    // Generic script function: get any reflected field by component type and field name
    std::string ASGetComponentField(uint32_t entityId, const std::string& compType, const std::string& fieldName)
    {
        // A stale id must not reach the reflected ops: World::GetComponent/HasComponent
        // treat a destroyed entity as a fatal precondition failure.
        World* world = FindBoundWorldFor(static_cast<EntityID>(entityId));
        if (!world)
            return "";

        auto& factory = Spark::ComponentFactory::Get();
        void* raw = factory.GetComponentRaw(compType, world, entityId);
        if (!raw)
            return "";

        const auto* typeInfo = Spark::TypeRegistry::Get().FindTypeByName(compType);
        if (!typeInfo)
            return "";

        const auto* field = typeInfo->FindField(fieldName);
        if (!field)
            return "";

        return Spark::GetFieldAsString(raw, *field);
    }

    // Generic script function: set any reflected field by component type and field name
    void ASSetComponentField(uint32_t entityId, const std::string& compType, const std::string& fieldName,
                             const std::string& value)
    {
        // A stale id must not reach the reflected ops: World::GetComponent/HasComponent
        // treat a destroyed entity as a fatal precondition failure.
        World* world = FindBoundWorldFor(static_cast<EntityID>(entityId));
        if (!world)
            return;

        auto& factory = Spark::ComponentFactory::Get();
        void* raw = factory.GetComponentRaw(compType, world, entityId);
        if (!raw)
            return;

        const auto* typeInfo = Spark::TypeRegistry::Get().FindTypeByName(compType);
        if (!typeInfo)
            return;

        const auto* field = typeInfo->FindField(fieldName);
        if (!field)
            return;

        Spark::SetFieldFromString(raw, *field, value);
    }

    // Generic script function: check if entity has a component by type name
    bool ASHasComponent(uint32_t entityId, const std::string& compType)
    {
        // A stale id must not reach the reflected ops: World::GetComponent/HasComponent
        // treat a destroyed entity as a fatal precondition failure.
        World* world = FindBoundWorldFor(static_cast<EntityID>(entityId));
        if (!world)
            return false;
        return Spark::ComponentFactory::Get().HasComponent(compType, world, entityId);
    }

} // anonymous namespace

void AngelScriptEngine::AutoRegisterReflectedTypes()
{
    // Register generic component field access functions.
    // Scripts can read/write ANY reflected field on ANY registered component:
    //   string val = getComponentField(entity, "HealthComponent", "health");
    //   setComponentField(entity, "HealthComponent", "health", "50.0");
    //   bool has = hasComponent(entity, "Transform");
    RegisterGuardedFunction("string getComponentField(EntityID, const string &in, const string &in)",
                            "getComponentField", asFUNCTION(ASGetComponentField));

    RegisterGuardedFunction("void setComponentField(EntityID, const string &in, const string &in, const string &in)",
                            "setComponentField", asFUNCTION(ASSetComponentField));

    RegisterGuardedFunction("bool hasComponent(EntityID, const string &in)", "hasComponent",
                            asFUNCTION(ASHasComponent));

    SPARK_LOG_INFO(
        Spark::LogCategory::Scripting,
        "AngelScript: registered generic getComponentField/setComponentField/hasComponent (reflection-driven, "
        "%zu component types available)",
        Spark::ComponentFactory::Get().GetRegisteredCount());
}

// -------------------------------------------------------------------------
// Internal Helpers
// -------------------------------------------------------------------------

AngelScriptEngine::ScriptInstance* AngelScriptEngine::GetScriptInstance(EntityID entity)
{
    auto it = m_entityScripts.find(entity);
    if (it != m_entityScripts.end())
    {
        return &it->second;
    }
    return nullptr;
}

void AngelScriptEngine::CacheScriptMethods(ScriptInstance& instance)
{
    if (!instance.typeInfo)
        return;

    instance.startMethod = instance.typeInfo->GetMethodByDecl("void Start()");
    instance.updateMethod = instance.typeInfo->GetMethodByDecl("void Update(float)");
    instance.onCollisionMethod = instance.typeInfo->GetMethodByDecl("void OnCollision(EntityID)");
    instance.onTriggerEnterMethod = instance.typeInfo->GetMethodByDecl("void OnTriggerEnter(EntityID)");
    instance.onTriggerExitMethod = instance.typeInfo->GetMethodByDecl("void OnTriggerExit(EntityID)");
}

void AngelScriptEngine::CleanupScriptInstance(ScriptInstance& instance)
{
    if (instance.context && instance.context->GetState() != asEXECUTION_ACTIVE)
    {
        instance.context->SetUserData(nullptr, kExecutingEntityUserDataType);
    }
    if (instance.object)
    {
        instance.object->Release();
        instance.object = nullptr;
    }
    if (instance.context)
    {
        instance.context->Release();
        instance.context = nullptr;
    }
    instance.typeInfo = nullptr;
    instance.startMethod = nullptr;
    instance.updateMethod = nullptr;
    instance.onCollisionMethod = nullptr;
    instance.onTriggerEnterMethod = nullptr;
    instance.onTriggerExitMethod = nullptr;
}

void AngelScriptEngine::MessageCallback(const asSMessageInfo* msg, void* param)
{
    auto* self = static_cast<AngelScriptEngine*>(param);
    std::string prefix;
    switch (msg->type)
    {
    case asMSGTYPE_ERROR:
        prefix = "ERROR";
        break;
    case asMSGTYPE_WARNING:
        prefix = "WARNING";
        break;
    case asMSGTYPE_INFORMATION:
        prefix = "INFO";
        break;
    default:
        prefix = "UNKNOWN";
        break;
    }

    std::ostringstream oss;
    // Registration-time messages carry no script section; only compiler
    // messages get a "<section>:<line>:<column>:" location prefix.
    const bool hasSection = msg->section && msg->section[0] != '\0';
    if (hasSection)
    {
        oss << msg->section << ":" << msg->row << ":" << msg->col << ": ";
    }
    oss << prefix << ": " << msg->message;

    std::string formatted = oss.str();
    if (msg->type == asMSGTYPE_ERROR)
    {
        // Later errors are usually cascades of the first; the first is the
        // actionable one, so the compile-failure message reports it.
        if (self->m_firstCompileError.empty())
        {
            self->m_firstCompileError = formatted;
        }
        self->SetLastError(formatted);
        Spark::LogScriptCompileError(formatted, hasSection);
    }
    else
    {
        LogWarning(formatted);
    }
}

void AngelScriptEngine::SetLastError(const std::string& error)
{
    m_lastError = error;
}

// ============================================================================
// Stub fallbacks when AngelScript is NOT available
// ============================================================================

#else // !SPARK_ANGELSCRIPT_SUPPORT

bool AngelScriptEngine::Initialize()
{
    SPARK_TRACE_ENTER(Spark::LogCategory::Scripting);
    SPARK_LOG_INFO(Spark::LogCategory::Scripting, "AngelScriptEngine initializing (stub — no AngelScript support)...");
    LogWarning("AngelScript support is not compiled in (SPARK_ANGELSCRIPT_SUPPORT not defined).");
    s_instance = this;
    return true;
}

void AngelScriptEngine::Shutdown()
{
    SPARK_TRACE_ENTER(Spark::LogCategory::Scripting);
    SPARK_LOG_INFO(Spark::LogCategory::Scripting, "AngelScriptEngine shutting down (stub)...");
    ConnectEventBus(nullptr);
    m_entityScripts.clear();
    m_modules.clear();
    m_moduleFilePaths.clear();
    m_classContexts.clear();
    m_currentDeltaTime = 0.0f;
    LogWarning("AngelScript support is not compiled in. Shutdown is a no-op.");
    if (s_instance == this)
    {
        s_instance = nullptr;
    }
}

bool AngelScriptEngine::CompileScriptFile(const std::string& scriptPath)
{
    LogWarning("Cannot compile '" + scriptPath + "': AngelScript support not compiled in.");
    SetLastError("AngelScript support not available.");
    return false;
}

bool AngelScriptEngine::CompileScriptFromString(const std::string& /*script*/, const std::string& moduleName)
{
    LogWarning("Cannot compile module '" + moduleName + "': AngelScript support not compiled in.");
    SetLastError("AngelScript support not available.");
    return false;
}

bool AngelScriptEngine::AttachScript(EntityID /*entity*/, const std::string& className,
                                     const std::string& /*moduleName*/)
{
    LogWarning("Cannot attach script '" + className + "': AngelScript support not compiled in.");
    SetLastError("AngelScript support not available.");
    return false;
}

void AngelScriptEngine::DetachScript(EntityID /*entity*/)
{
    // No-op without AngelScript.
}

void AngelScriptEngine::CallStart(EntityID /*entity*/)
{
    // No-op without AngelScript.
}

void AngelScriptEngine::CallUpdate(EntityID /*entity*/, float /*deltaTime*/)
{
    // No-op without AngelScript.
}

void AngelScriptEngine::PruneInvalidScripts(const World& /*world*/)
{
    // No-op without AngelScript.
}

uint64_t AngelScriptEngine::GetScriptGeneration(EntityID /*entity*/) const
{
    return 0;
}

bool AngelScriptEngine::IsScriptStarted(EntityID /*entity*/) const
{
    return false;
}

std::size_t AngelScriptEngine::GetAttachedScriptCount() const
{
    return 0;
}

void AngelScriptEngine::CallOnCollision(EntityID /*entity*/, EntityID /*other*/)
{
    // No-op without AngelScript.
}

void AngelScriptEngine::CallOnTriggerEnter(EntityID /*entity*/, EntityID /*other*/)
{
    // No-op without AngelScript.
}

void AngelScriptEngine::CallOnTriggerExit(EntityID /*entity*/, EntityID /*other*/)
{
    // No-op without AngelScript.
}

void AngelScriptEngine::RegisterStandardLibrary()
{
    // No-op without AngelScript.
}

void AngelScriptEngine::RegisterEngineAPI()
{
    // No-op without AngelScript.
}

void AngelScriptEngine::RegisterMathTypes()
{
    // No-op without AngelScript.
}

void AngelScriptEngine::RegisterComponentTypes()
{
    // No-op without AngelScript.
}

void AngelScriptEngine::RegisterGlobalFunctions()
{
    // No-op without AngelScript.
}

void AngelScriptEngine::AutoRegisterReflectedTypes()
{
    // No-op without AngelScript.
}

AngelScriptEngine::ScriptInstance* AngelScriptEngine::GetScriptInstance(EntityID /*entity*/)
{
    return nullptr;
}

void AngelScriptEngine::CacheScriptMethods(ScriptInstance& /*instance*/)
{
    // No-op without AngelScript.
}

void AngelScriptEngine::CleanupScriptInstance(ScriptInstance& /*instance*/)
{
    // No-op without AngelScript.
}

void AngelScriptEngine::MessageCallback(const asSMessageInfo* /*msg*/, void* /*param*/)
{
    // No-op without AngelScript.
}

void AngelScriptEngine::SetLastError(const std::string& error)
{
    m_lastError = error;
}

#endif // SPARK_ANGELSCRIPT_SUPPORT
