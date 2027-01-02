/**
 * @file OWEngineSystems.cpp
 * @brief Wires open world gameplay into engine subsystems
 *
 * Provides versioned gameplay persistence, wildlife behavior trees, cinematic sequences,
 * biome-driven weather/time rules, dynamic music, and event subscriptions.
 */

#include "OWEngineSystems.h"
#include "Enums/OpenWorldEnums.h"

#include <Spark/BehaviorTree.h>
#include <Spark/EventSystem.h>
#include <Spark/IMusicService.h>
#include <Spark/ISaveService.h>
#include <Spark/ISequenceService.h>
#include <Spark/IWeatherService.h>
#include <Spark/ModuleLog.h>
#include <Spark/NativeDiagnostics.h>

#include <cmath>
#include <format>
#include <iterator>

#include "Persistence/OWPersistence.inl"

namespace OpenWorld
{

    OWEngineSystems::~OWEngineSystems()
    {
        if (m_initialized)
        {
            Shutdown();
        }
    }

    bool OWEngineSystems::Initialize(Spark::IEngineContext* context)
    {
        if (!context || m_initialized)
        {
            return false;
        }

        m_context = context;

        ConfigurePersistence();
        RegisterBehaviorTrees();
        RegisterCinematicSequences();
        SetupWeatherAndTimeOfDay();
        RegisterMusicTracks();
        SubscribeToEvents();

        m_initialized = true;
        if (m_player)
        {
            m_frontier.Open(m_context->GetTemplateSceneService(), *m_player, m_context->IsHeadless(), m_context);
        }
        Spark::ModuleLog::Info(m_context, "Open world engine systems integration initialized (6 subsystems)");
        Spark::ModuleLog::Info(m_context, "[OpenWorld] Engine systems wired (6 subsystems)");
        return true;
    }

    void OWEngineSystems::BindGameState(OWPlayerSystem& player, OWExplorationSystem& exploration,
                                        OWGatheringSystem& gathering, OWSettlementSystem& settlements,
                                        OWWildlifeSystem& wildlife, OWDynamicEventSystem& events)
    {
        m_player = &player;
        m_exploration = &exploration;
        m_gathering = &gathering;
        m_settlements = &settlements;
        m_wildlife = &wildlife;
        m_events = &events;
        if (m_initialized)
        {
            m_frontier.Open(m_context->GetTemplateSceneService(), player, m_context->IsHeadless(), m_context);
        }
    }

    void OWEngineSystems::Update(float deltaTime)
    {
        if (!m_initialized || !m_player || !std::isfinite(deltaTime) || deltaTime <= 0)
        {
            return;
        }

        if (m_context->IsHeadless())
        {
            m_frontier.Close();
            return;
        }
        if (m_frontier.IsOpen())
        {
            m_frontier.Update(*m_player, deltaTime);
        }
        else if (m_context->GetWorld())
        {
            m_frontier.Open(m_context->GetTemplateSceneService(), *m_player, m_context->IsHeadless(), m_context);
        }
    }

    namespace
    {
        // SDK builds without per-tree retirement rely on AIIntegratedSystem::Shutdown. Use only host-built
        // trees so neither the templates nor their clones retain module code in that interval.
        template <class Bridge>
        void RetireTrees(Spark::IEngineContext* context, const std::vector<std::string_view>& names)
        {
            if (names.empty())
            {
                return;
            }
            auto* ai = context->GetAI();
            if (!ai)
            {
                return;
            }
            if constexpr (requires { Bridge::UnregisterBehaviorTree(ai, names.front()); })
            {
                for (auto name : names)
                {
                    Bridge::UnregisterBehaviorTree(ai, name);
                }
            }
            else
            {
                Spark::ModuleLog::Info(context, "[OpenWorld] Host AI shutdown owns behavior retirement");
            }
        }
    } // namespace

    void OWEngineSystems::Shutdown()
    {
        if (!m_initialized)
        {
            return;
        }

        m_frontier.Close();
        RetireTrees<Spark::NativeDiagnostics>(m_context, m_registeredTrees);
        m_registeredTrees.clear();
        Spark::ModuleLog::Info(m_context, "[OpenWorld] Engine systems shut down");
        m_eventHandles.clear();
        m_context = nullptr;
        m_player = nullptr;
        m_exploration = nullptr;
        m_gathering = nullptr;
        m_settlements = nullptr;
        m_wildlife = nullptr;
        m_events = nullptr;
        m_initialized = false;
    }

    // =========================================================================
    // AI / Behavior Trees
    // =========================================================================

    void OWEngineSystems::RegisterBehaviorTrees()
    {
        auto* aiSystem = m_context->GetAI();
        if (!aiSystem)
        {
            return;
        }

        using namespace Spark::AI;
        const auto registerTree = [this, aiSystem](std::string_view name, auto factory, const auto&... args)
        {
            if (factory(aiSystem, name, args...))
            {
                m_registeredTrees.push_back(name);
            }
            else
            {
                Spark::ModuleLog::Warn(m_context, "[OpenWorld] Failed to register {}", name);
            }
        };

        // Herbivore: graze, flee from threats, herd movement
        {
            constexpr float route[][3]{{0, 0, 0}, {20, 0, 10}, {-10, 0, 20}};
            registerTree("ow_herbivore", Spark::NativeDiagnostics::RegisterPatrolBehaviorTree, route, std::size(route));
        }

        // Predator: stalk, chase, attack, retreat when wounded
        {
            AIAgentConfig predatorConfig;
            predatorConfig.detectionRange = 40.0f;
            predatorConfig.attackRange = 5.0f;
            predatorConfig.moveSpeed = 7.0f;
            predatorConfig.accuracy = 0.8f;
            predatorConfig.reactionTime = 0.15f;
            registerTree("ow_predator", Spark::NativeDiagnostics::RegisterCombatBehaviorTree, predatorConfig);
        }

        // Settlement guard: patrol route, investigate, defend
        {
            AIAgentConfig guardConfig;
            guardConfig.detectionRange = 30.0f;
            guardConfig.attackRange = 10.0f;
            guardConfig.moveSpeed = 4.0f;
            guardConfig.accuracy = 0.7f;
            guardConfig.reactionTime = 0.3f;
            registerTree("ow_guard", Spark::NativeDiagnostics::RegisterCombatBehaviorTree, guardConfig);
        }

        // Merchant: stand at post, greet players
        {
            constexpr float post[]{0, 0, 0};
            registerTree("ow_merchant", Spark::NativeDiagnostics::RegisterGuardBehaviorTree, post, 5.0f);
        }

        // Bandit: aggressive patrol, ambush tactics
        {
            AIAgentConfig banditConfig;
            banditConfig.detectionRange = 35.0f;
            banditConfig.attackRange = 12.0f;
            banditConfig.moveSpeed = 5.5f;
            banditConfig.accuracy = 0.6f;
            banditConfig.reactionTime = 0.2f;
            banditConfig.canUseCover = true;
            registerTree("ow_bandit", Spark::NativeDiagnostics::RegisterCombatBehaviorTree, banditConfig);
        }

        Spark::ModuleLog::Info(m_context, "[OpenWorld] Registered {} behavior trees", m_registeredTrees.size());
    }

    // =========================================================================
    // Cinematic Sequences
    // =========================================================================

    void OWEngineSystems::RegisterCinematicSequences()
    {
        auto* cinematic = m_context->GetSequenceService();
        if (!cinematic)
        {
            return;
        }

        using namespace Spark::Cinematic;

        // Opening: dawn breaks over the Emerald Meadows
        {
            SequenceDefinition seq;
            seq.name = "ow_opening";

            seq.cameraTrack = "opening_camera";
            seq.cameras.push_back({0.0f, {0.0f, 80.0f, -500.0f}, {0.0f, 0.0f, 0.0f}, 65.0f, 0.0f});
            seq.cameras.push_back({4.0f, {0.0f, 40.0f, -200.0f}, {0.0f, 5.0f, 100.0f}, 55.0f, 0.0f});
            seq.cameras.push_back({8.0f, {50.0f, 15.0f, -50.0f}, {0.0f, 5.0f, 0.0f}, 50.0f, 0.0f});
            seq.cameras.push_back({12.0f, {0.0f, 8.0f, 0.0f}, {0.0f, 5.0f, 10.0f}, 60.0f, 0.0f});

            seq.subtitleTrack = "opening_subs";
            seq.subtitles.push_back({1.0f, 4.0f, "The world stretches before you, vast and uncharted.", "Narrator"});
            seq.subtitles.push_back({5.0f, 8.0f, "Every horizon holds a secret. Every path, a choice.", "Narrator"});
            seq.subtitles.push_back({9.0f, 12.0f, "Your journey begins in the Emerald Meadows.", "Narrator"});

            seq.fadeTrack = "opening_fade";
            seq.fades.push_back({0.0f, 1.0f, {0.0f, 0.0f, 0.0f}});
            seq.fades.push_back({1.5f, 0.0f, {0.0f, 0.0f, 0.0f}});
            seq.fades.push_back({11.0f, 0.0f, {0.0f, 0.0f, 0.0f}});
            seq.fades.push_back({12.0f, 0.0f, {0.0f, 0.0f, 0.0f}});

            seq.eventTrack = "opening_events";
            seq.events.push_back({0.5f, "ow_play_music", "meadow_dawn"});
            seq.events.push_back({12.0f, "ow_enable_input", ""});
            cinematic->RegisterSequence(seq);
        }

        // Dragon sighting event cinematic
        {
            SequenceDefinition seq;
            seq.name = "ow_dragon_sighting";

            seq.cameraTrack = "dragon_camera";
            seq.cameras.push_back({0.0f, {0.0f, 10.0f, 0.0f}, {100.0f, 50.0f, 200.0f}, 70.0f, 0.0f});
            seq.cameras.push_back({3.0f, {0.0f, 15.0f, 0.0f}, {200.0f, 80.0f, 100.0f}, 60.0f, 0.0f});
            seq.cameras.push_back({6.0f, {0.0f, 10.0f, 0.0f}, {300.0f, 100.0f, -50.0f}, 50.0f, 0.0f});

            seq.subtitleTrack = "dragon_subs";
            seq.subtitles.push_back({1.0f, 3.0f, "A shadow passes overhead...", ""});
            seq.subtitles.push_back({3.5f, 6.0f, "The ancient dragon circles the peaks, watching.", "Narrator"});

            seq.eventTrack = "dragon_events";
            seq.events.push_back({0.0f, "ow_play_music", "dragon_theme"});
            seq.events.push_back({6.0f, "ow_resume_gameplay", ""});
            cinematic->RegisterSequence(seq);
        }

        Spark::ModuleLog::Info(m_context, "[OpenWorld] Registered 2 cinematic sequences");
    }

    // =========================================================================
    // Weather / Time of Day
    // =========================================================================

    void OWEngineSystems::SetupWeatherAndTimeOfDay()
    {
        auto* weather = m_context ? m_context->GetWeatherService() : nullptr;
        auto* timeOfDay = m_context ? m_context->GetTemplateSceneService() : nullptr;

        // Start at dawn with clear weather
        if (weather)
        {
            weather->SetWeather(Spark::WeatherPreset::Clear, 0.0f, 0.0f);
        }

        if (timeOfDay)
        {
            timeOfDay->SetTimeOfDay(6.0f);              // 6:00 AM — dawn
            timeOfDay->SetTimeOfDayScale(40.0f, false); // 1 real second = 40 game seconds (~36 min day cycle)
        }

        Spark::ModuleLog::Info(m_context, "[OpenWorld] Weather and time configured (6:00 AM dawn, clear)");
    }

    std::string OWEngineSystems::SetWeather(const std::string& weatherName)
    {
        if (weatherName.empty())
        {
            return "Usage: ow_weather <clear|cloudy|rain|snow|fog|storm>";
        }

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
        else if (weatherName == "cloudy")
        {
            type = Spark::WeatherPreset::Cloudy;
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
            return "Unknown weather: " + weatherName;
        }

        if (!weather->SetWeather(type, -1.0f, 5.0f))
        {
            return "Weather change rejected";
        }
        return "Weather set to " + weatherName + " (5s transition)";
    }

    std::string OWEngineSystems::SetTime(float hour)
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
        const int minutes = static_cast<int>(timeOfDay->GetTimeOfDay() * 60.0f);
        return std::format("Time set to {:02}:{:02}", minutes / 60, minutes % 60);
    }

    std::string OWEngineSystems::GetWeatherStatus() const
    {
        auto* weather = m_context ? m_context->GetWeatherService() : nullptr;
        if (!weather)
        {
            return "Weather system not available";
        }

        if (auto* scene = m_context->GetTemplateSceneService())
        {
            return std::string(scene->GetCurrentWeatherName());
        }
        return "Weather active";
    }

    std::string OWEngineSystems::GetAbilitySummary() const
    {
        return "Open world uses survival mechanics instead of ability systems";
    }

    // =========================================================================
    // Music
    // =========================================================================

    void OWEngineSystems::RegisterMusicTracks()
    {
        auto* music = Spark::NativeDiagnostics::ResolveMusicService(m_context);
        if (!music)
        {
            return;
        }

        // Exploration tracks per biome
        music->RegisterTrack(
            {"meadow_dawn", "Assets/Audio/OpenWorld/Music/ow_meadow_dawn.wav", 80.0f, 0.0f, -1.0f, true, ""});
        music->RegisterTrack(
            {"forest_depths", "Assets/Audio/OpenWorld/Music/ow_forest.wav", 70.0f, 0.0f, -1.0f, true, ""});
        music->RegisterTrack(
            {"mountain_winds", "Assets/Audio/OpenWorld/Music/ow_mountain.wav", 65.0f, 0.0f, -1.0f, true, ""});
        music->RegisterTrack(
            {"desert_heat", "Assets/Audio/OpenWorld/Music/ow_desert.wav", 75.0f, 0.0f, -1.0f, true, ""});
        music->RegisterTrack(
            {"tundra_silence", "Assets/Audio/OpenWorld/Music/ow_tundra.wav", 55.0f, 0.0f, -1.0f, true, ""});
        music->RegisterTrack(
            {"coastal_breeze", "Assets/Audio/OpenWorld/Music/ow_coast.wav", 85.0f, 0.0f, -1.0f, true, ""});

        // Action / event tracks
        music->RegisterTrack(
            {"combat_tension", "Assets/Audio/OpenWorld/Music/ow_combat.wav", 120.0f, 0.0f, -1.0f, true, ""});
        music->RegisterTrack(
            {"dragon_theme", "Assets/Audio/OpenWorld/Music/ow_dragon.wav", 140.0f, 0.0f, -1.0f, false, ""});

        // Settlement / safe area
        music->RegisterTrack(
            {"village_hearth", "Assets/Audio/OpenWorld/Music/ow_village.wav", 90.0f, 0.0f, -1.0f, true, ""});

        // Dynamic music state
        Spark::Audio::DynamicMusicState dynamicState;
        dynamicState.explorationTrack = "meadow_dawn";
        dynamicState.lowThreatTrack = "forest_depths";
        dynamicState.combatTrack = "combat_tension";
        dynamicState.bossFightTrack = "dragon_theme";
        dynamicState.transitionDuration = 3.0f;
        music->SetDynamicMusicState(dynamicState);

        Spark::ModuleLog::Info(m_context, "[OpenWorld] Registered 9 music tracks with dynamic transitions");
    }

    // =========================================================================
    // Event Bus
    // =========================================================================

    void OWEngineSystems::SubscribeToEvents()
    {
        auto* eventBus = m_context->GetEventBus();
        if (!eventBus)
        {
            return;
        }

        // Weather changes affect survival (temperature, visibility)
        m_eventHandles.push_back(eventBus->Subscribe<Spark::WeatherChangedEvent>(
            [context = m_context](const Spark::WeatherChangedEvent& evt)
            {
                Spark::ModuleLog::Info(context, "{}",
                                       "[OpenWorld] Weather changed to type " + std::to_string(evt.newType) +
                                           " (intensity=" + std::to_string(evt.intensity) + ")");
            }));

        // Time of day transitions (dawn/dusk affect wildlife behavior)
        m_eventHandles.push_back(eventBus->Subscribe<Spark::TimeOfDayChangedEvent>(
            [context = m_context](const Spark::TimeOfDayChangedEvent& evt)
            {
                if (evt.currentHour >= 6.0f && evt.previousHour < 6.0f)
                {
                    Spark::ModuleLog::Info(context, "[OpenWorld] Dawn — diurnal wildlife active, nocturnal retreating");
                }
                else if (evt.currentHour >= 20.0f && evt.previousHour < 20.0f)
                {
                    Spark::ModuleLog::Info(context,
                                           "[OpenWorld] Dusk — nocturnal predators emerging, increased danger");
                }
            }));

        // Entity killed (quest/hunting tracking)
        m_eventHandles.push_back(eventBus->Subscribe<Spark::EntityKilledEvent>(
            [context = m_context](const Spark::EntityKilledEvent& evt)
            {
                Spark::ModuleLog::Info(context, "{}",
                                       "[OpenWorld] Entity killed: " + std::to_string(evt.entityId) + " (" + evt.cause +
                                           ")");
            }));

        Spark::ModuleLog::Info(m_context, "Open world subscribed to 3 engine events");
        Spark::ModuleLog::Info(m_context, "[OpenWorld] Subscribed to 3 engine events");
    }

} // namespace OpenWorld
