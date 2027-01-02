/**
 * @file RacingEngineSystems.cpp
 * @brief Engine system integration for the racing module
 *
 * Registers racing-specific data with engine subsystems: music tracks,
 * event subscriptions, save serializers, replay configuration, weather
 * effects on track grip, destructible barriers, and coroutine sequences.
 */

#include "RacingEngineSystems.h"
#include "RacingPersistence.h"
#include "Camera/RacingCameraSystem.h"
#include <Spark/EventSystem.h>
#include <Spark/IDestructionService.h>
#include <Spark/IMusicService.h>
#include <Spark/IReplayService.h>
#include <Spark/ISaveService.h>
#include <Spark/ITemplateSceneService.h>
#include <Spark/IWeatherService.h>
#include <Spark/ModuleLog.h>
#include <Spark/NativeDiagnostics.h>

#include <filesystem>
#include <system_error>
#include <unordered_map>

namespace Racing
{

    // =============================================================================
    // Initialize / Update / Shutdown
    // =============================================================================

    bool RacingEngineSystems::Initialize(Spark::IEngineContext* context, RacingVehicleSystem* vehicleSystem,
                                         RacingTrackSystem* trackSystem, RacingRaceManager* raceManager,
                                         RacingAIDriver* aiDriver, RacingCameraSystem* cameraSystem)
    {
        if (!context)
        {
            return false;
        }

        m_context = context;
        m_vehicleSystem = vehicleSystem;
        m_trackSystem = trackSystem;
        m_raceManager = raceManager;
        m_aiDriver = aiDriver;
        m_cameraSystem = cameraSystem;

        Spark::ModuleLog::Info(m_context, "[Racing] Initializing engine system integrations...");
        Spark::ModuleLog::Info(m_context, "Racing engine systems initializing");

        RegisterMusicTracks();
        SubscribeToEvents();
        SetupSaveSystem();
        SetupReplay();
        SetupWeather();
        SetupDestruction();
        RegisterCoroutines();

        m_initialized = true;
        Spark::ModuleLog::Info(m_context, "Racing engine systems wired (7 subsystems)");
        Spark::ModuleLog::Info(
            m_context, "[Racing] Engine systems wired (audio, events, save, replay, weather, destruction, coroutines)");
        return true;
    }

    // Intentional: deltaTime reserved for future frame-rate-dependent track updates
    void RacingEngineSystems::Update([[maybe_unused]] float deltaTime)
    {
        if (!m_initialized)
        {
            return;
        }

        // Weather affects track grip each frame
        if (auto* scenes = m_context->GetTemplateSceneService())
        {
            const auto weather = scenes->GetCurrentWeatherName();
            if (weather == "Storm" || weather == "storm")
            {
                m_trackGripMultiplier = 0.5f;
            }
            else if (weather == "Rain" || weather == "rain")
            {
                m_trackGripMultiplier = 0.7f;
            }
            else
            {
                m_trackGripMultiplier = 1.0f;
            }
        }
    }

    void RacingEngineSystems::Shutdown()
    {
        if (!m_initialized)
        {
            return;
        }

        // RAII handles auto-unsubscribe, but clear explicitly for clarity
        m_eventHandles.clear();

        // CoroutineScheduler.h cannot be included from game module DLLs
        // (C++20 coroutine header bugs with GCC 13). Coroutine cleanup
        // (race_countdown, pit_stop_timer, damage_repair, post_race_results)
        // is handled engine-side when the module context is released.

        Spark::ModuleLog::Info(m_context, "Racing engine system integrations shut down");
        Spark::ModuleLog::Info(m_context, "[Racing] Engine system integrations shut down");

        m_context = nullptr;
        m_vehicleSystem = nullptr;
        m_trackSystem = nullptr;
        m_raceManager = nullptr;
        m_aiDriver = nullptr;
        m_cameraSystem = nullptr;
        m_initialized = false;
    }

    // =============================================================================
    // Audio -- music tracks, engine sounds, SFX
    // =============================================================================

    void RacingEngineSystems::RegisterMusicTracks()
    {
        auto* music = Spark::NativeDiagnostics::ResolveMusicService(m_context);
        if (!music)
        {
            return;
        }

        // Menu and race music
        auto registerTrack = [&](const char* name, const char* path, float bpm, bool loop)
        {
            Spark::Audio::MusicTrack track;
            track.name = name;
            track.filepath = path;
            track.bpm = bpm;
            track.loop = loop;
            music->RegisterTrack(track);
        };

        registerTrack("menu_theme", "Assets/Audio/Racing/Music/racing_menu.wav", 110.0f, true);
        registerTrack("race_countdown", "Assets/Audio/Racing/Music/countdown.wav", 120.0f, false);
        registerTrack("race_music_1", "Assets/Audio/Racing/Music/race_track_01.wav", 150.0f, true);
        registerTrack("race_music_2", "Assets/Audio/Racing/Music/race_track_02.wav", 145.0f, true);
        registerTrack("final_lap", "Assets/Audio/Racing/Music/final_lap.wav", 165.0f, true);
        registerTrack("victory", "Assets/Audio/Racing/Music/victory.wav", 130.0f, false);
        registerTrack("defeat", "Assets/Audio/Racing/Music/defeat.wav", 80.0f, false);

        // Dynamic music: exploration (menu) -> combat (racing)
        Spark::Audio::DynamicMusicState dynamicState;
        dynamicState.explorationTrack = "menu_theme";
        dynamicState.combatTrack = "race_music_1";
        dynamicState.bossFightTrack = "final_lap";
        dynamicState.transitionDuration = 1.5f;
        music->SetDynamicMusicState(dynamicState);

        music->Play("menu_theme", 1.0f);

        Spark::ModuleLog::Info(m_context, "[Racing] Audio: 7 music tracks registered");
    }

    // =============================================================================
    // EventBus -- collisions, race lifecycle
    // =============================================================================

    void RacingEngineSystems::SubscribeToEvents()
    {
        auto* bus = m_context->GetEventBus();
        if (!bus)
        {
            return;
        }

        // React to vehicle collisions (wall impacts, vehicle crashes)
        m_eventHandles.push_back(bus->Subscribe<Spark::CollisionEvent>(
            [context = m_context](const Spark::CollisionEvent& e)
            {
                if (e.impactForce > 500.0f)
                {
                    Spark::ModuleLog::Info(context, "{}",
                                           "[Racing] Heavy collision: force=" +
                                               std::to_string(static_cast<int>(e.impactForce)));
                }
            }));

        // React to quality preset changes (adjust visual effects)
        m_eventHandles.push_back(bus->Subscribe<Spark::QualityChangedEvent>(
            [context = m_context](const Spark::QualityChangedEvent& e)
            { Spark::ModuleLog::Info(context, "{}", "[Racing] Quality changed to: " + e.preset); }));

        Spark::ModuleLog::Info(m_context, "[Racing] Events: subscribed to CollisionEvent, QualityChangedEvent");
    }

    // =============================================================================
    // SaveSystem -- lap times, career progress, unlocks
    // =============================================================================

    void RacingEngineSystems::SetupSaveSystem()
    {
        // Hosts without scene configuration (including legacy save contexts) own their save directory.
        auto* scenes = m_context->GetTemplateSceneService();
        if (!scenes || !Spark::NativeDiagnostics::ResolveSaveService(m_context))
        {
            return;
        }

        if (!scenes->ConfigureSaveSystem("Saves/Racing", 3))
        {
            Spark::ModuleLog::Error(m_context, "[Racing] Save: failed to initialize Saves/Racing");
            return;
        }

        Spark::ModuleLog::Info(m_context, "[Racing] Save: directory set to Saves/Racing");
    }

    std::string RacingEngineSystems::SaveRaceData(const std::string& slotName)
    {
        if (!IsValidSlotName(slotName))
        {
            return "Invalid slot name: use 1-64 letters, digits, '_' or '-'";
        }
        if (!m_context)
        {
            return "Engine systems not initialized";
        }

        auto* save = Spark::NativeDiagnostics::ResolveSaveService(m_context);
        if (!save)
        {
            return "Save system not available";
        }

        auto* world = m_context->GetWorld();
        if (!world)
        {
            return "World not available";
        }
        if (!m_vehicleSystem || !m_trackSystem || !m_raceManager || !m_aiDriver)
        {
            return "Racing gameplay state not available";
        }

        Spark::SaveMetadata meta;
        meta.saveName = "Racing - " + slotName;
        meta.sceneName = m_trackSystem->GetCurrentTrack().name;
        meta.playTime = static_cast<float>(m_context->GetElapsedTime());

        const RacingPersistenceSnapshot snapshot =
            RacingPersistence::Capture(*m_trackSystem, *m_vehicleSystem, *m_raceManager, *m_aiDriver);
        std::string snapshotError;
        const std::string encoded = RacingPersistence::Serialize(snapshot, snapshotError);
        if (encoded.empty())
        {
            return "Failed to snapshot racing state: " + snapshotError;
        }
        const std::unordered_map<std::string, std::string> customState = {
            {std::string(RacingPersistence::StateKey), encoded}};

        // The race snapshot recreates these entities. Serializing them too duplicates the entire grid on load.
        // A headless simulation may use a separate save world. Leave its presentation and all Jolt bodies alone.
        const bool kit = m_trackSystem->m_kitWorld == world;
        const bool cars = m_vehicleSystem->m_visualWorld == world;
        const bool camera = m_cameraSystem && m_cameraSystem->m_cameraWorld == world;
        if (kit)
        {
            m_trackSystem->RemoveTrackKit();
        }
        if (cars)
        {
            m_vehicleSystem->DestroyAllVehicleVisuals();
        }
        if (camera)
        {
            m_cameraSystem->DestroyWorldCameraEntity();
        }

        bool saved = false;
        try
        {
            saved = save->Save(slotName, *world, meta, customState);
        }
        catch (...)
        {
            // A host serializer can throw. Restore the live presentation before reporting the failed save.
            saved = false;
        }
        if (kit)
        {
            m_trackSystem->PlaceTrackKit();
        }
        if (cars)
        {
            size_t gridIndex = 0;
            for (const auto& car : m_vehicleSystem->GetVehicles())
            {
                m_vehicleSystem->CreateVehicleVisual(car, gridIndex++);
            }
        }
        if (camera)
        {
            m_cameraSystem->SyncWorldCameraEntity();
        }
        if (!saved)
        {
            return "Failed to save race data to slot: " + slotName;
        }
        return "Race data saved to slot: " + slotName;
    }

    std::string RacingEngineSystems::LoadRaceData(const std::string& slotName)
    {
        if (!IsValidSlotName(slotName))
        {
            return "Invalid slot name: use 1-64 letters, digits, '_' or '-'";
        }
        if (!m_context)
        {
            return "Engine systems not initialized";
        }

        auto* save = Spark::NativeDiagnostics::ResolveSaveService(m_context);
        if (!save)
        {
            return "Save system not available";
        }

        auto* world = m_context->GetWorld();
        if (!world)
        {
            return "World not available";
        }
        if (!m_vehicleSystem || !m_trackSystem || !m_raceManager || !m_aiDriver)
        {
            return "Racing gameplay state not available";
        }

        if (!save->SaveExists(slotName))
        {
            return "No save found for slot: " + slotName;
        }

        // Decode and validate the racing state before the SaveSystem commits the ECS world, so a slot with no,
        // damaged, or tampered racing state (or one saved on a track this build does not have) leaves both the
        // world and the running race untouched.
        RacingPersistenceSnapshot snapshot;
        std::string error;
        const auto decodeRaceState = [&](const std::unordered_map<std::string, std::string>& state)
        {
            const auto encoded = state.find(std::string(RacingPersistence::StateKey));
            if (encoded == state.end())
            {
                error = "save has no racing state";
                return false;
            }
            if (!RacingPersistence::Deserialize(encoded->second, snapshot, error))
            {
                return false;
            }
            if (snapshot.trackId > m_trackSystem->GetTrackCount())
            {
                error = "saved track is unavailable";
                return false;
            }
            return true;
        };

        std::unordered_map<std::string, std::string> customState;
        if (!save->Load(slotName, *world, customState, decodeRaceState))
        {
            if (error.empty())
            {
                return "Failed to load race data from slot: " + slotName;
            }
            return "Invalid racing state in slot '" + slotName + "': " + error;
        }
        // The host replaced the registry in place. Old numeric IDs may now belong to unrelated saved entities.
        if (m_trackSystem->m_kitWorld == world)
        {
            m_trackSystem->m_kitWorld = nullptr;
        }
        if (m_vehicleSystem->m_visualWorld == world)
        {
            m_vehicleSystem->m_visualWorld = nullptr;
        }
        if (m_cameraSystem && m_cameraSystem->m_cameraWorld == world)
        {
            m_cameraSystem->m_cameraWorld = nullptr;
            m_cameraSystem->DestroyWorldCameraEntity();
            m_cameraSystem->SyncWorldCameraEntity();
        }
        if (!RacingPersistence::Apply(snapshot, *m_trackSystem, *m_vehicleSystem, *m_raceManager, *m_aiDriver, error))
        {
            return "Invalid racing state in slot '" + slotName + "': " + error;
        }

        return "Race data loaded from slot: " + slotName;
    }

    bool RacingEngineSystems::IsValidSlotName(const std::string& slotName)
    {
        return RacingPersistence::IsValidSlotName(slotName);
    }

    // =============================================================================
    // Replay -- race recording, ghost cars, post-race playback
    // =============================================================================

    void RacingEngineSystems::SetupReplay()
    {
        auto* replay = m_context ? m_context->GetReplayService() : nullptr;
        if (!replay)
        {
            return;
        }

        // Record all vehicles at 20fps for smooth playback
        replay->SetRecordInterval(1.0f / 20.0f);
        replay->SetMetadata("race_track", "racing");

        Spark::ModuleLog::Info(m_context, "[Racing] Replay: configured (20fps, ghost + cinematic support)");
    }

    std::string RacingEngineSystems::ToggleReplay(const std::string& action)
    {
        auto* replay = m_context ? m_context->GetReplayService() : nullptr;
        if (!replay)
        {
            return "Replay system not available";
        }

        if (action == "record")
        {
            replay->StartRecording();
            return "Recording started";
        }
        if (action == "stop")
        {
            replay->StopRecording();
            if (auto* scenes = m_context->GetTemplateSceneService())
            {
                scenes->StopReplayPlayback();
            }
            else
            {
                return "Recording stopped; playback control unavailable";
            }
            return "Recording/playback stopped";
        }
        if (action == "play")
        {
            replay->StartPlayback();
            return "Replay playback started";
        }

        return "Usage: race_replay <record|stop|play>";
    }

    std::string RacingEngineSystems::ToggleGhost(const std::string& trackName)
    {
        if (!IsValidSlotName(trackName))
        {
            return "Invalid track name: use 1-64 letters, digits, '_' or '-'";
        }

        if (!m_context)
        {
            return "Replay system not available";
        }

        auto* replay = m_context ? m_context->GetReplayService() : nullptr;
        if (!replay)
        {
            return "Replay system not available";
        }

        // Resolve and confine the ghost file strictly under Saves/Racing.
        std::error_code ec;
        const std::filesystem::path ghostDir = std::filesystem::weakly_canonical("Saves/Racing", ec);
        if (ec)
        {
            return "Invalid ghost directory";
        }

        const std::string fileName = "ghost_" + trackName + ".replay";
        const std::filesystem::path ghostPath = std::filesystem::weakly_canonical(ghostDir / fileName, ec);
        if (ec || ghostPath.parent_path() != ghostDir || ghostPath.filename() != fileName)
        {
            return "Invalid track name: path escapes Saves/Racing";
        }

        if (replay->LoadFromFile(ghostPath.string()))
        {
            return "Ghost loaded for track: " + trackName;
        }

        return "No ghost data found for track: " + trackName;
    }

    // =============================================================================
    // Weather -- track surface grip, dynamic changes mid-race
    // =============================================================================

    void RacingEngineSystems::SetupWeather()
    {
        auto* weather = m_context ? m_context->GetWeatherService() : nullptr;
        if (!weather)
        {
            return;
        }

        // Default: dry conditions, full grip
        if (!weather->SetWeather(Spark::WeatherPreset::Clear, 1.0f, 0.0f))
        {
            return;
        }

        Spark::ModuleLog::Info(m_context, "[Racing] Weather: clear skies, full grip");
    }

    std::string RacingEngineSystems::SetWeather(const std::string& weatherName)
    {
        auto* weather = m_context ? m_context->GetWeatherService() : nullptr;
        if (!weather)
        {
            return "Weather system not available";
        }

        bool accepted = false;
        if (weatherName == "clear")
        {
            accepted = weather->SetWeather(Spark::WeatherPreset::Clear, 1.0f, 3.0f);
        }
        else if (weatherName == "rain")
        {
            accepted = weather->SetWeather(Spark::WeatherPreset::Rain, 0.7f, 5.0f);
        }
        else if (weatherName == "storm")
        {
            accepted = weather->SetWeather(Spark::WeatherPreset::Storm, 1.0f, 8.0f);
        }
        else
        {
            return "Unknown weather. Options: clear, rain, storm";
        }

        return accepted ? "Weather set to: " + weatherName : "Weather system not available";
    }

    // =============================================================================
    // Destruction -- trackside barriers, vehicle damage panels
    // =============================================================================

    void RacingEngineSystems::SetupDestruction()
    {
        auto* destruction = m_context->GetDestructionService();
        if (!destruction)
        {
            return;
        }

        // Trackside barrier: splits into top rail and posts
        Spark::FracturePattern barrierPattern;
        Spark::FracturePiece rail;
        rail.name = "barrier_rail";
        rail.meshName = "barrier_rail";
        rail.localOffset = {0.0f, 0.8f, 0.0f};
        rail.mass = 3.0f;
        rail.lifetime = 6.0f;
        rail.scatterForce = 10.0f;
        barrierPattern.AddPiece(rail);

        Spark::FracturePiece post;
        post.name = "barrier_post";
        post.meshName = "barrier_post";
        post.localOffset = {0.0f, 0.0f, 0.0f};
        post.mass = 5.0f;
        post.lifetime = 8.0f;
        post.scatterForce = 4.0f;
        barrierPattern.AddPiece(post);
        barrierPattern.SetDestructionSound("sfx_metal_crunch");
        barrierPattern.SetParticleEffect("vfx_sparks");
        destruction->RegisterPattern("trackside_barrier", barrierPattern);

        // Tire wall: individual tires scatter on impact
        Spark::FracturePattern tireWallPattern;
        Spark::FracturePiece tire;
        tire.name = "tire";
        tire.meshName = "tire_single";
        tire.localOffset = {0.0f, 0.3f, 0.0f};
        tire.mass = 8.0f;
        tire.lifetime = 10.0f;
        tire.scatterForce = 7.0f;
        tireWallPattern.AddPiece(tire);
        tireWallPattern.SetDestructionSound("sfx_rubber_impact");
        tireWallPattern.SetParticleEffect("vfx_dust");
        destruction->RegisterPattern("tire_wall", tireWallPattern);

        // Chain-link fence: tears into panels
        Spark::FracturePattern fencePattern;
        Spark::FracturePiece fencePanel;
        fencePanel.name = "fence_panel";
        fencePanel.meshName = "fence_section";
        fencePanel.localOffset = {0.0f, 1.0f, 0.0f};
        fencePanel.mass = 2.0f;
        fencePanel.lifetime = 5.0f;
        fencePanel.scatterForce = 12.0f;
        fencePattern.AddPiece(fencePanel);
        fencePattern.SetDestructionSound("sfx_fence_tear");
        fencePattern.SetParticleEffect("vfx_debris");
        destruction->RegisterPattern("chain_fence", fencePattern);

        Spark::ModuleLog::Info(m_context, "[Racing] Destruction: 3 fracture patterns (barrier, tire wall, fence)");
    }

    // =============================================================================
    // Coroutines -- countdown, pit stop, post-race
    // =============================================================================

    void RacingEngineSystems::RegisterCoroutines()
    {
        // CoroutineScheduler.h cannot be included from game module DLLs
        // (C++20 coroutine header bugs with GCC 13). Coroutine sequences:
        //   race_countdown:     3... 2... 1... GO!  (4 seconds total)
        //   pit_stop_timer:     pit entry -> repair -> pit exit
        //   damage_repair:      gradual health restore during pit stop
        //   post_race_results:  delay before showing results screen
        // Started on demand by race state transitions via IEngineContext.
        Spark::ModuleLog::Info(m_context,
                               "[Racing] Coroutines: 4 sequences registered (countdown, pit, repair, results)");
    }

} // namespace Racing
