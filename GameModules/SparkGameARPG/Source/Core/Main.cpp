/**
 * @file Main.cpp
 * @brief SparkGameARPG DLL - IModule implementation and exports
 *
 * Implements the SparkGameARPGModule class and exports the CreateModule/
 * DestroyModule factory functions for the engine's ModuleManager.
 */

#include "SparkGameARPG.h"
#include "ARPGEngineSystems.h"
#include "Hero/ARPGHeroSystem.h"
#include "Combat/ARPGCombatSystem.h"
#include "Loot/ARPGLootSystem.h"
#include "Dungeon/ARPGDungeonSystem.h"
#include "Dungeon/ARPGLandmarks.h"
#include "Skill/ARPGSkillSystem.h"
#include "Monster/ARPGMonsterSystem.h"
#include "Demo/ARPGDemoEncounter.h"
#include "Demo/ARPGActorPresentation.h"
#include "UI/ARPGHud.h"
#include <Spark/IConsole.h>
#include <Spark/ISaveService.h>
#include <Spark/IStateValidation.h>
#include <Spark/ITemplateSceneService.h>
#ifndef SPARK_ARPG_TEST_LIFECYCLE
#include <Spark/ModuleDllMain.h>
#endif
#include <Spark/ModuleLog.h>
#include <Spark/NativeDiagnostics.h>
#include <Spark/NativeInput.h>
#include <cmath>

#if defined(SPARK_HAS_IMGUI) && !__has_include(<imgui.h>)
#undef SPARK_HAS_IMGUI
#endif
#ifdef SPARK_HAS_IMGUI
#include <Spark/UiTheme.h>
#include <imgui.h>
#endif

#include <algorithm>
#include <array>
#include <cstdio>
#include <unordered_map>
#include <string_view>
#include <utility>

// =============================================================================
// Module exports
// =============================================================================

#ifndef SPARK_ARPG_TEST_LIFECYCLE
SPARK_IMPLEMENT_MODULE(SparkGameARPGModule)
#endif

// =============================================================================
// SparkGameARPGModule implementation
// =============================================================================

SparkGameARPGModule::SparkGameARPGModule() = default;

SparkGameARPGModule::~SparkGameARPGModule()
{
    OnUnload();
}

Spark::ModuleInfo SparkGameARPGModule::GetModuleInfo() const
{
    Spark::ModuleInfo info{};
    info.name = "Spark ARPG - Diablo-style Engine Showcase";
    info.version = "1.0.0";
    info.sdkVersion = SPARK_SDK_VERSION;
    info.loadOrder = 1003; // Load after SparkGame, SparkGameMMO, and SparkGameRPG
    return info;
}

bool SparkGameARPGModule::OnLoad(Spark::IEngineContext* context)
{
    if (!context)
    {
        return false;
    }

    if (m_initialized || m_context)
    {
        OnUnload();
    }

    m_context = context;

    Spark::ModuleLog::Info(m_context, "[ARPG] Loading Spark ARPG module...");
    Spark::ModuleLog::Info(m_context, "ARPG module loading — initializing 7 subsystems");

    // Initialize hero system (classes, stats, leveling)
    m_heroSystem = std::make_unique<ARPG::ARPGHeroSystem>();
    if (!m_heroSystem->Initialize(context))
    {
        Spark::ModuleLog::Error(m_context, "[ARPG] Failed to initialize hero system");
        OnUnload();
        return false;
    }

    // Initialize combat system (damage, crits, AoE, DoTs)
    m_combatSystem = std::make_unique<ARPG::ARPGCombatSystem>();
    if (!m_combatSystem->Initialize(context))
    {
        Spark::ModuleLog::Error(m_context, "[ARPG] Failed to initialize combat system");
        OnUnload();
        return false;
    }

    // Initialize loot system (affixes, rarity, item generation)
    m_lootSystem = std::make_unique<ARPG::ARPGLootSystem>();
    if (!m_lootSystem->Initialize(context))
    {
        Spark::ModuleLog::Error(m_context, "[ARPG] Failed to initialize loot system");
        OnUnload();
        return false;
    }

    // Initialize dungeon system (floors, tiers, scaling)
    m_dungeonSystem = std::make_unique<ARPG::ARPGDungeonSystem>();
    if (!m_dungeonSystem->Initialize(context))
    {
        Spark::ModuleLog::Error(m_context, "[ARPG] Failed to initialize dungeon system");
        OnUnload();
        return false;
    }

    // Initialize skill system (skill trees, cooldowns)
    m_skillSystem = std::make_unique<ARPG::ARPGSkillSystem>();
    if (!m_skillSystem->Initialize(context, m_heroSystem.get()))
    {
        Spark::ModuleLog::Error(m_context, "[ARPG] Failed to initialize skill system");
        OnUnload();
        return false;
    }

    // Initialize monster system (templates, spawning, affixes)
    m_monsterSystem = std::make_unique<ARPG::ARPGMonsterSystem>();
    if (!m_monsterSystem->Initialize(context))
    {
        Spark::ModuleLog::Error(m_context, "[ARPG] Failed to initialize monster system");
        OnUnload();
        return false;
    }

    // Wire engine systems into ARPG gameplay (after all subsystems are ready)
    m_engineSystems = std::make_unique<ARPG::ARPGEngineSystems>();
    if (!m_engineSystems->Initialize(context, m_heroSystem.get(), m_combatSystem.get(), m_lootSystem.get(),
                                     m_dungeonSystem.get()))
    {
        Spark::ModuleLog::Error(m_context, "[ARPG] Failed to initialize engine systems integration");
        OnUnload();
        return false;
    }

    m_demoEncounter = std::make_unique<ARPG::ARPGDemoEncounter>();
    if (!m_demoEncounter->Initialize(m_heroSystem.get(), m_combatSystem.get(), m_lootSystem.get(),
                                     m_dungeonSystem.get(), m_skillSystem.get(), m_monsterSystem.get()))
    {
        Spark::ModuleLog::Error(m_context, "[ARPG] Failed to initialize the playable demo encounter");
        OnUnload();
        return false;
    }

    // Give the hero and live monsters bodies in the World (no-op without one, e.g. headless tooling contexts)
    m_actorPresentation = std::make_unique<ARPG::ARPGActorPresentation>();
    if (!m_actorPresentation->Initialize(context, m_demoEncounter.get(), m_monsterSystem.get()))
    {
        Spark::ModuleLog::Error(m_context, "[ARPG] Failed to initialize the hero/monster actor presentation");
        OnUnload();
        return false;
    }

    // Place the dark-slate crypt floor and three-quarter isometric sanctuary camera for live 3D rendering
    EnsureDungeonShowcase();

    // Player HUD on the engine's runtime UI canvas (absent in tooling contexts without a UISystem)
    if (context->GetUI())
    {
        m_hud = std::make_unique<ARPG::ARPGHud>();
        m_hud->Initialize(context->GetUI());
    }

    RegisterConsoleCommands();

    // Configure save directory and register ARPG-specific state validation rules via the public SDK service
    auto* scene = m_context->GetTemplateSceneService();
    if (scene)
    {
        scene->ConfigureSaveSystem("Saves/ARPG", 5);
    }
    const bool stateRulesRegistered =
        scene != nullptr &&
        scene->AddBuiltinStateRule("ARPG.DeadMobTargeting", "ARPG",
                                   static_cast<uint8_t>(Spark::StateViolationSeverity::Error),
                                   Spark::BuiltinStateRuleKind::DeadAIStillHasTarget) &&
        scene->AddBuiltinStateRule("ARPG.StaticBodyDynamic", "ARPG",
                                   static_cast<uint8_t>(Spark::StateViolationSeverity::Warning),
                                   Spark::BuiltinStateRuleKind::DeadDynamicBodyHighSpeed);
    if (!stateRulesRegistered)
    {
        Spark::ModuleLog::Warn(m_context, "[ARPG] Host refused the ARPG state-validation rules");
    }

    m_initialized = true;
    Spark::ModuleLog::Info(m_context, "ARPG module loaded successfully — 7 subsystems active");
    Spark::ModuleLog::Info(m_context, "[ARPG] Spark ARPG module loaded successfully (7 subsystems)");
    Spark::ModuleLog::Info(m_context, "{}",
                           "[ARPG] Classes: " + std::to_string(m_heroSystem->GetClassCount()) +
                               " | Skills: " + std::to_string(m_skillSystem->GetTotalSkillCount()) +
                               " | Monsters: " + std::to_string(m_monsterSystem->GetTemplateCount()) +
                               " | Affixes: " + std::to_string(m_lootSystem->GetAffixPoolSize()) +
                               " | Tiers: " + std::to_string(m_dungeonSystem->GetTierCount()));
    Spark::ModuleLog::Info(m_context, "[ARPG] Playable encounter ready — Space attack, Q skill, R restart");
    return true;
}

void SparkGameARPGModule::OnUnload()
{
    if (!m_initialized && !m_context && !m_heroSystem && !m_combatSystem && !m_lootSystem && !m_dungeonSystem &&
        !m_skillSystem && !m_monsterSystem && !m_engineSystems && !m_demoEncounter && !m_actorPresentation && !m_hud &&
        !m_cryptFloorEntity && !m_mainCameraEntity && m_registeredConsoleCommands.empty())
    {
        return;
    }

    // Validation callbacks belong to this module's category; drop them before unload.
    if (Spark::IStateValidation* stateRules = m_context ? m_context->GetStateValidation() : nullptr)
    {
        stateRules->RemoveRulesByCategory("ARPG");
    }

    UnregisterConsoleCommands();
    Spark::ModuleLog::Info(m_context, "[ARPG] Unloading Spark ARPG module...");
    Spark::ModuleLog::Info(m_context, "ARPG module shutting down");

    DestroyDungeonShowcase();

    if (m_hud)
    {
        m_hud->Shutdown();
        m_hud.reset();
    }
    if (m_actorPresentation)
    {
        m_actorPresentation->Shutdown();
        m_actorPresentation.reset();
    }

    if (m_demoEncounter)
    {
        m_demoEncounter->Shutdown();
        m_demoEncounter.reset();
    }

    // Shutdown engine integrations first (depends on all ARPG subsystems)
    if (m_engineSystems)
    {
        m_engineSystems->Shutdown();
        m_engineSystems.reset();
    }

    // Shutdown in reverse initialization order
    if (m_monsterSystem)
    {
        m_monsterSystem->Shutdown();
        m_monsterSystem.reset();
    }
    if (m_skillSystem)
    {
        m_skillSystem->Shutdown();
        m_skillSystem.reset();
    }
    if (m_dungeonSystem)
    {
        m_dungeonSystem->Shutdown();
        m_dungeonSystem.reset();
    }
    if (m_lootSystem)
    {
        m_lootSystem->Shutdown();
        m_lootSystem.reset();
    }
    if (m_combatSystem)
    {
        m_combatSystem->Shutdown();
        m_combatSystem.reset();
    }
    if (m_heroSystem)
    {
        m_heroSystem->Shutdown();
        m_heroSystem.reset();
    }

    Spark::ModuleLog::Info(m_context, "ARPG module unloaded");
    Spark::ModuleLog::Info(m_context, "[ARPG] Spark ARPG module unloaded");
    m_context = nullptr;
    m_initialized = false;
    m_paused = false;
    m_attackHeld = false;
    m_skillHeld = false;
    m_restartHeld = false;
}

void SparkGameARPGModule::OnUpdate(float deltaTime)
{
    if (!m_initialized || m_paused || !std::isfinite(deltaTime) || deltaTime <= 0.0f)
    {
        return;
    }

    constexpr float kMaxFrameDeltaSeconds = 0.25f;
    const float clampedDelta = (std::min)(deltaTime, kMaxFrameDeltaSeconds);

    ::World* world = m_context ? m_context->GetWorld() : nullptr;
    if (world != m_sceneOwner.WorldIfAlive() || !m_cryptFloorEntity || !m_sceneOwner.Owns(*m_cryptFloorEntity) ||
        !m_mainCameraEntity || !world || m_context->IsHeadless() ||
        !Spark::NativeDiagnostics::WorldHasCamera(*world, *m_mainCameraEntity) ||
        (m_ownsMainCamera && !m_sceneOwner.Owns(*m_mainCameraEntity)))
    {
        EnsureDungeonShowcase();
    }

    m_heroSystem->Update(clampedDelta);
    m_combatSystem->Update(clampedDelta);
    m_skillSystem->Update(clampedDelta);
    m_dungeonSystem->Update(clampedDelta);
    m_demoEncounter->Update();
    m_monsterSystem->Update(clampedDelta);
    m_engineSystems->Update(clampedDelta);
    UpdateDemoInput();
    // Last, so the World reflects this frame's attacks, kills, spawns and any console-driven restart or load.
    m_actorPresentation->SyncActors();
    // The HUD is a projection of the authoritative state, so a load or restart shows up on the next frame.
    if (m_hud)
    {
        m_hud->Apply(ARPG::BuildHudModel(*m_demoEncounter, *m_dungeonSystem, *m_skillSystem));
    }
}

void SparkGameARPGModule::OnFixedUpdate(float fixedDeltaTime)
{
    if (!m_initialized || m_paused || !std::isfinite(fixedDeltaTime) || fixedDeltaTime <= 0.0f)
    {
        return;
    }

    constexpr float kMaxFrameDeltaSeconds = 0.25f;
    const float clampedDelta = (std::min)(fixedDeltaTime, kMaxFrameDeltaSeconds);
    m_combatSystem->FixedUpdate(clampedDelta);
}

void SparkGameARPGModule::OnRender()
{
    if (!m_initialized)
    {
        return;
    }
}

void SparkGameARPGModule::OnResize(int width, int height)
{
    if (!m_initialized || width <= 0 || height <= 0)
    {
        return;
    }
}

void SparkGameARPGModule::OnPause()
{
    m_paused = true;
}

void SparkGameARPGModule::OnResume()
{
    m_paused = false;
}

void SparkGameARPGModule::OnImGui()
{
    if (!m_initialized)
    {
        return;
    }

#ifdef SPARK_HAS_IMGUI
    using Spark::Ui::Sdk::UiRole;

    float uiScale = 1.0f;
    if (const auto* block = Spark::Ui::Sdk::Runtime(); block != nullptr && block->scale > 0.0f)
    {
        uiScale = block->scale;
    }
    const auto px = [uiScale](float logical) { return logical * uiScale; };
    const auto packCol = [](uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) -> ImVec4
    {
        const ImU32 u = (static_cast<ImU32>(a) << IM_COL32_A_SHIFT) | (static_cast<ImU32>(b) << IM_COL32_B_SHIFT) |
                        (static_cast<ImU32>(g) << IM_COL32_G_SHIFT) | (static_cast<ImU32>(r) << IM_COL32_R_SHIFT);
        return ImGui::ColorConvertU32ToFloat4(u);
    };

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    if (vp)
    {
        ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + px(16.0f), vp->WorkPos.y + px(16.0f)), ImGuiCond_FirstUseEver);
        const ImVec2 initSz(px(520.0f), px(570.0f));
        ImGui::SetNextWindowSize(initSz, ImGuiCond_FirstUseEver);
    }

    if (ImGui::Begin("Spark ARPG — Action Combat & Loot HUD"))
    {
        const ImVec4 accentCol =
            ImGui::ColorConvertU32ToFloat4(Spark::Ui::Sdk::Color(UiRole::Accent, Spark::Ui::Sdk::kFallbackWarning));
        const ImVec4 okCol =
            ImGui::ColorConvertU32ToFloat4(Spark::Ui::Sdk::Color(UiRole::Success, Spark::Ui::Sdk::kFallbackSuccess));
        const ImVec4 warnCol =
            ImGui::ColorConvertU32ToFloat4(Spark::Ui::Sdk::Color(UiRole::Warning, Spark::Ui::Sdk::kFallbackWarning));
        const ImVec4 errCol =
            ImGui::ColorConvertU32ToFloat4(Spark::Ui::Sdk::Color(UiRole::Error, Spark::Ui::Sdk::kFallbackError));
        const ImVec4 manaCol = packCol(72, 165, 255);

        const auto rarityColor = [&](ARPG::ARPGItemRarity rarity) -> ImVec4
        {
            switch (rarity)
            {
            case ARPG::ARPGItemRarity::Magic:
                return packCol(105, 165, 255);
            case ARPG::ARPGItemRarity::Rare:
                return warnCol;
            case ARPG::ARPGItemRarity::Legendary:
                return accentCol;
            case ARPG::ARPGItemRarity::Set:
                return okCol;
            case ARPG::ARPGItemRarity::Unique:
                return packCol(225, 165, 255);
            default:
                return ImGui::ColorConvertU32ToFloat4(
                    Spark::Ui::Sdk::Color(UiRole::Text, Spark::Ui::Sdk::kFallbackSuccess));
            }
        };
        const auto rarityName = [](ARPG::ARPGItemRarity rarity) -> const char*
        {
            switch (rarity)
            {
            case ARPG::ARPGItemRarity::Magic:
                return "Magic";
            case ARPG::ARPGItemRarity::Rare:
                return "Rare";
            case ARPG::ARPGItemRarity::Legendary:
                return "Legendary";
            case ARPG::ARPGItemRarity::Set:
                return "Set";
            case ARPG::ARPGItemRarity::Unique:
                return "Unique";
            default:
                return "Normal";
            }
        };
        const auto affixLabel = [](ARPG::ChampionAffix affix) -> const char*
        {
            switch (affix)
            {
            case ARPG::ChampionAffix::ExtraFast:
                return "Extra Fast";
            case ARPG::ChampionAffix::FireEnchanted:
                return "Fire Enchanted";
            case ARPG::ChampionAffix::LightningEnchanted:
                return "Lightning";
            case ARPG::ChampionAffix::Frozen:
                return "Frozen";
            case ARPG::ChampionAffix::Teleporter:
                return "Teleporter";
            case ARPG::ChampionAffix::Vampiric:
                return "Vampiric";
            case ARPG::ChampionAffix::Plagued:
                return "Plagued";
            case ARPG::ChampionAffix::Shielding:
                return "Shielding";
            case ARPG::ChampionAffix::Arcane:
                return "Arcane";
            case ARPG::ChampionAffix::Molten:
                return "Molten";
            default:
                return "Affix";
            }
        };

        if (m_demoEncounter && m_dungeonSystem && m_skillSystem)
        {
            const auto& encState = m_demoEncounter->GetState();
            const ARPG::HeroData* hero = m_demoEncounter->GetHero();
            const ARPG::MonsterData* target = m_demoEncounter->GetTarget();
            const int floor = m_dungeonSystem->GetCurrentFloorNumber();

            // --- Dungeon Floor & Target Monster Nameplate ---
            ImGui::TextColored(accentCol, "CRYPT FLOOR %d / %d", floor, ARPG::ARPGDemoEncounter::RunGoalFloor);
            ImGui::SameLine();
            ImGui::Text("  |  Floor Kills %u / %u  |  Total Slain %u", encState.killsOnFloor,
                        m_demoEncounter->GetFloorGoal(), encState.totalKills);
            const auto slots = ARPG::ARPGDemoEncounter::MaxCarriedLoot - encState.collectedLoot.size();
            if (slots == 0)
            {
                ImGui::TextColored(warnCol, "Pack full - new drops will be left behind");
            }
            else
            {
                ImGui::TextColored(okCol, "Free loot slots: %zu", slots);
            }

            if (encState.runComplete)
            {
                ImGui::TextColored(okCol, "*** DUNGEON CLEARED — Floor %d Boss Defeated! ***", floor);
            }
            else if (target)
            {
                const bool isBoss = target->rank == ARPG::ARPGMonsterRank::Boss;
                ImGui::TextColored(isBoss ? errCol : warnCol, "%s [%s] Lv%d", target->name.c_str(),
                                   ARPG::GetMonsterRankName(target->rank), target->level);
                if (!target->affixes.empty())
                {
                    std::string affixes;
                    for (const auto af : target->affixes)
                    {
                        if (!affixes.empty())
                        {
                            affixes += "  *  ";
                        }
                        affixes += affixLabel(af);
                    }
                    ImGui::TextDisabled("%s", affixes.c_str());
                }
                const float tFrac =
                    target->maxHealth > 0.0f ? std::clamp(target->health / target->maxHealth, 0.0f, 1.0f) : 0.0f;
                char tHp[64];
                std::snprintf(tHp, sizeof(tHp), "%s — %.0f / %.0f HP", target->name.c_str(), target->health,
                              target->maxHealth);
                const ImVec2 bossBarSz(px(460.0f), px(20.0f));
                ImGui::PushStyleColor(ImGuiCol_PlotHistogram, errCol);
                ImGui::ProgressBar(tFrac, bossBarSz, tHp);
                ImGui::PopStyleColor();
            }

            if (encState.lastDamage > 0.0f)
            {
                ImGui::TextColored(okCol, "Last Hit: %.0f dmg (%s)  |  Anim: %s", encState.lastDamage,
                                   encState.lastAttackWasSkill ? "Skill Cast" : "Weapon Cleave",
                                   m_engineSystems ? m_engineSystems->GetHeroAnimationState().c_str() : "Idle");
            }

            ImGui::Separator();

            // --- Hero Vitals, XP & Attributes ---
            if (hero)
            {
                const auto* classDef = m_heroSystem ? m_heroSystem->GetClassDef(hero->heroClass) : nullptr;
                ImGui::TextColored(accentCol, "%s — %s Lv%d", hero->name.c_str(),
                                   classDef ? classDef->name.c_str() : "Hero", hero->level);
                const ImVec2 orbBarSz(px(222.0f), px(16.0f));
                const float hpFrac =
                    hero->maxHealth > 0.0f ? std::clamp(hero->health / hero->maxHealth, 0.0f, 1.0f) : 0.0f;
                char hTxt[48];
                std::snprintf(hTxt, sizeof(hTxt), "LIFE %.0f / %.0f", hero->health, hero->maxHealth);
                ImGui::PushStyleColor(ImGuiCol_PlotHistogram, errCol);
                ImGui::ProgressBar(hpFrac, orbBarSz, hTxt);
                ImGui::PopStyleColor();
                ImGui::SameLine();

                const float mpFrac = hero->maxMana > 0.0f ? std::clamp(hero->mana / hero->maxMana, 0.0f, 1.0f) : 0.0f;
                char mTxt[48];
                std::snprintf(mTxt, sizeof(mTxt), "MANA %.0f / %.0f", hero->mana, hero->maxMana);
                ImGui::PushStyleColor(ImGuiCol_PlotHistogram, manaCol);
                ImGui::ProgressBar(mpFrac, orbBarSz, mTxt);
                ImGui::PopStyleColor();

                const float xpFrac =
                    hero->xpToNextLevel > 0
                        ? std::clamp(static_cast<float>(hero->experience) / static_cast<float>(hero->xpToNextLevel),
                                     0.0f, 1.0f)
                        : 0.0f;
                char xTxt[64];
                std::snprintf(xTxt, sizeof(xTxt), "XP %u / %u  |  STR %.0f  DEX %.0f  INT %.0f  VIT %.0f",
                              hero->experience, hero->xpToNextLevel, hero->strength, hero->dexterity,
                              hero->intelligence, hero->vitality);
                const ImVec2 xpBarSz(px(452.0f), px(14.0f));
                ImGui::ProgressBar(xpFrac, xpBarSz, xTxt);

                if (hero->freeAttributePoints > 0)
                {
                    ImGui::TextColored(okCol, "Attribute Points (%d):", hero->freeAttributePoints);
                    ImGui::SameLine();
                    if (ImGui::SmallButton("+STR"))
                    {
                        m_demoEncounter->AllocateHeroAttribute("strength");
                    }
                    ImGui::SameLine();
                    if (ImGui::SmallButton("+DEX"))
                    {
                        m_demoEncounter->AllocateHeroAttribute("dexterity");
                    }
                    ImGui::SameLine();
                    if (ImGui::SmallButton("+INT"))
                    {
                        m_demoEncounter->AllocateHeroAttribute("intelligence");
                    }
                    ImGui::SameLine();
                    if (ImGui::SmallButton("+VIT"))
                    {
                        m_demoEncounter->AllocateHeroAttribute("vitality");
                    }
                }

                ImGui::Separator();

                // --- Action-Combat Ability Cooldown Hotbar ---
                ImGui::TextColored(accentCol, "ACTION BAR & SKILL COOLDOWNS");
                const ImVec2 atkBtnSz(px(145.0f), px(28.0f));
                if (ImGui::Button("[Space] Basic Strike", atkBtnSz))
                {
                    if (m_demoEncounter->BasicAttack() && m_engineSystems)
                    {
                        m_engineSystems->PlayHeroAction(ARPG::ARPGHeroAction::BasicAttack);
                    }
                }
                ImGui::SameLine();
                if (ImGui::Button("[R] New Crypt Run", atkBtnSz))
                {
                    m_demoEncounter->Restart();
                    if (m_engineSystems)
                    {
                        m_engineSystems->PlayHeroAction(ARPG::ARPGHeroAction::Idle);
                    }
                }

                const auto cooldowns = m_skillSystem->GetCooldowns(hero->heroId);
                const auto availableSkills = m_skillSystem->GetAvailableSkills(hero->heroClass, hero->level);
                for (const ARPG::SkillData* sk : availableSkills)
                {
                    if (!sk || sk->type == ARPG::ARPGSkillType::Passive)
                    {
                        continue;
                    }
                    float remCd = 0.0f;
                    for (const auto& cd : cooldowns)
                    {
                        if (cd.skillId == sk->skillId)
                        {
                            remCd = cd.remainingCooldown;
                        }
                    }
                    const float cdTotal = std::max(0.001f, sk->cooldown);
                    const float readyFrac =
                        sk->cooldown > 0.0f ? (1.0f - std::clamp(remCd / cdTotal, 0.0f, 1.0f)) : 1.0f;
                    const bool isPrimary = sk->skillId == encState.primarySkillId;
                    const bool canCast = remCd <= 0.0f && hero->mana >= sk->manaCost && !encState.runComplete;

                    ImGui::PushID(static_cast<int>(sk->skillId));
                    const ImVec2 skBarSz(px(290.0f), px(18.0f));
                    char skLabel[96];
                    if (remCd > 0.0f)
                    {
                        std::snprintf(skLabel, sizeof(skLabel), "%s%s — CD %.1fs (%.0f MP)", isPrimary ? "[Q] " : "",
                                      sk->name.c_str(), remCd, sk->manaCost);
                    }
                    else
                    {
                        std::snprintf(skLabel, sizeof(skLabel), "%s%s — READY (%.0f DMG, %.0f MP)",
                                      isPrimary ? "[Q] " : "", sk->name.c_str(), sk->baseDamage, sk->manaCost);
                    }
                    ImGui::PushStyleColor(ImGuiCol_PlotHistogram, canCast ? okCol : warnCol);
                    ImGui::ProgressBar(readyFrac, skBarSz, skLabel);
                    ImGui::PopStyleColor();
                    ImGui::SameLine();
                    if (canCast)
                    {
                        Spark::Ui::Sdk::PushSuccessButton();
                    }
                    if (ImGui::SmallButton("Cast"))
                    {
                        if (m_demoEncounter->UseSkillById(sk->skillId) && m_engineSystems)
                        {
                            m_engineSystems->PlayHeroAction(ARPG::ARPGHeroAction::Cast);
                        }
                    }
                    if (canCast)
                    {
                        Spark::Ui::Sdk::PopSuccessButton();
                    }
                    ImGui::PopID();
                }

                // Class switcher pills
                if (ImGui::CollapsingHeader("Switch Hero Class"))
                {
                    constexpr std::array<std::pair<ARPG::ARPGHeroClass, const char*>, 6> kClasses{{
                        {ARPG::ARPGHeroClass::Barbarian, "Barbarian"},
                        {ARPG::ARPGHeroClass::Sorceress, "Sorceress"},
                        {ARPG::ARPGHeroClass::Necromancer, "Necromancer"},
                        {ARPG::ARPGHeroClass::Paladin, "Paladin"},
                        {ARPG::ARPGHeroClass::Amazon, "Amazon"},
                        {ARPG::ARPGHeroClass::Rogue, "Rogue"},
                    }};
                    for (size_t i = 0; i < kClasses.size(); ++i)
                    {
                        if (i > 0 && (i % 3) != 0)
                        {
                            ImGui::SameLine();
                        }
                        if (ImGui::SmallButton(kClasses[i].second))
                        {
                            m_demoEncounter->SwitchHeroClass(kClasses[i].first);
                            if (m_engineSystems)
                            {
                                m_engineSystems->PlayHeroAction(ARPG::ARPGHeroAction::Idle);
                            }
                        }
                    }
                }
            }

            ImGui::Separator();

            // --- Loot Satchel & Rolled Affix Feed ---
            ImGui::TextColored(accentCol, "LOOT SATCHEL (%zu / %zu)", encState.collectedLoot.size(),
                               ARPG::ARPGDemoEncounter::MaxCarriedLoot);
            if (encState.collectedLoot.empty())
            {
                ImGui::TextDisabled("Slay crypt monsters to roll randomized affix loot.");
            }
            else
            {
                const size_t count = encState.collectedLoot.size();
                const size_t startIdx = count > 6 ? (count - 6) : 0;
                for (size_t idx = count; idx > startIdx; --idx)
                {
                    const ARPG::ItemData& item = encState.collectedLoot[idx - 1];
                    ImGui::TextColored(rarityColor(item.rarity), "[%s] %s (iLv%d)", rarityName(item.rarity),
                                       item.name.c_str(), item.itemLevel);
                    ImGui::SameLine();
                    ImGui::TextDisabled("DMG %.0f | ARM %.0f | %zu affixes", item.baseDamage, item.baseArmor,
                                        item.affixes.size());
                }
            }
        }

        if (ImGui::CollapsingHeader("Subsystem Diagnostics"))
        {
            m_heroSystem->RenderDebugUI();
            m_combatSystem->RenderDebugUI();
            m_lootSystem->RenderDebugUI();
            m_dungeonSystem->RenderDebugUI();
            m_skillSystem->RenderDebugUI();
            m_monsterSystem->RenderDebugUI();
            m_engineSystems->RenderDebugUI();
        }
    }
    ImGui::End();
#endif
}

void SparkGameARPGModule::RegisterConsoleCommands()
{
    auto* console = m_context ? m_context->GetConsole() : nullptr;
    const auto registerCommand = [this, console](std::string_view name, Spark::IConsole::CommandHandler handler)
    {
        if (console && console->RegisterCommand(name, std::move(handler), "", "General", ""))
        {
            m_registeredConsoleCommands.emplace_back(name);
        }
    };

    registerCommand("arpg_status",
                    [this](const std::vector<std::string>&) -> std::string
                    {
                        if (!m_heroSystem)
                        {
                            return "ARPG module not initialized";
                        }

                        std::string status = "=== Spark ARPG Status ===\n";
                        status += "Hero classes: " + std::to_string(m_heroSystem->GetClassCount()) + "\n";
                        status += "Active heroes: " + std::to_string(m_heroSystem->GetHeroCount()) + "\n";
                        status += "Skills: " + std::to_string(m_skillSystem->GetTotalSkillCount()) + "\n";
                        status += "Monster templates: " + std::to_string(m_monsterSystem->GetTemplateCount()) + "\n";
                        status += "Active monsters: " + std::to_string(m_monsterSystem->GetActiveMonsterCount()) + "\n";
                        status += "Affix pool: " + std::to_string(m_lootSystem->GetAffixPoolSize()) + "\n";
                        status += "Items generated: " + std::to_string(m_lootSystem->GetGeneratedItemCount()) + "\n";
                        status += "Dungeon floor: " + std::to_string(m_dungeonSystem->GetCurrentFloorNumber()) + "\n";
                        status += "Attacks processed: " + std::to_string(m_combatSystem->GetAttacksProcessed()) + "\n";
                        status += m_demoEncounter->GetStatusString() + "\n";
                        status += "Hero animation: " + m_engineSystems->GetHeroAnimationState() + "\n";
                        status += "Engine ability bridge: " +
                                  std::string(m_engineSystems->HasEngineAbilityBridge() ? "active\n" : "unavailable\n");
                        return status;
                    });

    registerCommand("arpg_heroes", [this](const std::vector<std::string>&) -> std::string
                    { return m_heroSystem->GetHeroListString(); });

    registerCommand("arpg_loot", [this](const std::vector<std::string>&) -> std::string
                    { return m_lootSystem->GetLootInfoString(); });

    registerCommand("arpg_dungeon", [this](const std::vector<std::string>&) -> std::string
                    { return m_dungeonSystem->GetDungeonStatusString(); });

    registerCommand("arpg_skills", [this](const std::vector<std::string>&) -> std::string
                    { return m_skillSystem->GetSkillListString(); });

    registerCommand("arpg_monsters", [this](const std::vector<std::string>&) -> std::string
                    { return m_monsterSystem->GetMonsterListString(); });

    registerCommand("arpg_encounter", [this](const std::vector<std::string>&) -> std::string
                    { return m_demoEncounter->GetStatusString(); });

    registerCommand("arpg_attack",
                    [this](const std::vector<std::string>&) -> std::string
                    {
                        if (m_demoEncounter->BasicAttack())
                        {
                            m_engineSystems->PlayHeroAction(ARPG::ARPGHeroAction::BasicAttack);
                        }
                        return m_demoEncounter->GetStatusString();
                    });

    registerCommand("arpg_cast",
                    [this](const std::vector<std::string>&) -> std::string
                    {
                        if (m_demoEncounter->UsePrimarySkill())
                        {
                            m_engineSystems->PlayHeroAction(ARPG::ARPGHeroAction::Cast);
                        }
                        return m_demoEncounter->GetStatusString();
                    });

    registerCommand("arpg_restart",
                    [this](const std::vector<std::string>&) -> std::string
                    {
                        m_demoEncounter->Restart();
                        m_engineSystems->PlayHeroAction(ARPG::ARPGHeroAction::Idle);
                        return m_demoEncounter->GetStatusString();
                    });

    registerCommand("arpg_save",
                    [this](const std::vector<std::string>& args) -> std::string
                    {
                        auto* saveService = Spark::NativeDiagnostics::ResolveSaveService(m_context);
                        if (!saveService)
                        {
                            return "Save system not available";
                        }

                        auto* world = m_context->GetWorld();
                        if (!world)
                        {
                            return "World not available";
                        }

                        std::string slot = args.empty() ? "arpg_quicksave" : args[0];
                        Spark::SaveMetadata meta;
                        meta.saveName = "ARPG Save";
                        meta.sceneName = "Dungeon Floor " + std::to_string(m_dungeonSystem->GetCurrentFloorNumber());

                        const std::string demoState = m_demoEncounter->SerializeState();
                        if (demoState.empty())
                        {
                            return "Failed to snapshot ARPG demo state";
                        }
                        const std::unordered_map<std::string, std::string> customState = {
                            {"SparkGameARPG.demo.v1", demoState}};

                        if (saveService->Save(slot, *world, meta, customState))
                        {
                            return "ARPG state saved to slot: " + slot;
                        }
                        return "Failed to save to slot: " + slot;
                    });

    registerCommand("arpg_load",
                    [this](const std::vector<std::string>& args) -> std::string
                    {
                        auto* saveService = Spark::NativeDiagnostics::ResolveSaveService(m_context);
                        if (!saveService)
                        {
                            return "Save system not available";
                        }

                        auto* world = m_context->GetWorld();
                        if (!world)
                        {
                            return "World not available";
                        }

                        std::string slot = args.empty() ? "arpg_quicksave" : args[0];
                        if (!saveService->SaveExists(slot))
                        {
                            return "No save found in slot: " + slot;
                        }

                        std::unordered_map<std::string, std::string> customState;
                        const auto validateDemoState =
                            [this](const std::unordered_map<std::string, std::string>& candidate)
                        {
                            const auto state = candidate.find("SparkGameARPG.demo.v1");
                            return state != candidate.end() && m_demoEncounter->CanRestoreState(state->second);
                        };
                        if (saveService->Load(slot, *world, customState, validateDemoState))
                        {
                            // Serialized presentation copies have no live ownership probes.
                            // Only this confirmed load permits cleanup of the reserved names,
                            // before restoring gameplay or staging a replacement generation.
                            RetireLoadedPresentation(*world);
                            const auto state = customState.find("SparkGameARPG.demo.v1");
                            const bool restored = m_demoEncounter->RestoreState(state->second);
                            // The load replaced every World entity: re-place the kit, actors, floor and camera
                            // from the gameplay state (even a failed restore falls back to a fresh run).
                            m_dungeonSystem->RebuildCryptKitAfterWorldLoad();
                            m_actorPresentation->RebuildAfterWorldLoad();
                            EnsureDungeonShowcase();
                            if (!restored)
                            {
                                return "ARPG demo restore failed after validated world load: " + slot;
                            }
                            return "ARPG state loaded from slot: " + slot;
                        }
                        return "Failed to validate or load ARPG state from slot: " + slot;
                    });

    registerCommand("arpg_abilities",
                    [this]([[maybe_unused]] const std::vector<std::string>& args) -> std::string
                    {
                        std::string info = "=== ARPG Abilities ===\n";
                        info += "Engine bridge: " +
                                std::string(m_engineSystems->HasEngineAbilityBridge() ? "active\n" : "unavailable\n");
                        info +=
                            "Registered abilities: " + std::to_string(m_engineSystems->GetRegisteredAbilityCount()) +
                            " (Fireball, Whirlwind, Raise Skeleton, Holy Light)\n";
                        info += "Registered auras: " + std::to_string(m_engineSystems->GetRegisteredAuraCount()) +
                                " (Holy Shield, Bone Armor, Poison DoT, Fire Mastery)\n";
                        info += "Registered procs: " + std::to_string(m_engineSystems->GetRegisteredProcCount()) +
                                " (Fire Mastery proc)\n";
                        return info;
                    });
}

void SparkGameARPGModule::UnregisterConsoleCommands()
{
    auto* console = m_context ? m_context->GetConsole() : nullptr;
    if (!console)
    {
        m_registeredConsoleCommands.clear();
        return;
    }
    for (const std::string& commandName : m_registeredConsoleCommands)
    {
        console->UnregisterCommand(commandName);
    }
    m_registeredConsoleCommands.clear();
}

void SparkGameARPGModule::UpdateDemoInput()
{
    InputManager* rawInput = m_context ? m_context->GetInput() : nullptr;
    if (!rawInput || !m_demoEncounter)
    {
        return;
    }

    const Spark::NativeInput input(*rawInput);

    const bool attackDown = input.IsKeyDown(' ');
    if (attackDown && !m_attackHeld)
    {
        if (m_demoEncounter->BasicAttack())
        {
            m_engineSystems->PlayHeroAction(ARPG::ARPGHeroAction::BasicAttack);
        }
    }
    m_attackHeld = attackDown;

    const bool skillDown = input.IsKeyDown('Q');
    if (skillDown && !m_skillHeld)
    {
        if (m_demoEncounter->UsePrimarySkill())
        {
            m_engineSystems->PlayHeroAction(ARPG::ARPGHeroAction::Cast);
        }
    }
    m_skillHeld = skillDown;

    const bool restartDown = input.IsKeyDown('R');
    if (restartDown && !m_restartHeld)
    {
        m_demoEncounter->Restart();
        m_engineSystems->PlayHeroAction(ARPG::ARPGHeroAction::Idle);
    }
    m_restartHeld = restartDown;
}

void SparkGameARPGModule::EnsureDungeonShowcase()
{
    ::World* world = m_context && !m_context->IsHeadless() ? m_context->GetWorld() : nullptr;
    if (!world || world != m_sceneOwner.WorldIfAlive())
    {
        DestroyDungeonShowcase();
        if (!world)
        {
            return;
        }
    }

    if (!m_cryptFloorEntity || !m_sceneOwner.Owns(*m_cryptFloorEntity))
    {
        const uint32_t floorEntity = Spark::NativeDiagnostics::WorldCreateEntity(*world, CryptFloorEntityName);
        const float floorPos[3] = {0.0f, -0.035f, -9.0f};
        const float floorRot[3] = {0.0f, 0.0f, 0.0f};
        const float floorScale[3] = {32.0f, 1.0f, 36.0f};
        Spark::NativeDiagnostics::WorldSetTransform(*world, floorEntity, floorPos, floorRot, floorScale);
        Spark::NativeDiagnostics::WorldSetMesh(*world, floorEntity, CryptFloorMeshPath, 0.0f, true);
        Spark::NativeDiagnostics::WorldSetMeshTint(*world, floorEntity, 0.18f, 0.20f, 0.26f, 1.0f);
        m_sceneOwner.Track(*world, floorEntity);
        m_cryptFloorEntity = floorEntity;
    }

    if (m_sanctuaryEntities.empty())
    {
        // Game-thread set dressing belongs to this module generation and allocates only when staged.
        struct SanctuaryProp
        {
            const char* name;
            const char* meshPath;
            float position[3];
            float yawDegrees;
            float tint[4];
            float emissive;
            float scale = 1.0f;
        };
        static constexpr SanctuaryProp sanctuary[] = {
            {"Crypt_Dais", "Assets/Models/ARPG/Kit/boss_dais.obj", {0, 0, -11.35f}, 0, {0.88f, 0.75f, 1, 1}, 0.12f},
            {"Crypt_RuneShrine",
             "Assets/Models/ARPG/Kit/rune_shrine.obj",
             {-5.6f, 0, -7.4f},
             48,
             {0.54f, 0.8f, 1, 1},
             0.36f,
             1.42f},
            {"Crypt_Votive",
             "Assets/Models/ARPG/Kit/rune_shrine.obj",
             {5.9f, 0, -8.7f},
             -58,
             {0.91f, 0.62f, 1, 1},
             0.23f},
            {"Crypt_ChoirWest",
             "Assets/Models/ARPG/Kit/crypt_pillar.obj",
             {-5.1f, 0, -14.2f},
             16,
             {0.48f, 0.57f, 0.76f, 1},
             0,
             1.82f},
            {"Crypt_ChoirEast",
             "Assets/Models/ARPG/Kit/crypt_pillar.obj",
             {5.1f, 0, -14.2f},
             -16,
             {0.48f, 0.57f, 0.76f, 1},
             0,
             1.82f},
            {"Crypt_NaveWest",
             "Assets/Models/ModuleKits/ARPG/necrotic_combat_pillar.obj",
             {-6.6f, 0, -2},
             25,
             {0.56f, 0.48f, 0.73f, 1},
             0,
             1.35f},
            {"Crypt_NaveEast",
             "Assets/Models/ModuleKits/ARPG/necrotic_combat_pillar.obj",
             {6.6f, 0, -2},
             -25,
             {0.56f, 0.48f, 0.73f, 1},
             0,
             1.35f},
            {"Crypt_EmbersWest",
             "Assets/Models/ARPG/Kit/crypt_brazier.obj",
             {-3.5f, 0, 0.4f},
             0,
             {1, 0.55f, 0.23f, 1},
             0.76f},
            {"Crypt_EmbersEast",
             "Assets/Models/ARPG/Kit/crypt_brazier.obj",
             {3.5f, 0, 0.4f},
             0,
             {1, 0.55f, 0.23f, 1},
             0.76f},
            {"Crypt_SealedCache",
             "Assets/Models/ARPG/Kit/reliquary_chest.obj",
             {-5.65f, 0, -11.7f},
             55,
             {0.63f, 0.82f, 0.94f, 1},
             0.15f},
            {"Crypt_Sentinel",
             "Assets/Models/ARPG/Kit/enemy_proxy.obj",
             {4.8f, 0, -6.2f},
             -20,
             {0.64f, 0.4f, 0.78f, 1},
             0.08f},
        };
        const auto stage = [this, world](const SanctuaryProp& prop)
        {
            const uint32_t id = Spark::NativeDiagnostics::WorldCreateEntity(*world, prop.name);
            const float rotation[3] = {0, prop.yawDegrees, 0};
            const float scale[3] = {prop.scale, prop.scale, prop.scale};
            Spark::NativeDiagnostics::WorldSetTransform(*world, id, prop.position, rotation, scale);
            Spark::NativeDiagnostics::WorldSetMesh(*world, id, prop.meshPath, prop.emissive, true);
            Spark::NativeDiagnostics::WorldSetMeshTint(*world, id, prop.tint[0], prop.tint[1], prop.tint[2],
                                                       prop.tint[3]);
            m_sceneOwner.Track(*world, id);
            m_sanctuaryEntities.push_back(id);
        };
        for (const auto& prop : sanctuary)
        {
            stage(prop);
        }
        // The module sanctuary owns these landmarks independently of the eleven encounter props.
        for (const auto& prop : ARPGLandmarks::Layout)
        {
            stage({prop.name,
                   prop.path,
                   {prop.x, prop.y, prop.z},
                   prop.yaw,
                   {prop.r, prop.g, prop.b, 1},
                   prop.emissive,
                   prop.scale});
        }
    }

    // Three-quarter isometric dungeon sanctuary camera framing the hero (0, 0, 0), the aisle monster pack
    // (z = -4.5), spike trap (z = -7.0), necrotic pillars (z = -9.0), boss arena (z = -10.5), loot pile,
    // urns, ritual braziers, and glowing portal gate (z = -14.0).
    // LH Euler RollPitchYaw(pitch, yaw, 0) applied to +Z yields (cos(p)*sin(y), -sin(p), cos(p)*cos(y)).
    constexpr float kRadToDeg = 57.29577951308232f;
    constexpr float camPos[3] = {13.0f, 18.0f, 14.0f};
    constexpr float targetPos[3] = {0.0f, 2.0f, -8.0f};
    const float dx = targetPos[0] - camPos[0];
    const float dy = targetPos[1] - camPos[1];
    const float dz = targetPos[2] - camPos[2];
    const float horiz = std::hypot(dx, dz);
    const float pitchDeg = std::atan2(-dy, horiz) * kRadToDeg;
    const float yawDeg = std::atan2(dx, dz) * kRadToDeg;
    const float camRot[3] = {pitchDeg, yawDeg, 0.0f};

    if (m_mainCameraEntity && m_ownsMainCamera && m_sceneOwner.Owns(*m_mainCameraEntity))
    {
        if (Spark::NativeDiagnostics::WorldHasCamera(*world, *m_mainCameraEntity))
        {
            return;
        }
        m_sceneOwner.Destroy(*m_mainCameraEntity);
    }
    const auto existingCameras = Spark::NativeDiagnostics::WorldGetCameraEntities(*world);
    m_mainCameraEntity = Spark::NativeDiagnostics::WorldEnsureMainCamera(*world, MainCameraEntityName, camPos, camRot,
                                                                         58.0f, 0.2f, 400.0f);
    m_ownsMainCamera = *m_mainCameraEntity != UINT32_MAX && std::find(existingCameras.begin(), existingCameras.end(),
                                                                      *m_mainCameraEntity) == existingCameras.end();
    if (m_ownsMainCamera)
    {
        m_sceneOwner.Track(*world, *m_mainCameraEntity);
    }
}

void SparkGameARPGModule::RetireLoadedPresentation(::World& world)
{
    const bool ownedCamera = m_ownsMainCamera;
    DestroyDungeonShowcase();
    const auto removeCopies = [&world](const char* name, bool prefix)
    {
        for (const uint32_t id : Spark::NativeDiagnostics::WorldFindEntitiesByNamePrefix(world, name))
        {
            if (prefix || Spark::NativeDiagnostics::WorldGetEntityName(world, id) == name)
            {
                Spark::NativeDiagnostics::WorldDestroyEntity(world, id);
            }
        }
    };
    removeCopies(ARPG::ARPGDungeonSystem::CRYPT_PROP_PREFIX, true);
    removeCopies(ARPG::ARPGActorPresentation::HeroEntityName, false);
    removeCopies(ARPG::ARPGActorPresentation::MonsterEntityPrefix, true);
    removeCopies(CryptFloorEntityName, false);
    if (ownedCamera)
    {
        removeCopies(MainCameraEntityName, false);
    }
}

void SparkGameARPGModule::DestroyDungeonShowcase()
{
    for (const uint32_t id : m_sanctuaryEntities)
    {
        m_sceneOwner.Destroy(id);
    }
    m_sanctuaryEntities.clear();
    if (m_ownsMainCamera && m_mainCameraEntity)
    {
        m_sceneOwner.Destroy(*m_mainCameraEntity);
    }
    if (m_cryptFloorEntity)
    {
        m_sceneOwner.Destroy(*m_cryptFloorEntity);
    }
    m_mainCameraEntity.reset();
    m_cryptFloorEntity.reset();
    m_ownsMainCamera = false;
    m_sceneOwner.Reset();
}
