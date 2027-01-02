/**
 * @file PlatformerPlayerController.h
 * @brief 3D platformer player movement, jumping, and ability state machine
 * @author Spark Engine Team
 * @date 2026
 *
 * Implements a full-featured platformer player controller:
 * - Physics-based movement with acceleration/deceleration
 * - State machine: idle, running, jumping, double jump, wall slide/jump, dash, ground pound
 * - Coyote time (grace period after leaving a ledge)
 * - Jump buffering (queue jump input before landing)
 * - Variable jump height (hold for higher, tap for lower)
 * - Ability unlock system (abilities start locked, unlocked by AbilityOrbs)
 * - Lives and respawn at last checkpoint
 * - Swept AABB collision against the loaded level's platforms, a kill plane,
 *   and automatic restart at the last checkpoint after a fall or game over
 */

#pragma once

#include "Spark/IEngineContext.h"
#include "Enums/PlatformerEnums.h"
#include <cstddef>
#include <cstdint>
#include <string>

namespace Platformer
{

    class PlatformerCheckpointSystem;
    class PlatformerLevelSystem;
    struct PlatformCollider;

    /// @brief Player position as a simple 3D vector
    struct PlayerPosition
    {
        float x = 0.0f;
        float y = 0.0f;
        float z = 0.0f;
    };

    /// @brief Player velocity for physics simulation
    struct PlayerVelocity
    {
        float x = 0.0f;
        float y = 0.0f;
        float z = 0.0f;
    };

    /// @brief Tracks which abilities the player has unlocked
    struct AbilityFlags
    {
        bool doubleJump = false;
        bool wallJump = false;
        bool dash = false;
        bool groundPound = false;
        bool climb = false;
    };

    /// @brief Persistent player state: lives and permanently unlocked abilities
    struct PlayerProgress
    {
        int lives = 3;
        AbilityFlags abilities{};
    };

    /**
     * @brief Controls player movement, physics, and state transitions
     *
     * The controller uses a state machine for animation integration. Each state
     * transition notifies the engine's animation system so the correct animation
     * plays. Physics is applied in FixedUpdate for deterministic behavior, while
     * visual interpolation happens in Update.
     */
    class PlatformerPlayerController
    {
      public:
        static constexpr int DEFAULT_LIVES = 3; ///< Lives at start and after a game-over restart
        static constexpr int MAX_LIVES = 9;

        PlatformerPlayerController() = default;
        ~PlatformerPlayerController() = default;

        /// @brief Bind the controller to its checkpoint and level systems.
        /// @param level Source of platform colliders and the kill plane. Without a level the player has no
        ///              ground to stand on and no kill plane.
        bool Initialize(Spark::IEngineContext* context, PlatformerCheckpointSystem* checkpoints,
                        PlatformerLevelSystem* level = nullptr);
        void Update(float deltaTime);
        void FixedUpdate(float fixedDeltaTime);
        void Render();
        void Shutdown();

        void RenderDebugUI();

        /// @brief Get current player world position
        PlayerPosition GetPlayerPosition() const { return m_position; }

        /// @brief Get current state as human-readable string
        std::string GetStateString() const;

        /// @brief Get full player status for console output
        std::string GetPlayerStatusString() const;

        /// @brief Current number of lives remaining
        int GetLives() const { return m_lives; }

        /// @brief True while the player stands on a level platform
        bool IsGrounded() const { return m_grounded; }

        /// Shared horizontal support test for swept contacts, ground probes and the landing cue.
        static bool OverlapsFootprint(const PlatformCollider& collider, float x, float z);

        /// @brief Respawn at last activated checkpoint (also runs automatically after a fall or game over)
        void Respawn();

        /// @brief Apply damage to the player (from hazards).
        /// @return true when lives were reduced, false when the hit was rejected or absorbed.
        bool TakeDamage(int amount);

        /// @brief Unlocked abilities
        const AbilityFlags& GetAbilities() const { return m_abilities; }

        /// @brief Snapshot lives and abilities for a save. A save taken during the game-over delay records the
        ///        DEFAULT_LIVES the pending restart grants.
        PlayerProgress CaptureProgress() const { return {m_lives > 0 ? m_lives : DEFAULT_LIVES, m_abilities}; }

        /// @brief Restore saved lives (clamped to [1, MAX_LIVES]) and abilities.
        void RestoreProgress(const PlayerProgress& progress)
        {
            m_lives = progress.lives < 1 ? 1 : (progress.lives > MAX_LIVES ? MAX_LIVES : progress.lives);
            m_abilities = progress.abilities;
        }

        /// @brief Unlock a movement ability
        void UnlockAbility(PowerUpType type);

        /// @brief Apply a temporary power-up effect
        void ApplyPowerUp(PowerUpType type, float duration);

        /// @brief Set deterministic horizontal movement input in the [-1, 1] range.
        void SetMovementInput(float horizontalAxis, bool runHeld = false);

        /// @brief Set jump-button state; a rising edge queues a buffered jump.
        void SetJumpInput(bool held);

        /**
         * @brief While set, Update() stops polling the InputManager, so input written through
         *        SetMovementInput/SetJumpInput (the automated route runner) is not overwritten by idle keys.
         */
        void SetExternalInputDriven(bool driven) { m_externalInputDriven = driven; }

        /// @brief Queue a dash for the next fixed update.
        void RequestDash();

        /// @brief Queue a ground pound for the next fixed update.
        void RequestGroundPound();

        /// @brief Apply an external velocity impulse (hazard knockback or wind).
        void ApplyImpulse(float horizontal, float vertical);

        /// @brief Grant lives without exceeding the configured maximum.
        void GrantLives(int amount);

        bool IsMagnetActive() const { return m_magnetTimer > 0.0f; }
        PlayerVelocity GetPlayerVelocity() const { return m_velocity; }

        // --- Movement-feel & ability HUD telemetry ---
        float GetCoyoteTimer() const { return m_coyoteTimer; }
        float GetCoyoteTimeWindow() const { return m_coyoteTime; }
        float GetJumpBufferTimer() const { return m_jumpBufferTimer; }
        float GetJumpBufferWindow() const { return m_jumpBufferTime; }
        float GetDashTimer() const { return m_dashTimer; }
        float GetDashCooldownTimer() const { return m_dashCooldownTimer; }
        float GetDashCooldownDuration() const { return m_dashCooldown; }
        bool IsInvincible() const { return m_invincible; }
        float GetInvincibilityTimer() const { return m_invincibilityTimer; }
        bool HasShield() const { return m_hasShield; }
        float GetSpeedBoostTimer() const { return m_speedBoostTimer; }
        float GetMagnetTimer() const { return m_magnetTimer; }
        float GetShieldTimer() const { return m_shieldTimer; }
        float GetGhostTimer() const { return m_ghostTimer; }
        bool IsTouchingWall() const { return m_touchingWall; }
        float GetFacingDirection() const { return m_facingDirection; }

      private:
        void ProcessInput(float deltaTime);
        void ApplyGravity(float fixedDeltaTime);
        void ApplyMovement(float fixedDeltaTime);
        void ApplyPlatformCarry(float fixedDeltaTime);
        void ResolvePlatformPenetration();
        void MoveAndCollide(float dx, float dy, float dz);
        float SweepHorizontal(float start, float delta, bool alongX);
        void LandOn(size_t colliderIndex, float surfaceY);
        bool HandleKillPlane();
        void EnterDeadState();
        void UpdateState();
        void CheckGrounded();
        void HandleJump();
        void HandleWallSlide(float fixedDeltaTime);
        void HandleDash(float fixedDeltaTime);
        void HandleGroundPound();
        void UpdateCoyoteTime(float fixedDeltaTime);
        void UpdateJumpBuffer(float fixedDeltaTime);
        void UpdateInvincibility(float deltaTime);
        void UpdatePowerUps(float deltaTime);
        void TransitionState(PlayerState newState);

        Spark::IEngineContext* m_context{nullptr};
        PlatformerCheckpointSystem* m_checkpoints{nullptr};
        PlatformerLevelSystem* m_level{nullptr};

        // Position and physics
        PlayerPosition m_position{};
        PlayerVelocity m_velocity{};
        PlayerState m_state{PlayerState::Idle};
        float m_facingDirection{1.0f}; // 1.0 = right, -1.0 = left

        // Movement tuning
        float m_moveSpeed{8.0f};
        float m_runMultiplier{1.5f};
        float m_acceleration{40.0f};
        float m_deceleration{30.0f};
        float m_airAcceleration{20.0f};

        // Jump tuning
        float m_jumpForce{12.0f};
        float m_doubleJumpForce{10.0f};
        float m_wallJumpForceX{8.0f};
        float m_wallJumpForceY{11.0f};
        float m_gravity{-30.0f};
        float m_maxFallSpeed{-20.0f};
        float m_jumpCutMultiplier{0.4f}; // Applied when jump button released early

        // Coyote time and jump buffer
        float m_coyoteTime{0.12f};
        float m_coyoteTimer{0.0f};
        float m_jumpBufferTime{0.1f};
        float m_jumpBufferTimer{0.0f};

        // Dash tuning
        float m_dashSpeed{20.0f};
        float m_dashDuration{0.15f};
        float m_dashTimer{0.0f};
        float m_dashCooldown{0.5f};
        float m_dashCooldownTimer{0.0f};

        // Wall slide tuning
        float m_wallSlideSpeed{-2.0f};

        // Ground pound
        float m_groundPoundSpeed{-25.0f};

        // State tracking
        bool m_grounded{false};
        bool m_wasGrounded{false};
        bool m_touchingWall{false};
        static constexpr size_t NO_PLATFORM = static_cast<size_t>(-1);
        size_t m_groundPlatform{NO_PLATFORM}; ///< Collider index stood on, or NO_PLATFORM when airborne
        bool m_hasDoubleJumped{false};
        bool m_hasDashed{false};
        bool m_jumpHeld{false};
        bool m_jumpCutEligible{false}; ///< Current ascent came from a jump press, so releasing early shortens it
        bool m_jumpRequested{false};
        bool m_dashRequested{false};
        bool m_groundPoundRequested{false};
        bool m_dashInputHeld{false};
        bool m_groundPoundInputHeld{false};
        bool m_respawnInputHeld{false};
        bool m_externalInputDriven{false};
        float m_moveInput{0.0f};
        bool m_runHeld{false};

        // Abilities (locked by default, unlocked via AbilityOrbs)
        AbilityFlags m_abilities{};

        // Lives and invincibility
        int m_lives{DEFAULT_LIVES};
        float m_invincibilityDuration{1.5f};
        float m_invincibilityTimer{0.0f};
        bool m_invincible{false};

        // Automatic restart after game over
        float m_deathRestartDelay{1.5f};
        float m_deathRestartTimer{0.0f};

        // Active power-ups
        float m_speedBoostTimer{0.0f};
        float m_magnetTimer{0.0f};
        float m_shieldTimer{0.0f};
        float m_ghostTimer{0.0f};
        bool m_hasShield{false};

        bool m_initialized{false};
    };

} // namespace Platformer
