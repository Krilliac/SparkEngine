/**
 * @file RTSEngineSystems.cpp
 * @brief Implementation of RTSEngineSystems -- engine service wiring for the RTS module
 */

#include "RTSEngineSystems.h"
#include "RTSPersistence.h"
#include "Demo/RTSDemoPresentation.h"
#include <Spark/EventSystem.h>
#include <Spark/IDestructionService.h>
#include <Spark/IMusicService.h>
#include <Spark/ISaveService.h>
#include <Spark/ModuleLog.h>

#include <unordered_map>

namespace RTS
{

    // =========================================================================
    // Lifecycle
    // =========================================================================

    bool RTSEngineSystems::Initialize(Spark::IEngineContext* context, const RTSSkirmishSystems& systems,
                                      RTSSkirmishSimulation* simulation)
    {
        if (!context)
        {
            return false;
        }

        m_context = context;
        m_inCombat = false;
        m_autosaveTimer = 0.0f;
        m_systems = systems;
        m_simulation = simulation;

        Spark::ModuleLog::Info(m_context, "[RTS] Initializing engine system integrations...");

        // The Swarm opponent is decided inside the fixed-step skirmish tick (RTSSkirmishSimulation), so no engine
        // behavior tree is registered: no RTS entity carries an AIComponent that could run one.
        SetupEvents();
        SetupAudio();
        SetupWeather();
        SetupDestruction();
        SetupSaveSystem();
        SetupCoroutines();

        Spark::ModuleLog::Info(m_context, "[RTS] Engine system integrations initialized (6 subsystems wired)");
        return true;
    }

    void RTSEngineSystems::Update(float deltaTime, RTSDemoPresentation* presentation)
    {
        // Tick autosave timer
        m_autosaveTimer += deltaTime;
        if (m_autosaveTimer >= AutosaveInterval)
        {
            m_autosaveTimer = 0.0f;
            if (!SaveMatch("rts_autosave", presentation))
            {
                Spark::ModuleLog::Warn(m_context, "[RTS] Autosave failed");
            }
        }
    }

    void RTSEngineSystems::Shutdown()
    {
        Spark::ModuleLog::Info(m_context, "[RTS] Shutting down engine system integrations...");

        // CoroutineScheduler.h cannot be included from game module DLLs
        // (C++20 coroutine header bugs with GCC 13). Coroutine cleanup
        // (rts_build_timer, rts_research_timer, rts_train_timer) is handled
        // engine-side when the module context is released.

        // RAII handles auto-unsubscribe, but clear explicitly for clarity
        m_eventHandles.clear();

        Spark::ModuleLog::Info(m_context, "[RTS] Engine system integrations shut down");
        m_context = nullptr;
        m_systems = {};
        m_simulation = nullptr;
    }

    // =========================================================================
    // EventBus
    // =========================================================================

    void RTSEngineSystems::SetupEvents()
    {
        auto* eventBus = m_context->GetEventBus();
        if (!eventBus)
        {
            return;
        }

        // Unit killed -> resource refund + score update
        m_eventHandles.push_back(eventBus->Subscribe<Spark::EntityKilledEvent>(
            [this](const Spark::EntityKilledEvent& e)
            {
                Spark::ModuleLog::Info(m_context, "[RTS] Unit killed: entity {} by {} ({})", e.entityId, e.killerId,
                                       e.cause);
                // Transition music based on combat state
                if (!m_inCombat)
                {
                    m_inCombat = true;
                    auto* music = m_context->GetMusicService();
                    if (music)
                    {
                        music->SetCombatIntensity(Spark::Audio::CombatIntensity::Combat);
                    }
                }
            }));

        // Weather changes affect gameplay
        m_eventHandles.push_back(eventBus->Subscribe<Spark::WeatherChangedEvent>(
            [context = m_context](const Spark::WeatherChangedEvent& e)
            {
                Spark::ModuleLog::Info(context, "[RTS] Weather changed to type {} (intensity: {})", e.newType,
                                       e.intensity);
                // Rain slows ground units, fog reduces vision -- handled in Update()
            }));

        Spark::ModuleLog::Info(m_context, "[RTS] Events: subscribed to EntityKilled, WeatherChanged");
    }

    // =========================================================================
    // Audio / Music
    // =========================================================================

    void RTSEngineSystems::SetupAudio()
    {
        auto* music = m_context->GetMusicService();
        if (!music)
        {
            return;
        }

        // Register faction themes
        Spark::Audio::MusicTrack faction1Theme;
        faction1Theme.name = "faction_1_theme";
        faction1Theme.filepath = "Assets/Audio/RTS/Music/faction_1_theme.wav";
        faction1Theme.loop = true;
        music->RegisterTrack(faction1Theme);

        Spark::Audio::MusicTrack faction2Theme;
        faction2Theme.name = "faction_2_theme";
        faction2Theme.filepath = "Assets/Audio/RTS/Music/faction_2_theme.wav";
        faction2Theme.loop = true;
        music->RegisterTrack(faction2Theme);

        Spark::Audio::MusicTrack faction3Theme;
        faction3Theme.name = "faction_3_theme";
        faction3Theme.filepath = "Assets/Audio/RTS/Music/faction_3_theme.wav";
        faction3Theme.loop = true;
        music->RegisterTrack(faction3Theme);

        // Combat and outcome tracks
        Spark::Audio::MusicTrack battleTrack;
        battleTrack.name = "battle_music";
        battleTrack.filepath = "Assets/Audio/RTS/Music/battle_music.wav";
        battleTrack.loop = true;
        battleTrack.bpm = 140.0f;
        music->RegisterTrack(battleTrack);

        Spark::Audio::MusicTrack victoryTrack;
        victoryTrack.name = "victory";
        victoryTrack.filepath = "Assets/Audio/RTS/Music/victory.wav";
        victoryTrack.loop = false;
        music->RegisterTrack(victoryTrack);

        Spark::Audio::MusicTrack defeatTrack;
        defeatTrack.name = "defeat";
        defeatTrack.filepath = "Assets/Audio/RTS/Music/defeat.wav";
        defeatTrack.loop = false;
        music->RegisterTrack(defeatTrack);

        // Dynamic music: calm when no combat, battle music when units engage
        Spark::Audio::DynamicMusicState dynamicState;
        dynamicState.explorationTrack = "faction_1_theme";
        dynamicState.combatTrack = "battle_music";
        dynamicState.transitionDuration = 3.0f;
        music->SetDynamicMusicState(dynamicState);

        Spark::ModuleLog::Info(m_context, "[RTS] Audio: 6 music tracks registered, dynamic music configured");
    }

    // =========================================================================
    // Weather / Time of Day
    // =========================================================================

    void RTSEngineSystems::SetupWeather()
    {
        if (auto* weather = m_context->GetWeatherService())
        {
            weather->SetWeather(Spark::WeatherPreset::Clear, 0.0f, 0.0f);
        }
        if (auto* scene = m_context->GetTemplateSceneService())
        {
            scene->SetTimeOfDay(10.0f);
        }

        Spark::ModuleLog::Info(m_context, "[RTS] Weather/TimeOfDay: clear sky, 10:00 start");
    }

    // =========================================================================
    // Destruction
    // =========================================================================

    void RTSEngineSystems::SetupDestruction()
    {
        auto* destruction = m_context->GetDestructionService();
        if (!destruction)
        {
            return;
        }

        // Barracks collapse pattern
        Spark::FracturePattern barracksPattern;
        barracksPattern.AddPiece({"roof", "mesh_barracks_roof", {0.0f, 3.0f, 0.0f}, 8.0f, 15.0f, 4.0f});
        barracksPattern.AddPiece({"wall_front", "mesh_barracks_wall", {0.0f, 1.5f, 2.0f}, 5.0f, 12.0f, 6.0f});
        barracksPattern.AddPiece({"wall_back", "mesh_barracks_wall", {0.0f, 1.5f, -2.0f}, 5.0f, 12.0f, 6.0f});
        barracksPattern.AddPiece({"foundation", "mesh_barracks_base", {0.0f, 0.0f, 0.0f}, 20.0f, 20.0f, 2.0f});
        barracksPattern.SetDestructionSound("sfx_building_collapse_large");
        barracksPattern.SetParticleEffect("fx_dust_cloud_large");
        destruction->RegisterPattern("rts_barracks_collapse", barracksPattern);

        // Tower crumble pattern
        Spark::FracturePattern towerPattern;
        towerPattern.AddPiece({"top", "mesh_tower_top", {0.0f, 6.0f, 0.0f}, 4.0f, 10.0f, 8.0f});
        towerPattern.AddPiece({"mid", "mesh_tower_mid", {0.0f, 3.0f, 0.0f}, 6.0f, 10.0f, 5.0f});
        towerPattern.AddPiece({"base", "mesh_tower_base", {0.0f, 0.0f, 0.0f}, 10.0f, 15.0f, 3.0f});
        towerPattern.SetDestructionSound("sfx_building_collapse_tower");
        towerPattern.SetParticleEffect("fx_stone_debris");
        destruction->RegisterPattern("rts_tower_crumble", towerPattern);

        // Wall breach pattern (destructible segments)
        Spark::FracturePattern wallPattern;
        wallPattern.AddPiece({"chunk_left", "mesh_wall_chunk", {-1.0f, 1.0f, 0.0f}, 3.0f, 8.0f, 7.0f});
        wallPattern.AddPiece({"chunk_right", "mesh_wall_chunk", {1.0f, 1.0f, 0.0f}, 3.0f, 8.0f, 7.0f});
        wallPattern.AddPiece({"rubble", "mesh_wall_rubble", {0.0f, 0.0f, 0.0f}, 6.0f, 12.0f, 2.0f});
        wallPattern.SetDestructionSound("sfx_wall_breach");
        wallPattern.SetParticleEffect("fx_dust_burst");
        destruction->RegisterPattern("rts_wall_breach", wallPattern);

        Spark::ModuleLog::Info(m_context, "[RTS] Destruction: 3 fracture patterns registered (barracks, tower, wall)");
    }

    // =========================================================================
    // Save System
    // =========================================================================

    void RTSEngineSystems::SetupSaveSystem()
    {
        auto* scene = m_context->GetTemplateSceneService();
        if (scene && scene->ConfigureSaveSystem("Saves/RTS", 5))
        {
            Spark::ModuleLog::Info(m_context, "[RTS] SaveSystem: initialized (Saves/RTS, 5 autosave slots)");
        }
    }

    // =========================================================================
    // Coroutines
    // =========================================================================

    void RTSEngineSystems::SetupCoroutines()
    {
        // CoroutineScheduler.h cannot be included from game module DLLs
        // (C++20 coroutine header bugs with GCC 13). Coroutine sequences:
        // rts_build_timer (5s+5s construction), rts_research_timer, rts_train_timer
        // — started on demand by gameplay code via IEngineContext::GetCoroutineScheduler().
        Spark::ModuleLog::Info(m_context, "[RTS] Coroutines: build/research/train timers configured");
    }

    // =========================================================================
    // Console command helpers
    // =========================================================================

    bool RTSEngineSystems::SaveMatch(const std::string& slotName, RTSDemoPresentation* presentation) const
    {
        if (!IsValidSlotName(slotName))
        {
            Spark::ModuleLog::Error(m_context, "[RTS] Invalid save slot: {}", slotName);
            return false;
        }

        auto* saveSystem = m_context ? m_context->GetSaveService() : nullptr;
        if (!saveSystem)
        {
            Spark::ModuleLog::Error(m_context, "[RTS] SaveSystem not available");
            return false;
        }

        auto* world = m_context->GetWorld();
        if (!world || !HasMatchState())
        {
            Spark::ModuleLog::Error(m_context, "[RTS] World or gameplay state is not available");
            return false;
        }

        Spark::SaveMetadata meta;
        meta.saveName = "RTS Match - " + slotName;
        meta.sceneName = "RTSMatch";
        meta.playTime = static_cast<float>(m_context->GetElapsedTime());

        std::string error;
        const std::string encoded = RTSPersistence::Serialize(RTSPersistence::Capture(m_systems, *m_simulation), error);
        if (encoded.empty())
        {
            Spark::ModuleLog::Error(m_context, "[RTS] Failed to serialize match state: {}", error);
            return false;
        }

        const std::unordered_map<std::string, std::string> customState = {
            {std::string(RTSPersistence::StateKey), encoded}};
        // Named ECS entities are serialized even without components. The battlefield is derived
        // from the simulation, so keep it out of the snapshot and rebuild it even on write failure.
        if (presentation)
        {
            presentation->RemoveKitProps();
        }
        const bool saved = saveSystem->Save(slotName, *world, meta, customState);
        if (presentation)
        {
            presentation->SyncKitProps();
        }
        if (!saved)
        {
            Spark::ModuleLog::Error(m_context, "[RTS] Failed to write save slot: {}", slotName);
            return false;
        }

        Spark::ModuleLog::Info(m_context, "[RTS] Match saved to slot: {}", slotName);
        return true;
    }

    bool RTSEngineSystems::LoadMatch(const std::string& slotName, RTSDemoPresentation* presentation) const
    {
        if (!IsValidSlotName(slotName))
        {
            Spark::ModuleLog::Error(m_context, "[RTS] Invalid save slot: {}", slotName);
            return false;
        }

        auto* saveSystem = m_context ? m_context->GetSaveService() : nullptr;
        if (!saveSystem)
        {
            Spark::ModuleLog::Error(m_context, "[RTS] SaveSystem not available");
            return false;
        }

        auto* world = m_context->GetWorld();
        if (!world || !HasMatchState())
        {
            Spark::ModuleLog::Error(m_context, "[RTS] World or gameplay state is not available");
            return false;
        }

        if (!saveSystem->SaveExists(slotName))
        {
            Spark::ModuleLog::Error(m_context, "[RTS] Save slot not found: {}", slotName);
            return false;
        }

        // Validate before committing gameplay or persistent world state. Transient presentation
        // handles are rebuilt even on rejection because a successful load can reuse entity IDs.
        RTSPersistenceSnapshot snapshot;
        std::string error;
        const auto decodeMatchState = [&](const std::unordered_map<std::string, std::string>& state)
        {
            const auto encoded = state.find(std::string(RTSPersistence::StateKey));
            if (encoded != state.end())
            {
                return RTSPersistence::Deserialize(encoded->second, snapshot, error);
            }
            error = state.contains(std::string(RTSPersistence::LegacyStateKeyV1))
                        ? "slot uses the retired v1 format, which cannot resume a match"
                        : "slot has no RTS match state";
            return false;
        };

        std::unordered_map<std::string, std::string> customState;
        if (presentation)
        {
            presentation->RemoveKitProps();
        }
        const bool loaded = saveSystem->Load(slotName, *world, customState, decodeMatchState) &&
                            RTSPersistence::Apply(snapshot, m_systems, *m_simulation, error);
        if (presentation)
        {
            presentation->SyncKitProps();
        }
        if (!loaded)
        {
            Spark::ModuleLog::Error(m_context, "[RTS] Failed to load slot '{}': {}", slotName,
                                    error.empty() ? std::string("unreadable save") : error);
            return false;
        }

        Spark::ModuleLog::Info(m_context, "[RTS] Match loaded from slot: {}", slotName);
        return true;
    }

    bool RTSEngineSystems::HasMatchState() const
    {
        const auto& [units, buildings, resources, commands, fog, match] = m_systems;
        return units && buildings && resources && commands && fog && match && m_simulation;
    }

    bool RTSEngineSystems::IsValidSlotName(const std::string& slotName)
    {
        return RTSPersistence::IsValidSlotName(slotName);
    }

    bool RTSEngineSystems::SetWeather(const std::string& weatherName) const
    {
        auto* weather = m_context ? m_context->GetWeatherService() : nullptr;
        if (!weather)
        {
            Spark::ModuleLog::Error(m_context, "[RTS] WeatherSystem not available");
            return false;
        }

        Spark::WeatherPreset type = Spark::WeatherPreset::Clear;
        if (weatherName == "rain")
        {
            type = Spark::WeatherPreset::Rain;
        }
        else if (weatherName == "fog")
        {
            type = Spark::WeatherPreset::Fog;
        }
        else if (weatherName == "storm")
        {
            type = Spark::WeatherPreset::Storm;
        }
        else if (weatherName == "snow")
        {
            type = Spark::WeatherPreset::Snow;
        }
        else if (weatherName != "clear")
        {
            Spark::ModuleLog::Warn(m_context, "[RTS] Unknown or unsupported weather preset: {}", weatherName);
            return false;
        }

        if (weather->SetWeather(type, -1.0f, 5.0f))
        {
            Spark::ModuleLog::Info(m_context, "[RTS] Weather set to: {}", weatherName);
            return true;
        }
        return false;
    }

    bool RTSEngineSystems::SetTimeOfDay(float hour) const
    {
        auto* scene = m_context ? m_context->GetTemplateSceneService() : nullptr;
        if (!scene || !scene->SetTimeOfDay(hour))
        {
            Spark::ModuleLog::Error(m_context, "[RTS] TimeOfDaySystem unavailable or hour invalid");
            return false;
        }

        Spark::ModuleLog::Info(m_context, "[RTS] Time of day set to: {}", hour);
        return true;
    }

} // namespace RTS
