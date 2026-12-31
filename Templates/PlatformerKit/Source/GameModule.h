#pragma once

#include "Cloudrail.h"
#include <Spark/NativeGraphics.h>
#include <Spark/SparkSDK.h>
#include <Spark/TemplateSceneBindings.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <limits>
#include <numbers>
#include <optional>
#include <string>
#include <string_view>

struct PlatformerKitState
{
    float x = 0.0f;
    float y = 0.0f;
    float velocityX = 0.0f;
    float velocityY = 0.0f;
    float checkpointX = 0.0f;
    float checkpointY = 0.0f;
    float elapsedSeconds = 0.0f;
    uint32_t lives = 3;
    uint32_t coins = 0;
    uint32_t deaths = 0;
    uint32_t jumpsUsed = 0;
    bool grounded = true;
    bool sprinting = false;
    bool checkpointActive = false;
    bool finished = false;
};

class PlatformerKitModule final : public Spark::IModule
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
        static constexpr Showcase stage{"Assets/Materials/forged_trim_bronze.json",
                                        "Assets/Textures/Badges/platformer_kit_badge.png",
                                        "Assets/Audio/Showcase/platformer_kit.wav",
                                        "Apricot dawn",
                                        Spark::WeatherPreset::Clear,
                                        7.0f,
                                        {1.0f, 0.923f, 0.775f},
                                        1.25f,
                                        {{{"Starting Overlook",
                                           {-5.8819f, 2.2875f, -2.1966f, 12.0f, -9.0f, 0.0f, 1.0f, 1.0f, 1.0f},
                                           {{{"Starting Overlook Ledge",
                                              "Assets/Models/Windpost/windway.obj",
                                              {-6.8f, 0.3f, 3.6f, 0.0f, 0.0f, 0.0f, 3.1f, 0.8f, 2.0f},
                                              {0.64f, 0.867f, 0.97f, 1.0f}},
                                             {"Starting Overlook Banner",
                                              "Assets/Models/Windpost/beacon.obj",
                                              {-6.8f, 1.27f, 3.6f, 0.0f, 0.0f, 0.0f, 0.65f, 1.5f, 0.65f},
                                              {0.648f, 0.858f, 1.0f, 1.0f}}}}},
                                          {"Summit Rest",
                                           {6.8819f, 6.7225f, 3.6034f, 12.0f, 9.0f, 0.0f, 1.0f, 1.0f, 1.0f},
                                           {{{"Summit Rest Ledge",
                                              "Assets/Models/Windpost/windway.obj",
                                              {7.8f, 4.7f, 9.4f, 0.0f, 0.0f, 0.0f, 3.6f, 0.8f, 2.2f},
                                              {0.64f, 0.867f, 0.97f, 1.0f}},
                                             {"Summit Rest Medal",
                                              "Assets/Models/Windpost/sunseal.obj",
                                              {7.8f, 6.3f, 9.4f, 0.0f, 0.0f, 0.0f, 0.8f, 0.8f, 0.8f},
                                              {0.8f, 0.806f, 0.702f, 1.0f}}}}},
                                          {"Finish Celebration",
                                           {20.0819f, 2.6075f, -1.9966f, 12.0f, 9.0f, 0.0f, 1.0f, 1.0f, 1.0f},
                                           {{{"Celebration Podium",
                                              "Assets/Models/Windpost/windway.obj",
                                              {21.0f, 0.6f, 3.8f, 0.0f, 0.0f, 0.0f, 3.6f, 0.9f, 2.5f},
                                              {0.64f, 0.867f, 0.97f, 1.0f}},
                                             {"Celebration Standard",
                                              "Assets/Models/Windpost/sun_arch.obj",
                                              {21.0f, 2.108f, 3.8f, 0.0f, 0.0f, 0.0f, 0.282f, 2.115f, 1.4f},
                                              {0.8f, 0.815f, 0.805f, 1.0f}}}}}}}};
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
        info.name = "PlatformerKit";
        info.version = "0.2.0";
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
        ResetAuthoredDefaults();

        if (context)
        {
            m_scene = context->GetTemplateSceneService();
            if (!m_scene || !LoadScene())
            {
                OnUnload();
                return false;
            }
        }

        RestartLevel();
        if (context && context->GetGraphics() != nullptr)
        {
            m_hudEntity =
                m_scene->CreateHudSprite(m_session, "Platformer Status HUD", "Assets/platformer_runtime_sheet.png",
                                         Spark::MakeTemplateSheetCell(1, 2), {1.0f, 1.0f, 1.0f, 1.0f});
            if (!context->IsHeadless() && m_bootEntities.front() != Spark::InvalidTemplateEntity)
            {
                m_cloudrail.Bind(*m_scene, m_session, m_playerEntity, m_cameraEntity, m_hudEntity);
                if (m_cloudrail.Active())
                {
                    constexpr std::array<std::string_view, 2> names{"Windpost West Balloon", "Windpost East Balloon"};
                    for (std::size_t i = 0; i < names.size(); ++i)
                    {
                        auto& balloon = m_balloons[i];
                        const auto id = m_scene->FindEntity(m_session, names[i]);
                        if (id != Spark::InvalidTemplateEntity && ReadVisual(id, balloon.anchor))
                        {
                            balloon.id = id;
                        }
                    }
                    const Spark::NativeGraphics graphics(*context->GetGraphics());
                    if (graphics.GetWindowWidth() && graphics.GetWindowHeight())
                    {
                        m_viewAspect = static_cast<float>(graphics.GetWindowWidth()) /
                                       static_cast<float>(graphics.GetWindowHeight());
                    }
                }
            }
        }
        SyncRuntimeState();
        if (m_scene && (context->GetGraphics() || context->GetAudio()))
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
                const auto load = [&](std::string_view cue)
                {
                    const auto path = root / cue;
                    if (!std::filesystem::is_regular_file(path, ec))
                    {
                        return false;
                    }
                    const auto file = path.generic_u8string();
                    return m_scene->LoadSoundCue(cue, {reinterpret_cast<const char*>(file.data()), file.size()});
                };
                m_cueLoaded = load(stage.cue);
                m_jumpLoaded = load(kJumpCue);
                m_landLoaded = load(kLandCue);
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
        if (m_scene && m_jumpLoaded)
        {
            m_scene->UnloadSoundCue(kJumpCue);
        }
        if (m_scene && m_landLoaded)
        {
            m_scene->UnloadSoundCue(kLandCue);
        }
        m_jumpLoaded = false;
        m_landLoaded = false;
        m_cueLoaded = false;
        m_showcaseProps = kNoShowcaseProps;
        m_showcaseView = 0;
        m_viewSeconds = 0.0f;
        m_badge = Spark::InvalidTemplateEntity;
        m_cloudrail = {};
        m_balloons = {};
        CloseScene();
        m_bindings = {};
        m_scene = nullptr;
        m_sprintInput = false;
        m_controlsLegendHeld = false;
        m_context = nullptr;
        ResetAuthoredDefaults();
        RestartLevel();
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

        UpdateRuntimeInput();
        if (m_state.finished || m_state.lives == 0)
        {
            m_state.sprinting = false;
        }
        if (!m_state.finished && m_state.lives > 0)
        {
            m_fixedAccumulator += std::min(deltaTime, kMaxFrameTime);
            while (m_fixedAccumulator >= kFixedStep && !m_state.finished && m_state.lives > 0)
            {
                m_fixedAccumulator -= kFixedStep;
                SimulateStep(kFixedStep);
            }
        }
        SyncRuntimeState();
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
            if (touring)
            {
                SetCourseHidden(true);
            }
            m_scene->RenderSession(m_session, m_cameraEntity);
            if (touring)
            {
                m_scene->SetTransform(m_session, m_cameraEntity, saved);
                SetCourseHidden(false);
            }
        }
    }

    void OnResize(int width, int height) override
    {
        if (width <= 0 || height <= 0)
        {
            return;
        }

        m_viewAspect = static_cast<float>(width) / static_cast<float>(height);
        if (m_scene)
        {
            m_scene->ResizeViewport(m_session, width, height);
            if (m_cloudrail.Active())
            {
                SyncRuntimeState();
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
        RenderOverlay();
#endif
    }

    void SetMoveInput(float input) { m_moveInput = std::isfinite(input) ? std::clamp(input, -1.0f, 1.0f) : 0.0f; }
    void SetSprintInput(bool sprinting) { m_sprintInput = sprinting; }

    [[nodiscard]] uint32_t GetJumpsRemaining() const
    {
        return m_state.finished || m_state.lives == 0 ? 0u : 2u - m_state.jumpsUsed;
    }

    [[nodiscard]] std::size_t GetCoinsRemaining() const { return m_collected.size() - m_state.coins; }

    bool Jump()
    {
        if (GetJumpsRemaining() == 0)
        {
            return false;
        }
        m_jumpBuffer = 0.0f;
        ++m_state.jumpsUsed;
        m_state.grounded = false;
        m_coyoteRemaining = 0.0f;
        m_state.velocityY = kJumpVelocity;
        if (m_scene && m_jumpLoaded && !GetShowcaseView() && m_scene->IsSessionActive(m_session))
        {
            m_scene->PlaySoundEffect(kJumpCue, 0.55f, m_state.jumpsUsed == 2 ? 1.19f : 1.0f);
        }
        return true;
    }

    /// A fresh key press may carry across a nearby landing. Scripted Jump() is still immediate.
    void RequestJump()
    {
        if (!Jump() && !m_state.grounded && !m_state.finished && m_state.lives > 0)
        {
            m_jumpBuffer = kJumpBufferSeconds;
        }
    }

    bool CollectCoin(std::size_t index)
    {
        if (index >= m_collected.size() || m_collected[index])
        {
            return false;
        }
        m_collected[index] = true;
        ++m_state.coins;
        return true;
    }

    void ActivateCheckpoint(float x = 12.0f, float y = 4.0f)
    {
        if (!std::isfinite(x) || !std::isfinite(y))
        {
            return;
        }
        m_state.checkpointX = x;
        m_state.checkpointY = y;
        m_state.checkpointActive = true;
    }

    void HitHazard()
    {
        if (m_state.lives == 0 || m_state.finished)
        {
            return;
        }
        m_jumpBuffer = 0.0f;
        --m_state.lives;
        ++m_state.deaths;
        if (m_state.lives > 0)
        {
            Respawn();
        }
    }

    bool ReachFinish()
    {
        if (GetCoinsRemaining() != 0 || m_state.lives == 0)
        {
            return false;
        }
        m_jumpBuffer = 0.0f;
        m_state.finished = true;
        m_state.velocityX = 0.0f;
        m_state.velocityY = 0.0f;
        m_state.sprinting = false;
        m_sprintInput = false;
        m_moveInput = 0.0f;
        return true;
    }

    void RestartLevel()
    {
        m_jumpBuffer = 0.0f;
        m_state = {};
        m_state.x = m_playerSpawn.x;
        m_state.y = m_playerSpawn.y;
        m_followY = m_state.y;
        m_sprintPullback = 0.0f;
        m_state.grounded = IsStandingOnSurface();
        m_coyoteRemaining = m_state.grounded ? kCoyoteSeconds : 0.0f;
        m_collected.fill(false);
        m_cloudrail.Restart();
        m_moveInput = 0.0f;
        m_sprintInput = false;
        m_fixedAccumulator = 0.0f;
    }

    [[nodiscard]] const PlatformerKitState& GetState() const { return m_state; }
    [[nodiscard]] float GetCoyoteRemaining() const { return m_coyoteRemaining; }
    [[nodiscard]] bool IsControlsLegendVisible() const { return m_controlsLegendVisible; }
    void SetControlsLegendVisible(bool visible) { m_controlsLegendVisible = visible; }
    void ToggleControlsLegend() { m_controlsLegendVisible = !m_controlsLegendVisible; }

    [[nodiscard]] std::string FormatHudSummary() const
    {
        if (const auto* view = GetShowcaseView())
        {
            return std::string(view->name) + " | " + std::string(GetShowcase().sky) + " | F2";
        }
        const char* jumpState = m_state.grounded ? "Grounded" : (m_coyoteRemaining > 0.0f ? "Coyote" : "Airborne");
        const char* goalState =
            m_state.finished ? "Finished" : (GetCoinsRemaining() == 0 ? "Unlocked" : "Collect Coins");
        char buf[224];
        std::snprintf(buf, sizeof(buf),
                      "PlatformerKit | Coins: %u/%zu | Lives: %u | Checkpoint: %s | Jump: %s (%u/2) | Goal: %s",
                      m_state.coins, m_collected.size(), m_state.lives, m_state.checkpointActive ? "Active" : "None",
                      jumpState, m_state.jumpsUsed, goalState);
        return buf;
    }
    [[nodiscard]] bool IsCoinCollected(std::size_t index) const
    {
        return index < m_collected.size() && m_collected[index];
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

    struct Surface
    {
        float centerX = 0.0f;
        float halfWidth = 0.0f;
        float standY = 0.0f;
    };

    struct Trigger
    {
        Spark::Vec3 center{};
        Spark::Vec3 halfExtents{};
    };

    static constexpr std::string_view kJumpCue = "Assets/Audio/Showcase/jump.wav";
    static constexpr std::string_view kLandCue = "Assets/Audio/Showcase/land.wav";
    static constexpr float kFixedStep = 1.0f / 120.0f;
    static constexpr float kMaxFrameTime = 0.25f;
    static constexpr float kMoveSpeed = 8.0f;
    static constexpr float kSprintSpeed = 11.5f;
    static constexpr float kGravity = 24.0f;
    static constexpr float kJumpVelocity = 10.0f;
    static constexpr float kCoyoteSeconds = 0.12f;
    static constexpr float kJumpBufferSeconds = 0.1f;

    void ResetRuntimeHandles()
    {
        constexpr Spark::TemplateEntityId invalid = Spark::InvalidTemplateEntity;
        m_groundEntity = invalid;
        m_cameraEntity = invalid;
        m_playerEntity = invalid;
        m_bootEntities.fill(invalid);
        m_platformEntities.fill(invalid);
        m_coinEntities.fill(invalid);
        m_hazardEntity = invalid;
        m_checkpointEntity = invalid;
        m_finishEntity = invalid;
        m_hudEntity = invalid;
    }

    void ResetAuthoredDefaults()
    {
        m_viewAspect = 16.0f / 9.0f;
        m_playerSpawn = {};
        m_playerDepth = 0.0f;
        m_playerHalfWidth = 0.4f;
        m_playerHalfHeight = 0.8f;
        m_cameraOffset = {0.0f, 5.0f, -12.0f};
        m_surfaces = {Surface{0.0f, 1000.0f, 0.0f}, Surface{}, Surface{}};
        m_coinTriggers = {};
        m_hazardTrigger = {};
        m_checkpointTrigger = {};
        m_finishTrigger = {};
        m_checkpointRespawnY = 0.0f;
        m_killPlaneY = -12.0f;
    }

    bool LoadScene()
    {
        // A loadable startup scene can still lack this game's required entities.
        for (const char* path : {"Startup.sparkscene", "Scenes/Level01.sparkscene"})
        {
            m_session = m_scene->OpenSession("PlatformerKit");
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

    static Trigger MakeTrigger(const Spark::TemplateTransform& t)
    {
        return {{t.posX, t.posY, t.posZ},
                {std::abs(t.scaleX) * 0.5f, std::abs(t.scaleY) * 0.5f, std::abs(t.scaleZ) * 0.5f}};
    }

    bool CaptureScene()
    {
        m_cameraEntity = m_scene->FindEntity(m_session, "Main Camera");
        m_playerEntity = m_scene->FindEntity(m_session, "Player");
        m_groundEntity = m_scene->FindEntity(m_session, "Ground");
        m_platformEntities = {m_scene->FindEntity(m_session, "Platform A"),
                              m_scene->FindEntity(m_session, "Platform B")};
        m_coinEntities = {m_scene->FindEntity(m_session, "Coin 1"), m_scene->FindEntity(m_session, "Coin 2"),
                          m_scene->FindEntity(m_session, "Coin 3")};
        m_hazardEntity = m_scene->FindEntity(m_session, "Hazard");
        m_checkpointEntity = m_scene->FindEntity(m_session, "Checkpoint");
        m_finishEntity = m_scene->FindEntity(m_session, "Finish");
        return ReadGameplayLayout();
    }

    void ApplySceneEdits()
    {
        if (!ReadGameplayLayout())
        {
            return;
        }
        if (m_bindings.Moved(m_playerEntity))
        {
            m_state.x = m_playerSpawn.x;
            m_state.y = m_playerSpawn.y;
            m_followY = m_state.y;
            m_state.velocityX = m_state.velocityY = 0.0f;
        }
        m_state.grounded = IsStandingOnSurface();
        if (m_state.checkpointActive)
        {
            ActivateCheckpoint(m_checkpointTrigger.center.x, m_checkpointRespawnY);
        }
        for (auto& balloon : m_balloons)
        {
            if (balloon.id != Spark::InvalidTemplateEntity)
            {
                m_bindings.Read(balloon.id, balloon.anchor);
            }
        }
    }

    bool ReadGameplayLayout()
    {
        Spark::TemplateTransform camera{}, player{}, ground{}, hazard{}, checkpoint{}, finish{};
        if (!m_scene->HasCamera(m_session, m_cameraEntity) ||
            !m_bindings.Read(m_cameraEntity, camera) || !IsValidPose(camera) ||
            !ReadVisual(m_playerEntity, player) || !ReadVisual(m_groundEntity, ground) ||
            !ReadVisual(m_hazardEntity, hazard) || !ReadVisual(m_checkpointEntity, checkpoint) ||
            !ReadVisual(m_finishEntity, finish))
        {
            return false;
        }

        // Legacy saves and custom levels may have a one-piece runner.
        const auto left = m_scene->FindEntity(m_session, "Windpost Left Boot");
        const auto right = m_scene->FindEntity(m_session, "Windpost Right Boot");
        Spark::TemplateTransform boot{};
        if (left != Spark::InvalidTemplateEntity && right != Spark::InvalidTemplateEntity && ReadVisual(left, boot) &&
            ReadVisual(right, boot))
        {
            m_bootEntities = {left, right};
        }

        m_playerSpawn = {player.posX, player.posY, player.posZ};
        m_playerDepth = player.posZ;
        m_playerHalfWidth = std::abs(player.scaleX) * 0.5f;
        m_playerHalfHeight = std::abs(player.scaleY) * 0.5f;
        m_cameraOffset = {camera.posX - player.posX, camera.posY - player.posY, camera.posZ - player.posZ};
        // Derive standing height from the supporting top face even when the player spawns in midair.
        const auto surface = [this](const Spark::TemplateTransform& t)
        { return Surface{t.posX, std::abs(t.scaleX) * 0.5f, t.posY + std::abs(t.scaleY) * 0.5f + m_playerHalfHeight}; };
        m_surfaces[0] = surface(ground);
        m_killPlaneY = ground.posY - 12.0f;
        for (std::size_t index = 0; index < m_platformEntities.size(); ++index)
        {
            Spark::TemplateTransform platform{};
            if (!ReadVisual(m_platformEntities[index], platform))
            {
                return false;
            }
            m_surfaces[index + 1] = surface(platform);
        }
        for (std::size_t index = 0; index < m_coinEntities.size(); ++index)
        {
            Spark::TemplateTransform coin{};
            if (!ReadVisual(m_coinEntities[index], coin))
            {
                return false;
            }
            m_coinTriggers[index] = MakeTrigger(coin);
        }
        m_hazardTrigger = MakeTrigger(hazard);
        m_checkpointTrigger = MakeTrigger(checkpoint);
        m_finishTrigger = MakeTrigger(finish);
        m_checkpointRespawnY = HighestSupportAt(m_checkpointTrigger.center.x, m_checkpointTrigger.center.y);

        const auto light = m_scene->FindEntity(m_session, "Directional Light");
        if (!m_scene->HasTransform(m_session, light) || !m_scene->HasLight(m_session, light))
        {
            if (auto* logger = m_context->GetLogger())
            {
                logger->Warn("PlatformerKit scene has no usable 'Directional Light'");
            }
        }
        return true;
    }

    [[nodiscard]] float HighestSupportAt(float x, float ceilingY) const
    {
        float highest = m_surfaces[0].standY;
        for (const Surface& surface : m_surfaces)
        {
            if (surface.halfWidth > 0.0f && std::abs(x - surface.centerX) <= surface.halfWidth + m_playerHalfWidth &&
                surface.standY <= ceilingY + m_playerHalfHeight && surface.standY > highest)
            {
                highest = surface.standY;
            }
        }
        return highest;
    }

    [[nodiscard]] bool IsStandingOnSurface() const
    {
        for (const Surface& surface : m_surfaces)
        {
            if (surface.halfWidth > 0.0f &&
                std::abs(m_state.x - surface.centerX) <= surface.halfWidth + m_playerHalfWidth &&
                std::abs(m_state.y - surface.standY) <= 0.02f)
            {
                return true;
            }
        }
        return false;
    }

    [[nodiscard]] bool Overlaps(const Trigger& trigger) const
    {
        return std::abs(m_state.x - trigger.center.x) <= trigger.halfExtents.x + m_playerHalfWidth &&
               std::abs(m_state.y - trigger.center.y) <= trigger.halfExtents.y + m_playerHalfHeight;
    }

    void SimulateStep(float deltaTime)
    {
        m_state.elapsedSeconds += deltaTime;
        m_state.sprinting = m_sprintInput && std::abs(m_moveInput) > 0.0f;
        m_state.velocityX = m_moveInput * (m_state.sprinting ? kSprintSpeed : kMoveSpeed);
        if (m_state.grounded && !IsStandingOnSurface())
        {
            m_state.grounded = false;
        }
        if (m_state.grounded)
        {
            m_coyoteRemaining = kCoyoteSeconds;
        }
        else
        {
            const bool hadGrace = m_coyoteRemaining > 0.0f;
            m_coyoteRemaining = std::max(0.0f, m_coyoteRemaining - deltaTime);
            // A walk-off spends the ground jump only when grace expires. A level that
            // spawns in midair has never left a ledge and keeps its authored jump budget.
            if (hadGrace && m_coyoteRemaining <= 0.0f && m_state.jumpsUsed == 0)
            {
                m_state.jumpsUsed = 1;
            }
        }

        const float previousY = m_state.y;
        if (!m_state.grounded)
        {
            m_state.velocityY -= kGravity * deltaTime;
        }
        m_state.x += m_state.velocityX * deltaTime;
        m_state.y += m_state.velocityY * deltaTime;

        if (m_state.velocityY <= 0.0f)
        {
            float landingY = -std::numeric_limits<float>::infinity();
            for (const Surface& surface : m_surfaces)
            {
                const bool horizontal = surface.halfWidth > 0.0f &&
                                        std::abs(m_state.x - surface.centerX) <= surface.halfWidth + m_playerHalfWidth;
                if (horizontal && previousY >= surface.standY - 0.001f && m_state.y <= surface.standY &&
                    surface.standY > landingY)
                {
                    landingY = surface.standY;
                }
            }
            if (std::isfinite(landingY))
            {
                // Ignore the tiny spawn drop and repeated contacts on the same ledge.
                const bool landed = !m_state.grounded && (m_state.jumpsUsed > 0 || m_state.velocityY < -3.0f);
                if (landed && m_scene && m_landLoaded && m_scene->IsSessionActive(m_session))
                {
                    const float impact = std::clamp(-m_state.velocityY / kJumpVelocity, 0.0f, 1.0f);
                    m_scene->PlaySoundEffect(kLandCue, 0.20f + 0.46f * impact, 1.13f - 0.22f * impact);
                }
                m_state.y = landingY;
                m_state.velocityY = 0.0f;
                m_state.grounded = true;
                m_state.jumpsUsed = 0;
                m_coyoteRemaining = kCoyoteSeconds;
            }
        }

        // No authored trigger volumes exist in the standalone rules simulation.
        if (m_scene)
        {
            ProcessTriggers();
        }
        if (m_state.y < m_killPlaneY)
        {
            HitHazard();
        }
        // Resolve contact first. Death, respawn and finishing cancel the pending input.
        if (m_jumpBuffer > 0.0f && m_state.grounded)
        {
            Jump();
        }
        m_jumpBuffer = std::max(0.0f, m_jumpBuffer - deltaTime);

        // Integrate the tracking rig at the physics rate. Extra draws and resizes never advance it.
        if (m_cloudrail.Active())
        {
            const float follow = std::lerp(m_followY, m_state.y, 1.0f - std::exp(-10.0f * deltaTime));
            m_followY = std::clamp(follow, m_state.y - 0.8f, m_state.y + 0.55f);
            m_sprintPullback =
                std::lerp(m_sprintPullback, m_state.sprinting ? 1.0f : 0.0f, 1.0f - std::exp(-5.0f * deltaTime));
        }
    }

    void ProcessTriggers()
    {
        for (std::size_t index = 0; index < m_coinTriggers.size(); ++index)
        {
            if (!m_collected[index] && Overlaps(m_coinTriggers[index]))
            {
                CollectCoin(index);
            }
        }
        if (!m_state.checkpointActive && Overlaps(m_checkpointTrigger))
        {
            ActivateCheckpoint(m_checkpointTrigger.center.x, m_checkpointRespawnY);
        }
        if (Overlaps(m_hazardTrigger))
        {
            HitHazard();
            return;
        }
        if (Overlaps(m_finishTrigger))
        {
            ReachFinish();
        }
    }

    void UpdateRuntimeInput()
    {
        if (!m_context || !m_context->GetInput())
        {
            return;
        }

        float horizontal = 0.0f;
        if (m_scene->IsKeyDown('D'))
        {
            horizontal += 1.0f;
        }
        if (m_scene->IsKeyDown('A'))
        {
            horizontal -= 1.0f;
        }
        SetMoveInput(horizontal);
        SetSprintInput(m_scene->IsKeyDown(Spark::TemplateKey::Shift));

        if (m_scene->WasKeyPressed(Spark::TemplateKey::Space))
        {
            RequestJump();
        }
        if (m_scene->WasKeyPressed('R'))
        {
            RestartLevel();
        }

        const bool legendDown = m_scene->IsKeyDown(Spark::TemplateKey::F1);
        if (legendDown && !m_controlsLegendHeld)
        {
            ToggleControlsLegend();
        }
        m_controlsLegendHeld = legendDown;
    }

    // Predict vertical contact at the current X only. Include the same edge
    // allowance as SimulateStep, but keep the guide over the visible ledge.
    Windpost::Support LandingBelow() const
    {
        Windpost::Support result{};
        for (const auto& floor : m_surfaces)
        {
            const float top = floor.standY - m_playerHalfHeight;
            if (floor.halfWidth <= 0.f || floor.standY > m_state.y + .001f || (result.valid && result.y >= top) ||
                std::abs(floor.centerX - m_state.x) > floor.halfWidth + m_playerHalfWidth)
            {
                continue;
            }
            const float inset = std::max(0.f, floor.halfWidth - .39f);
            result = {std::clamp(m_state.x, floor.centerX - inset, floor.centerX + inset), top, true, false};
        }
        const auto& trap = m_hazardTrigger;
        const float spikeTip = trap.center.y + trap.halfExtents.y;
        if (result.valid && spikeTip >= result.y &&
            trap.center.y - trap.halfExtents.y <= m_state.y + m_playerHalfHeight &&
            std::abs(trap.center.x - m_state.x) <= trap.halfExtents.x + m_playerHalfWidth)
        {
            result.y = spikeTip;
            result.danger = true;
        }
        return result;
    }

    void SetCourseHidden(bool touring)
    {
        if (m_hudEntity != Spark::InvalidTemplateEntity)
        {
            m_scene->SetEntityVisible(m_session, m_hudEntity, !touring);
        }
        if (m_cloudrail.Active())
        {
            m_cloudrail.SetTour(touring);
            for (const auto boot : m_bootEntities)
            {
                m_scene->SetEntityVisible(m_session, boot, !touring && m_state.lives > 0);
            }
        }
    }

    void AnimateBalloons()
    {
        // Common prevailing wind, with a delayed response at the far end of the route.
        for (std::size_t i = 0; i < m_balloons.size(); ++i)
        {
            const auto& balloon = m_balloons[i];
            if (balloon.id == Spark::InvalidTemplateEntity)
            {
                continue;
            }
            auto pose = balloon.anchor;
            if (m_cloudrail.Active())
            {
                const float time = m_state.elapsedSeconds - 2.4f * static_cast<float>(i);
                pose.posX += 1.15f * std::sin(time * 0.63f);
                pose.posY += 0.43f * std::sin(time * 1.31f);
                pose.rotZ += 4.5f * std::cos(time * 0.63f);
            }
            m_bindings.Write(balloon.id, pose);
        }
    }

    void AnimateBoots()
    {
        if (m_bootEntities.front() == Spark::InvalidTemplateEntity)
        {
            return;
        }
        // Hip pivots are in metres relative to the original 0.8 x 1.6 x 0.8 runner.
        const float unitX = m_playerHalfWidth / 0.4f;
        const float unitY = m_playerHalfHeight / 0.8f;
        const float phase = m_state.elapsedSeconds * (m_state.sprinting ? 19.0f : 14.0f);
        const float stride = m_state.grounded ? 26.0f * std::sin(phase) * (m_state.velocityX / kSprintSpeed) : 29.0f;
        float side = -1.0f;
        for (const auto id : m_bootEntities)
        {
            Spark::TemplateTransform boot{};
            if (m_scene->GetTransform(m_session, id, boot))
            {
                boot.posX = m_state.x + side * 0.101f * unitX;
                boot.posY = m_state.y - 0.345f * unitY;
                boot.posZ = m_playerDepth + side * 0.118f * unitX;
                boot.rotZ = side * stride;
                if (m_cloudrail.Active())
                {
                    boot.rotY = m_cloudrail.FacesWest() ? 180.f : 0.f;
                }
                boot.scaleX = boot.scaleZ = unitX;
                boot.scaleY = unitY;
                m_bindings.Write(id, boot);
                m_scene->SetEntityVisible(m_session, id, m_state.lives > 0);
            }
            side = 1.0f;
        }
    }

    void SyncRuntimeState()
    {
        if (!m_scene)
        {
            return;
        }

        Spark::TemplateTransform t{};
        if (m_scene->GetTransform(m_session, m_playerEntity, t))
        {
            t.posX = m_state.x;
            t.posY = m_state.y;
            t.posZ = m_playerDepth;
            m_bindings.Write(m_playerEntity, t);
        }
        for (std::size_t index = 0; index < m_coinEntities.size(); ++index)
        {
            const auto coin = m_coinEntities[index];
            if (m_scene->GetTransform(m_session, coin, t))
            {
                // Keep a readable face on every medal, including the one underneath Platform A.
                const float phase = static_cast<float>(index);
                t.rotY = m_cloudrail.Active() ? 28.f * std::sin(m_state.elapsedSeconds * 3.f + phase * 1.7f)
                                              : std::fmod(m_state.elapsedSeconds * 120.0f + phase * 70.0f, 360.0f);
                m_bindings.Write(coin, t);
            }
            m_scene->SetEntityVisible(m_session, coin, !m_collected[index]);
        }

        if (m_scene->GetTransform(m_session, m_checkpointEntity, t))
        {
            t.rotY = std::fmod(m_state.elapsedSeconds * 45.0f, 360.0f);
            m_bindings.Write(m_checkpointEntity, t);
        }
        m_scene->SetEntityEmissive(m_session, m_checkpointEntity, m_state.checkpointActive ? 0.35f : 0.08f);
        m_scene->SetEntityEmissive(m_session, m_finishEntity, GetCoinsRemaining() == 0 ? 0.4f : 0.04f);

        if (m_scene->GetTransform(m_session, m_cameraEntity, t))
        {
            float lead = m_cameraOffset.x;
            if (m_bootEntities.front() != Spark::InvalidTemplateEntity && lead > 0.0f)
            {
                // Frame the exit on approach and keep the runner on narrow viewports.
                const float toExit = std::max(0.0f, m_finishTrigger.center.x - m_state.x);
                lead = std::min({lead, 0.65f * toExit, 3.15f * m_viewAspect});
            }
            t.posX = m_state.x + lead;
            t.posY = m_state.y + m_cameraOffset.y;
            t.posZ = m_playerDepth + m_cameraOffset.z;
            if (m_cloudrail.Active())
            {
                // Start close on Pip, then reveal the viaduct. Ease out to the authored lens position.
                const float remaining = std::max(0.0f, 1.0f - m_state.elapsedSeconds / 1.65f);
                const float close = remaining * remaining * remaining;
                t.posX -= 0.48f * lead * close;
                t.posY = m_followY + m_cameraOffset.y - 0.82f * close;
                t.posZ += 2.65f * close - 0.95f * m_sprintPullback;
            }
            m_bindings.Write(m_cameraEntity, t);
        }

        const bool equipped = m_cloudrail.Active();
        m_cloudrail.Update({{m_state.x, m_state.y, m_playerDepth},
                            m_checkpointTrigger.center,
                            m_finishTrigger.center,
                            m_state.elapsedSeconds,
                            m_state.velocityX,
                            m_state.velocityY,
                            m_viewAspect,
                            m_collected,
                            m_state.jumpsUsed,
                            m_state.lives,
                            m_state.deaths,
                            m_state.grounded,
                            m_state.sprinting,
                            m_state.checkpointActive,
                            m_state.finished,
                            LandingBelow()});
        if (equipped)
        {
            // Also restore the authored poses if the rig retired during Update.
            AnimateBalloons();
        }
        if (equipped && !m_cloudrail.Active())
        {
            for (auto boot : m_bootEntities)
            {
                if (m_scene->GetTransform(m_session, boot, t))
                {
                    t.rotY = 0;
                    m_bindings.Write(boot, t);
                }
            }
        }
        m_scene->SetEntityVisible(m_session, m_playerEntity, !m_cloudrail.Active() && m_state.lives > 0);
        AnimateBoots();
        if (m_hudEntity != Spark::InvalidTemplateEntity)
        {
            if (m_state.finished)
            {
                m_scene->SetSpriteUvRect(m_session, m_hudEntity, Spark::MakeTemplateSheetCell(0, 2));
                m_scene->SetSpriteColor(m_session, m_hudEntity, {0.35f, 1.0f, 0.55f, 0.95f});
            }
            else if (m_state.lives == 0)
            {
                m_scene->SetSpriteUvRect(m_session, m_hudEntity, Spark::MakeTemplateSheetCell(2, 2));
                m_scene->SetSpriteColor(m_session, m_hudEntity, {1.0f, 0.35f, 0.3f, 0.95f});
            }
            else if (GetCoinsRemaining() == 0)
            {
                m_scene->SetSpriteUvRect(m_session, m_hudEntity, Spark::MakeTemplateSheetCell(0, 2));
                m_scene->SetSpriteColor(m_session, m_hudEntity, {0.35f, 0.9f, 1.0f, 0.95f});
            }
            else if (m_state.checkpointActive)
            {
                m_scene->SetSpriteUvRect(m_session, m_hudEntity, Spark::MakeTemplateSheetCell(2, 1));
                m_scene->SetSpriteColor(m_session, m_hudEntity, {0.4f, 0.9f, 1.0f, 0.95f});
            }
            else if (m_state.lives < 3)
            {
                m_scene->SetSpriteUvRect(m_session, m_hudEntity, Spark::MakeTemplateSheetCell(1, 2));
                m_scene->SetSpriteColor(m_session, m_hudEntity, {1.0f, 0.65f, 0.25f, 0.95f});
            }
            else
            {
                m_scene->SetSpriteUvRect(m_session, m_hudEntity, Spark::MakeTemplateSheetCell(0, 1));
                m_scene->SetSpriteColor(m_session, m_hudEntity, {1.0f, 0.85f, 0.25f, 0.95f});
            }
            if (!m_cloudrail.Active())
            {
                m_scene->PlaceHudSprite(m_session, m_cameraEntity, m_hudEntity, -0.12f, 0.08f, 0.32f, 0.055f, 0.055f);
            }
        }
    }

    void Respawn()
    {
        m_state.x = m_state.checkpointActive ? m_state.checkpointX : m_playerSpawn.x;
        m_state.y = m_state.checkpointActive ? m_state.checkpointY : m_playerSpawn.y;
        m_followY = m_state.y;
        m_sprintPullback = 0.0f;
        m_state.velocityX = 0.0f;
        m_state.velocityY = 0.0f;
        m_state.grounded = std::abs(m_state.y - HighestSupportAt(m_state.x, m_state.y)) <= 0.02f;
        m_state.jumpsUsed = 0;
        m_coyoteRemaining = m_state.grounded ? kCoyoteSeconds : 0.0f;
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
        const float cardW = p.Px(270.0f);
        const float cardH = p.Px(118.0f);
        const ImVec2 cardMin(vp->Pos.x + margin, vp->Pos.y + margin);
        const ImVec2 cardMax(cardMin.x + cardW, cardMin.y + cardH);
        const ImU32 statusCol = m_state.finished ? p.success : (m_state.lives == 0 ? p.error : p.accent);
        Spark::Templates::Hud::DrawCard(dl, p, cardMin, cardMax, statusCol);

        dl->AddText(HudFontBold(), p.Px(14.0f), ImVec2(cardMin.x + p.Px(12.0f), cardMin.y + p.Px(10.0f)), statusCol,
                    "PLATFORMER KIT");

        char line1[96];
        std::snprintf(line1, sizeof(line1), "Coins: %u / %zu   Lives: %u", m_state.coins, m_collected.size(),
                      m_state.lives);
        dl->AddText(HudFontBold(), p.Px(13.0f), ImVec2(cardMin.x + p.Px(12.0f), cardMin.y + p.Px(34.0f)), p.text,
                    line1);

        char line2[96];
        const char* jumpLabel = m_state.grounded ? "GROUNDED" : (m_coyoteRemaining > 0.0f ? "COYOTE" : "AIR");
        std::snprintf(line2, sizeof(line2), "Jump: %s (%u/2)  %s", jumpLabel, m_state.jumpsUsed,
                      m_state.sprinting ? "[SPRINT]" : "");
        dl->AddText(HudFont(), p.Px(12.0f), ImVec2(cardMin.x + p.Px(12.0f), cardMin.y + p.Px(56.0f)), p.muted, line2);

        char line3[96];
        std::snprintf(line3, sizeof(line3), "Checkpoint: %s", m_state.checkpointActive ? "ACTIVE" : "NONE");
        dl->AddText(HudFont(), p.Px(12.0f), ImVec2(cardMin.x + p.Px(12.0f), cardMin.y + p.Px(74.0f)),
                    m_state.checkpointActive ? p.info : p.muted, line3);

        const char* goalText =
            m_state.finished ? "GOAL REACHED! [R: RESTART]"
                             : (m_state.lives == 0 ? "OUT OF LIVES  [R: RESTART]"
                                                   : (GetCoinsRemaining() == 0 ? "GOAL UNLOCKED â€” REACH FINISH"
                                                                               : "GOAL LOCKED â€” COLLECT ALL COINS"));
        dl->AddText(HudFontBold(), p.Px(12.0f), ImVec2(cardMin.x + p.Px(12.0f), cardMin.y + p.Px(94.0f)), statusCol,
                    goalText);

        Spark::Templates::Hud::DrawControlsLegend(dl, p, vp, "PLATFORMER CONTROLS [F1]",
                                                  {{"A / D", "Move Left / Right"},
                                                   {"Shift", "Sprint"},
                                                   {"Space", "Jump / Double Jump"},
                                                   {"R", "Restart Level"},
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
    bool m_jumpLoaded = false;
    bool m_landLoaded = false;
    Spark::TemplateEntityId m_badge = Spark::InvalidTemplateEntity;
    Spark::ITemplateSceneService* m_scene = nullptr;
    Spark::TemplateSceneBindings m_bindings;
    Spark::TemplateSceneSessionId m_session = Spark::InvalidTemplateSceneSession;
    PlatformerKitState m_state;
    std::array<bool, 3> m_collected{};
    std::array<Surface, 3> m_surfaces{};
    std::array<Trigger, 3> m_coinTriggers{};
    Trigger m_hazardTrigger{};
    Trigger m_checkpointTrigger{};
    Trigger m_finishTrigger{};
    Spark::Vec3 m_playerSpawn{};
    Spark::Vec3 m_cameraOffset{};
    float m_playerDepth = 0.0f;
    float m_playerHalfWidth = 0.4f;
    float m_playerHalfHeight = 0.8f;
    float m_checkpointRespawnY = 0.0f;
    float m_killPlaneY = -12.0f;
    float m_moveInput = 0.0f;
    float m_fixedAccumulator = 0.0f;
    float m_coyoteRemaining = kCoyoteSeconds;
    float m_jumpBuffer = 0.0f;
    struct Balloon
    {
        Spark::TemplateEntityId id = Spark::InvalidTemplateEntity;
        Spark::TemplateTransform anchor{};
    };
    std::array<Balloon, 2> m_balloons{};
    Windpost::Cloudrail m_cloudrail;
    float m_viewAspect = 16.0f / 9.0f;
    float m_followY = 0.0f;
    float m_sprintPullback = 0.0f;
    bool m_sprintInput = false;
    bool m_controlsLegendHeld = false;
    bool m_controlsLegendVisible = true;
    Spark::TemplateEntityId m_groundEntity = Spark::InvalidTemplateEntity;
    Spark::TemplateEntityId m_cameraEntity = Spark::InvalidTemplateEntity;
    Spark::TemplateEntityId m_playerEntity = Spark::InvalidTemplateEntity;
    std::array<Spark::TemplateEntityId, 2> m_bootEntities{Spark::InvalidTemplateEntity, Spark::InvalidTemplateEntity};
    std::array<Spark::TemplateEntityId, 2> m_platformEntities{};
    std::array<Spark::TemplateEntityId, 3> m_coinEntities{};
    Spark::TemplateEntityId m_hazardEntity = Spark::InvalidTemplateEntity;
    Spark::TemplateEntityId m_checkpointEntity = Spark::InvalidTemplateEntity;
    Spark::TemplateEntityId m_finishEntity = Spark::InvalidTemplateEntity;
    Spark::TemplateEntityId m_hudEntity = Spark::InvalidTemplateEntity;
};
