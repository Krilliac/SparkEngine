#pragma once

#include "LumenreachCourt.h"
#include "LanternPost.h"
#include <Spark/NativeGraphics.h>
#include <Spark/SparkSDK.h>
#include <Spark/TemplateSceneBindings.h>

#if defined(SPARK_HAS_IMGUI) && __has_include(<imgui.h>)
#include <Spark/TemplateHud.h>
#include <Spark/UiTheme.h>
#include <imgui.h>
#endif

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <numbers>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

enum class MMOStarterFaction : uint8_t
{
    Unassigned = 0,
    Azure = 1,
    Ember = 2
};

struct MMOStarterState
{
    std::string characterName;
    MMOStarterFaction faction = MMOStarterFaction::Unassigned;
    float playerHealth = 100.0f;
    float botHealth = 75.0f;
    float captureProgress = 0.0f;
    float respawnRemaining = 0.0f;
    float botRespawnRemaining = 0.0f;
    float spawnProtectionRemaining = 0.0f;
    uint32_t deaths = 0;
    uint32_t botDefeats = 0;
    bool serverRunning = false;
    bool clientConnected = false;
    bool characterCreated = false;
    bool playerAlive = true;
    bool objectiveCaptured = false;
};

class MMOStarterModule final : public Spark::IModule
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
        static constexpr Showcase stage{"Assets/Materials/arcane_runed_basalt.json",
                                        "Assets/Textures/Badges/mmo_starter_badge.png",
                                        "Assets/Audio/Showcase/mmo_starter.wav",
                                        "Aurora",
                                        Spark::WeatherPreset::Cloudy,
                                        21.0f,
                                        {1.0f, 0.957f, 0.843f},
                                        1.0f,
                                        {{{"Survey Outpost",
                                           {-1.3815f, 3.7579f, -7.6514f, 27.0f, -30.0f, 0.0f, 1.0f, 1.0f, 1.0f},
                                           {{{"Survey Outpost Relay",
                                              "Assets/Models/Lumenreach/guild_waystone.obj",
                                              {-5.35f, 0.0f, -2.25f, 0.0f, 156.0f, 0.0f, 0.98f, 1.14f, 0.98f},
                                              {1.0f, 1.0f, 1.0f, 1.0f}},
                                             {"Survey Outpost Marker",
                                              "Assets/Models/Lumenreach/azure_disc.obj",
                                              {-3.65f, 0.1011f, -2.25f, 0.0f, 0.0f, 0.0f, 1.88f, 0.45f, 1.88f},
                                              {1.0f, 1.0f, 1.0f, 1.0f}}}}},
                                          {"Drone Repair Yard",
                                           {2.2315f, 3.9579f, -7.6514f, 27.0f, 30.0f, 0.0f, 1.0f, 1.0f, 1.0f},
                                           {{{"Drone Repair Dock",
                                              "Assets/Models/Lumenreach/ember_disc.obj",
                                              {5.35f, 0.1348f, -2.25f, 0.0f, 0.0f, 0.0f, 3.45f, 0.6f, 3.45f},
                                              {1.0f, 1.0f, 1.0f, 1.0f}},
                                             {"Drone Repair Unit",
                                              "Assets/Models/Lumenreach/outrider.obj",
                                              {5.35f, 0.354f, -2.25f, 0.0f, 23.0f, 0.0f, 1.9f, 2.13f, 1.9f},
                                              {1.0f, 1.0f, 1.0f, 1.0f}}}}},
                                          {"Transit Checkpoint",
                                           {2.7315f, 3.7529f, -14.4014f, 27.0f, 30.0f, 0.0f, 1.0f, 1.0f, 1.0f},
                                           {{{"Transit Checkpoint Relay",
                                              "Assets/Models/Lumenreach/capture_beacon.obj",
                                              {6.75f, 0.1095f, -9.0f, 0.0f, 23.0f, 0.0f, 2.24f, 0.6f, 2.24f},
                                              {1.0f, 1.0f, 1.0f, 1.0f}},
                                             {"Transit Checkpoint Pad",
                                              "Assets/Models/Lumenreach/ember_disc.obj",
                                              {4.8f, 0.1011f, -9.0f, 0.0f, 0.0f, 0.0f, 1.91f, 0.45f, 1.91f},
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
        if (m_scene && m_scene->IsSessionActive(m_session))
        {
            if (entering)
            {
                // A tour can start with a moving actor directly in front of the borrowed lens.
                m_scene->SetEntityVisible(m_session, m_playerEntity, false);
                m_scene->SetEntityVisible(m_session, m_botEntity, false);
            }
            if (index == 0)
            {
                m_scene->SetEntityVisible(m_session, m_playerEntity, m_state.playerAlive);
                m_scene->SetEntityVisible(m_session, m_botEntity, m_state.botHealth > 0.0f);
            }
            if (m_post.Active())
            {
                SyncCards();
            }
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
        info.name = "MMOStarter";
        info.version = "0.3.0";
        info.sdkVersion = SPARK_SDK_VERSION;
        info.loadOrder = 1000;
        return info;
    }

    bool OnLoad(Spark::IEngineContext* context) override
    {
        OnUnload();
        m_context = context;
        m_controlsLegendHeld = false;
        m_controlsLegendVisible = true;
        ResetSession();
        ResetRuntimeHandles();
        ResetInputEdges();

        if (!context)
        {
            return true;
        }

        m_scene = context->GetTemplateSceneService();
        if (!m_scene || !LoadScene())
        {
            OnUnload();
            return false;
        }

        StartPlayableSession();
        if (context->GetGraphics())
        {
            constexpr Spark::Color white{};
            constexpr Spark::TemplateColorRgba tint{white.r, white.g, white.b, white.a};
            constexpr auto sheet = "Assets/mmo_starter_runtime_sheet.png";
            m_factionHudEntity =
                m_scene->CreateHudSprite(m_session, "MMO Faction HUD", sheet, Spark::MakeTemplateSheetCell(0, 0), tint);
            m_objectiveHudEntity = m_scene->CreateHudSprite(m_session, "MMO Objective HUD", sheet,
                                                            Spark::MakeTemplateSheetCell(1, 2), tint);
            m_statusHudEntity =
                m_scene->CreateHudSprite(m_session, "MMO Status HUD", sheet, Spark::MakeTemplateSheetCell(0, 2), tint);
        }

        if (context->GetGraphics() && !context->IsHeadless())
        {
            m_post.Bind(*m_scene, m_session, m_cameraEntity, m_playerEntity, m_botEntity, m_captureEntity);
            if (m_post.Active())
            {
                const Spark::NativeGraphics window(*context->GetGraphics());
                m_post.Resize(static_cast<float>(window.GetWindowWidth()),
                              static_cast<float>(window.GetWindowHeight()));
            }
        }

        SyncRuntimeState();
        if (context->GetGraphics() || context->GetAudio())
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
                const auto load = [&](std::string_view key, std::string_view path)
                {
                    if (!std::filesystem::is_regular_file(root / path, ec))
                    {
                        return false;
                    }
                    const auto file = (root / path).generic_u8string();
                    return m_scene->LoadSoundCue(key, {reinterpret_cast<const char*>(file.data()), file.size()});
                };
                // Audio names share a host registry. Own only the keys this session loaded.
                const auto prefix = "MMOStarter/" + std::to_string(m_session) + "/";
                const auto loadEffect = [&](std::string_view path)
                {
                    const auto key = prefix + std::string(path);
                    return load(key, path) ? key : std::string{};
                };
                m_cueLoaded = load(stage.cue, stage.cue);
                m_portalCue = loadEffect("Assets/Audio/Showcase/portal.wav");
                m_strikeCue = loadEffect("Assets/Audio/Showcase/strike.wav");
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
        for (auto* cue : {&m_portalCue, &m_strikeCue})
        {
            if (m_scene && !cue->empty())
            {
                m_scene->UnloadSoundCue(*cue);
            }
            cue->clear();
        }
        m_cueLoaded = false;
        m_showcaseProps = kNoShowcaseProps;
        m_showcaseView = 0;
        m_viewSeconds = 0.0f;
        m_badge = Spark::InvalidTemplateEntity;
        // CloseSession removes the complete set, including hidden sprites and flight parts.
        m_post = {};
        if (m_scene && m_session != Spark::InvalidTemplateSceneSession)
        {
            m_scene->CloseSession(m_session);
        }
        m_session = Spark::InvalidTemplateSceneSession;
        m_bindings = {};
        m_scene = nullptr;
        ResetRuntimeHandles();
        m_controlsLegendHeld = false;
        m_context = nullptr;
        m_state.serverRunning = false;
        m_state.clientConnected = false;
        ResetSession();
        ResetInputEdges();
        m_playerSpawn = {};
        m_botSpawn = {};
        m_cameraOffset = {};
        m_playerYawDegrees = 0.0f;
        m_botAttackCooldown = 0.0f;
        m_controlsLegendVisible = true;
    }

    bool SupportsHotReload() const override { return false; }

    void OnUpdate(float deltaTime) override
    {
        if (!std::isfinite(deltaTime) || deltaTime <= 0.0f)
        {
            return;
        }

        // Deadlines use a bounded wall clock; movement and physics use at most 250 ms.
        const float clockDeltaTime = std::min(deltaTime, 10.0f);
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

        if (!m_state.playerAlive)
        {
            m_state.respawnRemaining = std::max(0.0f, m_state.respawnRemaining - clockDeltaTime);
            if (m_state.respawnRemaining == 0.0f)
            {
                m_state.playerHealth = 100.0f;
                m_playerMana = kMaxMana;
                m_state.playerAlive = true;
                m_state.spawnProtectionRemaining = SpawnProtectionSeconds;
                ResetPlayerTransform();
            }
        }
        else
        {
            m_state.spawnProtectionRemaining = std::max(0.0f, m_state.spawnProtectionRemaining - clockDeltaTime);
            m_playerMana = std::min(kMaxMana, m_playerMana + kManaRegenPerSecond * deltaTime);
        }

        m_post.Advance(deltaTime, clockDeltaTime);
        m_channelled = false;
        UpdateRuntimeInput(deltaTime);
        UpdateTrainingBot(deltaTime, clockDeltaTime);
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
            if (m_post.Active() && !shot)
            {
                m_post.RenderEncounter(m_channelled);
            }
            else
            {
                m_scene->RenderSession(m_session, m_cameraEntity);
            }
            if (touring)
            {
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
            if (m_post.Active())
            {
                m_post.Resize(static_cast<float>(width), static_cast<float>(height));
                SyncCards();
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
        if (!m_post.Active() || !GetShowcaseView())
        {
            RenderOverlay();
        }
#endif
    }

    bool StartLocalSession()
    {
        if (m_state.serverRunning)
        {
            return false;
        }
        m_state.serverRunning = true;
        m_state.clientConnected = true;
        return true;
    }

    bool CreateCharacter(const std::string& name)
    {
        if (!m_state.clientConnected || name.size() < 3 || name.size() > 16 || !HasVisibleText(name))
        {
            return false;
        }
        m_state.characterName = name;
        m_state.characterCreated = true;
        return true;
    }

    bool SelectFaction(MMOStarterFaction faction)
    {
        if (!m_state.characterCreated || (faction != MMOStarterFaction::Azure && faction != MMOStarterFaction::Ember))
        {
            return false;
        }
        m_state.faction = faction;
        return true;
    }

    [[nodiscard]] float GetCaptureSecondsRemaining() const
    {
        return (100.0f - m_state.captureProgress) / kCapturePerSecond;
    }

    bool AdvanceCapture(float seconds)
    {
        if (!CanPlay() || !std::isfinite(seconds) || seconds <= 0.0f || m_state.objectiveCaptured)
        {
            return false;
        }
        // Bound the product even when MSVC folds a large constant before pruning the partial-capture path.
        const float elapsed = std::min(seconds, 100.0f / kCapturePerSecond);
        if (elapsed >= GetCaptureSecondsRemaining())
        {
            m_state.captureProgress = 100.0f;
        }
        else
        {
            m_state.captureProgress = std::min(100.0f, m_state.captureProgress + elapsed * kCapturePerSecond);
        }
        m_state.objectiveCaptured = m_state.captureProgress == 100.0f;
        if (m_state.objectiveCaptured)
        {
            m_post.Secured();
            if (m_scene && !m_portalCue.empty() && m_scene->IsSessionActive(m_session))
            {
                m_scene->PlaySoundEffect(m_portalCue, .65f, 1.f);
            }
        }
        return true;
    }

    bool AttackBot()
    {
        if (!CanPlay() || m_state.objectiveCaptured || m_state.botHealth <= 0.0f)
        {
            return false;
        }
        m_post.Struck();
        if (m_scene && !m_strikeCue.empty() && m_scene->IsSessionActive(m_session))
        {
            m_scene->PlaySoundEffect(m_strikeCue, .58f, m_state.botHealth <= 25.f ? .82f : 1.f);
        }
        m_playerMana = std::max(0.0f, m_playerMana - 8.0f);
        m_state.botHealth = std::max(0.0f, m_state.botHealth - 25.0f);
        if (m_state.botHealth == 0.0f)
        {
            ++m_state.botDefeats;
            m_state.botRespawnRemaining = BotRespawnSeconds;
        }
        return true;
    }

    void DamagePlayer(float amount)
    {
        if (!CanPlay() || m_state.spawnProtectionRemaining > 0.0f || !std::isfinite(amount) || amount <= 0.0f)
        {
            return;
        }
        m_state.playerHealth = std::max(0.0f, m_state.playerHealth - amount);
        if (m_state.playerHealth == 0.0f)
        {
            m_state.playerAlive = false;
            m_state.respawnRemaining = 3.0f;
            ++m_state.deaths;
        }
    }

    bool SubmitChat(const std::string& message)
    {
        if (!m_state.clientConnected || !m_state.characterCreated || message.empty() || message.size() > 120 ||
            !HasVisibleText(message))
        {
            return false;
        }
        if (m_chatLog.size() == 8)
        {
            m_chatLog.erase(m_chatLog.begin());
        }
        m_post.Posted();
        m_chatLog.push_back(m_state.characterName.empty() ? message : m_state.characterName + ": " + message);
        return true;
    }

    void ResetSession()
    {
        m_state = {};
        m_playerMana = kMaxMana;
        m_chatScrollOffset = 0;
        m_chatLog.clear();
        m_post.Reset();
        m_channelled = false;
    }

    void ScrollChat(int delta)
    {
        const int maxOffset = std::max(0, static_cast<int>(m_chatLog.size()) - kChatRows);
        m_chatScrollOffset += std::clamp(delta, -m_chatScrollOffset, maxOffset - m_chatScrollOffset);
    }

    /// Oldest to newest. The borrowed rows expire on the next chat mutation or session reset.
    [[nodiscard]] std::span<const std::string> GetVisibleChat() const
    {
        const auto end = m_chatLog.size() - static_cast<std::size_t>(m_chatScrollOffset);
        return std::span<const std::string>(m_chatLog).first(end).last(std::min<std::size_t>(end, kChatRows));
    }

    [[nodiscard]] const MMOStarterState& GetState() const { return m_state; }
    [[nodiscard]] const std::vector<std::string>& GetChatLog() const { return m_chatLog; }
    [[nodiscard]] const char* GetZoneId() const { return "Frontier-01"; }
    [[nodiscard]] uint32_t GetOnlinePlayerCount() const { return m_state.clientConnected ? 2u : 0u; }
    [[nodiscard]] const char* GetReplicationStatus() const
    {
        return (m_state.serverRunning && m_state.clientConnected) ? "Synced (Local)" : "Offline";
    }
    [[nodiscard]] float GetPlayerMana() const { return m_playerMana; }
    [[nodiscard]] bool IsControlsLegendVisible() const { return m_controlsLegendVisible; }
    void SetControlsLegendVisible(bool visible) { m_controlsLegendVisible = visible; }
    void ToggleControlsLegend() { m_controlsLegendVisible = !m_controlsLegendVisible; }

    [[nodiscard]] std::string FormatHudSummary() const
    {
        if (const auto* view = GetShowcaseView())
        {
            return std::string(view->name) + " | " + std::string(GetShowcase().sky) + " | F2";
        }
        char buf[256];
        std::snprintf(buf, sizeof(buf),
                      "MMOStarter | Zone: %s | Online: %u | Replication: %s | HP: %.0f/100 MP: %.0f/100 | "
                      "Capture: %.0f%% | Chat: %zu",
                      GetZoneId(), GetOnlinePlayerCount(), GetReplicationStatus(), m_state.playerHealth, m_playerMana,
                      m_state.captureProgress, m_chatLog.size());
        return buf;
    }
    [[nodiscard]] bool CanPlay() const
    {
        const bool hasPlayableFaction =
            m_state.faction == MMOStarterFaction::Azure || m_state.faction == MMOStarterFaction::Ember;
        return m_state.serverRunning && m_state.clientConnected && m_state.characterCreated && hasPlayableFaction &&
               m_state.playerAlive;
    }

  private:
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

    static constexpr int kChatRows = 4;
    static constexpr float kCapturePerSecond = 20.0f;

    bool LoadScene()
    {
        for (const char* candidate : {"Startup.sparkscene", "Scenes/Frontier.sparkscene"})
        {
            m_session = m_scene->OpenSession("MMOStarter");
            if (m_session == Spark::InvalidTemplateSceneSession)
            {
                return false;
            }
            m_bindings.Begin(*m_scene, m_session);
            if (m_scene->LoadSceneFromCandidates(m_session, &candidate, 1) && BindScene())
            {
                return true;
            }
            m_scene->CloseSession(m_session);
            m_session = Spark::InvalidTemplateSceneSession;
        }
        return false;
    }

    bool BindScene()
    {
        m_cameraEntity = m_scene->FindEntity(m_session, "Main Camera");
        m_playerEntity = m_scene->FindEntity(m_session, "Local Player");
        m_botEntity = m_scene->FindEntity(m_session, "Training Bot");
        m_captureEntity = m_scene->FindEntity(m_session, "Capture Point");
        return ReadGameplayLayout();
    }

    void ApplySceneEdits()
    {
        if (!ReadGameplayLayout())
        {
            return;
        }
        if (m_bindings.Turned(m_playerEntity))
        {
            m_playerYawDegrees = m_playerSpawn.rotY;
        }
        // Use the same walkable spawn recovery for a live move as for a fresh load.
        if (m_bindings.Moved(m_playerEntity))
        {
            ResetPlayerTransform();
        }
        if (m_bindings.Moved(m_botEntity))
        {
            m_bindings.Write(m_botEntity, m_botSpawn);
        }
        m_post.RefreshMarket();
    }

    bool ReadGameplayLayout()
    {
        Spark::TemplateTransform camera{};
        if (!m_bindings.Read(m_cameraEntity, camera) || !IsValidPose(camera) ||
            !m_scene->HasCamera(m_session, m_cameraEntity) ||
            !m_bindings.Read(m_playerEntity, m_playerSpawn) ||
            !m_scene->HasMeshRenderer(m_session, m_playerEntity) ||
            !m_bindings.Read(m_botEntity, m_botSpawn) ||
            !m_scene->HasMeshRenderer(m_session, m_botEntity) || !m_scene->HasTransform(m_session, m_captureEntity) ||
            !m_scene->HasMeshRenderer(m_session, m_captureEntity))
        {
            return false;
        }
        m_court.Bind(*m_scene, m_session, &m_bindings);
        m_cameraPitch = camera.rotX;
        m_cameraOffset = {camera.posX - m_playerSpawn.posX, camera.posY - m_playerSpawn.posY,
                          camera.posZ - m_playerSpawn.posZ};
        // Preserve the authored camera offset and remember safe positions for every reset.
        for (auto* spawn : {&m_playerSpawn, &m_botSpawn})
        {
            Lumenreach::Point p{spawn->posX, spawn->posZ};
            if (!m_court.Recover(p))
            {
                return false;
            }
            spawn->posX = p.x;
            spawn->posZ = p.z;
        }
        return true;
    }

    static constexpr float PlayerMoveSpeed = 6.0f;
    static constexpr float BotMoveSpeed = 2.5f;
    static constexpr float BotAttackRangeSquared = 12.25f;
    static constexpr float BotMeleeRangeSquared = 4.0f;
    static constexpr float CaptureRangeSquared = 25.0f;
    static constexpr float BotAttackInterval = 1.2f;
    static constexpr float BotDamage = 12.0f;
    static constexpr float BotRespawnSeconds = 4.0f;
    static constexpr float SpawnProtectionSeconds = 1.5f;
    static constexpr float kMaxMana = 100.0f;
    static constexpr float kManaRegenPerSecond = 6.0f;

    [[nodiscard]] static bool HasVisibleText(const std::string& value)
    {
        return std::ranges::any_of(value, [](unsigned char character) { return !std::isspace(character); });
    }

    void ResetRuntimeHandles()
    {
        m_cameraEntity = Spark::InvalidTemplateEntity;
        m_playerEntity = Spark::InvalidTemplateEntity;
        m_botEntity = Spark::InvalidTemplateEntity;
        m_captureEntity = Spark::InvalidTemplateEntity;
        m_factionHudEntity = Spark::InvalidTemplateEntity;
        m_objectiveHudEntity = Spark::InvalidTemplateEntity;
        m_statusHudEntity = Spark::InvalidTemplateEntity;
    }

    void ResetInputEdges()
    {
        m_attackHeld = false;
        m_damageHeld = false;
        m_chatHeld = false;
        m_resetHeld = false;
    }

    void StartPlayableSession()
    {
        ResetSession();
        StartLocalSession();
        CreateCharacter("Astra");
        SelectFaction(MMOStarterFaction::Azure);
        m_botAttackCooldown = 0.0f;
        m_state.spawnProtectionRemaining = SpawnProtectionSeconds;
        ResetPlayerTransform();
        m_bindings.Write(m_botEntity, m_botSpawn);
    }

    void ResetPlayerTransform()
    {
        m_playerYawDegrees = m_playerSpawn.rotY;
        m_boom = 1.0f;
        if (m_scene)
        {
            m_bindings.Write(m_playerEntity, m_playerSpawn);
        }
    }

    [[nodiscard]] bool IsWithin(Spark::TemplateEntityId firstEntity, Spark::TemplateEntityId secondEntity,
                                float rangeSquared, bool checkCover = true) const
    {
        Spark::TemplateTransform first{};
        Spark::TemplateTransform second{};
        if (!m_scene || !m_scene->GetTransform(m_session, firstEntity, first) ||
            !m_scene->GetTransform(m_session, secondEntity, second))
        {
            return false;
        }
        const float x = first.posX - second.posX;
        const float z = first.posZ - second.posZ;
        // The beacon itself is solid. Its capture ring remains reachable without
        // a clear line through the pedestal. Melee cannot pass through the scenery.
        return x * x + z * z <= rangeSquared && (!checkCover || secondEntity == m_captureEntity ||
                                                 m_court.Clear({first.posX, first.posZ}, {second.posX, second.posZ}));
    }

    void UpdateRuntimeInput(float deltaTime)
    {
        if (!m_scene || !m_context->GetInput() || !m_scene->IsSessionActive(m_session))
        {
            return;
        }

        const bool resetDown = m_scene->IsKeyDown('R');
        if (resetDown && !m_resetHeld)
        {
            StartPlayableSession();
            ResetInputEdges();
            m_resetHeld = true;
            return;
        }
        m_resetHeld = resetDown;

        const bool legendDown = m_scene->IsKeyDown(Spark::TemplateKey::F1);
        if (legendDown && !m_controlsLegendHeld)
        {
            ToggleControlsLegend();
        }
        m_controlsLegendHeld = legendDown;

        if (m_scene->IsKeyDown('1'))
        {
            SelectFaction(MMOStarterFaction::Azure);
        }
        if (m_scene->IsKeyDown('2'))
        {
            SelectFaction(MMOStarterFaction::Ember);
        }

        if (CanPlay())
        {
            float x = 0.0f;
            float z = 0.0f;
            if (m_scene->IsKeyDown('W'))
            {
                z += 1.0f;
            }
            if (m_scene->IsKeyDown('S'))
            {
                z -= 1.0f;
            }
            if (m_scene->IsKeyDown('D'))
            {
                x += 1.0f;
            }
            if (m_scene->IsKeyDown('A'))
            {
                x -= 1.0f;
            }
            const float length = std::sqrt(x * x + z * z);
            if (length > 1.0f)
            {
                x /= length;
                z /= length;
            }
            Spark::TemplateTransform player{};
            if (m_scene->GetTransform(m_session, m_playerEntity, player))
            {
                const Lumenreach::Point from{player.posX, player.posZ};
                const auto to = m_court.Walk(from, Lumenreach::Point{x, z} * (PlayerMoveSpeed * deltaTime));
                m_playerYawDegrees = Lumenreach::Heading(to - from, m_playerYawDegrees);
                m_post.Walked(std::sqrt((to - from).LengthSquared()));
                player.posX = to.x;
                player.posZ = to.z;
                player.posY = m_playerSpawn.posY + m_court.Surface(to);
                player.rotY = m_playerYawDegrees;
                m_bindings.Write(m_playerEntity, player);
            }

            if (m_scene->IsKeyDown('E') && IsWithin(m_playerEntity, m_captureEntity, CaptureRangeSquared))
            {
                m_channelled = AdvanceCapture(deltaTime);
            }
        }

        const bool attackDown = m_scene->IsKeyDown(Spark::TemplateKey::Space);
        if (attackDown && !m_attackHeld && IsWithin(m_playerEntity, m_botEntity, BotAttackRangeSquared))
        {
            AttackBot();
        }
        m_attackHeld = attackDown;

        const bool damageDown = m_scene->IsKeyDown('H');
        if (damageDown && !m_damageHeld)
        {
            DamagePlayer(25.0f);
        }
        m_damageHeld = damageDown;

        const bool chatDown = m_scene->IsKeyDown('T');
        if (chatDown && !m_chatHeld)
        {
            SubmitChat("Frontier secure.");
        }
        m_chatHeld = chatDown;
    }

    // Game-thread mutation of owned bot state; both time values are finite and bounded by OnUpdate.
    void UpdateTrainingBot(float deltaTime, float clockDeltaTime)
    {
        m_botAttackCooldown = std::max(0.0f, m_botAttackCooldown - deltaTime);
        if (m_state.botHealth <= 0.0f)
        {
            if (m_state.objectiveCaptured)
            {
                return;
            }
            m_state.botRespawnRemaining = std::max(0.0f, m_state.botRespawnRemaining - clockDeltaTime);
            if (m_state.botRespawnRemaining > 0.0f)
            {
                return;
            }
            m_state.botHealth = 75.0f;
            if (m_scene)
            {
                m_bindings.Write(m_botEntity, m_botSpawn);
            }
        }

        if (!CanPlay() || m_state.objectiveCaptured)
        {
            return;
        }

        Spark::TemplateTransform bot{};
        Spark::TemplateTransform player{};
        if (!m_scene || !m_scene->GetTransform(m_session, m_botEntity, bot) ||
            !m_scene->GetTransform(m_session, m_playerEntity, player))
        {
            return;
        }

        Lumenreach::Point from{bot.posX, bot.posZ};
        if (!m_court.Recover(from))
        {
            return;
        }
        const Lumenreach::Point to{player.posX, player.posZ};
        const auto delta = to - from;
        if (delta.LengthSquared() > BotMeleeRangeSquared || !m_court.Clear(from, to))
        {
            const auto next = m_court.Pursue(from, to, BotMoveSpeed * deltaTime);
            bot.posX = next.x;
            bot.posZ = next.z;
            bot.posY = m_botSpawn.posY + m_court.Surface(next);
            bot.rotY = Lumenreach::Heading(next - from, bot.rotY);
        }
        else
        {
            bot.posX = from.x;
            bot.posZ = from.z;
            bot.posY = m_botSpawn.posY + m_court.Surface(from);
            bot.rotY = Lumenreach::Heading(delta, bot.rotY);
            if (m_botAttackCooldown == 0.0f && m_state.spawnProtectionRemaining == 0.0f)
            {
                DamagePlayer(BotDamage);
                m_botAttackCooldown = BotAttackInterval;
            }
        }
        m_bindings.Write(m_botEntity, bot);
    }

    void SyncRuntimeState(float deltaTime = 0.0f)
    {
        if (!m_scene || !m_scene->IsSessionActive(m_session))
        {
            return;
        }
        m_scene->SetEntityVisible(m_session, m_playerEntity, m_state.playerAlive);
        m_scene->SetEntityEmissive(m_session, m_playerEntity,
                                   m_state.faction == MMOStarterFaction::Ember ? 0.2f : 0.08f);
        m_scene->SetEntityVisible(m_session, m_botEntity, m_state.botHealth > 0.0f);
        m_scene->SetEntityEmissive(m_session, m_botEntity, 0.05f);
        m_scene->SetEntityEmissive(m_session, m_captureEntity,
                                   m_state.objectiveCaptured ? 0.8f : m_state.captureProgress / 250.0f);

        Spark::TemplateTransform camera{};
        Spark::TemplateTransform player{};
        if (m_scene->GetTransform(m_session, m_cameraEntity, camera) &&
            m_scene->GetTransform(m_session, m_playerEntity, player))
        {
            const float safe =
                m_court.Boom({player.posX, player.posZ}, {m_cameraOffset.x, m_cameraOffset.z}, m_cameraOffset.y);
            // Contract immediately for clearance and ease back to the authored framing.
            m_boom = std::min(safe, m_boom + 1.8f * deltaTime);
            camera.posX = player.posX + m_cameraOffset.x * m_boom;
            camera.posY = player.posY + m_cameraOffset.y;
            camera.posZ = player.posZ + m_cameraOffset.z * m_boom;
            camera.rotX = Lumenreach::Court::Pitch(m_cameraPitch, m_boom);
            m_bindings.Write(m_cameraEntity, camera);
        }

        SyncCards();
    }

    void SyncCards()
    {
        const bool graphics = m_context->GetGraphics() != nullptr;
        if (m_post.Active())
        {
            const bool playing = CanPlay();
            const bool nearBot = playing && m_state.botHealth > 0.f &&
                                 IsWithin(m_playerEntity, m_botEntity, BotAttackRangeSquared, false);
            const Lumenreach::PostState state{m_state.playerHealth / 100.f,
                                              m_playerMana / kMaxMana,
                                              m_state.botHealth / 75.f,
                                              m_state.captureProgress / 100.f,
                                              1.f - m_state.botRespawnRemaining / BotRespawnSeconds,
                                              m_state.faction == MMOStarterFaction::Ember,
                                              playing,
                                              m_state.playerAlive,
                                              m_state.spawnProtectionRemaining > 0.f,
                                              playing && IsWithin(m_playerEntity, m_captureEntity, CaptureRangeSquared),
                                              m_channelled,
                                              m_state.objectiveCaptured,
                                              nearBot && IsWithin(m_playerEntity, m_botEntity, BotAttackRangeSquared),
                                              nearBot};
            if (m_post.Sync(m_court, state, !graphics || m_context->IsHeadless() || m_showcaseView != 0))
            {
                for (auto id : {m_factionHudEntity, m_objectiveHudEntity, m_statusHudEntity})
                {
                    m_scene->SetEntityVisible(m_session, id, false);
                }
                return;
            }
        }
        if (!graphics)
        {
            return;
        }
        const uint32_t column = m_state.faction == MMOStarterFaction::Ember ? 1u : 0u;
        m_scene->SetSpriteUvRect(m_session, m_factionHudEntity, Spark::MakeTemplateSheetCell(column, 0));
        m_scene->SetEntityVisible(m_session, m_factionHudEntity, m_state.characterCreated);
        m_scene->SetSpriteUvRect(m_session, m_objectiveHudEntity,
                                 Spark::MakeTemplateSheetCell(m_state.objectiveCaptured ? 2 : 1, 2));
        m_scene->SetEntityVisible(m_session, m_objectiveHudEntity, CanPlay() || m_state.objectiveCaptured);

        auto status = Spark::MakeTemplateSheetCell(0, 1);
        if (!m_state.playerAlive)
        {
            status = Spark::MakeTemplateSheetCell(1, 1);
        }
        else if (m_state.spawnProtectionRemaining <= 0.0f && m_state.botHealth > 0.0f && !m_chatLog.empty())
        {
            status = Spark::MakeTemplateSheetCell(0, 2);
        }
        m_scene->SetSpriteUvRect(m_session, m_statusHudEntity, status);
        const bool showStatus = !m_state.playerAlive || m_state.spawnProtectionRemaining > 0.0f ||
                                m_state.botHealth < 75.0f || !m_chatLog.empty();
        m_scene->SetEntityVisible(m_session, m_statusHudEntity, showStatus);

        m_scene->PlaceHudSprite(m_session, m_cameraEntity, m_factionHudEntity, -0.13f, 0.08f, 0.32f, 0.05f, 0.05f);
        m_scene->PlaceHudSprite(m_session, m_cameraEntity, m_objectiveHudEntity, 0.0f, 0.08f, 0.32f, 0.05f, 0.05f);
        m_scene->PlaceHudSprite(m_session, m_cameraEntity, m_statusHudEntity, 0.13f, 0.08f, 0.32f, 0.05f, 0.05f);
    }

#if defined(SPARK_HAS_IMGUI) && __has_include(<imgui.h>)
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

        // Top-left Zone / Replication / Capture card
        const float leftW = p.Px(275.0f);
        const float leftH = p.Px(126.0f);
        const ImVec2 leftMin(vp->Pos.x + margin, vp->Pos.y + margin);
        const ImVec2 leftMax(leftMin.x + leftW, leftMin.y + leftH);
        Spark::Templates::Hud::DrawCard(dl, p, leftMin, leftMax, m_state.objectiveCaptured ? p.success : p.accent);

        char zoneBuf[96];
        std::snprintf(zoneBuf, sizeof(zoneBuf), "ZONE %s   ONLINE: %u", GetZoneId(), GetOnlinePlayerCount());
        dl->AddText(HudFontBold(), p.Px(13.0f), ImVec2(leftMin.x + p.Px(12.0f), leftMin.y + p.Px(10.0f)), p.accent,
                    zoneBuf);

        char repBuf[96];
        std::snprintf(repBuf, sizeof(repBuf), "Replication: %s", GetReplicationStatus());
        dl->AddText(HudFont(), p.Px(12.0f), ImVec2(leftMin.x + p.Px(12.0f), leftMin.y + p.Px(32.0f)),
                    m_state.clientConnected ? p.success : p.error, repBuf);

        const char* factionName = m_state.faction == MMOStarterFaction::Azure
                                      ? "Azure"
                                      : (m_state.faction == MMOStarterFaction::Ember ? "Ember" : "Unassigned");
        char charBuf[96];
        std::snprintf(charBuf, sizeof(charBuf), "%s [%s]   Bots Defeated: %u",
                      m_state.characterName.empty() ? "Guest" : m_state.characterName.c_str(), factionName,
                      m_state.botDefeats);
        dl->AddText(HudFont(), p.Px(12.0f), ImVec2(leftMin.x + p.Px(12.0f), leftMin.y + p.Px(52.0f)), p.text, charBuf);

        char capBuf[64];
        std::snprintf(capBuf, sizeof(capBuf), "Capture Objective: %.0f%%%s", m_state.captureProgress,
                      m_state.objectiveCaptured ? " [CAPTURED]" : "");
        dl->AddText(HudFont(), p.Px(11.0f), ImVec2(leftMin.x + p.Px(12.0f), leftMin.y + p.Px(74.0f)), p.muted, capBuf);
        Spark::Templates::Hud::DrawProgressBar(dl, p, ImVec2(leftMin.x + p.Px(12.0f), leftMin.y + p.Px(92.0f)),
                                               leftW - p.Px(24.0f), p.Px(10.0f), m_state.captureProgress / 100.0f,
                                               m_state.objectiveCaptured ? p.success : p.info);

        // Top-right Health & Mana vitals card
        const float vitW = p.Px(240.0f);
        const float vitH = p.Px(108.0f);
        const ImVec2 vitMin(vp->Pos.x + vp->Size.x - margin - vitW, vp->Pos.y + margin);
        const ImVec2 vitMax(vitMin.x + vitW, vitMin.y + vitH);
        Spark::Templates::Hud::DrawCard(dl, p, vitMin, vitMax, m_state.playerAlive ? p.success : p.error);

        dl->AddText(HudFontBold(), p.Px(13.0f), ImVec2(vitMin.x + p.Px(12.0f), vitMin.y + p.Px(10.0f)),
                    m_state.playerAlive ? p.text : p.error, m_state.playerAlive ? "VITALS" : "RESPAWNING");
        char hpBuf[64];
        std::snprintf(hpBuf, sizeof(hpBuf), "HP %.0f / 100", m_state.playerHealth);
        dl->AddText(HudFont(), p.Px(11.0f), ImVec2(vitMin.x + p.Px(12.0f), vitMin.y + p.Px(30.0f)), p.text, hpBuf);
        Spark::Templates::Hud::DrawProgressBar(dl, p, ImVec2(vitMin.x + p.Px(12.0f), vitMin.y + p.Px(46.0f)),
                                               vitW - p.Px(24.0f), p.Px(9.0f), m_state.playerHealth / 100.0f,
                                               m_state.playerHealth <= 25.0f ? p.error : p.success);
        char mpBuf[64];
        std::snprintf(mpBuf, sizeof(mpBuf), "MP %.0f / 100", m_playerMana);
        dl->AddText(HudFont(), p.Px(11.0f), ImVec2(vitMin.x + p.Px(12.0f), vitMin.y + p.Px(62.0f)), p.muted, mpBuf);
        Spark::Templates::Hud::DrawProgressBar(dl, p, ImVec2(vitMin.x + p.Px(12.0f), vitMin.y + p.Px(78.0f)),
                                               vitW - p.Px(24.0f), p.Px(9.0f), m_playerMana / kMaxMana, p.info);

        // Leave room for both one-row and compact camera instruments.
        ImGuiViewport guide;
        guide.Pos = vp->Pos;
        guide.Size = vp->Size;
        if (m_post.Active() && m_showcaseView == 0)
        {
            guide.Size.y -= Lumenreach::LanternPost::BottomInset(guide.Size.x, guide.Size.y);
        }

        // Bottom-right scrollable Chat Log card
        const float chatW = p.Px(300.0f);
        const float chatH = p.Px(116.0f);
        const ImVec2 chatMin(vp->Pos.x + vp->Size.x - margin - chatW, guide.Pos.y + guide.Size.y - margin - chatH);
        const ImVec2 chatMax(chatMin.x + chatW, chatMin.y + chatH);
        Spark::Templates::Hud::DrawCard(dl, p, chatMin, chatMax, p.info);
        dl->AddText(HudFontBold(), p.Px(12.0f), ImVec2(chatMin.x + p.Px(12.0f), chatMin.y + p.Px(8.0f)), p.info,
                    "ZONE CHAT  [T: Send]");
        if (m_chatLog.empty())
        {
            dl->AddText(HudFont(), p.Px(11.0f), ImVec2(chatMin.x + p.Px(12.0f), chatMin.y + p.Px(32.0f)), p.muted,
                        "No messages yet.");
        }
        else
        {
            float y = chatMin.y + p.Px(30.0f);
            for (const auto& message : GetVisibleChat())
            {
                dl->AddText(HudFont(), p.Px(11.0f), ImVec2(chatMin.x + p.Px(12.0f), y), p.text, message.c_str());
                y += p.Px(18.0f);
            }
        }

        Spark::Templates::Hud::DrawControlsLegend(dl, p, &guide, "MMO CONTROLS [F1]",
                                                  {{"WASD", "Move Character"},
                                                   {"Space", "Attack Bot"},
                                                   {"E", "Hold to Capture"},
                                                   {"1 / 2", "Azure / Ember"},
                                                   {"T / H / R", "Chat / Dmg / Reset"},
                                                   {"F2", "Cycle Showcase"},
                                                   {"F1", "Toggle Controls"}},
                                                  m_controlsLegendVisible);
    }
#endif

    Spark::IEngineContext* m_context = nullptr;
    std::size_t m_showcaseView = 0;
    float m_viewSeconds = 0.0f;
    ShowcasePropIds m_showcaseProps = kNoShowcaseProps;
    bool m_cueLoaded = false;
    std::string m_portalCue, m_strikeCue;
    Spark::TemplateEntityId m_badge = Spark::InvalidTemplateEntity;
    Spark::ITemplateSceneService* m_scene = nullptr;
    Spark::TemplateSceneBindings m_bindings;
    Spark::TemplateSceneSessionId m_session = Spark::InvalidTemplateSceneSession;
    MMOStarterState m_state;
    std::vector<std::string> m_chatLog;
    Spark::TemplateTransform m_playerSpawn{};
    Spark::TemplateTransform m_botSpawn{};
    Spark::Vec3 m_cameraOffset{};
    float m_playerYawDegrees = 0.0f;
    float m_botAttackCooldown = 0.0f;
    float m_playerMana = kMaxMana;
    int m_chatScrollOffset = 0;
    Lumenreach::Court m_court;
    Lumenreach::LanternPost m_post;
    bool m_channelled = false;
    float m_cameraPitch = 0.0f;
    float m_boom = 1.0f;
    Spark::TemplateEntityId m_cameraEntity = Spark::InvalidTemplateEntity;
    Spark::TemplateEntityId m_playerEntity = Spark::InvalidTemplateEntity;
    Spark::TemplateEntityId m_botEntity = Spark::InvalidTemplateEntity;
    Spark::TemplateEntityId m_captureEntity = Spark::InvalidTemplateEntity;
    Spark::TemplateEntityId m_factionHudEntity = Spark::InvalidTemplateEntity;
    Spark::TemplateEntityId m_objectiveHudEntity = Spark::InvalidTemplateEntity;
    Spark::TemplateEntityId m_statusHudEntity = Spark::InvalidTemplateEntity;
    bool m_attackHeld = false;
    bool m_damageHeld = false;
    bool m_chatHeld = false;
    bool m_resetHeld = false;
    bool m_controlsLegendHeld = false;
    bool m_controlsLegendVisible = true;
};
