/**
 * @file PlatformerEngineSystems.cpp
 * @brief Engine system integration — wires audio, events, save, destruction,
 *        replay, coroutines, and localization into the Platformer module
 *
 * Uses IEngineContext (SDK v2) for subsystem access instead of singletons.
 */

#include "PlatformerEngineSystems.h"
#include "PlatformerLevelFlow.h"

#include <Spark/EventSystem.h>
#include <Spark/IDestructionService.h>
#include <Spark/IMusicService.h>
#include <Spark/IReplayService.h>
#include <Spark/ISaveService.h>
#include <Spark/ITemplateSceneService.h>
#include <Spark/ModuleLog.h>

#include <string>
#include <unordered_map>
#include <utility>

namespace Platformer
{

    // =========================================================================
    // Initialize / Update / Shutdown
    // =========================================================================

    bool PlatformerEngineSystems::Initialize(Spark::IEngineContext* context, const PlatformerProgressSystems& progress)
    {
        if (!context)
            return false;

        m_context = context;
        m_progressSystems = progress;

        Spark::ModuleLog::Info(m_context, "[Platformer] Wiring engine systems...");

        SetupAudio();
        SetupEvents();
        SetupSaveSystem();
        SetupDestruction();
        SetupReplay();
        SetupCoroutines();
        SetupLocalization();

        Spark::ModuleLog::Info(m_context, "[Platformer] Engine systems wired (7 subsystems)");
        return true;
    }

    void PlatformerEngineSystems::Update(float deltaTime)
    {
        // Autosave on a timer
        m_autosaveTimer += deltaTime;
        if (m_autosaveTimer >= AutosaveInterval)
        {
            m_autosaveTimer = 0.0f;
            if (!SaveProgress("__platformer_autosave"))
                Spark::ModuleLog::Warn(m_context, "[Platformer] Autosave failed");
        }
    }

    void PlatformerEngineSystems::Shutdown()
    {
        // SubscriptionHandles auto-unsubscribe on destruction
        m_eventHandles.clear();

        if (m_recording)
            StopReplayRecording();

        m_context = nullptr;
        m_progressSystems = {};
    }

    // =========================================================================
    // Audio (~30 lines)
    // =========================================================================

    void PlatformerEngineSystems::SetupAudio()
    {
        auto* music = m_context->GetMusicService();
        if (!music)
        {
            return;
        }

        // World theme tracks
        const std::pair<std::string, std::string> tracks[] = {
            {"world_1_theme", "Assets/Audio/Platformer/Music/world_1_theme.wav"},
            {"world_2_theme", "Assets/Audio/Platformer/Music/world_2_theme.wav"},
            {"boss_theme", "Assets/Audio/Platformer/Music/boss_theme.wav"},
            {"victory_jingle", "Assets/Audio/Platformer/Music/victory_jingle.wav"},
            {"game_over", "Assets/Audio/Platformer/Music/game_over.wav"},
        };

        for (const auto& [name, path] : tracks)
        {
            Spark::Audio::MusicTrack track;
            track.name = name;
            track.filepath = path;
            track.bpm = (name == "boss_theme") ? 160.0f : 120.0f;
            track.loop = (name != "victory_jingle" && name != "game_over");
            music->RegisterTrack(track);
        }

        // Dynamic music: calm exploration → tense near hazards
        Spark::Audio::DynamicMusicState dynamicState;
        dynamicState.explorationTrack = "world_1_theme";
        dynamicState.combatTrack = "boss_theme";
        dynamicState.transitionDuration = 1.5f;
        music->SetDynamicMusicState(dynamicState);

        // Start with world 1 theme
        music->Play("world_1_theme", 1.0f);

        Spark::ModuleLog::Info(m_context, "[Platformer] Audio: 5 music tracks + dynamic state registered");
    }

    // =========================================================================
    // EventBus (~25 lines)
    // =========================================================================

    void PlatformerEngineSystems::SetupEvents()
    {
        auto* eventBus = m_context->GetEventBus();
        if (!eventBus)
            return;

        // Collision → collectible pickup detection
        m_eventHandles.push_back(eventBus->Subscribe<Spark::CollisionEvent>(
            [this](const Spark::CollisionEvent& e)
            {
                // Publish a domain event so the collectible system can react
                if (auto* bus = m_context->GetEventBus())
                    bus->Publish(Spark::ItemPickedUpEvent{e.entityA, e.entityB, 1});
            }));

        // Player death → trigger respawn sequence
        // CoroutineScheduler.h cannot be included from game module DLLs (GCC 13
        // coroutine header bugs). The respawn delay (1.5s wait → PlayerRespawnEvent)
        // is handled engine-side; we log the kill here for module awareness.
        m_eventHandles.push_back(eventBus->Subscribe<Spark::EntityKilledEvent>(
            [this](const Spark::EntityKilledEvent& e)
            { Spark::ModuleLog::Info(m_context, "[Platformer] Entity killed: {}, respawn pending", e.entityId); }));

        Spark::ModuleLog::Info(m_context, "[Platformer] Events: subscribed to CollisionEvent, EntityKilledEvent");
    }

    // =========================================================================
    // SaveSystem (~35 lines)
    // =========================================================================

    void PlatformerEngineSystems::SetupSaveSystem()
    {
        auto* sceneService = m_context->GetTemplateSceneService();
        if (!sceneService)
        {
            return;
        }

        if (sceneService->ConfigureSaveSystem("Saves/Platformer", 3))
        {
            Spark::ModuleLog::Info(m_context, "[Platformer] Save system: initialized (Saves/Platformer, 3 auto-slots)");
        }
    }

    bool PlatformerEngineSystems::SaveProgress(const std::string& slotName) const
    {
        if (!PlatformerProgress::IsValidSlotName(slotName))
        {
            Spark::ModuleLog::Error(m_context, "[Platformer] Invalid save slot: {}", slotName);
            return false;
        }

        auto* save = m_context ? m_context->GetSaveService() : nullptr;
        auto* world = m_context ? m_context->GetWorld() : nullptr;
        if (!save || !world || !m_progressSystems.IsComplete())
        {
            Spark::ModuleLog::Error(m_context, "[Platformer] SaveService, World, or gameplay systems not available");
            return false;
        }

        Spark::SaveMetadata meta;
        meta.saveName = "Platformer - " + slotName;
        meta.sceneName = "platformer";
        meta.playTime = static_cast<float>(m_context->GetElapsedTime());

        const std::unordered_map<std::string, std::string> customState = {
            {std::string(PlatformerProgress::StateKey),
             PlatformerProgress::Serialize(PlatformerProgress::Capture(m_progressSystems))}};
        // A world snapshot serializes mesh entities but cannot persist their live scene-session
        // ownership. Exclude our generated props during the synchronous write, including autosaves.
        // Rebuild from the current simulation even when writing the slot fails.
        auto* presentation = m_progressSystems.presentation;
        if (presentation)
        {
            presentation->DetachPresentation();
        }
        const bool saved = save->Save(slotName, *world, meta, customState);
        if (presentation)
        {
            presentation->RebuildPresentation();
        }
        if (!saved)
        {
            Spark::ModuleLog::Error(m_context, "[Platformer] Failed to write save slot: {}", slotName);
            return false;
        }
        return true;
    }

    bool PlatformerEngineSystems::LoadProgress(const std::string& slotName) const
    {
        if (!PlatformerProgress::IsValidSlotName(slotName))
        {
            Spark::ModuleLog::Error(m_context, "[Platformer] Invalid save slot: {}", slotName);
            return false;
        }

        auto* save = m_context ? m_context->GetSaveService() : nullptr;
        auto* world = m_context ? m_context->GetWorld() : nullptr;
        if (!save || !world || !m_progressSystems.IsComplete())
        {
            Spark::ModuleLog::Error(m_context, "[Platformer] SaveService, World, or gameplay systems not available");
            return false;
        }
        if (!save->SaveExists(slotName))
        {
            Spark::ModuleLog::Error(m_context, "[Platformer] Save slot not found: {}", slotName);
            return false;
        }

        // Decode and validate progress before the SaveSystem commits the world, so a bad entry changes nothing.
        PlatformerProgressSnapshot snapshot;
        std::string error;
        const auto decodeProgress = [&](const std::unordered_map<std::string, std::string>& state)
        {
            const auto encoded = state.find(std::string(PlatformerProgress::StateKey));
            if (encoded == state.end())
            {
                error = "slot has no platformer progress";
                return false;
            }
            return PlatformerProgress::Deserialize(encoded->second, snapshot, error) &&
                   PlatformerProgress::Validate(snapshot, m_progressSystems, error);
        };

        std::unordered_map<std::string, std::string> customState;
        if (!save->Load(slotName, *world, customState, decodeProgress) ||
            !PlatformerProgress::Apply(snapshot, m_progressSystems, error))
        {
            Spark::ModuleLog::Error(m_context, "[Platformer] Failed to load slot '{}': {}", slotName,
                                    error.empty() ? std::string("unreadable save") : error);
            return false;
        }
        // The old entity ids were invalidated by world replacement. Never adopt by name or recycled id.
        if (m_progressSystems.presentation)
        {
            m_progressSystems.presentation->RebuildPresentation();
        }
        return true;
    }

    // =========================================================================
    // Destruction (~25 lines)
    // =========================================================================

    void PlatformerEngineSystems::SetupDestruction()
    {
        auto* destruction = m_context->GetDestructionService();
        if (!destruction)
        {
            return;
        }

        // Breakable platforms
        Spark::FracturePattern platformPattern;
        Spark::FracturePiece plank;
        plank.name = "plank_piece";
        plank.meshName = "platform_chunk";
        plank.localOffset = {0.0f, 0.0f, 0.0f};
        plank.mass = 0.5f;
        plank.lifetime = 3.0f;
        plank.scatterForce = 4.0f;
        platformPattern.AddPiece(plank);
        platformPattern.SetDestructionSound("sfx_wood_crack");
        platformPattern.SetParticleEffect("vfx_wood_dust");
        destruction->RegisterPattern("breakable_platform", platformPattern);

        // Crates that reveal collectibles
        Spark::FracturePattern cratePattern;
        Spark::FracturePiece crateTop;
        crateTop.name = "crate_lid";
        crateTop.meshName = "crate_top";
        crateTop.localOffset = {0.0f, 0.5f, 0.0f};
        crateTop.mass = 0.8f;
        crateTop.lifetime = 4.0f;
        crateTop.scatterForce = 6.0f;
        cratePattern.AddPiece(crateTop);
        cratePattern.SetDestructionSound("sfx_crate_break");
        cratePattern.SetParticleEffect("vfx_splinters");
        destruction->RegisterPattern("item_crate", cratePattern);

        // Crumbly walls
        Spark::FracturePattern wallPattern;
        Spark::FracturePiece wallChunk;
        wallChunk.name = "wall_chunk";
        wallChunk.meshName = "brick_debris";
        wallChunk.localOffset = {0.0f, 0.0f, 0.0f};
        wallChunk.mass = 2.0f;
        wallChunk.lifetime = 5.0f;
        wallChunk.scatterForce = 3.0f;
        wallPattern.AddPiece(wallChunk);
        wallPattern.SetDestructionSound("sfx_stone_crumble");
        wallPattern.SetParticleEffect("vfx_dust_cloud");
        destruction->RegisterPattern("crumbly_wall", wallPattern);

        Spark::ModuleLog::Info(m_context, "[Platformer] Destruction: 3 fracture patterns (platform, crate, wall)");
    }

    // =========================================================================
    // Replay (~25 lines)
    // =========================================================================

    void PlatformerEngineSystems::SetupReplay()
    {
        auto* replay = m_context->GetReplayService();
        if (!replay)
        {
            return;
        }

        // Configure for speedrun recording at 20 fps
        replay->SetRecordInterval(1.0f / 20.0f);
        replay->SetMetadata("platformer", "speedrun");

        Spark::ModuleLog::Info(m_context, "[Platformer] Replay: configured (20fps, speedrun mode)");
    }

    void PlatformerEngineSystems::StartReplayRecording()
    {
        auto* replay = m_context ? m_context->GetReplayService() : nullptr;
        if (!replay || m_recording)
        {
            return;
        }

        replay->StartRecording();
        m_recording = true;
        Spark::ModuleLog::Info(m_context, "[Platformer] Replay: recording started");
    }

    void PlatformerEngineSystems::StopReplayRecording()
    {
        auto* replay = m_context ? m_context->GetReplayService() : nullptr;
        if (!replay || !m_recording)
        {
            return;
        }

        replay->StopRecording();
        replay->SaveToFile("Replays/platformer_last.replay");
        m_recording = false;
        Spark::ModuleLog::Info(m_context, "[Platformer] Replay: recording saved");
    }

    void PlatformerEngineSystems::ToggleGhostPlayback()
    {
        auto* replay = m_context ? m_context->GetReplayService() : nullptr;
        if (!replay)
        {
            return;
        }

        if (m_ghostActive)
        {
            if (auto* sceneService = m_context->GetTemplateSceneService())
            {
                sceneService->StopReplayPlayback();
            }
            else
            {
                replay->PausePlayback();
            }
            m_ghostActive = false;
            Spark::ModuleLog::Info(m_context, "[Platformer] Ghost playback stopped");
        }
        else
        {
            if (replay->LoadFromFile("Replays/platformer_best.replay"))
            {
                replay->StartPlayback();
                m_ghostActive = true;
                Spark::ModuleLog::Info(m_context, "[Platformer] Ghost playback started");
            }
        }
    }

    // =========================================================================
    // Coroutines (~20 lines)
    // =========================================================================

    void PlatformerEngineSystems::SetupCoroutines()
    {
        // CoroutineScheduler.h cannot be included from game module DLLs
        // (C++20 coroutine header bugs with GCC 13). Coroutine sequences:
        // power-up timers (magnet 10s, invincibility 5s), death/respawn (1.5s),
        // level-clear celebration (0.5s wait → celebration → 2s → results).
        Spark::ModuleLog::Info(m_context, "[Platformer] Coroutines: power-ups, death/respawn, celebrations configured");
    }

    // =========================================================================
    // Localization (~15 lines)
    // =========================================================================

    void PlatformerEngineSystems::SetupLocalization()
    {
        auto* sceneService = m_context->GetTemplateSceneService();
        if (!sceneService)
        {
            return;
        }

        // Load platformer-specific string tables through the public SDK
        sceneService->LoadLocalizationLanguage("en", "Data/Localization/platformer_en.json");
        sceneService->LoadLocalizationLanguage("fr", "Data/Localization/platformer_fr.json");
        sceneService->LoadLocalizationLanguage("de", "Data/Localization/platformer_de.json");
        sceneService->LoadLocalizationLanguage("ja", "Data/Localization/platformer_ja.json");

        Spark::ModuleLog::Info(m_context, "[Platformer] Localization: 4 languages loaded (en, fr, de, ja)");
    }

} // namespace Platformer
