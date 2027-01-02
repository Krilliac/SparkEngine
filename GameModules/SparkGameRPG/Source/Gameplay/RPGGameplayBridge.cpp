#include "RPGGameplayBridge.h"

#include "Character/RPGCharacterSystem.h"
#include "Enums/RPGEnums.h"
#include <Spark/IDialogueService.h>
#include <Spark/ModuleLog.h>

#ifdef SPARK_HAS_IMGUI
#include <imgui.h>
#endif

#include <algorithm>
#include <sstream>

namespace RPG
{
    namespace
    {
        Spark::DialogueSystem* ResolveDialogue(Spark::IEngineContext* context)
        {
            return Spark::NativeDiagnostics::ResolveNativeDialogue(context);
        }

        uint32_t ParseUintOrZero(const std::string& value)
        {
            if (value.empty())
            {
                return 0;
            }
            try
            {
                return static_cast<uint32_t>(std::stoul(value));
            }
            catch (...)
            {
                return 0;
            }
        }
    } // namespace

    RPGGameplayBridge::~RPGGameplayBridge()
    {
        if (m_context)
        {
            Shutdown();
        }
    }

    bool RPGGameplayBridge::Initialize(Spark::IEngineContext* context, RPGCharacterSystem* characterSystem)
    {
        if (!context || m_context)
        {
            return false;
        }

        m_context = context;
        m_characterSystem = characterSystem;
        m_registeredDialogueTrees = 0;

        Spark::NativeDiagnostics::QuestSetPolicy(this, &CanStartThunk, &OnStartedThunk, &OnProgressThunk,
                                                 &OnCompletedThunk, this);
        if (m_characterSystem)
        {
            m_characterSystem->SetQuestPolicyOwner(this);
        }
        RegisterRPGQuests();
        RegisterRPGDialogueTrees();
        RegisterDialogueHooks();

        Spark::ModuleLog::Info(m_context, "[RPG] Gameplay bridge initialized (engine quest/dialogue)");
        return true;
    }

    void RPGGameplayBridge::Shutdown()
    {
        if (!m_context)
        {
            return;
        }

        // Remove callbacks and module dialogue trees before unloading their code.
        if (auto* dialogue = ResolveDialogue(m_context))
        {
            Spark::NativeDiagnostics::DialogueCleanupModule(dialogue, "rpg_blacksmith", this);
        }
        Spark::NativeDiagnostics::QuestSetPolicy(this, nullptr, nullptr, nullptr, nullptr, nullptr);
        if (m_characterSystem)
        {
            m_characterSystem->ClearQuestPolicyOwner(this);
        }
        m_context = nullptr;
        m_characterSystem = nullptr;
        m_registeredDialogueTrees = 0;
    }

    size_t RPGGameplayBridge::GetRegisteredQuestCount() const
    {
        // QuestSystem does not currently expose quest registry size directly.
        // Keep the canonical count in this bridge definition block.
        return 6;
    }

    bool RPGGameplayBridge::CanStartThunk(uint32_t entityId, const Spark::NativeQuestDefinition& questDef,
                                          void* userData)
    {
        return static_cast<const RPGGameplayBridge*>(userData)->CanStartQuest(entityId, questDef);
    }

    void RPGGameplayBridge::OnStartedThunk(uint32_t entityId, const Spark::NativeQuestDefinition& questDef,
                                           void* userData)
    {
        static_cast<RPGGameplayBridge*>(userData)->OnQuestStarted(entityId, questDef);
    }

    void RPGGameplayBridge::OnProgressThunk(uint32_t entityId, uint32_t questId,
                                            const Spark::NativeQuestObjective& objective, void* userData)
    {
        static_cast<RPGGameplayBridge*>(userData)->OnObjectiveProgress(entityId, questId, objective);
    }

    void RPGGameplayBridge::OnCompletedThunk(uint32_t entityId, const Spark::NativeQuestDefinition& questDef,
                                             void* userData)
    {
        static_cast<RPGGameplayBridge*>(userData)->OnQuestCompleted(entityId, questDef);
    }

    bool RPGGameplayBridge::CanStartQuest(uint32_t entityId, const Spark::NativeQuestDefinition& questDef) const
    {
        if (!m_characterSystem)
        {
            return true;
        }

        const auto* character = m_characterSystem->GetCharacter(entityId);
        if (!character)
        {
            return true;
        }

        return static_cast<uint32_t>(character->level) >= questDef.requiredLevel;
    }

    void RPGGameplayBridge::OnQuestStarted(uint32_t entityId, const Spark::NativeQuestDefinition& questDef)
    {
        Spark::ModuleLog::Info(m_context, "[RPG] Quest started through engine system: {} (entity={})",
                               questDef.name.c_str(), entityId);
    }

    void RPGGameplayBridge::OnObjectiveProgress(uint32_t entityId, uint32_t questId,
                                                const Spark::NativeQuestObjective& objective)
    {
        Spark::ModuleLog::Debug(m_context, "[RPG] Objective update entity={} quest={} '{}' ({}/{})", entityId, questId,
                                objective.description.c_str(), objective.currentCount, objective.requiredCount);
    }

    void RPGGameplayBridge::OnQuestCompleted(uint32_t entityId, const Spark::NativeQuestDefinition& questDef)
    {
        if (m_characterSystem)
        {
            m_characterSystem->AddXP(entityId, questDef.xpReward);
        }
        Spark::ModuleLog::Info(m_context, "[RPG] Quest completed through engine system: {} (entity={})",
                               questDef.name.c_str(), entityId);
    }

    void RPGGameplayBridge::RegisterRPGQuests()
    {
        Spark::NativeQuestDefinition wolfHunt;
        wolfHunt.questId = 1;
        wolfHunt.name = "Shadow Wolves";
        wolfHunt.description = "Clear the shadow wolves threatening Oakhollow village.";
        wolfHunt.requiredLevel = 1;
        wolfHunt.objectives.push_back({"Slay shadow wolves", QuestCode::Kill, 100, 5});
        wolfHunt.xpReward = 50;
        wolfHunt.itemRewards = {{1, 3}};
        Spark::NativeDiagnostics::QuestRegister(wolfHunt);

        Spark::NativeQuestDefinition herbGather;
        herbGather.questId = 2;
        herbGather.name = "Healing Herbs";
        herbGather.description = "Gather moonpetal herbs from the forest to make healing salves.";
        herbGather.requiredLevel = 2;
        herbGather.prerequisiteQuestId = 1;
        herbGather.objectives.push_back({"Gather moonpetal herbs", QuestCode::Collect, 200, 8});
        herbGather.xpReward = 75;
        herbGather.itemRewards = {{2, 5}};
        Spark::NativeDiagnostics::QuestRegister(herbGather);

        Spark::NativeQuestDefinition investigate;
        investigate.questId = 3;
        investigate.name = "The Dark Below";
        investigate.description = "Speak with the hermit in Thornwood about the ancient crypt.";
        investigate.requiredLevel = 3;
        investigate.prerequisiteQuestId = 2;
        investigate.objectives.push_back({"Speak with the forest hermit", QuestCode::Talk, 5, 1});
        investigate.xpReward = 60;
        Spark::NativeDiagnostics::QuestRegister(investigate);

        Spark::NativeQuestDefinition cryptExplore;
        cryptExplore.questId = 4;
        cryptExplore.name = "Descent into Darkness";
        cryptExplore.description = "Explore the Shadow Crypt and defeat the necromancer.";
        cryptExplore.requiredLevel = 5;
        cryptExplore.prerequisiteQuestId = 3;
        cryptExplore.objectives.push_back({"Reach the crypt's inner sanctum", QuestCode::Reach, 3, 1});
        cryptExplore.objectives.push_back({"Defeat the necromancer", QuestCode::Kill, 204, 1});
        cryptExplore.xpReward = 200;
        cryptExplore.itemRewards = {{3, 1}};
        Spark::NativeDiagnostics::QuestRegister(cryptExplore);

        Spark::NativeQuestDefinition merchantEscort;
        merchantEscort.questId = 5;
        merchantEscort.name = "Safe Passage";
        merchantEscort.description = "Escort the merchant through Mirefen Swamp.";
        merchantEscort.requiredLevel = 4;
        merchantEscort.objectives.push_back({"Guide the merchant to safety", QuestCode::Custom, 500, 1});
        merchantEscort.xpReward = 120;
        Spark::NativeDiagnostics::QuestRegister(merchantEscort);

        Spark::NativeQuestDefinition castleSiege;
        castleSiege.questId = 6;
        castleSiege.name = "The Fallen Keep";
        castleSiege.description = "Retake Thornwall Castle from the undead legion.";
        castleSiege.requiredLevel = 8;
        castleSiege.prerequisiteQuestId = 4;
        castleSiege.objectives.push_back({"Eliminate undead soldiers", QuestCode::Kill, 600, 10});
        castleSiege.objectives.push_back({"Breach the inner gate", QuestCode::Interact, 601, 1});
        castleSiege.objectives.push_back({"Defeat the Death Knight", QuestCode::Kill, 602, 1});
        castleSiege.xpReward = 500;
        castleSiege.itemRewards = {{4, 1}};
        Spark::NativeDiagnostics::QuestRegister(castleSiege);
    }

    void RPGGameplayBridge::RegisterRPGDialogueTrees()
    {
        auto* dialogue = Spark::NativeDiagnostics::ResolveDialogueService(m_context);
        if (!dialogue)
        {
            return;
        }

        std::vector<Spark::DialogueNode> nodes;

        Spark::DialogueNode startNode;
        startNode.id = "100";
        startNode.type = Spark::DialogueNodeType::Choice;
        startNode.speakerName = "Grimjaw the Blacksmith";
        startNode.text = "Welcome, traveler. What can I do for you?";
        Spark::DialogueChoice forgeChoice;
        forgeChoice.text = "I need a weapon forged.";
        forgeChoice.nextNodeId = "101";

        Spark::DialogueChoice strengthChoice;
        strengthChoice.text = "[Strength 12] Arm wrestle for a discount?";
        strengthChoice.nextNodeId = "103";
        strengthChoice.condition = "rpg_stat_gte:strength,12";

        Spark::DialogueChoice farewellChoice;
        farewellChoice.text = "Nothing, farewell.";
        farewellChoice.nextNodeId = "199";

        startNode.choices.push_back(std::move(forgeChoice));
        startNode.choices.push_back(std::move(strengthChoice));
        startNode.choices.push_back(std::move(farewellChoice));
        nodes.push_back(startNode);

        Spark::DialogueNode forge;
        forge.id = "101";
        forge.type = Spark::DialogueNodeType::Text;
        forge.speakerName = "Grimjaw the Blacksmith";
        forge.text = "Bring me iron ore and I'll forge something worthy of a hero.";
        forge.nextNodeId = "199";
        nodes.push_back(forge);

        Spark::DialogueNode checkSuccess;
        checkSuccess.id = "103";
        checkSuccess.type = Spark::DialogueNodeType::Event;
        checkSuccess.eventName = "rpg.startQuest";
        checkSuccess.eventData = "1";
        checkSuccess.nextNodeId = "104";
        nodes.push_back(checkSuccess);

        Spark::DialogueNode rewardText;
        rewardText.id = "104";
        rewardText.type = Spark::DialogueNodeType::Text;
        rewardText.speakerName = "Grimjaw the Blacksmith";
        rewardText.text = "By the forge! You beat me. I'll mark a hunt contract for you.";
        rewardText.nextNodeId = "199";
        nodes.push_back(rewardText);

        Spark::DialogueNode end;
        end.id = "199";
        end.type = Spark::DialogueNodeType::End;
        nodes.push_back(end);

        dialogue->RegisterDialogue("rpg_blacksmith", "100", nodes);
        m_registeredDialogueTrees = 1;
    }

    void RPGGameplayBridge::RegisterDialogueHooks()
    {
        auto* dialogue = ResolveDialogue(m_context);
        if (!dialogue)
        {
            return;
        }

        Spark::NativeDiagnostics::DialogueRegisterCondition(
            dialogue, "rpg_stat_gte",
            [](std::string_view param, void* userData)
            {
                const auto* self = static_cast<const RPGGameplayBridge*>(userData);
                const auto sep = param.find(',');
                if (sep == std::string::npos)
                {
                    return false;
                }

                const std::string statName(param.substr(0, sep));
                float requiredValue = 0.0f;
                try
                {
                    requiredValue = std::stof(std::string(param.substr(sep + 1)));
                }
                catch (const std::exception&)
                {
                    return false;
                }
                const uint32_t characterId = self->GetActiveDialogueCharacter();
                if (characterId == 0)
                {
                    return false;
                }

                return self->LookupCharacterStat(characterId, statName) >= requiredValue;
            },
            this, this);

        Spark::NativeDiagnostics::DialogueRegisterEventAction(
            dialogue, "rpg.startQuest",
            [](std::string_view payload, void* userData)
            {
                const auto* self = static_cast<const RPGGameplayBridge*>(userData);
                const uint32_t questId = ParseUintOrZero(std::string(payload));
                const uint32_t characterId = self->GetActiveDialogueCharacter();
                if (questId == 0 || characterId == 0)
                {
                    return;
                }
                Spark::NativeDiagnostics::QuestStart(characterId, questId);
            },
            this, this);
    }

    uint32_t RPGGameplayBridge::GetActiveDialogueCharacter() const
    {
        const auto* dialogue = ResolveDialogue(m_context);
        if (!dialogue)
        {
            return 0;
        }

        return ParseUintOrZero(Spark::NativeDiagnostics::DialogueGetVariable(dialogue, "rpg.characterId"));
    }

    float RPGGameplayBridge::LookupCharacterStat(uint32_t characterId, const std::string& statName) const
    {
        if (!m_characterSystem)
        {
            return 0.0f;
        }

        const auto stats = m_characterSystem->ComputeEffectiveStats(characterId);
        if (statName == "strength")
        {
            return stats.strength;
        }
        if (statName == "dexterity")
        {
            return stats.dexterity;
        }
        if (statName == "intelligence")
        {
            return stats.intelligence;
        }
        if (statName == "wisdom")
        {
            return stats.wisdom;
        }
        if (statName == "constitution")
        {
            return stats.constitution;
        }
        if (statName == "charisma")
        {
            return stats.charisma;
        }

        return 0.0f;
    }

    void RPGGameplayBridge::RenderDebugUI()
    {
#ifdef SPARK_HAS_IMGUI
        if (ImGui::TreeNode("RPG Gameplay Bridge"))
        {
            ImGui::Text("Quest policy installed: %s",
                        Spark::NativeDiagnostics::QuestIsPolicyOwnedBy(this) ? "Yes" : "No");
            ImGui::Text("Registered quests: %zu", GetRegisteredQuestCount());
            ImGui::Text("Registered dialogue trees: %zu", m_registeredDialogueTrees);
            ImGui::TreePop();
        }
#endif
    }

} // namespace RPG
