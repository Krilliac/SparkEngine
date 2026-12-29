#pragma once

#include <Spark/ISaveService.h>
#include <Spark/SparkSDK.h>

#include "Game/TemplateRuntime.h"

#include <algorithm>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <locale>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

enum class RPGStarterQuestStage : uint8_t
{
    NotStarted,
    FindRelic,
    DefeatWarden,
    ReturnToElder,
    Complete
};

struct RPGStarterState
{
    float x = 0.0f;
    float z = 0.0f;
    float health = 100.0f;
    float enemyHealth = 60.0f;
    uint32_t gold = 0;
    uint32_t experience = 0;
    RPGStarterQuestStage questStage = RPGStarterQuestStage::NotStarted;
    bool dialogueOpen = false;
    bool enemyDefeated = false;
};

class RPGStarterModule final : public Spark::IModule
{
  public:
    Spark::ModuleInfo GetModuleInfo() const override
    {
        Spark::ModuleInfo info{};
        info.name = "RPGStarter";
        info.version = "0.3.0";
        info.sdkVersion = SPARK_SDK_VERSION;
        info.loadOrder = 1000;
        return info;
    }

    bool OnLoad(Spark::IEngineContext* context) override
    {
        m_context = context;
        ResetRuntimeHandles();
        ResetAuthoredDefaults();
        m_savedState = {};
        m_savedInventory.clear();
        m_savedRewardClaimed = false;
        m_hasSave = false;
        m_hasDiskSave = false;
        m_controlsLegendHeld = false;
        m_controlsLegendVisible = true;

        if (!m_runtime.Load(
                context, "RPGStarter", {"Startup.sparkscene", "Scenes/Village.sparkscene"},
                [this](const Spark::Templates::TemplateRuntimeScene& scene)
                {
                    m_cameraEntity = scene.Find("Main Camera");
                    m_heroEntity = scene.Find("Hero");
                    m_elderEntity = scene.Find("Village Elder");
                    m_relicEntity = scene.Find("Lost Relic");
                    m_wardenEntity = scene.Find("Training Warden");

                    // Required: the ground, the camera, and every entity the quest
                    // logic drives. Nothing outside this contract reads the ground,
                    // the light or the houses, so they stay local: the ground is a
                    // hard requirement, the decoration only warns.
                    if (!HasVisual(scene, scene.Find("Ground")) || !scene.Get<Transform>(m_cameraEntity) ||
                        !scene.Get<Camera>(m_cameraEntity) || !HasVisual(scene, m_heroEntity) ||
                        !HasVisual(scene, m_elderEntity) || !HasVisual(scene, m_relicEntity) ||
                        !HasVisual(scene, m_wardenEntity))
                        return false;
                    const uint32_t light = scene.Find("Directional Light");
                    if (!scene.Get<Transform>(light) || !scene.Get<LightComponent>(light))
                        SPARK_LOG_WARN(Spark::LogCategory::Game, "RPGStarter scene has no usable 'Directional Light'");
                    for (const char* house : {"Village House A", "Village House B"})
                    {
                        if (!HasVisual(scene, scene.Find(house)))
                            SPARK_LOG_WARN(Spark::LogCategory::Game,
                                           "RPGStarter scene is missing the village house prop '%s'", house);
                    }
                    return true;
                }))
            return false;

        if (m_runtime.IsActive())
            CaptureAuthoredScene();
        NewGame();
        // A slot written by a previous session is what the HUD must show on
        // startup, so probe the disk once here instead of stat-ing every frame.
        m_hasDiskSave = SaveFileExists();
        if (m_runtime.IsActive() && m_runtime.GetGraphics())
        {
            m_statusHudEntity = m_runtime.CreateSprite("RPG Health And XP HUD", "Assets/rpg_runtime_sheet.png",
                                                       Spark::Templates::TemplateRuntimeScene::SheetCell(0, 2));
            m_saveHudEntity = m_runtime.CreateSprite("RPG Save Slot HUD", "Assets/rpg_runtime_sheet.png",
                                                     Spark::Templates::TemplateRuntimeScene::SheetCell(1, 2));
            m_questHudEntity = m_runtime.CreateSprite("RPG Quest Objective HUD", "Assets/rpg_runtime_sheet.png",
                                                      Spark::Templates::TemplateRuntimeScene::SheetCell(1, 0));
        }
        SyncRuntimeState();
        return true;
    }

    void OnUnload() override
    {
        m_runtime.Unload();
        ResetRuntimeHandles();
        m_controlsLegendHeld = false;
        m_context = nullptr;
    }

    bool SupportsHotReload() const override { return false; }

    void OnUpdate(float deltaTime) override
    {
        if (!std::isfinite(deltaTime) || deltaTime <= 0.0f)
            return;
        UpdateRuntimeInput(deltaTime);
        UpdateWardenRetaliation(deltaTime);
        SyncRuntimeState();
    }

    void OnRender() override { m_runtime.Render(m_cameraEntity); }
    void OnResize(int width, int height) override { m_runtime.Resize(width, height); }

    void OnImGui() override
    {
#ifdef SPARK_HAS_IMGUI
        if (!m_runtime.IsActive() || ImGui::GetCurrentContext() == nullptr)
            return;
        RenderOverlay();
#endif
    }

    void Move(float xAxis, float zAxis, float deltaTime)
    {
        if (!std::isfinite(xAxis) || !std::isfinite(zAxis) || !std::isfinite(deltaTime) || deltaTime <= 0.0f ||
            m_state.dialogueOpen || m_state.health <= 0.0f)
            return;

        xAxis = std::clamp(xAxis, -1.0f, 1.0f);
        zAxis = std::clamp(zAxis, -1.0f, 1.0f);
        const float length = std::sqrt(xAxis * xAxis + zAxis * zAxis);
        if (length > 1.0f)
        {
            xAxis /= length;
            zAxis /= length;
        }
        m_state.x = std::clamp(m_state.x + xAxis * kMoveSpeed * deltaTime, -kVillageLimit, kVillageLimit);
        m_state.z = std::clamp(m_state.z + zAxis * kMoveSpeed * deltaTime, -kVillageLimit, kVillageLimit);
        if (std::abs(xAxis) > 0.0001f || std::abs(zAxis) > 0.0001f)
            m_heroYawDegrees = std::atan2(xAxis, zAxis) * kRadiansToDegrees;
    }

    void TalkToElder()
    {
        if (m_state.health <= 0.0f)
            return;
        m_state.dialogueOpen = true;
        if (m_state.questStage == RPGStarterQuestStage::NotStarted)
            m_state.questStage = RPGStarterQuestStage::FindRelic;
        else if (m_state.questStage == RPGStarterQuestStage::ReturnToElder)
            m_state.questStage = RPGStarterQuestStage::Complete;
    }

    void CloseDialogue() { m_state.dialogueOpen = false; }

    bool PickUpRelic()
    {
        if (m_state.health <= 0.0f || m_state.questStage != RPGStarterQuestStage::FindRelic || HasItem("Lost Relic"))
            return false;
        m_inventory.emplace_back("Lost Relic");
        m_state.questStage = RPGStarterQuestStage::DefeatWarden;
        return true;
    }

    bool AttackWarden()
    {
        if (m_state.health <= 0.0f || m_state.questStage != RPGStarterQuestStage::DefeatWarden || m_state.enemyDefeated)
            return false;
        m_stamina = std::max(0.0f, m_stamina - 10.0f);
        m_state.enemyHealth = std::max(0.0f, m_state.enemyHealth - 20.0f);
        if (m_state.enemyHealth == 0.0f)
        {
            m_state.enemyDefeated = true;
            m_state.questStage = RPGStarterQuestStage::ReturnToElder;
        }
        return true;
    }

    bool ClaimReward()
    {
        if (m_state.health <= 0.0f || m_state.questStage != RPGStarterQuestStage::Complete || m_rewardClaimed)
            return false;
        m_state.gold += 50;
        m_state.experience += 100;
        m_rewardClaimed = true;
        return true;
    }

    void DamageHero(float amount)
    {
        if (!std::isfinite(amount) || amount <= 0.0f || m_state.health <= 0.0f)
            return;
        m_state.health = std::max(0.0f, m_state.health - amount);
        if (m_state.health == 0.0f)
            m_state.dialogueOpen = false;
    }

    /** Respawn a defeated hero at the village spawn while preserving quest, gold, XP, and inventory progress. */
    bool RespawnHero()
    {
        if (m_state.health > 0.0f)
            return false;
        m_state.health = kMaxHealth;
        m_stamina = kMaxStamina;
        m_state.x = m_heroSpawn.x;
        m_state.z = m_heroSpawn.z;
        m_state.dialogueOpen = false;
        m_heroYawDegrees = m_heroSpawnYawDegrees;
        m_enemyAttackCooldown = 0.0f;
        SyncRuntimeState();
        return true;
    }

    /**
     * Snapshot the run and persist it via ISaveService when available or to
     * `Saves/rpg_slot0.spark_save` under the project root. Refuses to save when
     * the hero is defeated so a dead soft-locked state cannot overwrite a good slot.
     */
    bool SaveToSlot()
    {
        if (m_state.health <= 0.0f)
            return false;
        m_savedState = m_state;
        m_savedInventory = m_inventory;
        m_savedRewardClaimed = m_rewardClaimed;
        m_savedHeroYawDegrees = m_heroYawDegrees;
        m_savedWardenYawDegrees = m_wardenYawDegrees;
        m_savedEnemyAttackCooldown = m_enemyAttackCooldown;
        m_hasSave = true;
        if (Spark::ISaveService* saveService = GetSaveService())
            m_hasDiskSave = WriteToSaveService(saveService);
        else
            m_hasDiskSave = WriteSaveFile();
        return m_hasDiskSave;
    }

    bool SaveProgress() { return SaveToSlot(); }

    /** Restore the in-memory snapshot, or the persisted slot when this process has none. */
    bool LoadFromSlot()
    {
        if (!m_hasSave)
        {
            if (Spark::ISaveService* saveService = GetSaveService())
            {
                if (!ReadFromSaveService(saveService))
                    return false;
            }
            else if (!ReadSaveFile())
            {
                return false;
            }
        }
        m_state = m_savedState;
        m_inventory = m_savedInventory;
        m_rewardClaimed = m_savedRewardClaimed;
        m_heroYawDegrees = m_savedHeroYawDegrees;
        m_wardenYawDegrees = m_savedWardenYawDegrees;
        m_enemyAttackCooldown = m_savedEnemyAttackCooldown;
        m_stamina = kMaxStamina;
        SyncRuntimeState();
        return true;
    }

    /** Project-relative slot path; empty when no project root has been resolved. */
    [[nodiscard]] std::filesystem::path GetSaveFilePath() const
    {
        const std::filesystem::path& root = m_runtime.GetProjectRoot();
        return root.empty() ? std::filesystem::path() : root / "Saves" / "rpg_slot0.spark_save";
    }

    void NewGame()
    {
        m_state = {};
        m_state.x = m_heroSpawn.x;
        m_state.z = m_heroSpawn.z;
        m_stamina = kMaxStamina;
        m_inventory.clear();
        m_rewardClaimed = false;
        m_heroYawDegrees = m_heroSpawnYawDegrees;
        m_wardenYawDegrees = m_wardenSpawnYawDegrees;
        m_enemyAttackCooldown = 0.0f;
    }

    [[nodiscard]] const RPGStarterState& GetState() const { return m_state; }
    [[nodiscard]] const std::vector<std::string>& GetInventory() const { return m_inventory; }
    [[nodiscard]] bool HasSave() const { return m_hasSave || SaveFileExists(); }
    /** True only for a slot that actually reached disk; this is what the save HUD reports. */
    [[nodiscard]] bool HasDiskSave() const { return m_hasDiskSave; }
    [[nodiscard]] bool IsRewardClaimed() const { return m_rewardClaimed; }
    [[nodiscard]] float GetEnemyAttackCooldown() const { return m_enemyAttackCooldown; }
    [[nodiscard]] float GetHeroYawDegrees() const { return m_heroYawDegrees; }
    [[nodiscard]] float GetWardenYawDegrees() const { return m_wardenYawDegrees; }
    [[nodiscard]] uint32_t GetHeroLevel() const { return 1u + (m_state.experience / 100u); }
    [[nodiscard]] float GetStamina() const { return m_stamina; }
    [[nodiscard]] bool IsControlsLegendVisible() const { return m_controlsLegendVisible; }
    void SetControlsLegendVisible(bool visible) { m_controlsLegendVisible = visible; }
    void ToggleControlsLegend() { m_controlsLegendVisible = !m_controlsLegendVisible; }

    [[nodiscard]] const char* GetQuestObjectiveText() const
    {
        switch (m_state.questStage)
        {
        case RPGStarterQuestStage::NotStarted:
            return "TalkToElder: Speak with the Village Elder [E]";
        case RPGStarterQuestStage::FindRelic:
            return "RecoverRelic: Retrieve the Lost Relic [E]";
        case RPGStarterQuestStage::DefeatWarden:
            return "DefeatWarden: Defeat the Training Warden [Space]";
        case RPGStarterQuestStage::ReturnToElder:
            return "ReturnRelic: Return to the Village Elder [E]";
        case RPGStarterQuestStage::Complete:
            return m_rewardClaimed ? "Completed: Village Quest Complete" : "Completed: Claim reward from Elder [E]";
        }
        return "TalkToElder: Speak with the Village Elder [E]";
    }

    [[nodiscard]] std::string FormatHudSummary() const
    {
        const char* saveLabel = m_hasDiskSave ? "Disk" : (m_hasSave ? "Memory" : "None");
        char buf[320];
        std::snprintf(buf, sizeof(buf),
                      "RPGStarter | Lv.%u XP:%u Gold:%u | HP:%.0f/%.0f Stamina:%.0f/%.0f | Quest: %s | Dialogue: %s | "
                      "Items: %zu | Save: %s%s",
                      GetHeroLevel(), m_state.experience, m_state.gold, m_state.health, kMaxHealth, m_stamina,
                      kMaxStamina, GetQuestObjectiveText(), m_state.dialogueOpen ? "Open" : "Closed",
                      m_inventory.size(), saveLabel, m_state.health <= 0.0f ? " | [R] Respawn" : "");
        return buf;
    }
    [[nodiscard]] bool HasItem(const std::string& item) const
    {
        return std::find(m_inventory.begin(), m_inventory.end(), item) != m_inventory.end();
    }

  private:
    static constexpr float kMoveSpeed = 4.0f;
    static constexpr float kVillageLimit = 22.0f;
    static constexpr float kInteractionRadius = 2.25f;
    static constexpr float kCombatRadius = 2.75f;
    static constexpr float kMaxHealth = 100.0f;
    static constexpr float kMaxStamina = 100.0f;
    static constexpr float kMaxEnemyHealth = 60.0f;
    static constexpr float kStaminaRegenPerSecond = 15.0f;
    static constexpr float kWardenDamage = 10.0f;
    static constexpr float kWardenAttackInterval = 1.0f;
    static constexpr float kRadiansToDegrees = 57.29577951308232f;
    static constexpr std::uintmax_t kMaxSaveFileBytes = 64u * 1024u;
    static constexpr std::size_t kMaxInventoryItems = 64u;
    static constexpr std::size_t kMaxItemNameLength = 128u;
    static constexpr const char* kSaveSlotName = "rpg_slot0";

    struct ParsedSave
    {
        RPGStarterState state{};
        std::vector<std::string> inventory;
        float heroYaw = 0.0f;
        float wardenYaw = 0.0f;
        float cooldown = 0.0f;
        bool rewardClaimed = false;
    };

    [[nodiscard]] Spark::ISaveService* GetSaveService() const
    {
        return m_context ? m_context->GetSaveService() : nullptr;
    }

    static bool HasVisual(const Spark::Templates::TemplateRuntimeScene& scene, uint32_t entity)
    {
        return scene.Get<Transform>(entity) && scene.Get<MeshRenderer>(entity);
    }

    [[nodiscard]] static bool IsValidItemName(std::string_view name)
    {
        if (name.empty() || name.size() > kMaxItemNameLength)
            return false;
        return std::ranges::all_of(name, [](unsigned char ch) { return ch >= 0x20u && ch != 0x7Fu; });
    }

    [[nodiscard]] static std::string SanitizeItemName(std::string_view raw)
    {
        std::string sanitized;
        sanitized.reserve(std::min(raw.size(), kMaxItemNameLength));
        for (unsigned char ch : raw)
        {
            if (ch < 0x20u || ch == 0x7Fu)
                continue;
            sanitized.push_back(static_cast<char>(ch));
            if (sanitized.size() >= kMaxItemNameLength)
                break;
        }
        return sanitized;
    }

    [[nodiscard]] static std::string FormatFloatClassic(float value)
    {
        char buf[64];
        const auto result = std::to_chars(buf, buf + sizeof(buf), value);
        if (result.ec != std::errc{})
            return "0";
        return std::string(buf, result.ptr);
    }

    [[nodiscard]] std::unordered_map<std::string, std::string> BuildSaveFieldMap() const
    {
        std::unordered_map<std::string, std::string> fields;
        fields["version"] = "1";
        fields["x"] = FormatFloatClassic(std::clamp(m_savedState.x, -kVillageLimit, kVillageLimit));
        fields["z"] = FormatFloatClassic(std::clamp(m_savedState.z, -kVillageLimit, kVillageLimit));
        fields["health"] = FormatFloatClassic(std::clamp(m_savedState.health, 0.0f, kMaxHealth));
        fields["enemyHealth"] = FormatFloatClassic(std::clamp(m_savedState.enemyHealth, 0.0f, kMaxEnemyHealth));
        fields["gold"] = std::to_string(m_savedState.gold);
        fields["experience"] = std::to_string(m_savedState.experience);
        fields["questStage"] = std::to_string(static_cast<unsigned>(m_savedState.questStage));
        fields["dialogueOpen"] = m_savedState.dialogueOpen ? "1" : "0";
        fields["enemyDefeated"] = m_savedState.enemyDefeated ? "1" : "0";
        fields["rewardClaimed"] = m_savedRewardClaimed ? "1" : "0";
        fields["heroYaw"] = FormatFloatClassic(m_savedHeroYawDegrees);
        fields["wardenYaw"] = FormatFloatClassic(m_savedWardenYawDegrees);
        fields["enemyAttackCooldown"] = FormatFloatClassic(std::max(0.0f, m_savedEnemyAttackCooldown));

        std::size_t itemCount = 0;
        for (const std::string& rawItem : m_savedInventory)
        {
            const std::string item = SanitizeItemName(rawItem);
            if (item.empty() || itemCount >= kMaxInventoryItems)
                continue;
            fields["item_" + std::to_string(itemCount)] = item;
            ++itemCount;
        }
        fields["item_count"] = std::to_string(itemCount);
        return fields;
    }

    static bool ParseStrictFields(const std::unordered_map<std::string, std::string>& fields,
                                  const std::vector<std::string>& rawItems, ParsedSave& out)
    {
        const auto readUnsigned = [&fields](const char* key, uint32_t& number)
        {
            const auto it = fields.find(key);
            if (it == fields.end() || it->second.empty())
                return false;
            const auto& token = it->second;
            const char* end = token.data() + token.size();
            const auto result = std::from_chars(token.data(), end, number);
            return result.ec == std::errc{} && result.ptr == end;
        };
        const auto readFloat = [&fields](const char* key, float& number)
        {
            const auto it = fields.find(key);
            if (it == fields.end() || it->second.empty())
                return false;
            const auto& token = it->second;
            const char* end = token.data() + token.size();
            const auto result = std::from_chars(token.data(), end, number);
            return result.ec == std::errc{} && result.ptr == end && std::isfinite(number);
        };

        ParsedSave parsed{};
        uint32_t version = 0;
        uint32_t questStage = 0;
        uint32_t dialogueOpen = 0;
        uint32_t enemyDefeated = 0;
        uint32_t rewardClaimed = 0;
        if (!readUnsigned("version", version) || version != 1 || !readFloat("x", parsed.state.x) ||
            !readFloat("z", parsed.state.z) || !readFloat("health", parsed.state.health) ||
            !readFloat("enemyHealth", parsed.state.enemyHealth) || !readUnsigned("gold", parsed.state.gold) ||
            !readUnsigned("experience", parsed.state.experience) || !readUnsigned("questStage", questStage) ||
            questStage > static_cast<uint32_t>(RPGStarterQuestStage::Complete) ||
            !readUnsigned("dialogueOpen", dialogueOpen) || dialogueOpen > 1 ||
            !readUnsigned("enemyDefeated", enemyDefeated) || enemyDefeated > 1 ||
            !readUnsigned("rewardClaimed", rewardClaimed) || rewardClaimed > 1 ||
            !readFloat("heroYaw", parsed.heroYaw) || !readFloat("wardenYaw", parsed.wardenYaw) ||
            !readFloat("enemyAttackCooldown", parsed.cooldown))
        {
            return false;
        }
        if (parsed.state.health < 0.0f || parsed.state.enemyHealth < 0.0f)
            return false;

        if (rawItems.size() > kMaxInventoryItems)
            return false;
        parsed.inventory.reserve(rawItems.size());
        for (const std::string& item : rawItems)
        {
            if (!IsValidItemName(item))
                return false;
            parsed.inventory.push_back(item);
        }

        parsed.state.x = std::clamp(parsed.state.x, -kVillageLimit, kVillageLimit);
        parsed.state.z = std::clamp(parsed.state.z, -kVillageLimit, kVillageLimit);
        parsed.state.health = std::clamp(parsed.state.health, 0.0f, kMaxHealth);
        parsed.state.enemyHealth = std::clamp(parsed.state.enemyHealth, 0.0f, kMaxEnemyHealth);
        parsed.cooldown = std::max(0.0f, parsed.cooldown);
        parsed.state.questStage = static_cast<RPGStarterQuestStage>(questStage);
        parsed.state.dialogueOpen = (dialogueOpen != 0) && (parsed.state.health > 0.0f);
        parsed.state.enemyDefeated = (enemyDefeated != 0) || (parsed.state.enemyHealth == 0.0f);
        if (parsed.state.enemyDefeated)
            parsed.state.enemyHealth = 0.0f;
        parsed.rewardClaimed = rewardClaimed != 0;

        ReconcileQuestFlags(parsed);
        out = std::move(parsed);
        return true;
    }

    static void ReconcileQuestFlags(ParsedSave& parsed)
    {
        auto hasRelic = [&parsed]()
        { return std::find(parsed.inventory.begin(), parsed.inventory.end(), "Lost Relic") != parsed.inventory.end(); };

        if (parsed.rewardClaimed)
        {
            parsed.state.questStage = RPGStarterQuestStage::Complete;
            parsed.state.enemyDefeated = true;
            parsed.state.enemyHealth = 0.0f;
            if (!hasRelic())
                parsed.inventory.emplace_back("Lost Relic");
            return;
        }

        switch (parsed.state.questStage)
        {
        case RPGStarterQuestStage::NotStarted:
        case RPGStarterQuestStage::FindRelic:
            if (hasRelic())
            {
                parsed.state.questStage = parsed.state.enemyDefeated ? RPGStarterQuestStage::ReturnToElder
                                                                     : RPGStarterQuestStage::DefeatWarden;
            }
            else if (parsed.state.enemyDefeated)
            {
                parsed.state.enemyDefeated = false;
                parsed.state.enemyHealth = kMaxEnemyHealth;
            }
            break;
        case RPGStarterQuestStage::DefeatWarden:
            if (!hasRelic())
            {
                parsed.state.questStage = RPGStarterQuestStage::FindRelic;
                if (parsed.state.enemyDefeated)
                {
                    parsed.state.enemyDefeated = false;
                    parsed.state.enemyHealth = kMaxEnemyHealth;
                }
            }
            else if (parsed.state.enemyDefeated)
            {
                parsed.state.questStage = RPGStarterQuestStage::ReturnToElder;
            }
            break;
        case RPGStarterQuestStage::ReturnToElder:
        case RPGStarterQuestStage::Complete:
            if (!parsed.state.enemyDefeated)
            {
                parsed.state.questStage =
                    hasRelic() ? RPGStarterQuestStage::DefeatWarden : RPGStarterQuestStage::FindRelic;
            }
            else if (!hasRelic())
            {
                parsed.inventory.emplace_back("Lost Relic");
            }
            break;
        }
    }

    static bool ParseCustomStateMap(const std::unordered_map<std::string, std::string>& customState, ParsedSave& out)
    {
        std::vector<std::string> items;
        if (const auto countIt = customState.find("item_count"); countIt != customState.end())
        {
            uint32_t count = 0;
            const char* end = countIt->second.data() + countIt->second.size();
            const auto res = std::from_chars(countIt->second.data(), end, count);
            if (res.ec != std::errc{} || res.ptr != end || count > kMaxInventoryItems)
                return false;
            items.reserve(count);
            for (uint32_t i = 0; i < count; ++i)
            {
                const auto itemIt = customState.find("item_" + std::to_string(i));
                if (itemIt == customState.end())
                    return false;
                items.push_back(itemIt->second);
            }
        }
        return ParseStrictFields(customState, items, out);
    }

    void ApplyParsedSave(ParsedSave&& parsed)
    {
        m_savedState = parsed.state;
        m_savedInventory = std::move(parsed.inventory);
        m_savedRewardClaimed = parsed.rewardClaimed;
        m_savedHeroYawDegrees = parsed.heroYaw;
        m_savedWardenYawDegrees = parsed.wardenYaw;
        m_savedEnemyAttackCooldown = parsed.cooldown;
        m_hasSave = true;
        m_hasDiskSave = true;
    }

    [[nodiscard]] bool SaveFileExists() const
    {
        if (Spark::ISaveService* saveService = GetSaveService())
            return saveService->SaveExists(kSaveSlotName);
        const std::filesystem::path path = GetSaveFilePath();
        std::error_code ec;
        return !path.empty() && std::filesystem::is_regular_file(std::filesystem::symlink_status(path, ec));
    }

    bool WriteToSaveService(Spark::ISaveService* saveService) const
    {
        if (!saveService)
            return false;
        Spark::SaveMetadata metadata{};
        metadata.saveName = "RPGStarter Slot 0";
        metadata.sceneName = "Scenes/Village.sparkscene";
        metadata.playerClass = "Hero";
        metadata.playerHealth = m_savedState.health;
        metadata.playerPosition = {m_savedState.x, m_heroHeight, m_savedState.z};
        metadata.playerKills = m_savedState.enemyDefeated ? 1 : 0;
        World scratchWorld;
        return saveService->Save(kSaveSlotName, scratchWorld, metadata, BuildSaveFieldMap());
    }

    bool ReadFromSaveService(Spark::ISaveService* saveService)
    {
        if (!saveService || !saveService->SaveExists(kSaveSlotName))
            return false;
        World scratchWorld;
        std::unordered_map<std::string, std::string> customState;
        ParsedSave parsed{};
        const bool loaded = saveService->Load(kSaveSlotName, scratchWorld, customState,
                                              [&parsed](const std::unordered_map<std::string, std::string>& state)
                                              { return ParseCustomStateMap(state, parsed); });
        if (!loaded)
        {
            SPARK_LOG_WARN(Spark::LogCategory::Game, "RPGStarter ignored an unreadable ISaveService slot");
            return false;
        }
        ApplyParsedSave(std::move(parsed));
        return true;
    }

    bool WriteSaveFile() const
    {
        const std::filesystem::path path = GetSaveFilePath();
        if (path.empty())
            return false;

        std::error_code ec;
        std::filesystem::create_directories(path.parent_path(), ec);
        if (ec)
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Game, "RPGStarter could not create its save directory");
            return false;
        }

        const auto status = std::filesystem::symlink_status(path, ec);
        if (status.type() != std::filesystem::file_type::not_found && !std::filesystem::is_regular_file(status))
            return false;

        // Exclusive creation also refuses a stale staging file or link at the generated name.
        static std::atomic<uint64_t> sequence{0};
        auto temporary = path;
        temporary += "." + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + "." +
                     std::to_string(sequence.fetch_add(1, std::memory_order_relaxed)) + ".tmp";
        std::ofstream file(temporary, std::ios::binary | std::ios::noreplace);
        if (!file)
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Game, "RPGStarter could not open its save slot for writing");
            return false;
        }
        file.imbue(std::locale::classic());
        file.precision(9);
        const float clampedX = std::clamp(m_savedState.x, -kVillageLimit, kVillageLimit);
        const float clampedZ = std::clamp(m_savedState.z, -kVillageLimit, kVillageLimit);
        file << "version=1\n"
             << "x=" << clampedX << "\n"
             << "z=" << clampedZ << "\n"
             << "health=" << std::clamp(m_savedState.health, 0.0f, kMaxHealth) << "\n"
             << "enemyHealth=" << std::clamp(m_savedState.enemyHealth, 0.0f, kMaxEnemyHealth) << "\n"
             << "gold=" << m_savedState.gold << "\n"
             << "experience=" << m_savedState.experience << "\n"
             << "questStage=" << static_cast<unsigned>(m_savedState.questStage) << "\n"
             << "dialogueOpen=" << (m_savedState.dialogueOpen ? 1 : 0) << "\n"
             << "enemyDefeated=" << (m_savedState.enemyDefeated ? 1 : 0) << "\n"
             << "rewardClaimed=" << (m_savedRewardClaimed ? 1 : 0) << "\n"
             << "heroYaw=" << m_savedHeroYawDegrees << "\n"
             << "wardenYaw=" << m_savedWardenYawDegrees << "\n"
             << "enemyAttackCooldown=" << std::max(0.0f, m_savedEnemyAttackCooldown) << "\n";
        std::size_t writtenItems = 0;
        for (const std::string& rawItem : m_savedInventory)
        {
            const std::string sanitized = SanitizeItemName(rawItem);
            if (sanitized.empty() || writtenItems >= kMaxInventoryItems)
                continue;
            file << "item=" << sanitized << "\n";
            ++writtenItems;
        }
        file.flush();
        file.close();
        if (!file.fail())
        {
            std::filesystem::rename(temporary, path, ec);
            if (!ec)
                return true;
        }

        std::filesystem::remove(temporary, ec);
        SPARK_LOG_ERROR(Spark::LogCategory::Game, "RPGStarter could not replace its save slot");
        return false;
    }

    bool ReadSaveFile()
    {
        const std::filesystem::path path = GetSaveFilePath();
        std::error_code ec;
        const auto status = std::filesystem::symlink_status(path, ec);
        if (path.empty() || ec || !std::filesystem::is_regular_file(status))
            return false;

        const std::uintmax_t fileSize = std::filesystem::file_size(path, ec);
        if (ec || fileSize > kMaxSaveFileBytes)
        {
            SPARK_LOG_WARN(Spark::LogCategory::Game, "RPGStarter refused oversized save slot");
            return false;
        }

        std::ifstream file(path, std::ios::binary);
        if (!file)
            return false;

        std::string payload;
        payload.resize(static_cast<std::size_t>(kMaxSaveFileBytes) + 1u);
        file.read(payload.data(), static_cast<std::streamsize>(payload.size()));
        const std::streamsize bytesRead = file.gcount();
        if (file.bad() || bytesRead > static_cast<std::streamsize>(kMaxSaveFileBytes) ||
            (!file.eof() && bytesRead == static_cast<std::streamsize>(kMaxSaveFileBytes)))
        {
            SPARK_LOG_WARN(Spark::LogCategory::Game, "RPGStarter refused oversized or unreadable save slot");
            return false;
        }
        payload.resize(static_cast<std::size_t>(bytesRead));

        std::vector<std::string> inventory;
        std::unordered_map<std::string, std::string> fields;
        std::size_t cursor = 0;
        while (cursor < payload.size())
        {
            const std::size_t lineEnd = payload.find('\n', cursor);
            std::string_view line = lineEnd == std::string::npos
                                        ? std::string_view(payload).substr(cursor)
                                        : std::string_view(payload).substr(cursor, lineEnd - cursor);
            cursor = (lineEnd == std::string::npos) ? payload.size() : (lineEnd + 1u);
            if (!line.empty() && line.back() == '\r')
                line.remove_suffix(1u);
            if (line.empty())
                continue;
            const std::size_t split = line.find('=');
            if (split == std::string_view::npos || split == 0 || split + 1 == line.size())
                return false;
            const std::string_view key = line.substr(0, split);
            const std::string_view val = line.substr(split + 1);
            if (key == "item")
            {
                if (!IsValidItemName(val) || inventory.size() >= kMaxInventoryItems)
                    return false;
                inventory.emplace_back(val);
            }
            else if (!fields.emplace(std::string(key), std::string(val)).second)
            {
                return false;
            }
        }

        ParsedSave parsed{};
        if (!ParseStrictFields(fields, inventory, parsed))
        {
            SPARK_LOG_WARN(Spark::LogCategory::Game, "RPGStarter ignored an unreadable save slot");
            return false;
        }
        ApplyParsedSave(std::move(parsed));
        return true;
    }

    void ResetRuntimeHandles()
    {
        constexpr uint32_t invalid = Spark::Templates::TemplateRuntimeScene::InvalidEntity;
        m_cameraEntity = invalid;
        m_heroEntity = invalid;
        m_elderEntity = invalid;
        m_relicEntity = invalid;
        m_wardenEntity = invalid;
        m_statusHudEntity = invalid;
        m_saveHudEntity = invalid;
        m_questHudEntity = invalid;
    }

    void ResetAuthoredDefaults()
    {
        m_heroSpawn = {};
        m_heroHeight = 0.0f;
        m_cameraOffset = {0.0f, 8.0f, -10.0f};
        m_elderPosition = {1000.0f, 0.0f, 1000.0f};
        m_relicPosition = {1000.0f, 0.0f, 1000.0f};
        m_wardenPosition = {1000.0f, 0.0f, 1000.0f};
        m_heroSpawnYawDegrees = 0.0f;
        m_wardenSpawnYawDegrees = 0.0f;
    }

    void CaptureAuthoredScene()
    {
        const Transform& hero = *m_runtime.Get<Transform>(m_heroEntity);
        const Transform& camera = *m_runtime.Get<Transform>(m_cameraEntity);
        m_heroSpawn = hero.position;
        m_heroHeight = hero.position.y;
        m_heroSpawnYawDegrees = hero.rotation.y;
        m_cameraOffset = {camera.position.x - hero.position.x, camera.position.y - hero.position.y,
                          camera.position.z - hero.position.z};
        m_elderPosition = m_runtime.Get<Transform>(m_elderEntity)->position;
        m_relicPosition = m_runtime.Get<Transform>(m_relicEntity)->position;
        const Transform& warden = *m_runtime.Get<Transform>(m_wardenEntity);
        m_wardenPosition = warden.position;
        m_wardenSpawnYawDegrees = warden.rotation.y;
    }

    [[nodiscard]] bool IsNear(const DirectX::XMFLOAT3& position, float radius) const
    {
        const float dx = m_state.x - position.x;
        const float dz = m_state.z - position.z;
        return dx * dx + dz * dz <= radius * radius;
    }

    void UpdateRuntimeInput(float deltaTime)
    {
        InputManager* input = m_runtime.GetInput();
        if (!input)
            return;

        if (input->WasKeyPressed('R'))
        {
            if (m_state.health <= 0.0f)
                RespawnHero();
            else
                NewGame();
            return;
        }
        const bool legendDown = input->IsKeyDown(VK_F1);
        if (legendDown && !m_controlsLegendHeld)
            ToggleControlsLegend();
        m_controlsLegendHeld = legendDown;

        if (input->WasKeyPressed(VK_F5) && !SaveToSlot())
        {
            if (m_state.health <= 0.0f)
                SPARK_LOG_WARN(Spark::LogCategory::Game, "RPGStarter refused to save while the hero is defeated");
            else
                SPARK_LOG_ERROR(Spark::LogCategory::Game,
                                "RPGStarter kept the run in memory: the save slot did not reach disk");
        }
        if (input->WasKeyPressed(VK_F9))
            LoadFromSlot();
        if (input->WasKeyPressed(VK_ESCAPE) && m_state.dialogueOpen)
            CloseDialogue();

        float xAxis = 0.0f;
        float zAxis = 0.0f;
        if (input->IsKeyDown('D'))
            xAxis += 1.0f;
        if (input->IsKeyDown('A'))
            xAxis -= 1.0f;
        if (input->IsKeyDown('W'))
            zAxis += 1.0f;
        if (input->IsKeyDown('S'))
            zAxis -= 1.0f;
        Move(xAxis, zAxis, deltaTime);

        if (input->WasKeyPressed('E'))
        {
            if (m_state.dialogueOpen)
                CloseDialogue();
            else if (IsNear(m_elderPosition, kInteractionRadius))
            {
                TalkToElder();
                if (m_state.questStage == RPGStarterQuestStage::Complete)
                    ClaimReward();
            }
            else if (IsNear(m_relicPosition, kInteractionRadius))
                PickUpRelic();
        }

        const bool attackPressed = input->WasKeyPressed(VK_SPACE) || input->WasMouseButtonPressed(0);
        if (attackPressed && !m_state.dialogueOpen && IsNear(m_wardenPosition, kCombatRadius))
            AttackWarden();
    }

    void UpdateWardenRetaliation(float deltaTime)
    {
        if (m_state.health > 0.0f)
            m_stamina = std::min(kMaxStamina, m_stamina + kStaminaRegenPerSecond * deltaTime);
        m_enemyAttackCooldown = std::max(0.0f, m_enemyAttackCooldown - deltaTime);
        if (!m_state.enemyDefeated && m_state.questStage == RPGStarterQuestStage::DefeatWarden)
        {
            const float dx = m_state.x - m_wardenPosition.x;
            const float dz = m_state.z - m_wardenPosition.z;
            if (dx * dx + dz * dz > 0.0001f)
                m_wardenYawDegrees = std::atan2(dx, dz) * kRadiansToDegrees;
        }
        if (m_state.health <= 0.0f || m_state.dialogueOpen || m_state.enemyDefeated ||
            m_state.questStage != RPGStarterQuestStage::DefeatWarden || !IsNear(m_wardenPosition, kCombatRadius) ||
            m_enemyAttackCooldown > 0.0f)
            return;

        m_state.health = std::max(0.0f, m_state.health - kWardenDamage);
        m_enemyAttackCooldown = kWardenAttackInterval;
        if (m_state.health == 0.0f)
            m_state.dialogueOpen = false;
    }

    void SyncRuntimeState()
    {
        if (Transform* hero = m_runtime.Get<Transform>(m_heroEntity))
        {
            hero->position = {m_state.x, m_heroHeight, m_state.z};
            hero->rotation.y = m_heroYawDegrees;
            m_runtime.MarkTransformDirty(m_heroEntity);
        }
        if (MeshRenderer* hero = m_runtime.Get<MeshRenderer>(m_heroEntity))
            hero->visible = m_state.health > 0.0f;
        if (MeshRenderer* relic = m_runtime.Get<MeshRenderer>(m_relicEntity))
            relic->visible = !HasItem("Lost Relic");
        if (MeshRenderer* warden = m_runtime.Get<MeshRenderer>(m_wardenEntity))
            warden->visible = !m_state.enemyDefeated;
        if (Transform* warden = m_runtime.Get<Transform>(m_wardenEntity))
        {
            warden->rotation.y = m_wardenYawDegrees;
            m_runtime.MarkTransformDirty(m_wardenEntity);
        }

        if (Transform* camera = m_runtime.Get<Transform>(m_cameraEntity))
        {
            camera->position = {m_state.x + m_cameraOffset.x, m_heroHeight + m_cameraOffset.y,
                                m_state.z + m_cameraOffset.z};
        }

        if (SpriteRenderer* status = m_runtime.Get<SpriteRenderer>(m_statusHudEntity))
        {
            const float healthRatio = std::clamp(m_state.health / 100.0f, 0.0f, 1.0f);
            status->color = {1.0f, 0.35f + 0.65f * healthRatio, 0.35f + 0.65f * healthRatio, 1.0f};
        }
        if (SpriteRenderer* save = m_runtime.Get<SpriteRenderer>(m_saveHudEntity))
        {
            save->sourceRect = Spark::Templates::TemplateRuntimeScene::SheetCell(m_hasDiskSave ? 2u : 1u, 2);
        }
        if (SpriteRenderer* quest = m_runtime.Get<SpriteRenderer>(m_questHudEntity))
        {
            switch (m_state.questStage)
            {
            case RPGStarterQuestStage::NotStarted:
                quest->sourceRect = Spark::Templates::TemplateRuntimeScene::SheetCell(1, 0);
                break;
            case RPGStarterQuestStage::FindRelic:
                quest->sourceRect = Spark::Templates::TemplateRuntimeScene::SheetCell(0, 1);
                break;
            case RPGStarterQuestStage::DefeatWarden:
                quest->sourceRect = Spark::Templates::TemplateRuntimeScene::SheetCell(2, 0);
                break;
            case RPGStarterQuestStage::ReturnToElder:
                quest->sourceRect = Spark::Templates::TemplateRuntimeScene::SheetCell(1, 1);
                break;
            case RPGStarterQuestStage::Complete:
                quest->sourceRect = Spark::Templates::TemplateRuntimeScene::SheetCell(2, 2);
                break;
            }
            quest->color = m_rewardClaimed ? DirectX::XMFLOAT4{0.45f, 1.0f, 0.55f, 1.0f}
                                           : DirectX::XMFLOAT4{1.0f, 1.0f, 1.0f, 1.0f};
        }
        m_runtime.PlaceHud(m_cameraEntity, m_statusHudEntity, -0.12f, 0.08f, 0.32f, 0.055f, 0.055f);
        m_runtime.PlaceHud(m_cameraEntity, m_questHudEntity, 0.0f, 0.08f, 0.32f, 0.055f, 0.055f);
        m_runtime.PlaceHud(m_cameraEntity, m_saveHudEntity, 0.12f, 0.08f, 0.32f, 0.055f, 0.055f);
    }

#ifdef SPARK_HAS_IMGUI
    [[nodiscard]] const char* GetElderDialogueLine() const
    {
        switch (m_state.questStage)
        {
        case RPGStarterQuestStage::NotStarted:
        case RPGStarterQuestStage::FindRelic:
            return "Village Elder: \"Recover the Lost Relic near the hearth and prove your mettle.\"";
        case RPGStarterQuestStage::DefeatWarden:
            return "Village Elder: \"You found the relic! Now defeat the Training Warden.\"";
        case RPGStarterQuestStage::ReturnToElder:
        case RPGStarterQuestStage::Complete:
            return m_rewardClaimed ? "Village Elder: \"Well fought, hero. The village stands safe.\""
                                   : "Village Elder: \"The Warden yields! Press [E] to claim your gold and XP.\"";
        }
        return "Village Elder: \"Safe travels, hero.\"";
    }

    void RenderOverlay() const
    {
        using Spark::Ui::Sdk::HudFont;
        using Spark::Ui::Sdk::HudFontBold;

        const ImGuiViewport* vp = ImGui::GetMainViewport();
        if (!vp || vp->Size.x <= 0.0f || vp->Size.y <= 0.0f)
            return;
        ImDrawList* dl = ImGui::GetBackgroundDrawList();
        if (!dl)
            return;

        const Spark::Templates::Hud::OverlayPalette p = Spark::Templates::Hud::CurrentPalette();
        const float margin = p.Px(18.0f);

        // Top-left hero vitals & save card
        const float leftW = p.Px(275.0f);
        const float leftH = p.Px(134.0f);
        const ImVec2 leftMin(vp->Pos.x + margin, vp->Pos.y + margin);
        const ImVec2 leftMax(leftMin.x + leftW, leftMin.y + leftH);
        const ImU32 heroCol = m_state.health <= 0.0f ? p.error : p.accent;
        Spark::Templates::Hud::DrawCard(dl, p, leftMin, leftMax, heroCol);

        char headerBuf[96];
        std::snprintf(headerBuf, sizeof(headerBuf), "HERO  Lv.%u   XP %u   GOLD %u", GetHeroLevel(), m_state.experience,
                      m_state.gold);
        dl->AddText(HudFontBold(), p.Px(13.0f), ImVec2(leftMin.x + p.Px(12.0f), leftMin.y + p.Px(10.0f)), heroCol,
                    headerBuf);

        char hpBuf[64];
        std::snprintf(hpBuf, sizeof(hpBuf), "HP %.0f / %.0f", m_state.health, kMaxHealth);
        dl->AddText(HudFont(), p.Px(11.0f), ImVec2(leftMin.x + p.Px(12.0f), leftMin.y + p.Px(32.0f)), p.text, hpBuf);
        Spark::Templates::Hud::DrawProgressBar(dl, p, ImVec2(leftMin.x + p.Px(12.0f), leftMin.y + p.Px(48.0f)),
                                               leftW - p.Px(24.0f), p.Px(9.0f), m_state.health / kMaxHealth,
                                               m_state.health <= 25.0f ? p.error : p.success);

        char stBuf[64];
        std::snprintf(stBuf, sizeof(stBuf), "STAMINA %.0f / %.0f", m_stamina, kMaxStamina);
        dl->AddText(HudFont(), p.Px(11.0f), ImVec2(leftMin.x + p.Px(12.0f), leftMin.y + p.Px(64.0f)), p.muted, stBuf);
        Spark::Templates::Hud::DrawProgressBar(dl, p, ImVec2(leftMin.x + p.Px(12.0f), leftMin.y + p.Px(80.0f)),
                                               leftW - p.Px(24.0f), p.Px(8.0f), m_stamina / kMaxStamina, p.info);

        if (m_state.health <= 0.0f)
        {
            dl->AddText(HudFontBold(), p.Px(12.0f), ImVec2(leftMin.x + p.Px(12.0f), leftMin.y + p.Px(100.0f)), p.error,
                        "HERO DEFEATED — Press [R] to Respawn");
        }
        else
        {
            char saveBuf[96];
            std::snprintf(saveBuf, sizeof(saveBuf), "Save: %s   [F5] Save  [F9] Load",
                          m_hasDiskSave ? "DISK" : (m_hasSave ? "MEM" : "NONE"));
            dl->AddText(HudFont(), p.Px(11.0f), ImVec2(leftMin.x + p.Px(12.0f), leftMin.y + p.Px(102.0f)),
                        m_hasDiskSave ? p.success : p.muted, saveBuf);
        }

        // Top-right quest & inventory card
        const float rightW = p.Px(320.0f);
        const std::size_t shownItems = std::min<std::size_t>(m_inventory.size(), 4u);
        const float rightH = p.Px(82.0f) + p.Px(16.0f) * static_cast<float>(std::max<std::size_t>(shownItems, 1u));
        const ImVec2 rightMin(vp->Pos.x + vp->Size.x - margin - rightW, vp->Pos.y + margin);
        const ImVec2 rightMax(rightMin.x + rightW, rightMin.y + rightH);
        Spark::Templates::Hud::DrawCard(dl, p, rightMin, rightMax, m_rewardClaimed ? p.success : p.accent);

        dl->AddText(HudFontBold(), p.Px(13.0f), ImVec2(rightMin.x + p.Px(12.0f), rightMin.y + p.Px(10.0f)), p.accent,
                    "ACTIVE QUEST");
        dl->AddText(HudFont(), p.Px(12.0f), ImVec2(rightMin.x + p.Px(12.0f), rightMin.y + p.Px(30.0f)), p.text,
                    GetQuestObjectiveText());

        dl->AddText(HudFontBold(), p.Px(12.0f), ImVec2(rightMin.x + p.Px(12.0f), rightMin.y + p.Px(54.0f)), p.muted,
                    "INVENTORY");
        if (m_inventory.empty())
        {
            dl->AddText(HudFont(), p.Px(12.0f), ImVec2(rightMin.x + p.Px(12.0f), rightMin.y + p.Px(72.0f)), p.muted,
                        "(Empty)");
        }
        else
        {
            float itemY = rightMin.y + p.Px(72.0f);
            for (std::size_t i = 0; i < shownItems; ++i)
            {
                dl->AddText(HudFont(), p.Px(12.0f), ImVec2(rightMin.x + p.Px(16.0f), itemY), p.text,
                            m_inventory[i].c_str());
                itemY += p.Px(16.0f);
            }
        }

        // Bottom-center NPC dialogue box when dialogueOpen
        if (m_state.dialogueOpen)
        {
            const float dlgW = p.Px(460.0f);
            const float dlgH = p.Px(76.0f);
            const ImVec2 dlgMin(vp->Pos.x + (vp->Size.x - dlgW) * 0.5f, vp->Pos.y + vp->Size.y - margin - dlgH);
            const ImVec2 dlgMax(dlgMin.x + dlgW, dlgMin.y + dlgH);
            Spark::Templates::Hud::DrawCard(dl, p, dlgMin, dlgMax, p.info);
            dl->AddText(HudFontBold(), p.Px(13.0f), ImVec2(dlgMin.x + p.Px(14.0f), dlgMin.y + p.Px(10.0f)), p.info,
                        "NPC DIALOGUE");
            dl->AddText(HudFont(), p.Px(12.0f), ImVec2(dlgMin.x + p.Px(14.0f), dlgMin.y + p.Px(32.0f)), p.text,
                        GetElderDialogueLine());
            dl->AddText(HudFont(), p.Px(11.0f), ImVec2(dlgMin.x + p.Px(14.0f), dlgMin.y + p.Px(54.0f)), p.muted,
                        "[E / ESC] Close Dialogue");
        }

        Spark::Templates::Hud::DrawControlsLegend(dl, p, vp, "RPG CONTROLS [F1]",
                                                  {{"WASD", "Move Hero"},
                                                   {"E", "Talk / Relic / Claim"},
                                                   {"Space / LMB", "Attack Warden"},
                                                   {"F5 / F9", "Save / Load Slot"},
                                                   {"R", "Respawn / New Game"},
                                                   {"F1", "Toggle Controls"}},
                                                  m_controlsLegendVisible);
    }
#endif

    Spark::IEngineContext* m_context = nullptr;
    Spark::Templates::TemplateRuntimeScene m_runtime;
    RPGStarterState m_state;
    RPGStarterState m_savedState;
    std::vector<std::string> m_inventory;
    std::vector<std::string> m_savedInventory;
    DirectX::XMFLOAT3 m_heroSpawn{};
    DirectX::XMFLOAT3 m_cameraOffset{};
    DirectX::XMFLOAT3 m_elderPosition{};
    DirectX::XMFLOAT3 m_relicPosition{};
    DirectX::XMFLOAT3 m_wardenPosition{};
    float m_heroHeight = 0.0f;
    float m_stamina = kMaxStamina;
    float m_enemyAttackCooldown = 0.0f;
    float m_heroYawDegrees = 0.0f;
    float m_heroSpawnYawDegrees = 0.0f;
    float m_savedHeroYawDegrees = 0.0f;
    float m_wardenYawDegrees = 0.0f;
    float m_wardenSpawnYawDegrees = 0.0f;
    float m_savedWardenYawDegrees = 0.0f;
    float m_savedEnemyAttackCooldown = 0.0f;
    bool m_rewardClaimed = false;
    bool m_savedRewardClaimed = false;
    bool m_hasSave = false;
    bool m_hasDiskSave = false;
    bool m_controlsLegendHeld = false;
    bool m_controlsLegendVisible = true;
    uint32_t m_cameraEntity = Spark::Templates::TemplateRuntimeScene::InvalidEntity;
    uint32_t m_heroEntity = Spark::Templates::TemplateRuntimeScene::InvalidEntity;
    uint32_t m_elderEntity = Spark::Templates::TemplateRuntimeScene::InvalidEntity;
    uint32_t m_relicEntity = Spark::Templates::TemplateRuntimeScene::InvalidEntity;
    uint32_t m_wardenEntity = Spark::Templates::TemplateRuntimeScene::InvalidEntity;
    uint32_t m_statusHudEntity = Spark::Templates::TemplateRuntimeScene::InvalidEntity;
    uint32_t m_saveHudEntity = Spark::Templates::TemplateRuntimeScene::InvalidEntity;
    uint32_t m_questHudEntity = Spark::Templates::TemplateRuntimeScene::InvalidEntity;
};
