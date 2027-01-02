/**
 * @file Sequencer.cpp
 * @brief Implementation of the cinematic sequencer system
 */

#include "Sequencer.h"
#include "../ECS/Components.h"
#include "../../Audio/IAudioBackend.h"
#include "../../Core/EngineContext.h"
#include "../../Core/SafeCast.h"
#include "../../Utils/LogMacros.h"

#include <sstream>
#include <limits>

namespace Spark::Cinematic
{

    // ============================================================================
    // Interpolation Helpers
    // ============================================================================

    namespace
    {

        float Lerp(float a, float b, float t)
        {
            return a + (b - a) * t;
        }

        XMFLOAT3 LerpVec3(const XMFLOAT3& a, const XMFLOAT3& b, float t)
        {
            return {Lerp(a.x, b.x, t), Lerp(a.y, b.y, t), Lerp(a.z, b.z, t)};
        }

        /// Catmull-Rom spline interpolation for XMFLOAT3
        XMFLOAT3 CatmullRomVec3(const XMFLOAT3& p0, const XMFLOAT3& p1, const XMFLOAT3& p2, const XMFLOAT3& p3, float t)
        {
            float t2 = t * t;
            float t3 = t2 * t;

            auto interp = [&](float v0, float v1, float v2, float v3) -> float
            {
                return 0.5f * ((2.0f * v1) + (-v0 + v2) * t + (2.0f * v0 - 5.0f * v1 + 4.0f * v2 - v3) * t2 +
                               (-v0 + 3.0f * v1 - 3.0f * v2 + v3) * t3);
            };

            return {interp(p0.x, p1.x, p2.x, p3.x), interp(p0.y, p1.y, p2.y, p3.y), interp(p0.z, p1.z, p2.z, p3.z)};
        }

        /// Cubic Bezier (Hermite-style with auto tangents) for XMFLOAT3
        XMFLOAT3 CubicBezierVec3(const XMFLOAT3& a, const XMFLOAT3& b, float t)
        {
            // Simplified cubic ease: smoothstep-like interpolation
            float s = t * t * (3.0f - 2.0f * t);
            return LerpVec3(a, b, s);
        }

        // Property tracks have one value per timestamp. Cues, in contrast,
        // can legitimately contain multiple events at the same time.
        template <typename Key> void InsertKeyframe(std::vector<Key>& keys, const Key& key)
        {
            if (!std::isfinite(key.time) || key.time < 0.0f)
            {
                return;
            }
            const auto it = std::lower_bound(keys.begin(), keys.end(), key.time,
                                             [](const Key& k, float time) { return k.time < time; });
            if (it != keys.end() && it->time == key.time)
            {
                *it = key;
            }
            else
            {
                keys.insert(it, key);
            }
        }

        /// Normalized time between two keyframes
        float NormalizedTime(float time, float t0, float t1)
        {
            if (t1 <= t0)
            {
                return 1.0f;
            }
            return std::clamp((time - t0) / (t1 - t0), 0.0f, 1.0f);
        }

        /// Evaluate a sorted vector of VectorKeyframes at a given time
        XMFLOAT3 EvaluateVectorKeys(const std::vector<VectorKeyframe>& keys, float time, const XMFLOAT3& defaultVal)
        {
            if (keys.empty())
            {
                return defaultVal;
            }
            if (time <= keys.front().time)
            {
                return keys.front().value;
            }
            if (time >= keys.back().time)
            {
                return keys.back().value;
            }

            // Find the two surrounding keyframes
            for (size_t i = 0; i + 1 < keys.size(); ++i)
            {
                if (time >= keys[i].time && time <= keys[i + 1].time)
                {
                    float t = NormalizedTime(time, keys[i].time, keys[i + 1].time);
                    switch (keys[i + 1].interpolation)
                    {
                    case InterpolationMode::Step:
                        return keys[i].value;
                    case InterpolationMode::CubicBezier:
                        return CubicBezierVec3(keys[i].value, keys[i + 1].value, t);
                    case InterpolationMode::Linear:
                    default:
                        return LerpVec3(keys[i].value, keys[i + 1].value, t);
                    }
                }
            }
            return keys.back().value;
        }

    } // anonymous namespace

    // ============================================================================
    // CameraPathTrack
    // ============================================================================

    float CameraPathTrack::GetDuration() const
    {
        return m_keyframes.empty() ? 0.0f : m_keyframes.back().time;
    }

    void CameraPathTrack::AddKeyframe(const CameraKeyframe& kf)
    {
        InsertKeyframe(m_keyframes, kf);
    }

    void CameraPathTrack::RemoveKeyframe(int index)
    {
        if (index >= 0 && index < static_cast<int>(m_keyframes.size()))
        {
            m_keyframes.erase(m_keyframes.begin() + index);
        }
    }

    CameraKeyframe CameraPathTrack::Evaluate(float time) const
    {
        if (m_keyframes.empty())
        {
            return {};
        }
        if (m_keyframes.size() == 1 || time <= m_keyframes.front().time)
        {
            return m_keyframes.front();
        }
        if (time >= m_keyframes.back().time)
        {
            return m_keyframes.back();
        }

        // Find surrounding keyframes
        size_t idx = 0;
        for (size_t i = 0; i + 1 < m_keyframes.size(); ++i)
        {
            if (time >= m_keyframes[i].time && time <= m_keyframes[i + 1].time)
            {
                idx = i;
                break;
            }
        }

        const auto& a = m_keyframes[idx];
        const auto& b = m_keyframes[idx + 1];
        float t = NormalizedTime(time, a.time, b.time);

        CameraKeyframe result;
        result.time = time;

        switch (b.interpolation)
        {
        case InterpolationMode::Step:
            return a;

        case InterpolationMode::CatmullRom:
        {
            // Use surrounding keyframes for Catmull-Rom (clamp at boundaries)
            size_t i0 = (idx > 0) ? idx - 1 : 0;
            size_t i3 = std::min(idx + 2, m_keyframes.size() - 1);
            const auto& p0 = m_keyframes[i0];
            const auto& p3 = m_keyframes[i3];

            result.position = CatmullRomVec3(p0.position, a.position, b.position, p3.position, t);
            result.lookAt = CatmullRomVec3(p0.lookAt, a.lookAt, b.lookAt, p3.lookAt, t);
            result.fov = Lerp(a.fov, b.fov, t);
            result.roll = Lerp(a.roll, b.roll, t);
            break;
        }

        case InterpolationMode::CubicBezier:
            result.position = CubicBezierVec3(a.position, b.position, t);
            result.lookAt = CubicBezierVec3(a.lookAt, b.lookAt, t);
            result.fov = Lerp(a.fov, b.fov, t);
            result.roll = Lerp(a.roll, b.roll, t);
            break;

        case InterpolationMode::Linear:
        default:
            result.position = LerpVec3(a.position, b.position, t);
            result.lookAt = LerpVec3(a.lookAt, b.lookAt, t);
            result.fov = Lerp(a.fov, b.fov, t);
            result.roll = Lerp(a.roll, b.roll, t);
            break;
        }

        return result;
    }

    // ============================================================================
    // EntityTransformTrack
    // ============================================================================

    float EntityTransformTrack::GetDuration() const
    {
        float dur = 0.0f;
        if (!m_positionKeys.empty())
        {
            dur = std::max(dur, m_positionKeys.back().time);
        }
        if (!m_rotationKeys.empty())
        {
            dur = std::max(dur, m_rotationKeys.back().time);
        }
        if (!m_scaleKeys.empty())
        {
            dur = std::max(dur, m_scaleKeys.back().time);
        }
        return dur;
    }

    void EntityTransformTrack::AddPositionKeyframe(const VectorKeyframe& kf)
    {
        InsertKeyframe(m_positionKeys, kf);
    }

    void EntityTransformTrack::AddRotationKeyframe(const VectorKeyframe& kf)
    {
        InsertKeyframe(m_rotationKeys, kf);
    }

    void EntityTransformTrack::AddScaleKeyframe(const VectorKeyframe& kf)
    {
        InsertKeyframe(m_scaleKeys, kf);
    }

    XMFLOAT3 EntityTransformTrack::EvaluatePosition(float time) const
    {
        return EvaluateVectorKeys(m_positionKeys, time, {0, 0, 0});
    }

    XMFLOAT3 EntityTransformTrack::EvaluateRotation(float time) const
    {
        return EvaluateVectorKeys(m_rotationKeys, time, {0, 0, 0});
    }

    XMFLOAT3 EntityTransformTrack::EvaluateScale(float time) const
    {
        return EvaluateVectorKeys(m_scaleKeys, time, {1, 1, 1});
    }

    // ============================================================================
    // EntityPropertyTrack
    // ============================================================================

    float EntityPropertyTrack::GetDuration() const
    {
        return m_keyframes.empty() ? 0.0f : m_keyframes.back().time;
    }

    void EntityPropertyTrack::AddKeyframe(const PropertyKeyframe& kf)
    {
        InsertKeyframe(m_keyframes, kf);
    }

    float EntityPropertyTrack::Evaluate(float time) const
    {
        if (m_keyframes.empty())
        {
            return 0.0f;
        }
        if (time <= m_keyframes.front().time)
        {
            return m_keyframes.front().value;
        }
        if (time >= m_keyframes.back().time)
        {
            return m_keyframes.back().value;
        }

        for (size_t i = 0; i + 1 < m_keyframes.size(); ++i)
        {
            if (time >= m_keyframes[i].time && time <= m_keyframes[i + 1].time)
            {
                float t = NormalizedTime(time, m_keyframes[i].time, m_keyframes[i + 1].time);
                switch (m_keyframes[i + 1].interpolation)
                {
                case InterpolationMode::Step:
                    return m_keyframes[i].value;
                case InterpolationMode::CubicBezier:
                {
                    float s = t * t * (3.0f - 2.0f * t);
                    return Lerp(m_keyframes[i].value, m_keyframes[i + 1].value, s);
                }
                case InterpolationMode::Linear:
                default:
                    return Lerp(m_keyframes[i].value, m_keyframes[i + 1].value, t);
                }
            }
        }
        return m_keyframes.back().value;
    }

    // ============================================================================
    // AudioCueTrack
    // ============================================================================

    float AudioCueTrack::GetDuration() const
    {
        return m_cues.empty() ? 0.0f : m_cues.back().time;
    }

    void AudioCueTrack::AddCue(const AudioCue& cue)
    {
        if (!std::isfinite(cue.time) || cue.time < 0.0f)
        {
            return;
        }
        auto it = std::lower_bound(m_cues.begin(), m_cues.end(), cue.time,
                                   [](const AudioCue& c, float t) { return c.time < t; });
        m_cues.insert(it, cue);
    }

    std::vector<const AudioCue*> AudioCueTrack::GetTriggeredCues(float prevTime, float currentTime) const
    {
        std::vector<const AudioCue*> triggered;
        for (const auto& cue : m_cues)
        {
            if (cue.time > prevTime && cue.time <= currentTime)
            {
                triggered.push_back(&cue);
            }
        }
        return triggered;
    }

    // ============================================================================
    // EventTrack
    // ============================================================================

    float EventTrack::GetDuration() const
    {
        return m_cues.empty() ? 0.0f : m_cues.back().time;
    }

    void EventTrack::AddCue(const EventCue& cue)
    {
        if (!std::isfinite(cue.time) || cue.time < 0.0f)
        {
            return;
        }
        auto it = std::lower_bound(m_cues.begin(), m_cues.end(), cue.time,
                                   [](const EventCue& c, float t) { return c.time < t; });
        m_cues.insert(it, cue);
    }

    std::vector<const EventCue*> EventTrack::GetTriggeredCues(float prevTime, float currentTime) const
    {
        std::vector<const EventCue*> triggered;
        for (const auto& cue : m_cues)
        {
            if (cue.time > prevTime && cue.time <= currentTime)
            {
                triggered.push_back(&cue);
            }
        }
        return triggered;
    }

    // ============================================================================
    // SubtitleTrack
    // ============================================================================

    float SubtitleTrack::GetDuration() const
    {
        float dur = 0.0f;
        for (const auto& s : m_subtitles)
        {
            dur = std::max(dur, s.endTime);
        }
        return dur;
    }

    void SubtitleTrack::AddSubtitle(const SubtitleCue& cue)
    {
        if (std::isfinite(cue.startTime) && std::isfinite(cue.endTime) && cue.startTime >= 0.0f &&
            cue.endTime >= cue.startTime)
        {
            m_subtitles.push_back(cue);
        }
    }

    const SubtitleCue* SubtitleTrack::GetActiveSubtitle(float time) const
    {
        for (const auto& s : m_subtitles)
        {
            if (time >= s.startTime && time <= s.endTime)
            {
                return &s;
            }
        }
        return nullptr;
    }

    // ============================================================================
    // FadeTrack
    // ============================================================================

    float FadeTrack::GetDuration() const
    {
        return m_keyframes.empty() ? 0.0f : m_keyframes.back().time;
    }

    void FadeTrack::AddKeyframe(const FadeKeyframe& kf)
    {
        InsertKeyframe(m_keyframes, kf);
    }

    FadeKeyframe FadeTrack::Evaluate(float time) const
    {
        if (m_keyframes.empty())
        {
            return {0.0f, 0.0f, {0, 0, 0}, InterpolationMode::Linear};
        }
        if (time <= m_keyframes.front().time)
        {
            return m_keyframes.front();
        }
        if (time >= m_keyframes.back().time)
        {
            return m_keyframes.back();
        }

        for (size_t i = 0; i + 1 < m_keyframes.size(); ++i)
        {
            if (time >= m_keyframes[i].time && time <= m_keyframes[i + 1].time)
            {
                float t = NormalizedTime(time, m_keyframes[i].time, m_keyframes[i + 1].time);
                const auto& a = m_keyframes[i];
                const auto& b = m_keyframes[i + 1];

                FadeKeyframe result;
                result.time = time;

                if (b.interpolation == InterpolationMode::Step)
                {
                    result.opacity = a.opacity;
                    result.color = a.color;
                }
                else
                {
                    if (b.interpolation == InterpolationMode::CubicBezier)
                    {
                        t = t * t * (3.0f - 2.0f * t);
                    }
                    result.opacity = Lerp(a.opacity, b.opacity, t);
                    result.color = LerpVec3(a.color, b.color, t);
                }
                return result;
            }
        }
        return m_keyframes.back();
    }

    // ============================================================================
    // Sequence
    // ============================================================================

    Sequence::Sequence(const std::string& name) : m_name(name)
    {
        SPARK_LOG_DEBUG(Spark::LogCategory::Cinematic, "Sequence created: %s", name.c_str());
    }

    CameraPathTrack* Sequence::AddCameraTrack(const std::string& trackName)
    {
        auto track = std::make_unique<CameraPathTrack>();
        track->name = trackName;
        auto* ptr = track.get();
        m_tracks.push_back(std::move(track));
        return ptr;
    }

    EntityTransformTrack* Sequence::AddEntityTransformTrack(const std::string& trackName, uint32_t entityID)
    {
        auto track = std::make_unique<EntityTransformTrack>();
        track->name = trackName;
        track->targetEntityID = entityID;
        auto* ptr = track.get();
        m_tracks.push_back(std::move(track));
        return ptr;
    }

    EntityPropertyTrack* Sequence::AddEntityPropertyTrack(const std::string& trackName, uint32_t entityID,
                                                          const std::string& property)
    {
        auto track = std::make_unique<EntityPropertyTrack>();
        track->name = trackName;
        track->targetEntityID = entityID;
        track->propertyName = property;
        auto* ptr = track.get();
        m_tracks.push_back(std::move(track));
        return ptr;
    }

    AudioCueTrack* Sequence::AddAudioCueTrack(const std::string& trackName)
    {
        auto track = std::make_unique<AudioCueTrack>();
        track->name = trackName;
        auto* ptr = track.get();
        m_tracks.push_back(std::move(track));
        return ptr;
    }

    EventTrack* Sequence::AddEventTrack(const std::string& trackName)
    {
        auto track = std::make_unique<EventTrack>();
        track->name = trackName;
        auto* ptr = track.get();
        m_tracks.push_back(std::move(track));
        return ptr;
    }

    SubtitleTrack* Sequence::AddSubtitleTrack(const std::string& trackName)
    {
        auto track = std::make_unique<SubtitleTrack>();
        track->name = trackName;
        auto* ptr = track.get();
        m_tracks.push_back(std::move(track));
        return ptr;
    }

    FadeTrack* Sequence::AddFadeTrack(const std::string& trackName)
    {
        auto track = std::make_unique<FadeTrack>();
        track->name = trackName;
        auto* ptr = track.get();
        m_tracks.push_back(std::move(track));
        return ptr;
    }

    void Sequence::Play()
    {
        if (m_playState == SequencePlayState::Paused)
        {
            m_playState = SequencePlayState::Playing;
            return;
        }
        m_currentTime = 0.0f;
        m_previousTime = 0.0f;
        m_atStartOfPlayback = true;
        m_playState = SequencePlayState::Playing;
        SPARK_LOG_INFO(Spark::LogCategory::Cinematic, "Sequence '%s' started (duration=%.2fs, tracks=%zu)",
                       m_name.c_str(), GetDuration(), m_tracks.size());
    }

    void Sequence::Pause()
    {
        if (m_playState == SequencePlayState::Playing)
        {
            m_playState = SequencePlayState::Paused;
            SPARK_LOG_INFO(Spark::LogCategory::Cinematic, "Sequence '%s' paused at %.2fs", m_name.c_str(),
                           m_currentTime);
        }
    }

    void Sequence::Stop()
    {
        SPARK_LOG_INFO(Spark::LogCategory::Cinematic, "Sequence '%s' stopped", m_name.c_str());
        m_playState = SequencePlayState::Stopped;
        m_currentTime = 0.0f;
        m_previousTime = 0.0f;
        m_atStartOfPlayback = false;
        m_hasCameraState = false;
    }

    void Sequence::SetTime(float time)
    {
        if (!std::isfinite(time))
        {
            return;
        }
        float duration = GetDuration();
        m_currentTime = std::clamp(time, 0.0f, duration);
        m_previousTime = m_currentTime;
        m_atStartOfPlayback = false;

        // Re-evaluate camera and entity tracks even when paused/stopped so scrubbing
        // reflects the sought frame immediately (AU-MED-41, P1-4).
        EvaluateCameraTrack();
        EvaluateEntityTracks();
    }

    void Sequence::SetPlaybackSpeed(float speed)
    {
        if (std::isfinite(speed))
        {
            m_playbackSpeed = speed;
        }
    }

    void Sequence::SetLooping(bool loop)
    {
        m_looping = loop;
    }

    void Sequence::FireCuesInRange(float startTime, float endTime, bool inclusiveStart)
    {
        std::vector<EventCue> pendingEvents;
        std::vector<AudioCue> pendingAudio;

        for (const auto& track : m_tracks)
        {
            if (!track->enabled)
            {
                continue;
            }

            if (track->GetType() == TrackType::Event && m_eventCallback)
            {
                auto* eventTrack = Spark::CheckedCast<EventTrack*>(track.get());
                for (const auto& cue : eventTrack->GetCues())
                {
                    const bool afterStart = inclusiveStart ? (cue.time >= startTime) : (cue.time > startTime);
                    if (afterStart && cue.time <= endTime)
                    {
                        pendingEvents.push_back(cue);
                    }
                }
            }

            if (track->GetType() == TrackType::AudioCue && (m_audioDispatchCallback || m_audioCallback))
            {
                auto* audioTrack = Spark::CheckedCast<AudioCueTrack*>(track.get());
                for (const auto& cue : audioTrack->GetCues())
                {
                    const bool afterStart = inclusiveStart ? (cue.time >= startTime) : (cue.time > startTime);
                    if (afterStart && cue.time <= endTime)
                    {
                        pendingAudio.push_back(cue);
                    }
                }
            }
        }

        const auto eventCallback = m_eventCallback;
        const auto audioDispatchCallback = m_audioDispatchCallback;
        const auto audioCallback = m_audioCallback;
        for (const auto& cue : pendingEvents)
        {
            if (eventCallback)
            {
                (*eventCallback)(cue.eventName, cue.parameters);
            }
        }

        for (const auto& cue : pendingAudio)
        {
            if (audioDispatchCallback)
            {
                (*audioDispatchCallback)(cue);
            }
            // Public callbacks are observers and cannot replace the
            // production service wiring installed by the manager.
            if (audioCallback)
            {
                (*audioCallback)(cue);
            }
        }
    }

    void Sequence::EvaluateCameraTrack()
    {
        m_hasCameraState = false;
        for (const auto& track : m_tracks)
        {
            if (!track->enabled)
            {
                continue;
            }
            if (track->GetType() == TrackType::CameraPath)
            {
                auto* camTrack = Spark::CheckedCast<CameraPathTrack*>(track.get());
                if (!camTrack->GetKeyframes().empty())
                {
                    m_cachedCamera = camTrack->Evaluate(m_currentTime);
                    m_hasCameraState = true;
                    break; // Use first camera track
                }
            }
        }
    }

    void Sequence::EvaluateEntityTracks()
    {
        ::World* world = m_world;
        if (!world)
        {
            if (auto* ctx = EngineContext::Get())
            {
                world = ctx->GetWorld();
            }
        }
        if (!world)
        {
            return;
        }

        auto& registry = world->GetRegistry();

        for (const auto& track : m_tracks)
        {
            if (!track->enabled)
            {
                continue;
            }

            if (track->GetType() == TrackType::EntityTransform)
            {
                auto* tfTrack = Spark::CheckedCast<EntityTransformTrack*>(track.get());
                const auto ent = static_cast<entt::entity>(tfTrack->targetEntityID);
                if (!registry.valid(ent))
                {
                    continue;
                }

                if (auto* tf = registry.try_get<Transform>(ent))
                {
                    bool modified = false;
                    if (tfTrack->HasPositionKeys())
                    {
                        tf->position = tfTrack->EvaluatePosition(m_currentTime);
                        modified = true;
                    }
                    if (tfTrack->HasRotationKeys())
                    {
                        tf->rotation = tfTrack->EvaluateRotation(m_currentTime);
                        modified = true;
                    }
                    if (tfTrack->HasScaleKeys())
                    {
                        tf->scale = tfTrack->EvaluateScale(m_currentTime);
                        modified = true;
                    }
                    if (modified)
                    {
                        if (auto* mr = registry.try_get<MeshRenderer>(ent))
                        {
                            mr->worldMatrixDirty = true;
                        }
                    }
                }
            }
            else if (track->GetType() == TrackType::EntityProperty)
            {
                auto* propTrack = Spark::CheckedCast<EntityPropertyTrack*>(track.get());
                if (propTrack->GetKeyframes().empty())
                {
                    continue;
                }

                const auto ent = static_cast<entt::entity>(propTrack->targetEntityID);
                if (!registry.valid(ent))
                {
                    continue;
                }

                const float val = propTrack->Evaluate(m_currentTime);
                const std::string& prop = propTrack->propertyName;

                if (prop == "visible" || prop == "MeshRenderer.visible")
                {
                    if (auto* mr = registry.try_get<MeshRenderer>(ent))
                    {
                        mr->visible = (val >= 0.5f);
                    }
                }
                else if (prop == "emissive" || prop == "MeshRenderer.emissive")
                {
                    if (auto* mr = registry.try_get<MeshRenderer>(ent))
                    {
                        mr->emissive = val;
                    }
                }
                else if (prop == "fov" || prop == "Camera.fov")
                {
                    if (auto* cam = registry.try_get<Camera>(ent))
                    {
                        cam->fov = val;
                    }
                }
                else if (prop == "intensity" || prop == "LightComponent.intensity")
                {
                    if (auto* light = registry.try_get<LightComponent>(ent))
                    {
                        light->intensity = val;
                    }
                }
                else if (prop == "range" || prop == "LightComponent.range")
                {
                    if (auto* light = registry.try_get<LightComponent>(ent))
                    {
                        light->range = val;
                    }
                }
                else if (prop == "health" || prop == "HealthComponent.health")
                {
                    if (auto* hp = registry.try_get<HealthComponent>(ent))
                    {
                        hp->SetHealth(val);
                    }
                }
                else if (prop == "volume" || prop == "AudioSourceComponent.volume")
                {
                    if (auto* audio = registry.try_get<AudioSourceComponent>(ent))
                    {
                        audio->volume = val;
                    }
                }
                else if (prop == "pitch" || prop == "AudioSourceComponent.pitch")
                {
                    if (auto* audio = registry.try_get<AudioSourceComponent>(ent))
                    {
                        audio->pitch = val;
                    }
                }
                else if (prop == "active" || prop == "ActiveComponent.active")
                {
                    if (auto* active = registry.try_get<ActiveComponent>(ent))
                    {
                        active->active = (val >= 0.5f);
                    }
                }
                else if (auto* tf = registry.try_get<Transform>(ent))
                {
                    bool tfChanged = false;
                    if (prop == "position.x")
                    {
                        tf->position.x = val;
                        tfChanged = true;
                    }
                    else if (prop == "position.y")
                    {
                        tf->position.y = val;
                        tfChanged = true;
                    }
                    else if (prop == "position.z")
                    {
                        tf->position.z = val;
                        tfChanged = true;
                    }
                    else if (prop == "rotation.x")
                    {
                        tf->rotation.x = val;
                        tfChanged = true;
                    }
                    else if (prop == "rotation.y")
                    {
                        tf->rotation.y = val;
                        tfChanged = true;
                    }
                    else if (prop == "rotation.z")
                    {
                        tf->rotation.z = val;
                        tfChanged = true;
                    }
                    else if (prop == "scale.x")
                    {
                        tf->scale.x = val;
                        tfChanged = true;
                    }
                    else if (prop == "scale.y")
                    {
                        tf->scale.y = val;
                        tfChanged = true;
                    }
                    else if (prop == "scale.z")
                    {
                        tf->scale.z = val;
                        tfChanged = true;
                    }
                    if (tfChanged)
                    {
                        if (auto* mr = registry.try_get<MeshRenderer>(ent))
                        {
                            mr->worldMatrixDirty = true;
                        }
                    }
                }
            }
        }
    }

    void Sequence::Update(float deltaTime)
    {
        if (m_playState != SequencePlayState::Playing || m_updating || !std::isfinite(deltaTime) || deltaTime < 0.0f)
        {
            return;
        }
        m_updating = true;
        struct UpdateGuard
        {
            bool& updating;
            ~UpdateGuard() { updating = false; }
        } guard{m_updating};

        const bool inclusiveStart = m_atStartOfPlayback;
        m_atStartOfPlayback = false;

        m_previousTime = m_currentTime;
        const double rawNextTime =
            static_cast<double>(m_currentTime) + static_cast<double>(deltaTime) * m_playbackSpeed;
        const float duration = GetDuration();

        if (m_looping && duration > 0.0f && rawNextTime >= duration)
        {
            // Wrap cleanly across loop boundary: fire [prevTime, duration], then [0.0f, wrappedTime]
            auto wrappedTime = static_cast<float>(std::fmod(rawNextTime, duration));
            if (wrappedTime < 0.0f)
            {
                wrappedTime += duration;
            }

            m_currentTime = wrappedTime;
            EvaluateCameraTrack();
            EvaluateEntityTracks();

            SPARK_LOG_DEBUG(Spark::LogCategory::Cinematic, "Sequence '%s' looping (wrapped to %.3fs)", m_name.c_str(),
                            wrappedTime);
            FireCuesInRange(m_previousTime, duration, inclusiveStart);
            FireCuesInRange(0.0f, wrappedTime, true);
            return;
        }

        const bool reachedEnd = (duration <= 0.0f || (!m_looping && rawNextTime >= duration));
        m_currentTime = reachedEnd ? duration
                                   : static_cast<float>(std::clamp(
                                         rawNextTime, 0.0, static_cast<double>(std::numeric_limits<float>::max())));

        // Update cached camera and entity tracks for the current timeline position
        EvaluateCameraTrack();
        EvaluateEntityTracks();

        if (reachedEnd)
        {
            SPARK_LOG_INFO(Spark::LogCategory::Cinematic, "Sequence '%s' finished (duration=%.2fs)", m_name.c_str(),
                           duration);
            m_playState = SequencePlayState::Stopped;
        }
        // Callbacks may restart playback or remove the manager's sequence entry.
        FireCuesInRange(m_previousTime, m_currentTime, inclusiveStart);
    }

    void Sequence::SetEventCallback(EventCallback callback)
    {
        m_eventCallback = callback ? std::make_shared<EventCallback>(std::move(callback)) : nullptr;
    }

    void Sequence::SetAudioCallback(AudioCallback callback)
    {
        m_audioCallback = callback ? std::make_shared<AudioCallback>(std::move(callback)) : nullptr;
    }

    void Sequence::SetAudioDispatchCallback(AudioCallback callback)
    {
        m_audioDispatchCallback = callback ? std::make_shared<AudioCallback>(std::move(callback)) : nullptr;
    }

    float Sequence::GetDuration() const
    {
        float maxDur = 0.0f;
        for (const auto& track : m_tracks)
        {
            maxDur = std::max(maxDur, track->GetDuration());
        }
        return maxDur;
    }

    const CameraKeyframe* Sequence::GetCurrentCameraState() const
    {
        return m_hasCameraState ? &m_cachedCamera : nullptr;
    }

    const SubtitleCue* Sequence::GetCurrentSubtitle() const
    {
        for (const auto& track : m_tracks)
        {
            if (!track->enabled || track->GetType() != TrackType::Subtitle)
            {
                continue;
            }
            auto* subTrack = Spark::CheckedCast<SubtitleTrack*>(track.get());
            const SubtitleCue* active = subTrack->GetActiveSubtitle(m_currentTime);
            if (active)
            {
                return active;
            }
        }
        return nullptr;
    }

    FadeKeyframe Sequence::GetCurrentFade() const
    {
        for (const auto& track : m_tracks)
        {
            if (!track->enabled || track->GetType() != TrackType::Fade)
            {
                continue;
            }
            auto* fadeTrack = Spark::CheckedCast<FadeTrack*>(track.get());
            return fadeTrack->Evaluate(m_currentTime);
        }
        return {0.0f, 0.0f, {0, 0, 0}, InterpolationMode::Linear};
    }

    // ============================================================================
    // SequencerManager
    // ============================================================================

    SequencerManager& SequencerManager::GetInstance()
    {
        static SequencerManager instance;
        return instance;
    }

    bool SequencerManager::RegisterSequence(const SequenceDefinition& definition)
    {
        if (definition.name.empty() || (!definition.cameras.empty() && definition.cameraTrack.empty()) ||
            (!definition.subtitles.empty() && definition.subtitleTrack.empty()) ||
            (!definition.fades.empty() && definition.fadeTrack.empty()) ||
            (!definition.events.empty() && definition.eventTrack.empty()))
        {
            return false;
        }
        auto sequence = std::make_shared<Sequence>(definition.name);
        sequence->SetWorld(m_world);
        sequence->SetAudioDispatchCallback([this](const AudioCue& cue) { QueueAudioCue(cue); });
        if (!definition.cameras.empty())
        {
            auto* track = sequence->AddCameraTrack(definition.cameraTrack);
            for (const auto& frame : definition.cameras)
            {
                track->AddKeyframe(frame);
            }
        }
        if (!definition.subtitles.empty())
        {
            auto* track = sequence->AddSubtitleTrack(definition.subtitleTrack);
            for (const auto& cue : definition.subtitles)
            {
                track->AddSubtitle(cue);
            }
        }
        if (!definition.fades.empty())
        {
            auto* track = sequence->AddFadeTrack(definition.fadeTrack);
            for (const auto& frame : definition.fades)
            {
                track->AddKeyframe(frame);
            }
        }
        if (!definition.events.empty())
        {
            auto* track = sequence->AddEventTrack(definition.eventTrack);
            for (const auto& cue : definition.events)
            {
                track->AddCue(cue);
            }
        }
        m_sequences[definition.name] = std::move(sequence);
        return true;
    }

    bool SequencerManager::SeekSequence(const std::string& name, float seconds)
    {
        auto* sequence = GetSequence(name);
        if (!sequence || !std::isfinite(seconds))
        {
            return false;
        }
        sequence->SetTime(seconds);
        return true;
    }

    Sequence* SequencerManager::CreateSequence(const std::string& name)
    {
        SPARK_LOG_INFO(Spark::LogCategory::Cinematic, "Creating sequence '%s'", name.c_str());
        auto seq = std::make_shared<Sequence>(name);
        seq->SetWorld(m_world);
        seq->SetAudioDispatchCallback([this](const AudioCue& cue) { QueueAudioCue(cue); });
        auto* ptr = seq.get();
        m_sequences[name] = std::move(seq);
        return ptr;
    }

    Sequence* SequencerManager::GetSequence(const std::string& name)
    {
        auto it = m_sequences.find(name);
        return (it != m_sequences.end()) ? it->second.get() : nullptr;
    }

    void SequencerManager::RemoveSequence(const std::string& name)
    {
        SPARK_LOG_DEBUG(Spark::LogCategory::Cinematic, "Removing sequence '%s'", name.c_str());
        m_sequences.erase(name);
    }

    bool SequencerManager::PlaySequence(const std::string& name)
    {
        auto* seq = GetSequence(name);
        if (!seq)
        {
            SPARK_LOG_WARN(Spark::LogCategory::Cinematic, "PlaySequence failed: '%s' not found", name.c_str());
            return false;
        }
        seq->Play();
        return true;
    }

    void SequencerManager::StopSequence(const std::string& name)
    {
        auto* seq = GetSequence(name);
        if (seq)
        {
            seq->Stop();
        }
    }

    void SequencerManager::PauseSequence(const std::string& name)
    {
        auto* seq = GetSequence(name);
        if (seq)
        {
            seq->Pause();
        }
    }

    void SequencerManager::StopAll()
    {
        for (auto& [name, seq] : m_sequences)
        {
            seq->Stop();
        }
    }

    void SequencerManager::ClearSequences()
    {
        StopAll();
        m_sequences.clear();

        std::lock_guard<std::mutex> lock(m_audioQueueMutex);
        m_pendingAudioCues.clear();
    }

    void SequencerManager::Update(float deltaTime)
    {
        if (m_updating || !std::isfinite(deltaTime) || deltaTime < 0.0f)
        {
            return;
        }
        m_updating = true;
        struct UpdateGuard
        {
            bool& updating;
            ~UpdateGuard() { updating = false; }
        } guard{m_updating};
        // Snapshot active sequence names before ticking callbacks so a callback that
        // calls CreateSequence/RemoveSequence/ClearSequences cannot invalidate m_sequences
        // iterators or dereference a destroyed Sequence (S4-HIGH-01).
        std::vector<std::string> activeNames;
        activeNames.reserve(m_sequences.size());
        for (const auto& [name, seq] : m_sequences)
        {
            if (seq && seq->GetPlayState() == SequencePlayState::Playing)
            {
                activeNames.push_back(name);
            }
        }

        for (const auto& name : activeNames)
        {
            auto it = m_sequences.find(name);
            if (it != m_sequences.end() && it->second && it->second->GetPlayState() == SequencePlayState::Playing)
            {
                const auto sequence = it->second;
                sequence->Update(deltaTime);
            }
        }
    }

    bool SequencerManager::IsAnyCutscenePlaying() const
    {
        for (const auto& [name, seq] : m_sequences)
        {
            if (seq->GetPlayState() == SequencePlayState::Playing)
            {
                return true;
            }
        }
        return false;
    }

    Sequence* SequencerManager::GetActiveSequence()
    {
        for (auto& [name, seq] : m_sequences)
        {
            if (seq->GetPlayState() == SequencePlayState::Playing)
            {
                return seq.get();
            }
        }
        return nullptr;
    }

    void SequencerManager::SetAudioBackend(Spark::Audio::IAudioBackend* backend)
    {
        std::lock_guard<std::mutex> lock(m_audioQueueMutex);
        m_audioBackend = backend;
        m_pendingAudioCues.clear();
    }

    void SequencerManager::QueueAudioCue(const AudioCue& cue)
    {
        std::lock_guard<std::mutex> lock(m_audioQueueMutex);
        m_pendingAudioCues.push_back(cue);
    }

    void SequencerManager::DispatchPendingAudioCues()
    {
        std::vector<AudioCue> cues;
        Spark::Audio::IAudioBackend* backend = nullptr;
        {
            std::lock_guard<std::mutex> lock(m_audioQueueMutex);
            cues.swap(m_pendingAudioCues);
            backend = m_audioBackend;
        }

        if (!backend)
        {
            return;
        }

        for (const auto& cue : cues)
        {
            if (cue.soundName.empty())
            {
                SPARK_LOG_WARN(Spark::LogCategory::Cinematic, "Ignoring sequencer audio cue with empty sound name");
                continue;
            }

            const float volume = std::isfinite(cue.volume) ? std::clamp(cue.volume, 0.0f, 1.0f) : 1.0f;
            if (cue.is3D)
            {
                backend->PlaySound3D(cue.soundName, cue.position.x, cue.position.y, cue.position.z, volume, 1.0f,
                                     false);
            }
            else
            {
                backend->PlaySound(cue.soundName, volume, 1.0f, false);
            }
        }
    }

    std::string SequencerManager::Console_ListSequences() const
    {
        if (m_sequences.empty())
        {
            return "No sequences registered.";
        }

        std::ostringstream ss;
        ss << "=== Cinematic Sequences ===\n";
        for (const auto& [name, seq] : m_sequences)
        {
            const char* stateStr = "Stopped";
            if (seq->GetPlayState() == SequencePlayState::Playing)
            {
                stateStr = "Playing";
            }
            else if (seq->GetPlayState() == SequencePlayState::Paused)
            {
                stateStr = "Paused";
            }

            ss << "  " << name << " [" << stateStr << "] " << seq->GetDuration() << "s, " << seq->GetTracks().size()
               << " tracks\n";
        }
        return ss.str();
    }

    std::string SequencerManager::Console_GetSequenceInfo(const std::string& name) const
    {
        auto it = m_sequences.find(name);
        if (it == m_sequences.end())
        {
            return "Sequence '" + name + "' not found.";
        }

        const auto& seq = it->second;
        std::ostringstream ss;
        ss << "=== Sequence: " << name << " ===\n";
        ss << "Duration: " << seq->GetDuration() << "s\n";
        ss << "Current Time: " << seq->GetCurrentPlaybackTime() << "s\n";
        ss << "Speed: " << seq->GetPlaybackSpeed() << "x\n";
        ss << "Looping: " << (seq->IsLooping() ? "Yes" : "No") << "\n";
        ss << "Tracks: " << seq->GetTracks().size() << "\n";

        for (const auto& track : seq->GetTracks())
        {
            const char* typeStr = "Unknown";
            switch (track->GetType())
            {
            case TrackType::CameraPath:
                typeStr = "Camera";
                break;
            case TrackType::EntityTransform:
                typeStr = "Transform";
                break;
            case TrackType::EntityProperty:
                typeStr = "Property";
                break;
            case TrackType::AudioCue:
                typeStr = "Audio";
                break;
            case TrackType::Event:
                typeStr = "Event";
                break;
            case TrackType::Subtitle:
                typeStr = "Subtitle";
                break;
            case TrackType::Fade:
                typeStr = "Fade";
                break;
            }
            ss << "  [" << typeStr << "] " << track->name << " (" << track->GetDuration() << "s)"
               << (track->enabled ? "" : " [DISABLED]") << "\n";
        }
        return ss.str();
    }

} // namespace Spark::Cinematic
