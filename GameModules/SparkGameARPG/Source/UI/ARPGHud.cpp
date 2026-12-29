/**
 * @file ARPGHud.cpp
 * @brief Player-facing ARPG HUD on the engine runtime UISystem (see ARPGHud.h)
 */

#include "ARPGHud.h"

#include "Demo/ARPGDemoEncounter.h"
#include "Dungeon/ARPGDungeonSystem.h"
#include "Hero/ARPGHeroSystem.h"
#include "Monster/ARPGMonsterSystem.h"
#include "Skill/ARPGSkillSystem.h"
#include <Spark/NativeDiagnostics.h>

#include <array>
#include <format>
#include <vector>

namespace ARPG
{
    namespace
    {
        float Fraction(float value, float maximum)
        {
            return maximum > 0.0f ? value / maximum : 0.0f;
        }
    } // namespace

    ARPGHudModel BuildHudModel(const ARPGDemoEncounter& encounter, const ARPGDungeonSystem& dungeon,
                               const ARPGSkillSystem& skills)
    {
        const ARPGDemoEncounterState& state = encounter.GetState();
        ARPGHudModel model;
        model.floor = dungeon.GetCurrentFloorNumber();
        model.totalKills = state.totalKills;
        model.killsOnFloor = state.killsOnFloor;
        model.floorGoal = encounter.GetFloorGoal();
        model.lootCarried = state.collectedLoot.size();
        model.lootCapacity = ARPGDemoEncounter::MaxCarriedLoot;
        model.runComplete = state.runComplete;

        if (const HeroData* hero = encounter.GetHero())
        {
            model.heroName = hero->name;
            model.heroLevel = hero->level;
            model.heroHealth = hero->health;
            model.heroMaxHealth = hero->maxHealth;
            model.heroMana = hero->mana;
            model.heroMaxMana = hero->maxMana;
            if (const SkillData* skill = skills.GetSkill(state.primarySkillId))
            {
                model.primarySkillName = skill->name;
                for (const SkillCooldownState& cooldown : skills.GetCooldowns(hero->heroId))
                {
                    if (cooldown.skillId == skill->skillId)
                    {
                        model.primarySkillCooldown = cooldown.remainingCooldown;
                    }
                }
            }
        }

        if (const MonsterData* target = encounter.GetTarget())
        {
            model.hasTarget = true;
            model.targetName = target->name;
            model.targetRank = target->rank;
            model.targetLevel = target->level;
            model.targetHealth = target->health;
            model.targetMaxHealth = target->maxHealth;
        }
        return model;
    }

    ARPGHud::~ARPGHud()
    {
        Shutdown();
    }

    bool ARPGHud::Initialize(Spark::UI::UISystem* ui)
    {
        if (!ui)
        {
            return false;
        }
        Shutdown();
        m_hud = Spark::NativeDiagnostics::CreateHudPanel(ui, PanelName, 20.0f, 20.0f, 360.0f, 260.0f,
                                                         LabelNames.data(), LabelNames.size(), BarNames.data(),
                                                         BarNames.size());
        if (!m_hud)
        {
            return false;
        }
        m_ui = ui;
        m_hasApplied = false;
        return true;
    }

    void ARPGHud::Apply(const ARPGHudModel& model)
    {
        if (!m_hud || (m_hasApplied && model == m_applied))
        {
            return;
        }

        std::array<std::string, LabelCount> labelTexts;
        labelTexts[0] = std::format("Floor {} | Kills {} ({}/{})", model.floor, model.totalKills, model.killsOnFloor,
                                    model.floorGoal);
        labelTexts[1] = std::format("{} Lv{} | HP {:.0f}/{:.0f} | MP {:.0f}/{:.0f}", model.heroName, model.heroLevel,
                                    model.heroHealth, model.heroMaxHealth, model.heroMana, model.heroMaxMana);
        labelTexts[2] = std::format("Loot {}/{}", model.lootCarried, model.lootCapacity);
        labelTexts[3] = model.primarySkillCooldown > 0.0f
                            ? std::format("{}: {:.1f}s", model.primarySkillName, model.primarySkillCooldown)
                            : std::format("{}: ready", model.primarySkillName);
        if (model.runComplete)
        {
            labelTexts[4] = std::format("Dungeon cleared: boss defeated on floor {}", model.floor);
        }
        else if (model.hasTarget)
        {
            labelTexts[4] = std::format("{} [{}] Lv{} | HP {:.0f}/{:.0f}", model.targetName,
                                        GetMonsterRankName(model.targetRank), model.targetLevel, model.targetHealth,
                                        model.targetMaxHealth);
        }
        else
        {
            labelTexts[4] = "No target";
        }

        const std::array<float, BarCount> barFractions = {
            Fraction(model.heroHealth, model.heroMaxHealth),
            Fraction(model.heroMana, model.heroMaxMana),
            model.hasTarget ? Fraction(model.targetHealth, model.targetMaxHealth) : 0.0f,
        };

        Spark::NativeDiagnostics::UpdateHudPanel(m_hud, labelTexts.data(), labelTexts.size(), barFractions.data(),
                                                 barFractions.size());

        m_applied = model;
        m_hasApplied = true;
    }

    void ARPGHud::Shutdown()
    {
        if (m_hud)
        {
            // The next instance may already have created another ARPGHud.
            Spark::NativeDiagnostics::DestroyHudPanel(m_ui, m_hud);
            m_hud = nullptr;
        }
        m_ui = nullptr;
        m_hasApplied = false;
    }
} // namespace ARPG
