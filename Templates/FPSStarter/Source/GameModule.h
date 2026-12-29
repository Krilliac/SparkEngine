#pragma once

#include <Spark/ModuleLog.h>
#include <Spark/SparkSDK.h>

#include "Game/TemplateRuntime.h"

#ifdef SPARK_HAS_IMGUI
#include <Spark/UiTheme.h>
#include <imgui.h>
#endif

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <string>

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
            return true;

        if (!m_runtime.Load(
                context, "FPSStarter", {"Startup.sparkscene", "Scenes/Arena.sparkscene"},
                [this](const Spark::Templates::TemplateRuntimeScene& scene)
                {
                    m_cameraEntity = scene.Find("Main Camera");
                    m_playerEntity = scene.Find("Player");
                    m_targetEntity = scene.Find("Damageable Target");
                    const bool valid = scene.Get<Transform>(m_cameraEntity) && scene.Get<Camera>(m_cameraEntity) &&
                                       scene.Get<Transform>(m_playerEntity) &&
                                       scene.Get<CharacterControllerComponent>(m_playerEntity) &&
                                       scene.Get<Transform>(m_targetEntity) && scene.Get<MeshRenderer>(m_targetEntity);
                    if (!valid)
                    {
                        Spark::ModuleLog::Error(
                            m_context, "FPSStarter scene requires Main Camera, Player, and Damageable Target entities");
                    }
                    return valid;
                }))
        {
            ResetEntityHandles();
            Spark::ModuleLog::Bind(nullptr);
            m_context = nullptr;
            return false;
        }

        CaptureSpawnState();
        m_yawDegrees = m_cameraSpawnYawDegrees;
        m_pitchDegrees = m_cameraSpawnPitchDegrees;
        if (m_runtime.GetGraphics())
            CreateHud();

        InputManager* input = m_runtime.GetInput();
        if (input && m_runtime.GetGraphics())
            input->CaptureMouse(true);
        if (input)
        {
            m_mouseWasCaptured = input->IsMouseCaptured();
            m_leftMouseHeld = input->IsMouseButtonDown(0);
            m_suppressFireUntilMouseReleased = m_leftMouseHeld;
        }
        SyncRuntimeVisualState();
        return true;
    }

    // [game thread] Releases only state owned by this module.
    void OnUnload() override
    {
        if (InputManager* input = m_runtime.GetInput(); input && input->IsMouseCaptured())
            input->CaptureMouse(false);
        m_mouseWasCaptured = false;
        m_suppressFireUntilMouseReleased = true;
        m_runtime.Unload();
        ResetEntityHandles();
        m_hasSpawnState = false;
        m_cameraSpawnYawDegrees = 0.0f;
        m_cameraSpawnPitchDegrees = 0.0f;
        m_controlsLegendHeld = false;
        Spark::ModuleLog::Bind(nullptr);
        m_context = nullptr;
    }

    // The transactional loader initializes a replacement image before unloading
    // this one. Both images cannot safely own the same scene IDs and mouse lease.
    bool SupportsHotReload() const override { return false; }

    // [game thread]
    void OnUpdate(float deltaTime) override
    {
        if (!std::isfinite(deltaTime) || deltaTime <= 0.0f)
            return;

        m_fireCooldown = std::max(0.0f, m_fireCooldown - deltaTime);
        m_hitMarkerRemaining = std::max(0.0f, m_hitMarkerRemaining - deltaTime);
        m_damageFlashRemaining = std::max(0.0f, m_damageFlashRemaining - deltaTime);
        m_currentSpread = std::max(0.0f, m_currentSpread - kSpreadRecoveryPerSecond * deltaTime);

        if (m_reloadRemaining > 0.0f)
        {
            m_reloadRemaining = std::max(0.0f, m_reloadRemaining - deltaTime);
            if (m_reloadRemaining == 0.0f)
                FinishReload();
        }

        if (!m_player.alive)
        {
            m_respawnRemaining = std::max(0.0f, m_respawnRemaining - deltaTime);
            if (m_respawnRemaining == 0.0f)
                Respawn();
        }
        else
        {
            UpdateJumpPhysics(deltaTime);
        }

        if (m_runtime.IsActive() && m_runtime.GetInput())
            UpdateRuntimeInput(deltaTime);
    }

    // [render thread; currently the runtime's main/game thread]
    void OnRender() override { m_runtime.Render(m_cameraEntity); }

    // [game thread]
    void OnResize(int width, int height) override { m_runtime.Resize(width, height); }

    void OnPause() override
    {
        if (InputManager* input = m_runtime.GetInput(); input && input->IsMouseCaptured())
            input->CaptureMouse(false);
        m_mouseWasCaptured = false;
        m_suppressFireUntilMouseReleased = true;
    }

    void OnImGui() override
    {
#ifdef SPARK_HAS_IMGUI
        if (!m_runtime.IsActive() || ImGui::GetCurrentContext() == nullptr)
            return;
        RenderTacticalOverlay();
#endif
    }

    // Returns whether a shot was emitted. A miss still consumes ammunition and
    // starts the fire cooldown; hitTarget controls damage only.
    bool TryFire(bool hitTarget = true)
    {
        if (!m_player.alive || m_target.destroyed || m_fireCooldown > 0.0f || m_reloadRemaining > 0.0f ||
            m_weapon.magazine == 0)
            return false;

        --m_weapon.magazine;
        m_fireCooldown = m_weapon.fireInterval;
        m_currentSpread = std::min(kMaxSpread, m_currentSpread + kSpreadPerShot);
        if (!hitTarget)
            return true;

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
        if (!m_player.alive || m_reloadRemaining > 0.0f || m_weapon.magazine >= kMagazineCapacity ||
            m_weapon.reserve == 0)
            return false;
        m_reloadRemaining = m_weapon.reloadDuration;
        return true;
    }

    // Executes a jump immediately when grounded or inside the coyote-time grace
    // window; otherwise buffers the jump request so landing triggers it cleanly.
    bool TryJump()
    {
        if (!m_player.alive)
            return false;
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
            return;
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
        m_verticalOffset = 0.0f;
        m_verticalVelocity = 0.0f;
        m_coyoteRemaining = kCoyoteTimeSeconds;
        m_jumpBufferRemaining = 0.0f;
        m_grounded = true;
        m_roundWon = false;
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
            return 0.0f;
        return std::clamp(pitchDegrees, -89.0f, 89.0f);
    }

    [[nodiscard]] static FPSStarterCaptureTransition ComputeCaptureTransition(bool mouseCaptured, bool mouseWasCaptured,
                                                                              bool leftMouseDown, bool leftMouseWasDown,
                                                                              bool escapeDown, bool escapeWasDown,
                                                                              bool suppressFire)
    {
        bool desiredCapture = mouseCaptured;
        if (mouseCaptured && !mouseWasCaptured && leftMouseDown)
            suppressFire = true;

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
            suppressFire = false;
        return {desiredCapture != mouseCaptured, desiredCapture, suppressFire};
    }

    [[nodiscard]] static DirectX::XMFLOAT3 ComputePlanarMovement(float forwardAxis, float rightAxis, float yawDegrees,
                                                                 float speed, float deltaTime)
    {
        if (!std::isfinite(forwardAxis) || !std::isfinite(rightAxis) || !std::isfinite(yawDegrees) ||
            !std::isfinite(speed) || !std::isfinite(deltaTime) || deltaTime <= 0.0f || speed <= 0.0f)
            return {};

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
            return currentVelocity;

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
            return vel;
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
                    return false;
                continue;
            }
            float nearT = (minimums[axis] - origins[axis]) / directions[axis];
            float farT = (maximums[axis] - origins[axis]) / directions[axis];
            if (nearT > farT)
                std::swap(nearT, farT);
            tMin = std::max(tMin, nearT);
            tMax = std::min(tMax, farT);
            if (tMin > tMax)
                return false;
        }
        return tMax >= 0.0f;
    }

  private:
    static constexpr uint32_t kInvalidEntity = Spark::Templates::TemplateRuntimeScene::InvalidEntity;
    static constexpr uint32_t kMagazineCapacity = 8;
    static constexpr float kRespawnDelay = 2.0f;
    static constexpr float kEyeHeight = 0.7f;
    static constexpr float kMouseSensitivity = 0.12f;
    static constexpr float kPi = 3.14159265358979323846f;
    static constexpr float kRuntimeSheetCellUv = Spark::Templates::TemplateRuntimeScene::RuntimeSheetCellUv;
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
            if (m_verticalOffset <= 0.0f)
            {
                m_verticalOffset = 0.0f;
                m_verticalVelocity = 0.0f;
                m_grounded = true;
                m_coyoteRemaining = kCoyoteTimeSeconds;
            }
        }
    }

    uint32_t CreateHudSprite(const char* name, const DirectX::XMFLOAT4& sourceRect, const DirectX::XMFLOAT4& color,
                             bool useSheet)
    {
        const uint32_t rawEntity =
            m_runtime.CreateSprite(name, useSheet ? "Assets/fps_starter_runtime_sheet.png" : "", sourceRect, color);
        if (!useSheet)
        {
            if (SpriteRenderer* sprite = m_runtime.Get<SpriteRenderer>(rawEntity))
            {
                sprite->textureWidth = 100;
                sprite->textureHeight = 100;
                sprite->pixelsPerUnit = 100.0f;
            }
        }
        return rawEntity;
    }

    void CreateHud()
    {
        // These cells mirror Assets/runtime_sheet.json's locked version-1 3x3 grid.
        m_hudCrosshair =
            CreateHudSprite("FPS HUD Crosshair", {2.0f * kRuntimeSheetCellUv, 0.0f, 1.0f, kRuntimeSheetCellUv},
                            {1.0f, 1.0f, 1.0f, 0.95f}, true);
        m_hudWeapon = CreateHudSprite("FPS HUD Weapon", {0.0f, 0.0f, kRuntimeSheetCellUv, kRuntimeSheetCellUv},
                                      {1.0f, 1.0f, 1.0f, 0.9f}, true);
        m_hudReload = CreateHudSprite(
            "FPS HUD Reload",
            {kRuntimeSheetCellUv, kRuntimeSheetCellUv, 2.0f * kRuntimeSheetCellUv, 2.0f * kRuntimeSheetCellUv},
            {1.0f, 1.0f, 1.0f, 0.95f}, true);
        m_hudAmmoBackground =
            CreateHudSprite("FPS HUD Ammo Background", {0.0f, 0.0f, 1.0f, 1.0f}, {0.02f, 0.04f, 0.07f, 0.82f}, false);
        m_hudAmmoFill =
            CreateHudSprite("FPS HUD Ammo Fill", {0.0f, 0.0f, 1.0f, 1.0f}, {0.1f, 0.8f, 1.0f, 0.95f}, false);
        m_hudTargetBackground =
            CreateHudSprite("FPS HUD Target Background", {0.0f, 0.0f, 1.0f, 1.0f}, {0.08f, 0.02f, 0.02f, 0.82f}, false);
        m_hudTargetFill =
            CreateHudSprite("FPS HUD Target Fill", {0.0f, 0.0f, 1.0f, 1.0f}, {1.0f, 0.25f, 0.08f, 0.95f}, false);
    }

    void UpdateRuntimeInput(float deltaTime)
    {
        InputManager* input = m_runtime.GetInput();
        if (!input)
            return;

        const bool leftMouseDown = input->IsMouseButtonDown(0);
        bool mouseCaptured = input->IsMouseCaptured();

        const bool resetDown = input->IsKeyDown(VK_RETURN);
        if (resetDown && !m_resetHeld)
            ResetRound();
        m_resetHeld = resetDown;

        const bool captureToggleDown = input->IsKeyDown(VK_ESCAPE);
        const FPSStarterCaptureTransition capture =
            ComputeCaptureTransition(mouseCaptured, m_mouseWasCaptured, leftMouseDown, m_leftMouseHeld,
                                     captureToggleDown, m_captureToggleHeld, m_suppressFireUntilMouseReleased);
        if (capture.captureChanged)
            input->CaptureMouse(capture.captureMouse);
        mouseCaptured = input->IsMouseCaptured();
        m_suppressFireUntilMouseReleased = capture.suppressFire;
        m_captureToggleHeld = captureToggleDown;

        const bool reloadDown = input->IsKeyDown('R');
        if (reloadDown && !m_reloadHeld)
            BeginReload();
        m_reloadHeld = reloadDown;

        const bool jumpDown = input->IsKeyDown(VK_SPACE);
        if (jumpDown && !m_jumpHeld)
            TryJump();
        m_jumpHeld = jumpDown;

        const bool legendDown = input->IsKeyDown(VK_F1);
        if (legendDown && !m_controlsLegendHeld)
            ToggleControlsLegend();
        m_controlsLegendHeld = legendDown;

        if (m_player.alive)
        {
            if (mouseCaptured)
            {
                const MousePoint mouse = input->GetMouseDelta();
                m_yawDegrees += static_cast<float>(mouse.x) * kMouseSensitivity;
                m_pitchDegrees = ClampPitch(m_pitchDegrees - static_cast<float>(mouse.y) * kMouseSensitivity);
            }

            float forwardAxis = 0.0f;
            float rightAxis = 0.0f;
            if (input->IsKeyDown('W'))
                forwardAxis += 1.0f;
            if (input->IsKeyDown('S'))
                forwardAxis -= 1.0f;
            if (input->IsKeyDown('D'))
                rightAxis += 1.0f;
            if (input->IsKeyDown('A'))
                rightAxis -= 1.0f;

            if (Transform* player = m_runtime.Get<Transform>(m_playerEntity))
            {
                const CharacterControllerComponent* controller =
                    m_runtime.Get<CharacterControllerComponent>(m_playerEntity);
                const float speed = controller ? controller->moveSpeed : 5.0f;
                const float accel = m_grounded ? kGroundAccel : kAirAccel;
                m_planarVelocity =
                    ComputeAcceleratedPlanarVelocity(m_planarVelocity, forwardAxis, rightAxis, m_yawDegrees, speed,
                                                     accel, kGroundFriction, m_grounded, deltaTime);
                player->position.x = std::clamp(player->position.x + m_planarVelocity.x * deltaTime, -24.0f, 24.0f);
                player->position.z = std::clamp(player->position.z + m_planarVelocity.z * deltaTime, -24.0f, 24.0f);
                player->position.y = m_playerSpawnPosition.y + m_verticalOffset;
                player->rotation.y = m_yawDegrees;
                m_runtime.MarkTransformDirty(m_playerEntity);
            }
        }

        UpdateCameraAndHud();
        if (mouseCaptured && leftMouseDown && !m_suppressFireUntilMouseReleased)
            TryFire(IsTargetInCrosshair());
        SyncRuntimeVisualState();
        m_leftMouseHeld = leftMouseDown;
        m_mouseWasCaptured = mouseCaptured;
    }

    void UpdateCameraAndHud()
    {
        const Transform* player = m_runtime.Get<Transform>(m_playerEntity);
        Transform* camera = m_runtime.Get<Transform>(m_cameraEntity);
        if (!player || !camera)
            return;

        camera->position = {player->position.x, player->position.y + kEyeHeight, player->position.z};
        // TemplateRuntimeScene::Forward maps positive X-rotation to pitching down,
        // so negating m_pitchDegrees preserves positive m_pitchDegrees = looking up.
        camera->rotation = {-m_pitchDegrees, m_yawDegrees, 0.0f};

        m_runtime.PlaceHud(m_cameraEntity, m_hudCrosshair, 0.0f, 0.0f, 0.25f, 0.035f, 0.035f);
        m_runtime.PlaceHud(m_cameraEntity, m_hudWeapon, 0.12f, -0.105f, 0.42f, 0.20f, 0.20f);
        m_runtime.PlaceHud(m_cameraEntity, m_hudReload, 0.0f, -0.075f, 0.30f, 0.055f, 0.055f);
        m_runtime.PlaceHud(m_cameraEntity, m_hudAmmoBackground, 0.09f, -0.09f, 0.31f, 0.13f, 0.012f);
        m_runtime.PlaceHud(m_cameraEntity, m_hudTargetBackground, 0.0f, 0.10f, 0.31f, 0.18f, 0.012f);

        const float ammoRatio = static_cast<float>(m_weapon.magazine) / static_cast<float>(kMagazineCapacity);
        const float targetRatio = std::clamp(m_target.health / 100.0f, 0.0f, 1.0f);
        m_runtime.PlaceHud(m_cameraEntity, m_hudAmmoFill, 0.09f - 0.062f * (1.0f - ammoRatio), -0.09f, 0.305f,
                           0.124f * ammoRatio, 0.007f);
        m_runtime.PlaceHud(m_cameraEntity, m_hudTargetFill, -0.087f * (1.0f - targetRatio), 0.10f, 0.305f,
                           0.174f * targetRatio, 0.007f);
    }

    [[nodiscard]] bool IsTargetInCrosshair() const
    {
        const Transform* camera = m_runtime.Get<Transform>(m_cameraEntity);
        const Transform* target = m_runtime.Get<Transform>(m_targetEntity);
        if (!camera || !target || m_target.destroyed)
            return false;
        const float halfWidth = std::max(0.05f, std::abs(target->scale.x) * 0.5f);
        const float halfDepth = std::max(0.05f, std::abs(target->scale.z) * 0.5f);
        const float height = std::max(0.05f, std::abs(target->scale.y));
        // training_target.obj is authored with its pivot at the base, so its
        // vertical hit bounds must grow upward from the grounded transform.
        const DirectX::XMFLOAT3 boundsMin = {target->position.x - halfWidth, target->position.y,
                                             target->position.z - halfDepth};
        const DirectX::XMFLOAT3 boundsMax = {target->position.x + halfWidth, target->position.y + height,
                                             target->position.z + halfDepth};
        return RayIntersectsAabb(camera->position, CameraForward(m_yawDegrees, m_pitchDegrees), boundsMin, boundsMax);
    }

    void SyncRuntimeVisualState()
    {
        if (!m_runtime.IsActive())
            return;
        if (MeshRenderer* targetRenderer = m_runtime.Get<MeshRenderer>(m_targetEntity))
            targetRenderer->visible = !m_target.destroyed;
        if (SpriteRenderer* reload = m_runtime.Get<SpriteRenderer>(m_hudReload))
            reload->visible = m_reloadRemaining > 0.0f;
        if (SpriteRenderer* ammo = m_runtime.Get<SpriteRenderer>(m_hudAmmoFill))
            ammo->visible = m_weapon.magazine > 0;
        if (SpriteRenderer* target = m_runtime.Get<SpriteRenderer>(m_hudTargetFill))
            target->visible = !m_target.destroyed && m_target.health > 0.0f;
        UpdateCameraAndHud();
    }

    void CaptureSpawnState()
    {
        const Transform* player = m_runtime.Get<Transform>(m_playerEntity);
        const Transform* target = m_runtime.Get<Transform>(m_targetEntity);
        const Transform* camera = m_runtime.Get<Transform>(m_cameraEntity);
        if (!player || !target)
            return;
        m_playerSpawnPosition = player->position;
        m_playerSpawnRotation = player->rotation;
        m_targetSpawnPosition = target->position;
        m_targetSpawnRotation = target->rotation;
        m_cameraSpawnYawDegrees = camera ? camera->rotation.y : player->rotation.y;
        m_cameraSpawnPitchDegrees = camera ? ClampPitch(-camera->rotation.x) : ClampPitch(-player->rotation.x);
        m_hasSpawnState = true;
    }

    void RestoreSpawnState()
    {
        if (!m_runtime.IsActive() || !m_hasSpawnState)
            return;
        m_runtime.SetTransform(m_playerEntity, m_playerSpawnPosition, m_playerSpawnRotation);
        m_runtime.SetTransform(m_targetEntity, m_targetSpawnPosition, m_targetSpawnRotation);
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
        m_verticalOffset = 0.0f;
        m_verticalVelocity = 0.0f;
        m_grounded = true;
        m_coyoteRemaining = kCoyoteTimeSeconds;
        if (m_hasSpawnState)
        {
            m_runtime.SetTransform(m_playerEntity, m_playerSpawnPosition);
        }
    }

    void ResetEntityHandles()
    {
        m_cameraEntity = m_playerEntity = m_targetEntity = kInvalidEntity;
        m_hudCrosshair = m_hudWeapon = m_hudReload = kInvalidEntity;
        m_hudAmmoBackground = m_hudAmmoFill = kInvalidEntity;
        m_hudTargetBackground = m_hudTargetFill = kInvalidEntity;
    }

#ifdef SPARK_HAS_IMGUI
    static ImU32 ApplyAlpha(ImU32 color, float alphaScale)
    {
        ImVec4 c = ImGui::ColorConvertU32ToFloat4(color);
        c.w = std::clamp(c.w * alphaScale, 0.0f, 1.0f);
        return ImGui::ColorConvertFloat4ToU32(c);
    }

    void RenderTacticalOverlay() const
    {
        using Spark::Ui::Sdk::Color;
        using Spark::Ui::Sdk::HudFont;
        using Spark::Ui::Sdk::HudFontBold;
        using Spark::Ui::Sdk::UiRole;

        const Spark::Ui::Sdk::SparkUiRuntimeBlock* block = Spark::Ui::Sdk::Runtime();
        const float scale = (block != nullptr && block->scale > 0.0f) ? block->scale : 1.0f;
        const auto px = [scale](float logical) { return logical * scale; };

        const ImGuiViewport* vp = ImGui::GetMainViewport();
        if (!vp || vp->Size.x <= 0.0f || vp->Size.y <= 0.0f)
            return;

        ImDrawList* dl = ImGui::GetBackgroundDrawList();
        if (!dl)
            return;

        const ImU32 colText = Color(UiRole::Text, Spark::Ui::Sdk::kFallbackSuccess);
        const ImU32 colMuted = Color(UiRole::TextSecondary, colText);
        const ImU32 colAccent = Color(UiRole::Accent, Spark::Ui::Sdk::kFallbackWarning);
        const ImU32 colSuccess = Color(UiRole::Success, Spark::Ui::Sdk::kFallbackSuccess);
        const ImU32 colWarn = Color(UiRole::Warning, Spark::Ui::Sdk::kFallbackWarning);
        const ImU32 colError = Color(UiRole::Error, Spark::Ui::Sdk::kFallbackError);
        const ImU32 colSurface =
            ApplyAlpha(Color(UiRole::SurfaceOverlay, Spark::Ui::Sdk::kFallbackTextOnAccent), 0.86f);

        const ImVec2 center(vp->Pos.x + vp->Size.x * 0.5f, vp->Pos.y + vp->Size.y * 0.5f);
        const float gap = px(5.0f + m_currentSpread * 12.0f);
        const float arm = px(9.0f);
        const float thick = px(2.0f);
        const ImU32 reticleCol = IsTargetInCrosshair() ? colAccent : colText;

        dl->AddLine(ImVec2(center.x - gap - arm, center.y), ImVec2(center.x - gap, center.y), reticleCol, thick);
        dl->AddLine(ImVec2(center.x + gap, center.y), ImVec2(center.x + gap + arm, center.y), reticleCol, thick);
        dl->AddLine(ImVec2(center.x, center.y - gap - arm), ImVec2(center.x, center.y - gap), reticleCol, thick);
        dl->AddLine(ImVec2(center.x, center.y + gap), ImVec2(center.x, center.y + gap + arm), reticleCol, thick);

        if (m_hitMarkerRemaining > 0.0f)
        {
            const float hitAlpha = std::clamp(m_hitMarkerRemaining / kHitMarkerDuration, 0.0f, 1.0f);
            const ImU32 hitCol = ApplyAlpha(colAccent, hitAlpha);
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

        // Bottom-right tactical ammo & reload card
        const float cardW = px(190.0f);
        const float cardH = px(62.0f);
        const ImVec2 ammoMin(vp->Pos.x + vp->Size.x - cardW - px(20.0f), vp->Pos.y + vp->Size.y - cardH - px(20.0f));
        const ImVec2 ammoMax(ammoMin.x + cardW, ammoMin.y + cardH);
        dl->AddRectFilled(ammoMin, ammoMax, colSurface, px(6.0f));
        dl->AddRect(ammoMin, ammoMax, ApplyAlpha(colAccent, 0.45f), px(6.0f));

        char ammoBuf[64];
        std::snprintf(ammoBuf, sizeof(ammoBuf), "%u / %u", m_weapon.magazine, m_weapon.reserve);
        dl->AddText(HudFontBold(), px(20.0f), ImVec2(ammoMin.x + px(14.0f), ammoMin.y + px(10.0f)),
                    m_weapon.magazine == 0 ? colError : colText, ammoBuf);
        dl->AddText(HudFont(), px(12.0f), ImVec2(ammoMin.x + px(14.0f), ammoMin.y + px(38.0f)),
                    m_reloadRemaining > 0.0f ? colWarn : colMuted,
                    m_reloadRemaining > 0.0f ? "RELOADING..." : "TRAINING RIFLE  [R]");

        // Top-center round / target banner
        const float topW = px(260.0f);
        const float topH = px(38.0f);
        const ImVec2 topMin(center.x - topW * 0.5f, vp->Pos.y + px(16.0f));
        const ImVec2 topMax(topMin.x + topW, topMin.y + topH);
        dl->AddRectFilled(topMin, topMax, colSurface, px(6.0f));
        char statusBuf[96];
        if (m_roundWon)
            std::snprintf(statusBuf, sizeof(statusBuf), "TARGET ELIMINATED  [ENTER: RESET]");
        else
            std::snprintf(statusBuf, sizeof(statusBuf), "TARGET INTEGRITY  %.0f%%", m_target.health);
        dl->AddText(HudFontBold(), px(13.0f), ImVec2(topMin.x + px(16.0f), topMin.y + px(11.0f)),
                    m_roundWon ? colSuccess : colText, statusBuf);

        const Spark::Templates::Hud::OverlayPalette palette = Spark::Templates::Hud::CurrentPalette();
        Spark::Templates::Hud::DrawControlsLegend(dl, palette, vp, "FPS CONTROLS [F1]",
                                                  {{"WASD", "Move"},
                                                   {"Space", "Jump"},
                                                   {"LMB", "Fire / Capture"},
                                                   {"R", "Reload"},
                                                   {"Enter", "Reset Round"},
                                                   {"ESC", "Release Mouse"}},
                                                  m_controlsLegendVisible);
    }
#endif

    Spark::IEngineContext* m_context = nullptr; // non-owning
    Spark::Templates::TemplateRuntimeScene m_runtime;
    DirectX::XMFLOAT3 m_playerSpawnPosition{};
    DirectX::XMFLOAT3 m_playerSpawnRotation{};
    DirectX::XMFLOAT3 m_targetSpawnPosition{};
    DirectX::XMFLOAT3 m_targetSpawnRotation{};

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

    uint32_t m_cameraEntity = kInvalidEntity;
    uint32_t m_playerEntity = kInvalidEntity;
    uint32_t m_targetEntity = kInvalidEntity;
    uint32_t m_hudCrosshair = kInvalidEntity;
    uint32_t m_hudWeapon = kInvalidEntity;
    uint32_t m_hudReload = kInvalidEntity;
    uint32_t m_hudAmmoBackground = kInvalidEntity;
    uint32_t m_hudAmmoFill = kInvalidEntity;
    uint32_t m_hudTargetBackground = kInvalidEntity;
    uint32_t m_hudTargetFill = kInvalidEntity;
};
