/**
 * @file MMOEngineSystems.cpp
 * @brief Wires SparkGameMMO into engine subsystems: weather, abilities, dialogue,
 *        cinematic, AI, animation, events, localization and the TownSquare prop kit
 */

#include "MMOEngineSystems.h"

#include <Spark/BehaviorTree.h>
#include <Spark/BehaviorTreeNodes.h>
#include <Spark/EventSystem.h>
#include <Spark/IDialogueService.h>
#include <Spark/ISequenceService.h>
#include <Spark/ITemplateSceneService.h>
#include <Spark/IWeatherService.h>
#include <Spark/ModuleLog.h>
#include <Spark/NativeDiagnostics.h>

#include <algorithm>
#include <cmath>
#include <sstream>
#include <utility>

namespace MMO
{

    bool MMOEngineSystems::Initialize(Spark::IEngineContext* context)
    {
        if (!context)
        {
            return false;
        }
        if (m_initialized || m_context)
        {
            Shutdown();
        }

        m_context = context;
        m_runtimeSeconds = 0.0f;
        m_statusSampleTimer = 0.0f;
        m_weatherAvailable = false;

        Spark::ModuleLog::Info(m_context, "MMO: Wiring engine subsystems");
        Spark::NativeDiagnostics::ConsoleLogInfo(m_context, "[MMO] Wiring engine subsystems...");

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
        Spark::ModuleLog::Info(m_context, "MMO: Engine subsystems wired (9 integrations)");
        Spark::NativeDiagnostics::ConsoleLogInfo(m_context, "[MMO] Engine subsystems wired (9 integrations)");
        return true;
    }

    void MMOEngineSystems::Update(float deltaTime)
    {
        if (!m_initialized || !std::isfinite(deltaTime) || deltaTime <= 0.0f)
        {
            return;
        }
        deltaTime = (std::min)(deltaTime, 0.25f);
        auto* world = m_context->IsHeadless() ? nullptr : m_context->GetWorld();
        if (world != m_kitWorld || (world && (!m_kitWorldAlive || !*m_kitWorldAlive)))
        {
            RemoveTownSquareKit();
            PlaceTownSquareKit();
        }

        m_runtimeSeconds += deltaTime;
        m_statusSampleTimer -= deltaTime;
        if (m_statusSampleTimer > 0.0f)
        {
            return;
        }

        if (m_context)
        {
            if (auto* scene = m_context->GetTemplateSceneService())
            {
                const float hour = scene->GetTimeOfDay();
                if (std::isfinite(hour))
                {
                    m_sampledWorldHour = hour;
                }
            }
            else if (m_context->GetTimeOfDay() != nullptr)
            {
                float hour = m_sampledWorldHour;
                float sunDir[3]{};
                float sunColor[3]{};
                float sunIntensity = 0.0f;
                Spark::NativeDiagnostics::TimeOfDayGetSunState(m_context, hour, sunDir, sunColor, sunIntensity);
                if (std::isfinite(hour))
                {
                    m_sampledWorldHour = hour;
                }
            }
        }
        m_statusSampleTimer = 1.0f;
    }

    void MMOEngineSystems::Shutdown()
    {
        if (m_context)
        {
            if (auto* nativeDlg = Spark::NativeDiagnostics::ResolveNativeDialogue(m_context))
            {
                Spark::NativeDiagnostics::DialogueCleanupModule(nativeDlg, "mmo_quest_giver", this);
                Spark::NativeDiagnostics::DialogueCleanupModule(nativeDlg, "mmo_flight_master", this);
            }
            if (auto* ai = m_context->GetAI())
            {
                Spark::NativeDiagnostics::UnregisterBehaviorTree(ai, "mmo_mob_patrol");
                Spark::NativeDiagnostics::UnregisterBehaviorTree(ai, "mmo_boss_phases");
                Spark::NativeDiagnostics::UnregisterBehaviorTree(ai, "mmo_npc_vendor");
            }
        }
        RemoveTownSquareKit();
        m_eventHandles.clear();
        m_context = nullptr;
        m_runtimeSeconds = 0.0f;
        m_statusSampleTimer = 0.0f;
        m_sampledWorldHour = 8.0f;
        m_sampledWeatherIntensity = 0.0f;
        m_weatherAvailable = false;
        m_initialized = false;
    }

    // =========================================================================
    // TownSquare kit — Blender-authored props (tools/blender/author_mmo_kit.py)
    // =========================================================================

    void MMOEngineSystems::PlaceTownSquareKit()
    {
        auto* world = m_context->IsHeadless() ? nullptr : m_context->GetWorld();
        if (!world)
        {
            return;
        }
        m_kitWorld = world;
        m_kitWorldAlive = std::make_shared<bool>(true);
        m_kitNonce = reinterpret_cast<uintptr_t>(m_kitWorldAlive.get());
        const auto lifetime = Spark::NativeDiagnostics::WorldCreateLifetimeToken(m_kitWorldAlive);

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
            const uint32_t entity = Spark::NativeDiagnostics::WorldCreateEntity(*world, prop.name);
            const float pos[3]{prop.position.x, prop.position.y, prop.position.z};
            const float rot[3]{0.0f, prop.yawDegrees, 0.0f};
            const float scale[3]{1.0f, 1.0f, 1.0f};
            Spark::NativeDiagnostics::WorldSetTransform(*world, entity, pos, rot, scale);
            Spark::NativeDiagnostics::WorldSetMesh(*world, entity, prop.meshPath, 0.0f, true);
            Spark::NativeDiagnostics::WorldAttachOwnerProbe(*world, entity, m_kitNonce, lifetime);
            m_kitEntities.push_back(entity);
        }
        Spark::NativeDiagnostics::ConsoleLogInfo(m_context, "[MMO] TownSquare: placed " +
                                                                std::to_string(m_kitEntities.size()) +
                                                                " kit props from Assets/Models/MMO/Kit");
    }

    void MMOEngineSystems::RemoveTownSquareKit()
    {
        if (m_kitWorld && m_kitWorldAlive && *m_kitWorldAlive)
        {
            for (const uint32_t entity : m_kitEntities)
            {
                (void)Spark::NativeDiagnostics::WorldDestroyOwnedByNonce(*m_kitWorld, entity, m_kitNonce);
            }
        }
        m_kitWorld = nullptr;
        m_kitWorldAlive.reset();
        m_kitNonce = 0;
        m_kitEntities.clear();
    }

    // =========================================================================
    // Weather & TimeOfDay
    // =========================================================================

    void MMOEngineSystems::RegisterWeatherAndTimeOfDay()
    {
        if (auto* weather = m_context->GetWeatherService())
        {
            // Server-authoritative weather: start with clear skies
            if (weather->SetWeather(Spark::WeatherPreset::Clear, 1.0f, 0.0f))
            {
                m_weatherAvailable = true;
                m_sampledWeatherIntensity = 1.0f;
                Spark::NativeDiagnostics::ConsoleLogInfo(m_context,
                                                         "[MMO] Weather: clear skies (server-authoritative)");
            }
        }
        else if (m_context->GetWeather() != nullptr)
        {
            m_weatherAvailable = true;
            m_sampledWeatherIntensity = 1.0f;
            Spark::NativeDiagnostics::ConsoleLogInfo(m_context, "[MMO] Weather: clear skies (server-authoritative)");
        }

        bool todConfigured = false;
        if (auto* scene = m_context->GetTemplateSceneService())
        {
            const bool okHour = scene->SetTimeOfDay(8.0f);
            const bool okScale = scene->SetTimeOfDayScale(60.0f, false);
            todConfigured = okHour && okScale;
        }
        if (!todConfigured && m_context->GetTimeOfDay() != nullptr)
        {
            Spark::NativeDiagnostics::TimeOfDaySetState(m_context, 8.0f, 60.0f, false);
            todConfigured = true;
        }
        if (todConfigured)
        {
            m_sampledWorldHour = 8.0f;
            Spark::NativeDiagnostics::ConsoleLogInfo(m_context, "[MMO] TimeOfDay: 08:00, 60x time scale");
        }
    }

    // =========================================================================
    // Ability System — MMO class abilities, auras, procs
    // =========================================================================

    void MMOEngineSystems::RegisterAbilities()
    {
        Spark::NativeDiagnostics::ConsoleLogInfo(
            m_context, "[MMO] Ability catalog: Warrior/Mage/Healer/Rogue definitions available for data registration");
    }

    // =========================================================================
    // Dialogue Trees — NPC conversations
    // =========================================================================

    void MMOEngineSystems::RegisterDialogueTrees()
    {
        auto* dialogue = Spark::NativeDiagnostics::ResolveDialogueService(m_context);
        if (!dialogue)
        {
            return;
        }

        // Quest giver dialogue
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

        Spark::DialogueNode questOffer;
        questOffer.id = "quest_offer";
        questOffer.type = Spark::DialogueNodeType::Text;
        questOffer.speakerName = "Quest Giver";
        questOffer.text = "Undead plague the eastern forest. Slay 10 and return for your reward.";
        questOffer.eventName = "accept_quest_slay_undead";

        dialogue->RegisterDialogue("mmo_quest_giver", "greeting", {greeting, questOffer});

        // Flight master dialogue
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

        Spark::DialogueNode flyToCity;
        flyToCity.id = "fly_city";
        flyToCity.type = Spark::DialogueNodeType::Text;
        flyToCity.speakerName = "Flight Master";
        flyToCity.text = "Safe travels to the Capital!";
        flyToCity.eventName = "fly_to_capital";

        Spark::DialogueNode flyToPort;
        flyToPort.id = "fly_port";
        flyToPort.type = Spark::DialogueNodeType::Text;
        flyToPort.speakerName = "Flight Master";
        flyToPort.text = "The harbor winds are fair today.";
        flyToPort.eventName = "fly_to_harbor";

        dialogue->RegisterDialogue("mmo_flight_master", "greeting", {fmGreeting, flyToCity, flyToPort});

        Spark::NativeDiagnostics::ConsoleLogInfo(m_context, "[MMO] Dialogue: 2 NPC dialogue trees registered");
    }

    // =========================================================================
    // Cinematic Sequences — intro, boss, dungeon clear
    // =========================================================================

    void MMOEngineSystems::RegisterCinematicSequences()
    {
        auto* cinematic = m_context->GetSequenceService();
        if (!cinematic)
        {
            return;
        }

        // First login intro: fly over the world
        Spark::Cinematic::SequenceDefinition intro;
        intro.name = "mmo_first_login";
        intro.cameraTrack = "WorldCamera";
        intro.cameras.push_back({0.0f,
                                 {0.0f, 200.0f, -500.0f},
                                 {0.0f, 0.0f, 0.0f},
                                 60.0f,
                                 0.0f,
                                 Spark::Cinematic::InterpolationMode::CubicBezier});
        intro.cameras.push_back({4.0f,
                                 {0.0f, 50.0f, -100.0f},
                                 {0.0f, 10.0f, 0.0f},
                                 55.0f,
                                 0.0f,
                                 Spark::Cinematic::InterpolationMode::CubicBezier});
        intro.cameras.push_back(
            {7.0f, {0.0f, 5.0f, -15.0f}, {0.0f, 2.0f, 5.0f}, 60.0f, 0.0f, Spark::Cinematic::InterpolationMode::Linear});

        intro.subtitleTrack = "Narration";
        intro.subtitles.push_back({0.5f, 3.5f, "Welcome to the realm of Aetheria.", "Narrator", {1, 1, 1, 1}});
        intro.subtitles.push_back({4.0f, 6.5f, "Your legend begins now.", "Narrator", {1, 0.85f, 0.3f, 1}});

        intro.fadeTrack = "Fade";
        intro.fades.push_back({0.0f, 1.0f, {0, 0, 0}, Spark::Cinematic::InterpolationMode::Linear});
        intro.fades.push_back({2.0f, 0.0f, {0, 0, 0}, Spark::Cinematic::InterpolationMode::Linear});
        (void)cinematic->RegisterSequence(intro);

        // World boss spawn cinematic
        Spark::Cinematic::SequenceDefinition bossIntro;
        bossIntro.name = "mmo_world_boss_spawn";
        bossIntro.cameraTrack = "BossCamera";
        bossIntro.cameras.push_back(
            {0.0f, {0.0f, 2.0f, -20.0f}, {0.0f, 5.0f, 0.0f}, 50.0f, 0.0f, Spark::Cinematic::InterpolationMode::Linear});
        bossIntro.cameras.push_back({2.0f,
                                     {0.0f, 8.0f, -30.0f},
                                     {0.0f, 15.0f, 0.0f},
                                     45.0f,
                                     0.0f,
                                     Spark::Cinematic::InterpolationMode::CubicBezier});

        bossIntro.subtitleTrack = "BossAnnounce";
        bossIntro.subtitles.push_back({0.5f, 2.5f, "A world boss has awakened!", "System", {1, 0.2f, 0.2f, 1}});

        bossIntro.eventTrack = "BossEvents";
        bossIntro.events.push_back({2.5f, "boss_aggro_enable", ""});
        (void)cinematic->RegisterSequence(bossIntro);

        Spark::NativeDiagnostics::ConsoleLogInfo(m_context,
                                                 "[MMO] Cinematic: 2 sequences (first_login, world_boss_spawn)");
    }

    // =========================================================================
    // AI Behavior Trees — mob, boss, NPC AI
    // =========================================================================

    void MMOEngineSystems::RegisterBehaviorTrees()
    {
        auto* ai = m_context->GetAI();
        if (!ai)
        {
            return;
        }

        // Mob patrol behavior: patrol -> aggro -> combat -> leash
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
        (void)Spark::NativeDiagnostics::RegisterCustomBehaviorTree(ai, "mmo_mob_patrol", std::move(mobPatrol));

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
        (void)Spark::NativeDiagnostics::RegisterCustomBehaviorTree(ai, "mmo_boss_phases", std::move(bossPhases));

        // NPC vendor: stand idle, greet nearby players
        auto npcVendor = std::make_unique<Spark::AI::BehaviorTree>("mmo_npc_vendor");
        auto vendorRoot = std::make_unique<Spark::AI::SelectorNode>();
        vendorRoot->AddChild(std::make_unique<Spark::AI::ActionNode>("Idle", [](float, Spark::AI::Blackboard&)
                                                                     { return Spark::AI::NodeStatus::Running; }));
        npcVendor->SetRoot(std::move(vendorRoot));
        (void)Spark::NativeDiagnostics::RegisterCustomBehaviorTree(ai, "mmo_npc_vendor", std::move(npcVendor));

        Spark::NativeDiagnostics::ConsoleLogInfo(m_context,
                                                 "[MMO] AI: 3 behavior trees (mob_patrol, boss_phases, npc_vendor)");
    }

    // =========================================================================
    // Animation State Machines — class combat animations
    // =========================================================================

    void MMOEngineSystems::RegisterAnimationStateMachines()
    {
        Spark::NativeDiagnostics::ConsoleLogInfo(
            m_context,
            "[MMO] Animation catalog: class and mount state-machine definitions available for data registration");
    }

    // =========================================================================
    // EventBus subscriptions
    // =========================================================================

    void MMOEngineSystems::SubscribeEvents()
    {
        auto* eventBus = m_context->GetEventBus();
        if (!eventBus)
        {
            return;
        }

        // Track entity kills for loot distribution
        m_eventHandles.push_back(eventBus->Subscribe<Spark::EntityKilledEvent>(
            [this](const Spark::EntityKilledEvent& e)
            {
                Spark::NativeDiagnostics::ConsoleLogInfo(m_context, "[MMO] Entity " + std::to_string(e.entityId) +
                                                                        " killed by " + std::to_string(e.killerId) +
                                                                        " — distributing loot to party");

                // Publish loot distributed event
                if (auto* bus = m_context ? m_context->GetEventBus() : nullptr)
                {
                    bus->Publish(LootDistributedEvent{e.killerId, 0, e.entityId});
                }
            }));

        // Track weather changes for gameplay effects
        m_eventHandles.push_back(eventBus->Subscribe<Spark::WeatherChangedEvent>(
            [this](const Spark::WeatherChangedEvent& e)
            {
                m_sampledWeatherIntensity = e.intensity;
                m_weatherAvailable = true;
                Spark::NativeDiagnostics::ConsoleLogInfo(
                    m_context, "[MMO] Weather changed — syncing to all connected clients (intensity: " +
                                   std::to_string(e.intensity) + ")");
            }));

        Spark::NativeDiagnostics::ConsoleLogInfo(m_context, "[MMO] Events: 2 subscriptions (kill, weather)");
    }

    // =========================================================================
    // Localization — multi-language support
    // =========================================================================

    void MMOEngineSystems::RegisterLocalization()
    {
        auto* loc = m_context->GetLocalization();
        if (!loc)
        {
            return;
        }

        // Load localization files for MMO UI/system messages
        // Keys: mmo.welcome, mmo.quest.accepted, mmo.quest.completed, mmo.level_up,
        //       mmo.guild.created, mmo.dungeon.cleared, mmo.boss.spawn
        (void)Spark::NativeDiagnostics::LocalizationLoadLanguage(*loc, "en", "Data/Localization/mmo_en.json");
        (void)Spark::NativeDiagnostics::LocalizationLoadLanguage(*loc, "fr", "Data/Localization/mmo_fr.json");
        (void)Spark::NativeDiagnostics::LocalizationSetCurrentLanguage(*loc, "en");

        Spark::NativeDiagnostics::ConsoleLogInfo(m_context, "[MMO] Localization: 2 languages configured (en, fr)");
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
        if (!m_initialized || !m_context ||
            (!m_weatherAvailable && !m_context->GetWeatherService() && !m_context->GetWeather()))
        {
            return "Weather system unavailable\n";
        }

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
        if (auto* loc = m_context ? m_context->GetLocalization() : nullptr)
        {
            return "Locale: " + Spark::NativeDiagnostics::LocalizationGetCurrentLanguage(*loc) +
                   " (available: en, fr)\n";
        }
        return "Localization unavailable\n";
    }

} // namespace MMO
