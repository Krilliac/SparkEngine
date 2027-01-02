/**
 * @file RPGEngineSystems.cpp
 * @brief Wires RPG gameplay into engine subsystems
 *
 * Configures real ECS saving plus NPC behavior trees, cinematic sequences,
 * weather/time rules, music, and event subscriptions.
 */

#include "RPGEngineSystems.h"

#include <Spark/BehaviorTree.h>
#include <Spark/EventSystem.h>
#include <Spark/IMusicService.h>
#include <Spark/ISaveService.h>
#include <Spark/ISequenceService.h>
#include <Spark/ITemplateSceneService.h>
#include <Spark/IWeatherService.h>
#include <Spark/ModuleLog.h>
#include <Spark/NativeDiagnostics.h>

#include <cmath>
#include <format>
#include <iterator>
#include <unordered_map>

namespace RPG
{

    RPGEngineSystems::~RPGEngineSystems()
    {
        if (m_initialized)
        {
            Shutdown();
        }
    }

    bool RPGEngineSystems::Initialize(Spark::IEngineContext* context)
    {
        if (!context)
        {
            return false;
        }

        m_context = context;

        ConfigureSaveSystem();
        RegisterBehaviorTrees();
        RegisterCinematicSequences();
        SetupWeatherAndTimeOfDay();
        RegisterMusicTracks();
        SubscribeToEvents();

        m_initialized = true;
        Spark::ModuleLog::Info(m_context, "RPG engine systems integration initialized (6 subsystems wired)");
        Spark::ModuleLog::Info(m_context, "[RPG] Engine systems integration initialized (6 subsystems wired)");
        return true;
    }

    void RPGEngineSystems::Shutdown()
    {
        if (!m_initialized)
        {
            return;
        }

        // Release event subscriptions (RAII handles auto-unsubscribe)
        m_eventHandles.clear();

        // Unregister RPG NPC behavior trees so host AI state returns cleanly to baseline on unload.
        if (auto* aiSystem = m_context ? m_context->GetAI() : nullptr)
        {
            for (const char* name : {"rpg_villager", "rpg_merchant", "rpg_guard", "rpg_companion"})
            {
                Spark::NativeDiagnostics::UnregisterBehaviorTree(aiSystem, name);
            }
        }

        m_initialized = false;
        Spark::ModuleLog::Info(m_context, "RPG engine systems integration shut down");
        Spark::ModuleLog::Info(m_context, "[RPG] Engine systems integration shut down");
        m_context = nullptr;
    }

    // =========================================================================
    // Save System
    // =========================================================================

    void RPGEngineSystems::ConfigureSaveSystem()
    {
        auto* saveSystem = Spark::NativeDiagnostics::ResolveSaveService(m_context);
        if (!saveSystem)
        {
            return;
        }

        // Keep the configured slot directory, including a host's isolated test directory.
        auto* scene = m_context->GetTemplateSceneService();
        if (scene && scene->ConfigureSaveSystem(saveSystem->GetSaveDirectory(), 3))
        {
            Spark::ModuleLog::Info(m_context, "[RPG] Save integration configured (3 rotating autosaves)");
        }
    }

    std::string RPGEngineSystems::SaveGame(const std::string& slotName, const std::string& demoState)
    {
        auto* saveSystem = m_context ? Spark::NativeDiagnostics::ResolveSaveService(m_context) : nullptr;
        auto* world = m_context ? m_context->GetWorld() : nullptr;
        if (!saveSystem)
        {
            return "Save system not available";
        }
        if (!world)
        {
            return "World not available for saving";
        }

        Spark::SaveMetadata metadata;
        metadata.saveName = "Oakhollow - " + slotName;
        metadata.sceneName = "RPG/Oakhollow";
        metadata.playerClass = "Adventurer";
        metadata.playTime = static_cast<float>(m_context->GetElapsedTime());

        if (demoState.empty())
        {
            return "Failed to snapshot RPG demo session";
        }
        const std::unordered_map<std::string, std::string> customState = {{"SparkGameRPG.demo.v1", demoState}};
        return saveSystem->Save(slotName, *world, metadata, customState)
                   ? "Saved RPG world to slot '" + slotName + "'"
                   : "Failed to save RPG world to slot '" + slotName + "'";
    }

    std::string RPGEngineSystems::LoadGame(const std::string& slotName, std::string& outDemoState,
                                           const std::function<bool(const std::string&)>& validateDemoState)
    {
        outDemoState.clear();
        auto* saveSystem = m_context ? Spark::NativeDiagnostics::ResolveSaveService(m_context) : nullptr;
        auto* world = m_context ? m_context->GetWorld() : nullptr;
        if (!saveSystem)
        {
            return "Save system not available";
        }
        if (!world)
        {
            return "World not available for loading";
        }

        if (!saveSystem->SaveExists(slotName))
        {
            return "No save found in slot '" + slotName + "'";
        }

        std::unordered_map<std::string, std::string> customState;
        const auto validateCustomState = [&](const std::unordered_map<std::string, std::string>& candidate)
        {
            const auto demoState = candidate.find("SparkGameRPG.demo.v1");
            return demoState != candidate.end() && validateDemoState && validateDemoState(demoState->second);
        };
        if (!saveSystem->Load(slotName, *world, customState, validateCustomState))
        {
            return "Failed to validate or load RPG state from slot '" + slotName + "'";
        }

        const auto demoState = customState.find("SparkGameRPG.demo.v1");
        outDemoState = demoState->second;
        return "Loaded RPG world from slot '" + slotName + "'";
    }

    // =========================================================================
    // AI / Behavior Trees
    // =========================================================================

    void RPGEngineSystems::RegisterBehaviorTrees()
    {
        auto* aiSystem = m_context->GetAI();
        if (!aiSystem)
        {
            return;
        }

        using namespace Spark::AI;
        bool registered = true;

        // Villager: daily schedule, patrol between home and market, flee on threat
        {
            constexpr float patrol[][3] = {{0.0f, 0.0f, 0.0f}, {10.0f, 0.0f, 5.0f}, {15.0f, 0.0f, -3.0f}};
            registered &= Spark::NativeDiagnostics::RegisterPatrolBehaviorTree(aiSystem, "rpg_villager", patrol,
                                                                               std::size(patrol));
        }

        // Merchant: stand at shop position, greet approaching players
        {
            constexpr float shop[3] = {5.0f, 0.0f, 0.0f};
            registered &= Spark::NativeDiagnostics::RegisterGuardBehaviorTree(aiSystem, "rpg_merchant", shop, 8.0f);
        }

        // Guard: patrol route, investigate sounds, attack hostiles
        {
            AIAgentConfig guardConfig;
            guardConfig.detectionRange = 35.0f;
            guardConfig.attackRange = 12.0f;
            guardConfig.moveSpeed = 4.5f;
            guardConfig.accuracy = 0.75f;
            guardConfig.reactionTime = 0.25f;
            registered &= Spark::NativeDiagnostics::RegisterCombatBehaviorTree(aiSystem, "rpg_guard", guardConfig);
        }

        // Companion: follow player, assist in combat, disengage when player is safe
        {
            AIAgentConfig companionConfig;
            companionConfig.detectionRange = 25.0f;
            companionConfig.attackRange = 10.0f;
            companionConfig.moveSpeed = 5.5f;
            companionConfig.accuracy = 0.65f;
            companionConfig.reactionTime = 0.2f;
            companionConfig.canUseCover = false;
            registered &=
                Spark::NativeDiagnostics::RegisterCombatBehaviorTree(aiSystem, "rpg_companion", companionConfig);
        }

        if (registered)
        {
            Spark::ModuleLog::Info(m_context,
                                   "[RPG] Registered 4 NPC behavior trees (villager, merchant, guard, companion)");
        }
        else
        {
            Spark::ModuleLog::Warn(m_context, "[RPG] Host refused one or more NPC behavior trees");
        }
    }

    // =========================================================================
    // Cinematic Sequences
    // =========================================================================

    void RPGEngineSystems::RegisterCinematicSequences()
    {
        auto* cinematic = m_context->GetSequenceService();
        if (!cinematic)
        {
            return;
        }

        using namespace Spark::Cinematic;
        bool registered = true;

        // --- Intro: camera sweep of starting village ---
        {
            SequenceDefinition seq;
            seq.name = "rpg_intro";

            seq.cameraTrack = "intro_camera";
            seq.cameras.push_back({0.0f, {-20.0f, 15.0f, -20.0f}, {0.0f, 0.0f, 0.0f}, 60.0f, 0.0f});
            seq.cameras.push_back({4.0f, {0.0f, 10.0f, -15.0f}, {0.0f, 2.0f, 5.0f}, 55.0f, 0.0f});
            seq.cameras.push_back({8.0f, {10.0f, 5.0f, 0.0f}, {0.0f, 1.5f, 0.0f}, 50.0f, 0.0f});
            seq.cameras.push_back({12.0f, {0.0f, 3.0f, 5.0f}, {0.0f, 1.5f, 0.0f}, 60.0f, 0.0f});

            seq.subtitleTrack = "intro_subtitles";
            seq.subtitles.push_back({1.0f, 4.0f, "Welcome to the village of Ashvale...", "Narrator"});
            seq.subtitles.push_back({5.0f, 8.0f, "A quiet place, far from the troubles of the realm.", "Narrator"});
            seq.subtitles.push_back({9.0f, 12.0f, "But darkness stirs in the mountains to the north.", "Narrator"});

            seq.fadeTrack = "intro_fade";
            seq.fades.push_back({0.0f, 1.0f, {0.0f, 0.0f, 0.0f}});
            seq.fades.push_back({1.5f, 0.0f, {0.0f, 0.0f, 0.0f}});
            seq.fades.push_back({11.0f, 0.0f, {0.0f, 0.0f, 0.0f}});
            seq.fades.push_back({12.0f, 1.0f, {0.0f, 0.0f, 0.0f}});

            seq.eventTrack = "intro_events";
            seq.events.push_back({0.5f, "rpg_play_music", "village_theme"});
            seq.events.push_back({12.0f, "rpg_enable_input", ""});
            registered &= cinematic->RegisterSequence(seq);
        }

        // --- Boss intro: dramatic reveal ---
        {
            SequenceDefinition seq;
            seq.name = "rpg_boss_intro";

            seq.cameraTrack = "boss_camera";
            seq.cameras.push_back({0.0f, {0.0f, 2.0f, -10.0f}, {0.0f, 5.0f, 10.0f}, 70.0f, 0.0f});
            seq.cameras.push_back({2.0f, {0.0f, 8.0f, -5.0f}, {0.0f, 6.0f, 10.0f}, 50.0f, 0.0f});
            seq.cameras.push_back({4.0f, {3.0f, 4.0f, 0.0f}, {0.0f, 5.0f, 10.0f}, 60.0f, 0.0f});
            seq.cameras.push_back({6.0f, {0.0f, 3.0f, 2.0f}, {0.0f, 5.0f, 10.0f}, 65.0f, 0.0f});

            seq.subtitleTrack = "boss_subtitles";
            seq.subtitles.push_back({1.5f, 4.0f, "So... you dare enter my domain.", "Shadow Lord"});
            seq.subtitles.push_back({4.5f, 6.0f, "Prepare to face your doom!", "Shadow Lord"});

            seq.eventTrack = "boss_events";
            seq.events.push_back({0.0f, "rpg_play_music", "boss_battle"});
            seq.events.push_back({6.0f, "rpg_start_boss_fight", ""});
            registered &= cinematic->RegisterSequence(seq);
        }

        // --- Ending: celebration scene ---
        {
            SequenceDefinition seq;
            seq.name = "rpg_ending";

            seq.cameraTrack = "ending_camera";
            seq.cameras.push_back({0.0f, {0.0f, 3.0f, -8.0f}, {0.0f, 2.0f, 0.0f}, 55.0f, 0.0f});
            seq.cameras.push_back({5.0f, {-5.0f, 5.0f, -5.0f}, {0.0f, 2.0f, 0.0f}, 60.0f, 0.0f});
            seq.cameras.push_back({10.0f, {0.0f, 15.0f, 0.0f}, {0.0f, 0.0f, 0.0f}, 50.0f, 0.0f});

            seq.subtitleTrack = "ending_subtitles";
            seq.subtitles.push_back({1.0f, 5.0f, "The shadow has been lifted from the land.", "Narrator"});
            seq.subtitles.push_back({6.0f, 10.0f, "Peace returns to Ashvale. Your legend lives on.", "Narrator"});

            seq.fadeTrack = "ending_fade";
            seq.fades.push_back({0.0f, 0.0f, {0.0f, 0.0f, 0.0f}});
            seq.fades.push_back({9.0f, 0.0f, {0.0f, 0.0f, 0.0f}});
            seq.fades.push_back({10.0f, 1.0f, {0.0f, 0.0f, 0.0f}});

            seq.eventTrack = "ending_events";
            seq.events.push_back({0.0f, "rpg_play_music", "victory_fanfare"});
            seq.events.push_back({10.0f, "rpg_show_credits", ""});
            registered &= cinematic->RegisterSequence(seq);
        }

        if (registered)
        {
            Spark::ModuleLog::Info(m_context, "[RPG] Registered 3 cinematic sequences (intro, boss, ending)");
        }
        else
        {
            Spark::ModuleLog::Warn(m_context, "[RPG] Host refused one or more cinematic sequences");
        }
    }

    // =========================================================================
    // Weather / Time of Day
    // =========================================================================

    void RPGEngineSystems::SetupWeatherAndTimeOfDay()
    {
        auto* weather = m_context ? m_context->GetWeatherService() : nullptr;
        auto* timeOfDay = m_context ? m_context->GetTemplateSceneService() : nullptr;

        if (weather && !weather->SetWeather(Spark::WeatherPreset::Clear, 0.0f, 0.0f))
        {
            Spark::ModuleLog::Warn(m_context, "[RPG] Could not set clear weather");
        }

        if (timeOfDay)
        {
            const bool morning = timeOfDay->SetTimeOfDay(8.0f);
            const bool running = timeOfDay->SetTimeOfDayScale(60.0f, false); // 1 real second = 1 game minute
            if (!morning || !running)
            {
                Spark::ModuleLog::Warn(m_context, "[RPG] Could not configure the morning clock");
            }
        }
    }

    std::string RPGEngineSystems::SetWeather(const std::string& weatherName)
    {
        auto* weather = m_context ? m_context->GetWeatherService() : nullptr;
        if (!weather)
        {
            return "Weather system not available";
        }

        Spark::WeatherPreset type = Spark::WeatherPreset::Clear;
        if (weatherName == "clear")
        {
            type = Spark::WeatherPreset::Clear;
        }
        else if (weatherName == "rain")
        {
            type = Spark::WeatherPreset::Rain;
        }
        else if (weatherName == "snow")
        {
            type = Spark::WeatherPreset::Snow;
        }
        else if (weatherName == "fog")
        {
            type = Spark::WeatherPreset::Fog;
        }
        else if (weatherName == "storm")
        {
            type = Spark::WeatherPreset::Storm;
        }
        else
        {
            return "Unknown weather: " + weatherName + " (use: clear/rain/snow/fog/storm)";
        }

        if (!weather->SetWeather(type, -1.0f, 5.0f))
        {
            return "Weather system not available";
        }
        return "Weather set to " + weatherName + " (5s transition)";
    }

    std::string RPGEngineSystems::SetTime(float hour)
    {
        auto* timeOfDay = m_context ? m_context->GetTemplateSceneService() : nullptr;
        if (!timeOfDay)
        {
            return "Time-of-day system not available";
        }

        if (!std::isfinite(hour) || hour < 0.0f || hour >= 24.0f)
        {
            return "Hour must be in [0, 24)";
        }

        if (!timeOfDay->SetTimeOfDay(hour))
        {
            return "Time-of-day system not available";
        }
        const float current = timeOfDay->GetTimeOfDay();
        if (!std::isfinite(current) || current < 0.0f || current > 24.0f)
        {
            return "Time-of-day system not available";
        }
        const int hours = static_cast<int>(current);
        const int minutes = static_cast<int>((current - static_cast<float>(hours)) * 60.0f);
        return std::format("Time set to {:02}:{:02}", hours, minutes);
    }

    // =========================================================================
    // Music / Audio
    // =========================================================================

    void RPGEngineSystems::RegisterMusicTracks()
    {
        auto* music = Spark::NativeDiagnostics::ResolveMusicService(m_context);
        if (!music)
        {
            return;
        }

        // Village / exploration
        music->RegisterTrack({"village_theme", "Assets/Audio/RPG/Music/rpg_village.wav", 95.0f, 0.0f, -1.0f, true, ""});
        music->RegisterTrack(
            {"forest_exploration", "Assets/Audio/RPG/Music/rpg_forest.wav", 85.0f, 0.0f, -1.0f, true, ""});

        // Dungeon / tension
        music->RegisterTrack(
            {"dungeon_ambient", "Assets/Audio/RPG/Music/rpg_dungeon.wav", 70.0f, 0.0f, -1.0f, true, ""});

        // Combat
        music->RegisterTrack({"boss_battle", "Assets/Audio/RPG/Music/rpg_boss.wav", 140.0f, 0.0f, -1.0f, true, ""});

        // Victory
        music->RegisterTrack(
            {"victory_fanfare", "Assets/Audio/RPG/Music/rpg_victory.wav", 120.0f, 0.0f, -1.0f, false, ""});

        // Set up dynamic music transitions (exploration -> combat based on enemy proximity)
        Spark::Audio::DynamicMusicState dynamicState;
        dynamicState.explorationTrack = "village_theme";
        dynamicState.lowThreatTrack = "forest_exploration";
        dynamicState.combatTrack = "dungeon_ambient";
        dynamicState.bossFightTrack = "boss_battle";
        dynamicState.transitionDuration = 2.5f;
        music->SetDynamicMusicState(dynamicState);

        Spark::ModuleLog::Info(m_context, "[RPG] Registered 5 music tracks with dynamic transitions");
    }

    // =========================================================================
    // Event Bus
    // =========================================================================

    void RPGEngineSystems::SubscribeToEvents()
    {
        auto* eventBus = m_context->GetEventBus();
        if (!eventBus)
        {
            return;
        }

        // Quest completed: log and trigger celebration effects
        m_eventHandles.push_back(eventBus->Subscribe<Spark::QuestCompletedEvent>(
            [context = m_context](const Spark::QuestCompletedEvent& evt)
            {
                Spark::ModuleLog::Info(context, "{}",
                                       "[RPG] Quest completed: " + evt.questName +
                                           " (id=" + std::to_string(evt.questId) + ")");
            }));

        // Entity killed: update quest kill counters, NPC reactions
        m_eventHandles.push_back(eventBus->Subscribe<Spark::EntityKilledEvent>(
            [context = m_context](const Spark::EntityKilledEvent& evt)
            {
                Spark::ModuleLog::Info(context, "{}",
                                       "[RPG] Entity killed: " + std::to_string(evt.entityId) + " by " +
                                           std::to_string(evt.killerId) + " (" + evt.cause + ")");
            }));

        // Time of day changed: update NPC schedules (shops close at night, guard shifts)
        m_eventHandles.push_back(eventBus->Subscribe<Spark::TimeOfDayChangedEvent>(
            [context = m_context](const Spark::TimeOfDayChangedEvent& evt)
            {
                // Night time: close shops, switch guard patrols
                if (evt.currentHour >= 20.0f || evt.currentHour < 6.0f)
                {
                    Spark::ModuleLog::Info(context, "[RPG] Night time — shops closing, guards on night shift");
                }
                // Dawn: reopen shops, day guards on duty
                else if (evt.currentHour >= 6.0f && evt.previousHour < 6.0f)
                {
                    Spark::ModuleLog::Info(context, "[RPG] Dawn — shops opening, day guards on duty");
                }
            }));

        // Weather changed: log for combat modifier awareness
        m_eventHandles.push_back(eventBus->Subscribe<Spark::WeatherChangedEvent>(
            [context = m_context](const Spark::WeatherChangedEvent& evt)
            {
                Spark::ModuleLog::Info(context, "{}",
                                       "[RPG] Weather changed to type " + std::to_string(evt.newType) +
                                           " (intensity=" + std::to_string(evt.intensity) + ")");
            }));

        Spark::ModuleLog::Info(m_context, "RPG subscribed to 4 engine events");
        Spark::ModuleLog::Info(m_context, "[RPG] Subscribed to 4 engine events");
    }

} // namespace RPG
