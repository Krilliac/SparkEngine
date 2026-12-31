#pragma once

#include "Applebell.h"
#include "VillagePaths.h"
#include <Spark/NativeGraphics.h>
#include <Spark/ISaveService.h>
#include <Spark/SparkSDK.h>
#include <Spark/TemplateSceneBindings.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <locale>
#include <numbers>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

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
    /// F2 tours three optional sets. Meshes live in this project, media in the shared Assets pack.
    struct ShowcaseProp
    {
        std::string_view name, mesh;
        Spark::TemplateTransform pose;
        Spark::TemplateColorRgba tint;
    };
    struct ShowcaseZone
    {
        std::string_view name;
        Spark::TemplateTransform camera;
        std::array<ShowcaseProp, 2> props;
    };
    struct Showcase
    {
        std::string_view material, badge, cue;
        std::string_view sky;
        Spark::WeatherPreset weather;
        float hour;
        Spark::Vec3 keyColor;
        float keyIntensity;
        std::array<ShowcaseZone, 3> zones;
    };

    [[nodiscard]] static const Showcase& GetShowcase()
    {
        static constexpr Showcase stage{"Assets/Materials/frontier_timber_plank.json",
                                        "Assets/Textures/Badges/rpg_starter_badge.png",
                                        "Assets/Audio/Showcase/rpg_starter.wav",
                                        "Harvest mist",
                                        Spark::WeatherPreset::Fog,
                                        8.0f,
                                        {1.0f, 0.957f, 0.843f},
                                        1.15f,
                                        {{{"Market Quarter",
                                           {-3.071f, 2.3f, -10.112f, 13.0f, -14.0f, 0.0f, 1.0f, 1.0f, 1.0f},
                                           {{{"Market Quarter Stall",
                                              "Assets/Models/Ciderwake/stall.obj",
                                              {-5.22f, 0.0f, -4.233f, 0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f},
                                              {1.0f, 1.0f, 1.0f, 1.0f}},
                                             {"Market Quarter Trader",
                                              "Assets/Models/Ciderwake/factor.obj",
                                              {-3.755f, 0.0f, -5.362f, 0.0f, 169.0f, 0.0f, 1.25f, 1.25f, 1.25f},
                                              {1.0f, 1.0f, 1.0f, 1.0f}}}}},
                                          {"Relic Garden",
                                           {-0.423f, 2.271f, -12.897f, 16.0f, -21.0f, 0.0f, 1.0f, 1.0f, 1.0f},
                                           {{{"Relic Garden Plinth",
                                              "Assets/Models/Ciderwake/altar.obj",
                                              {-1.92f, 0.0f, -9.001f, 0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f},
                                              {1.0f, 1.0f, 1.0f, 1.0f}},
                                             {"Relic Garden Offering",
                                              "Assets/Models/Ciderwake/cider_star.obj",
                                              {-1.92f, 1.2126f, -9.001f, 0.0f, 0.0f, 0.0f, 0.732f, 0.732f, 0.732f},
                                              {1.0f, 1.0f, 1.0f, 1.0f}}}}},
                                          {"Watch Court",
                                           {2.922f, 2.649f, -10.765f, 13.0f, 19.0f, 0.0f, 1.0f, 1.0f, 1.0f},
                                           {{{"Watch Court Sentinel",
                                              "Assets/Models/Ciderwake/sentry.obj",
                                              {3.502f, 0.0f, -6.311f, 0.0f, 197.0f, 0.0f, 1.3f, 1.3f, 1.3f},
                                              {1.0f, 1.0f, 1.0f, 1.0f}},
                                             {"Watch Court Shelter",
                                              "Assets/Models/Ciderwake/shelter.obj",
                                              {5.812f, 0.0f, -4.431f, 0.0f, 0.0f, 0.0f, 0.816f, 0.816f, 0.816f},
                                              {1.0f, 1.0f, 1.0f, 1.0f}}}}}}}};
        return stage;
    }

    [[nodiscard]] static bool IsValidPose(const Spark::TemplateTransform& pose)
    {
        return std::isfinite(pose.posX) && std::isfinite(pose.posY) && std::isfinite(pose.posZ) &&
               std::isfinite(pose.rotX) && std::isfinite(pose.rotY) && std::isfinite(pose.rotZ) &&
               std::isfinite(pose.scaleX) && std::isfinite(pose.scaleY) && std::isfinite(pose.scaleZ) &&
               pose.scaleX > 0.0f && pose.scaleY > 0.0f && pose.scaleZ > 0.0f;
    }

    [[nodiscard]] static bool IsValidShowcaseLighting(const Showcase& stage)
    {
        // These are normalized key colors with up to two stops of gain.
        const auto& key = stage.keyColor;
        return !stage.sky.empty() && stage.weather <= Spark::WeatherPreset::Cloudy && stage.hour >= 0.0f &&
               stage.hour < 24.0f && stage.keyIntensity > 0.0f && stage.keyIntensity <= 4.0f && key.x >= 0.0f &&
               key.x <= 1.0f && key.y >= 0.0f && key.y <= 1.0f && key.z >= 0.0f && key.z <= 1.0f &&
               (key.x > 0.0f || key.y > 0.0f || key.z > 0.0f);
    }

    [[nodiscard]] static bool IsValidShowcaseZone(const ShowcaseZone& zone)
    {
        const auto& camera = zone.camera;
        if (zone.name.empty() || !IsValidPose(camera) || std::abs(camera.rotX) > 90.0f ||
            std::abs(camera.rotY) > 360.0f || std::abs(camera.rotZ) > 180.0f)
        {
            return false;
        }
        for (const auto& prop : zone.props)
        {
            const auto& tint = prop.tint;
            if (prop.name.empty() || prop.mesh.empty() || !IsValidPose(prop.pose) ||
                !(tint.r >= 0 && tint.r <= 1 && tint.g >= 0 && tint.g <= 1 && tint.b >= 0 && tint.b <= 1 &&
                  tint.a > 0 && tint.a <= 1))
            {
                return false;
            }
        }

        // With fixed orientation and a straight dolly, checking both ends of the 60-degree
        // viewing cone covers the entire move. Positive pitch looks down.
        const double pitch = camera.rotX * std::numbers::pi / 180.0;
        const double yaw = camera.rotY * std::numbers::pi / 180.0;
        const double forwardX = std::sin(yaw) * std::cos(pitch);
        const double forwardY = -std::sin(pitch);
        const double forwardZ = std::cos(yaw) * std::cos(pitch);
        for (const auto& eye : {camera, SampleShowcaseCamera(zone, kShowcaseMoveSeconds)})
        {
            for (const auto& prop : zone.props)
            {
                const double x = static_cast<double>(prop.pose.posX) - eye.posX;
                const double y = static_cast<double>(prop.pose.posY) - eye.posY;
                const double z = static_cast<double>(prop.pose.posZ) - eye.posZ;
                const double depth = x * forwardX + y * forwardY + z * forwardZ;
                if (depth <= 0.1 || depth * depth < 0.75 * (x * x + y * y + z * z))
                {
                    return false;
                }
            }
        }
        return true;
    }

    /// Index zero resumes gameplay. Commit a cut only after both new props are ready.
    bool SelectShowcaseView(std::size_t index)
    {
        const auto& stage = GetShowcase();
        if (index == m_showcaseView)
        {
            return true;
        }
        if (index > stage.zones.size() ||
            (index != 0 && (!IsValidShowcaseLighting(stage) || !IsValidShowcaseZone(stage.zones[index - 1]))))
        {
            return false;
        }

        auto next = kNoShowcaseProps;
        if (m_scene && index != 0)
        {
            if (!m_scene->IsSessionActive(m_session))
            {
                return false;
            }
            const auto& props = stage.zones[index - 1].props;
            for (std::size_t i = 0; i < props.size(); ++i)
            {
                const auto& prop = props[i];
                next[i] = m_scene->CreateMeshProp(m_session, prop.name, prop.mesh, prop.pose);
                // Apply the key locally. Global weather and time belong to the host.
                const auto& color = stage.keyColor;
                const Spark::TemplateColorRgba tint{std::min(1.0f, prop.tint.r * color.x * stage.keyIntensity),
                                                    std::min(1.0f, prop.tint.g * color.y * stage.keyIntensity),
                                                    std::min(1.0f, prop.tint.b * color.z * stage.keyIntensity),
                                                    prop.tint.a};
                if (next[i] == Spark::InvalidTemplateEntity || !m_scene->SetEntityColorTint(m_session, next[i], tint))
                {
                    RemoveShowcaseProps(next);
                    return false;
                }
            }
        }
        RemoveShowcaseProps(m_showcaseProps);
        m_showcaseProps = next;
        const bool entering = m_showcaseView == 0 && index != 0;
        m_showcaseView = index;
        m_viewSeconds = 0.0f;
        if (m_fair.Active())
        {
            SyncFair(0.f);
        }
        if (entering && m_scene && m_cueLoaded)
        {
            m_scene->PlaySoundEffect(stage.cue, 0.45f, 1.0f);
        }
        return true;
    }

    void CycleShowcaseView()
    {
        // A broken optional set must never trap the player in the tour.
        if (!SelectShowcaseView((m_showcaseView + 1) % (GetShowcase().zones.size() + 1)))
        {
            SelectShowcaseView(0);
        }
    }

    [[nodiscard]] const ShowcaseZone* GetShowcaseView() const
    {
        return m_showcaseView ? &GetShowcase().zones[m_showcaseView - 1] : nullptr;
    }
    [[nodiscard]] float GetShowcaseSeconds() const { return m_viewSeconds; }

    /// Ease toward the featured prop over two seconds. Always sample the authored pose, never the last draw.
    [[nodiscard]] std::optional<Spark::TemplateTransform> GetShowcaseCamera() const
    {
        const auto* view = GetShowcaseView();
        if (!view)
        {
            return std::nullopt;
        }
        return SampleShowcaseCamera(*view, m_viewSeconds);
    }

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
        OnUnload();
        m_context = context;
        ResetAuthoredDefaults();
        m_savedState = {};
        m_savedInventory.clear();
        m_savedRewardClaimed = false;
        m_hasSave = false;
        m_hasDiskSave = false;
        m_controlsLegendHeld = false;
        m_controlsLegendVisible = true;

        if (context)
        {
            m_scene = context->GetTemplateSceneService();
            if (!m_scene || !LoadScene())
            {
                OnUnload();
                return false;
            }
        }

        NewGame();
        // A slot written by a previous session is what the HUD must show on
        // startup, so probe the disk once here instead of stat-ing every frame.
        m_hasDiskSave = SaveFileExists();
        if (context && context->GetGraphics() != nullptr)
        {
            m_statusHudEntity =
                m_scene->CreateHudSprite(m_session, "RPG Health And XP HUD", "Assets/rpg_runtime_sheet.png",
                                         Spark::MakeTemplateSheetCell(0, 2), {1.0f, 1.0f, 1.0f, 1.0f});
            m_saveHudEntity = m_scene->CreateHudSprite(m_session, "RPG Save Slot HUD", "Assets/rpg_runtime_sheet.png",
                                                       Spark::MakeTemplateSheetCell(1, 2), {1.0f, 1.0f, 1.0f, 1.0f});
            m_questHudEntity =
                m_scene->CreateHudSprite(m_session, "RPG Quest Objective HUD", "Assets/rpg_runtime_sheet.png",
                                         Spark::MakeTemplateSheetCell(1, 0), {1.0f, 1.0f, 1.0f, 1.0f});
        }
        if (context && !context->IsHeadless() && context->GetGraphics() && m_village.HasLandmarks())
        {
            m_fair.Bind(*m_scene, m_session, m_cameraEntity, m_questHudEntity);
            if (m_fair.Active())
            {
                const Spark::NativeGraphics window(*context->GetGraphics());
                m_fair.Resize(static_cast<float>(window.GetWindowWidth()),
                              static_cast<float>(window.GetWindowHeight()));
            }
        }
        SyncRuntimeState();
        if (m_scene)
        {
            const auto& stage = GetShowcase();
            const auto utf8 = m_scene->GetProjectRootUtf8(m_session);
            const std::filesystem::path root(std::u8string(utf8.begin(), utf8.end()));
            std::error_code ec;
            if (context->GetGraphics() && !root.empty() && std::filesystem::is_regular_file(root / stage.badge, ec))
            {
                m_badge =
                    m_scene->CreateHudSprite(m_session, "Showcase Badge", stage.badge, {0, 0, 1, 1}, {1, 1, 1, 1});
                if (m_badge != Spark::InvalidTemplateEntity)
                {
                    m_scene->SetSpriteMetrics(m_session, m_badge, 128, 128, 128.0f, 101);
                    m_scene->SetEntityVisible(m_session, m_badge, false);
                }
            }
            if (!root.empty() && context->GetAudio())
            {
                const auto load = [&](std::string_view key, std::string_view asset)
                {
                    const auto path = root / asset;
                    if (!std::filesystem::is_regular_file(path, ec))
                    {
                        return false;
                    }
                    const auto file = path.generic_u8string();
                    return m_scene->LoadSoundCue(key, {reinterpret_cast<const char*>(file.data()), file.size()});
                };
                m_cueLoaded = context->GetGraphics() && load(stage.cue, stage.cue);
                // Audio keys are global to the mixer. Other projects use the same showcase filenames.
                const auto prefix = "RPGStarter/" + std::to_string(m_session) + "/";
                if (!context->IsHeadless() && load(prefix + "spell", "Assets/Audio/Showcase/spell.wav"))
                {
                    m_spellCue = prefix + "spell";
                }
                if (!context->IsHeadless() && load(prefix + "harvest", "Assets/Audio/Showcase/harvest.wav"))
                {
                    m_harvestCue = prefix + "harvest";
                }
            }
        }
        return true;
    }

    void OnUnload() override
    {
        if (m_scene && m_cueLoaded)
        {
            m_scene->UnloadSoundCue(GetShowcase().cue);
        }
        m_cueLoaded = false;
        for (auto* key : {&m_spellCue, &m_harvestCue})
        {
            if (m_scene && !key->empty())
            {
                m_scene->UnloadSoundCue(*key);
            }
            key->clear();
        }
        m_showcaseProps = kNoShowcaseProps;
        m_showcaseView = 0;
        m_viewSeconds = 0.0f;
        m_badge = Spark::InvalidTemplateEntity;
        // All Fair entities belong to this scene session, including the animated cast.
        m_fair = {};
        CloseScene();
        m_bindings = {};
        m_scene = nullptr;
        m_controlsLegendHeld = false;
        m_context = nullptr;
        ResetAuthoredDefaults();
        NewGame();
        m_savedState = {};
        m_savedInventory.clear();
        m_savedHeroYawDegrees = 0.0f;
        m_savedWardenYawDegrees = 0.0f;
        m_savedEnemyAttackCooldown = 0.0f;
        m_savedRewardClaimed = false;
        m_hasSave = false;
        m_hasDiskSave = false;
        m_controlsLegendVisible = true;
    }

    bool SupportsHotReload() const override { return false; }

    void OnUpdate(float deltaTime) override
    {
        if (!std::isfinite(deltaTime) || deltaTime <= 0.0f)
        {
            return;
        }

        // Bound simulation work after stalls; invalid frame times above advance nothing.
        deltaTime = std::min(deltaTime, 0.25f);
        if (m_bindings.Poll())
        {
            ApplySceneEdits();
        }
        constexpr int tourKey = 0x71; // F2
        if (m_scene && m_scene->WasKeyPressed(tourKey))
        {
            CycleShowcaseView();
        }
        if (GetShowcaseView())
        {
            m_viewSeconds += deltaTime;
            return;
        }

        if (m_fair.Active())
        {
            m_fair.Advance(deltaTime, m_state.dialogueOpen);
        }
        UpdateRuntimeInput(deltaTime);
        UpdateWardenRetaliation(deltaTime);
        SyncRuntimeState(deltaTime);
    }

    void OnRender() override
    {
        if (m_scene && m_scene->IsSessionActive(m_session))
        {
            // Borrow the existing lens for the draw only. Never replace the gameplay camera.
            Spark::TemplateTransform saved{};
            const auto shot = GetShowcaseCamera();
            const bool touring = shot && m_scene->GetTransform(m_session, m_cameraEntity, saved) &&
                                 IsValidPose(saved) && m_scene->SetTransform(m_session, m_cameraEntity, *shot);
            if (m_badge != Spark::InvalidTemplateEntity)
            {
                m_scene->SetEntityVisible(m_session, m_badge, touring);
                if (touring)
                {
                    m_scene->PlaceHudSprite(m_session, m_cameraEntity, m_badge, 0.13f, 0.08f, 0.32f, 0.055f, 0.055f);
                }
            }
            // A hero anywhere on the map could stand directly in the shot. The offering is
            // a second instance of the quest relic. Hide the originals for this draw only.
            if (touring)
            {
                m_scene->SetEntityVisible(m_session, m_heroEntity, false);
                m_scene->SetEntityVisible(m_session, m_relicEntity, false);
            }
            m_scene->RenderSession(m_session, m_cameraEntity);
            if (touring)
            {
                m_scene->SetEntityVisible(m_session, m_heroEntity, !m_fair.Active() && m_state.health > 0.f);
                m_scene->SetEntityVisible(m_session, m_relicEntity, !m_fair.Active() && !HasItem("Lost Relic"));
                m_scene->SetTransform(m_session, m_cameraEntity, saved);
            }
        }
    }

    void OnResize(int width, int height) override
    {
        if (width <= 0 || height <= 0)
        {
            return;
        }

        if (m_scene)
        {
            m_scene->ResizeViewport(m_session, width, height);
            if (m_fair.Active() && m_scene->IsSessionActive(m_session))
            {
                m_fair.Resize(static_cast<float>(width), static_cast<float>(height));
                SyncFair(0.f);
            }
        }
    }

    void OnImGui() override
    {
#if defined(SPARK_HAS_IMGUI) && __has_include(<imgui.h>)
        if (!m_scene || !m_scene->IsSessionActive(m_session) || ImGui::GetCurrentContext() == nullptr)
        {
            return;
        }
        if (!m_fair.Active() || !GetShowcaseView())
        {
            RenderOverlay();
        }
#endif
    }

    void Move(float xAxis, float zAxis, float deltaTime)
    {
        if (!std::isfinite(xAxis) || !std::isfinite(zAxis) || !std::isfinite(deltaTime) || deltaTime <= 0.0f ||
            m_state.dialogueOpen || m_state.health <= 0.0f)
        {
            return;
        }

        xAxis = std::clamp(xAxis, -1.0f, 1.0f);
        zAxis = std::clamp(zAxis, -1.0f, 1.0f);
        const float length = std::sqrt(xAxis * xAxis + zAxis * zAxis);
        if (length > 1.0f)
        {
            xAxis /= length;
            zAxis /= length;
        }
        const Ciderwake::Point desired{
            std::clamp(m_state.x + xAxis * kMoveSpeed * deltaTime, -kVillageLimit, kVillageLimit),
            std::clamp(m_state.z + zAxis * kMoveSpeed * deltaTime, -kVillageLimit, kVillageLimit)};
        const auto next = m_village.Walk({m_state.x, m_state.z}, desired, Occupancy(), kVillageLimit);
        m_state.x = next.x;
        m_state.z = next.z;
        if (std::abs(xAxis) > 0.0001f || std::abs(zAxis) > 0.0001f)
        {
            m_heroYawDegrees = std::atan2(xAxis, zAxis) * kRadiansToDegrees;
        }
    }

    void TalkToElder()
    {
        if (m_state.health <= 0.0f)
        {
            return;
        }
        m_state.dialogueOpen = true;
        if (m_state.questStage == RPGStarterQuestStage::NotStarted)
        {
            m_state.questStage = RPGStarterQuestStage::FindRelic;
        }
        else if (m_state.questStage == RPGStarterQuestStage::ReturnToElder)
        {
            m_state.questStage = RPGStarterQuestStage::Complete;
        }
    }

    void CloseDialogue() { m_state.dialogueOpen = false; }

    [[nodiscard]] bool CanPickUpRelic() const
    {
        return m_state.health > 0.0f && m_state.questStage == RPGStarterQuestStage::FindRelic && !HasItem("Lost Relic");
    }

    [[nodiscard]] bool CanAttackWarden() const
    {
        return m_state.health > 0.0f && m_state.questStage == RPGStarterQuestStage::DefeatWarden &&
               !m_state.enemyDefeated;
    }

    [[nodiscard]] bool CanClaimReward() const
    {
        return m_state.health > 0.0f && m_state.questStage == RPGStarterQuestStage::Complete && !m_rewardClaimed;
    }

    bool PickUpRelic()
    {
        if (!CanPickUpRelic())
        {
            return false;
        }
        if (m_fair.Active() && IsNear(m_relicPosition, kInteractionRadius))
        {
            m_fair.Collect();
        }
        m_inventory.emplace_back("Lost Relic");
        m_state.questStage = RPGStarterQuestStage::DefeatWarden;
        PlayQuestCue(m_harvestCue, .42f, 1.18f);
        return true;
    }

    bool AttackWarden()
    {
        if (!CanAttackWarden())
        {
            return false;
        }
        m_fair.Swing();
        m_stamina = std::max(0.0f, m_stamina - 10.0f);
        m_state.enemyHealth = std::max(0.0f, m_state.enemyHealth - 20.0f);
        if (m_state.enemyHealth == 0.0f)
        {
            m_state.enemyDefeated = true;
            m_state.questStage = RPGStarterQuestStage::ReturnToElder;
        }
        PlayQuestCue(m_spellCue, .54f, m_state.enemyDefeated ? .84f : 1.04f);
        return true;
    }

    bool ClaimReward()
    {
        if (!CanClaimReward())
        {
            return false;
        }
        m_state.gold += 50;
        m_state.experience += 100;
        m_rewardClaimed = true;
        m_fair.Reward();
        PlayQuestCue(m_harvestCue, .63f, .94f);
        return true;
    }

    void DamageHero(float amount)
    {
        if (!std::isfinite(amount) || amount <= 0.0f || m_state.health <= 0.0f)
        {
            return;
        }
        m_fair.Hit();
        m_state.health = std::max(0.0f, m_state.health - amount);
        if (m_state.health == 0.0f)
        {
            m_state.dialogueOpen = false;
        }
    }

    /** Respawn a defeated hero at the village spawn while preserving quest, gold, XP, and inventory progress. */
    bool RespawnHero()
    {
        if (m_state.health > 0.0f)
        {
            return false;
        }
        m_state.health = kMaxHealth;
        m_stamina = kMaxStamina;
        m_state.x = m_heroSpawn.x;
        m_state.z = m_heroSpawn.z;
        m_state.dialogueOpen = false;
        m_heroYawDegrees = m_heroSpawnYawDegrees;
        m_enemyAttackCooldown = 0.0f;
        m_fair.Reset(m_state.x, m_state.z);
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
        {
            return false;
        }
        m_savedState = m_state;
        m_savedInventory = m_inventory;
        m_savedRewardClaimed = m_rewardClaimed;
        m_savedHeroYawDegrees = m_heroYawDegrees;
        m_savedWardenYawDegrees = m_wardenYawDegrees;
        m_savedEnemyAttackCooldown = m_enemyAttackCooldown;
        m_hasSave = true;
        if (Spark::ISaveService* saveService = GetSaveService())
        {
            m_hasDiskSave = WriteToSaveService(saveService);
        }
        else
        {
            m_hasDiskSave = WriteSaveFile();
        }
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
                {
                    return false;
                }
            }
            else if (!ReadSaveFile())
            {
                return false;
            }
        }
        m_state = m_savedState;
        m_inventory = m_savedInventory;
        // Legacy slots may be inside new scenery. Preserve quest, inventory and combat state.
        if (!m_village.Open({m_state.x, m_state.z}, Occupancy()))
        {
            m_state.x = m_heroSpawn.x;
            m_state.z = m_heroSpawn.z;
        }
        m_rewardClaimed = m_savedRewardClaimed;
        m_heroYawDegrees = m_savedHeroYawDegrees;
        m_wardenYawDegrees = m_savedWardenYawDegrees;
        m_enemyAttackCooldown = m_savedEnemyAttackCooldown;
        m_stamina = kMaxStamina;
        m_fair.Reset(m_state.x, m_state.z);
        SyncRuntimeState();
        return true;
    }

    /** Project-relative slot path; empty when no project root has been resolved. */
    [[nodiscard]] std::filesystem::path GetSaveFilePath() const
    {
        if (!m_scene)
        {
            return {};
        }
        const std::string_view root = m_scene->GetProjectRootUtf8(m_session);
        if (root.empty())
        {
            return {};
        }
        const std::u8string utf8(root.begin(), root.end());
        return std::filesystem::path(utf8) / "Saves" / "rpg_slot0.spark_save";
    }

    void NewGame()
    {
        m_state = {};
        m_boom = 1.0f;
        m_state.x = m_heroSpawn.x;
        m_state.z = m_heroSpawn.z;
        m_stamina = kMaxStamina;
        m_inventory.clear();
        m_rewardClaimed = false;
        m_heroYawDegrees = m_heroSpawnYawDegrees;
        m_wardenYawDegrees = m_wardenSpawnYawDegrees;
        m_enemyAttackCooldown = 0.0f;
        m_fair.Reset(m_state.x, m_state.z);
        if (m_fair.Active())
        {
            SyncRuntimeState();
        }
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
        if (const auto* view = GetShowcaseView())
        {
            return std::string(view->name) + " | " + std::string(GetShowcase().sky) + " | F2";
        }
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
    void PlayQuestCue(std::string_view key, float volume, float pitch) const
    {
        if (!key.empty() && m_scene && m_context && !m_context->IsHeadless() && m_scene->IsSessionActive(m_session))
        {
            m_scene->PlaySoundEffect(key, volume, pitch);
        }
    }

    using ShowcasePropIds = std::array<Spark::TemplateEntityId, 2>;
    static constexpr ShowcasePropIds kNoShowcaseProps{Spark::InvalidTemplateEntity, Spark::InvalidTemplateEntity};

    static constexpr float kShowcaseMoveSeconds = 2.0f;

    static Spark::TemplateTransform SampleShowcaseCamera(const ShowcaseZone& view, float seconds)
    {
        auto shot = view.camera;
        const auto& subject = view.props.back().pose;
        const float t = std::min(1.0f, seconds / kShowcaseMoveSeconds);
        const float weight = 0.08f * t * t * (3.0f - 2.0f * t);
        shot.posX = std::lerp(shot.posX, subject.posX, weight);
        shot.posY = std::lerp(shot.posY, subject.posY, weight);
        shot.posZ = std::lerp(shot.posZ, subject.posZ, weight);
        return shot;
    }

    void RemoveShowcaseProps(const ShowcasePropIds& ids) const
    {
        if (m_scene)
        {
            for (const auto id : ids)
            {
                if (id != Spark::InvalidTemplateEntity)
                {
                    m_scene->DestroyOwnedEntity(m_session, id);
                }
            }
        }
    }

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

    [[nodiscard]] static bool IsValidItemName(std::string_view name)
    {
        if (name.empty() || name.size() > kMaxItemNameLength)
        {
            return false;
        }
        return std::ranges::all_of(name, [](unsigned char ch) { return ch >= 0x20u && ch != 0x7Fu; });
    }

    [[nodiscard]] static std::string SanitizeItemName(std::string_view raw)
    {
        std::string sanitized;
        sanitized.reserve(std::min(raw.size(), kMaxItemNameLength));
        for (unsigned char ch : raw)
        {
            if (ch < 0x20u || ch == 0x7Fu)
            {
                continue;
            }
            sanitized.push_back(static_cast<char>(ch));
            if (sanitized.size() >= kMaxItemNameLength)
            {
                break;
            }
        }
        return sanitized;
    }

    [[nodiscard]] static std::string FormatFloatClassic(float value)
    {
        char buf[64];
        const auto result = std::to_chars(buf, buf + sizeof(buf), value);
        if (result.ec != std::errc{})
        {
            return "0";
        }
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
            {
                continue;
            }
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
            {
                return false;
            }
            const auto& token = it->second;
            const char* end = token.data() + token.size();
            const auto result = std::from_chars(token.data(), end, number);
            return result.ec == std::errc{} && result.ptr == end;
        };
        const auto readFloat = [&fields](const char* key, float& number)
        {
            const auto it = fields.find(key);
            if (it == fields.end() || it->second.empty())
            {
                return false;
            }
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
        {
            return false;
        }

        if (rawItems.size() > kMaxInventoryItems)
        {
            return false;
        }
        parsed.inventory.reserve(rawItems.size());
        for (const std::string& item : rawItems)
        {
            if (!IsValidItemName(item))
            {
                return false;
            }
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
        {
            parsed.state.enemyHealth = 0.0f;
        }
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
            {
                parsed.inventory.emplace_back("Lost Relic");
            }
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
            {
                return false;
            }
            items.reserve(count);
            for (uint32_t i = 0; i < count; ++i)
            {
                const auto itemIt = customState.find("item_" + std::to_string(i));
                if (itemIt == customState.end())
                {
                    return false;
                }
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

    [[nodiscard]] static bool IsPlainFilesystemEntry(const std::filesystem::path& p,
                                                     std::filesystem::file_type expected)
    {
        std::error_code ec;
        const auto st = std::filesystem::symlink_status(p, ec);
        if (ec || st.type() != expected)
        {
            return false;
        }
#ifdef _WIN32
        const DWORD attrs = ::GetFileAttributesW(p.c_str());
        if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0)
        {
            return false;
        }
#endif
        return true;
    }

    [[nodiscard]] std::filesystem::path ResolveVerifiedSaveFilePath(bool createSavesDirectory) const
    {
        if (!m_scene)
        {
            return {};
        }
        const std::string_view root = m_scene->GetProjectRootUtf8(m_session);
        if (root.empty())
        {
            return {};
        }
        const std::u8string utf8(root.begin(), root.end());
        const std::filesystem::path projectRoot(utf8);
        if (!IsPlainFilesystemEntry(projectRoot, std::filesystem::file_type::directory))
        {
            return {};
        }
        std::error_code ec;
        const std::filesystem::path canonicalRoot = std::filesystem::canonical(projectRoot, ec);
        if (ec || canonicalRoot.empty())
        {
            return {};
        }

        const std::filesystem::path savesDir = canonicalRoot / "Saves";
        const auto savesStatus = std::filesystem::symlink_status(savesDir, ec);
        if (savesStatus.type() == std::filesystem::file_type::not_found)
        {
            ec.clear();
            if (!createSavesDirectory)
            {
                return {};
            }
            std::filesystem::create_directory(savesDir, ec);
            if (ec)
            {
                return {};
            }
        }
        else if (ec)
        {
            return {};
        }
        if (!IsPlainFilesystemEntry(savesDir, std::filesystem::file_type::directory))
        {
            return {};
        }
        const std::filesystem::path canonicalSaves = std::filesystem::canonical(savesDir, ec);
        if (ec || canonicalSaves.parent_path() != canonicalRoot)
        {
            return {};
        }

        const std::filesystem::path slotPath = canonicalSaves / "rpg_slot0.spark_save";
        const auto slotStatus = std::filesystem::symlink_status(slotPath, ec);
        if (slotStatus.type() == std::filesystem::file_type::not_found)
        {
            ec.clear();
            return slotPath;
        }
        if (ec || !IsPlainFilesystemEntry(slotPath, std::filesystem::file_type::regular))
        {
            return {};
        }
        return slotPath;
    }

    [[nodiscard]] bool SaveFileExists() const
    {
        if (Spark::ISaveService* saveService = GetSaveService())
        {
            return saveService->SaveExists(kSaveSlotName);
        }
        const std::filesystem::path path = ResolveVerifiedSaveFilePath(false);
        std::error_code ec;
        return !path.empty() && std::filesystem::is_regular_file(std::filesystem::symlink_status(path, ec));
    }

    bool WriteToSaveService(Spark::ISaveService* saveService) const
    {
        if (!saveService)
        {
            return false;
        }
        Spark::SaveMetadata metadata{};
        metadata.saveName = "RPGStarter Slot 0";
        metadata.sceneName = "Scenes/Village.sparkscene";
        metadata.playerClass = "Hero";
        metadata.playerHealth = m_savedState.health;
        metadata.playerPosition = {m_savedState.x, m_heroHeight, m_savedState.z};
        metadata.playerKills = m_savedState.enemyDefeated ? 1 : 0;
        auto* world = m_context->GetWorld();
        if (!world)
        {
            return false;
        }
        return saveService->Save(kSaveSlotName, *world, metadata, BuildSaveFieldMap());
    }

    bool ReadFromSaveService(Spark::ISaveService* saveService)
    {
        if (!saveService || !saveService->SaveExists(kSaveSlotName))
        {
            return false;
        }
        auto* world = m_context->GetWorld();
        if (!world)
        {
            return false;
        }
        std::unordered_map<std::string, std::string> customState;
        ParsedSave parsed{};
        const bool loaded = saveService->Load(kSaveSlotName, *world, customState,
                                              [&parsed](const std::unordered_map<std::string, std::string>& state)
                                              { return ParseCustomStateMap(state, parsed); });
        if (!loaded)
        {
            Warn("RPGStarter ignored an unreadable ISaveService slot");
            return false;
        }
        ApplyParsedSave(std::move(parsed));
        return true;
    }

    bool WriteSaveFile() const
    {
        const std::filesystem::path path = ResolveVerifiedSaveFilePath(true);
        if (path.empty())
        {
            Error("RPGStarter refused an unsafe or unresolvable save directory");
            return false;
        }

        std::error_code ec;
        const auto status = std::filesystem::symlink_status(path, ec);
        if (status.type() != std::filesystem::file_type::not_found && !std::filesystem::is_regular_file(status))
        {
            return false;
        }

        // Exclusive creation also refuses a stale staging file or link at the generated name.
        static std::atomic<uint64_t> sequence{0};
        auto temporary = path;
        temporary += "." + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + "." +
                     std::to_string(sequence.fetch_add(1, std::memory_order_relaxed)) + ".tmp";
        std::ofstream file(temporary, std::ios::binary | std::ios::noreplace);
        if (!file)
        {
            Error("RPGStarter could not open its save slot for writing");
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
            {
                continue;
            }
            file << "item=" << sanitized << "\n";
            ++writtenItems;
        }
        file.flush();
        file.close();
        if (!file.fail())
        {
            std::filesystem::rename(temporary, path, ec);
            if (!ec)
            {
                return true;
            }
        }

        std::filesystem::remove(temporary, ec);
        Error("RPGStarter could not replace its save slot");
        return false;
    }

    bool ReadSaveFile()
    {
        const std::filesystem::path path = ResolveVerifiedSaveFilePath(false);
        std::error_code ec;
        const auto status = std::filesystem::symlink_status(path, ec);
        if (path.empty() || ec || !std::filesystem::is_regular_file(status))
        {
            return false;
        }

        const std::uintmax_t fileSize = std::filesystem::file_size(path, ec);
        if (ec || fileSize > kMaxSaveFileBytes)
        {
            Warn("RPGStarter refused oversized save slot");
            return false;
        }

        std::ifstream file(path, std::ios::binary);
        if (!file)
        {
            return false;
        }

        std::string payload;
        payload.resize(static_cast<std::size_t>(kMaxSaveFileBytes) + 1u);
        file.read(payload.data(), static_cast<std::streamsize>(payload.size()));
        const std::streamsize bytesRead = file.gcount();
        if (file.bad() || bytesRead > static_cast<std::streamsize>(kMaxSaveFileBytes) ||
            (!file.eof() && bytesRead == static_cast<std::streamsize>(kMaxSaveFileBytes)))
        {
            Warn("RPGStarter refused oversized or unreadable save slot");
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
            {
                line.remove_suffix(1u);
            }
            if (line.empty())
            {
                continue;
            }
            const std::size_t split = line.find('=');
            if (split == std::string_view::npos || split == 0 || split + 1 == line.size())
            {
                return false;
            }
            const std::string_view key = line.substr(0, split);
            const std::string_view val = line.substr(split + 1);
            if (key == "item")
            {
                if (!IsValidItemName(val) || inventory.size() >= kMaxInventoryItems)
                {
                    return false;
                }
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
            Warn("RPGStarter ignored an unreadable save slot");
            return false;
        }
        ApplyParsedSave(std::move(parsed));
        return true;
    }

    void ResetRuntimeHandles()
    {
        constexpr Spark::TemplateEntityId invalid = Spark::InvalidTemplateEntity;
        m_cameraEntity = invalid;
        m_heroEntity = invalid;
        m_elderEntity = invalid;
        m_relicEntity = invalid;
        m_wardenEntity = invalid;
        m_merchantEntity = invalid;
        m_statusHudEntity = invalid;
        m_saveHudEntity = invalid;
        m_questHudEntity = invalid;
    }

    void ResetAuthoredDefaults()
    {
        m_heroSpawn = {};
        m_heroHeight = 0.0f;
        m_cameraOffset = {0.0f, 8.0f, -10.0f};
        m_village = {};
        m_cameraPitch = 0.0f;
        m_boom = 1.0f;
        m_elderPosition = {1000.0f, 0.0f, 1000.0f};
        m_relicPosition = {1000.0f, 0.0f, 1000.0f};
        m_wardenPosition = {1000.0f, 0.0f, 1000.0f};
        m_heroSpawnYawDegrees = 0.0f;
        m_wardenSpawnYawDegrees = 0.0f;
    }

    bool LoadScene()
    {
        // A loadable startup scene can still lack this game's required entities.
        for (const char* path : {"Startup.sparkscene", "Scenes/Village.sparkscene"})
        {
            m_session = m_scene->OpenSession("RPGStarter");
            if (m_session == Spark::InvalidTemplateSceneSession)
            {
                return false;
            }
            m_bindings.Begin(*m_scene, m_session);
            if (m_scene->LoadSceneFromCandidates(m_session, &path, 1) && CaptureScene())
            {
                return true;
            }
            CloseScene();
        }
        return false;
    }

    void CloseScene()
    {
        if (m_scene && m_session != Spark::InvalidTemplateSceneSession)
        {
            m_scene->CloseSession(m_session);
        }
        m_session = Spark::InvalidTemplateSceneSession;
        ResetRuntimeHandles();
    }

    bool ReadVisual(Spark::TemplateEntityId entity, Spark::TemplateTransform& transform)
    {
        return m_scene->HasMeshRenderer(m_session, entity) && m_bindings.Read(entity, transform);
    }

    void Warn(const char* message) const
    {
        if (auto* logger = m_context ? m_context->GetLogger() : nullptr)
        {
            logger->Warn(message);
        }
    }

    void Error(const char* message) const
    {
        if (auto* logger = m_context ? m_context->GetLogger() : nullptr)
        {
            logger->Error(message);
        }
    }

    bool CaptureScene()
    {
        m_cameraEntity = m_scene->FindEntity(m_session, "Main Camera");
        m_heroEntity = m_scene->FindEntity(m_session, "Hero");
        m_elderEntity = m_scene->FindEntity(m_session, "Village Elder");
        m_relicEntity = m_scene->FindEntity(m_session, "Lost Relic");
        m_wardenEntity = m_scene->FindEntity(m_session, "Training Warden");
        m_merchantEntity = m_scene->FindEntity(m_session, "Village Merchant");
        return ReadGameplayLayout();
    }

    void ApplySceneEdits()
    {
        if (!ReadGameplayLayout())
        {
            return;
        }
        if (m_bindings.Moved(m_heroEntity))
        {
            m_state.x = m_heroSpawn.x;
            m_state.z = m_heroSpawn.z;
            m_fair.Reset(m_state.x, m_state.z);
        }
        if (m_bindings.Turned(m_heroEntity))
        {
            m_heroYawDegrees = m_heroSpawnYawDegrees;
        }
        if (m_bindings.Turned(m_wardenEntity))
        {
            m_wardenYawDegrees = m_wardenSpawnYawDegrees;
        }
    }

    bool ReadGameplayLayout()
    {
        Spark::TemplateTransform camera{}, hero{}, elder{}, relic{}, warden{}, prop{};
        if (!m_scene->HasCamera(m_session, m_cameraEntity) ||
            !m_bindings.Read(m_cameraEntity, camera) || !IsValidPose(camera) ||
            !ReadVisual(m_scene->FindEntity(m_session, "Ground"), prop) || !ReadVisual(m_heroEntity, hero) ||
            !ReadVisual(m_elderEntity, elder) || !ReadVisual(m_relicEntity, relic) ||
            !ReadVisual(m_wardenEntity, warden))
        {
            return false;
        }

        m_village.Bind(*m_scene, m_session, &m_bindings);
        if (!IsValidPose(hero) || std::abs(hero.posX) > kVillageLimit || std::abs(hero.posZ) > kVillageLimit ||
            !m_village.Open({hero.posX, hero.posZ}, {true, true}))
        {
            Warn("RPGStarter could not place the hero in a walkable part of this scene");
            return false;
        }
        m_cameraPitch = camera.rotX;
        m_heroSpawn = {hero.posX, hero.posY, hero.posZ};
        m_heroHeight = hero.posY;
        m_heroSpawnYawDegrees = hero.rotY;
        m_cameraOffset = {camera.posX - hero.posX, camera.posY - hero.posY, camera.posZ - hero.posZ};
        m_elderPosition = {elder.posX, elder.posY, elder.posZ};
        m_relicPosition = {relic.posX, relic.posY, relic.posZ};
        m_wardenPosition = {warden.posX, warden.posY, warden.posZ};
        m_wardenSpawnYawDegrees = warden.rotY;

        const auto light = m_scene->FindEntity(m_session, "Directional Light");
        if (!m_scene->HasTransform(m_session, light) || !m_scene->HasLight(m_session, light))
        {
            Warn("RPGStarter scene has no usable 'Directional Light'");
        }
        const auto checkHouse = [&](const char* house)
        {
            if (!ReadVisual(m_scene->FindEntity(m_session, house), prop))
            {
                const std::string message =
                    std::string("RPGStarter scene is missing the village house prop '") + house + "'";
                Warn(message.c_str());
            }
        };
        if (m_village.HasLandmarks())
        {
            checkHouse(Ciderwake::kOrchardOwner);
            checkHouse(Ciderwake::kBakeryOwner);
            checkHouse(Ciderwake::kInnOwner);
        }
        else
        {
            checkHouse("Village House A");
            checkHouse("Village House B");
        }
        return true;
    }

    [[nodiscard]] bool IsNear(const Spark::Vec3& position, float radius) const
    {
        const float dx = m_state.x - position.x;
        const float dz = m_state.z - position.z;
        return dx * dx + dz * dz <= radius * radius &&
               m_village.Clear({m_state.x, m_state.z}, {position.x, position.z});
    }

    void UpdateRuntimeInput(float deltaTime)
    {
        if (!m_context || !m_context->GetInput())
        {
            return;
        }

        if (m_scene->WasKeyPressed('R'))
        {
            if (m_state.health <= 0.0f)
            {
                RespawnHero();
            }
            else
            {
                NewGame();
            }
            return;
        }
        const bool legendDown = m_scene->IsKeyDown(Spark::TemplateKey::F1);
        if (legendDown && !m_controlsLegendHeld)
        {
            ToggleControlsLegend();
        }
        m_controlsLegendHeld = legendDown;

        if (m_scene->WasKeyPressed(Spark::TemplateKey::F5) && !SaveToSlot())
        {
            if (m_state.health <= 0.0f)
            {
                Warn("RPGStarter refused to save while the hero is defeated");
            }
            else
            {
                Error("RPGStarter kept the run in memory: the save slot did not reach disk");
            }
        }
        if (m_scene->WasKeyPressed(Spark::TemplateKey::F9))
        {
            LoadFromSlot();
        }
        if (m_scene->WasKeyPressed(Spark::TemplateKey::Escape) && m_state.dialogueOpen)
        {
            CloseDialogue();
        }

        float xAxis = 0.0f;
        float zAxis = 0.0f;
        if (m_scene->IsKeyDown('D'))
        {
            xAxis += 1.0f;
        }
        if (m_scene->IsKeyDown('A'))
        {
            xAxis -= 1.0f;
        }
        if (m_scene->IsKeyDown('W'))
        {
            zAxis += 1.0f;
        }
        if (m_scene->IsKeyDown('S'))
        {
            zAxis -= 1.0f;
        }
        Move(xAxis, zAxis, deltaTime);

        if (m_scene->WasKeyPressed('E'))
        {
            if (m_state.dialogueOpen)
            {
                CloseDialogue();
            }
            else if (IsNear(m_elderPosition, kInteractionRadius))
            {
                TalkToElder();
                if (CanClaimReward())
                {
                    ClaimReward();
                }
            }
            else if (IsNear(m_relicPosition, kInteractionRadius))
            {
                PickUpRelic();
            }
        }

        const bool attackPressed =
            m_scene->WasKeyPressed(Spark::TemplateKey::Space) || m_scene->WasMouseButtonPressed(0);
        if (attackPressed && !m_state.dialogueOpen && IsNear(m_wardenPosition, kCombatRadius))
        {
            AttackWarden();
        }
    }

    void UpdateWardenRetaliation(float deltaTime)
    {
        if (m_state.health > 0.0f)
        {
            m_stamina = std::min(kMaxStamina, m_stamina + kStaminaRegenPerSecond * deltaTime);
        }
        m_enemyAttackCooldown = std::max(0.0f, m_enemyAttackCooldown - deltaTime);
        if (!m_state.enemyDefeated && m_state.questStage == RPGStarterQuestStage::DefeatWarden)
        {
            const float dx = m_state.x - m_wardenPosition.x;
            const float dz = m_state.z - m_wardenPosition.z;
            if (dx * dx + dz * dz > 0.0001f)
            {
                m_wardenYawDegrees = std::atan2(dx, dz) * kRadiansToDegrees;
            }
        }
        if (!CanAttackWarden() || m_state.dialogueOpen || !IsNear(m_wardenPosition, kCombatRadius) ||
            m_enemyAttackCooldown > 0.0f)
        {
            return;
        }

        m_fair.Strike();
        DamageHero(kWardenDamage);
        m_enemyAttackCooldown = kWardenAttackInterval;
    }

    [[nodiscard]] Ciderwake::Occupancy Occupancy() const { return {!HasItem("Lost Relic"), !m_state.enemyDefeated}; }

    // Mirror the keyboard arbitration, including elder priority where two interaction discs overlap.
    void SyncFair(float deltaTime)
    {
        using Goal = Ciderwake::Goal;
        Goal goal = Goal::Elder;
        const bool atElder = IsNear(m_elderPosition, kInteractionRadius);
        bool ready = atElder;
        switch (m_state.questStage)
        {
        case RPGStarterQuestStage::NotStarted:
            break;
        case RPGStarterQuestStage::FindRelic:
            goal = Goal::Relic;
            ready = !atElder && CanPickUpRelic() && IsNear(m_relicPosition, kInteractionRadius);
            break;
        case RPGStarterQuestStage::DefeatWarden:
            goal = Goal::Warden;
            ready = CanAttackWarden() && IsNear(m_wardenPosition, kCombatRadius);
            break;
        case RPGStarterQuestStage::ReturnToElder:
        case RPGStarterQuestStage::Complete:
            goal = m_rewardClaimed ? Goal::Fair : Goal::Return;
            break;
        }
        const bool touring = GetShowcaseView() != nullptr;
        const Ciderwake::FairState state{goal,
                                         m_state.health / kMaxHealth,
                                         m_stamina / kMaxStamina,
                                         m_state.enemyHealth / kMaxEnemyHealth,
                                         m_enemyAttackCooldown / kWardenAttackInterval,
                                         m_state.dialogueOpen,
                                         ready,
                                         HasItem("Lost Relic"),
                                         m_state.enemyDefeated,
                                         m_hasDiskSave,
                                         m_hasSave};
        const bool graphical = m_context && m_context->GetGraphics() && !m_context->IsHeadless();
        const bool installed = m_fair.Sync(state, deltaTime, touring || !graphical) && graphical;
        const bool original = !installed || touring;
        m_scene->SetEntityVisible(m_session, m_elderEntity, original);
        m_scene->SetEntityVisible(m_session, m_merchantEntity, original);
        m_scene->SetEntityVisible(m_session, m_heroEntity, !installed && m_state.health > 0.f);
        m_scene->SetEntityVisible(m_session, m_relicEntity, !installed && !state.hasRelic);
        m_scene->SetEntityVisible(m_session, m_wardenEntity, original && !m_state.enemyDefeated);
        m_scene->SetEntityVisible(m_session, m_statusHudEntity, !installed);
        m_scene->SetEntityVisible(m_session, m_saveHudEntity, !installed);
        m_scene->SetEntityVisible(m_session, m_questHudEntity, !touring || !installed);
        if (!installed)
        {
            m_scene->PlaceHudSprite(m_session, m_cameraEntity, m_questHudEntity, 0.f, .08f, .32f, .055f, .055f);
        }
    }

    void SyncRuntimeState(float deltaTime = 0.0f)
    {
        if (!m_scene)
        {
            return;
        }

        Spark::TemplateTransform t{};
        if (m_scene->GetTransform(m_session, m_heroEntity, t))
        {
            t.posX = m_state.x;
            t.posY = m_heroHeight;
            t.posZ = m_state.z;
            t.rotY = m_heroYawDegrees;
            m_bindings.Write(m_heroEntity, t);
        }
        if (!m_fair.Active())
        {
            m_scene->SetEntityVisible(m_session, m_heroEntity, m_state.health > 0.0f);
            m_scene->SetEntityVisible(m_session, m_relicEntity, !HasItem("Lost Relic"));
            m_scene->SetEntityVisible(m_session, m_wardenEntity, !m_state.enemyDefeated);
        }
        if (m_scene->GetTransform(m_session, m_wardenEntity, t))
        {
            t.rotY = m_wardenYawDegrees;
            m_bindings.Write(m_wardenEntity, t);
        }

        if (m_scene->GetTransform(m_session, m_cameraEntity, t))
        {
            t.posY = m_heroHeight + m_cameraOffset.y;
            const float safe = m_village.Boom({m_state.x, m_state.z}, {m_cameraOffset.x, m_cameraOffset.z}, t.posY,
                                              m_heroHeight, Occupancy());
            // Retract immediately. Ease out after clearing the obstacle. Loads and resets are cuts.
            m_boom = deltaTime > 0.0f ? std::min(safe, m_boom + 1.8f * deltaTime) : safe;
            t.posX = m_state.x + m_cameraOffset.x * m_boom;
            t.posZ = m_state.z + m_cameraOffset.z * m_boom;
            t.rotX = Ciderwake::Village::Pitch(m_cameraPitch, m_boom);
            m_bindings.Write(m_cameraEntity, t);
        }

        if (m_statusHudEntity != Spark::InvalidTemplateEntity)
        {
            const float healthRatio = std::clamp(m_state.health / 100.0f, 0.0f, 1.0f);
            m_scene->SetSpriteColor(m_session, m_statusHudEntity,
                                    {1.0f, 0.35f + 0.65f * healthRatio, 0.35f + 0.65f * healthRatio, 1.0f});
            m_scene->PlaceHudSprite(m_session, m_cameraEntity, m_statusHudEntity, -0.12f, 0.08f, 0.32f, 0.055f, 0.055f);
        }
        if (m_saveHudEntity != Spark::InvalidTemplateEntity)
        {
            m_scene->SetSpriteUvRect(m_session, m_saveHudEntity,
                                     Spark::MakeTemplateSheetCell(m_hasDiskSave ? 2u : 1u, 2));
            m_scene->PlaceHudSprite(m_session, m_cameraEntity, m_saveHudEntity, 0.12f, 0.08f, 0.32f, 0.055f, 0.055f);
        }
        if (m_questHudEntity != Spark::InvalidTemplateEntity)
        {
            switch (m_state.questStage)
            {
            case RPGStarterQuestStage::NotStarted:
                m_scene->SetSpriteUvRect(m_session, m_questHudEntity, Spark::MakeTemplateSheetCell(1, 0));
                break;
            case RPGStarterQuestStage::FindRelic:
                m_scene->SetSpriteUvRect(m_session, m_questHudEntity, Spark::MakeTemplateSheetCell(0, 1));
                break;
            case RPGStarterQuestStage::DefeatWarden:
                m_scene->SetSpriteUvRect(m_session, m_questHudEntity, Spark::MakeTemplateSheetCell(2, 0));
                break;
            case RPGStarterQuestStage::ReturnToElder:
                m_scene->SetSpriteUvRect(m_session, m_questHudEntity, Spark::MakeTemplateSheetCell(1, 1));
                break;
            case RPGStarterQuestStage::Complete:
                m_scene->SetSpriteUvRect(m_session, m_questHudEntity, Spark::MakeTemplateSheetCell(2, 2));
                break;
            }
            m_scene->SetSpriteColor(m_session, m_questHudEntity,
                                    m_rewardClaimed ? Spark::TemplateColorRgba{0.45f, 1.0f, 0.55f, 1.0f}
                                                    : Spark::TemplateColorRgba{1.0f, 1.0f, 1.0f, 1.0f});
            if (!m_fair.Active())
            {
                m_scene->PlaceHudSprite(m_session, m_cameraEntity, m_questHudEntity, 0.f, .08f, .32f, .055f, .055f);
            }
        }
        if (m_fair.Active())
        {
            SyncFair(deltaTime);
        }
    }

#if defined(SPARK_HAS_IMGUI) && __has_include(<imgui.h>)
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
        {
            return;
        }
        ImDrawList* dl = ImGui::GetBackgroundDrawList();
        if (!dl)
        {
            return;
        }

        const Spark::Templates::Hud::OverlayPalette p = Spark::Templates::Hud::CurrentPalette();
        const float margin = p.Px(18.0f);
        const float inset = m_fair.Active() ? m_fair.HudInset(vp->Size.y) : 0.f;

        const auto controls = [&]
        {
            Spark::Templates::Hud::DrawControlsLegend(dl, p, vp, "RPG CONTROLS [F1]",
                                                      {{"WASD", "Move Hero"},
                                                       {"E", "Talk / Relic / Claim"},
                                                       {"Space / LMB", "Attack Warden"},
                                                       {"F5 / F9", "Save / Load Slot"},
                                                       {"R", "Respawn / New Game"},
                                                       {"F2", "Cycle Showcase"},
                                                       {"F1", "Toggle Controls"}},
                                                      m_controlsLegendVisible);
        };
        const auto dialogue = [&]
        {
            // Keep the spoken line on screen even when the optional telemetry cannot fit.
            // The narrowest layout allows five wrapped lines between heading and key hint.
            const float unit = std::min({p.Px(1.f), vp->Size.x / 320.f, (vp->Size.y - inset) / 160.f});
            if (unit <= 0.f)
            {
                return;
            }
            const float dlgW = std::min(460.f * unit, vp->Size.x - 36.f * unit);
            const float dlgH = (dlgW < 420.f * unit ? 134.f : 96.f) * unit;
            const ImVec2 dlgMin(vp->Pos.x + (vp->Size.x - dlgW) * .5f, vp->Pos.y + vp->Size.y - 18.f * unit - dlgH);
            const ImVec2 dlgMax(dlgMin.x + dlgW, dlgMin.y + dlgH);
            Spark::Templates::Hud::DrawCard(dl, p, dlgMin, dlgMax, p.info);
            const float x = dlgMin.x + 14.f * unit;
            dl->AddText(HudFontBold(), 13.f * unit, ImVec2(x, dlgMin.y + 10.f * unit), p.info, "NPC DIALOGUE");
            dl->AddText(HudFont(), 12.f * unit, ImVec2(x, dlgMin.y + 32.f * unit), p.text, GetElderDialogueLine(),
                        nullptr, dlgW - 28.f * unit);
            dl->AddText(HudFont(), 11.f * unit, ImVec2(x, dlgMax.y - 22.f * unit), p.muted, "[E / ESC] Close Dialogue");
        };
        // The graphical journal also carries the objective, action and both bars. On a compact
        // viewport it remains readable without drawing the expanded telemetry over itself.
        if (m_fair.Active() && (vp->Size.x < p.Px(640.f) || vp->Size.y < inset + p.Px(380.f)))
        {
            if (m_state.dialogueOpen)
            {
                dialogue();
            }
            else if (vp->Size.x >= p.Px(306.f) && vp->Size.y >= inset + p.Px(190.f))
            {
                controls();
            }
            return;
        }

        // Top-left hero vitals & save card
        const float leftW = p.Px(275.0f);
        const float leftH = p.Px(134.0f);
        const ImVec2 leftMin(vp->Pos.x + margin, vp->Pos.y + margin + inset);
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
                        "HERO DEFEATED - Press [R] to Respawn");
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
        const ImVec2 rightMin(vp->Pos.x + vp->Size.x - margin - rightW, vp->Pos.y + margin + inset);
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

        if (m_state.dialogueOpen)
        {
            dialogue();
        }
        if (!m_fair.Active() || !m_state.dialogueOpen || vp->Size.x >= p.Px(1060.f))
        {
            controls();
        }
    }
#endif

    Spark::IEngineContext* m_context = nullptr;
    std::size_t m_showcaseView = 0;
    float m_viewSeconds = 0.0f;
    ShowcasePropIds m_showcaseProps = kNoShowcaseProps;
    bool m_cueLoaded = false;
    std::string m_spellCue, m_harvestCue;
    Spark::TemplateEntityId m_badge = Spark::InvalidTemplateEntity;
    Spark::ITemplateSceneService* m_scene = nullptr;
    Spark::TemplateSceneBindings m_bindings;
    Spark::TemplateSceneSessionId m_session = Spark::InvalidTemplateSceneSession;
    RPGStarterState m_state;
    RPGStarterState m_savedState;
    std::vector<std::string> m_inventory;
    std::vector<std::string> m_savedInventory;
    Spark::Vec3 m_heroSpawn{};
    Spark::Vec3 m_cameraOffset{};
    Ciderwake::Village m_village;
    Ciderwake::Applebell m_fair;
    float m_cameraPitch = 0.0f;
    float m_boom = 1.0f;
    Spark::Vec3 m_elderPosition{};
    Spark::Vec3 m_relicPosition{};
    Spark::Vec3 m_wardenPosition{};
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
    Spark::TemplateEntityId m_cameraEntity = Spark::InvalidTemplateEntity;
    Spark::TemplateEntityId m_heroEntity = Spark::InvalidTemplateEntity;
    Spark::TemplateEntityId m_elderEntity = Spark::InvalidTemplateEntity;
    Spark::TemplateEntityId m_relicEntity = Spark::InvalidTemplateEntity;
    Spark::TemplateEntityId m_wardenEntity = Spark::InvalidTemplateEntity;
    Spark::TemplateEntityId m_merchantEntity = Spark::InvalidTemplateEntity;
    Spark::TemplateEntityId m_statusHudEntity = Spark::InvalidTemplateEntity;
    Spark::TemplateEntityId m_saveHudEntity = Spark::InvalidTemplateEntity;
    Spark::TemplateEntityId m_questHudEntity = Spark::InvalidTemplateEntity;
};
