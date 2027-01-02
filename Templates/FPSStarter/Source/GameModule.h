#pragma once

#include "BreakwaterCarbine.h"
#include "BreakwaterHud.h"
#include "BreakwaterPatrol.h"
#include "BreakwaterRange.h"
#include <Spark/NativeGraphics.h>
#include <Spark/ModuleLog.h>
#include <Spark/SparkSDK.h>
#include <Spark/TemplateSceneBindings.h>

#if defined(SPARK_HAS_IMGUI) && __has_include(<imgui.h>)
#include <Spark/TemplateHud.h>
#include <Spark/UiTheme.h>
#include <imgui.h>
#endif

#if (defined(_WIN32) || defined(_WIN64)) && __has_include(<DirectXMath.h>)
#include <DirectXMath.h>
#elif (defined(_WIN32) || defined(_WIN64)) && __has_include(<directxmath.h>)
#include <directxmath.h>
#elif __has_include(<Spark/Detail/PlatformDirectXMathStubs.h>)
#include <Spark/Detail/PlatformDirectXMathStubs.h>
#else
namespace DirectX
{
    struct XMFLOAT3
    {
        float x = 0.0f;
        float y = 0.0f;
        float z = 0.0f;
    };
} // namespace DirectX
#endif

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

struct FPSStarterWeaponState
{
    uint32_t magazine = 8;
    uint32_t reserve = 24;
    float damage = 25.0f;
    float fireInterval = 0.2f;
    float reloadDuration = 1.0f;
};

struct FPSStarterPlayerState
{
    float health = 100.0f;
    uint32_t deaths = 0;
    uint32_t kills = 0;
    bool alive = true;
};

struct FPSStarterTargetState
{
    float health = 100.0f;
    bool destroyed = false;
};

struct FPSStarterCaptureTransition
{
    bool captureChanged = false;
    bool captureMouse = false;
    bool suppressFire = false;
};

class FPSStarterModule final : public Spark::IModule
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
                                        "Assets/Textures/Badges/fps_starter_badge.png",
                                        "Assets/Audio/Showcase/fps_starter.wav",
                                        "Dust haze",
                                        Spark::WeatherPreset::Fog,
                                        16.0f,
                                        {1.0f, 0.957f, 0.843f},
                                        1.0f,
                                        {{{"Armory",
                                           {-8.1044f, 2.2596f, -5.2658f, 14.0f, -23.0f, 0.0f, 1.0f, 1.0f, 1.0f},
                                           {{{"Armory Equipment Rack",
                                              "Assets/Models/cover_barrier.obj",
                                              {-10.0f, 0.0f, -0.8f, 0.0f, 0.0f, 0.0f, 2.5f, 1.3f, 1.5f},
                                              {0.55f, 0.6f, 0.66f, 1.0f}},
                                             {"Armory Rifle Display",
                                              "Assets/Models/training_rifle.obj",
                                              {-10.0f, 0.892719f, -0.8f, 0.0f, 0.0f, 0.0f, 1.35f, 1.35f, 1.35f},
                                              {0.95f, 0.64f, 0.24f, 1.0f}}}}},
                                          {"Maintenance Bay",
                                           {11.8956f, 2.3346f, 3.7342f, 14.0f, -23.0f, 0.0f, 1.0f, 1.0f, 1.0f},
                                           {{{"Maintenance Tool Bench",
                                              "Assets/Models/cover_barrier.obj",
                                              {10.0f, 0.0f, 8.2f, 0.0f, 0.0f, 0.0f, 2.3f, 1.2f, 1.4f},
                                              {0.18f, 0.27f, 0.4f, 1.0f}},
                                             {"Maintenance Diagnostic Beacon",
                                              "__spark_primitive_Cylinder.obj",
                                              {10.0f, 1.14905f, 8.2f, 0.0f, 0.0f, 0.0f, 0.4f, 0.65f, 0.4f},
                                              {0.22f, 0.72f, 0.9f, 1.0f}}}}},
                                          {"Telemetry Station",
                                           {-8.5044f, 3.8346f, 10.6342f, 14.0f, -23.0f, 0.0f, 1.0f, 1.0f, 1.0f},
                                           {{{"Telemetry Sensor Mast",
                                              "__spark_primitive_Cylinder.obj",
                                              {-10.4f, 1.3f, 15.1f, 0.0f, 0.0f, 0.0f, 0.28f, 2.6f, 0.28f},
                                              {0.55f, 0.6f, 0.66f, 1.0f}},
                                             {"Telemetry Sensor Head",
                                              "__spark_primitive_Sphere.obj",
                                              {-10.4f, 2.85f, 15.1f, 0.0f, 0.0f, 0.0f, 0.65f, 0.65f, 0.65f},
                                              {0.31f, 0.8f, 0.63f, 1.0f}}}}}}}};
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
        if (m_scene && m_scene->IsSessionActive(m_session) && m_context->GetGraphics())
        {
            m_hud.SetTouring(*m_scene, m_session, index != 0);
            PlaceHud();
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
        info.name = "FPSStarter";
        info.version = "0.2.0";
        info.sdkVersion = SPARK_SDK_VERSION;
        info.loadOrder = 1000;
        return info;
    }

    // [game thread] The engine owns context and every service returned by it.
    // A null context is the deterministic simulation/test mode.
    bool OnLoad(Spark::IEngineContext* context) override
    {
        OnUnload();
        m_context = context;
        Spark::ModuleLog::Bind(context);
        m_reloadHeld = false;
        m_resetHeld = false;
        m_captureToggleHeld = false;
        m_jumpHeld = false;
        m_leftMouseHeld = false;
        m_controlsLegendHeld = false;
        m_controlsLegendVisible = true;
        m_mouseWasCaptured = false;
        m_suppressFireUntilMouseReleased = false;
        m_hasSpawnState = false;
        m_cameraSpawnYawDegrees = 0.0f;
        m_cameraSpawnPitchDegrees = 0.0f;
        ResetEntityHandles();
        ResetRound();
        if (!context)
        {
            return true;
        }

        m_scene = context->GetTemplateSceneService();
        if (!m_scene || !LoadScene())
        {
            Spark::ModuleLog::Error(context, "FPSStarter requires Main Camera, Player, and Damageable Target");
            OnUnload();
            return false;
        }

        const bool breakwater = m_range.Bind(*m_scene, m_session, &m_bindings);
        const auto utf8 = m_scene->GetProjectRootUtf8(m_session);
        const std::filesystem::path root(std::u8string(utf8.begin(), utf8.end()));
        if (context->GetAudio() && !root.empty())
        {
            const std::string prefix = "FPSStarter." + std::to_string(m_session) + ".";
            m_shotCue.Load(*m_scene, prefix + "shot", root / "Assets/Audio/Showcase/shot.wav");
            m_reloadCue.Load(*m_scene, prefix + "reload", root / "Assets/Audio/Showcase/reload.wav");
        }
        m_hasSpawnState = true;
        m_yawDegrees = m_cameraSpawnYawDegrees;
        m_pitchDegrees = m_cameraSpawnPitchDegrees;
        if (auto* graphics = context->GetGraphics())
        {
            // The window can exist before the module receives its first resize event.
            const Spark::NativeGraphics window(*graphics);
            m_hud.Resize(static_cast<float>(window.GetWindowWidth()), static_cast<float>(window.GetWindowHeight()));
            std::error_code ec;
            const bool atlas =
                !root.empty() && std::filesystem::is_regular_file(root / Breakwater::RangeHud::kAtlas, ec);
            m_hud.Create(*m_scene, m_session, atlas);
            if (breakwater && !context->IsHeadless())
            {
                m_carbine.Create(*m_scene, m_session, root);
                m_patrol.Create(*m_scene, m_session);
            }
        }
        if (context->GetInput())
        {
            if (context->GetGraphics())
            {
                m_scene->SetMouseCaptured(true);
            }
            m_mouseWasCaptured = m_scene->IsMouseCaptured();
            m_leftMouseHeld = m_scene->IsMouseButtonDown(0);
            m_suppressFireUntilMouseReleased = m_leftMouseHeld;
        }
        SyncRuntimeVisualState();
        if (m_scene && context->GetGraphics())
        {
            const auto& stage = GetShowcase();
            std::error_code ec;
            if (!root.empty() && std::filesystem::is_regular_file(root / stage.badge, ec))
            {
                m_badge =
                    m_scene->CreateHudSprite(m_session, "Showcase Badge", stage.badge, {0, 0, 1, 1}, {1, 1, 1, 1});
                if (m_badge != Spark::InvalidTemplateEntity)
                {
                    m_scene->SetSpriteMetrics(m_session, m_badge, 128, 128, 128.0f, 101);
                    m_scene->SetEntityVisible(m_session, m_badge, false);
                }
            }
            if (!root.empty() && context->GetAudio() && std::filesystem::is_regular_file(root / stage.cue, ec))
            {
                const auto file = (root / stage.cue).generic_u8string();
                m_cueLoaded =
                    m_scene->LoadSoundCue(stage.cue, {reinterpret_cast<const char*>(file.data()), file.size()});
            }
        }
        return true;
    }

    // [game thread] Releases only state owned by this module.
    void OnUnload() override
    {
        if (m_scene)
        {
            m_shotCue.Unload(*m_scene);
            m_reloadCue.Unload(*m_scene);
        }
        if (m_scene && m_cueLoaded)
        {
            m_scene->UnloadSoundCue(GetShowcase().cue);
        }
        m_cueLoaded = false;
        m_showcaseProps = kNoShowcaseProps;
        m_showcaseView = 0;
        m_viewSeconds = 0.0f;
        m_badge = Spark::InvalidTemplateEntity;
        OnPause();
        if (m_scene && m_session != Spark::InvalidTemplateSceneSession)
        {
            m_scene->CloseSession(m_session);
        }
        m_session = Spark::InvalidTemplateSceneSession;
        m_bindings = {};
        m_scene = nullptr;
        ResetEntityHandles();
        m_hasSpawnState = false;
        m_cameraSpawnYawDegrees = 0.0f;
        m_cameraSpawnPitchDegrees = 0.0f;
        m_controlsLegendHeld = false;
        Spark::ModuleLog::Bind(nullptr);
        m_context = nullptr;
        m_range = {};
        m_playerSpawn = {};
        m_targetSpawn = {};
        m_yawDegrees = 0.0f;
        m_pitchDegrees = 0.0f;
        m_reloadHeld = false;
        m_resetHeld = false;
        m_captureToggleHeld = false;
        m_jumpHeld = false;
        m_leftMouseHeld = false;
        m_mouseWasCaptured = false;
        m_suppressFireUntilMouseReleased = false;
        ResetRound();
        m_controlsLegendVisible = true;
    }

    // The transactional loader initializes a replacement image before unloading
    // this one. Both images cannot safely own the same scene IDs and mouse lease.
    bool SupportsHotReload() const override { return false; }

    // [game thread]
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

        m_patrol.Advance(deltaTime);
        m_fireCooldown = std::max(0.0f, m_fireCooldown - deltaTime);
        m_hitMarkerRemaining = std::max(0.0f, m_hitMarkerRemaining - deltaTime);
        m_damageFlashRemaining = std::max(0.0f, m_damageFlashRemaining - deltaTime);
        m_currentSpread = std::max(0.0f, m_currentSpread - kSpreadRecoveryPerSecond * deltaTime);

        if (m_reloadRemaining > 0.0f)
        {
            m_reloadRemaining = std::max(0.0f, m_reloadRemaining - clockDeltaTime);
            if (m_reloadRemaining == 0.0f)
            {
                FinishReload();
            }
        }

        if (!m_player.alive)
        {
            m_respawnRemaining = std::max(0.0f, m_respawnRemaining - clockDeltaTime);
            if (m_respawnRemaining == 0.0f)
            {
                Respawn();
            }
        }
        else
        {
            UpdateJumpPhysics(deltaTime);
        }

        UpdateRuntimeInput(deltaTime);
        SyncRuntimeVisualState();
    }

    // [render thread; currently the runtime's main/game thread]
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
            m_scene->RenderSession(m_session, m_cameraEntity);
            if (touring)
            {
                m_scene->SetTransform(m_session, m_cameraEntity, saved);
            }
        }
    }

    // [game thread]
    void OnResize(int width, int height) override
    {
        if (width <= 0 || height <= 0)
        {
            return;
        }

        if (m_scene)
        {
            m_scene->ResizeViewport(m_session, width, height);
            m_hud.Resize(static_cast<float>(width), static_cast<float>(height));
            if (m_scene->IsSessionActive(m_session) && m_context->GetGraphics())
            {
                PlaceHud();
            }
        }
    }

    void OnPause() override
    {
        if (m_scene && m_scene->IsSessionActive(m_session) && m_context->GetInput() && m_scene->IsMouseCaptured())
        {
            m_scene->SetMouseCaptured(false);
        }
        m_mouseWasCaptured = false;
        m_suppressFireUntilMouseReleased = true;
    }

    void OnImGui() override
    {
#if defined(SPARK_HAS_IMGUI) && __has_include(<imgui.h>)
        if (!m_scene || !m_scene->IsSessionActive(m_session) || ImGui::GetCurrentContext() == nullptr)
        {
            return;
        }
        RenderTacticalOverlay();
#endif
    }

    [[nodiscard]] bool CanFire() const
    {
        return m_player.alive && !m_target.destroyed && m_fireCooldown <= 0.0f && m_reloadRemaining <= 0.0f &&
               m_weapon.magazine > 0;
    }

    [[nodiscard]] bool CanReload() const
    {
        return m_player.alive && m_reloadRemaining <= 0.0f && m_weapon.magazine < kMagazineCapacity &&
               m_weapon.reserve > 0;
    }

    // A miss also consumes ammunition and starts the fire cooldown.
    bool TryFire(bool hitTarget = true)
    {
        if (!CanFire())
        {
            return false;
        }

        --m_weapon.magazine;
        m_fireCooldown = m_weapon.fireInterval;
        m_shotCue.Play(m_scene, m_session, .72f);
        m_currentSpread = std::min(kMaxSpread, m_currentSpread + kSpreadPerShot);
        if (!hitTarget)
        {
            return true;
        }

        m_hitMarkerRemaining = kHitMarkerDuration;
        m_target.health = std::max(0.0f, m_target.health - m_weapon.damage);
        if (m_target.health == 0.0f)
        {
            m_target.destroyed = true;
            ++m_player.kills;
            m_roundWon = true;
        }
        return true;
    }

    bool BeginReload()
    {
        if (!CanReload())
        {
            return false;
        }
        m_reloadRemaining = m_weapon.reloadDuration;
        m_reloadCue.Play(m_scene, m_session, .58f);
        return true;
    }

    // Executes a jump immediately when grounded or inside the coyote-time grace
    // window; otherwise buffers the jump request so landing triggers it cleanly.
    bool TryJump()
    {
        if (!m_player.alive)
        {
            return false;
        }
        if (m_grounded || m_coyoteRemaining > 0.0f)
        {
            m_grounded = false;
            m_coyoteRemaining = 0.0f;
            m_jumpBufferRemaining = 0.0f;
            m_verticalVelocity = kJumpSpeed;
            return true;
        }
        m_jumpBufferRemaining = kJumpBufferSeconds;
        return false;
    }

    void DamagePlayer(float amount)
    {
        if (!m_player.alive || !std::isfinite(amount) || amount <= 0.0f)
        {
            return;
        }
        m_player.health = std::max(0.0f, m_player.health - amount);
        m_damageFlashRemaining = kDamageFlashDuration;
        if (m_player.health == 0.0f)
        {
            m_player.alive = false;
            ++m_player.deaths;
            m_respawnRemaining = kRespawnDelay;
            m_planarVelocity = {};
            m_verticalVelocity = 0.0f;
            m_jumpBufferRemaining = 0.0f;
        }
    }

    void ResetRound()
    {
        m_player = {};
        m_target = {};
        m_weapon = {};
        m_fireCooldown = 0.0f;
        m_reloadRemaining = 0.0f;
        m_respawnRemaining = 0.0f;
        m_hitMarkerRemaining = 0.0f;
        m_damageFlashRemaining = 0.0f;
        m_currentSpread = 0.0f;
        m_planarVelocity = {};
        m_floorHeight = 0.0f;
        m_verticalOffset = 0.0f;
        m_verticalVelocity = 0.0f;
        m_coyoteRemaining = kCoyoteTimeSeconds;
        m_jumpBufferRemaining = 0.0f;
        m_grounded = true;
        m_roundWon = false;
        m_patrol.Rewind();
        RestoreSpawnState();
        SyncRuntimeVisualState();
    }

    [[nodiscard]] const FPSStarterPlayerState& GetPlayerState() const { return m_player; }
    [[nodiscard]] const FPSStarterTargetState& GetTargetState() const { return m_target; }
    [[nodiscard]] const FPSStarterWeaponState& GetWeaponState() const { return m_weapon; }
    [[nodiscard]] float GetReloadRemaining() const { return m_reloadRemaining; }
    [[nodiscard]] float GetRespawnRemaining() const { return m_respawnRemaining; }
    [[nodiscard]] float GetHitMarkerRemaining() const { return m_hitMarkerRemaining; }
    [[nodiscard]] float GetDamageFlashRemaining() const { return m_damageFlashRemaining; }
    [[nodiscard]] float GetCurrentSpread() const { return m_currentSpread; }
    [[nodiscard]] float GetVerticalOffset() const { return m_verticalOffset; }
    [[nodiscard]] bool IsGrounded() const { return m_grounded; }
    [[nodiscard]] bool HasWonRound() const { return m_roundWon; }
    [[nodiscard]] bool IsTargetUnderCrosshair() const { return IsTargetInCrosshair(); }
    [[nodiscard]] float GetCameraYawDegrees() const { return m_yawDegrees; }
    [[nodiscard]] float GetCameraPitchDegrees() const { return m_pitchDegrees; }
    [[nodiscard]] bool IsControlsLegendVisible() const { return m_controlsLegendVisible; }
    void SetControlsLegendVisible(bool visible) { m_controlsLegendVisible = visible; }
    void ToggleControlsLegend() { m_controlsLegendVisible = !m_controlsLegendVisible; }

    [[nodiscard]] std::string FormatHudSummary() const
    {
        if (const auto* view = GetShowcaseView())
        {
            return std::string(view->name) + " | " + std::string(GetShowcase().sky) + " | F2";
        }
        char buf[192];
        std::snprintf(buf, sizeof(buf), "FPSStarter | HP: %.0f | Ammo: %u/%u | Target: %.0f%% | Kills: %u | %s",
                      m_player.health, m_weapon.magazine, m_weapon.reserve, m_target.health, m_player.kills,
                      m_roundWon ? "Round Won" : (m_reloadRemaining > 0.0f ? "Reloading" : "Active"));
        return buf;
    }

    // Deterministic helpers are public so the template's control contract can
    // be tested without constructing a platform window or synthesizing OS input.
    [[nodiscard]] static float ClampPitch(float pitchDegrees)
    {
        if (!std::isfinite(pitchDegrees))
        {
            return 0.0f;
        }
        return std::clamp(pitchDegrees, -89.0f, 89.0f);
    }

    [[nodiscard]] static FPSStarterCaptureTransition ComputeCaptureTransition(bool mouseCaptured, bool mouseWasCaptured,
                                                                              bool leftMouseDown, bool leftMouseWasDown,
                                                                              bool escapeDown, bool escapeWasDown,
                                                                              bool suppressFire)
    {
        bool desiredCapture = mouseCaptured;
        if (mouseCaptured && !mouseWasCaptured && leftMouseDown)
        {
            suppressFire = true;
        }

        const bool escapePressed = escapeDown && !escapeWasDown;
        const bool leftMousePressed = leftMouseDown && !leftMouseWasDown;
        if (escapePressed)
        {
            desiredCapture = false;
            suppressFire = true;
        }
        else if (!mouseCaptured && leftMousePressed)
        {
            desiredCapture = true;
            suppressFire = true;
        }

        if (!leftMouseDown)
        {
            suppressFire = false;
        }
        return {desiredCapture != mouseCaptured, desiredCapture, suppressFire};
    }

    [[nodiscard]] static DirectX::XMFLOAT3 ComputePlanarMovement(float forwardAxis, float rightAxis, float yawDegrees,
                                                                 float speed, float deltaTime)
    {
        if (!std::isfinite(forwardAxis) || !std::isfinite(rightAxis) || !std::isfinite(yawDegrees) ||
            !std::isfinite(speed) || !std::isfinite(deltaTime) || deltaTime <= 0.0f || speed <= 0.0f)
        {
            return {};
        }

        const float magnitude = std::sqrt(forwardAxis * forwardAxis + rightAxis * rightAxis);
        if (magnitude > 1.0f)
        {
            forwardAxis /= magnitude;
            rightAxis /= magnitude;
        }

        const float yaw = DegreesToRadians(yawDegrees);
        const float sinYaw = std::sin(yaw);
        const float cosYaw = std::cos(yaw);
        const float distance = speed * deltaTime;
        return {(sinYaw * forwardAxis + cosYaw * rightAxis) * distance, 0.0f,
                (cosYaw * forwardAxis - sinYaw * rightAxis) * distance};
    }

    // Quake/Titanfall-inspired frame-rate-independent planar acceleration & ground friction.
    [[nodiscard]] static DirectX::XMFLOAT3 ComputeAcceleratedPlanarVelocity(const DirectX::XMFLOAT3& currentVelocity,
                                                                            float forwardAxis, float rightAxis,
                                                                            float yawDegrees, float maxSpeed,
                                                                            float accelRate, float frictionRate,
                                                                            bool grounded, float deltaTime)
    {
        if (!std::isfinite(forwardAxis) || !std::isfinite(rightAxis) || !std::isfinite(yawDegrees) ||
            !std::isfinite(maxSpeed) || !std::isfinite(deltaTime) || deltaTime <= 0.0f || maxSpeed <= 0.0f)
        {
            return currentVelocity;
        }

        DirectX::XMFLOAT3 vel = {currentVelocity.x, 0.0f, currentVelocity.z};
        const float speed = std::sqrt(vel.x * vel.x + vel.z * vel.z);
        if (grounded && speed > 1.0e-4f && frictionRate > 0.0f)
        {
            const float drop = speed * frictionRate * deltaTime;
            const float newSpeed = std::max(0.0f, speed - drop);
            vel.x *= (newSpeed / speed);
            vel.z *= (newSpeed / speed);
        }

        float wishMag = std::sqrt(forwardAxis * forwardAxis + rightAxis * rightAxis);
        if (wishMag <= 1.0e-4f)
        {
            return vel;
        }
        if (wishMag > 1.0f)
        {
            forwardAxis /= wishMag;
            rightAxis /= wishMag;
            wishMag = 1.0f;
        }

        const float yaw = DegreesToRadians(yawDegrees);
        const float wishDirX = std::sin(yaw) * forwardAxis + std::cos(yaw) * rightAxis;
        const float wishDirZ = std::cos(yaw) * forwardAxis - std::sin(yaw) * rightAxis;
        const float wishSpeed = maxSpeed * wishMag;

        const float currentProj = vel.x * wishDirX + vel.z * wishDirZ;
        const float addSpeed = wishSpeed - currentProj;
        if (addSpeed > 0.0f)
        {
            const float accelSpeed = std::min(addSpeed, std::max(0.0f, accelRate) * wishSpeed * deltaTime);
            vel.x += accelSpeed * wishDirX;
            vel.z += accelSpeed * wishDirZ;
        }
        return vel;
    }

    [[nodiscard]] static bool RayIntersectsAabb(const DirectX::XMFLOAT3& origin, const DirectX::XMFLOAT3& direction,
                                                const DirectX::XMFLOAT3& boundsMin, const DirectX::XMFLOAT3& boundsMax)
    {
        float tMin = 0.0f;
        float tMax = std::numeric_limits<float>::max();
        const float origins[3] = {origin.x, origin.y, origin.z};
        const float directions[3] = {direction.x, direction.y, direction.z};
        const float minimums[3] = {boundsMin.x, boundsMin.y, boundsMin.z};
        const float maximums[3] = {boundsMax.x, boundsMax.y, boundsMax.z};

        for (int axis = 0; axis < 3; ++axis)
        {
            if (std::abs(directions[axis]) < 1.0e-6f)
            {
                if (origins[axis] < minimums[axis] || origins[axis] > maximums[axis])
                {
                    return false;
                }
                continue;
            }
            float nearT = (minimums[axis] - origins[axis]) / directions[axis];
            float farT = (maximums[axis] - origins[axis]) / directions[axis];
            if (nearT > farT)
            {
                std::swap(nearT, farT);
            }
            tMin = std::max(tMin, nearT);
            tMax = std::min(tMax, farT);
            if (tMin > tMax)
            {
                return false;
            }
        }
        return tMax >= 0.0f;
    }

  private:
    // Audio names live in a host-wide table. Only retain a key after this session loads its own file.
    struct WeaponCue
    {
        std::string key;

        void Load(Spark::ITemplateSceneService& scene, const std::string& name, const std::filesystem::path& path)
        {
            std::error_code ec;
            if (!std::filesystem::is_regular_file(path, ec))
            {
                return;
            }
            const auto file = path.generic_u8string();
            if (scene.LoadSoundCue(name, {reinterpret_cast<const char*>(file.data()), file.size()}))
            {
                key = name;
            }
        }

        void Play(Spark::ITemplateSceneService* scene, Spark::TemplateSceneSessionId session, float volume) const
        {
            if (!key.empty() && scene && scene->IsSessionActive(session))
            {
                scene->PlaySoundEffect(key, volume, 1.f);
            }
        }

        void Unload(Spark::ITemplateSceneService& scene)
        {
            if (!key.empty())
            {
                scene.UnloadSoundCue(key);
                key.clear();
            }
        }
    };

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

    bool LoadScene()
    {
        for (const char* candidate : {"Startup.sparkscene", "Scenes/Arena.sparkscene"})
        {
            m_session = m_scene->OpenSession("FPSStarter");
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
        m_playerEntity = m_scene->FindEntity(m_session, "Player");
        m_targetEntity = m_scene->FindEntity(m_session, "Damageable Target");
        return ReadGameplayLayout();
    }

    void ApplySceneEdits()
    {
        if (!ReadGameplayLayout())
        {
            return;
        }
        m_range.Bind(*m_scene, m_session, &m_bindings);
        if (m_bindings.Turned(m_cameraEntity))
        {
            m_yawDegrees = m_cameraSpawnYawDegrees;
            m_pitchDegrees = m_cameraSpawnPitchDegrees;
        }
        if (m_bindings.Moved(m_playerEntity))
        {
            m_planarVelocity = {};
            m_floorHeight = m_range.Floor({m_playerSpawn.posX, m_playerSpawn.posZ});
            m_verticalOffset = m_floorHeight;
            m_verticalVelocity = 0.0f;
            m_grounded = true;
        }
    }

    bool ReadGameplayLayout()
    {
        Spark::TemplateTransform camera{};
        if (!m_bindings.Read(m_cameraEntity, camera) || !IsValidPose(camera) ||
            !m_scene->HasCamera(m_session, m_cameraEntity) ||
            !m_bindings.Read(m_playerEntity, m_playerSpawn) ||
            !m_scene->HasCharacterController(m_session, m_playerEntity) ||
            !m_bindings.Read(m_targetEntity, m_targetSpawn) ||
            !m_scene->HasMeshRenderer(m_session, m_targetEntity))
        {
            return false;
        }
        m_cameraSpawnYawDegrees = camera.rotY;
        m_cameraSpawnPitchDegrees = ClampPitch(-camera.rotX);
        return true;
    }

    static constexpr Spark::TemplateEntityId kInvalidEntity = Spark::InvalidTemplateEntity;
    static constexpr uint32_t kMagazineCapacity = Breakwater::RangeHud::kCapacity;
    static constexpr float kRespawnDelay = 2.0f;
    static constexpr float kEyeHeight = 0.7f;
    static constexpr float kMouseSensitivity = 0.12f;
    static constexpr float kPi = 3.14159265358979323846f;
    static constexpr float kGroundAccel = 14.0f;
    static constexpr float kAirAccel = 4.5f;
    static constexpr float kGroundFriction = 10.0f;
    static constexpr float kJumpSpeed = 5.2f;
    static constexpr float kGravity = 16.0f;
    static constexpr float kCoyoteTimeSeconds = 0.12f;
    static constexpr float kJumpBufferSeconds = 0.12f;
    static constexpr float kHitMarkerDuration = 0.22f;
    static constexpr float kDamageFlashDuration = 0.30f;
    static constexpr float kSpreadPerShot = 0.22f;
    static constexpr float kMaxSpread = 1.0f;
    static constexpr float kSpreadRecoveryPerSecond = 3.2f;

    [[nodiscard]] static float DegreesToRadians(float degrees) { return degrees * (kPi / 180.0f); }

    [[nodiscard]] static DirectX::XMFLOAT3 CameraForward(float yawDegrees, float pitchDegrees)
    {
        const float yaw = DegreesToRadians(yawDegrees);
        const float pitch = DegreesToRadians(pitchDegrees);
        const float cosPitch = std::cos(pitch);
        return {std::sin(yaw) * cosPitch, std::sin(pitch), std::cos(yaw) * cosPitch};
    }

    void UpdateJumpPhysics(float deltaTime)
    {
        if (m_grounded)
        {
            m_coyoteRemaining = kCoyoteTimeSeconds;
        }
        else
        {
            m_coyoteRemaining = std::max(0.0f, m_coyoteRemaining - deltaTime);
        }

        if (m_jumpBufferRemaining > 0.0f)
        {
            m_jumpBufferRemaining = std::max(0.0f, m_jumpBufferRemaining - deltaTime);
            if (m_grounded)
            {
                m_grounded = false;
                m_coyoteRemaining = 0.0f;
                m_jumpBufferRemaining = 0.0f;
                m_verticalVelocity = kJumpSpeed;
            }
        }

        if (!m_grounded)
        {
            m_verticalVelocity -= kGravity * deltaTime;
            m_verticalOffset += m_verticalVelocity * deltaTime;
            if (m_verticalOffset <= m_floorHeight && m_verticalVelocity <= 0.0f)
            {
                m_verticalOffset = m_floorHeight;
                m_verticalVelocity = 0.0f;
                m_grounded = true;
                m_coyoteRemaining = kCoyoteTimeSeconds;
            }
        }
    }

    void UpdateRuntimeInput(float deltaTime)
    {
        if (!m_scene || !m_context->GetInput() || !m_scene->IsSessionActive(m_session))
        {
            return;
        }

        const bool leftMouseDown = m_scene->IsMouseButtonDown(0);
        bool mouseCaptured = m_scene->IsMouseCaptured();

        const bool resetDown = m_scene->IsKeyDown(Spark::TemplateKey::Return);
        if (resetDown && !m_resetHeld)
        {
            ResetRound();
        }
        m_resetHeld = resetDown;

        const bool captureToggleDown = m_scene->IsKeyDown(Spark::TemplateKey::Escape);
        const FPSStarterCaptureTransition capture =
            ComputeCaptureTransition(mouseCaptured, m_mouseWasCaptured, leftMouseDown, m_leftMouseHeld,
                                     captureToggleDown, m_captureToggleHeld, m_suppressFireUntilMouseReleased);
        if (capture.captureChanged)
        {
            m_scene->SetMouseCaptured(capture.captureMouse);
        }
        mouseCaptured = m_scene->IsMouseCaptured();
        m_suppressFireUntilMouseReleased = capture.suppressFire;
        m_captureToggleHeld = captureToggleDown;

        const bool reloadDown = m_scene->IsKeyDown('R');
        if (reloadDown && !m_reloadHeld)
        {
            BeginReload();
        }
        m_reloadHeld = reloadDown;

        const bool jumpDown = m_scene->IsKeyDown(Spark::TemplateKey::Space);
        if (jumpDown && !m_jumpHeld)
        {
            TryJump();
        }
        m_jumpHeld = jumpDown;

        const bool legendDown = m_scene->IsKeyDown(Spark::TemplateKey::F1);
        if (legendDown && !m_controlsLegendHeld)
        {
            ToggleControlsLegend();
        }
        m_controlsLegendHeld = legendDown;

        if (m_player.alive)
        {
            if (mouseCaptured)
            {
                int dx = 0;
                int dy = 0;
                m_scene->GetMouseDelta(dx, dy);
                m_yawDegrees += static_cast<float>(dx) * kMouseSensitivity;
                m_pitchDegrees = ClampPitch(m_pitchDegrees - static_cast<float>(dy) * kMouseSensitivity);
            }

            float forwardAxis = 0.0f;
            float rightAxis = 0.0f;
            if (m_scene->IsKeyDown('W'))
            {
                forwardAxis += 1.0f;
            }
            if (m_scene->IsKeyDown('S'))
            {
                forwardAxis -= 1.0f;
            }
            if (m_scene->IsKeyDown('D'))
            {
                rightAxis += 1.0f;
            }
            if (m_scene->IsKeyDown('A'))
            {
                rightAxis -= 1.0f;
            }

            Spark::TemplateTransform player{};
            if (m_scene->GetTransform(m_session, m_playerEntity, player))
            {
                float speed = 5.0f;
                m_scene->GetCharacterMoveSpeed(m_session, m_playerEntity, speed);
                const float accel = m_grounded ? kGroundAccel : kAirAccel;
                m_planarVelocity =
                    ComputeAcceleratedPlanarVelocity(m_planarVelocity, forwardAxis, rightAxis, m_yawDegrees, speed,
                                                     accel, kGroundFriction, m_grounded, deltaTime);
                Spark::TemplateTransform target{};
                const bool live = !m_target.destroyed && m_scene->GetTransform(m_session, m_targetEntity, target);
                Breakwater::Point velocity{m_planarVelocity.x, m_planarVelocity.z};
                const auto next =
                    m_range.Move({player.posX, player.posZ}, velocity, deltaTime, live ? &target : nullptr);
                player.posX = next.x;
                player.posZ = next.z;
                m_planarVelocity.x = velocity.x;
                m_planarVelocity.z = velocity.z;
                // Step onto the 16 cm deck. Walking off it starts a real fall and preserves coyote time.
                const float floor = m_range.Floor(next);
                if (m_grounded && floor < m_floorHeight)
                {
                    m_grounded = false;
                }
                m_floorHeight = floor;
                if (m_grounded || m_verticalOffset < floor)
                {
                    m_verticalOffset = floor;
                    if (m_verticalVelocity <= 0.0f)
                    {
                        m_verticalVelocity = 0.0f;
                        m_grounded = true;
                    }
                }
                player.posY = m_playerSpawn.posY + m_verticalOffset;
                player.rotY = m_yawDegrees;
                m_bindings.Write(m_playerEntity, player);
            }
        }

        if (mouseCaptured && leftMouseDown && !m_suppressFireUntilMouseReleased)
        {
            // Resolve the shot against this frame's pose, before updating the HUD.
            UpdateCamera();
            TryFire(IsTargetInCrosshair());
        }
        m_leftMouseHeld = leftMouseDown;
        m_mouseWasCaptured = mouseCaptured;
    }

    void UpdateCamera()
    {
        Spark::TemplateTransform player{};
        Spark::TemplateTransform camera{};
        if (!m_scene->GetTransform(m_session, m_playerEntity, player) ||
            !m_scene->GetTransform(m_session, m_cameraEntity, camera))
        {
            return;
        }
        camera.posX = player.posX;
        camera.posY = player.posY + kEyeHeight;
        camera.posZ = player.posZ;
        // Positive camera X rotation pitches down. Gameplay pitch is positive up.
        camera.rotX = -m_pitchDegrees;
        camera.rotY = m_yawDegrees;
        camera.rotZ = 0.0f;
        m_bindings.Write(m_cameraEntity, camera);
    }

    void PlaceHud()
    {
        const bool touring = GetShowcaseView() != nullptr;
        // The marker lasts 220 ms, longer than the 200 ms lockout. A new miss must not borrow
        // the preceding hit's amber tail when the shooter fires at the first legal instant.
        const bool confirmed = m_hitMarkerRemaining > m_fireCooldown;
        const Breakwater::CarbineState state{m_hud.Aspect(),
                                             static_cast<float>(m_weapon.magazine) / kMagazineCapacity,
                                             m_fireCooldown / m_weapon.fireInterval,
                                             m_reloadRemaining / m_weapon.reloadDuration,
                                             confirmed,
                                             m_player.alive && !touring};
        const bool equipped = m_carbine.Update(*m_scene, m_session, m_cameraEntity, state);
        if (!touring)
        {
            m_hud.Update(*m_scene, m_session, m_cameraEntity, m_weapon.magazine, m_weapon.reserve,
                         m_target.destroyed ? 0.0f : m_target.health, m_reloadRemaining > 0.0f, equipped,
                         m_player.alive);
        }
    }

    [[nodiscard]] bool IsTargetInCrosshair() const
    {
        Spark::TemplateTransform camera{};
        Spark::TemplateTransform target{};
        if (!m_scene || m_target.destroyed || !m_scene->GetTransform(m_session, m_cameraEntity, camera) ||
            !m_scene->GetTransform(m_session, m_targetEntity, target))
        {
            return false;
        }
        const auto forward = CameraForward(m_yawDegrees, m_pitchDegrees);
        return m_range.SeesTarget({camera.posX, camera.posY, camera.posZ}, {forward.x, forward.y, forward.z}, target);
    }

    void SyncRuntimeVisualState()
    {
        if (!m_scene || !m_scene->IsSessionActive(m_session))
        {
            return;
        }
        UpdateCamera();
        m_scene->SetEntityVisible(m_session, m_targetEntity, !m_target.destroyed);
        if (m_context->GetGraphics())
        {
            const float hit = m_hitMarkerRemaining > m_fireCooldown ? m_hitMarkerRemaining / kHitMarkerDuration : 0.f;
            m_patrol.Pose(*m_scene, m_session, m_targetEntity, hit, m_roundWon);
            PlaceHud();
        }
    }

    void RestoreSpawnState()
    {
        if (!m_scene || !m_scene->IsSessionActive(m_session) || !m_hasSpawnState)
        {
            return;
        }
        m_bindings.Write(m_playerEntity, m_playerSpawn);
        m_bindings.Write(m_targetEntity, m_targetSpawn);
        m_yawDegrees = m_cameraSpawnYawDegrees;
        m_pitchDegrees = m_cameraSpawnPitchDegrees;
    }

    void FinishReload()
    {
        const uint32_t needed = kMagazineCapacity - m_weapon.magazine;
        const uint32_t transferred = std::min(needed, m_weapon.reserve);
        m_weapon.magazine += transferred;
        m_weapon.reserve -= transferred;
    }

    void Respawn()
    {
        m_player.health = 100.0f;
        m_player.alive = true;
        m_weapon.magazine = kMagazineCapacity;
        m_planarVelocity = {};
        m_floorHeight = 0.0f;
        m_verticalOffset = 0.0f;
        m_verticalVelocity = 0.0f;
        m_grounded = true;
        m_coyoteRemaining = kCoyoteTimeSeconds;
        Spark::TemplateTransform player{};
        if (m_hasSpawnState && m_scene->GetTransform(m_session, m_playerEntity, player))
        {
            player.posX = m_playerSpawn.posX;
            player.posY = m_playerSpawn.posY;
            player.posZ = m_playerSpawn.posZ;
            m_bindings.Write(m_playerEntity, player);
        }
    }

    void ResetEntityHandles()
    {
        m_cameraEntity = m_playerEntity = m_targetEntity = kInvalidEntity;
        m_hud = {};
        m_carbine = {};
        m_patrol = {};
    }

#if defined(SPARK_HAS_IMGUI) && __has_include(<imgui.h>)
    void RenderTacticalOverlay()
    {
        using Spark::Templates::Hud::ApplyAlpha;
        using Spark::Ui::Sdk::HudFontBold;

        auto palette = Spark::Templates::Hud::CurrentPalette();
        if (Spark::Ui::Sdk::Runtime())
        {
            const auto tint = [](ImU32 color)
            {
                const auto rgba = ImGui::ColorConvertU32ToFloat4(color);
                return Spark::TemplateColorRgba{rgba.x, rgba.y, rgba.z, 1.0f};
            };
            m_hud.SetAccents(tint(palette.info), tint(palette.error), tint(palette.warn));
        }
        const auto px = [&palette](float logical) { return palette.Px(logical); };

        const ImGuiViewport* vp = ImGui::GetMainViewport();
        if (!vp || vp->Size.x <= 0.0f || vp->Size.y <= 0.0f)
        {
            return;
        }

        palette.scale = std::min({palette.scale, vp->Size.x / 320.0f, vp->Size.y / 450.0f});
        ImDrawList* dl = ImGui::GetBackgroundDrawList();
        if (!dl)
        {
            return;
        }

        const ImVec2 center(vp->Pos.x + vp->Size.x * 0.5f, vp->Pos.y + vp->Size.y * 0.5f);
        const float gap = px(5.0f + m_currentSpread * 12.0f);
        const float arm = px(9.0f);
        const float thick = px(2.0f);
        const ImU32 reticleCol = IsTargetInCrosshair() ? palette.accent : palette.text;

        dl->AddLine(ImVec2(center.x - gap - arm, center.y), ImVec2(center.x - gap, center.y), reticleCol, thick);
        dl->AddLine(ImVec2(center.x + gap, center.y), ImVec2(center.x + gap + arm, center.y), reticleCol, thick);
        dl->AddLine(ImVec2(center.x, center.y - gap - arm), ImVec2(center.x, center.y - gap), reticleCol, thick);
        dl->AddLine(ImVec2(center.x, center.y + gap), ImVec2(center.x, center.y + gap + arm), reticleCol, thick);

        if (m_hitMarkerRemaining > 0.0f)
        {
            const float hitAlpha = std::clamp(m_hitMarkerRemaining / kHitMarkerDuration, 0.0f, 1.0f);
            const ImU32 hitCol = ApplyAlpha(palette.accent, hitAlpha);
            const float inner = px(5.0f);
            const float outer = px(12.0f);
            dl->AddLine(ImVec2(center.x - outer, center.y - outer), ImVec2(center.x - inner, center.y - inner), hitCol,
                        thick);
            dl->AddLine(ImVec2(center.x + inner, center.y - inner), ImVec2(center.x + outer, center.y - outer), hitCol,
                        thick);
            dl->AddLine(ImVec2(center.x - outer, center.y + outer), ImVec2(center.x - inner, center.y + inner), hitCol,
                        thick);
            dl->AddLine(ImVec2(center.x + inner, center.y + inner), ImVec2(center.x + outer, center.y + outer), hitCol,
                        thick);
        }

        // Supplement the native gauges without covering the weapon or repeating a banner over the aim lane.
        Breakwater::HudFrame frame;
        frame.Resize(vp->Size.x, vp->Size.y);
        const float unit = vp->Size.y / frame.height;
        const ImVec2 minPos(vp->Pos.x + frame.AmmoLeft() * unit, vp->Pos.y + (frame.AmmoTop() - 34.0f) * unit);
        const ImVec2 maxPos(minPos.x + frame.kCardWidth * unit, minPos.y + 28.0f * unit);
        auto strip = palette;
        strip.scale = unit;
        const bool exhausted = m_weapon.reserve == 0 && m_weapon.magazine == 0;
        const ImU32 accent = m_roundWon                 ? palette.success
                             : exhausted                ? palette.error
                             : m_reloadRemaining > 0.0f ? palette.warn
                                                        : palette.info;
        Spark::Templates::Hud::DrawCard(dl, strip, minPos, maxPos, accent);
        char label[64];
        if (m_roundWon || exhausted)
        {
            std::snprintf(label, sizeof(label), "[ENTER] RESET ROUND");
        }
        else
            std::snprintf(label, sizeof(label), "%u / %u   %s", m_weapon.magazine, m_weapon.reserve,
                          m_reloadRemaining > 0.0f ? "RELOADING" : "TRAINING RIFLE");
        dl->AddText(HudFontBold(), 13.0f * unit, ImVec2(minPos.x + 12.0f * unit, minPos.y + 7.0f * unit), accent,
                    label);

        // In a narrow viewport put the controls under the top-left status card instead.
        ImGuiViewport controls;
        controls.Pos = vp->Pos;
        controls.Size = vp->Size;
        if (px(306.0f) > frame.AmmoLeft() * unit)
        {
            controls.Size.y = (frame.kMargin + frame.kCardHeight) * unit + px(m_controlsLegendVisible ? 200.0f : 66.0f);
        }
        Spark::Templates::Hud::DrawControlsLegend(dl, palette, &controls, "FPS CONTROLS [F1]",
                                                  {{"WASD", "Move"},
                                                   {"Space", "Jump"},
                                                   {"LMB", "Fire / Capture"},
                                                   {"R", "Reload"},
                                                   {"Enter", "Reset Round"},
                                                   {"F2", "Cycle Showcase"},
                                                   {"ESC", "Release Mouse"}},
                                                  m_controlsLegendVisible);
    }
#endif

    Spark::IEngineContext* m_context = nullptr; // non-owning
    std::size_t m_showcaseView = 0;
    float m_viewSeconds = 0.0f;
    ShowcasePropIds m_showcaseProps = kNoShowcaseProps;
    bool m_cueLoaded = false;
    Spark::TemplateEntityId m_badge = Spark::InvalidTemplateEntity;
    Spark::ITemplateSceneService* m_scene = nullptr;
    Spark::TemplateSceneBindings m_bindings;
    Spark::TemplateSceneSessionId m_session = Spark::InvalidTemplateSceneSession;
    Spark::TemplateTransform m_playerSpawn{};
    Spark::TemplateTransform m_targetSpawn{};

    FPSStarterPlayerState m_player;
    FPSStarterTargetState m_target;
    FPSStarterWeaponState m_weapon;
    DirectX::XMFLOAT3 m_planarVelocity{};
    float m_fireCooldown = 0.0f;
    float m_reloadRemaining = 0.0f;
    float m_respawnRemaining = 0.0f;
    float m_hitMarkerRemaining = 0.0f;
    float m_damageFlashRemaining = 0.0f;
    float m_currentSpread = 0.0f;
    Breakwater::Range m_range;
    float m_floorHeight = 0.0f;
    float m_verticalOffset = 0.0f;
    float m_verticalVelocity = 0.0f;
    float m_coyoteRemaining = kCoyoteTimeSeconds;
    float m_jumpBufferRemaining = 0.0f;
    float m_yawDegrees = 0.0f;
    float m_pitchDegrees = 0.0f;
    float m_cameraSpawnYawDegrees = 0.0f;
    float m_cameraSpawnPitchDegrees = 0.0f;
    bool m_grounded = true;
    bool m_roundWon = false;
    bool m_reloadHeld = false;
    bool m_resetHeld = false;
    bool m_captureToggleHeld = false;
    bool m_jumpHeld = false;
    bool m_leftMouseHeld = false;
    bool m_controlsLegendHeld = false;
    bool m_controlsLegendVisible = true;
    bool m_mouseWasCaptured = false;
    bool m_suppressFireUntilMouseReleased = false;
    bool m_hasSpawnState = false;

    Spark::TemplateEntityId m_cameraEntity = kInvalidEntity;
    Spark::TemplateEntityId m_playerEntity = kInvalidEntity;
    Spark::TemplateEntityId m_targetEntity = kInvalidEntity;
    Breakwater::RangeHud m_hud;
    Breakwater::Carbine m_carbine;
    Breakwater::Patrol m_patrol;
    WeaponCue m_shotCue;
    WeaponCue m_reloadCue;
};
