/**
 * @file GameplayShowcase.cpp
 * @brief Implementation of GameplayShowcase — engine subsystem demonstration
 *
 * Wires up EventBus, SaveSystem, CoroutineScheduler, WeatherSystem,
 * LocalizationSystem, TimeOfDaySystem, and ECS entity management into
 * a cohesive showcase that runs within the SparkGame module.
 */

#include "GameplayShowcase.h"
#include "ShowcaseLocalization.h"

#include "Engine/Coroutine/CoroutineScheduler.h"
#include "Engine/Events/EventSystem.h"
#include "Engine/SaveSystem/SaveSystem.h"
#include "Graphics/WeatherSystem.h"
#include "Engine/Localization/LocalizationSystem.h"
#include "Engine/World/TimeOfDaySystem.h"
#include "Engine/ECS/Components.h"
#include "Spark/ModuleLog.h"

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
        return false;

    m_context = context;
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
            scheduler->StopCoroutine(m_coroutineName);
        m_coroutineScheduled = false;
        m_coroutineStage = "stopped";
    }
    m_coroutineTarget.reset();

    if (m_registeredTagSerializer)
    {
        // The host registry it was registered on (see RegisterCustomSerializer).
        if (auto* serializers = m_context ? m_context->GetComponentSerializers() : nullptr)
            serializers->Unregister("TagComponent");
        m_registeredTagSerializer = false;
    }

    // Destroy spawned entities and exhibit props
    auto* world = m_context ? m_context->GetWorld() : nullptr;
    if (world)
    {
        for (const auto* tracked : {&m_spawnedEntities, &m_exhibitEntities})
        {
            for (uint32_t entityId : *tracked)
            {
                auto entity = static_cast<EntityID>(entityId);
                if (world->GetRegistry().valid(entity))
                {
                    world->DestroyEntity(entity);
                }
            }
        }
    }
    m_spawnedEntities.clear();
    m_exhibitEntities.clear();
    m_selectedEntity.reset();
    m_eventLog.clear();

    // Release RAII subscription handles (auto-unsubscribes from EventBus)
    m_subscriptions.clear();

    // Logged before the context is released: ModuleLog is silent without one.
    Spark::ModuleLog::Info(m_context, "[Showcase] Gameplay showcase shut down");
    m_context = nullptr;
}

// =============================================================================
// Per-frame update
// =============================================================================

void GameplayShowcase::Update(float deltaTime)
{
    if (std::isfinite(deltaTime) && deltaTime > 0.0f)
    {
        m_lastFrameDelta = deltaTime;
        m_elapsedSeconds += deltaTime;
    }

    // Automatic weather cycling on a timer
    auto* weather = m_context->GetWeather();
    if (weather)
    {
        m_weatherTimer += deltaTime;
        if (m_weatherTimer >= WeatherCycleInterval)
        {
            m_weatherTimer = 0.0f;
            CycleWeather();
        }
    }

    UpdateCameraFocus(deltaTime);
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
    if (!m_cameraOrbitEnabled || !std::isfinite(deltaTime) || deltaTime <= 0.0f)
    {
        return;
    }

    auto* world = m_context ? m_context->GetWorld() : nullptr;
    if (!world)
    {
        return;
    }

    DirectX::XMFLOAT3 focus{3.0f, 0.8f, -1.5f};
    if (m_selectedEntity)
    {
        const auto target = static_cast<EntityID>(*m_selectedEntity);
        if (world->GetRegistry().valid(target))
        {
            if (const auto* targetTransform = world->GetComponent<Transform>(target))
            {
                focus = targetTransform->position;
            }
        }
    }

    m_cameraOrbitAngle += deltaTime * 0.45f;
    constexpr float kTwoPi = 6.2831853f;
    if (m_cameraOrbitAngle > kTwoPi)
    {
        m_cameraOrbitAngle -= kTwoPi;
    }

    constexpr float kOrbitRadius = 9.5f;
    constexpr float kOrbitHeight = 4.2f;
    for (EntityID camEntity : world->GetEntitiesWith<Camera, Transform>())
    {
        auto* camTransform = world->GetComponent<Transform>(camEntity);
        if (!camTransform)
        {
            continue;
        }
        camTransform->position.x = focus.x + std::sin(m_cameraOrbitAngle) * kOrbitRadius;
        camTransform->position.y = focus.y + kOrbitHeight;
        camTransform->position.z = focus.z - std::cos(m_cameraOrbitAngle) * kOrbitRadius;
        const float dx = focus.x - camTransform->position.x;
        const float dy = focus.y - camTransform->position.y;
        const float dz = focus.z - camTransform->position.z;
        const float horiz = std::sqrt(dx * dx + dz * dz);
        constexpr float kRadToDeg = 57.2957795f;
        camTransform->rotation.y = std::atan2(dx, dz) * kRadToDeg;
        camTransform->rotation.x = -std::atan2(dy, std::max(horiz, 0.001f)) * kRadToDeg;
        break;
    }
}

// =============================================================================
// Event subscriptions
// =============================================================================

void GameplayShowcase::SetupEventSubscriptions()
{
    auto* eventBus = m_context->GetEventBus();
    if (!eventBus)
        return;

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

    localization->SetFallbackLanguage("en");
    const auto languages = localization->GetAvailableLanguages();
    if (std::find(languages.begin(), languages.end(), localization->GetCurrentLanguage()) == languages.end())
    {
        localization->SetCurrentLanguage("en");
    }
    Spark::ModuleLog::Info(m_context, "[Showcase] Loaded showcase strings (en, fr); current language: {}",
                           localization->GetCurrentLanguage());
}

// =============================================================================
// Time of day setup
// =============================================================================

void GameplayShowcase::SetupTimeOfDay()
{
    auto* timeOfDay = m_context->GetTimeOfDay();
    if (!timeOfDay)
        return;

    // Configure a visible day/night cycle: 1 real second = 1 game minute
    timeOfDay->SetTimeOfDay(8.0f); // Start at 8:00 AM
    timeOfDay->SetTimeScale(60.0f);
    timeOfDay->SetPaused(false);

    Spark::ModuleLog::Info(m_context, "[Showcase] Time of day set to 08:00, time scale 60x (1 sec = 1 min)");
}

// =============================================================================
// Save system — custom component serializer
// =============================================================================

void GameplayShowcase::RegisterCustomSerializer()
{
    auto* saveSystem = m_context->GetSaveSystem();
    if (!saveSystem)
        return;

    // Register a custom serializer for TagComponent as a showcase example.
    // Built-in components (Transform, Health, Name) are already registered
    // by SaveSystem::Initialize(). Game modules register their own custom types here.
    //
    // Register on the HOST's registry. SparkEngineLib is linked statically into
    // this module on Windows, so ComponentSerializerRegistry::GetInstance() here
    // is a module-local copy the host SaveSystem never reads and the host's
    // owner-scoped teardown never reaches.
    auto* registry = m_context->GetComponentSerializers();
    if (!registry)
    {
        Spark::ModuleLog::Warn(
            m_context,
            "[Showcase] TagComponent serializer not registered: host exposes no ComponentSerializerRegistry");
        return;
    }

    // Never replace an engine serializer. A module-owned one may be the
    // outgoing image during hot reload; the host keeps it underneath ours and
    // removes it with that image, so register ours on top.
    if (!registry->HasSerializer("TagComponent") || !registry->GetSerializerOwner("TagComponent").empty())
    {
        registry->Register(
            "TagComponent",
            [](const void* comp) -> Spark::SerializedComponent
            {
                const auto* tag = static_cast<const TagComponent*>(comp);
                Spark::SerializedComponent sc;
                sc.typeName = "TagComponent";
                std::string joined;
                for (const auto& t : tag->tags)
                {
                    if (!joined.empty())
                        joined += ",";
                    joined += t;
                }
                sc.properties["tags"] = joined;
                return sc;
            },
            [](World& world, EntityID entity, const Spark::SerializedComponent& data)
            {
                TagComponent tag;
                const auto& tagsStr = data.properties.at("tags");
                size_t start = 0;
                size_t end = tagsStr.find(',');
                while (end != std::string::npos)
                {
                    tag.tags.insert(tagsStr.substr(start, end - start));
                    start = end + 1;
                    end = tagsStr.find(',', start);
                }
                if (start < tagsStr.size())
                    tag.tags.insert(tagsStr.substr(start));
                world.AddComponent<TagComponent>(entity, tag);
            });
        m_registeredTagSerializer = true;
    }

    Spark::ModuleLog::Info(m_context, "[Showcase] Registered TagComponent serializer with SaveSystem");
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
    for (size_t suffix = 1; scheduler->IsRunning(m_coroutineName); ++suffix)
    {
        m_coroutineName = std::string(LifecycleCoroutineName) + "." + std::to_string(suffix);
    }
    scheduler->StartCoroutine(m_coroutineName)
        .Do([this]() { SpawnCoroutineTarget(); })
        .WaitForSeconds(CoroutineDamageDelaySeconds)
        .Do([this]() { DamageCoroutineTarget(); })
        .WaitForSeconds(CoroutineHealDelaySeconds)
        .Do([this]() { HealCoroutineTarget(); });
    m_coroutineScheduled = true;
    m_coroutineStage = "scheduled";
    Spark::ModuleLog::Info(m_context, "[Showcase] Coroutine sequence scheduled (spawn -> 3s -> damage -> 2s -> heal)");
}

void GameplayShowcase::AbortCoroutineSequence(const std::string& reason)
{
    // Record the first failure and cancel the remaining steps so a later step cannot overwrite the root
    // cause. Called from inside a step, so the scheduler defers destruction to the end of this tick.
    m_coroutineStage = "failed: " + reason;
    m_coroutineScheduled = false;
    if (auto* scheduler = m_context ? m_context->GetCoroutineScheduler() : nullptr)
        scheduler->StopCoroutine(m_coroutineName);
    Spark::ModuleLog::Warn(m_context, "[Showcase] Coroutine sequence stopped: {}", reason);
}

HealthComponent* GameplayShowcase::FindCoroutineTargetHealth()
{
    auto* world = m_context ? m_context->GetWorld() : nullptr;
    if (!world || !m_coroutineTarget)
        return nullptr;

    const auto entity = static_cast<EntityID>(*m_coroutineTarget);
    if (!world->GetRegistry().valid(entity))
        return nullptr;
    return world->GetComponent<HealthComponent>(entity);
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
    auto* health = FindCoroutineTargetHealth();
    if (!health)
    {
        AbortCoroutineSequence("target lost before damage");
        return;
    }

    const float damage = std::min(CoroutineHealthDelta, health->health);
    health->health -= damage;
    m_coroutineStage = "damaged target";

    if (auto* eventBus = m_context->GetEventBus())
    {
        eventBus->Publish(Spark::EntityDamagedEvent{
            .entityId = *m_coroutineTarget, .damage = damage, .damageSource = "ShowcaseCoroutine"});
    }
}

void GameplayShowcase::HealCoroutineTarget()
{
    auto* health = FindCoroutineTargetHealth();
    if (!health)
    {
        AbortCoroutineSequence("target lost before heal");
        return;
    }

    health->health = std::min(health->maxHealth, health->health + CoroutineHealthDelta);
    m_coroutineScheduled = false;
    m_coroutineStage = "complete";
    Spark::ModuleLog::Info(m_context, "[Showcase] Coroutine: target healed to {} HP — sequence complete",
                           static_cast<int>(health->health));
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
        status += line("showcase.status.language", localization->GetCurrentLanguage());
    }
    status += line("showcase.status.spawned", std::to_string(m_spawnedEntities.size()));
    status += line("showcase.status.damage_events", std::to_string(m_totalDamageEvents));
    status += line("showcase.status.kill_events", std::to_string(m_totalKillEvents));
    status += line("showcase.status.weather_changes", std::to_string(m_totalWeatherChanges));
    status += line("showcase.status.total_damage", std::to_string(static_cast<int>(m_totalDamageDealt)));
    status += line("showcase.status.coroutine", m_coroutineStage);

    // Weather info
    auto* weather = m_context ? m_context->GetWeather() : nullptr;
    if (weather)
    {
        const auto& state = weather->GetCurrentState();
        status += line("showcase.status.weather", Spark::WeatherSystem::GetWeatherTypeName(state.type));
        status +=
            line("showcase.status.weather_timer", std::to_string(static_cast<int>(m_weatherTimer)) + "s / " +
                                                      std::to_string(static_cast<int>(WeatherCycleInterval)) + "s");
    }

    // Time of day info
    auto* timeOfDay = m_context ? m_context->GetTimeOfDay() : nullptr;
    if (timeOfDay)
    {
        status += line("showcase.status.time_of_day", timeOfDay->GetTimeString());
        status += line("showcase.status.day_count", std::to_string(timeOfDay->GetDayCount()));
    }

    return status;
}

std::string GameplayShowcase::SetLanguage(const std::string& languageCode)
{
    auto* localization = m_context ? m_context->GetLocalization() : nullptr;
    if (!localization)
    {
        return "Localization system not available";
    }
    if (!localization->SetCurrentLanguage(languageCode))
    {
        std::string available;
        for (const auto& code : localization->GetAvailableLanguages())
        {
            available += (available.empty() ? "" : ", ") + code;
        }
        return "Language '" + languageCode + "' is not loaded (available: " + available + ")";
    }
    return "Language set to " + languageCode;
}

std::string GameplayShowcase::CycleWeather()
{
    auto* weather = m_context ? m_context->GetWeather() : nullptr;
    if (!weather)
        return "Weather system not available";

    // Cycle: Clear → Rain → Storm → Snow → Clear
    static constexpr Spark::WeatherType cycle[] = {
        Spark::WeatherType::Clear,
        Spark::WeatherType::Rain,
        Spark::WeatherType::Storm,
        Spark::WeatherType::Snow,
    };
    static constexpr int cycleCount = static_cast<int>(std::size(cycle));

    m_currentWeatherIndex = (m_currentWeatherIndex + 1) % cycleCount;
    auto newType = cycle[m_currentWeatherIndex];
    weather->SetWeather(newType, -1.0f, 5.0f);

    std::string name = Spark::WeatherSystem::GetWeatherTypeName(newType);
    Spark::ModuleLog::Info(m_context, "[Showcase] Weather cycling to: {}", name);
    return "Weather transitioning to: " + name;
}

std::string GameplayShowcase::DoQuickSave()
{
    auto* saveSystem = m_context ? m_context->GetSaveSystem() : nullptr;
    auto* world = m_context ? m_context->GetWorld() : nullptr;
    if (!saveSystem || !world)
        return "Save system or world not available";

    Spark::SaveMetadata meta;
    meta.saveName = "Showcase QuickSave";
    meta.sceneName = "ShowcaseScene";

    if (saveSystem->QuickSave(*world, meta))
    {
        Spark::ModuleLog::Info(m_context, "[Showcase] QuickSave succeeded");
        return "QuickSave successful";
    }
    return "QuickSave failed";
}

std::string GameplayShowcase::DoQuickLoad()
{
    auto* saveSystem = m_context ? m_context->GetSaveSystem() : nullptr;
    auto* world = m_context ? m_context->GetWorld() : nullptr;
    if (!saveSystem || !world)
        return "Save system or world not available";

    if (!saveSystem->QuickLoad(*world))
        return "QuickLoad failed — no quicksave found";

    // The snapshot records world state, not the coroutine's progress, and the load renumbered
    // every entity (including the coroutine target). Resuming the sequence would drive a stale
    // entity id, and restarting it would spawn into the restored world, so cancel it instead.
    if (m_coroutineScheduled)
    {
        if (auto* scheduler = m_context->GetCoroutineScheduler())
            scheduler->StopCoroutine(m_coroutineName);
        m_coroutineScheduled = false;
        m_coroutineStage = "stopped by quickload";
    }
    m_coroutineTarget.reset();

    // The restored world replaced every entity, so re-track the restored showcase entities.
    // Ascending entity id is the save file's record order, which is stable for a given save.
    m_spawnedEntities.clear();
    for (EntityID entity : world->GetEntitiesWith<TagComponent>())
    {
        const auto* tag = world->GetComponent<TagComponent>(entity);
        if (tag && tag->HasTag("showcase"))
            m_spawnedEntities.push_back(static_cast<uint32_t>(entity));
    }
    std::sort(m_spawnedEntities.begin(), m_spawnedEntities.end());
    m_exhibitEntities.clear();

    Spark::ModuleLog::Info(m_context, "[Showcase] QuickLoad succeeded — {} showcase entities restored",
                           m_spawnedEntities.size());
    return "QuickLoad successful (" + std::to_string(m_spawnedEntities.size()) + " showcase entities restored)";
}

std::string GameplayShowcase::SpawnEntity(const std::string& name)
{
    auto* world = m_context ? m_context->GetWorld() : nullptr;
    if (!world)
        return "World not available";

    std::string entityName = name.empty() ? "ShowcaseEntity" : name;
    EntityID entity = world->CreateEntity(entityName);

    // Position entities in a grid pattern based on spawn count
    float xOffset = static_cast<float>(m_spawnedEntities.size()) * 3.0f;
    world->AddComponent<Transform>(entity, Transform{{xOffset, 0.0f, 0.0f}, {0, 0, 0}, {1, 1, 1}});
    world->AddComponent<HealthComponent>(entity, HealthComponent{100.0f, 100.0f, false, false});
    world->AddComponent<TagComponent>(entity, TagComponent{{"showcase"}});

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
    auto* world = m_context ? m_context->GetWorld() : nullptr;
    if (!world)
    {
        return "World not available";
    }
    const auto entity = static_cast<EntityID>(entityId);
    if (!world->GetRegistry().valid(entity))
    {
        return "Entity " + std::to_string(entityId) + " is not valid";
    }
    auto* health = world->GetComponent<HealthComponent>(entity);
    if (!health)
    {
        return "Entity " + std::to_string(entityId) + " has no HealthComponent";
    }
    if (health->isDead || health->health <= 0.0f)
    {
        m_lastFeedback = "Entity " + std::to_string(entityId) + " is already defeated";
        return m_lastFeedback;
    }

    const float applied = std::min(amount, health->health);
    health->health = std::max(0.0f, health->health - applied);
    if (auto* eventBus = m_context->GetEventBus())
    {
        eventBus->Publish(
            Spark::EntityDamagedEvent{.entityId = entityId, .damage = applied, .damageSource = "ShowcaseHUD"});
    }
    if (health->health <= 0.0f)
    {
        health->isDead = true;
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
    auto* world = m_context ? m_context->GetWorld() : nullptr;
    if (!world)
    {
        return "World not available";
    }
    const auto entity = static_cast<EntityID>(entityId);
    if (!world->GetRegistry().valid(entity))
    {
        return "Entity " + std::to_string(entityId) + " is not valid";
    }
    auto* health = world->GetComponent<HealthComponent>(entity);
    if (!health)
    {
        return "Entity " + std::to_string(entityId) + " has no HealthComponent";
    }

    const bool wasDead = health->isDead || health->health <= 0.0f;
    health->health = std::min(health->maxHealth, std::max(0.0f, health->health) + amount);
    if (health->health > 0.0f)
    {
        health->isDead = false;
        health->deathProcessed = false;
    }
    m_lastFeedback = (wasDead ? "Revived entity " : "Healed entity ") + std::to_string(entityId) + " to " +
                     std::to_string(static_cast<int>(std::lround(health->health))) + " HP";
    return m_lastFeedback;
}

std::string GameplayShowcase::RestartCoroutineDemo()
{
    if (m_coroutineScheduled)
    {
        if (auto* scheduler = m_context ? m_context->GetCoroutineScheduler() : nullptr)
        {
            scheduler->StopCoroutine(m_coroutineName);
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
    auto* world = m_context->GetWorld();
    if (!world)
        return;

    // Props from tools/blender/author_showcase_kit.py (source Art/Blender/SparkGame/showcase_kit.blend):
    // meters, pivot at the ground contact centre, front facing +Z. They stand in a row 4 m behind the
    // SpawnEntity grid (x = 0, 3, 6, ...) and face it. The OBJ/MTL base colours render without a material.
    struct ExhibitProp
    {
        const char* name;
        const char* meshPath;
        float x;
    };
    static constexpr ExhibitProp exhibit[] = {
        {"Exhibit_DisplayPedestal", "Assets/Models/Showcase/Kit/display_pedestal.obj", -1.5f},
        {"Exhibit_InfoSignpost", "Assets/Models/Showcase/Kit/info_signpost.obj", 1.5f},
        {"Exhibit_SupplyCrate", "Assets/Models/Showcase/Kit/supply_crate.obj", 4.5f},
        {"Exhibit_LightPylon", "Assets/Models/Showcase/Kit/light_pylon.obj", 7.5f},
    };
    for (const ExhibitProp& prop : exhibit)
    {
        EntityID entity = world->CreateEntity(prop.name);
        world->AddComponent<Transform>(entity, Transform{{prop.x, 0.0f, -4.0f}, {0, 0, 0}, {1, 1, 1}});
        MeshRenderer& renderer = world->AddComponent<MeshRenderer>(entity);
        renderer.meshPath = prop.meshPath;
        m_exhibitEntities.push_back(static_cast<uint32_t>(entity));
    }

    Spark::ModuleLog::Info(m_context, "[Showcase] Placed {} exhibit props from Assets/Models/Showcase/Kit",
                           m_exhibitEntities.size());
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
    const std::string currentLang = localization ? localization->GetCurrentLanguage() : std::string("en");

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
        Spark::Ui::Sdk::PushSuccessButton();
    if (ImGui::SmallButton("EN##showcase_lang"))
        m_lastFeedback = SetLanguage("en");
    if (currentLang == "en")
        Spark::Ui::Sdk::PopSuccessButton();
    ImGui::SameLine();
    if (currentLang == "fr")
        Spark::Ui::Sdk::PushSuccessButton();
    if (ImGui::SmallButton("FR##showcase_lang"))
        m_lastFeedback = SetLanguage("fr");
    if (currentLang == "fr")
        Spark::Ui::Sdk::PopSuccessButton();
    ImGui::SameLine();
    ImGui::Checkbox("Orbit Camera", &m_cameraOrbitEnabled);

    ImGui::Separator();

    // --- Environment: Time of Day & Weather Controls ---
    if (auto* timeOfDay = m_context ? m_context->GetTimeOfDay() : nullptr)
    {
        ImGui::Text("%s: %s (%s %d)  |  Sun %.2f (%s)",
                    ShowcaseLocalization::ShowcaseText(localization, "showcase.status.time_of_day").c_str(),
                    timeOfDay->GetTimeString().c_str(),
                    ShowcaseLocalization::ShowcaseText(localization, "showcase.status.day_count").c_str(),
                    timeOfDay->GetDayCount(), timeOfDay->GetSunIntensity(), timeOfDay->IsDay() ? "DAY" : "NIGHT");
        float hour = timeOfDay->GetTimeOfDay();
        const float sliderW = ShowcasePx(220.0f);
        ImGui::SetNextItemWidth(sliderW);
        if (ImGui::SliderFloat("Hour##showcase_tod", &hour, 0.0f, 23.99f, "%.2f h"))
        {
            timeOfDay->SetTimeOfDay(hour);
        }
        ImGui::SameLine();
        bool paused = timeOfDay->IsPaused();
        if (ImGui::Checkbox("Hold Sun", &paused))
        {
            timeOfDay->SetPaused(paused);
        }
    }

    if (auto* weather = m_context ? m_context->GetWeather() : nullptr)
    {
        const auto& state = weather->GetCurrentState();
        const float cycleFrac = std::clamp(m_weatherTimer / WeatherCycleInterval, 0.0f, 1.0f);
        char weatherOverlay[64];
        std::snprintf(weatherOverlay, sizeof(weatherOverlay), "%s (%.0f%%) — next %.0fs",
                      Spark::WeatherSystem::GetWeatherTypeName(state.type), state.intensity * 100.0f,
                      std::max(0.0f, WeatherCycleInterval - m_weatherTimer));
        const ImVec2 barSize(ShowcasePx(280.0f), ShowcasePx(18.0f));
        ImGui::ProgressBar(cycleFrac, barSize, weatherOverlay);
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
    auto* world = m_context ? m_context->GetWorld() : nullptr;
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
                const auto entity = static_cast<EntityID>(entityId);
                ImGui::TableNextRow();
                ImGui::PushID(static_cast<int>(entityId));

                if (!world->GetRegistry().valid(entity))
                {
                    ImGui::TableNextColumn();
                    ImGui::TextDisabled("#%u (destroyed)", entityId);
                    ImGui::PopID();
                    continue;
                }

                const auto* nameComp = world->GetComponent<NameComponent>(entity);
                const auto* transform = world->GetComponent<Transform>(entity);
                const auto* health = world->GetComponent<HealthComponent>(entity);
                const bool isSelected = m_selectedEntity && *m_selectedEntity == entityId;
                const bool isCoroTarget = m_coroutineTarget && *m_coroutineTarget == entityId;

                ImGui::TableNextColumn();
                std::string rowLabel =
                    "#" + std::to_string(entityId) + " " + (nameComp ? nameComp->name : std::string("<unnamed>"));
                if (isCoroTarget)
                    rowLabel += " *";
                if (ImGui::Selectable(rowLabel.c_str(), isSelected))
                {
                    m_selectedEntity = entityId;
                }

                ImGui::TableNextColumn();
                if (transform)
                {
                    ImGui::Text("(%.1f, %.1f)", transform->position.x, transform->position.z);
                }
                else
                {
                    ImGui::TextDisabled("--");
                }

                ImGui::TableNextColumn();
                if (health)
                {
                    const float frac =
                        health->maxHealth > 0.0f ? std::clamp(health->health / health->maxHealth, 0.0f, 1.0f) : 0.0f;
                    char hpText[40];
                    if (health->isDead || health->health <= 0.0f)
                        std::snprintf(hpText, sizeof(hpText), "DEAD (0/%.0f)", health->maxHealth);
                    else
                        std::snprintf(hpText, sizeof(hpText), "%.0f/%.0f", health->health, health->maxHealth);
                    ImGui::PushStyleColor(ImGuiCol_PlotHistogram, health->isDead ? errCol : okCol);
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
                const auto propEnt = static_cast<EntityID>(propId);
                if (!world->GetRegistry().valid(propEnt))
                    continue;
                const auto* nameComp = world->GetComponent<NameComponent>(propEnt);
                const auto* mesh = world->GetComponent<MeshRenderer>(propEnt);
                ImGui::BulletText("%s  [%s]", nameComp ? nameComp->name.c_str() : "Prop",
                                  mesh ? mesh->meshPath.c_str() : "no-mesh");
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
