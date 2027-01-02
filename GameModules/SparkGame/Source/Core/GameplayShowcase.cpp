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
#include <iterator>
#include <ranges>
#include <string_view>

#ifdef SPARK_HAS_IMGUI
#include "Spark/UiTheme.h"
#include <imgui.h>
#endif

namespace
{
    constexpr float cameraPosition[3] = {-4.25f, 9.5f, -12.88f};
    constexpr float cameraRotation[3] = {23.8f, 11.8f, 0};
    constexpr const char* KeeperNames[] = {"Player", "Enemy_Alpha", "Enemy_Bravo"};
    constexpr const char* KeeperPaths[] = {
        "Assets/Models/Showcase/Meridian/lunar.obj",
        "Assets/Models/Showcase/Meridian/solar.obj",
        "Assets/Models/Showcase/Meridian/stellar.obj",
    };
    constexpr const char* HandNames[] = {"Showcase_LunarNeedle", "Showcase_SolarNeedle", "Showcase_StellarNeedle",
                                         "Showcase_ChartNeedle"};
    constexpr const char* BezelNames[] = {"Showcase_LunarBezel", "Showcase_SolarBezel", "Showcase_StellarBezel",
                                          "Showcase_ChartBezel"};
    constexpr auto HandPath = "Assets/Models/Showcase/Meridian/pointer.obj";
    constexpr auto BezelPath = "Assets/Models/Showcase/Meridian/bezel.obj";
    constexpr auto SkyPath = "Assets/Models/Showcase/Meridian/celestial.obj";
    constexpr auto TrophyPath = "Assets/Models/Showcase/Kit/solar_trophy.obj";
} // namespace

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
    if (!m_context->IsHeadless())
    {
        SpawnExhibit();
    }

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
    m_meridian = {};
    m_meridianHint.reset();
    m_cameraOrbitEnabled = false;
    m_cameraOrbitAngle = 0.0f;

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

void GameplayShowcase::SetCameraOrbitEnabled(bool enabled)
{
    m_cameraOrbitEnabled = enabled;
    if (enabled)
    {
        return;
    }
    m_cameraOrbitAngle = 0.0f;
    auto* world = GetOwnedWorld();
    const auto owner = reinterpret_cast<uintptr_t>(this);
    using Diagnostics = Spark::NativeDiagnostics;
    if (world && m_stageCamera != UINT32_MAX && Diagnostics::WorldIsOwnedByNonce(*world, m_stageCamera, owner) &&
        Diagnostics::WorldHasCamera(*world, m_stageCamera) && !Diagnostics::WorldHasForeignMainCamera(*world, owner))
    {
        Diagnostics::WorldSetTransform(*world, m_stageCamera, cameraPosition, cameraRotation, nullptr);
    }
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

    if (!m_selectedEntity ||
        !Spark::NativeDiagnostics::WorldIsOwnedByNonce(*world, *m_selectedEntity, reinterpret_cast<uintptr_t>(this)))
    {
        return;
    }
    float focus[3]{};
    float ignoredRotation[3], ignoredScale[3];
    if (!Spark::NativeDiagnostics::WorldGetTransform(*world, *m_selectedEntity, focus, ignoredRotation, ignoredScale) ||
        !std::isfinite(focus[0]) || !std::isfinite(focus[1]) || !std::isfinite(focus[2]))
    {
        return;
    }

    m_cameraOrbitAngle = std::fmod(m_cameraOrbitAngle + deltaTime * 0.45f, 6.2831853f);
    constexpr float radius = 3.394f;
    constexpr float radiansToDegrees = 57.2957795f;
    // EnsureStageCamera already validated the owner this frame. Never move the host's camera.
    float position[3], rotation[3], scale[3];
    if (Spark::NativeDiagnostics::WorldGetTransform(*world, m_stageCamera, position, rotation, scale))
    {
        position[0] = focus[0] + std::sin(m_cameraOrbitAngle) * radius;
        position[1] = focus[1] + 3.59f;
        focus[1] += 1.122f;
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
    if (!ReadCoroutineTargetHealth(health, maxHealth, dead) || !m_coroutineTarget)
    {
        AbortCoroutineSequence("target lost before damage");
        return;
    }

    const auto target = *m_coroutineTarget;
    const float damage = std::min(CoroutineHealthDelta, health);
    Spark::NativeDiagnostics::WorldSetHealth(*m_context->GetWorld(), target, health - damage, maxHealth);
    m_coroutineStage = "damaged target";

    if (auto* eventBus = m_context->GetEventBus())
    {
        eventBus->Publish(
            Spark::EntityDamagedEvent{.entityId = target, .damage = damage, .damageSource = "ShowcaseCoroutine"});
    }
}

void GameplayShowcase::HealCoroutineTarget()
{
    float health = 0, maxHealth = 0;
    bool dead = false;
    if (!ReadCoroutineTargetHealth(health, maxHealth, dead) || !m_coroutineTarget)
    {
        AbortCoroutineSequence("target lost before heal");
        return;
    }

    const auto target = *m_coroutineTarget;
    health = std::min(maxHealth, health + CoroutineHealthDelta);
    Spark::NativeDiagnostics::WorldSetHealth(*m_context->GetWorld(), target, health, maxHealth);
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

    if (HasForeignShowcaseEntities())
    {
        return "QuickSave unavailable during showcase handoff";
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

    if (HasForeignShowcaseEntities())
    {
        return "QuickLoad unavailable during showcase handoff";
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
    BindMeridian();
    EnsureStageCamera();
    if (m_meridian.sky != UINT32_MAX)
    {
        SetCameraOrbitEnabled(false);
    }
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
    if (m_context->IsHeadless())
    {
        Spark::NativeDiagnostics::WorldSetMesh(*world, entity, "Assets/Models/character.obj");
        const bool player = entityName == "Player";
        const bool target = entityName == "CoroutineTarget";
        Spark::NativeDiagnostics::WorldSetMeshTint(*world, entity, player ? 0.15f : 1.0f,
                                                   target ? 0.8f : (player ? 0.7f : 0.25f), player ? 1.0f : 0.18f,
                                                   1.0f);
    }
    else
    {
        // Later console spawns, even a duplicate name, are workshop helpers.
        const auto index = m_spawnedEntities.size();
        const auto* path = index < 3 && entityName == KeeperNames[index] ? KeeperPaths[index]
                                                                         : "Assets/Models/Showcase/Meridian/helper.obj";
        Spark::NativeDiagnostics::WorldSetMesh(*world, entity, path, 0.186f);
    }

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

bool GameplayShowcase::SpawnExhibit()
{
    auto* world = GetOwnedWorld();
    if (!world)
    {
        return false;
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
        const char* material = nullptr;
    };
    constexpr ExhibitProp exhibit[] = {
        {"Exhibit_DisplayPedestal",
         "Assets/Models/Showcase/Kit/display_pedestal.obj",
         {3, 0.155f, 4.44f},
         180,
         {1.5f, 1.5f, 1.5f},
         {0.77f, 0.88f, 1}},
        {"Exhibit_InfoSignpost",
         "Assets/Models/Showcase/Kit/info_signpost.obj",
         {-3.561f, 0, -3.117f},
         154,
         {1, 1, 1},
         {0.98f, 0.92f, 0.75f}},
        {"Exhibit_SupplyCrate",
         "Assets/Models/Showcase/Kit/supply_crate.obj",
         {10.847f, 0, -3.218f},
         202,
         {1, 1, 1},
         {1, 0.52f, 0.24f}},
        {"Exhibit_LightPylon",
         "Assets/Models/Showcase/Kit/light_pylon.obj",
         {-2.38f, 0, 3.06f},
         130,
         {1, 1, 1},
         {0.42f, 0.86f, 1}},
    };
    constexpr ExhibitProp propStage[] = {
        {"Showcase_StageFloor", "Assets/Models/Plane.obj", {3, -0.071f, 4}, 0, {42, 1, 36}, {0.1f, 0.14f, 0.23f}},
        {"Showcase_SolarTrophy", TrophyPath, {3, 1.805f, 4.44f}, 171, {1.28f, 1.28f, 1.28f}, {1, 0.74f, 0.26f}},
        {"Showcase_CenterSpan",
         "Assets/Models/Showcase/Kit/gallery_frame.obj",
         {3, 0, 6.773f},
         180,
         {1.36f, 1.28f, 1},
         {0.91f, 0.95f, 1}},
        {"Showcase_Orrery",
         "Assets/Models/Showcase/Kit/showcase_orrery_monument.obj",
         {-4, 0, 6.8f},
         151,
         {1.17f, 1.17f, 1.17f},
         {1, 0.77f, 0.43f},
         0.08f},
        {"Showcase_CalibrationBay",
         "Assets/Models/Showcase/Kit/showcase_lighting_arch_pavilion.obj",
         {12, 0, 5.42f},
         202,
         {0.92f, 0.92f, 0.92f},
         {0.65f, 0.86f, 1},
         0.14f},
        {"Showcase_FoucaultPendulum",
         "Assets/Models/Showcase/Kit/showcase_foucault_pendulum.obj",
         {8.78f, 0, 10.6f},
         180,
         {1, 1, 1},
         {1, 1, 1}},
        {"Showcase_RearSpan",
         "Assets/Models/Showcase/Kit/gallery_frame.obj",
         {-5.1f, 0, 11.7f},
         180,
         {1.61f, 1.58f, 1},
         {0.24f, 0.46f, 0.69f}},
        {"Showcase_KeyLight",
         "Assets/Models/Showcase/Kit/light_pylon.obj",
         {7.27f, 0, 3.21f},
         230,
         {1, 1, 1},
         {1, 0.83f, 0.46f}},
        {"Showcase_RimLeft",
         "Assets/Models/Showcase/Kit/light_pylon.obj",
         {-7.8f, 0, 0.78f},
         119,
         {1.31f, 1.31f, 1.31f},
         {0.48f, 0.89f, 1}},
        {"Showcase_RimRight",
         "Assets/Models/Showcase/Kit/light_pylon.obj",
         {14.5f, 0, 0.5f},
         241,
         {1.31f, 1.31f, 1.31f},
         {0.48f, 0.89f, 1}},
        {"Showcase_FlightCase",
         "Assets/Models/Showcase/Kit/supply_crate.obj",
         {11.69f, 0, -2.44f},
         162,
         {1.3f, 1.3f, 1.3f},
         {0.48f, 0.62f, 0.82f}},
        {"Showcase_Dais",
         "Assets/Models/Showcase/Kit/display_pedestal.obj",
         {3, -0.01f, 4.44f},
         0,
         {3.45f, 0.15f, 3.45f},
         {0.18f, 0.4f, 0.72f}},
        {"Showcase_MeridianSky",
         SkyPath,
         {0, 0, 0},
         0,
         {1, 1, 1},
         {1, 1, 1},
         0.076f,
         "Assets/Materials/Showcase/Meridian/celestial.json"},
        {"Showcase_Province",
         "Assets/Models/Showcase/Meridian/province.obj",
         {0, 0, 0},
         0,
         {1, 1, 1},
         {1, 1, 1},
         0.131f},
        {"Showcase_Chart",
         "Assets/Models/Showcase/Meridian/map.obj",
         {0, 0, 0},
         0,
         {1, 1, 1},
         {1, 1, 1},
         0.046f,
         "Assets/Materials/Showcase/Meridian/map.json"},
        {"Showcase_Arcade", "Assets/Models/Showcase/Meridian/arcade.obj", {0, 0, 0}, 0, {1, 1, 1}, {1, 1, 1}, 0.17f},
        {"Showcase_LampRail", "Assets/Models/Showcase/Meridian/lamps.obj", {0, 0, 0}, 0, {1, 1, 1}, {1, 1, 1}, 0.143f},
        {"Showcase_LunarBezel", BezelPath, {0, 0, 0}, 0, {1, 1, 1}, {1, 1, 1}, 0.145f},
        {"Showcase_LunarNeedle", HandPath, {0, 0, 0}, 0, {1, 1, 1}, {1, 1, 1}, 0.23f},
        {"Showcase_SolarBezel", BezelPath, {3, 0, 0}, 0, {1, 1, 1}, {1, 1, 1}, 0.145f},
        {"Showcase_SolarNeedle", HandPath, {3, 0, 0}, 0, {1, 1, 1}, {1, 1, 1}, 0.23f},
        {"Showcase_StellarBezel", BezelPath, {6, 0, 0}, 0, {1, 1, 1}, {1, 1, 1}, 0.145f},
        {"Showcase_StellarNeedle", HandPath, {6, 0, 0}, 0, {1, 1, 1}, {1, 1, 1}, 0.23f},
        {"Showcase_ChartBezel", BezelPath, {3, 0, -3.119f}, 0, {0.8f, 0.8f, 0.8f}, {1, 1, 1}, 0.139f},
        {"Showcase_ChartNeedle", HandPath, {3, 0, -3.119f}, 0, {0.8f, 0.8f, 0.8f}, {1, 1, 1}, 0.23f},
    };
    const auto place = [this, world](const ExhibitProp& prop, const char* tag, std::vector<uint32_t>& owned)
    {
        const uint32_t entity = Spark::NativeDiagnostics::WorldCreateEntity(*world, prop.name);
        owned.push_back(entity);
        Spark::NativeDiagnostics::WorldAddTag(*world, entity, tag);
        Spark::NativeDiagnostics::WorldAttachOwnerProbe(*world, entity, reinterpret_cast<uintptr_t>(this), {});
        const float rotation[3] = {0, prop.yaw, 0};
        Spark::NativeDiagnostics::WorldSetTransform(*world, entity, prop.position, rotation, prop.scale);
        const float rgba[4]{prop.tint[0], prop.tint[1], prop.tint[2], 1};
        Spark::NativeDiagnostics::WorldSetMeshProperties(*world, entity, prop.meshPath,
                                                         prop.material ? prop.material : "", rgba, prop.emission, true,
                                                         !prop.material);
    };
    if (m_exhibitEntities.empty())
    {
        for (const ExhibitProp& prop : exhibit)
        {
            place(prop, "showcase.exhibit", m_exhibitEntities);
        }
        Spark::ModuleLog::Info(m_context, "[Showcase] Placed {} exhibit props from Assets/Models/Showcase/Kit",
                               m_exhibitEntities.size());
    }
    if (!m_context->IsHeadless() && m_stageEntities.empty())
    {
        for (const ExhibitProp& prop : propStage)
        {
            place(prop, "showcase.stage", m_stageEntities);
        }
        BindMeridian();
        EnsureStageCamera();
    }

    // A repeated request must neither duplicate a kit nor claim a recycled ID.
    const auto owner = reinterpret_cast<uintptr_t>(this);
    return m_exhibitEntities.size() == std::size(exhibit) &&
           std::all_of(m_exhibitEntities.begin(), m_exhibitEntities.end(),
                       [world, owner](uint32_t id)
                       {
                           return Spark::NativeDiagnostics::WorldIsOwnedByNonce(*world, id, owner) &&
                                  Spark::NativeDiagnostics::WorldHasMesh(*world, id);
                       });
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
    SyncMeridianSky(!host);
    if (m_stageCamera != UINT32_MAX)
    {
        if (!host && Spark::NativeDiagnostics::WorldIsOwnedByNonce(*world, m_stageCamera, owner) &&
            Spark::NativeDiagnostics::WorldHasCamera(*world, m_stageCamera) &&
            Spark::NativeDiagnostics::WorldHasForeignMainCamera(*world, 0))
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
// Meridian calibration. Only the existing actors and stage meshes participate.
// =============================================================================

bool GameplayShowcase::HasForeignShowcaseEntities() const
{
    // A world snapshot preserves tags but discards runtime owner probes. A second
    // live instance must finish handing off before either side saves or reloads.
    const auto* world = GetOwnedWorld();
    if (!world || m_meridian.trophy == UINT32_MAX)
    {
        return false;
    }
    using Diagnostics = Spark::NativeDiagnostics;
    for (const auto id : Diagnostics::WorldFindEntitiesByTag(*world, "showcase.stage"))
    {
        if (id != m_meridian.trophy && Diagnostics::WorldGetEntityName(*world, id) == "Showcase_SolarTrophy" &&
            Diagnostics::WorldGetMeshPath(*world, id) == TrophyPath &&
            !Diagnostics::WorldIsOwnedByNonce(*world, id, reinterpret_cast<uintptr_t>(this)))
        {
            return true;
        }
    }
    return false;
}

void GameplayShowcase::BindMeridian()
{
    m_meridian = {};
    m_meridianHint.reset();
    auto* world = GetOwnedWorld();
    if (!world || m_context->IsHeadless())
    {
        return;
    }

    using Diagnostics = Spark::NativeDiagnostics;
    const auto find = [&](const std::vector<uint32_t>& group, const char* name, const char* path)
    {
        uint32_t result = UINT32_MAX;
        for (const auto id : group)
        {
            if (Diagnostics::WorldIsOwnedByNonce(*world, id, reinterpret_cast<uintptr_t>(this)) &&
                Diagnostics::WorldGetEntityName(*world, id) == name &&
                Diagnostics::WorldGetMeshPath(*world, id) == path)
            {
                if (result != UINT32_MAX)
                {
                    return UINT32_MAX; // Ambiguous restored scene. Never choose by entity number.
                }
                result = id;
            }
        }
        return result;
    };
    for (unsigned i = 0; i < 3; ++i)
    {
        m_meridian.keepers[i] = find(m_spawnedEntities, KeeperNames[i], KeeperPaths[i]);
    }
    for (unsigned i = 0; i < 4; ++i)
    {
        m_meridian.hands[i] = find(m_stageEntities, HandNames[i], HandPath);
        m_meridian.bezels[i] = find(m_stageEntities, BezelNames[i], BezelPath);
    }
    m_meridian.trophy = find(m_stageEntities, "Showcase_SolarTrophy", TrophyPath);
    m_meridian.sky = find(m_stageEntities, "Showcase_MeridianSky", SkyPath);
}

void GameplayShowcase::SyncMeridianSky(bool visible)
{
    using Diagnostics = Spark::NativeDiagnostics;
    auto* world = GetOwnedWorld();
    const auto id = m_meridian.sky;
    if (world && id != UINT32_MAX && Diagnostics::WorldIsOwnedByNonce(*world, id, reinterpret_cast<uintptr_t>(this)) &&
        Diagnostics::WorldIsMeshVisible(*world, id) != visible && Diagnostics::WorldGetMeshPath(*world, id) == SkyPath)
    {
        Diagnostics::WorldSetMeshVisible(*world, id, visible);
    }
}

std::optional<ShowcaseMeridian::Calibration> GameplayShowcase::ReadCalibration() const
{
    using Diagnostics = Spark::NativeDiagnostics;
    using ShowcaseMeridian::Calibration;
    using ShowcaseMeridian::Charts;
    using ShowcaseMeridian::Degrees;
    using ShowcaseMeridian::Dials;
    using ShowcaseMeridian::Notches;
    const auto* world = GetOwnedWorld();
    if (!world || m_context->IsHeadless())
    {
        return std::nullopt;
    }
    const auto owned = [&](uint32_t id, const char* path)
    {
        return id != UINT32_MAX && Diagnostics::WorldIsOwnedByNonce(*world, id, reinterpret_cast<uintptr_t>(this)) &&
               Diagnostics::WorldIsActive(*world, id) && Diagnostics::WorldIsMeshVisible(*world, id) &&
               Diagnostics::WorldGetMeshPath(*world, id) == path;
    };
    if (!owned(m_meridian.trophy, TrophyPath))
    {
        return std::nullopt;
    }

    Calibration state;
    for (unsigned i = 0; i < 4; ++i)
    {
        const auto hand = m_meridian.hands[i], bezel = m_meridian.bezels[i];
        if (!owned(hand, HandPath) || !owned(bezel, BezelPath))
        {
            return std::nullopt;
        }
        float p[3], r[3], s[3], base[3], br[3], bs[3];
        if (!Diagnostics::WorldGetTransform(*world, hand, p, r, s) ||
            !Diagnostics::WorldGetTransform(*world, bezel, base, br, bs))
        {
            return std::nullopt;
        }
        for (int axis = 0; axis < 3; ++axis)
        {
            if (!(std::abs(base[axis] - p[axis]) < 0.001f && std::abs(bs[axis] - s[axis]) < 0.001f && s[axis] > 0.0f &&
                  std::abs(br[axis]) < 0.001f && (axis == 1 || std::abs(r[axis]) < 0.001f)))
            {
                return std::nullopt;
            }
        }
        const float notch = std::round(r[1] / Degrees);
        if (!(notch >= 0 && notch < Notches && std::abs(r[1] - notch * Degrees) < 0.001f))
        {
            return std::nullopt;
        }
        if (i == 3)
        {
            state.chart = static_cast<unsigned>(notch);
            continue;
        }
        const auto keeper = m_meridian.keepers[i];
        float hp, capacity;
        bool dead;
        if (!owned(keeper, KeeperPaths[i]) || !Diagnostics::WorldGetHealth(*world, keeper, hp, capacity, dead) ||
            dead || !(hp > 0.0f) || !Diagnostics::WorldGetTransform(*world, keeper, p, r, s))
        {
            return std::nullopt;
        }
        for (int axis = 0; axis < 3; ++axis)
        {
            if (!(std::abs(base[axis] - p[axis]) < 0.001f))
            {
                return std::nullopt;
            }
        }
        state.dials[i] = static_cast<unsigned>(notch);
    }
    // Each legal move advances exactly two hands. Reject unreachable saved positions.
    if (state.chart > Charts.size() || (state.chart == 0 && state.dials != Dials{}) ||
        (state.dials[0] + state.dials[1] + state.dials[2]) % 2 != 0)
    {
        return std::nullopt;
    }
    return state;
}

void GameplayShowcase::WriteCalibration(const ShowcaseMeridian::Calibration& state)
{
    // Game thread only, directly after validating the complete set and before callbacks.
    using Diagnostics = Spark::NativeDiagnostics;
    auto* world = GetOwnedWorld();
    if (!world)
    {
        return;
    }
    m_meridianHint.reset();
    for (unsigned i = 0; i < 4; ++i)
    {
        const unsigned notch = i < 3 ? state.dials[i] : state.chart;
        const auto hand = m_meridian.hands[i];
        float p[3], r[3], s[3];
        if (!Diagnostics::WorldGetTransform(*world, hand, p, r, s))
        {
            return;
        }
        r[1] = static_cast<float>(notch) * ShowcaseMeridian::Degrees;
        Diagnostics::WorldSetTransform(*world, hand, p, r, s);
        const bool aligned = i < 3 ? notch == 0 && state.chart != 0 : state.Solved();
        Diagnostics::WorldSetMeshEmissive(*world, hand, aligned ? 0.85f : 0.23f);
        Diagnostics::WorldSetMeshEmissive(*world, m_meridian.bezels[i], aligned ? 0.56f : 0.145f);
    }
    Diagnostics::WorldSetMeshEmissive(*world, m_meridian.trophy, state.Solved() ? 0.72f : 0.0f);
}

bool GameplayShowcase::AdvanceCalibration()
{
    using ShowcaseMeridian::Charts;
    auto state = ReadCalibration();
    if (!state || (state->chart != 0 && !state->Solved()))
    {
        return false;
    }
    state->chart = state->chart == Charts.size() ? 1u : state->chart + 1;
    state->dials = Charts[state->chart - 1];
    WriteCalibration(*state);
    SetCameraOrbitEnabled(false);
    return true;
}

bool GameplayShowcase::ResetCalibration()
{
    auto state = ReadCalibration();
    if (!state || state->chart == 0 || state->Solved())
    {
        return false;
    }
    state->dials = ShowcaseMeridian::Charts[state->chart - 1];
    WriteCalibration(*state);
    return true;
}

bool GameplayShowcase::TurnDial(unsigned keeper)
{
    auto state = ReadCalibration();
    if (!state || keeper >= 3 || state->chart == 0 || state->Solved())
    {
        return false;
    }
    for (unsigned index : {keeper, (keeper + 1) % 3})
    {
        state->dials[index] = (state->dials[index] + 1) % ShowcaseMeridian::Notches;
    }
    WriteCalibration(*state);
    m_selectedEntity = m_meridian.keepers[keeper];
    if (auto* bus = m_context->GetEventBus())
    {
        constexpr const char* actions[] = {"Meridian.Moon", "Meridian.Sun", "Meridian.Star"};
        PushTelemetryEvent(actions[keeper]);
        bus->Publish(Spark::InputActionEvent{.actionName = actions[keeper], .pressed = true});
        bus->Publish(Spark::InputActionEvent{.actionName = actions[keeper], .pressed = false});
    }
    return true;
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

void GameplayShowcase::RenderCalibration()
{
#ifdef SPARK_HAS_IMGUI
    using Spark::Ui::Sdk::UiRole;
    const auto* locale = m_context ? m_context->GetLocalization() : nullptr;
    const auto tr = [locale](const char* key) { return ShowcaseLocalization::ShowcaseText(locale, key); };
    const auto state = ReadCalibration();
    ImGui::Separator();
    if (!state)
    {
        ImGui::TextWrapped("%s", tr("showcase.meridian.offline").c_str());
        return;
    }
    if (!state->chart)
    {
        ImGui::TextWrapped("%s", tr("showcase.meridian.intro").c_str());
        if (ImGui::Button((tr("showcase.meridian.start") + "###MeridianAdvance").c_str(), ImVec2(-1, 0)))
        {
            AdvanceCalibration();
        }
        return;
    }

    ImGui::Text("%s  %u / 3", tr("showcase.meridian.chart").c_str(), state->chart);
    if (state->Solved())
    {
        const bool finalChart = state->chart == ShowcaseMeridian::Charts.size();
        const auto message = tr(finalChart ? "showcase.meridian.finale" : "showcase.meridian.done");
        ImGui::PushStyleColor(ImGuiCol_Text, ShowcaseRoleVec4(UiRole::Success, Spark::Ui::Sdk::kFallbackSuccess));
        ImGui::TextWrapped("%s", message.c_str());
        ImGui::PopStyleColor();
        if (ImGui::Button(
                (tr(finalChart ? "showcase.meridian.replay" : "showcase.meridian.next") + "###MeridianAdvance").c_str(),
                ImVec2(-1, 0)))
        {
            AdvanceCalibration();
        }
        return;
    }

    ImGui::TextWrapped("%s", tr("showcase.meridian.rule").c_str());
    const auto& style = ImGui::GetStyle();
    const float available = ImGui::GetContentRegionAvail().x;
    const float width = (available - 2 * style.ItemSpacing.x) / 3;
    const auto buttonWidth = [&](const std::string& label)
    { return ImGui::CalcTextSize(label.c_str()).x + 2 * style.FramePadding.x; };
    const std::string labels[] = {tr("showcase.meridian.moon"), tr("showcase.meridian.sun"),
                                  tr("showcase.meridian.star")};
    bool row = true;
    for (const auto& label : labels)
    {
        row = row && buttonWidth(label + "  5") <= width;
    }
    for (unsigned i = 0; i < 3; ++i)
    {
        if (row && i)
        {
            ImGui::SameLine();
        }
        const auto label = labels[i] + "  " + std::to_string(state->dials[i]) + "###MeridianKeeper" + std::to_string(i);
        const bool aligned = state->dials[i] == 0;
        if (aligned)
        {
            Spark::Ui::Sdk::PushSuccessButton();
        }
        const bool pressed = ImGui::Button(label.c_str(), ImVec2(row ? width : -1.0f, ImGui::GetFrameHeight() * 1.3f));
        if (aligned)
        {
            Spark::Ui::Sdk::PopSuccessButton();
        }
        if (pressed)
        {
            TurnDial(i);
        }
    }
    const auto retry = tr("showcase.meridian.retry");
    const auto hint = tr("showcase.meridian.hint");
    if (ImGui::Button((retry + "###MeridianReset").c_str()))
    {
        ResetCalibration();
    }
    if (buttonWidth(retry) + buttonWidth(hint) + style.ItemSpacing.x <= available)
    {
        ImGui::SameLine();
    }
    if (ImGui::Button((hint + "###MeridianHint").c_str()))
    {
        m_meridianHint = state->Hint();
    }
    if (m_meridianHint)
    {
        ImGui::TextWrapped("%s   %s", hint.c_str(), labels[*m_meridianHint].c_str());
    }
#endif
}

void GameplayShowcase::RenderDebugUI()
{
#ifdef SPARK_HAS_IMGUI
    using Spark::Ui::Sdk::UiRole;

    if (const auto* vp = ImGui::GetMainViewport())
    {
        const float margin = ShowcasePx(12.0f);
        const float width = std::min(ShowcasePx(350.0f), std::max(200.0f, vp->WorkSize.x * 0.39f));
        ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + margin, vp->WorkPos.y + margin), ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSize(ImVec2(width, 0), ImGuiCond_Always);
        ImGui::SetNextWindowSizeConstraints(ImVec2(0, 0), ImVec2(std::max(1.0f, vp->WorkSize.x - 2 * margin),
                                                                 std::max(1.0f, vp->WorkSize.y - 2 * margin)));
    }

    if (!ImGui::Begin("Spark Engine Showcase HUD", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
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

    const auto text = [localization](const char* key) { return ShowcaseLocalization::ShowcaseText(localization, key); };
    ImGui::PushStyleColor(ImGuiCol_Text, accentCol);
    ImGui::TextWrapped("%s", text("showcase.meridian.title").c_str());
    ImGui::PopStyleColor();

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
    bool orbit = m_cameraOrbitEnabled;
    if (ImGui::GetContentRegionAvail().x > ShowcasePx(288.0f))
    {
        ImGui::SameLine();
    }
    if (ImGui::Checkbox((text("showcase.meridian.orbit") + "###MeridianOrbit").c_str(), &orbit))
    {
        SetCameraOrbitEnabled(orbit);
    }

    RenderCalibration();
    ImGui::Separator();
    if (!ImGui::CollapsingHeader((text("showcase.meridian.tools") + "###MeridianTools").c_str()))
    {
        ImGui::End();
        return;
    }

    // Retain the full telemetry and inspector in a scrollable pane on narrow windows.
    ImGui::SetNextWindowContentSize(ImVec2(ShowcasePx(512), 0));
    if (!ImGui::BeginChild("##MeridianInspector", ImVec2(0, ShowcasePx(340)), ImGuiChildFlags_None,
                           ImGuiWindowFlags_HorizontalScrollbar))
    {
        ImGui::EndChild();
        ImGui::End();
        return;
    }
    // --- Header & Live Telemetry Strip ---
    ImGui::TextColored(accentCol, "%s",
                       ShowcaseLocalization::ShowcaseText(localization, "showcase.status.title").c_str());
    const float fps = m_lastFrameDelta > 1e-5f ? (1.0f / m_lastFrameDelta) : 0.0f;
    ImGui::TextDisabled("Frame %.2f ms (%.0f FPS)  |  Uptime %.1f s  |  Props %zu", m_lastFrameDelta * 1000.0f, fps,
                        m_elapsedSeconds, m_exhibitEntities.size());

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
            for (const auto& event : std::views::reverse(m_eventLog))
            {
                ImGui::TextUnformatted(event.c_str());
            }
        }
    }

    ImGui::EndChild();
    ImGui::End();
#endif
}
