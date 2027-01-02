#pragma once

#include "SwitchyardCourt.h"
#include "SwitchyardRelay.h"
#include <Spark/NativeGraphics.h>
#include <Spark/SparkSDK.h>
#include <Spark/TemplateSceneBindings.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <filesystem>
#include <numbers>
#include <optional>
#include <string>
#include <string_view>

struct TopDownStarterState
{
    float playerX = 0.0f;
    float playerZ = 0.0f;
    float playerHealth = 100.0f;
    float enemyX = 6.0f;
    float enemyZ = 4.0f;
    float enemyHealth = 75.0f;
    float cameraX = 0.0f;
    float cameraZ = 0.0f;
    float cameraHeight = 20.0f;
    bool pickupCollected = false;
    bool enemyDefeated = false;
    bool playerDefeated = false;
    bool won = false;
};

class TopDownStarterModule final : public Spark::IModule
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
        static constexpr Showcase stage{"Assets/Materials/tactical_carbon_plate.json",
                                        "Assets/Textures/Badges/top_down_starter_badge.png",
                                        "Assets/Audio/Showcase/top_down_starter.wav",
                                        "Stormfront",
                                        Spark::WeatherPreset::Storm,
                                        14.0f,
                                        {1.0f, 0.957f, 0.843f},
                                        1.25f,
                                        {{{"Supply Cache",
                                           {-5.5939f, 5.6284f, -8.6274f, 48.0f, -18.0f, 0.0f, 1.0f, 1.0f, 1.0f},
                                           {{{"Supply Cache Screen",
                                              "Assets/Models/Switchyard/charger.obj",
                                              {-7.11f, 0.0f, -4.3f, 0.0f, 15.0f, 0.0f, 1.47f, 1.47f, 1.47f},
                                              {1.0f, 1.0f, 1.0f, 1.0f}},
                                             {"Supply Cache Cell",
                                              "Assets/Models/Switchyard/flux.obj",
                                              {-7.11f, 0.879f, -4.3f, 0.0f, 0.0f, 0.0f, 2.63f, 2.63f, 2.63f},
                                              {1.0f, 1.0f, 1.0f, 1.0f}}}}},
                                          {"Sensor Station",
                                           {5.5939f, 5.6284f, -8.8274f, 43.5f, 18.0f, 0.0f, 1.0f, 1.0f, 1.0f},
                                           {{{"Sensor Station Screen",
                                              "Assets/Models/Switchyard/terminal.obj",
                                              {7.13f, 0.0f, -3.42f, 0.0f, 11.0f, 0.0f, 1.35f, 1.35f, 1.35f},
                                              {1.0f, 1.0f, 1.0f, 1.0f}},
                                             {"Sensor Station Drone",
                                              "Assets/Models/Switchyard/razor.obj",
                                              {6.68f, 0.0f, -5.14f, 0.0f, 195.0f, 0.0f, 2.45f, 2.45f, 2.45f},
                                              {1.0f, 1.0f, 1.0f, 1.0f}}}}},
                                          {"Uplink Dais",
                                           {5.814f, 5.9534f, 3.004f, 48.0f, -18.0f, 0.0f, 1.0f, 1.0f, 1.0f},
                                           {{{"Uplink Dais Screen",
                                              "Assets/Models/Switchyard/uplink.obj",
                                              {4.408f, 0.0f, 7.42f, 0.0f, -9.0f, 0.0f, 1.15f, 1.15f, 1.15f},
                                              {1.0f, 1.0f, 1.0f, 1.0f}},
                                             {"Uplink Dais Cell",
                                              "Assets/Models/Switchyard/flux.obj",
                                              {4.408f, 0.427f, 7.42f, 0.0f, 8.0f, 0.0f, 2.48f, 2.48f, 2.48f},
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
        const auto& stage = ActiveShowcase();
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
        if (m_relay.Active())
        {
            SyncRuntimeState();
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
        if (!SelectShowcaseView((m_showcaseView + 1) % (ActiveShowcase().zones.size() + 1)))
        {
            SelectShowcaseView(0);
        }
    }

    [[nodiscard]] const ShowcaseZone* GetShowcaseView() const
    {
        return m_showcaseView ? &ActiveShowcase().zones[m_showcaseView - 1] : nullptr;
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
        info.name = "TopDownStarter";
        info.version = "0.3.0";
        info.sdkVersion = SPARK_SDK_VERSION;
        info.loadOrder = 1000;
        return info;
    }

    bool OnLoad(Spark::IEngineContext* context) override
    {
        OnUnload();
        m_context = context;
        ResetSceneDefaults();
        m_attackHeld = false;
        m_collectHeld = false;
        m_restartHeld = false;
        m_dashHeld = false;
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

        Restart();
        if (context && context->GetGraphics() != nullptr)
        {
            if (m_court.Active() && !context->IsHeadless())
            {
                m_relay.Bind(*m_scene, m_session, m_playerEntity, m_enemyEntity, m_pickupEntity, m_cameraEntity);
                const Spark::NativeGraphics window(*context->GetGraphics());
                ResizeRelay(static_cast<float>(window.GetWindowWidth()), static_cast<float>(window.GetWindowHeight()));
            }
            m_hudEntity = m_scene->CreateHudSprite(m_session, "TopDown Status HUD", "Assets/top_down_runtime_sheet.png",
                                                   Spark::MakeTemplateSheetCell(0, 2), {1.0f, 1.0f, 1.0f, 1.0f});
            m_enemyHudEntity =
                m_scene->CreateHudSprite(m_session, "TopDown Enemy HUD", "Assets/top_down_runtime_sheet.png",
                                         Spark::MakeTemplateSheetCell(1, 0), {1.0f, 1.0f, 1.0f, 1.0f});
            m_pickupHudEntity =
                m_scene->CreateHudSprite(m_session, "TopDown Pickup HUD", "Assets/top_down_runtime_sheet.png",
                                         Spark::MakeTemplateSheetCell(2, 1), {1.0f, 1.0f, 1.0f, 1.0f});
        }
        SyncRuntimeState();
        if (m_scene && (context->GetGraphics() || context->GetAudio()))
        {
            const auto& stage = ActiveShowcase();
            const auto utf8 = m_scene->GetProjectRootUtf8(m_session);
            const std::filesystem::path root(std::u8string(utf8.begin(), utf8.end()));
            std::error_code ec;
            if (!root.empty() && context->GetGraphics() && std::filesystem::is_regular_file(root / stage.badge, ec))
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
                const auto load = [&](std::string_view name, std::string_view asset)
                {
                    const auto path = root / asset;
                    if (!std::filesystem::is_regular_file(path, ec))
                    {
                        return false;
                    }
                    const auto file = path.generic_u8string();
                    return m_scene->LoadSoundCue(name, {reinterpret_cast<const char*>(file.data()), file.size()});
                };
                m_cueLoaded = load(stage.cue, stage.cue);
                if (m_court.Active())
                {
                    m_pulseLoaded = load(kPulse, "Assets/Audio/Showcase/pulse.wav");
                    m_impactLoaded = load(kImpact, "Assets/Audio/Showcase/impact.wav");
                }
            }
        }
        return true;
    }

    void OnUnload() override
    {
        if (m_scene && m_cueLoaded)
        {
            m_scene->UnloadSoundCue(ActiveShowcase().cue);
        }
        if (m_scene && m_pulseLoaded)
        {
            m_scene->UnloadSoundCue(kPulse);
        }
        if (m_scene && m_impactLoaded)
        {
            m_scene->UnloadSoundCue(kImpact);
        }
        m_cueLoaded = false;
        m_pulseLoaded = false;
        m_impactLoaded = false;
        m_showcaseProps = kNoShowcaseProps;
        m_showcaseView = 0;
        m_viewSeconds = 0.0f;
        m_badge = Spark::InvalidTemplateEntity;
        m_relay = {};
        m_viewAspect = 16.f / 9.f;
        CloseScene();
        m_bindings = {};
        m_scene = nullptr;
        m_controlsLegendHeld = false;
        m_context = nullptr;
        ResetSceneDefaults();
        Restart();
        m_attackHeld = false;
        m_collectHeld = false;
        m_restartHeld = false;
        m_dashHeld = false;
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
        if (const auto* view = GetShowcaseView())
        {
            m_viewSeconds += deltaTime;
            if (m_scene && m_court.Active() && m_scene->IsSessionActive(m_session))
            {
                // Keep each pedestal fixed while the featured drone or cell comes to life.
                auto subject = view->props.back().pose;
                const bool drone = m_showcaseView == 2;
                subject.posY += .12f * (1.f - std::cos(3.4f * m_viewSeconds));
                subject.rotY += drone ? 24.f * std::sin(1.7f * m_viewSeconds) : std::fmod(70.f * m_viewSeconds, 360.f);
                m_scene->SetTransform(m_session, m_showcaseProps.back(), subject);
            }
            return;
        }

        m_openingRemaining = std::max(0.f, m_openingRemaining - deltaTime);
        m_relay.Advance(deltaTime);
        m_enemyAttackCooldown = std::max(0.0f, m_enemyAttackCooldown - deltaTime);
        m_dashCooldown = std::max(0.0f, m_dashCooldown - deltaTime);
        m_playerHitFlashRemaining = std::max(0.0f, m_playerHitFlashRemaining - deltaTime);
        m_enemyHitFlashRemaining = std::max(0.0f, m_enemyHitFlashRemaining - deltaTime);
        UpdateRuntimeInput(deltaTime);
        if (!m_state.pickupCollected)
        {
            m_pickupTime += deltaTime;
        }
        if (!m_state.enemyDefeated && !m_state.playerDefeated && !m_state.won)
        {
            const float dx = m_state.playerX - m_state.enemyX;
            const float dz = m_state.playerZ - m_state.enemyZ;
            const float distance = std::sqrt(dx * dx + dz * dz);
            if (m_court.Active())
            {
                const auto start = Hunter();
                const auto next = m_court.Pursue(start, Pilot(), kEnemyMoveSpeed * deltaTime, m_state.pickupCollected);
                const auto moved = next - start;
                m_state.enemyX = next.x;
                m_state.enemyZ = next.z;
                m_enemyYawDegrees =
                    (moved.Length() > .001f ? std::atan2(moved.x, moved.z) : std::atan2(dx, dz)) * kRadiansToDegrees;
            }
            else if (distance > 0.01f)
            {
                const float step = std::min(distance, kEnemyMoveSpeed * deltaTime);
                m_state.enemyX += dx / distance * step;
                m_state.enemyZ += dz / distance * step;
                m_enemyYawDegrees = std::atan2(dx, dz) * kRadiansToDegrees;
            }

            const float remainingDx = m_state.playerX - m_state.enemyX;
            const float remainingDz = m_state.playerZ - m_state.enemyZ;
            if (remainingDx * remainingDx + remainingDz * remainingDz < kEnemyAttackRangeSquared &&
                m_enemyAttackCooldown == 0.0f && m_court.OpenShot(Hunter(), Pilot(), m_state.pickupCollected))
            {
                m_state.playerHealth = std::max(0.0f, m_state.playerHealth - kEnemyDamage);
                m_enemyAttackCooldown = kEnemyAttackInterval;
                m_playerHitFlashRemaining = kHitFlashSeconds;
                if (m_impactLoaded && m_scene && m_scene->IsSessionActive(m_session))
                {
                    m_scene->PlaySoundEffect(kImpact, .68f, .76f);
                }
                if (m_state.playerHealth == 0.0f)
                {
                    m_state.playerDefeated = true;
                }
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
            if (touring && m_court.Active())
            {
                SetActorsVisible(false);
            }
            m_scene->RenderSession(m_session, m_cameraEntity);
            if (touring)
            {
                if (m_court.Active())
                {
                    SetActorsVisible(true);
                }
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
            if (m_relay.Active() && m_scene->IsSessionActive(m_session))
            {
                ResizeRelay(static_cast<float>(width), static_cast<float>(height));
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

    void Move(float xAxis, float zAxis, float deltaTime)
    {
        if (!std::isfinite(xAxis) || !std::isfinite(zAxis) || !std::isfinite(deltaTime) || deltaTime <= 0.0f ||
            m_state.playerHealth <= 0.0f || m_state.playerDefeated || m_state.won)
        {
            return;
        }

        xAxis = std::clamp(xAxis, -1.0f, 1.0f);
        zAxis = std::clamp(zAxis, -1.0f, 1.0f);
        NormalizeAxes(xAxis, zAxis);
        const float previousX = m_state.playerX;
        const float previousZ = m_state.playerZ;
        MovePilot({xAxis * 6.0f * deltaTime, zAxis * 6.0f * deltaTime});
        const float movedX = m_state.playerX - previousX;
        const float movedZ = m_state.playerZ - previousZ;
        if (std::abs(movedX) > 0.0001f || std::abs(movedZ) > 0.0001f)
        {
            m_playerYawDegrees = std::atan2(movedX, movedZ) * kRadiansToDegrees;
        }
        UpdateCameraTracking();
    }

    void PanCamera(float xDelta, float zDelta)
    {
        if (!std::isfinite(xDelta) || !std::isfinite(zDelta))
        {
            return;
        }
        m_cameraPanX = std::clamp(m_cameraPanX + xDelta, -10.0f, 10.0f);
        m_cameraPanZ = std::clamp(m_cameraPanZ + zDelta, -10.0f, 10.0f);
        UpdateCameraTracking();
    }

    void ZoomCamera(float delta)
    {
        if (std::isfinite(delta))
        {
            m_state.cameraHeight = std::clamp(m_state.cameraHeight + delta, 8.0f, 30.0f);
            if (m_court.Active())
            {
                UpdateCameraTracking();
            }
        }
    }

    bool TryCollectPickup()
    {
        if (m_state.pickupCollected || m_state.won || m_state.playerDefeated || m_state.playerHealth <= 0.f ||
            PlayerDistanceSquared(m_pickupPosition.x, m_pickupPosition.z) > 2.25f)
        {
            return false;
        }
        m_state.pickupCollected = true;
        m_state.playerHealth = std::min(100.0f, m_state.playerHealth + 25.0f);
        m_playerHitFlashRemaining = 0.0f;
        m_score += 25;
        if (m_pulseLoaded && m_scene && m_scene->IsSessionActive(m_session))
        {
            m_scene->PlaySoundEffect(kPulse, .55f, 1.32f);
        }
        return true;
    }

    [[nodiscard]] bool CanDash() const
    {
        return m_dashCooldown <= 0.0f && !m_state.playerDefeated && !m_state.won && m_state.playerHealth > 0.0f;
    }

    [[nodiscard]] bool CanHitEnemy() const
    {
        return !m_state.enemyDefeated && !m_state.playerDefeated && m_state.playerHealth > 0.0f &&
               PlayerDistanceSquared(m_state.enemyX, m_state.enemyZ) <= 6.25f &&
               m_court.OpenShot(Pilot(), Hunter(), m_state.pickupCollected);
    }

    [[nodiscard]] float GetAccuracyPercent() const
    {
        return m_shotsFired ? 100.0f * static_cast<float>(m_shotsHit) / static_cast<float>(m_shotsFired) : 0.0f;
    }

    bool TryDash()
    {
        if (!CanDash())
        {
            return false;
        }
        const float yawRad = m_playerYawDegrees / kRadiansToDegrees;
        const auto origin = Pilot();
        MovePilot({std::sin(yawRad) * kDashDistance, std::cos(yawRad) * kDashDistance});
        if (m_court.Active() && (Pilot() - origin).Length() < .0001f)
        {
            return false;
        }
        // A slide can turn a corner. Show a straight trail only along a clear travelled chord.
        if (m_relay.Active() && m_court.OpenShot(origin, Pilot(), m_state.pickupCollected))
        {
            m_relay.Dash(origin, Pilot());
        }
        m_dashCooldown = kDashCooldownSeconds;
        if (m_pulseLoaded && m_scene && m_scene->IsSessionActive(m_session))
        {
            m_scene->PlaySoundEffect(kPulse, .38f, .91f);
        }
        UpdateCameraTracking();
        return true;
    }

    bool AttackEnemy()
    {
        if (m_state.won || m_state.playerDefeated || m_state.playerHealth <= 0.f)
        {
            return false;
        }
        ++m_shotsFired;
        if (!CanHitEnemy())
        {
            return false;
        }
        ++m_shotsHit;
        if (m_court.Active())
        {
            if (m_relay.Active())
            {
                m_relay.Hit(Pilot(), Hunter());
            }
            const auto aim = Hunter() - Pilot();
            m_playerYawDegrees = std::atan2(aim.x, aim.z) * kRadiansToDegrees;
        }
        m_state.enemyHealth = std::max(0.0f, m_state.enemyHealth - (m_state.pickupCollected ? 30.0f : 20.0f));
        m_enemyHitFlashRemaining = kHitFlashSeconds;
        if (m_impactLoaded && m_scene && m_scene->IsSessionActive(m_session))
        {
            m_scene->PlaySoundEffect(kImpact, .56f, m_state.pickupCollected ? 1.22f : 1.f);
        }
        if (m_state.enemyHealth == 0.0f)
        {
            m_state.enemyDefeated = true;
            m_state.won = true;
            m_score += 100;
        }
        return true;
    }

    void Restart()
    {
        m_state = {};
        m_state.playerX = m_playerSpawnPosition.x;
        m_state.playerZ = m_playerSpawnPosition.z;
        m_state.enemyX = m_enemySpawnPosition.x;
        m_state.enemyZ = m_enemySpawnPosition.z;
        m_state.cameraHeight = m_cameraSpawnPosition.y;
        m_cameraPanX = m_court.Active() ? 0.0f : m_cameraSpawnPosition.x - m_playerSpawnPosition.x;
        m_cameraPanZ = m_court.Active() ? 0.0f : m_cameraSpawnPosition.z - m_playerSpawnPosition.z;
        m_playerYawDegrees = m_playerSpawnRotation.y;
        m_enemyYawDegrees = m_enemySpawnRotation.y;
        m_enemyAttackCooldown = 0.0f;
        m_dashCooldown = 0.0f;
        m_waveNumber = 1;
        m_score = 0;
        m_shotsFired = 0;
        m_shotsHit = 0;
        m_playerHitFlashRemaining = 0.0f;
        m_enemyHitFlashRemaining = 0.0f;
        m_pickupTime = 0.0f;
        m_openingRemaining = kOpeningSeconds;
        m_relay.Reset();
        UpdateCameraTracking();
        SyncRuntimeState();
    }

    [[nodiscard]] const TopDownStarterState& GetState() const { return m_state; }
    [[nodiscard]] float GetEnemyHitFlashRemaining() const { return m_enemyHitFlashRemaining; }
    [[nodiscard]] uint32_t GetWaveNumber() const { return m_waveNumber; }
    [[nodiscard]] uint32_t GetEnemiesRemaining() const { return m_state.enemyDefeated ? 0u : 1u; }
    [[nodiscard]] uint32_t GetScore() const { return m_score; }
    [[nodiscard]] float GetDashCooldown() const { return m_dashCooldown; }
    [[nodiscard]] uint32_t GetShotsFired() const { return m_shotsFired; }
    [[nodiscard]] uint32_t GetShotsHit() const { return m_shotsHit; }
    [[nodiscard]] bool IsControlsLegendVisible() const { return m_controlsLegendVisible; }
    void SetControlsLegendVisible(bool visible) { m_controlsLegendVisible = visible; }
    void ToggleControlsLegend() { m_controlsLegendVisible = !m_controlsLegendVisible; }

    [[nodiscard]] std::string FormatHudSummary() const
    {
        if (const auto* view = GetShowcaseView())
        {
            return std::string(view->name) + " | " + std::string(ActiveShowcase().sky) + " | F2";
        }
        char buf[256];
        std::snprintf(buf, sizeof(buf),
                      "TopDownStarter | Wave: %u | Enemies: %u | Score: %u | HP: %.0f/100 | Dash CD: %.1fs | "
                      "Aim: %.0fdeg Fire: %u/%u (%.0f%%)",
                      m_waveNumber, GetEnemiesRemaining(), m_score, m_state.playerHealth, m_dashCooldown,
                      m_playerYawDegrees, m_shotsHit, m_shotsFired, GetAccuracyPercent());
        return buf;
    }

  private:
    // Original projects may ship only the four original models. Preserve their F2 cuts.
    [[nodiscard]] const Showcase& ActiveShowcase() const
    {
        if (!m_scene || m_court.Active())
        {
            return GetShowcase();
        }
        static const Showcase original = []
        {
            auto stage = GetShowcase();
            stage.zones = {{{"Supply Cache",
                             {-5.5939f, 5.6284f, -8.6274f, 48.0f, -18.0f, 0.0f, 1.0f, 1.0f, 1.0f},
                             {{{"Supply Cache Screen",
                                "Assets/Models/skirmish_wall.obj",
                                {-7.4f, 0.0f, -4.3f, 0.0f, 90.0f, 0.0f, 2.0f, 1.0f, 1.0f},
                                {0.22f, 0.72f, 0.9f, 1.0f}},
                               {"Supply Cache Cell",
                                "Assets/Models/energy_cell.obj",
                                {-6.6f, 0.05f, -4.3f, 0.0f, 0.0f, 0.0f, 1.1f, 1.1f, 1.1f},
                                {0.22f, 0.72f, 0.9f, 1.0f}}}}},
                            {"Sensor Station",
                             {5.5439f, 5.6034f, -8.6274f, 48.0f, 18.0f, 0.0f, 1.0f, 1.0f, 1.0f},
                             {{{"Sensor Station Screen",
                                "Assets/Models/skirmish_wall.obj",
                                {7.4f, 0.0f, -4.3f, 0.0f, 90.0f, 0.0f, 2.0f, 1.0f, 1.0f},
                                {0.86f, 0.32f, 0.62f, 1.0f}},
                               {"Sensor Station Drone",
                                "Assets/Models/hunter_drone.obj",
                                {6.5f, 0.0f, -4.3f, 0.0f, 0.0f, 0.0f, 1.15f, 1.15f, 1.15f},
                                {0.86f, 0.32f, 0.62f, 1.0f}}}}},
                            {"Uplink Dais",
                             {-1.4061f, 5.9534f, 4.2726f, 48.0f, 18.0f, 0.0f, 1.0f, 1.0f, 1.0f},
                             {{{"Uplink Dais Screen",
                                "Assets/Models/skirmish_wall.obj",
                                {0.0f, 0.0f, 8.6f, 0.0f, 0.0f, 0.0f, 3.1f, 0.8f, 1.0f},
                                {0.18f, 0.27f, 0.4f, 1.0f}},
                               {"Uplink Dais Cell",
                                "Assets/Models/energy_cell.obj",
                                {0.0f, 0.7f, 8.6f, 0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f},
                                {0.95f, 0.64f, 0.24f, 1.0f}}}}}}};
            return stage;
        }();
        return original;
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

    static constexpr float kRadiansToDegrees = 57.29577951308232f;
    static constexpr float kEnemyMoveSpeed = 1.5f;
    static constexpr float kEnemyAttackRangeSquared = 1.44f;
    static constexpr float kEnemyDamage = 12.0f;
    static constexpr float kEnemyAttackInterval = 0.8f;
    static constexpr float kHitFlashSeconds = 0.18f;
    static constexpr float kDashDistance = 2.0f;
    static constexpr float kDashCooldownSeconds = 1.5f;
    static constexpr float kOpeningSeconds = 2.6f;
    static constexpr std::string_view kPulse = "switchyard.pulse";
    static constexpr std::string_view kImpact = "switchyard.impact";

    static void NormalizeAxes(float& xAxis, float& zAxis)
    {
        const float magnitude = std::sqrt(xAxis * xAxis + zAxis * zAxis);
        if (magnitude > 1.0f)
        {
            xAxis /= magnitude;
            zAxis /= magnitude;
        }
    }

    void UpdateRuntimeInput(float deltaTime)
    {
        if (!m_context || !m_context->GetInput())
        {
            return;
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

        float panX = 0.0f;
        float panZ = 0.0f;
        if (m_scene->IsKeyDown(Spark::TemplateKey::Right))
        {
            panX += 1.0f;
        }
        if (m_scene->IsKeyDown(Spark::TemplateKey::Left))
        {
            panX -= 1.0f;
        }
        if (m_scene->IsKeyDown(Spark::TemplateKey::Up))
        {
            panZ += 1.0f;
        }
        if (m_scene->IsKeyDown(Spark::TemplateKey::Down))
        {
            panZ -= 1.0f;
        }
        PanCamera(panX * 6.0f * deltaTime, panZ * 6.0f * deltaTime);
        if (m_scene->IsKeyDown('Q'))
        {
            ZoomCamera(-10.0f * deltaTime);
        }
        if (m_scene->IsKeyDown('E'))
        {
            ZoomCamera(10.0f * deltaTime);
        }

        const bool attackDown = m_scene->IsKeyDown(Spark::TemplateKey::Space);
        if (attackDown && !m_attackHeld)
        {
            AttackEnemy();
        }
        m_attackHeld = attackDown;

        const bool collectDown = m_scene->IsKeyDown('F');
        if (collectDown && !m_collectHeld)
        {
            TryCollectPickup();
        }
        m_collectHeld = collectDown;

        const bool dashDown = m_scene->IsKeyDown(Spark::TemplateKey::Shift);
        if (dashDown && !m_dashHeld)
        {
            TryDash();
        }
        m_dashHeld = dashDown;

        const bool restartDown = m_scene->IsKeyDown('R');
        if (restartDown && !m_restartHeld)
        {
            Restart();
        }
        m_restartHeld = restartDown;

        const bool legendDown = m_scene->IsKeyDown(Spark::TemplateKey::F1);
        if (legendDown && !m_controlsLegendHeld)
        {
            ToggleControlsLegend();
        }
        m_controlsLegendHeld = legendDown;
    }

    bool LoadScene()
    {
        // A loadable startup scene can still lack this game's required entities.
        for (const char* path : {"Startup.sparkscene", "Scenes/Skirmish.sparkscene"})
        {
            m_session = m_scene->OpenSession("TopDownStarter");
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
        ResetEntityHandles();
    }

    bool ReadVisual(Spark::TemplateEntityId entity, Spark::TemplateTransform& transform)
    {
        return m_scene->HasMeshRenderer(m_session, entity) && m_bindings.Read(entity, transform);
    }

    bool CaptureScene()
    {
        m_cameraEntity = m_scene->FindEntity(m_session, "Main Camera");
        m_playerEntity = m_scene->FindEntity(m_session, "Player");
        m_enemyEntity = m_scene->FindEntity(m_session, "Enemy");
        m_pickupEntity = m_scene->FindEntity(m_session, "Energy Pickup");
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
            m_state.playerX = m_playerSpawnPosition.x;
            m_state.playerZ = m_playerSpawnPosition.z;
        }
        if (m_bindings.Turned(m_playerEntity))
        {
            m_playerYawDegrees = m_playerSpawnRotation.y;
        }
        if (m_bindings.Moved(m_enemyEntity))
        {
            m_state.enemyX = m_enemySpawnPosition.x;
            m_state.enemyZ = m_enemySpawnPosition.z;
        }
        if (m_bindings.Turned(m_enemyEntity))
        {
            m_enemyYawDegrees = m_enemySpawnRotation.y;
        }
        if (m_bindings.Moved(m_cameraEntity))
        {
            m_state.cameraHeight = m_cameraSpawnPosition.y;
            m_cameraPanX = m_court.Active() ? 0.0f : m_cameraSpawnPosition.x - m_playerSpawnPosition.x;
            m_cameraPanZ = m_court.Active() ? 0.0f : m_cameraSpawnPosition.z - m_playerSpawnPosition.z;
        }
        UpdateCameraTracking();
        m_relay.RefreshLayout(m_pickupPosition.y);
    }

    bool ReadGameplayLayout()
    {
        Spark::TemplateTransform camera{}, player{}, enemy{}, pickup{};
        if (!m_scene->HasCamera(m_session, m_cameraEntity) ||
            !m_bindings.Read(m_cameraEntity, camera) || !IsValidPose(camera) ||
            !ReadVisual(m_playerEntity, player) || !ReadVisual(m_enemyEntity, enemy) ||
            !ReadVisual(m_pickupEntity, pickup))
        {
            return false;
        }

        if (!m_court.Bind(*m_scene, m_session, {player.posX, player.posZ}, {enemy.posX, enemy.posZ},
                          {pickup.posX, pickup.posZ}, &m_bindings) ||
            (m_court.Active() && !(camera.posY >= 8.0f && camera.posY <= 30.0f)))
        {
            return false;
        }
        m_playerSpawnPosition = {player.posX, player.posY, player.posZ};
        m_playerSpawnRotation = {player.rotX, player.rotY, player.rotZ};
        m_enemySpawnPosition = {enemy.posX, enemy.posY, enemy.posZ};
        m_enemySpawnRotation = {enemy.rotX, enemy.rotY, enemy.rotZ};
        m_pickupPosition = {pickup.posX, pickup.posY, pickup.posZ};
        m_cameraSpawnPosition = {camera.posX, camera.posY, camera.posZ};
        m_cameraPitchDegrees = std::clamp(camera.rotX, -89.0f, 89.0f);
        m_cameraYawDegrees = camera.rotY;
        return true;
    }

    [[nodiscard]] Switchyard::Point Pilot() const { return {m_state.playerX, m_state.playerZ}; }
    [[nodiscard]] Switchyard::Point Hunter() const { return {m_state.enemyX, m_state.enemyZ}; }

    void MovePilot(Switchyard::Point step)
    {
        if (m_court.Active())
        {
            const auto next = m_court.Move(Pilot(), step, Hunter(), m_state.pickupCollected);
            m_state.playerX = next.x;
            m_state.playerZ = next.z;
            return;
        }
        m_state.playerX = std::clamp(m_state.playerX + step.x, -9.0f, 9.0f);
        m_state.playerZ = std::clamp(m_state.playerZ + step.z, -9.0f, 9.0f);
    }

    void SetActorsVisible(bool visible) const
    {
        const bool original = visible && !m_relay.Active();
        m_scene->SetEntityVisible(m_session, m_playerEntity, original && !m_state.playerDefeated);
        m_scene->SetEntityVisible(m_session, m_enemyEntity, original && !m_state.enemyDefeated);
        m_scene->SetEntityVisible(m_session, m_pickupEntity, visible && !m_state.pickupCollected);
    }

    void ResizeRelay(float width, float height)
    {
        if (width > 0.f && height > 0.f)
        {
            m_viewAspect = width / height;
            m_relay.Resize(width, height);
        }
    }

    // Orbit the tactical sightline's ground target. The relay projects its cards
    // after this camera update, so the opening move leaves the HUD anchored.
    void FrameCourt(Spark::TemplateTransform& eye) const
    {
        if (eye.rotX < 45.f || eye.rotX > 85.f)
        {
            return;
        }
        // With the 58-degree vertical lens, a quarter-height pan can already
        // exceed the portrait frame at rest. Limit only its rendered displacement.
        const float lateralScale = std::min(1.f, m_viewAspect / .62f);
        eye.posX -= m_cameraPanX * (1.f - lateralScale);

        // Yaw couples both pan axes. Ease back to the tactical angle as the
        // player pans toward an edge, retaining the full opening on wide screens.
        const float pan = std::max(std::abs(m_cameraPanX), std::abs(m_cameraPanZ)) / (eye.posY * .25f);
        const float room = std::min(1.f, m_viewAspect) * std::max(0.f, 1.f - pan);
        const float time = m_openingRemaining / kOpeningSeconds;
        const float sweep = time * time * room * room * (3.f - 2.f * room);
        const float dash = std::max(0.f, 1.f - (kDashCooldownSeconds - m_dashCooldown) / .32f);
        const float hit = (m_playerHitFlashRemaining - .55f * m_enemyHitFlashRemaining) / kHitFlashSeconds;
        if (sweep == 0.f && dash == 0.f && hit == 0.f)
        {
            return;
        }

        const float yaw = eye.rotY / kRadiansToDegrees;
        const float reach = eye.posY / std::tan(eye.rotX / kRadiansToDegrees);
        const float focusX = eye.posX + reach * std::sin(yaw);
        const float focusZ = eye.posZ + reach * std::cos(yaw);

        eye.rotY -= 18.f * sweep;
        eye.rotX -= 13.f * sweep;
        eye.posY = std::max(8.f, eye.posY * (1.f - .27f * sweep + .045f * dash * dash + .018f * hit));
        const float radius = eye.posY / std::tan(eye.rotX / kRadiansToDegrees);
        eye.posX = focusX - radius * std::sin(eye.rotY / kRadiansToDegrees);
        eye.posZ = focusZ - radius * std::cos(eye.rotY / kRadiansToDegrees);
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
            t.posX = m_state.playerX;
            t.posY = m_playerSpawnPosition.y;
            t.posZ = m_state.playerZ;
            t.rotY = m_playerYawDegrees;
            m_bindings.Write(m_playerEntity, t);
        }
        if (m_scene->GetTransform(m_session, m_enemyEntity, t))
        {
            t.posX = m_state.enemyX;
            t.posY = m_enemySpawnPosition.y;
            t.posZ = m_state.enemyZ;
            t.rotY = m_enemyYawDegrees;
            m_bindings.Write(m_enemyEntity, t);
        }
        if (m_scene->GetTransform(m_session, m_cameraEntity, t))
        {
            t.posX = m_state.cameraX;
            t.posY = m_state.cameraHeight;
            t.posZ = m_state.cameraZ;
            t.rotX = m_cameraPitchDegrees;
            t.rotY = m_cameraYawDegrees;
            t.rotZ = 0.0f;
            if (m_relay.Active() && !GetShowcaseView())
            {
                FrameCourt(t);
            }
            m_bindings.Write(m_cameraEntity, t);
        }
        const float charge = m_court.Active() && m_state.pickupCollected ? 0.15f : 0.05f;
        const float lock = m_court.Active() && CanHitEnemy() ? 0.27f : 0.08f;
        m_scene->SetEntityEmissive(m_session, m_playerEntity, m_playerHitFlashRemaining > 0.0f ? 0.85f : charge);
        m_scene->SetEntityEmissive(m_session, m_enemyEntity, m_enemyHitFlashRemaining > 0.0f ? 0.95f : lock);
        if (m_scene->GetTransform(m_session, m_pickupEntity, t))
        {
            t.posY = m_pickupPosition.y + 0.15f * std::sin(m_pickupTime * 2.5f);
            t.rotY = std::fmod(m_pickupTime * 70.0f, 360.0f);
            m_bindings.Write(m_pickupEntity, t);
        }

        if (m_relay.Active())
        {
            const bool canCollect = !m_state.pickupCollected && !m_state.playerDefeated && !m_state.won &&
                                    PlayerDistanceSquared(m_pickupPosition.x, m_pickupPosition.z) <= 2.25f;
            const bool canHit = CanHitEnemy();
            const bool covered = !canHit && PlayerDistanceSquared(m_state.enemyX, m_state.enemyZ) <= 6.25f;
            const Switchyard::Readout status{m_state.playerHealth / 100.f,
                                             m_state.enemyHealth / 75.f,
                                             1.f - m_dashCooldown / kDashCooldownSeconds,
                                             1.f - m_enemyAttackCooldown / kEnemyAttackInterval,
                                             m_playerHitFlashRemaining / kHitFlashSeconds,
                                             m_enemyHitFlashRemaining / kHitFlashSeconds,
                                             m_state.pickupCollected,
                                             canCollect,
                                             canHit,
                                             covered};
            const bool installed = m_relay.Sync(status, GetShowcaseView() != nullptr);
            for (const auto id : {m_hudEntity, m_enemyHudEntity, m_pickupHudEntity})
            {
                if (id != Spark::InvalidTemplateEntity)
                {
                    m_scene->SetEntityVisible(m_session, id, !installed);
                }
            }
        }
        SetActorsVisible(true);
        if (m_relay.Active())
        {
            return;
        }

        if (m_hudEntity != Spark::InvalidTemplateEntity)
        {
            if (m_state.won)
            {
                m_scene->SetSpriteUvRect(m_session, m_hudEntity, Spark::MakeTemplateSheetCell(1, 2));
                m_scene->SetSpriteColor(m_session, m_hudEntity, {0.3f, 1.0f, 0.55f, 0.95f});
            }
            else if (m_state.playerDefeated)
            {
                m_scene->SetSpriteUvRect(m_session, m_hudEntity, Spark::MakeTemplateSheetCell(2, 2));
                m_scene->SetSpriteColor(m_session, m_hudEntity, {1.0f, 0.25f, 0.2f, 0.95f});
            }
            else
            {
                m_scene->SetSpriteUvRect(m_session, m_hudEntity, Spark::MakeTemplateSheetCell(0, 2));
                m_scene->SetSpriteColor(m_session, m_hudEntity, {1.0f, 1.0f, 1.0f, 0.95f});
            }
            m_scene->PlaceHudSprite(m_session, m_cameraEntity, m_hudEntity, -0.13f, 0.09f, 0.32f, 0.085f, 0.055f);
        }
        if (m_enemyHudEntity != Spark::InvalidTemplateEntity)
        {
            const float healthRatio = std::clamp(m_state.enemyHealth / 75.0f, 0.0f, 1.0f);
            m_scene->SetSpriteColor(m_session, m_enemyHudEntity,
                                    {1.0f, 0.25f + 0.75f * healthRatio, 0.25f + 0.75f * healthRatio, 0.95f});
            m_scene->SetEntityVisible(m_session, m_enemyHudEntity, !m_state.enemyDefeated && !m_state.playerDefeated);
            m_scene->PlaceHudSprite(m_session, m_cameraEntity, m_enemyHudEntity, 0.0f, 0.09f, 0.32f, 0.055f, 0.055f);
        }
        if (m_pickupHudEntity != Spark::InvalidTemplateEntity)
        {
            m_scene->SetSpriteUvRect(
                m_session, m_pickupHudEntity,
                Spark::MakeTemplateSheetCell(m_state.pickupCollected ? 1u : 2u, m_state.pickupCollected ? 2u : 1u));
            m_scene->SetSpriteColor(m_session, m_pickupHudEntity,
                                    m_state.pickupCollected ? Spark::TemplateColorRgba{0.35f, 1.0f, 0.55f, 0.95f}
                                                            : Spark::TemplateColorRgba{1.0f, 1.0f, 1.0f, 0.95f});
            m_scene->PlaceHudSprite(m_session, m_cameraEntity, m_pickupHudEntity, 0.13f, 0.09f, 0.32f, 0.055f, 0.055f);
        }
    }

    void UpdateCameraTracking()
    {
        if (m_court.Active())
        {
            // Scale the offset with height to preserve the opening angle. Keep the pilot
            // visible at minimum zoom, including after an extreme pan at maximum zoom.
            const float ratio = m_state.cameraHeight / m_cameraSpawnPosition.y;
            const float limit = m_state.cameraHeight * .25f;
            m_cameraPanX = std::clamp(m_cameraPanX, -limit, limit);
            m_cameraPanZ = std::clamp(m_cameraPanZ, -limit, limit);
            m_state.cameraX =
                m_state.playerX + (m_cameraSpawnPosition.x - m_playerSpawnPosition.x) * ratio + m_cameraPanX;
            m_state.cameraZ =
                m_state.playerZ + (m_cameraSpawnPosition.z - m_playerSpawnPosition.z) * ratio + m_cameraPanZ;
            return;
        }
        m_state.cameraX = m_state.playerX + m_cameraPanX;
        m_state.cameraZ = m_state.playerZ + m_cameraPanZ;
    }

    [[nodiscard]] float PlayerDistanceSquared(float x, float z) const
    {
        const float dx = m_state.playerX - x;
        const float dz = m_state.playerZ - z;
        return dx * dx + dz * dz;
    }

    void ResetSceneDefaults()
    {
        m_court = {};
        m_playerSpawnPosition = {0.0f, 0.5f, 0.0f};
        m_playerSpawnRotation = {};
        m_enemySpawnPosition = {6.0f, 0.5f, 4.0f};
        m_enemySpawnRotation = {};
        m_pickupPosition = {-4.0f, 0.35f, 3.0f};
        m_cameraSpawnPosition = {0.0f, 20.0f, 0.0f};
        m_cameraPitchDegrees = 89.0f;
        m_cameraYawDegrees = 0.0f;
    }

    void ResetEntityHandles()
    {
        m_cameraEntity = Spark::InvalidTemplateEntity;
        m_playerEntity = Spark::InvalidTemplateEntity;
        m_enemyEntity = Spark::InvalidTemplateEntity;
        m_pickupEntity = Spark::InvalidTemplateEntity;
        m_hudEntity = Spark::InvalidTemplateEntity;
        m_enemyHudEntity = Spark::InvalidTemplateEntity;
        m_pickupHudEntity = Spark::InvalidTemplateEntity;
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

        // Top-left Wave, Enemies, Score & HP card
        const float leftW = p.Px(268.0f);
        const float leftH = p.Px(116.0f);
        const ImVec2 leftMin(vp->Pos.x + margin, vp->Pos.y + margin);
        const ImVec2 leftMax(leftMin.x + leftW, leftMin.y + leftH);
        const ImU32 statusCol = m_state.won ? p.success : (m_state.playerDefeated ? p.error : p.accent);
        Spark::Templates::Hud::DrawCard(dl, p, leftMin, leftMax, statusCol);

        char topBuf[96];
        std::snprintf(topBuf, sizeof(topBuf), "WAVE %u   |   ENEMIES: %u   |   SCORE: %u", m_waveNumber,
                      GetEnemiesRemaining(), m_score);
        dl->AddText(HudFontBold(), p.Px(12.0f), ImVec2(leftMin.x + p.Px(12.0f), leftMin.y + p.Px(10.0f)), statusCol,
                    topBuf);

        char hpBuf[64];
        std::snprintf(hpBuf, sizeof(hpBuf), "PLAYER HP %.0f / 100", m_state.playerHealth);
        dl->AddText(HudFont(), p.Px(11.0f), ImVec2(leftMin.x + p.Px(12.0f), leftMin.y + p.Px(34.0f)), p.text, hpBuf);
        Spark::Templates::Hud::DrawProgressBar(dl, p, ImVec2(leftMin.x + p.Px(12.0f), leftMin.y + p.Px(50.0f)),
                                               leftW - p.Px(24.0f), p.Px(9.0f), m_state.playerHealth / 100.0f,
                                               m_state.playerHealth <= 25.0f ? p.error : p.success);

        const char* stateText =
            m_state.won
                ? "SKIRMISH CLEARED  [R: Restart]"
                : (m_state.playerDefeated
                       ? "DEFEATED  [R: Restart]"
                       : (m_state.pickupCollected ? "ENERGY BOOST ACTIVE (+50% DMG)" : "ENERGY PICKUP READY [F]"));
        dl->AddText(HudFont(), p.Px(12.0f), ImVec2(leftMin.x + p.Px(12.0f), leftMin.y + p.Px(74.0f)),
                    m_state.pickupCollected ? p.info : p.muted, stateText);

        // Top-right Dash Cooldown & Aim/Fire Telemetry card
        const float rightW = p.Px(248.0f);
        const float rightH = p.Px(102.0f);
        const ImVec2 rightMin(vp->Pos.x + vp->Size.x - margin - rightW, vp->Pos.y + margin);
        const ImVec2 rightMax(rightMin.x + rightW, rightMin.y + rightH);
        Spark::Templates::Hud::DrawCard(dl, p, rightMin, rightMax, p.info);

        dl->AddText(HudFontBold(), p.Px(12.0f), ImVec2(rightMin.x + p.Px(12.0f), rightMin.y + p.Px(10.0f)), p.info,
                    "COMBAT TELEMETRY");

        char dashBuf[64];
        if (m_dashCooldown <= 0.0f)
        {
            std::snprintf(dashBuf, sizeof(dashBuf), "Dash [Shift]: READY");
        }
        else
        {
            std::snprintf(dashBuf, sizeof(dashBuf), "Dash [Shift]: %.1fs", m_dashCooldown);
        }
        dl->AddText(HudFont(), p.Px(11.0f), ImVec2(rightMin.x + p.Px(12.0f), rightMin.y + p.Px(30.0f)),
                    m_dashCooldown <= 0.0f ? p.success : p.warn, dashBuf);
        Spark::Templates::Hud::DrawProgressBar(
            dl, p, ImVec2(rightMin.x + p.Px(12.0f), rightMin.y + p.Px(46.0f)), rightW - p.Px(24.0f), p.Px(8.0f),
            1.0f - (m_dashCooldown / kDashCooldownSeconds), m_dashCooldown <= 0.0f ? p.success : p.warn);

        char aimBuf[96];
        std::snprintf(aimBuf, sizeof(aimBuf), "Aim: %.0f deg   Fire: %u / %u hits", m_playerYawDegrees, m_shotsHit,
                      m_shotsFired);
        dl->AddText(HudFont(), p.Px(11.0f), ImVec2(rightMin.x + p.Px(12.0f), rightMin.y + p.Px(64.0f)), p.text, aimBuf);

        char enemyBuf[64];
        std::snprintf(enemyBuf, sizeof(enemyBuf), "Target HP: %.0f / 75", m_state.enemyHealth);
        dl->AddText(HudFont(), p.Px(11.0f), ImVec2(rightMin.x + p.Px(12.0f), rightMin.y + p.Px(80.0f)), p.muted,
                    enemyBuf);

        // The bottom cards are camera-space sprites. Keep both F1 layouts above their upper edge.
        ImGuiViewport guide;
        guide.Pos = vp->Pos;
        guide.Size = vp->Size;
        if (m_relay.Active() && m_showcaseView == 0)
        {
            guide.Size.y -= Switchyard::Relay::Reserve(guide.Size.x, guide.Size.y);
        }
        Spark::Templates::Hud::DrawControlsLegend(dl, p, &guide, "TOP-DOWN CONTROLS [F1]",
                                                  {{"WASD", "Move Unit"},
                                                   {"Shift", "Dash"},
                                                   {"Space / F", "Attack / Pickup"},
                                                   {"Arrows", "Pan Camera"},
                                                   {"Q / E / R", "Zoom / Restart"},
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
    bool m_pulseLoaded = false;
    bool m_impactLoaded = false;
    float m_openingRemaining = 0.f;
    float m_viewAspect = 16.f / 9.f;
    Spark::TemplateEntityId m_badge = Spark::InvalidTemplateEntity;
    Spark::ITemplateSceneService* m_scene = nullptr;
    Spark::TemplateSceneBindings m_bindings;
    Spark::TemplateSceneSessionId m_session = Spark::InvalidTemplateSceneSession;
    TopDownStarterState m_state;
    Switchyard::Court m_court;
    Switchyard::Relay m_relay;
    Spark::Vec3 m_playerSpawnPosition{0.0f, 0.5f, 0.0f};
    Spark::Vec3 m_playerSpawnRotation{};
    Spark::Vec3 m_enemySpawnPosition{6.0f, 0.5f, 4.0f};
    Spark::Vec3 m_enemySpawnRotation{};
    Spark::Vec3 m_pickupPosition{-4.0f, 0.35f, 3.0f};
    Spark::Vec3 m_cameraSpawnPosition{0.0f, 20.0f, 0.0f};
    float m_cameraPanX = 0.0f;
    float m_cameraPanZ = 0.0f;
    float m_cameraPitchDegrees = 89.0f;
    float m_cameraYawDegrees = 0.0f;
    float m_playerYawDegrees = 0.0f;
    float m_enemyYawDegrees = 0.0f;
    float m_enemyAttackCooldown = 0.0f;
    float m_dashCooldown = 0.0f;
    float m_playerHitFlashRemaining = 0.0f;
    float m_enemyHitFlashRemaining = 0.0f;
    float m_pickupTime = 0.0f;
    uint32_t m_waveNumber = 1;
    uint32_t m_score = 0;
    uint32_t m_shotsFired = 0;
    uint32_t m_shotsHit = 0;
    Spark::TemplateEntityId m_cameraEntity = Spark::InvalidTemplateEntity;
    Spark::TemplateEntityId m_playerEntity = Spark::InvalidTemplateEntity;
    Spark::TemplateEntityId m_enemyEntity = Spark::InvalidTemplateEntity;
    Spark::TemplateEntityId m_pickupEntity = Spark::InvalidTemplateEntity;
    Spark::TemplateEntityId m_hudEntity = Spark::InvalidTemplateEntity;
    Spark::TemplateEntityId m_enemyHudEntity = Spark::InvalidTemplateEntity;
    Spark::TemplateEntityId m_pickupHudEntity = Spark::InvalidTemplateEntity;
    bool m_attackHeld = false;
    bool m_collectHeld = false;
    bool m_restartHeld = false;
    bool m_dashHeld = false;
    bool m_controlsLegendHeld = false;
    bool m_controlsLegendVisible = true;
};
