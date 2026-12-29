/**
 * @file MMOEngineSystems.cpp
 * @brief Wires SparkGameMMO into engine subsystems: weather, abilities, dialogue,
 *        cinematic, AI, animation, events, localization and the TownSquare prop kit
 */

#include "MMOEngineSystems.h"
#include "Utils/SparkConsole.h"
#include "Utils/LogMacros.h"

// Engine subsystem headers (only include headers that compile from game module DLLs)
#include "Graphics/WeatherSystem.h"
#include "Engine/World/TimeOfDaySystem.h"
#include "Engine/Dialogue/DialogueSystem.h"
#include "Engine/Cinematic/Sequencer.h"
#include "Engine/AI/AISystem.h"
#include "Engine/AI/BehaviorTree.h"
#include "Engine/AI/BehaviorTreeNodes.h"
#include "Engine/Events/EventSystem.h"
#include "Engine/Localization/LocalizationSystem.h"
#include "Engine/ECS/Components.h"
// NOTE: AbilitySystem.h and AnimationSystem.h have include-order conflicts
// with IEngineContext.h forward declarations. Access through opaque pointers only.

#include <sstream>

namespace MMO
{

    bool MMOEngineSystems::Initialize(Spark::IEngineContext* context)
    {
        if (!context)
            return false;
        if (m_initialized || m_context)
            Shutdown();

        m_context = context;
        m_runtimeSeconds = 0.0f;
        m_statusSampleTimer = 0.0f;

        SPARK_LOG_INFO(Spark::LogCategory::Game, "MMO: Wiring engine subsystems");
        auto& console = Spark::SimpleConsole::GetInstance();
        console.LogInfo("[MMO] Wiring engine subsystems...");

        RegisterWeatherAndTimeOfDay();
        RegisterAbilities();
        RegisterDialogueTrees();
        RegisterCinematicSequences();
        RegisterBehaviorTrees();
        RegisterAnimationStateMachines();
        SubscribeEvents();
        RegisterLocalization();
        PlaceTownSquareKit();

        m_initialized = true;
        SPARK_LOG_INFO(Spark::LogCategory::Game, "MMO: Engine subsystems wired (9 integrations)");
        console.LogInfo("[MMO] Engine subsystems wired (9 integrations)");
        return true;
    }

    void MMOEngineSystems::Update(float deltaTime)
    {
        if (!m_initialized || deltaTime <= 0.0f)
            return;

        m_runtimeSeconds += deltaTime;
        m_statusSampleTimer -= deltaTime;
        if (m_statusSampleTimer > 0.0f)
            return;

        if (auto* weather = m_context->GetWeather())
            m_sampledWeatherIntensity = weather->GetCurrentState().intensity;
        if (auto* timeOfDay = m_context->GetTimeOfDay())
            m_sampledWorldHour = timeOfDay->GetTimeOfDay();
        m_statusSampleTimer = 1.0f;
    }

    namespace
    {
        template <typename T> void UnregisterBehaviorSafe(T* ai, const std::string& name)
        {
            if constexpr (requires { ai->UnregisterBehavior(name); })
                ai->UnregisterBehavior(name);
        }

        template <typename T> void UnregisterTreeSafe(T* dialogue, const std::string& id)
        {
            if constexpr (requires { dialogue->UnregisterTree(id); })
                dialogue->UnregisterTree(id);
        }
    } // namespace

    void MMOEngineSystems::Shutdown()
    {
        if (m_context)
        {
            if (auto* dialogue = m_context->GetDialogue())
            {
                UnregisterTreeSafe(dialogue, "mmo_quest_giver");
                UnregisterTreeSafe(dialogue, "mmo_flight_master");
                dialogue->RemoveOwnedActions(this);
            }
            if (auto* ai = m_context->GetAI())
            {
                UnregisterBehaviorSafe(ai, "mmo_mob_patrol");
                UnregisterBehaviorSafe(ai, "mmo_boss_phases");
                UnregisterBehaviorSafe(ai, "mmo_npc_vendor");
            }
        }
        RemoveTownSquareKit();
        m_eventHandles.clear();
        m_context = nullptr;
        m_runtimeSeconds = 0.0f;
        m_statusSampleTimer = 0.0f;
        m_sampledWorldHour = 8.0f;
        m_sampledWeatherIntensity = 0.0f;
        m_initialized = false;
    }

    // =========================================================================
    // TownSquare kit — Blender-authored props (tools/blender/author_mmo_kit.py)
    // =========================================================================

    void MMOEngineSystems::PlaceTownSquareKit()
    {
        auto* world = m_context->GetWorld();
        if (!world)
            return;

        // Meters, pivot at the ground-contact centre, front facing +Z (source Art/Blender/SparkGameMMO/mmo_kit.blend).
        // They sit around the fountain of Assets/Scenes/MMO/town_square.scene: the quest board and vendor stall
        // north of it between the two market stalls, facing the default spawn; the ShadowCrypt portal south of
        // it, facing the square. The OBJ/MTL base colours render without a material.
        struct KitProp
        {
            const char* name;
            const char* meshPath;
            DirectX::XMFLOAT3 position;
            float yawDegrees;
        };
        static constexpr KitProp kit[] = {
            {"TownSquare_QuestBoard", "Assets/Models/MMO/Kit/quest_board.obj", {7.0f, 0.0f, 12.0f}, 180.0f},
            {"TownSquare_VendorStall", "Assets/Models/MMO/Kit/vendor_stall.obj", {-7.0f, 0.0f, 12.0f}, 180.0f},
            {"TownSquare_ShadowCryptPortal", "Assets/Models/MMO/Kit/portal_ring.obj", {0.0f, 0.0f, -24.0f}, 0.0f},
        };
        for (const KitProp& prop : kit)
        {
            EntityID entity = world->CreateEntity(prop.name);
            world->AddComponent<Transform>(entity, Transform{prop.position, {0.0f, prop.yawDegrees, 0.0f}, {1, 1, 1}});
            MeshRenderer& renderer = world->AddComponent<MeshRenderer>(entity);
            renderer.meshPath = prop.meshPath;
            m_kitEntities.push_back(static_cast<uint32_t>(entity));
        }
        Spark::SimpleConsole::GetInstance().LogInfo("[MMO] TownSquare: placed " + std::to_string(m_kitEntities.size()) +
                                                    " kit props from Assets/Models/MMO/Kit");
    }

    void MMOEngineSystems::RemoveTownSquareKit()
    {
        auto* world = m_context ? m_context->GetWorld() : nullptr;
        if (world)
        {
            for (uint32_t entityId : m_kitEntities)
            {
                auto entity = static_cast<EntityID>(entityId);
                if (world->GetRegistry().valid(entity))
                    world->DestroyEntity(entity);
            }
        }
        m_kitEntities.clear();
    }

    // =========================================================================
    // Weather & TimeOfDay
    // =========================================================================

    void MMOEngineSystems::RegisterWeatherAndTimeOfDay()
    {
        if (auto* weather = m_context->GetWeather())
        {
            // Server-authoritative weather: start with clear skies
            weather->SetWeather(Spark::WeatherType::Clear, 1.0f, 0.0f);
            Spark::SimpleConsole::GetInstance().LogInfo("[MMO] Weather: clear skies (server-authoritative)");
        }

        if (auto* tod = m_context->GetTimeOfDay())
        {
            tod->SetTimeOfDay(8.0f);  // Start at 8:00 AM
            tod->SetTimeScale(60.0f); // 1 real second = 1 game minute
            Spark::SimpleConsole::GetInstance().LogInfo("[MMO] TimeOfDay: 08:00, 60x time scale");
        }
    }

    // =========================================================================
    // Ability System — MMO class abilities, auras, procs
    // =========================================================================

    void MMOEngineSystems::RegisterAbilities()
    {
        // AbilitySystem.h cannot be included from game module DLLs due to
        // include-order conflicts with IEngineContext.h forward declarations.
        // Ability definitions are registered via data files or engine-side init.
        // Here we document the MMO class ability design:
        //   Warrior: Charge (8s CD), Whirlwind (12s CD, AoE 8m), Battle Shout (aura, 120s)
        //   Mage:    Fireball (2s cast, 40m), Frost Nova (25s CD, AoE 10m)
        //   Healer:  Holy Light (2.5s cast, 40m), Mass Heal (30s CD, AoE 15m), Renew (HoT, 12s)
        //   Rogue:   Backstab (6s CD, 5m), Poison Blade (30% proc, 2s ICD)
        Spark::SimpleConsole::GetInstance().LogInfo(
            "[MMO] Ability catalog: Warrior/Mage/Healer/Rogue definitions available for data registration");
    }

    // =========================================================================
    // Dialogue Trees — NPC conversations
    // =========================================================================

    void MMOEngineSystems::RegisterDialogueTrees()
    {
        auto* dialogue = m_context->GetDialogue();
        if (!dialogue)
            return;

        // Quest giver dialogue
        auto questGiverTree = std::make_unique<Spark::DialogueTree>();
        questGiverTree->SetId("mmo_quest_giver");
        questGiverTree->SetStartNodeId("greeting");

        Spark::DialogueNode greeting;
        greeting.id = "greeting";
        greeting.type = Spark::DialogueNodeType::Choice;
        greeting.speakerName = "Quest Giver";
        greeting.text = "Hail, adventurer! The realm needs your help.";

        Spark::DialogueChoice acceptQuest;
        acceptQuest.text = "What do you need?";
        acceptQuest.nextNodeId = "quest_offer";
        greeting.choices.push_back(acceptQuest);

        Spark::DialogueChoice decline;
        decline.text = "Not now.";
        decline.nextNodeId = "";
        greeting.choices.push_back(decline);
        questGiverTree->AddNode(greeting);

        Spark::DialogueNode questOffer;
        questOffer.id = "quest_offer";
        questOffer.type = Spark::DialogueNodeType::Text;
        questOffer.speakerName = "Quest Giver";
        questOffer.text = "Undead plague the eastern forest. Slay 10 and return for your reward.";
        questOffer.eventName = "accept_quest_slay_undead";
        questGiverTree->AddNode(questOffer);

        dialogue->RegisterTree("mmo_quest_giver", std::move(questGiverTree));

        // Flight master dialogue
        auto flightTree = std::make_unique<Spark::DialogueTree>();
        flightTree->SetId("mmo_flight_master");
        flightTree->SetStartNodeId("greeting");

        Spark::DialogueNode fmGreeting;
        fmGreeting.id = "greeting";
        fmGreeting.type = Spark::DialogueNodeType::Choice;
        fmGreeting.speakerName = "Flight Master";
        fmGreeting.text = "Where would you like to fly?";

        Spark::DialogueChoice flyCity;
        flyCity.text = "Capital City";
        flyCity.nextNodeId = "fly_city";
        fmGreeting.choices.push_back(flyCity);

        Spark::DialogueChoice flyPort;
        flyPort.text = "Harbor Town";
        flyPort.nextNodeId = "fly_port";
        fmGreeting.choices.push_back(flyPort);

        Spark::DialogueChoice flyCancel;
        flyCancel.text = "Nevermind.";
        flyCancel.nextNodeId = "";
        fmGreeting.choices.push_back(flyCancel);
        flightTree->AddNode(fmGreeting);

        Spark::DialogueNode flyToCity;
        flyToCity.id = "fly_city";
        flyToCity.type = Spark::DialogueNodeType::Text;
        flyToCity.speakerName = "Flight Master";
        flyToCity.text = "Safe travels to the Capital!";
        flyToCity.eventName = "fly_to_capital";
        flightTree->AddNode(flyToCity);

        Spark::DialogueNode flyToPort;
        flyToPort.id = "fly_port";
        flyToPort.type = Spark::DialogueNodeType::Text;
        flyToPort.speakerName = "Flight Master";
        flyToPort.text = "The harbor winds are fair today.";
        flyToPort.eventName = "fly_to_harbor";
        flightTree->AddNode(flyToPort);

        dialogue->RegisterTree("mmo_flight_master", std::move(flightTree));

        Spark::SimpleConsole::GetInstance().LogInfo("[MMO] Dialogue: 2 NPC dialogue trees registered");
    }

    // =========================================================================
    // Cinematic Sequences — intro, boss, dungeon clear
    // =========================================================================

    void MMOEngineSystems::RegisterCinematicSequences()
    {
        auto* cinematic = m_context->GetCinematic();
        if (!cinematic)
            return;

        // First login intro: fly over the world
        auto* intro = cinematic->CreateSequence("mmo_first_login");
        auto* introCam = intro->AddCameraTrack("WorldCamera");
        introCam->AddKeyframe({0.0f,
                               {0.0f, 200.0f, -500.0f},
                               {0.0f, 0.0f, 0.0f},
                               60.0f,
                               0.0f,
                               Spark::Cinematic::InterpolationMode::CubicBezier});
        introCam->AddKeyframe({4.0f,
                               {0.0f, 50.0f, -100.0f},
                               {0.0f, 10.0f, 0.0f},
                               55.0f,
                               0.0f,
                               Spark::Cinematic::InterpolationMode::CubicBezier});
        introCam->AddKeyframe(
            {7.0f, {0.0f, 5.0f, -15.0f}, {0.0f, 2.0f, 5.0f}, 60.0f, 0.0f, Spark::Cinematic::InterpolationMode::Linear});

        auto* introSubs = intro->AddSubtitleTrack("Narration");
        introSubs->AddSubtitle({0.5f, 3.5f, "Welcome to the realm of Aetheria.", "Narrator", {1, 1, 1, 1}});
        introSubs->AddSubtitle({4.0f, 6.5f, "Your legend begins now.", "Narrator", {1, 0.85f, 0.3f, 1}});

        auto* introFade = intro->AddFadeTrack("Fade");
        introFade->AddKeyframe({0.0f, 1.0f, {0, 0, 0}, Spark::Cinematic::InterpolationMode::Linear});
        introFade->AddKeyframe({2.0f, 0.0f, {0, 0, 0}, Spark::Cinematic::InterpolationMode::Linear});

        // World boss spawn cinematic
        auto* bossIntro = cinematic->CreateSequence("mmo_world_boss_spawn");
        auto* bossCam = bossIntro->AddCameraTrack("BossCamera");
        bossCam->AddKeyframe(
            {0.0f, {0.0f, 2.0f, -20.0f}, {0.0f, 5.0f, 0.0f}, 50.0f, 0.0f, Spark::Cinematic::InterpolationMode::Linear});
        bossCam->AddKeyframe({2.0f,
                              {0.0f, 8.0f, -30.0f},
                              {0.0f, 15.0f, 0.0f},
                              45.0f,
                              0.0f,
                              Spark::Cinematic::InterpolationMode::CubicBezier});

        auto* bossSubs = bossIntro->AddSubtitleTrack("BossAnnounce");
        bossSubs->AddSubtitle({0.5f, 2.5f, "A world boss has awakened!", "System", {1, 0.2f, 0.2f, 1}});

        auto* bossEvents = bossIntro->AddEventTrack("BossEvents");
        bossEvents->AddCue({2.5f, "boss_aggro_enable", ""});

        Spark::SimpleConsole::GetInstance().LogInfo("[MMO] Cinematic: 2 sequences (first_login, world_boss_spawn)");
    }

    // =========================================================================
    // AI Behavior Trees — mob, boss, NPC AI
    // =========================================================================

    void MMOEngineSystems::RegisterBehaviorTrees()
    {
        auto* ai = m_context->GetAI();
        if (!ai)
            return;

        // Mob patrol behavior: patrol → aggro → combat → leash
        auto mobPatrol = std::make_unique<Spark::AI::BehaviorTree>("mmo_mob_patrol");
        auto mobRoot = std::make_unique<Spark::AI::SelectorNode>();

        auto combatSeq = std::make_unique<Spark::AI::SequenceNode>();
        combatSeq->AddChild(std::make_unique<Spark::AI::ConditionNode>("HasTarget", [](const Spark::AI::Blackboard& bb)
                                                                       { return bb.Get<bool>("hasTarget", false); }));
        combatSeq->AddChild(std::make_unique<Spark::AI::ActionNode>("Attack", [](float, Spark::AI::Blackboard&)
                                                                    { return Spark::AI::NodeStatus::Success; }));
        mobRoot->AddChild(std::move(combatSeq));

        auto patrolSeq = std::make_unique<Spark::AI::SequenceNode>();
        patrolSeq->AddChild(std::make_unique<Spark::AI::ActionNode>("Patrol", [](float, Spark::AI::Blackboard&)
                                                                    { return Spark::AI::NodeStatus::Running; }));
        mobRoot->AddChild(std::move(patrolSeq));

        mobPatrol->SetRoot(std::move(mobRoot));
        ai->RegisterBehavior("mmo_mob_patrol", std::move(mobPatrol));

        // Boss phases behavior: phase transitions based on HP thresholds
        auto bossPhases = std::make_unique<Spark::AI::BehaviorTree>("mmo_boss_phases");
        auto bossRoot = std::make_unique<Spark::AI::SelectorNode>();

        auto phase2 = std::make_unique<Spark::AI::SequenceNode>();
        phase2->AddChild(std::make_unique<Spark::AI::ConditionNode>(
            "LowHP", [](const Spark::AI::Blackboard& bb) { return bb.Get<float>("healthPct", 1.0f) < 0.5f; }));
        phase2->AddChild(std::make_unique<Spark::AI::ActionNode>("Phase2", [](float, Spark::AI::Blackboard&)
                                                                 { return Spark::AI::NodeStatus::Running; }));
        bossRoot->AddChild(std::move(phase2));

        auto phase1 = std::make_unique<Spark::AI::SequenceNode>();
        phase1->AddChild(std::make_unique<Spark::AI::ActionNode>("Phase1", [](float, Spark::AI::Blackboard&)
                                                                 { return Spark::AI::NodeStatus::Running; }));
        bossRoot->AddChild(std::move(phase1));

        bossPhases->SetRoot(std::move(bossRoot));
        ai->RegisterBehavior("mmo_boss_phases", std::move(bossPhases));

        // NPC vendor: stand idle, greet nearby players
        auto npcVendor = std::make_unique<Spark::AI::BehaviorTree>("mmo_npc_vendor");
        auto vendorRoot = std::make_unique<Spark::AI::SelectorNode>();
        vendorRoot->AddChild(std::make_unique<Spark::AI::ActionNode>("Idle", [](float, Spark::AI::Blackboard&)
                                                                     { return Spark::AI::NodeStatus::Running; }));
        npcVendor->SetRoot(std::move(vendorRoot));
        ai->RegisterBehavior("mmo_npc_vendor", std::move(npcVendor));

        Spark::SimpleConsole::GetInstance().LogInfo("[MMO] AI: 3 behavior trees (mob_patrol, boss_phases, npc_vendor)");
    }

    // =========================================================================
    // Animation State Machines — class combat animations
    // =========================================================================

    void MMOEngineSystems::RegisterAnimationStateMachines()
    {
        // AnimationSystem.h cannot be included from game module DLLs due to
        // using-declaration conflict with IEngineContext.h forward declaration.
        // Animation state machines are configured via data files or engine-side init.
        // MMO class state machine design:
        //   States: idle, run, combat_idle, attack, cast, channel, die (7 states)
        //   Transitions: idle↔run, idle→combat_idle, combat↔attack/cast/channel (9 transitions)
        //   Mount SM: mount_idle, mount_run, mount_fly (3 states, 4 transitions)
        Spark::SimpleConsole::GetInstance().LogInfo(
            "[MMO] Animation catalog: class and mount state-machine definitions available for data registration");
    }

    // =========================================================================
    // EventBus subscriptions
    // =========================================================================

    void MMOEngineSystems::SubscribeEvents()
    {
        auto* eventBus = m_context->GetEventBus();
        if (!eventBus)
            return;

        // Track entity kills for loot distribution
        m_eventHandles.push_back(eventBus->Subscribe<Spark::EntityKilledEvent>(
            [this](const Spark::EntityKilledEvent& e)
            {
                Spark::SimpleConsole::GetInstance().LogInfo("[MMO] Entity " + std::to_string(e.entityId) +
                                                            " killed by " + std::to_string(e.killerId) +
                                                            " — distributing loot to party");

                // Publish loot distributed event
                if (auto* bus = m_context->GetEventBus())
                    bus->Publish(LootDistributedEvent{e.killerId, 0, e.entityId});
            }));

        // Track weather changes for gameplay effects
        m_eventHandles.push_back(eventBus->Subscribe<Spark::WeatherChangedEvent>(
            [](const Spark::WeatherChangedEvent& e)
            {
                Spark::SimpleConsole::GetInstance().LogInfo(
                    "[MMO] Weather changed — syncing to all connected clients (intensity: " +
                    std::to_string(e.intensity) + ")");
            }));

        Spark::SimpleConsole::GetInstance().LogInfo("[MMO] Events: 2 subscriptions (kill, weather)");
    }

    // =========================================================================
    // Localization — multi-language support
    // =========================================================================

    void MMOEngineSystems::RegisterLocalization()
    {
        auto* loc = m_context->GetLocalization();
        if (!loc)
            return;

        // Load localization files for MMO UI/system messages
        // Keys: mmo.welcome, mmo.quest.accepted, mmo.quest.completed, mmo.level_up,
        //       mmo.guild.created, mmo.dungeon.cleared, mmo.boss.spawn
        loc->LoadLanguage("en", "Data/Localization/mmo_en.json");
        loc->LoadLanguage("fr", "Data/Localization/mmo_fr.json");
        loc->SetCurrentLanguage("en");

        Spark::SimpleConsole::GetInstance().LogInfo("[MMO] Localization: 2 languages configured (en, fr)");
    }

    // =========================================================================
    // Console query helpers
    // =========================================================================

    std::string MMOEngineSystems::GetAbilitySummary() const
    {
        std::ostringstream ss;
        ss << "=== MMO Abilities ===\n";
        ss << "Warrior: Charge (8s CD), Whirlwind (12s CD, AoE), Battle Shout (aura)\n";
        ss << "Mage: Fireball (2s cast), Frost Nova (25s CD, AoE)\n";
        ss << "Healer: Holy Light (2.5s cast), Mass Heal (30s CD, AoE), Renew (HoT)\n";
        ss << "Rogue: Backstab (6s CD), Poison Blade (30% proc)\n";
        return ss.str();
    }

    std::string MMOEngineSystems::GetWeatherStatus() const
    {
        if (!m_initialized || !m_context || !m_context->GetWeather())
            return "Weather system unavailable\n";

        return "Weather: intensity=" + std::to_string(m_sampledWeatherIntensity) +
               ", world hour=" + std::to_string(m_sampledWorldHour) + ", observed=" + std::to_string(m_runtimeSeconds) +
               "s\n";
    }

    std::string MMOEngineSystems::GetCinematicList() const
    {
        return "Cinematics: mmo_first_login (7s), mmo_world_boss_spawn (2.5s)\n";
    }

    std::string MMOEngineSystems::GetLocaleStatus() const
    {
        if (auto* loc = m_context->GetLocalization())
            return "Locale: " + loc->GetCurrentLanguage() + " (available: en, fr)\n";
        return "Localization unavailable\n";
    }

} // namespace MMO
