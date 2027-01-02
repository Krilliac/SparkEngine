/**
 * @file ARPGEngineSystems.cpp
 * @brief Implementation of engine system integrations for the ARPG module
 */

#include "ARPGEngineSystems.h"
#include "ARPGAbilityCatalog.h"
#include "Hero/ARPGHeroSystem.h"
#include "Combat/ARPGCombatSystem.h"
#include "Loot/ARPGLootSystem.h"
#include "Dungeon/ARPGDungeonSystem.h"

#include <Spark/BehaviorTree.h>
#include <Spark/EventSystem.h>
#include <Spark/IDestructionService.h>
#include <Spark/IWeatherService.h>
#include <Spark/ModuleLog.h>
#include <Spark/NativeDiagnostics.h>

#if defined(SPARK_HAS_IMGUI) && !__has_include(<imgui.h>)
#undef SPARK_HAS_IMGUI
#endif
#ifdef SPARK_HAS_IMGUI
#include <imgui.h>
#endif

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <utility>

namespace ARPG
{

    namespace
    {
        constexpr const char* IDLE_STATE = "Idle";
        constexpr const char* MOVE_STATE = "Run";
        constexpr const char* ATTACK_STATE = "Attack";
        constexpr const char* CAST_STATE = "Cast";
        constexpr const char* DEATH_STATE = "Die";
    } // namespace

    // =========================================================================
    // Lifecycle
    // =========================================================================

    ARPGEngineSystems::ARPGEngineSystems() = default;

    ARPGEngineSystems::~ARPGEngineSystems()
    {
        Shutdown();
    }

    bool ARPGEngineSystems::Initialize(Spark::IEngineContext* context, ARPGHeroSystem* heroes, ARPGCombatSystem* combat,
                                       ARPGLootSystem* loot, ARPGDungeonSystem* dungeon)
    {
        if (m_context || !context || !heroes || !combat || !loot || !dungeon)
        {
            return false;
        }

        m_context = context;
        m_heroes = heroes;
        m_combat = combat;
        m_loot = loot;
        m_dungeon = dungeon;

        SetupEventSubscriptions();
        SetupDestruction();
        SetupAI();
        SetupAnimation();
        SetupCoroutines();
        SetupAbilities();
        SetupWeather();

        m_initialized = true;
        Spark::ModuleLog::Info(m_context, "ARPG engine systems integration initialized");
        Spark::ModuleLog::Info(m_context, "[ARPG] Engine systems integration initialized");
        return true;
    }

    void ARPGEngineSystems::Update(float deltaTime)
    {
        if (!m_initialized)
        {
            return;
        }

        if (m_heroAnimation && std::isfinite(deltaTime) && deltaTime > 0.0f)
        {
            Spark::NativeDiagnostics::UpdateHeroAnimStateMachine(m_heroAnimation, deltaTime);
        }

        if (!m_actionUsesCoroutine && m_actionTimeRemaining > 0.0f && std::isfinite(deltaTime) && deltaTime > 0.0f)
        {
            m_actionTimeRemaining = std::max(0.0f, m_actionTimeRemaining - deltaTime);
            if (m_actionTimeRemaining <= 0.0f)
            {
                CompleteHeroAction(m_actionGeneration);
            }
        }
    }

    void ARPGEngineSystems::Shutdown()
    {
        // A staged load may fail after installing callbacks but before initialization completes.
        if (!m_context)
        {
            return;
        }

        // RAII handles auto-unsubscribe, but clear explicitly for deterministic order
        m_eventHandles.clear();
        if (m_destruction)
        {
            Spark::NativeDiagnostics::DestructionSetCallback(m_destruction, this, nullptr, nullptr);
            m_destruction = nullptr;
        }
        for (const auto name : m_behaviorTrees)
        {
            Spark::NativeDiagnostics::UnregisterBehaviorTree(m_ai, name);
        }
        m_behaviorTrees.clear();
        m_ai = nullptr;
        m_destructionRegistered = false;

        ++m_actionGeneration;
        if (m_context && !m_actionCoroutineName.empty())
        {
            if (auto* scheduler = m_context->GetCoroutineScheduler())
            {
                Spark::NativeDiagnostics::StopCoroutine(scheduler, m_actionCoroutineName);
            }
        }

        if (m_heroAnimation)
        {
            Spark::NativeDiagnostics::DestroyHeroAnimStateMachine(m_heroAnimation);
            m_heroAnimation = nullptr;
        }
        m_actionCoroutineName.clear();
        m_actionTimeRemaining = 0.0f;
        m_actionUsesCoroutine = false;
        m_hasAnimationBridge = false;
        m_hasAbilityBridge = false;
        m_registeredAbilityCount = 0;
        m_registeredAuraCount = 0;
        m_registeredProcCount = 0;

        m_initialized = false;
        m_heroes = nullptr;
        m_combat = nullptr;
        m_loot = nullptr;
        m_dungeon = nullptr;
        Spark::ModuleLog::Info(m_context, "ARPG engine systems integration shut down");
        Spark::ModuleLog::Info(m_context, "[ARPG] Engine systems integration shut down");
        m_context = nullptr;
    }

    void ARPGEngineSystems::RenderDebugUI()
    {
#ifdef SPARK_HAS_IMGUI
        if (!m_initialized)
        {
            return;
        }

        if (ImGui::TreeNode("ARPG Engine Integration"))
        {
            ImGui::Text("Event subscriptions: %zu", m_eventHandles.size());
            ImGui::Text("Hero animation: %s", GetHeroAnimationState().c_str());
            ImGui::Text("Action recovery: %s", m_actionUsesCoroutine ? "engine coroutine" : "local timer");
            ImGui::Text("Abilities: %u abilities, %u auras, %u proc registered", m_registeredAbilityCount,
                        m_registeredAuraCount, m_registeredProcCount);
            ImGui::Text("Destruction patterns: %s", m_destructionRegistered ? "3 registered" : "unavailable");

            ImGui::TreePop();
        }
#endif
    }

    // =========================================================================
    // EventBus Integration
    // =========================================================================

    void ARPGEngineSystems::SetupEventSubscriptions()
    {
        auto* eventBus = m_context->GetEventBus();
        if (!eventBus)
        {
            return;
        }

        // Route damage events into combat system tracking
        m_eventHandles.push_back(eventBus->Subscribe<Spark::EntityDamagedEvent>(
            [this](const Spark::EntityDamagedEvent& e)
            {
                Spark::ModuleLog::Info(m_context, "{}",
                                       "[ARPG] Entity " + std::to_string(e.entityId) + " took " +
                                           std::to_string(e.damage) + " damage from: " + e.damageSource);
            }));

        // Award XP to heroes on kill and trigger loot drops
        m_eventHandles.push_back(eventBus->Subscribe<Spark::EntityKilledEvent>(
            [this](const Spark::EntityKilledEvent& e)
            {
                if (m_heroes && e.killerId != 0)
                {
                    // Award XP based on killed entity (flat 50 XP per kill for now)
                    m_heroes->GainExperience(e.killerId, 50);
                }

                if (m_loot)
                {
                    // Trigger a loot drop from the killed entity
                    int monsterLevel = 1 + static_cast<int>(m_dungeon ? m_dungeon->GetCurrentFloorNumber() : 0);
                    m_loot->GenerateRandomDrop(monsterLevel, ARPGMonsterRank::Normal);
                }
            }));

        Spark::ModuleLog::Info(m_context, "ARPG EventBus: 2 subscriptions registered");
        Spark::ModuleLog::Info(m_context, "[ARPG] EventBus: 2 subscriptions registered");
    }

    // =========================================================================
    // Destruction System
    // =========================================================================

    void ARPGEngineSystems::SetupDestruction()
    {
        auto* destruction = m_context->GetDestructionService();
        if (!destruction)
        {
            return;
        }

        // Barrel fracture pattern — common dungeon prop
        Spark::FracturePattern barrel;
        barrel.AddPiece({"barrel_top", "barrel_lid_mesh", {0, 0.4f, 0}, 1.5f});
        barrel.AddPiece({"barrel_body", "barrel_body_mesh", {0, 0, 0}, 3.0f});
        barrel.AddPiece({"barrel_base", "barrel_base_mesh", {0, -0.3f, 0}, 2.0f});
        barrel.SetDestructionSound("sfx_barrel_break");
        barrel.SetParticleEffect("fx_wood_splinters");
        destruction->RegisterPattern("arpg_barrel", barrel);

        // Urn fracture pattern — drops loot when broken
        Spark::FracturePattern urn;
        urn.AddPiece({"urn_shard_1", "urn_shard_mesh", {0.2f, 0, 0}, 0.5f});
        urn.AddPiece({"urn_shard_2", "urn_shard_mesh", {-0.2f, 0, 0}, 0.5f});
        urn.AddPiece({"urn_shard_3", "urn_shard_mesh", {0, 0.2f, 0}, 0.5f});
        urn.SetDestructionSound("sfx_pottery_break");
        urn.SetParticleEffect("fx_clay_dust");
        destruction->RegisterPattern("arpg_urn", urn);

        // Destructible wall segment
        Spark::FracturePattern wall;
        wall.AddPiece({"wall_chunk_1", "wall_chunk_mesh", {0, 0.5f, 0}, 8.0f});
        wall.AddPiece({"wall_chunk_2", "wall_chunk_mesh", {0, -0.5f, 0}, 8.0f});
        wall.AddPiece({"wall_rubble", "wall_rubble_mesh", {0, -0.8f, 0}, 12.0f});
        wall.SetDestructionSound("sfx_stone_crumble");
        wall.SetParticleEffect("fx_stone_dust");
        destruction->RegisterPattern("arpg_wall", wall);

        m_destruction = destruction;
        Spark::NativeDiagnostics::DestructionSetCallback(
            destruction, this,
            [](uint32_t, std::string_view patternName, const float[3], void* userData)
            {
                auto* self = static_cast<ARPGEngineSystems*>(userData);
                if (patternName == "arpg_urn" && self->m_loot)
                {
                    const int level = 1 + (self->m_dungeon ? self->m_dungeon->GetCurrentFloorNumber() : 0);
                    self->m_loot->GenerateRandomDrop(level, ARPGMonsterRank::Normal);
                }
            },
            this);
        m_destructionRegistered = true;
        Spark::ModuleLog::Info(m_context, "[ARPG] Destruction: 3 fracture patterns registered");
    }

    // =========================================================================
    // AI / Behavior Trees
    // =========================================================================

    void ARPGEngineSystems::SetupAI()
    {
        auto* ai = m_context->GetAI();
        if (!ai)
        {
            return;
        }

        m_ai = ai;
        m_behaviorTrees.reserve(3);

        // Melee chase behavior — basic monsters rush toward the hero
        Spark::AI::AIAgentConfig meleeConfig;
        meleeConfig.detectionRange = 20.0f;
        meleeConfig.attackRange = 2.0f;
        meleeConfig.meleeRange = 2.0f;
        meleeConfig.moveSpeed = 4.5f;
        meleeConfig.accuracy = 0.8f;
        meleeConfig.reactionTime = 0.4f;
        meleeConfig.canUseCover = false;
        if (Spark::NativeDiagnostics::RegisterCombatBehaviorTree(ai, "arpg_melee_chase", meleeConfig))
        {
            m_behaviorTrees.emplace_back("arpg_melee_chase");
        }

        // Ranged kite behavior — ranged monsters keep distance
        Spark::AI::AIAgentConfig rangedConfig;
        rangedConfig.detectionRange = 35.0f;
        rangedConfig.attackRange = 25.0f;
        rangedConfig.meleeRange = 2.0f;
        rangedConfig.moveSpeed = 3.5f;
        rangedConfig.accuracy = 0.6f;
        rangedConfig.reactionTime = 0.2f;
        rangedConfig.canStrafe = true;
        rangedConfig.canUseCover = true;
        if (Spark::NativeDiagnostics::RegisterCombatBehaviorTree(ai, "arpg_ranged_kite", rangedConfig))
        {
            m_behaviorTrees.emplace_back("arpg_ranged_kite");
        }

        // Boss phases behavior — slower, more deliberate, high detection
        Spark::AI::AIAgentConfig bossConfig;
        bossConfig.detectionRange = 50.0f;
        bossConfig.attackRange = 8.0f;
        bossConfig.meleeRange = 4.0f;
        bossConfig.moveSpeed = 3.0f;
        bossConfig.accuracy = 0.9f;
        bossConfig.reactionTime = 0.1f;
        bossConfig.canStrafe = true;
        bossConfig.canSprint = true;
        bossConfig.canUseCover = false;
        if (Spark::NativeDiagnostics::RegisterCombatBehaviorTree(ai, "arpg_boss_phases", bossConfig))
        {
            m_behaviorTrees.emplace_back("arpg_boss_phases");
        }

        Spark::ModuleLog::Info(m_context, "ARPG AI: 3 behavior trees registered");
        Spark::ModuleLog::Info(m_context, "[ARPG] AI: 3 behavior trees registered");
    }

    // =========================================================================
    // Animation State Machines
    // =========================================================================

    void ARPGEngineSystems::SetupAnimation()
    {
        auto* animation = m_context->GetAnimation();
        m_heroAnimation = Spark::NativeDiagnostics::CreateHeroAnimStateMachine(
            animation, GetActionDuration(ARPGHeroAction::BasicAttack), GetActionDuration(ARPGHeroAction::Cast));
        m_hasAnimationBridge = (animation != nullptr && m_heroAnimation != nullptr);

        Spark::ModuleLog::Info(m_context, "[ARPG] Animation: live hero state machine registered");
    }

    // =========================================================================
    // Coroutines
    // =========================================================================

    void ARPGEngineSystems::SetupCoroutines()
    {
        m_actionCoroutineName =
            "arpg.hero_action_recovery." + std::to_string(static_cast<uint64_t>(reinterpret_cast<uintptr_t>(this)));
        const bool available = m_context->GetCoroutineScheduler() != nullptr;
        Spark::ModuleLog::Info(m_context, "{}",
                               available
                                   ? "[ARPG] Coroutines: hero action recovery connected"
                                   : "[ARPG] Coroutines: scheduler unavailable, using deterministic local recovery");
    }

    // =========================================================================
    // Ability System (Spells, Auras, Procs)
    // =========================================================================

    void ARPGEngineSystems::SetupAbilities()
    {
        auto* abilities = m_context->GetAbilities();
        if (!abilities)
        {
            Spark::ModuleLog::Warn(m_context, "[ARPG] Abilities: engine registry unavailable");
            return;
        }

        ARPGAbilityCatalog::Register(*abilities);

        m_hasAbilityBridge = true;
        m_registeredAbilityCount = 4;
        m_registeredAuraCount = 4;
        m_registeredProcCount = 1;
        Spark::ModuleLog::Info(m_context, "[ARPG] Abilities: 4 abilities, 4 auras, 1 proc registered");
    }

    void ARPGEngineSystems::PlayHeroAction(ARPGHeroAction action)
    {
        if (!m_initialized || !m_heroAnimation)
        {
            return;
        }

        const char* state = IDLE_STATE;
        switch (action)
        {
        case ARPGHeroAction::Idle:
            state = IDLE_STATE;
            break;
        case ARPGHeroAction::Move:
            state = MOVE_STATE;
            break;
        case ARPGHeroAction::BasicAttack:
            state = ATTACK_STATE;
            break;
        case ARPGHeroAction::Cast:
            state = CAST_STATE;
            break;
        case ARPGHeroAction::Death:
            state = DEATH_STATE;
            break;
        }

        ++m_actionGeneration;
        Spark::NativeDiagnostics::ForceHeroAnimState(m_heroAnimation, state);
        m_actionTimeRemaining = GetActionDuration(action);
        m_actionUsesCoroutine = false;

        if (m_context && !m_actionCoroutineName.empty())
        {
            if (auto* scheduler = m_context->GetCoroutineScheduler())
            {
                Spark::NativeDiagnostics::StopCoroutine(scheduler, m_actionCoroutineName);
                if (m_actionTimeRemaining > 0.0f)
                {
                    const uint64_t generation = m_actionGeneration;
                    auto onComplete = [](uint64_t gen, void* userData)
                    {
                        if (auto* self = static_cast<ARPGEngineSystems*>(userData))
                        {
                            self->CompleteHeroAction(gen);
                        }
                    };
                    m_actionUsesCoroutine = Spark::NativeDiagnostics::StartDelayedGenerationCallback(
                        scheduler, m_actionCoroutineName, m_actionTimeRemaining, generation, onComplete, this);
                }
            }
        }
    }

    std::string ARPGEngineSystems::GetHeroAnimationState() const
    {
        return m_heroAnimation ? Spark::NativeDiagnostics::GetHeroAnimCurrentState(m_heroAnimation) : std::string{};
    }

    bool ARPGEngineSystems::IsHeroActionActive() const
    {
        const std::string state = GetHeroAnimationState();
        return state == ATTACK_STATE || state == CAST_STATE;
    }

    void ARPGEngineSystems::CompleteHeroAction(uint64_t generation)
    {
        if (!m_initialized || generation != m_actionGeneration || !m_heroAnimation)
        {
            return;
        }

        Spark::NativeDiagnostics::ForceHeroAnimState(m_heroAnimation, IDLE_STATE);
        m_actionTimeRemaining = 0.0f;
        m_actionUsesCoroutine = false;
    }

    float ARPGEngineSystems::GetActionDuration(ARPGHeroAction action)
    {
        switch (action)
        {
        case ARPGHeroAction::BasicAttack:
            return 0.45f;
        case ARPGHeroAction::Cast:
            return 0.65f;
        default:
            return 0.0f;
        }
    }

    // =========================================================================
    // Weather / Time of Day
    // =========================================================================

    void ARPGEngineSystems::SetupWeather()
    {
        auto* weather = m_context->GetWeatherService();
        if (!weather)
        {
            return;
        }

        // Set default dungeon weather to foggy/dark atmosphere
        weather->SetWeather(Spark::WeatherPreset::Fog, 0.4f, 2.0f);

        Spark::ModuleLog::Info(m_context, "[ARPG] Weather: dungeon atmosphere configured");
    }

} // namespace ARPG
