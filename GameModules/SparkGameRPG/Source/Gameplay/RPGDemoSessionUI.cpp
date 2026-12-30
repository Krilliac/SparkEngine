/**
 * @file RPGDemoSessionUI.cpp
 * @brief Editor controls for the playable SparkGameRPG showcase
 */

#include "RPGDemoSession.h"
#include "RPGGameplayBridge.h"

#include "Character/RPGCharacterSystem.h"
#include "Combat/RPGCombatSystem.h"
#include "NPC/RPGNPCSystem.h"
#include "World/RPGWorldSetup.h"

#include "Enums/RPGEnums.h"
#include <Spark/NativeDiagnostics.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <string>

#ifdef SPARK_HAS_IMGUI
#include <Spark/UiTheme.h>
#include <imgui.h>
#endif

namespace RPG
{
#ifdef SPARK_HAS_IMGUI
    namespace
    {
        float RpgUiScale()
        {
            if (const auto* block = Spark::Ui::Sdk::Runtime(); block != nullptr && block->scale > 0.0f)
            {
                return block->scale;
            }
            const ImGuiStyle& style = ImGui::GetStyle();
            return std::max(0.5f, style.FontScaleMain * style.FontScaleDpi);
        }

        float RpgPx(float logical)
        {
            return logical * RpgUiScale();
        }

        // Only share a row when the next control fits at the active font size.
        void JoinIfFits(const char* label, bool button = true)
        {
            const auto& style = ImGui::GetStyle();
            const float width = ImGui::CalcTextSize(label).x + (button ? 2.0f * style.FramePadding.x : 0.0f);
            const float right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
            if (ImGui::GetItemRectMax().x + style.ItemSpacing.x + width <= right)
            {
                ImGui::SameLine();
            }
        }

        const char* ClassLabel(CharacterClass cls)
        {
            switch (cls)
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
                return "Adventurer";
            }
        }

        const char* SlotLabel(ItemSlot slot)
        {
            switch (slot)
            {
            case ItemSlot::Head:
                return "Head";
            case ItemSlot::Chest:
                return "Chest";
            case ItemSlot::Legs:
                return "Legs";
            case ItemSlot::Feet:
                return "Feet";
            case ItemSlot::Hands:
                return "Hands";
            case ItemSlot::MainHand:
                return "Main Hand";
            case ItemSlot::OffHand:
                return "Off Hand";
            case ItemSlot::Ring:
                return "Ring";
            case ItemSlot::Amulet:
                return "Amulet";
            default:
                return "Pack";
            }
        }
    } // namespace
#endif

    void RPGDemoSession::RenderDebugUI([[maybe_unused]] RPGGameplayBridge* bridge)
    {
#ifdef SPARK_HAS_IMGUI
        using Spark::Ui::Sdk::UiRole;

        const ImGuiViewport* vp = ImGui::GetMainViewport();
        if (vp)
        {
            ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + RpgPx(16.0f), vp->WorkPos.y + RpgPx(16.0f)),
                                    ImGuiCond_FirstUseEver);
            const float margin = RpgPx(32.0f);
            const ImVec2 initSz(std::clamp(vp->WorkSize.x - margin, 1.0f, RpgPx(510.0f)),
                                std::clamp(vp->WorkSize.y - margin, 1.0f, RpgPx(492.0f)));
            ImGui::SetNextWindowSize(initSz, ImGuiCond_FirstUseEver);
        }

        if (!ImGui::Begin("Oakhollow Adventure - RPG HUD"))
        {
            ImGui::End();
            return;
        }

        const auto* character = m_characters ? m_characters->GetCharacter(m_playerCharacterId) : nullptr;
        const auto* area = m_world ? m_world->GetArea(m_currentAreaId) : nullptr;
        if (!character || !area || !m_inventory)
        {
            ImGui::TextDisabled("RPG session unavailable");
            ImGui::End();
            return;
        }

        const ImVec4 accentCol =
            ImGui::ColorConvertU32ToFloat4(Spark::Ui::Sdk::Color(UiRole::Accent, Spark::Ui::Sdk::kFallbackWarning));
        const ImVec4 okCol =
            ImGui::ColorConvertU32ToFloat4(Spark::Ui::Sdk::Color(UiRole::Success, Spark::Ui::Sdk::kFallbackSuccess));
        const ImVec4 warnCol =
            ImGui::ColorConvertU32ToFloat4(Spark::Ui::Sdk::Color(UiRole::Warning, Spark::Ui::Sdk::kFallbackWarning));
        const ImVec4 errCol =
            ImGui::ColorConvertU32ToFloat4(Spark::Ui::Sdk::Color(UiRole::Error, Spark::Ui::Sdk::kFallbackError));
        const ImVec4 manaCol =
            ImGui::ColorConvertU32ToFloat4(Spark::Ui::Sdk::Color(UiRole::Info, Spark::Ui::Sdk::kFallbackSuccess));

        ImGui::PushTextWrapPos(0.0f);
        // --- Character Header & Vitals ---
        ImGui::TextColored(accentCol, "%s  |  %s Lv%d", character->name.c_str(), ClassLabel(character->classId),
                           character->level);
        const std::string region = "Gold: " + std::to_string(m_playerInventory.currency) +
                                   " g  |  Area: " + area->name + (area->isSafeZone ? " [SAFE]" : " [WILDERNESS]");
        JoinIfFits(region.c_str(), false);
        ImGui::TextUnformatted(region.c_str());

        const float available = ImGui::GetContentRegionAvail().x;
        const float half = (available - ImGui::GetStyle().ItemSpacing.x) * 0.5f;
        const float labelWidth = ImGui::CalcTextSize("Pack 100.0 / 100 kg").x;
        const bool paired = half >= labelWidth + ImGui::GetStyle().FramePadding.x * 2.0f;
        const ImVec2 barSz(paired ? half : available, std::max(RpgPx(16.0f), ImGui::GetTextLineHeight()));
        const float hpFrac = character->maxHealth > 0.0f
                                 ? std::clamp(character->currentHealth / character->maxHealth, 0.0f, 1.0f)
                                 : 0.0f;
        char hpTxt[48];
        std::snprintf(hpTxt, sizeof(hpTxt), "HP %.0f / %.0f", character->currentHealth, character->maxHealth);
        ImGui::PushStyleColor(ImGuiCol_PlotHistogram, hpFrac <= 0.3f ? errCol : okCol);
        ImGui::ProgressBar(hpFrac, barSz, hpTxt);
        ImGui::PopStyleColor();

        if (paired)
        {
            ImGui::SameLine();
        }
        const float mpFrac =
            character->maxMana > 0.0f ? std::clamp(character->currentMana / character->maxMana, 0.0f, 1.0f) : 0.0f;
        char mpTxt[48];
        std::snprintf(mpTxt, sizeof(mpTxt), "MP %.0f / %.0f", character->currentMana, character->maxMana);
        ImGui::PushStyleColor(ImGuiCol_PlotHistogram, manaCol);
        ImGui::ProgressBar(mpFrac, barSz, mpTxt);
        ImGui::PopStyleColor();

        const float xpFrac =
            character->xpToNextLevel > 0
                ? std::clamp(static_cast<float>(character->xp) / static_cast<float>(character->xpToNextLevel), 0.0f,
                             1.0f)
                : 0.0f;
        char xpTxt[48];
        std::snprintf(xpTxt, sizeof(xpTxt), "XP %u / %u", character->xp, character->xpToNextLevel);
        ImGui::ProgressBar(xpFrac, barSz, xpTxt);
        if (paired)
        {
            ImGui::SameLine();
        }
        const float carryWeight = m_inventory->GetTotalWeight(m_playerInventory);
        const float wtFrac = m_playerInventory.maxWeight > 0.0f
                                 ? std::clamp(carryWeight / m_playerInventory.maxWeight, 0.0f, 1.0f)
                                 : 0.0f;
        char wtTxt[48];
        std::snprintf(wtTxt, sizeof(wtTxt), "Pack %.1f / %.0f kg", carryWeight, m_playerInventory.maxWeight);
        ImGui::ProgressBar(wtFrac, barSz, wtTxt);

        if (!m_lastAction.empty())
        {
            ImGui::TextColored(warnCol, "> %s", m_lastAction.c_str());
        }

        ImGui::Separator();

        // --- Active Combat Encounter or Region Travel & Dialogue ---
        if (m_activeEncounterId != 0)
        {
            ImGui::TextColored(errCol, "ACTIVE ENCOUNTER: %s", m_activeEnemyName.c_str());
            const float enemyMax = std::max(1.0f, m_activeEnemyMaxHealth);
            const float enemyFrac = std::clamp(m_activeEnemyHealth / enemyMax, 0.0f, 1.0f);
            char enemyHp[64];
            std::snprintf(enemyHp, sizeof(enemyHp), "%s - %.0f / %.0f HP", m_activeEnemyName.c_str(),
                          m_activeEnemyHealth, enemyMax);
            const ImVec2 enemyBarSz(available, std::max(RpgPx(18.0f), ImGui::GetTextLineHeight()));
            ImGui::PushStyleColor(ImGuiCol_PlotHistogram, errCol);
            ImGui::ProgressBar(enemyFrac, enemyBarSz, enemyHp);
            ImGui::PopStyleColor();

            if (m_combat)
            {
                if (const ComboState* combo = m_combat->GetComboState(m_playerCharacterId);
                    combo && combo->hitCount > 0)
                {
                    ImGui::TextColored(accentCol, "COMBO %dx  (%.0f%% DMG, %.1fs window)", combo->hitCount,
                                       combo->damageMultiplier * 100.0f, combo->comboTimer);
                }
            }

            const AbilityDef* ability = GetPrimaryAbility();
            const bool abilityReady = ability && m_combat &&
                                      m_combat->IsAbilityReady(m_playerCharacterId, ability->id) &&
                                      character->currentMana >= ability->manaCost;
            if (ability)
            {
                std::string castLabel = ability->name + " (" + std::to_string(static_cast<int>(ability->manaCost)) +
                                        " MP)" + (abilityReady ? "" : " [CD/MP]");
                if (abilityReady)
                    Spark::Ui::Sdk::PushSuccessButton();
                if (ImGui::Button(castLabel.c_str()))
                {
                    Attack();
                }
                if (abilityReady)
                    Spark::Ui::Sdk::PopSuccessButton();
                JoinIfFits("Weapon Strike");
            }
            if (ImGui::Button("Weapon Strike"))
            {
                WeaponStrike();
            }
            JoinIfFits("Drink Potion");
            if (ImGui::Button("Drink Potion"))
            {
                UseItem(1);
            }
            JoinIfFits("Flee");
            if (ImGui::Button("Flee"))
            {
                Flee();
            }
        }
        else
        {
            ImGui::TextColored(accentCol, "WORLD TRAVEL & ENCOUNTERS (%s - Lv%d)", area->name.c_str(),
                               area->suggestedLevel);
            ImGui::TextDisabled("%s", area->description.c_str());

            for (size_t idx = 0; idx < area->connectedAreas.size(); ++idx)
            {
                const uint32_t connectedAreaId = area->connectedAreas[idx];
                const auto* destination = m_world->GetArea(connectedAreaId);
                if (!destination)
                    continue;
                const std::string btn =
                    "Travel -> " + destination->name +
                    (destination->isSafeZone ? " [Safe]" : " [Lv" + std::to_string(destination->suggestedLevel) + "]");
                if ((idx % 2) != 0)
                {
                    JoinIfFits(btn.c_str());
                }
                if (ImGui::Button(btn.c_str()))
                {
                    Travel(connectedAreaId);
                }
            }
            if (area->isSafeZone)
            {
                if (ImGui::Button("Rest at Oakhollow Inn (Full HP/MP)"))
                {
                    Rest();
                }
            }

            if (m_npcs)
            {
                const auto npcsHere = m_npcs->GetNPCsInArea(m_currentAreaId);
                if (!npcsHere.empty())
                {
                    ImGui::Separator();
                    ImGui::TextColored(accentCol, "NEARBY TOWNSFOLK (%zu)", npcsHere.size());
                    for (const auto* npc : npcsHere)
                    {
                        if (!npc)
                            continue;
                        ImGui::PushID(static_cast<int>(npc->npcId));
                        if (ImGui::SmallButton(("Talk: " + npc->name).c_str()))
                        {
                            Talk(npc->npcId);
                        }
                        if (npc->questId != 0)
                        {
                            const auto accept = "Accept Quest #" + std::to_string(npc->questId);
                            JoinIfFits(accept.c_str());
                            if (ImGui::SmallButton(accept.c_str()))
                            {
                                m_lastAction = AcceptQuest(npc->questId);
                            }
                        }
                        ImGui::PopID();
                    }
                }
            }
        }

        ImGui::Separator();

        ImGui::PushStyleColor(ImGuiCol_Text, accentCol);
        ImGui::TextWrapped("Objective: %s", GetObjectiveSummary().c_str());
        ImGui::PopStyleColor();

        // --- Character Sheet, Quest Journal & Pack Tabs ---
        if (ImGui::BeginTabBar("##rpg_hud_tabs"))
        {
            if (ImGui::BeginTabItem("Quests"))
            {
                const auto snapshots = Spark::NativeDiagnostics::QuestCaptureEntityState(m_playerCharacterId);
                if (snapshots.empty())
                {
                    ImGui::TextDisabled("No quests recorded yet - speak with NPCs in Oakhollow.");
                }
                for (const auto& q : snapshots)
                {
                    Spark::NativeQuestDefinition definition;
                    const auto* def =
                        Spark::NativeDiagnostics::QuestGetDefinition(q.questId, definition) ? &definition : nullptr;
                    const bool done = q.state == QuestCode::Completed;
                    ImGui::TextColored(done ? okCol : accentCol, "[%s] %s (+%u XP)", done ? "DONE" : "ACTIVE",
                                       def ? def->name.c_str() : "Quest", def ? def->xpReward : 0u);
                    if (def)
                    {
                        for (size_t i = 0; i < def->objectives.size(); ++i)
                        {
                            const uint32_t cur = i < q.objectiveCounts.size() ? q.objectiveCounts[i] : 0u;
                            const uint32_t req = std::max(1u, def->objectives[i].requiredCount);
                            const float frac =
                                std::clamp(static_cast<float>(cur) / static_cast<float>(req), 0.0f, 1.0f);
                            char objOverlay[96];
                            std::snprintf(objOverlay, sizeof(objOverlay), "%s (%u/%u)",
                                          def->objectives[i].description.c_str(), cur, req);
                            const ImVec2 qBarSz(available, std::max(RpgPx(14.0f), ImGui::GetTextLineHeight()));
                            ImGui::ProgressBar(done ? 1.0f : frac, qBarSz, objOverlay);
                        }
                    }
                }
                ImGui::EndTabItem();
            }

            if (ImGui::BeginTabItem("Inventory & Gear"))
            {
                ImGui::Text("Slots %zu / %d  |  Gold %d", m_playerInventory.slots.size(), m_playerInventory.maxSlots,
                            m_playerInventory.currency);
                uint32_t pendingItem = 0;
                for (size_t slot = 0; slot < m_playerInventory.slots.size(); ++slot)
                {
                    const auto& stack = m_playerInventory.slots[slot];
                    if (stack.IsEmpty())
                        continue;
                    const RPGItemDef* item = m_inventory->GetItem(stack.itemDefId);
                    if (!item)
                        continue;
                    ImGui::PushID(static_cast<int>(slot));
                    ImGui::BulletText("%s x%d [%s, %.1f kg]", item->name.c_str(), stack.count,
                                      RPGInventorySystem::GetRarityName(item->rarity),
                                      item->weight * static_cast<float>(stack.count));
                    if (item->isConsumable)
                    {
                        JoinIfFits("Use");
                        if (ImGui::SmallButton("Use"))
                        {
                            pendingItem = item->id;
                        }
                    }
                    ImGui::PopID();
                }

                // Using the last item in a stack erases a slot. Finish drawing every row first.
                if (pendingItem != 0)
                {
                    UseItem(pendingItem);
                }

                ImGui::Separator();
                ImGui::TextDisabled("Equipped Slots:");
                for (const auto& eq : character->equipment)
                {
                    if (eq.itemId == 0)
                        continue;
                    const RPGItemDef* item = m_inventory->GetItem(eq.itemId);
                    ImGui::BulletText("%s: %s", SlotLabel(eq.slot), item ? item->name.c_str() : "Item");
                }
                ImGui::EndTabItem();
            }

            if (ImGui::BeginTabItem("Character & Class"))
            {
                const CharacterStats eff = m_characters->ComputeEffectiveStats(m_playerCharacterId);
                if (character->freeStatPoints > 0)
                {
                    ImGui::TextColored(okCol, "Unspent Stat Points: %d", character->freeStatPoints);
                }
                struct StatRow
                {
                    const char* label;
                    const char* key;
                    float val;
                };
                const std::array<StatRow, 6> rows{{
                    {"Strength", "strength", eff.strength},
                    {"Dexterity", "dexterity", eff.dexterity},
                    {"Intelligence", "intelligence", eff.intelligence},
                    {"Wisdom", "wisdom", eff.wisdom},
                    {"Constitution", "constitution", eff.constitution},
                    {"Charisma", "charisma", eff.charisma},
                }};
                for (const auto& row : rows)
                {
                    ImGui::PushID(row.key);
                    ImGui::Text("%-13s %.0f", row.label, row.val);
                    if (character->freeStatPoints > 0)
                    {
                        ImGui::SameLine();
                        if (ImGui::SmallButton("+1"))
                        {
                            AllocateStat(row.key);
                        }
                    }
                    ImGui::PopID();
                }

                ImGui::Separator();
                ImGui::TextDisabled("Start New Adventure as Class:");
                constexpr std::array<CharacterClass, 6> classes{CharacterClass::Warrior, CharacterClass::Mage,
                                                                CharacterClass::Ranger,  CharacterClass::Cleric,
                                                                CharacterClass::Rogue,   CharacterClass::Paladin};
                for (size_t i = 0; i < classes.size(); ++i)
                {
                    if (i > 0 && (i % 3) != 0)
                        JoinIfFits(ClassLabel(classes[i]));
                    if (ImGui::SmallButton(ClassLabel(classes[i])))
                    {
                        Reset(classes[i]);
                    }
                }
                ImGui::EndTabItem();
            }

            // These controls submit bare trees. Keep them in this window instead of ImGui's fallback Debug window.
            if (ImGui::BeginTabItem("Diagnostics"))
            {
                m_world->RenderDebugUI();
                m_characters->RenderDebugUI();
                if (m_combat)
                {
                    m_combat->RenderDebugUI();
                }
                if (bridge)
                {
                    bridge->RenderDebugUI();
                }
                m_inventory->RenderDebugUI();
                if (m_npcs)
                {
                    m_npcs->RenderDebugUI();
                }
                ImGui::EndTabItem();
            }

            ImGui::EndTabBar();
        }

        ImGui::PopTextWrapPos();
        ImGui::End();
#endif
    }

} // namespace RPG
