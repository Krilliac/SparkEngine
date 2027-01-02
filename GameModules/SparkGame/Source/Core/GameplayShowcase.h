/**
 * @file GameplayShowcase.h
 * @brief Demonstrates usage of multiple SparkEngine subsystems from a game module
 * @author Spark Engine Team
 * @date 2026
 *
 * GameplayShowcase exercises EventBus, SaveSystem, CoroutineScheduler,
 * WeatherSystem, LocalizationSystem, TimeOfDaySystem, and ECS entity
 * lifecycle in a single cohesive class. Each subsystem demo is lightweight
 * and self-contained.
 */

#pragma once

#include "Meridian.h"
#include "Spark/IEngineContext.h"
#include <Spark/EventBus.h>

#include <cstdint>
#include <deque>
#include <optional>
#include <string>
#include <vector>


/**
 * @brief One assertable record of what the showcase has done (the showcase_outcome command)
 *
 * Every field is read from state the showcase itself drives or from the host systems it drives it
 * through; no field comes from randomness, so two runs stepped through the same simulated time
 * format to the same FormatOutcome line. The time-of-day hour advances with the host's frame time, so a host paced
 * by the wall clock reports it only approximately.
 */
struct ShowcaseOutcome
{
    std::string coroutineStage;      ///< Lifecycle coroutine stage, as showcase_status reports it
    int coroutineTargetHealth{-1};   ///< The coroutine target's health (rounded); -1 while there is no target
    uint32_t totalDamageEvents{0};   ///< EntityDamagedEvents received on the host EventBus
    uint32_t totalKillEvents{0};     ///< EntityKilledEvents received on the host EventBus
    uint32_t totalWeatherChanges{0}; ///< WeatherChangedEvents received on the host EventBus
    std::string weatherName{"n/a"};  ///< Current weather type; "n/a" when the host has no WeatherSystem
    int hourHundredths{-1};          ///< Time-of-day hour rounded to 0.01, in hundredths; -1 without a TimeOfDaySystem
    uint32_t exhibitPlaced{0};       ///< Exhibit props placed by SpawnExhibit
    uint32_t exhibitResolved{0};     ///< Placed props whose mesh file exists relative to the working directory
    uint32_t spawnedCount{0};        ///< Tracked showcase entities (SpawnEntity and the coroutine target)
    uint32_t stageTracked{0};        ///< Stage IDs retained for quickload and teardown, including the camera
    uint32_t stageAlive{0};          ///< Tracked stage entities still carrying this showcase's owner probe
    uint32_t stageResolved{0};       ///< Live stage entities whose mesh file exists
    bool stageCameraOwned{false};    ///< The tracked camera remains valid and owned by this showcase
    bool worldAttached{false};       ///< The host still exposes the world captured during initialization
};

/**
 * @brief Showcases core engine subsystem integration from a game module
 *
 * Demonstrates:
 * - EventBus subscription and publishing (damage, kill, weather events)
 * - SaveSystem quicksave/quickload with custom component serialization
 * - CoroutineScheduler chained delayed actions through IEngineContext::GetCoroutineScheduler():
 *   spawn a target, wait 3 s, deal 25 damage (EntityDamagedEvent), wait 2 s, heal it back
 * - WeatherSystem cycling through weather types on a timer
 * - LocalizationSystem: validated en/fr string tables (Assets/Localization/SparkGame) for the status labels
 * - TimeOfDaySystem day/night cycle configuration
 * - ECS entity creation with NameComponent, Transform, HealthComponent
 * - MeshRenderer placement of the Blender-authored Engine Showcase kit (Assets/Models/Showcase/Kit)
 */
class GameplayShowcase
{
  public:
    /**
     * @brief Initialize all showcase subsystems
     * @param context Engine context for accessing subsystems
     * @return true if initialization succeeded
     */
    bool Initialize(Spark::IEngineContext* context);

    /** @brief Clean up subscriptions and spawned entities */
    void Shutdown();

    /**
     * @brief Per-frame update — ticks weather cycle timer and coroutines
     * @param deltaTime Frame delta in seconds
     */
    void Update(float deltaTime);

    /** @brief Render debug UI overlay (compiled in when SPARK_HAS_IMGUI is defined) */
    void RenderDebugUI();

    /** @brief Read the four owned dials. Detached, legacy or incomplete courts return no value. */
    std::optional<ShowcaseMeridian::Calibration> ReadCalibration() const;
    /** @brief Start the first chart, advance a solved chart or replay the finished sequence. */
    bool AdvanceCalibration();
    /** @brief Restore this chart's opening positions while it is in play. */
    bool ResetCalibration();
    /** @brief Advance this keeper and its neighbour, wrapping Star back to Moon. */
    bool TurnDial(unsigned keeper);

    // --- Console command handlers ---

    /** @brief Return a status summary of all showcase subsystems */
    std::string GetStatus() const;

    /// Ensure the four original kit props exist in the owned world. Headless hosts opt in
    /// explicitly and never create the Meridian stage or camera. Call on the game thread.
    bool SpawnExhibit();

    /**
     * @brief Switch the host localization to a loaded language (showcase_language)
     * @return Status string; names the loaded languages when @p languageCode is not one of them
     */
    std::string SetLanguage(const std::string& languageCode);

    /** @brief Cycle to the next weather type */
    std::string CycleWeather();

    /** @brief Quicksave the current ECS world state */
    std::string DoQuickSave();

    /**
     * @brief Quickload the last saved world state
     *
     * On success the restored entities tagged "showcase" become the tracked set (ascending entity id),
     * and an in-flight lifecycle coroutine is stopped, because the save does not record its progress.
     * On failure the world, the tracked set and the coroutine are left untouched.
     * @return Status string; on success it reports the number of restored showcase entities
     */
    std::string DoQuickLoad();

    /**
     * @brief Spawn a named showcase entity with Transform and Health
     * @param name Entity name (defaults to "ShowcaseEntity" if empty)
     * @return Status string describing the spawned entity
     */
    std::string SpawnEntity(const std::string& name = "");

    /**
     * @brief Apply finite positive damage to a tracked showcase entity and publish EventBus events.
     *
     * Publishes EntityDamagedEvent on the host EventBus; when health drops from > 0 to <= 0, marks
     * HealthComponent::isDead and publishes EntityKilledEvent.
     */
    std::string DamageEntity(uint32_t entityId, float amount = CoroutineHealthDelta);

    /**
     * @brief Restore finite positive health to a tracked showcase entity (reviving if dead).
     */
    std::string HealEntity(uint32_t entityId, float amount = CoroutineHealthDelta);

    /** @brief Restart the chained showcase lifecycle coroutine cleanly. */
    std::string RestartCoroutineDemo();

    /** @brief Select/focus a tracked entity for HUD inspection and optional camera orbit. */
    void SelectEntity(uint32_t entityId) { m_selectedEntity = entityId; }
    std::optional<uint32_t> GetSelectedEntity() const { return m_selectedEntity; }
    void SetCameraOrbitEnabled(bool enabled);
    bool IsCameraOrbitEnabled() const { return m_cameraOrbitEnabled; }

    /**
     * @brief Snapshot the showcase outcome
     *
     * Checks each exhibit prop's mesh file on disk, so it is meant for the console command and tests,
     * not for per-frame use. Stage counters distinguish retained IDs from live ownership. Game-thread
     * only, with temporary filesystem/string allocations. Implemented in GameplayShowcaseOutcome.cpp.
     */
    ShowcaseOutcome GetOutcome() const;

    /**
     * @brief Format an outcome as one grep-able line
     *
     * `SPARK_SHOWCASE_OUTCOME stage=<s> target_hp=<n> damage_events=<n> kill_events=<n> weather_changes=<n>
     * weather=<name> hour=<h> exhibit=<placed>/<resolved> spawned=<n>`, all on one line. Spaces inside the
     * stage become '_', and target_hp/hour read "n/a" when unavailable.
     */
    static std::string FormatOutcome(const ShowcaseOutcome& outcome);

    /**
     * @brief Format the ownership snapshot for showcase_status, keeping the legacy outcome line stable.
     * Pure snapshot formatting, callable on any thread with immutable input. Returns an owned string.
     */
    static std::string FormatStageOutcome(const ShowcaseOutcome& outcome);

    /** @brief Scheduler name of the showcase lifecycle coroutine (stopped by name in Shutdown). */
    static constexpr const char* LifecycleCoroutineName = "SparkGame.ShowcaseLifecycle";
    std::string m_coroutineName;
    /** @brief Seconds between the coroutine spawning its target and damaging it. */
    static constexpr float CoroutineDamageDelaySeconds = 3.0f;
    /** @brief Seconds between the coroutine damaging its target and healing it. */
    static constexpr float CoroutineHealDelaySeconds = 2.0f;
    /** @brief Health removed by the damage step and restored by the heal step. */
    static constexpr float CoroutineHealthDelta = 25.0f;

  private:
    bool HasForeignShowcaseEntities() const;
    void BindMeridian();
    void WriteCalibration(const ShowcaseMeridian::Calibration& calibration);
    void RenderCalibration();
    void SyncMeridianSky(bool visible);
    ShowcaseMeridian::Bindings m_meridian;
    std::optional<unsigned> m_meridianHint;

    void SetupEventSubscriptions();
    void SetupLocalization();
    void SetupTimeOfDay();
    void RegisterCustomSerializer();
    void StartShowcaseCoroutine();
    void EnsureStageCamera();
    void SpawnCoroutineTarget();
    void DamageCoroutineTarget();
    void HealCoroutineTarget();
    void AbortCoroutineSequence(const std::string& reason);
    bool ReadCoroutineTargetHealth(float& health, float& maxHealth, bool& dead) const;
    void PushTelemetryEvent(std::string entry);
    void UpdateCameraFocus(float deltaTime);
    // Game-thread access only. The host owns this World and must still expose it before use.
    ::World* GetOwnedWorld() const;

    Spark::IEngineContext* m_context{nullptr};
    ::World* m_ownedWorld{nullptr}; // Non-owning, captured when the showcase initializes.

    // Event subscriptions (RAII — auto-unsubscribe on destruction)
    std::vector<Spark::SubscriptionHandle> m_subscriptions;

    // Tracked showcase entities for cleanup
    std::vector<uint32_t> m_spawnedEntities;

    // Exhibit prop entities (MeshRenderer only), kept apart so they do not shift the SpawnEntity grid
    std::vector<uint32_t> m_exhibitEntities;
    std::vector<uint32_t> m_stageEntities; // Floor and any camera created by this showcase
    uint32_t m_stageCamera{UINT32_MAX};
    bool m_timePaused{false};

    // True only when this module installed the TagComponent serializer. The
    // engine may already own a built-in registration, which must survive this
    // module's teardown.
    bool m_registeredTagSerializer{false};

    // Lifecycle coroutine state: the entity it drives and the step it last reached
    // (reported by GetStatus so the sequence is observable from the console).
    std::optional<uint32_t> m_coroutineTarget;
    std::string m_coroutineStage{"not started"};
    bool m_coroutineScheduled{false};

    // Weather cycling state
    int m_currentWeatherIndex{0};
    float m_weatherTimer{0.0f};
    static constexpr float WeatherCycleInterval = 30.0f;

    // Statistics tracked via events
    uint32_t m_totalDamageEvents{0};
    uint32_t m_totalKillEvents{0};
    uint32_t m_totalWeatherChanges{0};
    float m_totalDamageDealt{0.0f};

    // Interactive HUD & camera showcase state (does not alter deterministic ShowcaseOutcome fields)
    std::optional<uint32_t> m_selectedEntity;
    bool m_cameraOrbitEnabled{false};
    float m_cameraOrbitAngle{0.0f};
    float m_elapsedSeconds{0.0f};
    float m_lastFrameDelta{0.0f};
    std::string m_lastFeedback{"Showcase initialized"};
    std::deque<std::string> m_eventLog;
    static constexpr size_t MaxEventLogEntries = 8;
};
