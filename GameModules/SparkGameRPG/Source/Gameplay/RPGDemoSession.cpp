/**
 * @file RPGDemoSession.cpp
 * @brief Playable travel, combat, quest, and inventory loop for SparkGameRPG
 */

#include "RPGDemoSession.h"

#include "Character/RPGCharacterSystem.h"
#include "Combat/RPGCombatSystem.h"
#include "NPC/RPGNPCSystem.h"
#include "World/RPGWorldSetup.h"

#include "Enums/RPGEnums.h"
#include <Spark/NativeDiagnostics.h>

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <limits>
#include <sstream>

namespace RPG
{
    namespace
    {
        /// RPGDEMO snapshot format version. 3 added the world clock and per-NPC disposition/patrol state.
        constexpr int kRPGDemoSnapshotVersion = 3;

        /// Oldest RPGDEMO version still loaded (OD-03: current and N-1). Version 2 has no NPC section and
        /// migrates to a new world's NPC defaults; anything older or newer is rejected.
        constexpr int kRPGDemoOldestReadableVersion = kRPGDemoSnapshotVersion - 1;

        /// Base damage of the mana-free weapon strike used when the primary ability is unaffordable.
        constexpr float kWeaponStrikeBaseDamage = 12.0f;

        float EnemyMaximumHealth(const EncounterEntry& enemy)
        {
            return 35.0f + static_cast<float>(enemy.maxLevel) * 10.0f;
        }

        const char* GetClassName(CharacterClass characterClass)
        {
            switch (characterClass)
            {
            case CharacterClass::Warrior:
                return "Warrior";
            case CharacterClass::Mage:
                return "Mage";
            case CharacterClass::Ranger:
                return "Ranger";
            case CharacterClass::Cleric:
                return "Cleric";
            case CharacterClass::Rogue:
                return "Rogue";
            case CharacterClass::Paladin:
                return "Paladin";
            default:
                return "Unknown";
            }
        }

        struct RPGDemoSnapshot
        {
            CharacterClass characterClass = CharacterClass::Warrior;
            int level = 0;
            uint32_t xp = 0;
            uint32_t xpToNextLevel = 0;
            float currentHealth = 0.0f;
            float maxHealth = 0.0f;
            float currentMana = 0.0f;
            float maxMana = 0.0f;
            CharacterStats stats;
            int freeStatPoints = 0;
            uint32_t areaId = 0;
            uint64_t encounterOrdinal = 0;
            uint32_t activeEnemyId = 0;
            float activeEnemyHealth = 0.0f;
            std::string activeEnemyName;
            RPGInventoryData inventory;
            std::array<EquipmentBonus, static_cast<size_t>(ItemSlot::Count)> equipment{};
            std::vector<Spark::NativeQuestProgress> quests;
            NPCSystemSnapshot npcs;
        };

        bool IsFinite(const CharacterStats& stats)
        {
            return std::isfinite(stats.strength) && std::isfinite(stats.dexterity) &&
                   std::isfinite(stats.intelligence) && std::isfinite(stats.wisdom) &&
                   std::isfinite(stats.constitution) && std::isfinite(stats.charisma);
        }

        /// Parse and validate an RPGDEMO 3 snapshot, or migrate an RPGDEMO 2 one. Other versions, truncation and
        /// trailing data are rejected.
        bool ParseRPGDemoSnapshot(const std::string& serializedState, const RPGInventorySystem* inventorySystem,
                                  const RPGNPCSystem* npcSystem, const RPGWorldSetup* world, RPGDemoSnapshot& result)
        {
            if (!inventorySystem || !npcSystem || !world)
            {
                return false;
            }

            std::istringstream snapshot(serializedState);
            std::string magic;
            int version = 0;
            int characterClass = 0;
            size_t slotCount = 0;
            if (!(snapshot >> magic >> version >> characterClass >> result.level >> result.xp >> result.xpToNextLevel >>
                  result.currentHealth >> result.maxHealth >> result.currentMana >> result.maxMana >>
                  result.stats.strength >> result.stats.dexterity >> result.stats.intelligence >> result.stats.wisdom >>
                  result.stats.constitution >> result.stats.charisma >> result.freeStatPoints >> result.areaId >>
                  result.encounterOrdinal >> result.activeEnemyId >> result.activeEnemyHealth >>
                  std::quoted(result.activeEnemyName) >> result.inventory.maxSlots >> result.inventory.maxWeight >>
                  result.inventory.currency >> slotCount) ||
                magic != "RPGDEMO" || version < kRPGDemoOldestReadableVersion || version > kRPGDemoSnapshotVersion ||
                characterClass < 0 || characterClass >= static_cast<int>(CharacterClass::Count) || result.level < 1 ||
                result.level > 50 || result.xpToNextLevel == 0 || !std::isfinite(result.currentHealth) ||
                !std::isfinite(result.maxHealth) || !std::isfinite(result.currentMana) ||
                !std::isfinite(result.maxMana) || !IsFinite(result.stats) || result.maxHealth <= 0.0f ||
                result.currentHealth < 0.0f || result.currentHealth > result.maxHealth || result.maxMana < 0.0f ||
                result.currentMana < 0.0f || result.currentMana > result.maxMana || result.freeStatPoints < 0 ||
                !world->GetArea(result.areaId) || result.encounterOrdinal > 1000000 ||
                !std::isfinite(result.activeEnemyHealth) || result.activeEnemyName.size() > 128 ||
                ((result.activeEnemyId == 0) != result.activeEnemyName.empty()) ||
                (result.activeEnemyId == 0 ? result.activeEnemyHealth != 0.0f : result.activeEnemyHealth <= 0.0f) ||
                result.inventory.maxSlots < 1 || result.inventory.maxSlots > 256 ||
                !std::isfinite(result.inventory.maxWeight) || result.inventory.maxWeight <= 0.0f ||
                result.inventory.currency < 0 || slotCount > static_cast<size_t>(result.inventory.maxSlots))
            {
                return false;
            }

            result.characterClass = static_cast<CharacterClass>(characterClass);
            result.inventory.slots.reserve(slotCount);
            for (size_t index = 0; index < slotCount; ++index)
            {
                RPGItemStack item;
                if (!(snapshot >> item.itemDefId >> item.count) || item.itemDefId == 0 || item.count <= 0)
                {
                    return false;
                }
                const RPGItemDef* definition = inventorySystem->GetItem(item.itemDefId);
                if (!definition || item.count > definition->maxStackSize)
                {
                    return false;
                }
                result.inventory.slots.push_back(item);
            }
            if (inventorySystem->GetTotalWeight(result.inventory) > result.inventory.maxWeight + 0.001f)
            {
                return false;
            }

            size_t equipmentCount = 0;
            if (!(snapshot >> equipmentCount) || equipmentCount != result.equipment.size())
            {
                return false;
            }
            for (size_t index = 0; index < equipmentCount; ++index)
            {
                EquipmentBonus& equipment = result.equipment[index];
                equipment.slot = static_cast<ItemSlot>(index);
                if (!(snapshot >> equipment.itemId >> equipment.statBonus.strength >> equipment.statBonus.dexterity >>
                      equipment.statBonus.intelligence >> equipment.statBonus.wisdom >>
                      equipment.statBonus.constitution >> equipment.statBonus.charisma) ||
                    !IsFinite(equipment.statBonus))
                {
                    return false;
                }
                for (float& resistance : equipment.resistances)
                {
                    if (!(snapshot >> resistance) || !std::isfinite(resistance))
                    {
                        return false;
                    }
                }

                if (equipment.itemId != 0)
                {
                    const RPGItemDef* item = inventorySystem->GetItem(equipment.itemId);
                    if (!item || item->equipSlot != equipment.slot)
                    {
                        return false;
                    }
                }
            }

            size_t questCount = 0;
            if (!(snapshot >> questCount) || questCount > 64)
            {
                return false;
            }
            result.quests.reserve(questCount);
            for (size_t questIndex = 0; questIndex < questCount; ++questIndex)
            {
                Spark::NativeQuestProgress quest;
                int state = 0;
                size_t objectiveCount = 0;
                if (!(snapshot >> quest.questId >> state >> objectiveCount) || state < QuestCode::Active ||
                    state > QuestCode::Failed || objectiveCount > 64)
                {
                    return false;
                }
                quest.state = static_cast<uint8_t>(state);
                quest.objectiveCounts.resize(objectiveCount);
                for (uint32_t& count : quest.objectiveCounts)
                {
                    if (!(snapshot >> count))
                    {
                        return false;
                    }
                }
                result.quests.push_back(std::move(quest));
            }

            // World clock and NPC state (added in version 3). A version-2 save ends after the quests and never
            // recorded NPCs, so it migrates to the state a new world starts with instead of the live NPCs.
            if (version == kRPGDemoOldestReadableVersion)
            {
                result.npcs = RPGNPCSystem::CaptureDefaultState();
            }
            else
            {
                size_t npcCount = 0;
                if (!(snapshot >> result.npcs.worldTime >> result.npcs.worldHour >> npcCount) ||
                    npcCount != npcSystem->GetNPCCount())
                {
                    return false;
                }
                result.npcs.npcs.resize(npcCount);
                for (NPCPersistentState& npc : result.npcs.npcs)
                {
                    int behavior = 0;
                    if (!(snapshot >> npc.npcId >> npc.dispositionValue >> behavior >> npc.posX >> npc.posY >>
                          npc.posZ >> npc.currentWaypointIndex >> npc.waypointWaitTimer) ||
                        behavior < 0 || behavior >= static_cast<int>(NPCBehavior::Count))
                    {
                        return false;
                    }
                    npc.behavior = static_cast<NPCBehavior>(behavior);
                }
            }

            snapshot >> std::ws;
            return snapshot.eof() && npcSystem->ValidateState(result.npcs) &&
                   Spark::NativeDiagnostics::QuestValidateEntityState(result.quests);
        }
    } // namespace

    bool RPGDemoSession::Initialize(RPGCharacterSystem* characters, RPGCombatSystem* combat,
                                    RPGInventorySystem* inventory, RPGNPCSystem* npcs, RPGWorldSetup* world)
    {
        if (!characters || !combat || !inventory || !npcs || !world)
        {
            return false;
        }

        m_characters = characters;
        m_combat = combat;
        m_inventory = inventory;
        m_npcs = npcs;
        m_world = world;
        Reset();
        return true;
    }

    void RPGDemoSession::Shutdown()
    {
        if (m_activeEncounterId != 0 && m_combat)
        {
            m_combat->EndEncounter(m_activeEncounterId);
        }

        if (m_playerCharacterId != 0)
        {
            Spark::NativeDiagnostics::QuestClearEntityState(m_playerCharacterId);
            if (m_combat)
            {
                m_combat->ClearCharacterState(m_playerCharacterId);
            }
            if (m_characters)
            {
                m_characters->DestroyCharacter(m_playerCharacterId);
            }
        }

        m_playerInventory = {};
        m_playerCharacterId = 0;
        m_currentAreaId = 1;
        m_activeEncounterId = 0;
        m_activeEnemyId = 0;
        m_activeEnemyName.clear();
        m_activeEnemyHealth = 0.0f;
        m_activeEnemyMaxHealth = 0.0f;
        m_encounterOrdinal = 0;
        m_lastAction = "Adventure stopped";
        m_characters = nullptr;
        m_combat = nullptr;
        m_inventory = nullptr;
        m_npcs = nullptr;
        m_world = nullptr;
    }

    std::string RPGDemoSession::Reset(CharacterClass characterClass)
    {
        if (!m_characters || !m_combat || !m_inventory || !m_world || characterClass >= CharacterClass::Count)
        {
            return "RPG demo session is not available";
        }

        if (m_activeEncounterId != 0)
        {
            m_combat->EndEncounter(m_activeEncounterId);
        }
        if (m_playerCharacterId != 0)
        {
            Spark::NativeDiagnostics::QuestClearEntityState(m_playerCharacterId);
            m_combat->ClearCharacterState(m_playerCharacterId);
            m_characters->DestroyCharacter(m_playerCharacterId);
        }

        m_playerInventory = {};
        m_playerInventory.maxSlots = 12;
        m_playerInventory.maxWeight = 60.0f;
        m_playerInventory.currency = 25;
        m_playerCharacterId = m_characters->CreateCharacter("Rowan", characterClass);
        m_currentAreaId = 1;
        m_activeEncounterId = 0;
        m_activeEnemyId = 0;
        m_activeEnemyName.clear();
        m_activeEnemyHealth = 0.0f;
        m_activeEnemyMaxHealth = 0.0f;
        m_encounterOrdinal = 0;

        EquipStarterGear(characterClass);
        m_inventory->AddItem(m_playerInventory, 1, 3);
        Spark::NativeDiagnostics::QuestStart(m_playerCharacterId, 1);

        m_lastAction = std::string("New ") + GetClassName(characterClass) + " adventure started in Oakhollow";
        return m_lastAction;
    }

    void RPGDemoSession::EquipStarterGear(CharacterClass characterClass)
    {
        uint32_t weaponId = 10;
        if (characterClass == CharacterClass::Mage || characterClass == CharacterClass::Cleric)
        {
            weaponId = 12;
        }
        else if (characterClass == CharacterClass::Ranger || characterClass == CharacterClass::Rogue)
        {
            weaponId = 13;
        }

        const auto* weapon = m_inventory->GetItem(weaponId);
        if (weapon && m_inventory->AddItem(m_playerInventory, weaponId) == 1)
        {
            m_characters->Equip(m_playerCharacterId, weapon->equipSlot, weaponId, weapon->statBonus);
        }

        if (characterClass == CharacterClass::Warrior || characterClass == CharacterClass::Paladin)
        {
            const auto* shield = m_inventory->GetItem(20);
            if (shield && m_inventory->AddItem(m_playerInventory, 20) == 1)
            {
                m_characters->Equip(m_playerCharacterId, shield->equipSlot, 20, shield->statBonus);
            }
        }
    }

    std::string RPGDemoSession::Travel(uint32_t areaId)
    {
        if (!m_world || !m_combat || m_activeEncounterId != 0)
        {
            return m_activeEncounterId != 0 ? "Defeat or flee from the current enemy before travelling"
                                            : "RPG demo session is not available";
        }

        const auto* currentArea = m_world->GetArea(m_currentAreaId);
        const auto* destination = m_world->GetArea(areaId);
        if (!currentArea || !destination)
        {
            return "Unknown RPG area: " + std::to_string(areaId);
        }
        if (areaId == m_currentAreaId)
        {
            return "Already in " + destination->name;
        }
        if (std::find(currentArea->connectedAreas.begin(), currentArea->connectedAreas.end(), areaId) ==
            currentArea->connectedAreas.end())
        {
            return destination->name + " is not connected to " + currentArea->name;
        }

        m_currentAreaId = areaId;
        Spark::NativeDiagnostics::QuestReportProgress(m_playerCharacterId, QuestCode::Reach, areaId, 1);

        if (destination->isSafeZone || destination->encounters.empty())
        {
            m_lastAction = "Travelled safely to " + destination->name;
            return m_lastAction;
        }

        const auto& enemy = destination->encounters[m_encounterOrdinal % destination->encounters.size()];
        ++m_encounterOrdinal;
        m_activeEnemyId = enemy.enemyId;
        m_activeEnemyName = enemy.enemyName;
        m_activeEnemyHealth = EnemyMaximumHealth(enemy);
        m_activeEnemyMaxHealth = m_activeEnemyHealth;
        m_activeEncounterId = m_combat->StartEncounter(m_playerCharacterId, m_activeEnemyId);
        m_lastAction = "Encountered " + m_activeEnemyName + " in " + destination->name;
        return m_lastAction;
    }

    uint32_t RPGDemoSession::GetEquippedItemId(ItemSlot slot) const
    {
        const auto* character = m_characters ? m_characters->GetCharacter(m_playerCharacterId) : nullptr;
        const auto index = static_cast<size_t>(slot);
        return character && index < character->equipment.size() ? character->equipment[index].itemId : 0;
    }

    const AbilityDef* RPGDemoSession::GetPrimaryAbility() const
    {
        const auto* character = m_characters ? m_characters->GetCharacter(m_playerCharacterId) : nullptr;
        const auto* classDef = character ? m_characters->GetClassDef(character->classId) : nullptr;
        if (!character || !classDef)
        {
            return nullptr;
        }

        const auto ability = std::find_if(classDef->abilities.begin(), classDef->abilities.end(),
                                          [character](const AbilityDef& candidate) {
                                              return !candidate.isPassive && candidate.baseDamage > 0.0f &&
                                                     candidate.requiredLevel <= character->level;
                                          });
        return ability != classDef->abilities.end() ? &*ability : nullptr;
    }

    std::string RPGDemoSession::Attack()
    {
        auto* character = m_characters ? m_characters->GetCharacter(m_playerCharacterId) : nullptr;
        const auto* ability = GetPrimaryAbility();
        if (!character || !ability || !m_combat)
        {
            return "RPG demo session is not available";
        }
        if (m_activeEncounterId == 0)
        {
            return "No enemy is currently engaged; travel to a dangerous area first";
        }
        if (character->currentHealth <= 0.0f)
        {
            return "Rowan is defeated; rest in Oakhollow or restart the adventure";
        }

        // Out of mana, the hero falls back to a mana-free weapon strike instead of being locked out of the
        // fight: a level-1 Warrior holds 24 MP against a 10 MP Power Strike and could otherwise never finish
        // the 65 HP Shadow Wolf its starting quest requires.
        const bool useAbility = character->currentMana >= ability->manaCost;
        if (useAbility)
        {
            if (!m_combat->UseAbility(m_playerCharacterId, ability->id, ability->cooldown))
            {
                return ability->name + " is still on cooldown";
            }
            character->currentMana -= ability->manaCost;
        }

        const auto stats = m_characters->ComputeEffectiveStats(m_playerCharacterId);
        const auto* combo = m_combat->GetComboState(m_playerCharacterId);
        const ComboState noCombo{};
        const ResistanceProfile noResistance{};
        const auto result = m_combat->CalculateDamage(useAbility ? ability->baseDamage : kWeaponStrikeBaseDamage,
                                                      useAbility ? ability->damageType : DamageType::Physical,
                                                      stats.strength, 8.0f, noResistance, combo ? *combo : noCombo);
        m_combat->RegisterHit(m_playerCharacterId);
        m_activeEnemyHealth = std::max(0.0f, m_activeEnemyHealth - result.mitigatedDamage);

        std::ostringstream message;
        message << (useAbility ? ability->name : std::string("Weapon strike")) << " hit " << m_activeEnemyName
                << " for " << static_cast<int>(result.mitigatedDamage) << " damage";
        if (result.isCritical)
        {
            message << " (critical)";
        }

        if (m_activeEnemyHealth <= 0.0f)
        {
            FinishEnemy();
            message << "; enemy defeated";
        }
        else
        {
            const auto* area = m_world->GetArea(m_currentAreaId);
            const float retaliation = 4.0f + (area ? static_cast<float>(area->suggestedLevel) * 2.0f : 0.0f);
            character->currentHealth = std::max(0.0f, character->currentHealth - retaliation);
            message << "; " << m_activeEnemyName << " retaliated for " << static_cast<int>(retaliation);
            if (character->currentHealth <= 0.0f)
            {
                m_combat->EndEncounter(m_activeEncounterId);
                m_combat->ResetCombo(m_playerCharacterId);
                m_activeEncounterId = 0;
                m_activeEnemyId = 0;
                m_activeEnemyName.clear();
                m_activeEnemyHealth = 0.0f;
                m_activeEnemyMaxHealth = 0.0f;
                message << "; Rowan was defeated";
            }
        }
        m_lastAction = message.str();
        return m_lastAction;
    }

    std::string RPGDemoSession::WeaponStrike()
    {
        auto* character = m_characters ? m_characters->GetCharacter(m_playerCharacterId) : nullptr;
        if (!character || !m_combat)
        {
            return "RPG demo session is not available";
        }
        if (m_activeEncounterId == 0)
        {
            return "No enemy is currently engaged; travel to a dangerous area first";
        }
        if (character->currentHealth <= 0.0f)
        {
            return "Rowan is defeated; rest in Oakhollow or restart the adventure";
        }

        const auto stats = m_characters->ComputeEffectiveStats(m_playerCharacterId);
        const auto* combo = m_combat->GetComboState(m_playerCharacterId);
        const ComboState noCombo{};
        const ResistanceProfile noResistance{};
        const auto result = m_combat->CalculateDamage(kWeaponStrikeBaseDamage, DamageType::Physical, stats.strength,
                                                      8.0f, noResistance, combo ? *combo : noCombo);
        m_combat->RegisterHit(m_playerCharacterId);
        m_activeEnemyHealth = std::max(0.0f, m_activeEnemyHealth - result.mitigatedDamage);

        std::ostringstream message;
        message << "Weapon strike hit " << m_activeEnemyName << " for " << static_cast<int>(result.mitigatedDamage)
                << " damage";
        if (result.isCritical)
        {
            message << " (critical)";
        }

        if (m_activeEnemyHealth <= 0.0f)
        {
            FinishEnemy();
            message << "; enemy defeated";
        }
        else
        {
            const auto* area = m_world->GetArea(m_currentAreaId);
            const float retaliation = 4.0f + (area ? static_cast<float>(area->suggestedLevel) * 2.0f : 0.0f);
            character->currentHealth = std::max(0.0f, character->currentHealth - retaliation);
            message << "; " << m_activeEnemyName << " retaliated for " << static_cast<int>(retaliation);
            if (character->currentHealth <= 0.0f)
            {
                m_combat->EndEncounter(m_activeEncounterId);
                m_combat->ResetCombo(m_playerCharacterId);
                m_activeEncounterId = 0;
                m_activeEnemyId = 0;
                m_activeEnemyName.clear();
                m_activeEnemyHealth = 0.0f;
                m_activeEnemyMaxHealth = 0.0f;
                message << "; Rowan was defeated";
            }
        }
        m_lastAction = message.str();
        return m_lastAction;
    }

    std::string RPGDemoSession::AllocateStat(const std::string& statName)
    {
        auto* character = m_characters ? m_characters->GetCharacter(m_playerCharacterId) : nullptr;
        if (!character || character->freeStatPoints <= 0)
        {
            return "No free stat points available";
        }
        const int before = character->freeStatPoints;
        m_characters->AllocateStatPoint(m_playerCharacterId, statName);
        if (character->freeStatPoints < before)
        {
            m_lastAction = "Allocated +1 " + statName;
        }
        return m_lastAction;
    }

    std::string RPGDemoSession::Flee()
    {
        if (m_activeEncounterId == 0 || !m_combat)
        {
            return "No active encounter to flee from";
        }

        m_combat->EndEncounter(m_activeEncounterId);
        m_combat->ResetCombo(m_playerCharacterId);
        m_currentAreaId = 1;
        m_activeEncounterId = 0;
        m_activeEnemyId = 0;
        m_activeEnemyName.clear();
        m_activeEnemyHealth = 0.0f;
        m_activeEnemyMaxHealth = 0.0f;
        m_lastAction = "Escaped back to Oakhollow";
        return m_lastAction;
    }

    void RPGDemoSession::FinishEnemy()
    {
        m_combat->EndEncounter(m_activeEncounterId);
        m_combat->ResetCombo(m_playerCharacterId);
        m_characters->AddXP(m_playerCharacterId, 50);
        m_inventory->AddItem(m_playerInventory, 1, 1);

        Spark::NativeDiagnostics::QuestReportProgress(m_playerCharacterId, QuestCode::Kill, m_activeEnemyId, 1);
        if (m_currentAreaId == 2)
        {
            m_inventory->AddItem(m_playerInventory, 200, 1);
            Spark::NativeDiagnostics::QuestReportProgress(m_playerCharacterId, QuestCode::Collect, 200, 1);
        }
        CompleteFinishedQuests();

        m_activeEncounterId = 0;
        m_activeEnemyId = 0;
        m_activeEnemyName.clear();
        m_activeEnemyHealth = 0.0f;
        m_activeEnemyMaxHealth = 0.0f;
    }

    void RPGDemoSession::CompleteFinishedQuests()
    {
        for (const uint32_t questId : Spark::NativeDiagnostics::QuestGetActive(m_playerCharacterId))
        {
            if (!Spark::NativeDiagnostics::QuestIsComplete(m_playerCharacterId, questId))
            {
                continue;
            }

            // With a quest policy installed (the RPG gameplay bridge in the shipped module) the engine
            // leaves item rewards to the module, and the session owns the player's pack. Pay the items
            // before committing the completion and restore the pack if any of them do not fit, so a full
            // pack keeps the quest active and retryable instead of destroying the reward.
            const RPGInventoryData packBeforeReward = m_playerInventory;
            Spark::NativeQuestDefinition definition;
            const bool hasDefinition = Spark::NativeDiagnostics::QuestGetDefinition(questId, definition);
            bool rewardDelivered = true;
            if (hasDefinition && m_characters->HasQuestPolicy())
            {
                for (const auto& [itemId, count] : definition.itemRewards)
                {
                    const int wanted = static_cast<int>(count);
                    if (m_inventory->AddItem(m_playerInventory, itemId, wanted) != wanted)
                    {
                        rewardDelivered = false;
                        break;
                    }
                }
            }

            if (!rewardDelivered || !Spark::NativeDiagnostics::QuestComplete(m_playerCharacterId, questId))
            {
                m_playerInventory = packBeforeReward;
            }
        }
    }

    std::string RPGDemoSession::Rest()
    {
        auto* character = m_characters ? m_characters->GetCharacter(m_playerCharacterId) : nullptr;
        const auto* area = m_world ? m_world->GetArea(m_currentAreaId) : nullptr;
        if (!character || !area)
        {
            return "RPG demo session is not available";
        }
        if (m_activeEncounterId != 0 || !area->isSafeZone)
        {
            return "Resting is only available outside combat in a safe area";
        }

        character->currentHealth = character->maxHealth;
        character->currentMana = character->maxMana;
        m_lastAction = "Rested at the Oakhollow inn; health and mana restored";
        return m_lastAction;
    }

    std::string RPGDemoSession::Talk(uint32_t npcId)
    {
        const auto* npc = m_npcs ? m_npcs->GetNPC(npcId) : nullptr;
        if (!npc)
        {
            return "Unknown NPC: " + std::to_string(npcId);
        }
        if (m_activeEncounterId != 0)
        {
            return "Cannot start a conversation during combat";
        }
        if (npc->areaId != m_currentAreaId)
        {
            return npc->name + " is not in the current area";
        }

        Spark::NativeDiagnostics::QuestReportProgress(m_playerCharacterId, QuestCode::Talk, npcId, 1);
        CompleteFinishedQuests();

        m_lastAction = "Talked with " + npc->name;
        if (npc->questId != 0)
        {
            m_lastAction += " (offers quest " + std::to_string(npc->questId) + ')';
        }
        return m_lastAction;
    }

    std::string RPGDemoSession::UseItem(uint32_t itemId)
    {
        auto* character = m_characters ? m_characters->GetCharacter(m_playerCharacterId) : nullptr;
        const auto* item = m_inventory ? m_inventory->GetItem(itemId) : nullptr;
        if (!character || !item)
        {
            return item ? "RPG demo session is not available" : "Unknown item: " + std::to_string(itemId);
        }
        if (!item->isConsumable)
        {
            return item->name + " is not consumable";
        }
        if (!m_inventory->HasItem(m_playerInventory, itemId))
        {
            return item->name + " is not in the inventory";
        }

        const float oldHealth = character->currentHealth;
        const float oldMana = character->currentMana;
        character->currentHealth = std::min(character->maxHealth, character->currentHealth + item->healAmount);
        character->currentMana = std::min(character->maxMana, character->currentMana + item->manaRestore);
        if (character->currentHealth == oldHealth && character->currentMana == oldMana)
        {
            return item->name + " is not needed right now";
        }

        m_inventory->RemoveItem(m_playerInventory, itemId, 1);
        m_lastAction = "Used " + item->name;
        return m_lastAction;
    }

    std::string RPGDemoSession::AcceptQuest(uint32_t questId)
    {
        if (m_playerCharacterId == 0)
        {
            return "RPG demo session is not available";
        }

        return Spark::NativeDiagnostics::QuestStart(m_playerCharacterId, questId)
                   ? "Accepted quest " + std::to_string(questId)
                   : "Quest " + std::to_string(questId) + " is unavailable or already active";
    }

    std::string RPGDemoSession::GetObjectiveSummary() const
    {
        const auto progress = Spark::NativeDiagnostics::QuestCaptureEntityState(m_playerCharacterId);
        for (const auto& quest : progress)
        {
            if (quest.state != QuestCode::Active)
            {
                continue;
            }
            Spark::NativeQuestDefinition def;
            if (!Spark::NativeDiagnostics::QuestGetDefinition(quest.questId, def))
            {
                continue;
            }
            for (size_t i = 0; i < def.objectives.size(); ++i)
            {
                const auto& objective = def.objectives[i];
                const auto count = i < quest.objectiveCounts.size() ? quest.objectiveCounts[i] : 0u;
                if (count < objective.requiredCount)
                {
                    return def.name + " - " + objective.description + " (" + std::to_string(count) + "/" +
                           std::to_string(objective.requiredCount) + ")";
                }
            }
            return def.name + " - objectives met";
        }
        return "Check nearby townsfolk for quests";
    }

    std::string RPGDemoSession::GetStatusString() const
    {
        const auto* character = m_characters ? m_characters->GetCharacter(m_playerCharacterId) : nullptr;
        const auto* area = m_world ? m_world->GetArea(m_currentAreaId) : nullptr;
        if (!character || !area || !m_inventory)
        {
            return "RPG demo session is not available";
        }

        std::ostringstream status;
        status << "=== Oakhollow Adventure ===\n";
        status << character->name << " - " << GetClassName(character->classId) << " Lv" << character->level << " (XP "
               << character->xp << '/' << character->xpToNextLevel << ")\n";
        status << "HP " << static_cast<int>(character->currentHealth) << '/' << static_cast<int>(character->maxHealth)
               << " | MP " << static_cast<int>(character->currentMana) << '/' << static_cast<int>(character->maxMana)
               << "\n";
        status << "Area: " << area->name << " | Gold: " << m_playerInventory.currency
               << " | Carry: " << m_inventory->GetTotalWeight(m_playerInventory) << '/' << m_playerInventory.maxWeight
               << " kg\n";
        status << "Objective: " << GetObjectiveSummary() << '\n';
        status << "Active quests: " << Spark::NativeDiagnostics::QuestGetActive(m_playerCharacterId).size() << '\n';
        if (m_activeEncounterId != 0)
        {
            status << "Enemy: " << m_activeEnemyName << " (HP " << static_cast<int>(m_activeEnemyHealth) << ")\n";
        }
        status << "Last action: " << m_lastAction;
        return status.str();
    }

    std::string RPGDemoSession::SerializeState() const
    {
        const CharacterData* character = m_characters ? m_characters->GetCharacter(m_playerCharacterId) : nullptr;
        if (!character || !m_npcs || !m_world || !m_world->GetArea(m_currentAreaId))
        {
            return {};
        }

        const auto questState = Spark::NativeDiagnostics::QuestCaptureEntityState(m_playerCharacterId);
        std::ostringstream snapshot;
        snapshot << std::setprecision(std::numeric_limits<float>::max_digits10) << "RPGDEMO " << kRPGDemoSnapshotVersion
                 << ' ' << static_cast<int>(character->classId) << ' ' << character->level << ' ' << character->xp
                 << ' ' << character->xpToNextLevel << ' ' << character->currentHealth << ' ' << character->maxHealth
                 << ' ' << character->currentMana << ' ' << character->maxMana << ' ' << character->baseStats.strength
                 << ' ' << character->baseStats.dexterity << ' ' << character->baseStats.intelligence << ' '
                 << character->baseStats.wisdom << ' ' << character->baseStats.constitution << ' '
                 << character->baseStats.charisma << ' ' << character->freeStatPoints << ' ' << m_currentAreaId << ' '
                 << static_cast<uint64_t>(m_encounterOrdinal) << ' ' << m_activeEnemyId << ' ' << m_activeEnemyHealth
                 << ' ' << std::quoted(m_activeEnemyName) << ' ' << m_playerInventory.maxSlots << ' '
                 << m_playerInventory.maxWeight << ' ' << m_playerInventory.currency << ' '
                 << m_playerInventory.slots.size();
        for (const RPGItemStack& item : m_playerInventory.slots)
        {
            snapshot << ' ' << item.itemDefId << ' ' << item.count;
        }

        snapshot << ' ' << character->equipment.size();
        for (const EquipmentBonus& equipment : character->equipment)
        {
            snapshot << ' ' << equipment.itemId << ' ' << equipment.statBonus.strength << ' '
                     << equipment.statBonus.dexterity << ' ' << equipment.statBonus.intelligence << ' '
                     << equipment.statBonus.wisdom << ' ' << equipment.statBonus.constitution << ' '
                     << equipment.statBonus.charisma;
            for (float resistance : equipment.resistances)
            {
                snapshot << ' ' << resistance;
            }
        }

        snapshot << ' ' << questState.size();
        for (const Spark::NativeQuestProgress& quest : questState)
        {
            snapshot << ' ' << quest.questId << ' ' << static_cast<int>(quest.state) << ' '
                     << quest.objectiveCounts.size();
            for (uint32_t count : quest.objectiveCounts)
            {
                snapshot << ' ' << count;
            }
        }

        const NPCSystemSnapshot npcState = m_npcs->CaptureState();
        snapshot << ' ' << npcState.worldTime << ' ' << npcState.worldHour << ' ' << npcState.npcs.size();
        for (const NPCPersistentState& npc : npcState.npcs)
        {
            snapshot << ' ' << npc.npcId << ' ' << npc.dispositionValue << ' ' << static_cast<int>(npc.behavior) << ' '
                     << npc.posX << ' ' << npc.posY << ' ' << npc.posZ << ' ' << npc.currentWaypointIndex << ' '
                     << npc.waypointWaitTimer;
        }
        return snapshot.str();
    }

    bool RPGDemoSession::CanRestoreState(const std::string& serializedState) const
    {
        RPGDemoSnapshot snapshot;
        return m_characters && m_characters->GetCharacter(m_playerCharacterId) && m_combat &&
               ParseRPGDemoSnapshot(serializedState, m_inventory, m_npcs, m_world, snapshot);
    }

    bool RPGDemoSession::RestoreState(const std::string& serializedState)
    {
        if (!m_characters || !m_combat || !m_inventory || !m_npcs || !m_world)
        {
            return false;
        }

        RPGDemoSnapshot snapshot;
        if (!ParseRPGDemoSnapshot(serializedState, m_inventory, m_npcs, m_world, snapshot))
        {
            return false;
        }

        CharacterData* character = m_characters->GetCharacter(m_playerCharacterId);
        if (!character)
        {
            return false;
        }

        // Loading replaces the current hero's state. Reset() starts a new adventure and allocates
        // a new character ID, invalidating the identity used by quests and other character references.
        if (m_activeEncounterId != 0)
        {
            m_combat->EndEncounter(m_activeEncounterId);
            m_activeEncounterId = 0;
        }
        m_combat->ClearCharacterState(m_playerCharacterId);
        character->classId = snapshot.characterClass;
        character->level = snapshot.level;
        character->xp = snapshot.xp;
        character->xpToNextLevel = snapshot.xpToNextLevel;
        character->currentHealth = snapshot.currentHealth;
        character->maxHealth = snapshot.maxHealth;
        character->currentMana = snapshot.currentMana;
        character->maxMana = snapshot.maxMana;
        character->baseStats = snapshot.stats;
        character->equipment = snapshot.equipment;
        character->freeStatPoints = snapshot.freeStatPoints;

        Spark::NativeDiagnostics::QuestClearEntityState(m_playerCharacterId);
        if (!Spark::NativeDiagnostics::QuestRestoreEntityState(m_playerCharacterId, snapshot.quests))
        {
            Reset(snapshot.characterClass);
            return false;
        }

        m_playerInventory = std::move(snapshot.inventory);
        m_currentAreaId = snapshot.areaId;
        m_encounterOrdinal = static_cast<size_t>(snapshot.encounterOrdinal);
        m_activeEnemyId = snapshot.activeEnemyId;
        m_activeEnemyName = std::move(snapshot.activeEnemyName);
        m_activeEnemyHealth = snapshot.activeEnemyHealth;
        // Save versions 2 and 3 carry remaining HP only. Use the travel definition for the full
        // value, preserving older records even if a mod has changed or retired that encounter.
        m_activeEnemyMaxHealth = 0.0f;
        if (m_activeEnemyId != 0)
        {
            m_activeEnemyMaxHealth = std::max(snapshot.activeEnemyHealth, 35.0f);
            const auto& encounters = m_world->GetArea(m_currentAreaId)->encounters;
            for (const auto& enemy : encounters)
            {
                if (enemy.enemyId == m_activeEnemyId)
                {
                    m_activeEnemyMaxHealth = std::max(snapshot.activeEnemyHealth, EnemyMaximumHealth(enemy));
                    break;
                }
            }
        }
        m_activeEncounterId = m_activeEnemyId == 0 ? 0 : m_combat->StartEncounter(m_playerCharacterId, m_activeEnemyId);
        // The NPC snapshot was validated during parsing, so this is the last step that can reject it.
        if ((m_activeEnemyId != 0 && m_activeEncounterId == 0) || !m_npcs->RestoreState(snapshot.npcs))
        {
            Reset(snapshot.characterClass);
            return false;
        }
        m_lastAction = "Loaded saved Oakhollow adventure";
        return true;
    }

} // namespace RPG
