/**
 * @file PlatformerPlayerController.cpp
 * @brief 3D platformer player controller with physics, state machine, and abilities
 */

#include "PlatformerPlayerController.h"
#include "Checkpoint/PlatformerCheckpointSystem.h"
#include "Spark/ModuleLog.h"

#include <Spark/NativeInput.h>

#if defined(SPARK_HAS_IMGUI) && __has_include(<imgui.h>)
#include "Spark/UiTheme.h"
#include <imgui.h>
#endif

#include <algorithm>
#include <cmath>

namespace Platformer
{

    bool PlatformerPlayerController::Initialize(Spark::IEngineContext* context, PlatformerCheckpointSystem* checkpoints,
                                                PlatformerLevelSystem* level)
    {
        m_context = context;
        m_checkpoints = checkpoints;
        m_level = level;
        m_groundPlatform = NO_PLATFORM;

        // Start at origin; the level system will set the proper spawn point
        m_position = {0.0f, 5.0f, 0.0f};
        m_velocity = {0.0f, 0.0f, 0.0f};
        m_state = PlayerState::Falling;
        m_lives = DEFAULT_LIVES;

        m_initialized = true;

        Spark::ModuleLog::Info(m_context, "[Platformer Player] Player controller initialized");
        return true;
    }

    void PlatformerPlayerController::Update(float deltaTime)
    {
        if (!m_initialized || !std::isfinite(deltaTime) || deltaTime <= 0.0f)
        {
            return;
        }

        ProcessInput(deltaTime);
        UpdateInvincibility(deltaTime);
        UpdatePowerUps(deltaTime);
    }

    void PlatformerPlayerController::FixedUpdate(float fixedDeltaTime)
    {
        if (!m_initialized || !std::isfinite(fixedDeltaTime) || fixedDeltaTime <= 0.0f)
        {
            return;
        }

        // Game over: restart at the last checkpoint once the death delay elapses (no R key needed).
        if (m_state == PlayerState::Dead)
        {
            m_deathRestartTimer -= fixedDeltaTime;
            if (m_deathRestartTimer <= 0.0f)
            {
                Respawn();
            }
            return;
        }

        // Save previous grounded state for coyote time
        m_wasGrounded = m_grounded;

        ApplyPlatformCarry(fixedDeltaTime);
        ResolvePlatformPenetration();
        CheckGrounded();
        UpdateCoyoteTime(fixedDeltaTime);
        UpdateJumpBuffer(fixedDeltaTime);

        HandleJump();
        HandleWallSlide(fixedDeltaTime);
        HandleDash(fixedDeltaTime);
        HandleGroundPound();

        ApplyGravity(fixedDeltaTime);
        ApplyMovement(fixedDeltaTime);
        // The sweep can land on the last tick of a buffered press. Consume it here before the next
        // tick decrements the buffer. Bounce caps never count as a grounded landing.
        if (!m_wasGrounded && m_grounded && m_jumpBufferTimer > 0.0f && m_state != PlayerState::Dashing &&
            m_state != PlayerState::GroundPounding)
        {
            HandleJump();
        }
        // MoveAndCollide clears m_grounded at the end of the step when walking off a ledge (dy < 0);
        // arm coyote time here before the next tick overwrites m_wasGrounded with false.
        if (m_wasGrounded && !m_grounded && m_velocity.y <= 0.0f && m_coyoteTimer <= 0.0f &&
            m_state != PlayerState::Jumping && m_state != PlayerState::DoubleJumping &&
            m_state != PlayerState::WallJumping)
        {
            m_coyoteTimer = m_coyoteTime;
        }
        if (HandleKillPlane())
        {
            return;
        }
        UpdateState();
    }

    void PlatformerPlayerController::ProcessInput(float deltaTime)
    {
        (void)deltaTime;

        InputManager* rawInput = m_context ? m_context->GetInput() : nullptr;
        if (!rawInput || m_externalInputDriven)
        {
            return;
        }

        const Spark::NativeInput input(*rawInput);
        constexpr int kShift = 0x10;
        constexpr int kControl = 0x11;
        const float horizontal = (input.IsKeyDown('D') ? 1.0f : 0.0f) - (input.IsKeyDown('A') ? 1.0f : 0.0f);
        SetMovementInput(horizontal, input.IsKeyDown(kShift));
        SetJumpInput(input.IsKeyDown(' '));

        const bool dashHeld = input.IsKeyDown('E');
        const bool groundPoundHeld = input.IsKeyDown(kControl);
        const bool respawnHeld = input.IsKeyDown('R');
        if (dashHeld && !m_dashInputHeld)
        {
            RequestDash();
        }
        if (groundPoundHeld && !m_groundPoundInputHeld)
        {
            RequestGroundPound();
        }
        if (respawnHeld && !m_respawnInputHeld)
        {
            Respawn();
        }
        m_dashInputHeld = dashHeld;
        m_groundPoundInputHeld = groundPoundHeld;
        m_respawnInputHeld = respawnHeld;
    }

    void PlatformerPlayerController::ApplyGravity(float fixedDeltaTime)
    {
        if (m_state == PlayerState::Dashing)
        {
            return;
        }

        // Wall slide has reduced gravity
        if (m_state == PlayerState::WallSliding)
        {
            m_velocity.y = std::max(m_velocity.y + m_gravity * 0.1f * fixedDeltaTime, m_wallSlideSpeed);
            return;
        }

        // Ground pound overrides vertical velocity
        if (m_state == PlayerState::GroundPounding)
        {
            m_velocity.y = m_groundPoundSpeed;
            return;
        }

        // Standard gravity with terminal velocity
        m_velocity.y += m_gravity * fixedDeltaTime;
        m_velocity.y = std::max(m_velocity.y, m_maxFallSpeed);
    }

    void PlatformerPlayerController::ApplyMovement(float fixedDeltaTime)
    {
        // Dash overrides normal movement
        if (m_state == PlayerState::Dashing)
        {
            MoveAndCollide(m_facingDirection * m_dashSpeed * fixedDeltaTime, 0.0f, 0.0f);
            return;
        }

        // Ground pound locks horizontal movement
        if (m_state == PlayerState::GroundPounding)
        {
            MoveAndCollide(0.0f, m_velocity.y * fixedDeltaTime, 0.0f);
            return;
        }

        // Apply speed boost if active
        float currentMoveSpeed = m_moveSpeed;
        if (m_speedBoostTimer > 0.0f)
        {
            currentMoveSpeed *= 1.5f;
        }

        const float maxHorizontalSpeed = currentMoveSpeed * (m_runHeld ? m_runMultiplier : 1.0f);
        const float targetVelocity = m_moveInput * maxHorizontalSpeed;
        const float accel = (std::abs(m_moveInput) > 0.01f) ? (m_grounded ? m_acceleration : m_airAcceleration)
                                                            : (m_grounded ? m_deceleration : m_airAcceleration);
        const float velocityDelta = targetVelocity - m_velocity.x;
        const float maxStep = accel * fixedDeltaTime;
        if (std::abs(velocityDelta) <= maxStep)
        {
            m_velocity.x = targetVelocity;
        }
        else
        {
            m_velocity.x += std::copysign(maxStep, velocityDelta);
        }

        // Clamp horizontal speed
        m_velocity.x = std::clamp(m_velocity.x, -maxHorizontalSpeed, maxHorizontalSpeed);

        MoveAndCollide(m_velocity.x * fixedDeltaTime, m_velocity.y * fixedDeltaTime, m_velocity.z * fixedDeltaTime);
    }

    void PlatformerPlayerController::UpdateCoyoteTime(float fixedDeltaTime)
    {
        // Start coyote timer when leaving ground without jumping
        if (m_wasGrounded && !m_grounded && m_velocity.y <= 0.0f)
        {
            m_coyoteTimer = m_coyoteTime;
        }

        if (m_coyoteTimer > 0.0f)
        {
            m_coyoteTimer -= fixedDeltaTime;
        }
    }

    void PlatformerPlayerController::UpdateJumpBuffer(float fixedDeltaTime)
    {
        if (m_jumpRequested)
        {
            m_jumpBufferTimer = m_jumpBufferTime;
            m_jumpRequested = false;
        }
        else if (m_jumpBufferTimer > 0.0f)
        {
            m_jumpBufferTimer = std::max(0.0f, m_jumpBufferTimer - fixedDeltaTime);
        }
    }

    void PlatformerPlayerController::HandleJump()
    {
        bool canJump = m_grounded || m_coyoteTimer > 0.0f;
        bool bufferedJump = m_jumpBufferTimer > 0.0f;

        // Standard jump (or buffered jump on landing)
        if (bufferedJump && canJump)
        {
            m_velocity.y = m_jumpForce;
            m_coyoteTimer = 0.0f;
            m_jumpBufferTimer = 0.0f;
            m_grounded = false;
            m_jumpCutEligible = true;
            TransitionState(PlayerState::Jumping);
            return;
        }

        // Double jump (requires ability unlock)
        if (bufferedJump && !m_grounded && !m_hasDoubleJumped && m_abilities.doubleJump)
        {
            m_velocity.y = m_doubleJumpForce;
            m_hasDoubleJumped = true;
            m_jumpBufferTimer = 0.0f;
            m_jumpCutEligible = true;
            TransitionState(PlayerState::DoubleJumping);
            return;
        }

        // Variable jump height: cut velocity once when button released early. Only an ascent the player started
        // with the jump button is cut; a bouncy-platform launch or hazard knockback keeps its full height, and
        // clearing m_jumpCutEligible ensures a single crisp release cut rather than repeated 0.4^N frame decay.
        if (m_jumpCutEligible && !m_jumpHeld && m_velocity.y > 0.0f &&
            (m_state == PlayerState::Jumping || m_state == PlayerState::DoubleJumping))
        {
            m_velocity.y *= m_jumpCutMultiplier;
            m_jumpCutEligible = false;
        }
    }

    void PlatformerPlayerController::HandleWallSlide(float fixedDeltaTime)
    {
        (void)fixedDeltaTime;

        if (!m_abilities.wallJump)
        {
            return;
        }

        // Leave wall states once the wall contact or the upward launch ends.
        if (m_state == PlayerState::WallSliding && (m_grounded || !m_touchingWall))
        {
            TransitionState(m_grounded ? PlayerState::Idle : PlayerState::Falling);
        }
        if (m_state == PlayerState::WallJumping && (m_grounded || m_velocity.y <= 0.0f))
        {
            TransitionState(m_grounded ? PlayerState::Idle : PlayerState::Falling);
        }

        // Wall slide: touching wall + falling + holding toward wall
        if (m_touchingWall && !m_grounded && m_velocity.y < 0.0f)
        {
            TransitionState(PlayerState::WallSliding);

            // Wall jump: press jump while wall sliding
            if (m_jumpBufferTimer > 0.0f)
            {
                m_velocity.x = -m_facingDirection * m_wallJumpForceX;
                m_velocity.y = m_wallJumpForceY;
                m_facingDirection = -m_facingDirection;
                m_jumpBufferTimer = 0.0f;
                m_hasDoubleJumped = false; // Reset double jump after wall jump
                TransitionState(PlayerState::WallJumping);
            }
        }
    }

    void PlatformerPlayerController::HandleDash(float fixedDeltaTime)
    {
        if (!m_abilities.dash)
        {
            m_dashRequested = false;
            return;
        }

        // Dash is edge-triggered. A blocked press must not fire seconds later on landing.
        const bool requested = m_dashRequested;
        m_dashRequested = false;
        if (requested && m_state != PlayerState::Dashing && m_dashCooldownTimer <= 0.0f && !m_hasDashed)
        {
            m_dashTimer = m_dashDuration;
            m_dashCooldownTimer = m_dashCooldown;
            m_hasDashed = true;
            m_velocity.y = 0.0f;
            TransitionState(PlayerState::Dashing);
        }

        // Active dash
        if (m_state == PlayerState::Dashing)
        {
            m_dashTimer -= fixedDeltaTime;
            if (m_dashTimer <= 0.0f)
            {
                m_velocity.x = m_facingDirection * m_moveSpeed * 0.5f;
                m_velocity.y = 0.0f;
                TransitionState(m_grounded ? PlayerState::Running : PlayerState::Falling);
            }
            return;
        }

        // Dash cooldown
        if (m_dashCooldownTimer > 0.0f)
        {
            m_dashCooldownTimer = std::max(0.0f, m_dashCooldownTimer - fixedDeltaTime);
        }
    }

    void PlatformerPlayerController::HandleGroundPound()
    {
        if (!m_abilities.groundPound)
        {
            m_groundPoundRequested = false;
            return;
        }

        const bool requested = m_groundPoundRequested;
        m_groundPoundRequested = false;
        if (requested && !m_grounded && m_state != PlayerState::Dashing)
        {
            m_velocity.x = 0.0f;
            m_velocity.y = m_groundPoundSpeed;
            TransitionState(PlayerState::GroundPounding);
        }

        if (m_state == PlayerState::GroundPounding && m_grounded)
        {
            // Ground pound landed — could trigger shockwave/effects
            TransitionState(PlayerState::Idle);
        }
    }

    void PlatformerPlayerController::UpdateState()
    {
        // Skip state updates for action states controlled by their handlers
        if (m_state == PlayerState::Dashing || m_state == PlayerState::GroundPounding ||
            m_state == PlayerState::WallSliding || m_state == PlayerState::WallJumping || m_state == PlayerState::Dead)
        {
            return;
        }

        if (m_grounded)
        {
            if (std::abs(m_velocity.x) > 0.5f)
            {
                TransitionState(PlayerState::Running);
            }
            else
            {
                TransitionState(PlayerState::Idle);
            }
        }
        else
        {
            if (m_velocity.y > 0.0f)
            {
                if (m_hasDoubleJumped)
                {
                    TransitionState(PlayerState::DoubleJumping);
                }
                else
                {
                    TransitionState(PlayerState::Jumping);
                }
            }
            else
            {
                TransitionState(PlayerState::Falling);
            }
        }
    }

    void PlatformerPlayerController::TransitionState(PlayerState newState)
    {
        if (m_state == newState)
        {
            return;
        }

        m_state = newState;

        // In a full implementation, this would notify the animation system:
        // m_context->GetAnimation()->SetState("player", GetStateString());
    }

    void PlatformerPlayerController::UpdateInvincibility(float deltaTime)
    {
        if (!m_invincible)
        {
            return;
        }

        m_invincibilityTimer -= deltaTime;
        if (m_invincibilityTimer <= 0.0f)
        {
            m_invincible = false;
            m_invincibilityTimer = 0.0f;
        }
    }

    void PlatformerPlayerController::UpdatePowerUps(float deltaTime)
    {
        if (m_speedBoostTimer > 0.0f)
        {
            m_speedBoostTimer -= deltaTime;
        }
        if (m_magnetTimer > 0.0f)
        {
            m_magnetTimer -= deltaTime;
        }
        if (m_shieldTimer > 0.0f)
        {
            m_shieldTimer -= deltaTime;
            if (m_shieldTimer <= 0.0f)
            {
                m_hasShield = false;
            }
        }
        if (m_ghostTimer > 0.0f)
        {
            m_ghostTimer -= deltaTime;
        }
    }

    bool PlatformerPlayerController::TakeDamage(int amount)
    {
        if (amount <= 0)
        {
            return false;
        }

        if (m_invincible || m_state == PlayerState::Dead)
        {
            return false;
        }

        // Ghost mode ignores damage
        if (m_ghostTimer > 0.0f)
        {
            return false;
        }

        // Shield absorbs hit
        if (m_hasShield)
        {
            m_hasShield = false;
            m_shieldTimer = 0.0f;
            m_invincible = true;
            m_invincibilityTimer = m_invincibilityDuration * 0.5f;
            return false;
        }

        m_lives -= amount;
        if (m_lives <= 0)
        {
            m_lives = 0;
            EnterDeadState();
            return true;
        }

        // Grant invincibility frames
        m_invincible = true;
        m_invincibilityTimer = m_invincibilityDuration;

        // Knockback: small upward bounce
        m_jumpCutEligible = false;
        m_velocity.y = m_jumpForce * 0.5f;
        m_grounded = false;
        return true;
    }

    void PlatformerPlayerController::Respawn()
    {
        if (m_checkpoints)
        {
            auto spawnPos = m_checkpoints->GetLastCheckpointPosition();
            m_position = {spawnPos.x, spawnPos.y, spawnPos.z};
        }
        else
        {
            m_position = {0.0f, 5.0f, 0.0f};
        }

        m_velocity = {0.0f, 0.0f, 0.0f};
        m_state = PlayerState::Falling;
        m_grounded = false;
        m_wasGrounded = false;
        m_coyoteTimer = 0.0f;
        m_groundPlatform = NO_PLATFORM;
        m_touchingWall = false;
        m_deathRestartTimer = 0.0f;
        m_invincible = true;
        m_invincibilityTimer = m_invincibilityDuration;
        m_hasDoubleJumped = false;
        m_hasDashed = false;
        // Keep the held-key latches. Only a fresh press after respawning queues a new action.
        m_jumpRequested = false;
        m_jumpBufferTimer = 0.0f;
        m_dashTimer = 0.0f;
        m_dashCooldownTimer = 0.0f;
        m_jumpCutEligible = false;
        m_dashRequested = false;
        m_groundPoundRequested = false;

        if (m_lives <= 0)
        {
            m_lives = DEFAULT_LIVES; // Restart with default lives on game over
        }
        Spark::ModuleLog::Info(m_context, "[Platformer Player] Respawned at ({:.0f}, {:.0f}, {:.0f})", m_position.x,
                               m_position.y, m_position.z);
    }

    void PlatformerPlayerController::UnlockAbility(PowerUpType type)
    {
        switch (type)
        {
        case PowerUpType::DoubleJump:
            m_abilities.doubleJump = true;
            Spark::ModuleLog::Info(m_context, "[Platformer Player] Unlocked: Double Jump");
            break;
        case PowerUpType::WallJump:
            m_abilities.wallJump = true;
            Spark::ModuleLog::Info(m_context, "[Platformer Player] Unlocked: Wall Jump");
            break;
        case PowerUpType::Dash:
            m_abilities.dash = true;
            Spark::ModuleLog::Info(m_context, "[Platformer Player] Unlocked: Dash");
            break;
        case PowerUpType::GroundPound:
            m_abilities.groundPound = true;
            Spark::ModuleLog::Info(m_context, "[Platformer Player] Unlocked: Ground Pound");
            break;
        case PowerUpType::Climb:
            m_abilities.climb = true;
            Spark::ModuleLog::Info(m_context, "[Platformer Player] Unlocked: Climb");
            break;
        case PowerUpType::SpeedBoost:
            // Speed boost is a temporary power-up, not a permanent unlock
            break;
        case PowerUpType::Magnet:
            // Magnet is a temporary power-up
            break;
        case PowerUpType::Shield:
            // Shield is a temporary power-up
            break;
        case PowerUpType::GhostMode:
            // Ghost is a temporary power-up
            break;
        default:
            break;
        }
    }

    void PlatformerPlayerController::ApplyPowerUp(PowerUpType type, float duration)
    {
        if (!std::isfinite(duration) || duration <= 0.0f)
        {
            return;
        }

        switch (type)
        {
        case PowerUpType::SpeedBoost:
            m_speedBoostTimer = duration;
            break;
        case PowerUpType::Magnet:
            m_magnetTimer = duration;
            break;
        case PowerUpType::Shield:
            m_hasShield = true;
            m_shieldTimer = duration;
            break;
        case PowerUpType::GhostMode:
            m_ghostTimer = duration;
            break;
        case PowerUpType::WallJump:
        case PowerUpType::Dash:
        case PowerUpType::GroundPound:
        case PowerUpType::Climb:
        default:
            break;
        }
    }

    void PlatformerPlayerController::SetMovementInput(float horizontalAxis, bool runHeld)
    {
        m_moveInput = std::isfinite(horizontalAxis) ? std::clamp(horizontalAxis, -1.0f, 1.0f) : 0.0f;
        m_runHeld = runHeld;
        if (std::abs(m_moveInput) > 0.01f)
        {
            m_facingDirection = std::copysign(1.0f, m_moveInput);
        }
    }

    void PlatformerPlayerController::SetJumpInput(bool held)
    {
        if (held && !m_jumpHeld)
        {
            m_jumpRequested = true;
        }
        m_jumpHeld = held;
    }

    void PlatformerPlayerController::RequestDash()
    {
        m_dashRequested = true;
    }

    void PlatformerPlayerController::RequestGroundPound()
    {
        m_groundPoundRequested = true;
    }

    void PlatformerPlayerController::ApplyImpulse(float horizontal, float vertical)
    {
        if (m_state == PlayerState::Dead || !std::isfinite(m_velocity.x + horizontal) ||
            !std::isfinite(m_velocity.y + vertical))
        {
            return;
        }
        m_velocity.x += horizontal;
        m_velocity.y += vertical;
        if (vertical > 0.0f)
        {
            m_jumpCutEligible = false;
            m_grounded = false;
        }
    }

    void PlatformerPlayerController::GrantLives(int amount)
    {
        if (amount > 0)
        {
            m_lives = (amount >= MAX_LIVES - m_lives) ? MAX_LIVES : m_lives + amount;
        }
    }

    void PlatformerPlayerController::Render()
    {
        if (!m_initialized)
        {
            return;
        }

        // PlatformerLevelFlow updates the articulated courier in the same scene session as the stage.
    }

    void PlatformerPlayerController::Shutdown()
    {
        m_initialized = false;
    }

    std::string PlatformerPlayerController::GetStateString() const
    {
        switch (m_state)
        {
        case PlayerState::Idle:
            return "Idle";
        case PlayerState::Running:
            return "Running";
        case PlayerState::Jumping:
            return "Jumping";
        case PlayerState::DoubleJumping:
            return "DoubleJumping";
        case PlayerState::WallSliding:
            return "WallSliding";
        case PlayerState::WallJumping:
            return "WallJumping";
        case PlayerState::Dashing:
            return "Dashing";
        case PlayerState::Falling:
            return "Falling";
        case PlayerState::GroundPounding:
            return "GroundPounding";
        case PlayerState::Climbing:
            return "Climbing";
        case PlayerState::Dead:
            return "Dead";
        default:
            return "Unknown";
        }
    }

    std::string PlatformerPlayerController::GetPlayerStatusString() const
    {
        std::string status = "=== Platformer Player ===\n";
        status += "State: " + GetStateString() + "\n";
        status += "Position: (" + std::to_string(m_position.x) + ", " + std::to_string(m_position.y) + ", " +
                  std::to_string(m_position.z) + ")\n";
        status += "Velocity: (" + std::to_string(m_velocity.x) + ", " + std::to_string(m_velocity.y) + ", " +
                  std::to_string(m_velocity.z) + ")\n";
        status += "Lives: " + std::to_string(m_lives) + "/" + std::to_string(MAX_LIVES) + "\n";
        status += "Grounded: " + std::string(m_grounded ? "Yes" : "No") + "\n";
        status += "Invincible: " + std::string(m_invincible ? "Yes" : "No") + "\n";

        status += "Abilities:";
        if (m_abilities.doubleJump)
        {
            status += " DoubleJump";
        }
        if (m_abilities.wallJump)
        {
            status += " WallJump";
        }
        if (m_abilities.dash)
        {
            status += " Dash";
        }
        if (m_abilities.groundPound)
        {
            status += " GroundPound";
        }
        if (m_abilities.climb)
        {
            status += " Climb";
        }
        if (!m_abilities.doubleJump && !m_abilities.wallJump && !m_abilities.dash && !m_abilities.groundPound &&
            !m_abilities.climb)
        {
            status += " None";
        }
        status += "\n";

        return status;
    }

    void PlatformerPlayerController::RenderDebugUI()
    {
#if defined(SPARK_HAS_IMGUI) && __has_include(<imgui.h>)
        if (!ImGui::CollapsingHeader("Platformer Player"))
        {
            return;
        }

        ImGui::Text("State: %s", GetStateString().c_str());
        ImGui::Text("Position: (%.2f, %.2f, %.2f)", m_position.x, m_position.y, m_position.z);
        ImGui::Text("Velocity: (%.2f, %.2f, %.2f)", m_velocity.x, m_velocity.y, m_velocity.z);
        ImGui::Text("Lives: %d / %d", m_lives, MAX_LIVES);
        ImGui::Text("Grounded: %s", m_grounded ? "Yes" : "No");
        ImGui::Text("Coyote Timer: %.3f", m_coyoteTimer);
        ImGui::Text("Jump Buffer: %.3f", m_jumpBufferTimer);
        ImGui::Separator();

        ImGui::Text("Abilities:");
        ImGui::Text("  Double Jump: %s", m_abilities.doubleJump ? "Unlocked" : "Locked");
        ImGui::Text("  Wall Jump: %s", m_abilities.wallJump ? "Unlocked" : "Locked");
        ImGui::Text("  Dash: %s", m_abilities.dash ? "Unlocked" : "Locked");
        ImGui::Text("  Ground Pound: %s", m_abilities.groundPound ? "Unlocked" : "Locked");
        ImGui::Text("  Climb: %s", m_abilities.climb ? "Unlocked" : "Locked");
        ImGui::Separator();

        const ImVec4 warnCol = ImGui::ColorConvertU32ToFloat4(
            Spark::Ui::Sdk::Color(Spark::Ui::Sdk::UiRole::Warning, Spark::Ui::Sdk::kFallbackWarning));
        const ImVec4 okCol = ImGui::ColorConvertU32ToFloat4(
            Spark::Ui::Sdk::Color(Spark::Ui::Sdk::UiRole::Success, Spark::Ui::Sdk::kFallbackSuccess));
        const ImVec4 accentCol = ImGui::ColorConvertU32ToFloat4(
            Spark::Ui::Sdk::Color(Spark::Ui::Sdk::UiRole::Accent, Spark::Ui::Sdk::kFallbackWarning));

        if (m_invincible)
        {
            ImGui::TextColored(warnCol, "INVINCIBLE (%.1fs)", m_invincibilityTimer);
        }
        if (m_speedBoostTimer > 0.0f)
        {
            ImGui::TextColored(okCol, "Speed Boost (%.1fs)", m_speedBoostTimer);
        }
        if (m_magnetTimer > 0.0f)
        {
            ImGui::TextColored(accentCol, "Magnet (%.1fs)", m_magnetTimer);
        }
        if (m_hasShield)
        {
            ImGui::TextColored(okCol, "Shield (%.1fs)", m_shieldTimer);
        }
        if (m_ghostTimer > 0.0f)
        {
            ImGui::TextDisabled("Ghost Mode (%.1fs)", m_ghostTimer);
        }
#endif
    }

} // namespace Platformer
