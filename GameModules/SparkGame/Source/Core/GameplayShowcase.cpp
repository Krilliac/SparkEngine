/**
 * @file GameplayShowcase.cpp
 * @brief Implementation of GameplayShowcase — engine subsystem demonstration
 *
 * Wires up EventBus, SaveSystem, CoroutineScheduler, WeatherSystem,
 * LocalizationSystem, TimeOfDaySystem, and ECS entity management into
 * a cohesive showcase that runs within the SparkGame module.
 */

#include "GameplayShowcase.h"
#include "ShowcaseFrame.h"
#include "ShowcaseLocalization.h"

#include "Spark/ModuleLog.h"
#include <Spark/EventSystem.h>
#include <Spark/NativeDiagnostics.h>
#include <Spark/ITemplateSceneService.h>
#include <Spark/IWeatherService.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <string_view>

#ifdef SPARK_HAS_IMGUI
#include "Spark/UiTheme.h"
#include <imgui.h>
#endif

// =============================================================================
// Initialization and shutdown
// =============================================================================

bool GameplayShowcase::Initialize(Spark::IEngineContext* context)
{
    if (!context)
    {
        return false;
    }

    m_context = context;
    m_ownedWorld = context->GetWorld();
    Spark::ModuleLog::Info(m_context, "[Showcase] Initializing gameplay showcase...");

    SetupEventSubscriptions();
    SetupLocalization();
    SetupTimeOfDay();
    RegisterCustomSerializer();

    // Spawn a few initial entities to demonstrate ECS usage
    SpawnEntity("Player");
    SpawnEntity("Enemy_Alpha");
    SpawnEntity("Enemy_Bravo");
    SpawnExhibit();

    // Kick off the coroutine demo (spawn → wait → damage → wait → heal)
    StartShowcaseCoroutine();

    Spark::ModuleLog::Info(m_context, "[Showcase] Gameplay showcase initialized — {} entities spawned",
                           m_spawnedEntities.size());
    return true;
}

void GameplayShowcase::Shutdown()
{
    Spark::ModuleLog::Info(m_context, "[Showcase] Shutting down gameplay showcase...");

    // The lifecycle coroutine's steps capture `this` and their callables live in this
    // module image: stop it (which destroys it outside a scheduler tick) before the
    // showcase or the image goes away.
    if (m_coroutineScheduled)
    {
        if (auto* scheduler = m_context ? m_context->GetCoroutineScheduler() : nullptr)
        {
            Spark::NativeDiagnostics::StopCoroutine(scheduler, m_coroutineName);
        }
        m_coroutineScheduled = false;
        m_coroutineStage = "stopped";
    }
    m_coroutineTarget.reset();

    if (m_registeredTagSerializer)
    {
        // The host registry it was registered on (see RegisterCustomSerializer).
        if (auto* serializers = m_context ? m_context->GetComponentSerializers() : nullptr)
        {
            Spark::NativeDiagnostics::UnregisterTagComponentSerializer(serializers);
        }
        m_registeredTagSerializer = false;
    }

    // Destroy spawned entities and exhibit props
    auto* world = GetOwnedWorld();
    if (world)
    {
        const auto owner = reinterpret_cast<uintptr_t>(this);
        for (const auto* tracked : {&m_spawnedEntities, &m_exhibitEntities, &m_stageEntities})
        {
            for (uint32_t entityId : *tracked)
            {
                if (Spark::NativeDiagnostics::WorldIsOwnedByNonce(*world, entityId, owner))
                {
                    Spark::NativeDiagnostics::WorldDestroyEntity(*world, entityId);
                }
            }
        }
    }
    m_spawnedEntities.clear();
    m_exhibitEntities.clear();
    m_stageEntities.clear();
    m_stageCamera = UINT32_MAX;
    m_selectedEntity.reset();
    m_eventLog.clear();

    // Release RAII subscription handles (auto-unsubscribes from EventBus)
    m_subscriptions.clear();

    // Logged before the context is released: ModuleLog is silent without one.
    Spark::ModuleLog::Info(m_context, "[Showcase] Gameplay showcase shut down");
    m_context = nullptr;
    m_ownedWorld = nullptr;
}

::World* GameplayShowcase::GetOwnedWorld() const
{
    return m_context && m_context->GetWorld() == m_ownedWorld ? m_ownedWorld : nullptr;
}

// =============================================================================
// Per-frame update
// =============================================================================

void GameplayShowcase::Update(float deltaTime)
{
    EnsureStageCamera();
    const float clampedDelta = ShowcaseFrame::Seconds(deltaTime);
    if (clampedDelta > 0.0f)
    {
        m_lastFrameDelta = clampedDelta;
        m_elapsedSeconds += clampedDelta;
    }

    // Automatic weather cycling on a timer
    auto* weather = m_context ? m_context->GetWeatherService() : nullptr;
    if (weather && clampedDelta > 0.0f)
    {
        m_weatherTimer += clampedDelta;
        if (m_weatherTimer >= WeatherCycleInterval)
        {
            m_weatherTimer = 0.0f;
            CycleWeather();
        }
    }

    UpdateCameraFocus(clampedDelta);
}

void GameplayShowcase::PushTelemetryEvent(std::string entry)
{
    while (m_eventLog.size() >= MaxEventLogEntries)
    {
        m_eventLog.pop_front();
    }
    m_eventLog.push_back(std::move(entry));
}

void GameplayShowcase::UpdateCameraFocus(float deltaTime)
{
    if (!m_context || m_context->IsHeadless() || m_stageCamera == UINT32_MAX || !m_cameraOrbitEnabled ||
        !std::isfinite(deltaTime) || deltaTime <= 0.0f)
    {
        return;
    }

    auto* world = GetOwnedWorld();
    if (!world)
    {
        return;
    }

    float focus[3] = {3.0f, 0.8f, -1.5f};
    float ignoredRotation[3], ignoredScale[3];
    if (m_selectedEntity && (!Spark::NativeDiagnostics::WorldGetTransform(*world, *m_selectedEntity, focus,
                                                                          ignoredRotation, ignoredScale) ||
                             !std::isfinite(focus[0]) || !std::isfinite(focus[1]) || !std::isfinite(focus[2])))
    {
        return;
    }

    m_cameraOrbitAngle = std::fmod(m_cameraOrbitAngle + deltaTime * 0.45f, 6.2831853f);
    constexpr float radius = 9.5f;
    constexpr float radiansToDegrees = 57.2957795f;
    // EnsureStageCamera already validated the owner this frame. Never move the host's camera.
    float position[3], rotation[3], scale[3];
    if (Spark::NativeDiagnostics::WorldGetTransform(*world, m_stageCamera, position, rotation, scale))
    {
        position[0] = focus[0] + std::sin(m_cameraOrbitAngle) * radius;
        position[1] = focus[1] + 4.2f;
        position[2] = focus[2] - std::cos(m_cameraOrbitAngle) * radius;
        const float dx = focus[0] - position[0], dy = focus[1] - position[1], dz = focus[2] - position[2];
        rotation[1] = std::atan2(dx, dz) * radiansToDegrees;
        rotation[0] = -std::atan2(dy, std::max(std::sqrt(dx * dx + dz * dz), 0.001f)) * radiansToDegrees;
        Spark::NativeDiagnostics::WorldSetTransform(*world, m_stageCamera, position, rotation, scale);
    }
}

// =============================================================================
// Event subscriptions
// =============================================================================

void GameplayShowcase::SetupEventSubscriptions()
{
    auto* eventBus = m_context->GetEventBus();
    if (!eventBus)
    {
        return;
    }

    // Track damage events
    m_subscriptions.push_back(eventBus->Subscribe<Spark::EntityDamagedEvent>(
        [this](const Spark::EntityDamagedEvent& e)
        {
            m_totalDamageEvents++;
            m_totalDamageDealt += e.damage;
            PushTelemetryEvent("DMG entity #" + std::to_string(e.entityId) + " -" +
                               std::to_string(static_cast<int>(std::lround(e.damage))) + " (" + e.damageSource + ")");
            Spark::ModuleLog::Info(m_context, "[Showcase] Entity {} took {} damage from {}", e.entityId,
                                   static_cast<int>(e.damage), e.damageSource);
        }));

    // Track kill events
    m_subscriptions.push_back(eventBus->Subscribe<Spark::EntityKilledEvent>(
        [this](const Spark::EntityKilledEvent& e)
        {
            m_totalKillEvents++;
            PushTelemetryEvent("KILL entity #" + std::to_string(e.entityId) + " (" + e.cause + ")");
            Spark::ModuleLog::Info(m_context, "[Showcase] Entity {} killed by {} — cause: {}", e.entityId, e.killerId,
                                   e.cause);
        }));

    // Track weather changes
    m_subscriptions.push_back(eventBus->Subscribe<Spark::WeatherChangedEvent>(
        [this](const Spark::WeatherChangedEvent& e)
        {
            m_totalWeatherChanges++;
            PushTelemetryEvent("WEATHER -> type " + std::to_string(e.newType) + " (" +
                               std::to_string(static_cast<int>(e.intensity * 100.0f)) + "%)");
            Spark::ModuleLog::Info(m_context, "[Showcase] Weather changed from type {} to {} (intensity: {}%)",
                                   e.previousType, e.newType, static_cast<int>(e.intensity * 100.0f));
        }));

    Spark::ModuleLog::Info(m_context, "[Showcase] Subscribed to EntityDamaged, EntityKilled, WeatherChanged events");
}

// =============================================================================
// Localization setup
// =============================================================================

void GameplayShowcase::SetupLocalization()
{
    // The host's system, never LocalizationSystem::Get(): SparkEngineLib is linked statically into this
    // module, so the singleton here would be a module-local copy the host never reads.
    auto* localization = m_context->GetLocalization();
    if (!localization)
    {
        Spark::ModuleLog::Warn(m_context,
                               "[Showcase] Host exposes no LocalizationSystem; status labels stay in English");
        return;
    }

    // Content paths resolve from the working directory, like the exhibit meshes.
    std::error_code cwdError;
    const std::filesystem::path root = std::filesystem::current_path(cwdError);
    std::string error;
    if (cwdError || !ShowcaseLocalization::LoadShowcaseStrings(*localization, root, &error))
    {
        const std::string reason = cwdError ? cwdError.message() : error;
        Spark::ModuleLog::Warn(
            m_context, "[Showcase] Showcase string tables not loaded ({}); status labels stay in English", reason);
        return;
    }

    Spark::NativeDiagnostics::LocalizationSetFallbackLanguage(*localization, "en");
    const auto languages = Spark::NativeDiagnostics::LocalizationGetAvailableLanguages(*localization);
    if (std::find(languages.begin(), languages.end(),
                  Spark::NativeDiagnostics::LocalizationGetCurrentLanguage(*localization)) == languages.end())
    {
        Spark::NativeDiagnostics::LocalizationSetCurrentLanguage(*localization, "en");
    }
    Spark::ModuleLog::Info(m_context, "[Showcase] Loaded showcase strings (en, fr); current language: {}",
                           Spark::NativeDiagnostics::LocalizationGetCurrentLanguage(*localization));
}

// =============================================================================
// Time of day setup
// =============================================================================

void GameplayShowcase::SetupTimeOfDay()
{
    auto* scenes = m_context->GetTemplateSceneService();
    if (!scenes)
    {
        return;
    }
    if (!scenes->SetTimeOfDay(8.0f) || !scenes->SetTimeOfDayScale(60.0f, false))
    {
        return;
    }
    m_timePaused = false;
    Spark::ModuleLog::Info(m_context, "[Showcase] Time of day set to 08:00, time scale 60x (1 sec = 1 min)");
}

// =============================================================================
// Save system — custom component serializer
// =============================================================================

void GameplayShowcase::RegisterCustomSerializer()
{
    auto* saveSystem = m_context->GetSaveSystem();
    if (!saveSystem)
    {
        return;
    }

    // Register a custom serializer for TagComponent as a showcase example.
    // Built-in components (Transform, Health, Name) are already registered
    // by SaveSystem::Initialize(). Game modules register their own custom types here.
    //
    // Use the host registry so registration and owner-scoped teardown operate on the same instance.
    auto* registry = m_context->GetComponentSerializers();
    if (!registry)
    {
        Spark::ModuleLog::Warn(
            m_context,
            "[Showcase] TagComponent serializer not registered: host exposes no ComponentSerializerRegistry");
        return;
    }

    m_registeredTagSerializer = Spark::NativeDiagnostics::RegisterTagComponentSerializer(registry);

    if (m_registeredTagSerializer)
    {
        Spark::ModuleLog::Info(m_context, "[Showcase] Registered TagComponent serializer with SaveSystem");
    }
}

// =============================================================================
// Coroutine demo — chained delayed actions
// =============================================================================

void GameplayShowcase::StartShowcaseCoroutine()
{
    auto* scheduler = m_context->GetCoroutineScheduler();
    if (!scheduler)
    {
        m_coroutineStage = "unavailable (host exposes no CoroutineScheduler)";
        Spark::ModuleLog::Warn(m_context,
                               "[Showcase] Coroutine sequence unavailable: host exposes no CoroutineScheduler");
        return;
    }

    // spawn -> 3 s -> damage -> 2 s -> heal, ticked by the host's scheduler.
    // A staged replacement runs OnLoad before the old instance stops its
    // coroutine. Give each live instance a distinct cancellation key.
    m_coroutineName = LifecycleCoroutineName;
    for (size_t suffix = 1; Spark::NativeDiagnostics::IsCoroutineRunning(scheduler, m_coroutineName); ++suffix)
    {
        m_coroutineName = std::string(LifecycleCoroutineName) + "." + std::to_string(suffix);
    }
    m_coroutineScheduled = Spark::NativeDiagnostics::StartChainedShowcaseCoroutine(
        scheduler, m_coroutineName, [](void* self) { static_cast<GameplayShowcase*>(self)->SpawnCoroutineTarget(); },
        CoroutineDamageDelaySeconds, [](void* self) { static_cast<GameplayShowcase*>(self)->DamageCoroutineTarget(); },
        CoroutineHealDelaySeconds, [](void* self) { static_cast<GameplayShowcase*>(self)->HealCoroutineTarget(); },
        this);
    m_coroutineStage = m_coroutineScheduled ? "scheduled" : "unavailable (scheduler rejected sequence)";
    Spark::ModuleLog::Info(m_context, "[Showcase] Coroutine sequence scheduled (spawn -> 3s -> damage -> 2s -> heal)");
}

void GameplayShowcase::AbortCoroutineSequence(const std::string& reason)
{
    // Record the first failure and cancel the remaining steps so a later step cannot overwrite the root
    // cause. Called from inside a step, so the scheduler defers destruction to the end of this tick.
    m_coroutineStage = "failed: " + reason;
    m_coroutineScheduled = false;
    if (auto* scheduler = m_context ? m_context->GetCoroutineScheduler() : nullptr)
    {
        Spark::NativeDiagnostics::StopCoroutine(scheduler, m_coroutineName);
    }
    Spark::ModuleLog::Warn(m_context, "[Showcase] Coroutine sequence stopped: {}", reason);
}

bool GameplayShowcase::ReadCoroutineTargetHealth(float& health, float& maxHealth, bool& dead) const
{
    auto* world = GetOwnedWorld();
    const auto owner = reinterpret_cast<uintptr_t>(this);
    return world && m_coroutineTarget &&
           Spark::NativeDiagnostics::WorldIsOwnedByNonce(*world, *m_coroutineTarget, owner) &&
           Spark::NativeDiagnostics::WorldGetHealth(*world, *m_coroutineTarget, health, maxHealth, dead);
}

void GameplayShowcase::SpawnCoroutineTarget()
{
    const size_t before = m_spawnedEntities.size();
    const std::string result = SpawnEntity("CoroutineTarget");
    if (m_spawnedEntities.size() == before)
    {
        AbortCoroutineSequence(result);
        return;
    }

    m_coroutineTarget = m_spawnedEntities.back();
    m_coroutineStage = "spawned target";
    Spark::ModuleLog::Info(m_context, "[Showcase] Coroutine: {}", result);
}

void GameplayShowcase::DamageCoroutineTarget()
{
    float health = 0, maxHealth = 0;
    bool dead = false;
    if (!ReadCoroutineTargetHealth(health, maxHealth, dead))
    {
        AbortCoroutineSequence("target lost before damage");
        return;
    }

    const float damage = std::min(CoroutineHealthDelta, health);
    Spark::NativeDiagnostics::WorldSetHealth(*m_context->GetWorld(), *m_coroutineTarget, health - damage, maxHealth);
    m_coroutineStage = "damaged target";

    if (auto* eventBus = m_context->GetEventBus())
    {
        eventBus->Publish(Spark::EntityDamagedEvent{
            .entityId = *m_coroutineTarget, .damage = damage, .damageSource = "ShowcaseCoroutine"});
    }
}

void GameplayShowcase::HealCoroutineTarget()
{
    float health = 0, maxHealth = 0;
    bool dead = false;
    if (!ReadCoroutineTargetHealth(health, maxHealth, dead))
    {
        AbortCoroutineSequence("target lost before heal");
        return;
    }

    health = std::min(maxHealth, health + CoroutineHealthDelta);
    Spark::NativeDiagnostics::WorldSetHealth(*m_context->GetWorld(), *m_coroutineTarget, health, maxHealth);
    m_coroutineScheduled = false;
    m_coroutineStage = "complete";
    Spark::ModuleLog::Info(m_context, "[Showcase] Coroutine: target healed to {} HP — sequence complete",
                           static_cast<int>(health));
}

// =============================================================================
// Console command handlers
// =============================================================================

std::string GameplayShowcase::GetStatus() const
{
    const Spark::LocalizationSystem* localization = m_context ? m_context->GetLocalization() : nullptr;
    auto line = [localization](std::string_view key, const std::string& value)
    { return ShowcaseLocalization::ShowcaseText(localization, key) + ": " + value + "\n"; };

    std::string status = ShowcaseLocalization::ShowcaseText(localization, "showcase.status.title") + "\n";
    if (localization)
    {
        status +=
            line("showcase.status.language", Spark::NativeDiagnostics::LocalizationGetCurrentLanguage(*localization));
    }
    status += line("showcase.status.spawned", std::to_string(m_spawnedEntities.size()));
    status += line("showcase.status.damage_events", std::to_string(m_totalDamageEvents));
    status += line("showcase.status.kill_events", std::to_string(m_totalKillEvents));
    status += line("showcase.status.weather_changes", std::to_string(m_totalWeatherChanges));
    status += line("showcase.status.total_damage", std::to_string(static_cast<int>(m_totalDamageDealt)));
    status += line("showcase.status.coroutine", m_coroutineStage);

    auto* scenes = m_context ? m_context->GetTemplateSceneService() : nullptr;
    if (scenes)
    {
        status += line("showcase.status.weather", std::string(scenes->GetCurrentWeatherName()));
        status +=
            line("showcase.status.weather_timer", std::to_string(static_cast<int>(m_weatherTimer)) + "s / " +
                                                      std::to_string(static_cast<int>(WeatherCycleInterval)) + "s");
        const float hour = scenes->GetTimeOfDay();
        if (hour >= 0)
        {
            char text[16];
            std::snprintf(text, sizeof(text), "%02d:%02d", static_cast<int>(hour), static_cast<int>(hour * 60.0f) % 60);
            status += line("showcase.status.time_of_day", text);
        }
    }

    status += FormatStageOutcome(GetOutcome()) + "\n";
    return status;
}

std::string GameplayShowcase::SetLanguage(const std::string& languageCode)
{
    auto* localization = m_context ? m_context->GetLocalization() : nullptr;
    if (!localization)
    {
        return "Localization system not available";
    }
    if (!Spark::NativeDiagnostics::LocalizationSetCurrentLanguage(*localization, languageCode))
    {
        std::string available;
        for (const auto& code : Spark::NativeDiagnostics::LocalizationGetAvailableLanguages(*localization))
        {
            available += (available.empty() ? "" : ", ") + code;
        }
        return "Language '" + languageCode + "' is not loaded (available: " + available + ")";
    }
    return "Language set to " + languageCode;
}

std::string GameplayShowcase::CycleWeather()
{
    auto* weather = m_context ? m_context->GetWeatherService() : nullptr;
    if (!weather)
    {
        return "Weather system not available";
    }

    // Cycle: Clear → Rain → Storm → Snow → Clear
    static constexpr Spark::WeatherPreset cycle[] = {
        Spark::WeatherPreset::Clear,
        Spark::WeatherPreset::Rain,
        Spark::WeatherPreset::Storm,
        Spark::WeatherPreset::Snow,
    };
    static constexpr int cycleCount = static_cast<int>(std::size(cycle));

    m_currentWeatherIndex = (m_currentWeatherIndex + 1) % cycleCount;
    auto newType = cycle[m_currentWeatherIndex];
    if (!weather->SetWeather(newType, -1.0f, 5.0f))
    {
        return "Weather transition rejected";
    }

    static constexpr const char* names[] = {"Clear", "Rain", "Storm", "Snow"};
    std::string name = names[m_currentWeatherIndex];
    Spark::ModuleLog::Info(m_context, "[Showcase] Weather cycling to: {}", name);
    return "Weather transitioning to: " + name;
}

std::string GameplayShowcase::DoQuickSave()
{
    auto* saveSystem = m_context ? m_context->GetSaveSystem() : nullptr;
    auto* world = GetOwnedWorld();
    if (!saveSystem || !world)
    {
        return "Save system or world not available";
    }

    if (Spark::NativeDiagnostics::SaveSystemQuickSave(saveSystem, *world))
    {
        Spark::ModuleLog::Info(m_context, "[Showcase] QuickSave succeeded");
        return "QuickSave successful";
    }
    return "QuickSave failed";
}

std::string GameplayShowcase::DoQuickLoad()
{
    auto* saveSystem = m_context ? m_context->GetSaveSystem() : nullptr;
    auto* world = GetOwnedWorld();
    if (!saveSystem || !world)
    {
        return "Save system or world not available";
    }

    if (!Spark::NativeDiagnostics::SaveSystemQuickLoad(saveSystem, *world))
    {
        return "QuickLoad failed — no quicksave found";
    }

    // The snapshot records world state, not the coroutine's progress, and the load renumbered
    // every entity (including the coroutine target). Resuming the sequence would drive a stale
    // entity id, and restarting it would spawn into the restored world, so cancel it instead.
    if (m_coroutineScheduled)
    {
        if (auto* scheduler = m_context->GetCoroutineScheduler())
        {
            Spark::NativeDiagnostics::StopCoroutine(scheduler, m_coroutineName);
        }
        m_coroutineScheduled = false;
        m_coroutineStage = "stopped by quickload";
    }
    m_coroutineTarget.reset();

    // The restored world replaced every entity, so re-track the restored showcase entities.
    // Ascending entity id is the save file's record order, which is stable for a given save.
    m_spawnedEntities = Spark::NativeDiagnostics::WorldFindEntitiesByTag(*world, "showcase");
    std::sort(m_spawnedEntities.begin(), m_spawnedEntities.end());
    m_exhibitEntities = Spark::NativeDiagnostics::WorldFindEntitiesByTag(*world, "showcase.exhibit");
    m_stageEntities = Spark::NativeDiagnostics::WorldFindEntitiesByTag(*world, "showcase.stage");
    // Owner probes are runtime-only. Reattach every restored group before cleanup or telemetry can use it.
    for (const auto* tracked : {&m_spawnedEntities, &m_exhibitEntities, &m_stageEntities})
    {
        for (const uint32_t id : *tracked)
        {
            Spark::NativeDiagnostics::WorldAttachOwnerProbe(*world, id, reinterpret_cast<uintptr_t>(this), {});
        }
    }
    // A saved camera keeps the stage tag and was rebound with the rest of the stage.
    m_stageCamera = UINT32_MAX;
    for (const auto id : m_stageEntities)
    {
        if (Spark::NativeDiagnostics::WorldHasCamera(*world, id))
        {
            m_stageCamera = id;
            break;
        }
    }
    EnsureStageCamera();
    m_selectedEntity.reset();
    if (!m_spawnedEntities.empty())
    {
        m_selectedEntity = m_spawnedEntities.front();
    }

    Spark::ModuleLog::Info(m_context, "[Showcase] QuickLoad succeeded — {} showcase entities restored",
                           m_spawnedEntities.size());
    return "QuickLoad successful (" + std::to_string(m_spawnedEntities.size()) + " showcase entities restored)";
}

std::string GameplayShowcase::SpawnEntity(const std::string& name)
{
    auto* world = GetOwnedWorld();
    if (!world)
    {
        return "World not available";
    }

    std::string entityName = name.empty() ? "ShowcaseEntity" : name;
    const uint32_t entity = Spark::NativeDiagnostics::WorldCreateEntity(*world, entityName);
    const float position[3] = {static_cast<float>(m_spawnedEntities.size()) * 3.0f, 0, 0};
    const float rotation[3] = {};
    const float scale[3] = {1, 1, 1};
    Spark::NativeDiagnostics::WorldSetTransform(*world, entity, position, rotation, scale);
    Spark::NativeDiagnostics::WorldSetHealth(*world, entity, 100, 100);
    Spark::NativeDiagnostics::WorldAddTag(*world, entity, "showcase");
    Spark::NativeDiagnostics::WorldAttachOwnerProbe(*world, entity, reinterpret_cast<uintptr_t>(this), {});
    Spark::NativeDiagnostics::WorldSetMesh(*world, entity, "Assets/Models/character.obj");
    const bool player = entityName == "Player";
    const bool target = entityName == "CoroutineTarget";
    Spark::NativeDiagnostics::WorldSetMeshTint(*world, entity, player ? 0.15f : 1.0f,
                                               target ? 0.8f : (player ? 0.7f : 0.25f), player ? 1.0f : 0.18f, 1.0f);

    m_spawnedEntities.push_back(static_cast<uint32_t>(entity));
    if (!m_selectedEntity)
    {
        m_selectedEntity = static_cast<uint32_t>(entity);
    }

    // Publish entity creation event
    auto* eventBus = m_context->GetEventBus();
    if (eventBus)
    {
        eventBus->Publish(Spark::EntityCreatedEvent{.entityId = static_cast<uint32_t>(entity)});
    }

    m_lastFeedback = "Spawned '" + entityName + "' (id=" + std::to_string(static_cast<uint32_t>(entity)) +
                     ", total=" + std::to_string(m_spawnedEntities.size()) + ")";
    return m_lastFeedback;
}

std::string GameplayShowcase::DamageEntity(uint32_t entityId, float amount)
{
    if (!std::isfinite(amount) || amount <= 0.0f)
    {
        return "Damage amount must be positive";
    }
    auto* world = GetOwnedWorld();
    if (!world)
    {
        return "World not available";
    }
    if (!Spark::NativeDiagnostics::WorldIsEntityValid(*world, entityId))
    {
        return "Entity " + std::to_string(entityId) + " is not valid";
    }
    float health = 0, maxHealth = 0;
    bool dead = false;
    if (!Spark::NativeDiagnostics::WorldGetHealth(*world, entityId, health, maxHealth, dead))
    {
        return "Entity " + std::to_string(entityId) + " has no HealthComponent";
    }
    if (dead || health <= 0.0f)
    {
        m_lastFeedback = "Entity " + std::to_string(entityId) + " is already defeated";
        return m_lastFeedback;
    }

    const float applied = std::min(amount, health);
    health = std::max(0.0f, health - applied);
    Spark::NativeDiagnostics::WorldSetHealth(*world, entityId, health, maxHealth);
    if (auto* eventBus = m_context->GetEventBus())
    {
        eventBus->Publish(
            Spark::EntityDamagedEvent{.entityId = entityId, .damage = applied, .damageSource = "ShowcaseHUD"});
    }
    if (health <= 0.0f)
    {
        if (auto* eventBus = m_context->GetEventBus())
        {
            eventBus->Publish(Spark::EntityKilledEvent{.entityId = entityId, .killerId = 0, .cause = "ShowcaseHUD"});
        }
        m_lastFeedback = "Entity " + std::to_string(entityId) + " defeated";
        return m_lastFeedback;
    }

    m_lastFeedback = "Damaged entity " + std::to_string(entityId) + " (-" +
                     std::to_string(static_cast<int>(std::lround(applied))) + " HP)";
    return m_lastFeedback;
}

std::string GameplayShowcase::HealEntity(uint32_t entityId, float amount)
{
    if (!std::isfinite(amount) || amount <= 0.0f)
    {
        return "Heal amount must be positive";
    }
    auto* world = GetOwnedWorld();
    if (!world)
    {
        return "World not available";
    }
    if (!Spark::NativeDiagnostics::WorldIsEntityValid(*world, entityId))
    {
        return "Entity " + std::to_string(entityId) + " is not valid";
    }
    float health = 0, maxHealth = 0;
    bool dead = false;
    if (!Spark::NativeDiagnostics::WorldGetHealth(*world, entityId, health, maxHealth, dead))
    {
        return "Entity " + std::to_string(entityId) + " has no HealthComponent";
    }

    const bool wasDead = dead || health <= 0.0f;
    health = std::min(maxHealth, std::max(0.0f, health) + amount);
    Spark::NativeDiagnostics::WorldSetHealth(*world, entityId, health, maxHealth);
    m_lastFeedback = (wasDead ? "Revived entity " : "Healed entity ") + std::to_string(entityId) + " to " +
                     std::to_string(static_cast<int>(std::lround(health))) + " HP";
    return m_lastFeedback;
}

std::string GameplayShowcase::RestartCoroutineDemo()
{
    if (m_coroutineScheduled)
    {
        if (auto* scheduler = m_context ? m_context->GetCoroutineScheduler() : nullptr)
        {
            Spark::NativeDiagnostics::StopCoroutine(scheduler, m_coroutineName);
        }
        m_coroutineScheduled = false;
    }
    m_coroutineTarget.reset();
    StartShowcaseCoroutine();
    m_lastFeedback = "Lifecycle coroutine restarted (" + m_coroutineStage + ")";
    return m_lastFeedback;
}

// =============================================================================
// Exhibit — Blender-authored Engine Showcase kit
// =============================================================================

void GameplayShowcase::SpawnExhibit()
{
    if (!m_context || m_context->IsHeadless())
    {
        return;
    }
    auto* world = GetOwnedWorld();
    if (!world)
    {
        return;
    }

    // The original four exhibits keep their inspector IDs and saved outcome count.
    // Architecture, lighting and the trophy are stage furniture with a separate save tag.
    struct ExhibitProp
    {
        const char* name;
        const char* meshPath;
        float position[3];
        float yaw;
        float scale[3];
        float tint[3];
        float emission = 0.0f;
    };
    constexpr auto podium = "Assets/Models/Showcase/Kit/display_pedestal.obj";
    constexpr auto arch = "Assets/Models/Showcase/Kit/gallery_frame.obj";
    constexpr auto spot = "Assets/Models/Showcase/Kit/light_pylon.obj";
    constexpr auto crate = "Assets/Models/Showcase/Kit/supply_crate.obj";
    constexpr ExhibitProp exhibit[] = {
        {"Exhibit_DisplayPedestal", podium, {3, 0, -1.95f}, 180, {1.5f, 1.5f, 1.5f}, {0.77f, 0.88f, 1}},
        {"Exhibit_InfoSignpost",
         "Assets/Models/Showcase/Kit/info_signpost.obj",
         {-0.57f, 0, -2.3f},
         154,
         {1, 1, 1},
         {0.98f, 0.92f, 0.75f}},
        {"Exhibit_SupplyCrate", crate, {6.17f, 0, -2.52f}, 202, {1, 1, 1}, {1, 0.52f, 0.24f}},
        {"Exhibit_LightPylon", spot, {0.72f, 0, -1.5f}, 130, {1, 1, 1}, {0.42f, 0.86f, 1}},
    };
    constexpr ExhibitProp propStage[] = {
        {"Showcase_StageFloor", "Assets/Models/Plane.obj", {3, -0.012f, 1}, 0, {28, 1, 21}, {0.08f, 0.14f, 0.22f}},
        {"Showcase_SolarTrophy",
         "Assets/Models/Showcase/Kit/solar_trophy.obj",
         {3, 1.65f, -1.95f},
         171,
         {1.28f, 1.28f, 1.28f},
         {1, 0.74f, 0.26f}},
        {"Showcase_CenterSpan", arch, {3, 0, 1.95f}, 180, {1.36f, 1.28f, 1}, {0.91f, 0.95f, 1}},
        {"Showcase_Orrery",
         "Assets/Models/Showcase/Kit/showcase_orrery_monument.obj",
         {-3.7f, 0, 1.75f},
         151,
         {1.17f, 1.17f, 1.17f},
         {1, 0.77f, 0.43f},
         0.08f},
        {"Showcase_CalibrationBay",
         "Assets/Models/Showcase/Kit/showcase_lighting_arch_pavilion.obj",
         {10.3f, 0, 3.55f},
         202,
         {0.92f, 0.92f, 0.92f},
         {0.65f, 0.86f, 1},
         0.14f},
        {"Showcase_FoucaultPendulum",
         "Assets/Models/Showcase/Kit/showcase_foucault_pendulum.obj",
         {3, 0, 7.5f},
         180,
         {1, 1, 1},
         {1, 1, 1}},
        {"Showcase_RearSpan", arch, {3, 0, 6.5f}, 180, {1.61f, 1.58f, 1}, {0.24f, 0.46f, 0.69f}},
        {"Showcase_KeyLight", spot, {5.28f, 0, -1.5f}, 230, {1, 1, 1}, {1, 0.83f, 0.46f}},
        {"Showcase_RimLeft", spot, {-6.6f, 0, 2}, 119, {1.31f, 1.31f, 1.31f}, {0.48f, 0.89f, 1}},
        {"Showcase_RimRight", spot, {14.5f, 0, 0.5f}, 241, {1.31f, 1.31f, 1.31f}, {0.48f, 0.89f, 1}},
        {"Showcase_FlightCase", crate, {6.97f, 0, -1.85f}, 162, {1.3f, 1.3f, 1.3f}, {0.48f, 0.62f, 0.82f}},
        {"Showcase_Dais", podium, {3, -0.01f, -1.95f}, 0, {3.45f, 0.15f, 3.45f}, {0.18f, 0.4f, 0.72f}},
    };
    const auto place = [this, world](const ExhibitProp& prop, const char* tag, std::vector<uint32_t>& owned)
    {
        const uint32_t entity = Spark::NativeDiagnostics::WorldCreateEntity(*world, prop.name);
        owned.push_back(entity);
        Spark::NativeDiagnostics::WorldAddTag(*world, entity, tag);
        Spark::NativeDiagnostics::WorldAttachOwnerProbe(*world, entity, reinterpret_cast<uintptr_t>(this), {});
        const float rotation[3] = {0, prop.yaw, 0};
        Spark::NativeDiagnostics::WorldSetTransform(*world, entity, prop.position, rotation, prop.scale);
        Spark::NativeDiagnostics::WorldSetMesh(*world, entity, prop.meshPath, prop.emission);
        Spark::NativeDiagnostics::WorldSetMeshTint(*world, entity, prop.tint[0], prop.tint[1], prop.tint[2], 1);
    };
    for (const ExhibitProp& prop : exhibit)
    {
        place(prop, "showcase.exhibit", m_exhibitEntities);
    }
    for (const ExhibitProp& prop : propStage)
    {
        place(prop, "showcase.stage", m_stageEntities);
    }
    EnsureStageCamera();

    Spark::ModuleLog::Info(m_context, "[Showcase] Placed {} exhibit props from Assets/Models/Showcase/Kit",
                           m_exhibitEntities.size());
}

void GameplayShowcase::EnsureStageCamera()
{
    if (!m_context || m_context->IsHeadless())
    {
        return;
    }
    auto* world = GetOwnedWorld();
    if (!world)
    {
        return;
    }
    // Each concurrently loaded showcase has a distinct owner, including during hot reload.
    const auto owner = reinterpret_cast<uintptr_t>(this);
    const bool host = Spark::NativeDiagnostics::WorldHasForeignMainCamera(*world, owner);
    if (m_stageCamera != UINT32_MAX)
    {
        if (!host && Spark::NativeDiagnostics::WorldIsOwnedByNonce(*world, m_stageCamera, owner) &&
            Spark::NativeDiagnostics::WorldHasCamera(*world, m_stageCamera))
        {
            return;
        }
        Spark::NativeDiagnostics::WorldDestroyOwnedByNonce(*world, m_stageCamera, owner);
        std::erase(m_stageEntities, m_stageCamera);
        m_stageCamera = UINT32_MAX;
    }
    if (host)
    {
        return;
    }
    const auto previousCameras = Spark::NativeDiagnostics::WorldGetCameraEntities(*world);
    const float cameraPosition[3] = {4.35f, 9.5f, -13.9f};
    const float cameraRotation[3] = {24.0f, -3.5f, 0};
    const auto camera = Spark::NativeDiagnostics::WorldEnsureMainCamera(*world, "Showcase_MainCamera", cameraPosition,
                                                                        cameraRotation, 60, 0.1f, 500);
    if (camera != 0xFFFFFFFFu &&
        std::find(previousCameras.begin(), previousCameras.end(), camera) == previousCameras.end())
    {
        Spark::NativeDiagnostics::WorldAddTag(*world, camera, "showcase.stage");
        Spark::NativeDiagnostics::WorldAttachOwnerProbe(*world, camera, owner, {});
        m_stageCamera = camera;
        m_stageEntities.push_back(camera);
    }
}

// =============================================================================
// Interactive Showcase HUD
// =============================================================================

#ifdef SPARK_HAS_IMGUI
namespace
{
    float ShowcaseUiScale()
    {
        if (const auto* block = Spark::Ui::Sdk::Runtime(); block != nullptr && block->scale > 0.0f)
        {
            return block->scale;
        }
        const ImGuiStyle& style = ImGui::GetStyle();
        return std::max(0.5f, style.FontScaleMain * style.FontScaleDpi);
    }

    float ShowcasePx(float logical)
    {
        return logical * ShowcaseUiScale();
    }

    ImVec4 ShowcaseRoleVec4(Spark::Ui::Sdk::UiRole role, ImU32 fallback)
    {
        return ImGui::ColorConvertU32ToFloat4(Spark::Ui::Sdk::Color(role, fallback));
    }
} // namespace
#endif

void GameplayShowcase::RenderDebugUI()
{
#ifdef SPARK_HAS_IMGUI
    using Spark::Ui::Sdk::UiRole;

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    if (vp)
    {
        ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + ShowcasePx(16.0f), vp->WorkPos.y + ShowcasePx(16.0f)),
                                ImGuiCond_FirstUseEver);
        const ImVec2 initialSize(ShowcasePx(470.0f), ShowcasePx(560.0f));
        ImGui::SetNextWindowSize(initialSize, ImGuiCond_FirstUseEver);
    }

    if (!ImGui::Begin("Spark Engine Showcase HUD"))
    {
        ImGui::End();
        return;
    }

    const ImVec4 accentCol = ShowcaseRoleVec4(UiRole::Accent, Spark::Ui::Sdk::kFallbackWarning);
    const ImVec4 okCol = ShowcaseRoleVec4(UiRole::Success, Spark::Ui::Sdk::kFallbackSuccess);
    const ImVec4 warnCol = ShowcaseRoleVec4(UiRole::Warning, Spark::Ui::Sdk::kFallbackWarning);
    const ImVec4 errCol = ShowcaseRoleVec4(UiRole::Error, Spark::Ui::Sdk::kFallbackError);

    const auto* localization = m_context ? m_context->GetLocalization() : nullptr;
    const std::string currentLang =
        localization ? Spark::NativeDiagnostics::LocalizationGetCurrentLanguage(*localization) : std::string("en");

    // --- Header & Live Telemetry Strip ---
    ImGui::TextColored(accentCol, "%s",
                       ShowcaseLocalization::ShowcaseText(localization, "showcase.status.title").c_str());
    const float fps = m_lastFrameDelta > 1e-5f ? (1.0f / m_lastFrameDelta) : 0.0f;
    ImGui::TextDisabled("Frame %.2f ms (%.0f FPS)  |  Uptime %.1f s  |  Props %zu", m_lastFrameDelta * 1000.0f, fps,
                        m_elapsedSeconds, m_exhibitEntities.size());

    // Localization live toggle + camera orbit toggle
    ImGui::Text("%s:", ShowcaseLocalization::ShowcaseText(localization, "showcase.status.language").c_str());
    ImGui::SameLine();
    if (currentLang == "en")
    {
        Spark::Ui::Sdk::PushSuccessButton();
    }
    if (ImGui::SmallButton("EN##showcase_lang"))
    {
        m_lastFeedback = SetLanguage("en");
    }
    if (currentLang == "en")
    {
        Spark::Ui::Sdk::PopSuccessButton();
    }
    ImGui::SameLine();
    if (currentLang == "fr")
    {
        Spark::Ui::Sdk::PushSuccessButton();
    }
    if (ImGui::SmallButton("FR##showcase_lang"))
    {
        m_lastFeedback = SetLanguage("fr");
    }
    if (currentLang == "fr")
    {
        Spark::Ui::Sdk::PopSuccessButton();
    }
    ImGui::SameLine();
    ImGui::Checkbox("Orbit Camera", &m_cameraOrbitEnabled);

    ImGui::Separator();

    // Public host services drive the same environment used by the renderer.
    if (auto* scenes = m_context ? m_context->GetTemplateSceneService() : nullptr)
    {
        float hour = scenes->GetTimeOfDay();
        if (hour >= 0)
        {
            ImGui::Text("%s: %.2f",
                        ShowcaseLocalization::ShowcaseText(localization, "showcase.status.time_of_day").c_str(), hour);
            ImGui::SetNextItemWidth(ShowcasePx(220.0f));
            if (ImGui::SliderFloat("Hour##showcase_tod", &hour, 0.0f, 23.99f, "%.2f h"))
            {
                scenes->SetTimeOfDay(hour);
            }
            ImGui::SameLine();
            if (ImGui::Checkbox("Hold Sun", &m_timePaused))
            {
                scenes->SetTimeOfDayScale(60.0f, m_timePaused);
            }
        }
        const std::string weatherName(scenes->GetCurrentWeatherName());
        const float cycleFrac = std::clamp(m_weatherTimer / WeatherCycleInterval, 0.0f, 1.0f);
        char weatherOverlay[64];
        std::snprintf(weatherOverlay, sizeof(weatherOverlay), "%s - next %.0fs", weatherName.c_str(),
                      std::max(0.0f, WeatherCycleInterval - m_weatherTimer));
        ImGui::ProgressBar(cycleFrac, ImVec2(ShowcasePx(280.0f), ShowcasePx(18.0f)), weatherOverlay);
        ImGui::SameLine();
        if (ImGui::Button("Cycle Weather"))
        {
            m_weatherTimer = 0.0f;
            m_lastFeedback = CycleWeather();
        }
    }
    ImGui::Separator();

    // --- Coroutine Pipeline Visualizer & Event Counters ---
    const ImVec4 stageCol =
        (m_coroutineStage == "complete") ? okCol : (m_coroutineStage.starts_with("failed") ? errCol : warnCol);
    ImGui::Text("%s:", ShowcaseLocalization::ShowcaseText(localization, "showcase.status.coroutine").c_str());
    ImGui::SameLine();
    ImGui::TextColored(stageCol, "[%s]", m_coroutineStage.c_str());
    ImGui::SameLine();
    if (ImGui::SmallButton("Re-run Coroutine"))
    {
        RestartCoroutineDemo();
    }

    ImGui::Text(
        "%s: %u (%.0f)  |  %s: %u  |  %s: %u",
        ShowcaseLocalization::ShowcaseText(localization, "showcase.status.damage_events").c_str(), m_totalDamageEvents,
        m_totalDamageDealt, ShowcaseLocalization::ShowcaseText(localization, "showcase.status.kill_events").c_str(),
        m_totalKillEvents, ShowcaseLocalization::ShowcaseText(localization, "showcase.status.weather_changes").c_str(),
        m_totalWeatherChanges);

    // --- World Persistence & Entity Spawning ---
    ImGui::Separator();
    if (ImGui::Button("QuickSave"))
    {
        m_lastFeedback = DoQuickSave();
    }
    ImGui::SameLine();
    if (ImGui::Button("QuickLoad"))
    {
        m_lastFeedback = DoQuickLoad();
    }
    ImGui::SameLine();
    if (ImGui::Button("Spawn Entity"))
    {
        SpawnEntity();
    }
    if (!m_lastFeedback.empty())
    {
        ImGui::TextColored(okCol, "> %s", m_lastFeedback.c_str());
    }

    // --- Interactive Entity & Blender Exhibit Inspector ---
    auto* world = GetOwnedWorld();
    if (world && !m_spawnedEntities.empty())
    {
        ImGui::Separator();
        ImGui::Text("%s (%zu):", ShowcaseLocalization::ShowcaseText(localization, "showcase.status.spawned").c_str(),
                    m_spawnedEntities.size());

        const ImGuiTableFlags tableFlags =
            ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp;
        if (ImGui::BeginTable("##showcase_entities", 4, tableFlags))
        {
            ImGui::TableSetupColumn("Entity");
            ImGui::TableSetupColumn("Pos (m)");
            ImGui::TableSetupColumn("Health");
            ImGui::TableSetupColumn("Actions");
            ImGui::TableHeadersRow();

            for (uint32_t entityId : m_spawnedEntities)
            {
                ImGui::TableNextRow();
                ImGui::PushID(static_cast<int>(entityId));

                if (!Spark::NativeDiagnostics::WorldIsEntityValid(*world, entityId))
                {
                    ImGui::TableNextColumn();
                    ImGui::TextDisabled("#%u (destroyed)", entityId);
                    ImGui::PopID();
                    continue;
                }

                const std::string name = Spark::NativeDiagnostics::WorldGetEntityName(*world, entityId);
                float position[3], rotation[3], scale[3];
                const bool hasTransform =
                    Spark::NativeDiagnostics::WorldGetTransform(*world, entityId, position, rotation, scale);
                float health = 0, maxHealth = 0;
                bool dead = false;
                const bool hasHealth =
                    Spark::NativeDiagnostics::WorldGetHealth(*world, entityId, health, maxHealth, dead);
                const bool isSelected = m_selectedEntity && *m_selectedEntity == entityId;
                const bool isCoroTarget = m_coroutineTarget && *m_coroutineTarget == entityId;

                ImGui::TableNextColumn();
                std::string rowLabel =
                    "#" + std::to_string(entityId) + " " + (name.empty() ? std::string("<unnamed>") : name);
                if (isCoroTarget)
                {
                    rowLabel += " *";
                }
                if (ImGui::Selectable(rowLabel.c_str(), isSelected))
                {
                    m_selectedEntity = entityId;
                }

                ImGui::TableNextColumn();
                if (hasTransform)
                {
                    ImGui::Text("(%.1f, %.1f)", position[0], position[2]);
                }
                else
                {
                    ImGui::TextDisabled("--");
                }

                ImGui::TableNextColumn();
                if (hasHealth)
                {
                    const float frac = maxHealth > 0.0f ? std::clamp(health / maxHealth, 0.0f, 1.0f) : 0.0f;
                    char hpText[40];
                    if (dead || health <= 0.0f)
                    {
                        std::snprintf(hpText, sizeof(hpText), "DEAD (0/%.0f)", maxHealth);
                    }
                    else
                    {
                        std::snprintf(hpText, sizeof(hpText), "%.0f/%.0f", health, maxHealth);
                    }
                    ImGui::PushStyleColor(ImGuiCol_PlotHistogram, dead ? errCol : okCol);
                    const ImVec2 hpBarSz(ShowcasePx(96.0f), ShowcasePx(15.0f));
                    ImGui::ProgressBar(frac, hpBarSz, hpText);
                    ImGui::PopStyleColor();
                }

                ImGui::TableNextColumn();
                if (ImGui::SmallButton("-25"))
                {
                    m_selectedEntity = entityId;
                    DamageEntity(entityId, CoroutineHealthDelta);
                }
                ImGui::SameLine();
                if (ImGui::SmallButton("+25"))
                {
                    m_selectedEntity = entityId;
                    HealEntity(entityId, CoroutineHealthDelta);
                }
                ImGui::SameLine();
                if (ImGui::SmallButton("Cam"))
                {
                    m_selectedEntity = entityId;
                    m_cameraOrbitEnabled = true;
                }

                ImGui::PopID();
            }
            ImGui::EndTable();
        }
    }

    // --- Exhibit Kit & EventBus Stream ---
    if (ImGui::CollapsingHeader("Exhibit Kit & EventBus Stream", ImGuiTreeNodeFlags_DefaultOpen))
    {
        if (world && !m_exhibitEntities.empty())
        {
            ImGui::TextDisabled("Blender Showcase Kit (%zu props):", m_exhibitEntities.size());
            for (uint32_t propId : m_exhibitEntities)
            {
                if (!Spark::NativeDiagnostics::WorldIsEntityValid(*world, propId))
                {
                    continue;
                }
                const auto name = Spark::NativeDiagnostics::WorldGetEntityName(*world, propId);
                const auto mesh = Spark::NativeDiagnostics::WorldGetMeshPath(*world, propId);
                ImGui::BulletText("%s  [%s]", name.c_str(), mesh.c_str());
            }
        }
        if (!m_eventLog.empty())
        {
            ImGui::Separator();
            ImGui::TextDisabled("Recent EventBus Traffic:");
            for (auto it = m_eventLog.rbegin(); it != m_eventLog.rend(); ++it)
            {
                ImGui::TextUnformatted(it->c_str());
            }
        }
    }

    ImGui::End();
#endif
}
