/**
 * @file Sequencer.h
 * @brief Timeline-based cinematic sequencer for cutscenes and scripted events
 *
 * Provides camera paths, entity transforms, property animation, audio cues,
 * event triggers, subtitles, and screen fades — all driven by a timeline.
 */

#pragma once

#include <Spark/ISequenceService.h>

#include "Core/Platform.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

class World;

namespace Spark::Audio
{
    class IAudioBackend;
}

namespace Spark::Cinematic
{

    // ============================================================================
    // Enums
    // ============================================================================

    enum class TrackType
    {
        CameraPath,
        EntityProperty,
        EntityTransform,
        AudioCue,
        Event,
        Subtitle,
        Fade
    };


    enum class SequencePlayState
    {
        Stopped,
        Playing,
        Paused
    };

    // ============================================================================
    // Keyframe / Cue Structures
    // ============================================================================


    struct VectorKeyframe
    {
        float time = 0.0f;
        XMFLOAT3 value{0, 0, 0};
        InterpolationMode interpolation = InterpolationMode::Linear;
    };

    struct PropertyKeyframe
    {
        float time = 0.0f;
        float value = 0.0f;
        InterpolationMode interpolation = InterpolationMode::Linear;
    };


    struct AudioCue
    {
        float time = 0.0f;
        std::string soundName;
        float volume = 1.0f;
        bool is3D = false;
        XMFLOAT3 position{0, 0, 0};
    };


    // ============================================================================
    // Base Track
    // ============================================================================

    class SequencerTrack
    {
      public:
        virtual ~SequencerTrack() = default;
        virtual TrackType GetType() const = 0;
        virtual float GetDuration() const = 0;

        bool enabled = true;
        std::string name;
    };

    // ============================================================================
    // Track Implementations
    // ============================================================================

    class CameraPathTrack : public SequencerTrack
    {
      public:
        TrackType GetType() const override { return TrackType::CameraPath; }
        float GetDuration() const override;

        void AddKeyframe(const CameraKeyframe& kf);
        void RemoveKeyframe(int index);
        CameraKeyframe Evaluate(float time) const;
        const std::vector<CameraKeyframe>& GetKeyframes() const { return m_keyframes; }

      private:
        std::vector<CameraKeyframe> m_keyframes;
    };

    class EntityTransformTrack : public SequencerTrack
    {
      public:
        uint32_t targetEntityID = 0;

        TrackType GetType() const override { return TrackType::EntityTransform; }
        float GetDuration() const override;

        void AddPositionKeyframe(const VectorKeyframe& kf);
        void AddRotationKeyframe(const VectorKeyframe& kf);
        void AddScaleKeyframe(const VectorKeyframe& kf);

        XMFLOAT3 EvaluatePosition(float time) const;
        XMFLOAT3 EvaluateRotation(float time) const;
        XMFLOAT3 EvaluateScale(float time) const;

        bool HasPositionKeys() const { return !m_positionKeys.empty(); }
        bool HasRotationKeys() const { return !m_rotationKeys.empty(); }
        bool HasScaleKeys() const { return !m_scaleKeys.empty(); }

      private:
        std::vector<VectorKeyframe> m_positionKeys;
        std::vector<VectorKeyframe> m_rotationKeys;
        std::vector<VectorKeyframe> m_scaleKeys;
    };

    class EntityPropertyTrack : public SequencerTrack
    {
      public:
        uint32_t targetEntityID = 0;
        std::string propertyName;

        TrackType GetType() const override { return TrackType::EntityProperty; }
        float GetDuration() const override;

        void AddKeyframe(const PropertyKeyframe& kf);
        float Evaluate(float time) const;
        const std::vector<PropertyKeyframe>& GetKeyframes() const { return m_keyframes; }

      private:
        std::vector<PropertyKeyframe> m_keyframes;
    };

    class AudioCueTrack : public SequencerTrack
    {
      public:
        TrackType GetType() const override { return TrackType::AudioCue; }
        float GetDuration() const override;

        void AddCue(const AudioCue& cue);
        const std::vector<AudioCue>& GetCues() const { return m_cues; }
        std::vector<const AudioCue*> GetTriggeredCues(float prevTime, float currentTime) const;

      private:
        std::vector<AudioCue> m_cues;
    };

    class EventTrack : public SequencerTrack
    {
      public:
        TrackType GetType() const override { return TrackType::Event; }
        float GetDuration() const override;

        void AddCue(const EventCue& cue);
        const std::vector<EventCue>& GetCues() const { return m_cues; }
        std::vector<const EventCue*> GetTriggeredCues(float prevTime, float currentTime) const;

      private:
        std::vector<EventCue> m_cues;
    };

    class SubtitleTrack : public SequencerTrack
    {
      public:
        TrackType GetType() const override { return TrackType::Subtitle; }
        float GetDuration() const override;

        void AddSubtitle(const SubtitleCue& cue);
        const SubtitleCue* GetActiveSubtitle(float time) const;
        const std::vector<SubtitleCue>& GetSubtitles() const { return m_subtitles; }

      private:
        std::vector<SubtitleCue> m_subtitles;
    };

    class FadeTrack : public SequencerTrack
    {
      public:
        TrackType GetType() const override { return TrackType::Fade; }
        float GetDuration() const override;

        void AddKeyframe(const FadeKeyframe& kf);
        FadeKeyframe Evaluate(float time) const;

      private:
        std::vector<FadeKeyframe> m_keyframes;
    };

    // ============================================================================
    // Sequence
    // ============================================================================

    using EventCallback = std::function<void(const std::string& eventName, const std::string& params)>;
    using AudioCallback = std::function<void(const AudioCue&)>;

    class Sequence
    {
      public:
        explicit Sequence(const std::string& name);

        // Track management — returns raw pointer for immediate use (Sequence owns the track)
        CameraPathTrack* AddCameraTrack(const std::string& trackName);
        EntityTransformTrack* AddEntityTransformTrack(const std::string& trackName, uint32_t entityID);
        EntityPropertyTrack* AddEntityPropertyTrack(const std::string& trackName, uint32_t entityID,
                                                    const std::string& property);
        AudioCueTrack* AddAudioCueTrack(const std::string& trackName);
        EventTrack* AddEventTrack(const std::string& trackName);
        SubtitleTrack* AddSubtitleTrack(const std::string& trackName);
        FadeTrack* AddFadeTrack(const std::string& trackName);

        // Playback control
        // [sequencer update thread] Play from Stopped restarts at time zero;
        // resume from Paused preserves the current timeline position.
        void Play();
        void Pause();
        void Stop();
        // [sequencer update thread] Scrubbing is silent. Cues crossed by a
        // later forward Update are eligible, including after a rewind.
        void SetTime(float time);
        void SetPlaybackSpeed(float speed);
        void SetLooping(bool loop);

        // Per-frame update
        void Update(float deltaTime);

        /** @brief Bind an ECS World for EntityTransformTrack and EntityPropertyTrack evaluation. */
        void SetWorld(::World* world) { m_world = world; }
        ::World* GetWorld() const { return m_world; }

        // Event and audio callbacks
        void SetEventCallback(EventCallback callback);
        // Observer callback on the sequencer update thread. Production audio
        // service dispatch is a separate manager-owned callback.
        void SetAudioCallback(AudioCallback callback);

        // State queries
        const std::string& GetName() const { return m_name; }
        float GetCurrentPlaybackTime() const { return m_currentTime; }
        float GetDuration() const;
        SequencePlayState GetPlayState() const { return m_playState; }
        float GetPlaybackSpeed() const { return m_playbackSpeed; }
        bool IsLooping() const { return m_looping; }

        // Current evaluated state (for rendering)
        const CameraKeyframe* GetCurrentCameraState() const;
        const SubtitleCue* GetCurrentSubtitle() const;
        FadeKeyframe GetCurrentFade() const;

        // Track access
        const std::vector<std::unique_ptr<SequencerTrack>>& GetTracks() const { return m_tracks; }

      private:
        friend class SequencerManager;
        void SetAudioDispatchCallback(AudioCallback callback);
        void FireCuesInRange(float startTime, float endTime, bool inclusiveStart);
        void EvaluateCameraTrack();
        void EvaluateEntityTracks();

        std::string m_name;
        std::vector<std::unique_ptr<SequencerTrack>> m_tracks;
        std::shared_ptr<EventCallback> m_eventCallback;
        std::shared_ptr<AudioCallback> m_audioCallback;
        std::shared_ptr<AudioCallback> m_audioDispatchCallback;
        ::World* m_world = nullptr;

        SequencePlayState m_playState = SequencePlayState::Stopped;
        float m_currentTime = 0.0f;
        float m_previousTime = 0.0f;
        float m_playbackSpeed = 1.0f;
        bool m_looping = false;
        bool m_atStartOfPlayback = false;
        bool m_updating = false;

        // Cached state from last Update() or SetTime()
        mutable CameraKeyframe m_cachedCamera{};
        mutable bool m_hasCameraState = false;
    };

    // ============================================================================
    // SequencerManager (singleton)
    // ============================================================================

    class SequencerManager : public ISequenceService
    {
      public:
        static SequencerManager& GetInstance();
        bool RegisterSequence(const SequenceDefinition& definition) override;
        bool SeekSequence(const std::string& name, float seconds) override;

        Sequence* CreateSequence(const std::string& name);
        Sequence* GetSequence(const std::string& name);
        void RemoveSequence(const std::string& name);

        bool PlaySequence(const std::string& name) override;
        void StopSequence(const std::string& name) override;
        void PauseSequence(const std::string& name);
        void StopAll() override;

        /**
         * @brief Destroy every sequence and discard queued cues while module code is still resident.
         *
         * Sequence callbacks may be std::function targets implemented by a hot-loaded game module.
         * The engine must call this before unloading module DLLs so callback destructors never jump
         * into an unmapped image during process-static teardown.
         */
        void ClearSequences();

        void Update(float deltaTime);
        bool IsAnyCutscenePlaying() const;
        Sequence* GetActiveSequence();

        /**
         * @brief Attach the non-owning runtime audio service.
         * [game/update thread] EngineRuntime owns and must outlive the backend.
         * Passing nullptr detaches it and discards pending cues deterministically.
         */
        void SetAudioBackend(Spark::Audio::IAudioBackend* backend);

        /**
         * @brief Bind an ECS World to all managed sequences for entity track evaluation.
         */
        void SetWorld(::World* world)
        {
            m_world = world;
            for (auto& [name, seq] : m_sequences)
            {
                if (seq)
                {
                    seq->SetWorld(world);
                }
            }
        }
        ::World* GetWorld() const { return m_world; }

        /**
         * @brief Deliver queued cues to the attached audio service exactly once.
         * [game/update thread] Invoke after any worker Sequencer update joins.
         * With no service, queued cues are consumed silently.
         */
        void DispatchPendingAudioCues();

        // Console integration
        std::string Console_ListSequences() const override;
        std::string Console_GetSequenceInfo(const std::string& name) const override;

      private:
        SequencerManager() = default;
        void QueueAudioCue(const AudioCue& cue);

        // Manager owns sequences. Update retains a shared reference across callbacks
        // which may remove or replace the current entry on the game thread.
        std::unordered_map<std::string, std::shared_ptr<Sequence>> m_sequences;
        bool m_updating = false;
        ::World* m_world = nullptr;                            ///< Non-owning ECS World for entity track evaluation
        Spark::Audio::IAudioBackend* m_audioBackend = nullptr; ///< Non-owning EngineRuntime service
        std::vector<AudioCue> m_pendingAudioCues;
        std::mutex m_audioQueueMutex;
    };

} // namespace Spark::Cinematic
