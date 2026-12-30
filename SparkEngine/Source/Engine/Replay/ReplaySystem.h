/**
 * @file ReplaySystem.h
 * @brief Replay recording and playback system for FPS games
 *
 * Captures entity state snapshots at configurable intervals, supporting
 * full match replays, kill cams, slow-motion, and multiple camera modes.
 * Uses a compact binary file format with safety-bounded deserialization.
 */

#pragma once

#include <Spark/IReplayService.h>

#include "Core/Platform.h"

#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace Spark
{

    // ============================================================================
    // Enums
    // ============================================================================

    /// Camera modes available during replay playback
    enum class PlaybackCamera
    {
        FreeCam,
        FollowCam,
        FirstPerson,
        KillCam
    };

    /// Current state of replay playback
    enum class PlaybackState
    {
        Stopped,
        Playing,
        Paused,
        Rewinding,
        FastForward
    };

    // ============================================================================
    // Data Structures
    // ============================================================================

    /// Snapshot of a single entity's state at a point in time
    struct ReplayEntityState
    {
        uint32_t entityId = 0;
        XMFLOAT3 position{0, 0, 0};
        XMFLOAT4 rotation{0, 0, 0, 1};
        XMFLOAT3 velocity{0, 0, 0};
        float health = 100.0f;
        int animationState = 0;
        uint32_t flags = 0;
    };

    /// Entity flag bitmask constants
    namespace ReplayFlags
    {
        constexpr uint32_t Alive = 0x01;
        constexpr uint32_t Visible = 0x02;
        constexpr uint32_t Firing = 0x04;
        constexpr uint32_t Crouching = 0x08;
        constexpr uint32_t Sprinting = 0x10;
        constexpr uint32_t Reloading = 0x20;
        constexpr uint32_t InVehicle = 0x40;
        constexpr uint32_t Scoped = 0x80;
    } // namespace ReplayFlags

    /// A single frame of replay data
    struct ReplayFrame
    {
        float timestamp = 0.0f;
        uint32_t frameNumber = 0;
        std::vector<ReplayEntityState> entities;
    };

    /// A discrete event recorded during gameplay
    struct ReplayEvent
    {
        float timestamp = 0.0f;
        std::string type;
        uint32_t sourceEntity = 0;
        uint32_t targetEntity = 0;
        XMFLOAT3 position{0, 0, 0};
        std::string data;
    };

    /// Complete replay recording
    struct ReplayData
    {
        std::string mapName;
        std::string gameMode;
        float duration = 0.0f;
        uint32_t version = 1; ///< Written by SaveToFile; LoadFromFile accepts only kReplayVersion.
        std::vector<ReplayFrame> frames;
        std::vector<ReplayEvent> events;
    };

    // ============================================================================
    // Deserialization Safety Limits
    // ============================================================================

    constexpr uint32_t kReplayMagic = 0x52504C59; // "RPLY"
    /// The only on-disk layout this reader decodes (the one SaveToFile writes).
    constexpr uint32_t kReplayVersion = 1;
    constexpr uint32_t kMaxStringLength = 4096;
    constexpr uint32_t kMaxFrameCount = 1'000'000;
    constexpr uint32_t kMaxEntityCount = 100'000;
    constexpr uint32_t kMaxEventCount = 1'000'000;

    // ============================================================================
    // ReplaySystem
    // ============================================================================

    class ReplaySystem : public IReplayService
    {
      public:
        static ReplaySystem& GetInstance();

        ReplaySystem();
        ~ReplaySystem() override = default;

        // --- Recording ---
        void SetRecordInterval(float seconds) override;
        void StartRecording() override;
        void StopRecording() override;
        bool IsRecording() const;
        void RecordFrame(const std::vector<ReplayEntityState>& entities, float timestamp);

        /**
         * @brief Record a frame `deltaSeconds` after the previous one.
         *
         * The per-tick producer's entry point. The capture clock lives here and
         * StartRecording resets it, so no caller keeps a second one: the engine
         * lifecycle used to accumulate its own `EngineRuntime::replayCaptureTime`
         * and re-derive "a new recording just started" from
         * `GetFrameCount() == 0`, a second clock that could disagree with this
         * system's own notion of when recording began.
         */
        void RecordFrameTick(const std::vector<ReplayEntityState>& entities, float deltaSeconds);

        void RecordEvent(const ReplayEvent& event);
        void SetMetadata(const std::string& mapName, const std::string& gameMode) override;

        // --- Playback ---
        void StartPlayback() override;
        void PausePlayback() override;
        void ResumePlayback();
        void StopPlayback();
        void UpdatePlayback(float deltaTime);
        void SeekTo(float timestamp) override;
        void SetPlaybackSpeed(float speed) override;
        float GetPlaybackSpeed() const;
        PlaybackState GetPlaybackState() const;
        float GetPlaybackTime() const;
        float GetDuration() const;

        /**
         * @brief Number of frames currently held by the system.
         *
         * Reports what recording actually captured (or what LoadFromFile read), so a
         * UI can distinguish "recording armed" from "frames captured".
         */
        size_t GetFrameCount() const;

        /// Thread-local snapshot, or nullptr when empty. Valid until the next GetCurrentFrame()
        /// on this thread (including other instances) or thread exit. Use GetCurrentFrameCopy() to retain it.
        const ReplayFrame* GetCurrentFrame() const;
        /// @brief Thread-safe value copy of the active playback frame (nullopt if empty).
        [[nodiscard]] std::optional<ReplayFrame> GetCurrentFrameCopy() const;
        /// @brief Sample a smoothly interpolated frame at @p timestamp (Lerp position/velocity/health, shortest-arc Slerp rotation).
        [[nodiscard]] std::optional<ReplayFrame> SampleInterpolatedFrame(float timestamp) const;
        /// @brief Sample a smoothly interpolated frame at the current playback time.
        [[nodiscard]] std::optional<ReplayFrame> SampleInterpolatedFrame() const;
        std::vector<ReplayEvent> GetEventsNearTime(float windowSeconds = 0.1f) const;

        // --- Kill Cam ---
        void StartKillCam(float rewindSeconds, uint32_t focusEntity);
        void StopKillCam();
        bool IsKillCamActive() const;

        // --- Camera ---
        void SetCamera(PlaybackCamera mode);
        PlaybackCamera GetCamera() const;
        void SetFollowEntity(uint32_t entityId);

        // --- File I/O ---
        bool SaveToFile(const std::string& filePath) const override;

        /**
         * @brief Replace the held replay with the one in `filePath` (an untrusted, shareable file).
         *
         * Every declared count is bounded by the bytes left in the file before it is allocated.
         * The file is rejected unless its version is kReplayVersion, its duration is finite and
         * non-negative, its frame timestamps are finite, non-decreasing and within the duration,
         * and every entity and event value is finite, so playback, seeking and the kill cam only
         * ever see a sorted, bounded timeline. On any failure the previously held replay and
         * playback state are left untouched.
         *
         * @return true when the file was decoded and committed.
         */
        bool LoadFromFile(const std::string& filePath) override;

        // --- Console ---
        std::string Console_GetStatus() const override;

      private:
        // Caller holds m_mutex. A valid tick advances the clock even when throttled.
        void RecordFrameLocked(const std::vector<ReplayEntityState>& entities, float timestamp);

        /// Find the frame index nearest to the given timestamp via binary search
        size_t FindFrameIndex(float timestamp) const;

        mutable std::mutex m_mutex;
        ReplayData m_data;

        // Recording state
        bool m_recording = false;
        float m_recordInterval = 0.05f; // 20 fps default
        float m_lastRecordTime = -1.0f; ///< Timestamp of the last stored frame; negative until the first.
        float m_captureTime = 0.0f;     ///< RecordFrameTick's clock: seconds of gameplay since StartRecording.
        uint32_t m_frameCounter = 0;

        // Playback state
        PlaybackState m_playbackState = PlaybackState::Stopped;
        float m_playbackTime = 0.0f;
        float m_playbackSpeed = 1.0f;
        size_t m_currentFrameIndex = 0;

        // Camera state
        PlaybackCamera m_camera = PlaybackCamera::FreeCam;
        uint32_t m_followEntity = 0;

        // Kill cam state
        bool m_killCamActive = false;
    };

} // namespace Spark
