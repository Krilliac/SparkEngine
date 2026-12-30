/**
 * @file ReplaySystem.cpp
 * @brief Implementation of the replay recording and playback system
 */

#include "ReplaySystem.h"
#include "../../Utils/Validate.h"
#include "Utils/SaveFileDurability.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <sstream>
#include <unordered_map>
#include <utility>

namespace Spark
{

    // ============================================================================
    // Construction
    // ============================================================================

    ReplaySystem& ReplaySystem::GetInstance()
    {
        static ReplaySystem instance;
        return instance;
    }

    ReplaySystem::ReplaySystem() = default;

    // ============================================================================
    // Recording
    // ============================================================================

    void ReplaySystem::SetRecordInterval(float seconds)
    {
        if (!std::isfinite(seconds) || seconds <= 0.0f)
            return;
        std::lock_guard lock(m_mutex);
        m_recordInterval = seconds;
    }

    void ReplaySystem::StartRecording()
    {
        std::lock_guard lock(m_mutex);
        SPARK_LOG_INFO(Spark::LogCategory::Core, "ReplaySystem::StartRecording");
        m_playbackState = PlaybackState::Stopped;
        m_playbackTime = 0.0f;
        m_currentFrameIndex = 0;
        m_killCamActive = false;
        m_data.frames.clear();
        m_data.events.clear();
        m_data.duration = 0.0f;
        m_frameCounter = 0;
        m_lastRecordTime = -1.0f;
        m_captureTime = 0.0f;
        m_recording = true;
    }

    namespace
    {
        void FinalizeRecordingDuration(ReplayData& data)
        {
            if (!data.frames.empty())
            {
                data.duration = std::max(data.duration, data.frames.back().timestamp);
            }
            // Events can arrive out of timestamp order, including after the last sampled frame.
            for (const auto& event : data.events)
            {
                data.duration = std::max(data.duration, event.timestamp);
            }
        }
    } // namespace

    void ReplaySystem::StopRecording()
    {
        std::lock_guard lock(m_mutex);
        if (!m_recording)
        {
            return;
        }
        m_recording = false;
        FinalizeRecordingDuration(m_data);
        SPARK_LOG_INFO(Spark::LogCategory::Core, "ReplaySystem::StopRecording — %zu frames, %.1fs duration",
                       m_data.frames.size(), m_data.duration);
    }

    bool ReplaySystem::IsRecording() const
    {
        std::lock_guard lock(m_mutex);
        return m_recording;
    }

    void ReplaySystem::RecordFrame(const std::vector<ReplayEntityState>& entities, float timestamp)
    {
        if (!std::isfinite(timestamp) || timestamp < 0.0f || entities.size() > kMaxEntityCount)
        {
            return;
        }
        for (const ReplayEntityState& entity : entities)
        {
            const bool finitePos = std::isfinite(entity.position.x) && std::isfinite(entity.position.y) &&
                                   std::isfinite(entity.position.z);
            const bool finiteRot = std::isfinite(entity.rotation.x) && std::isfinite(entity.rotation.y) &&
                                   std::isfinite(entity.rotation.z) && std::isfinite(entity.rotation.w);
            const bool finiteVel = std::isfinite(entity.velocity.x) && std::isfinite(entity.velocity.y) &&
                                   std::isfinite(entity.velocity.z);
            if (!finitePos || !finiteRot || !finiteVel || !std::isfinite(entity.health))
            {
                return;
            }
        }

        std::lock_guard lock(m_mutex);
        if (!m_recording || m_data.frames.size() >= kMaxFrameCount)
        {
            return;
        }

        // Reject backwards timestamps and throttle recording to the configured interval.
        if (m_lastRecordTime >= 0.0f)
        {
            if (timestamp < m_lastRecordTime || (timestamp - m_lastRecordTime) < m_recordInterval)
            {
                return;
            }
        }

        ReplayFrame frame;
        frame.timestamp = timestamp;
        frame.frameNumber = m_frameCounter++;
        frame.entities = entities;
        m_data.frames.push_back(std::move(frame));
        m_lastRecordTime = timestamp;
        m_data.duration = std::max(m_data.duration, timestamp);
    }

    void ReplaySystem::RecordFrameTick(const std::vector<ReplayEntityState>& entities, float deltaSeconds)
    {
        if (!std::isfinite(deltaSeconds) || deltaSeconds < 0.0f)
            return;
        float timestamp = 0.0f;
        {
            // m_mutex is not recursive, so resolve the timestamp and release it
            // before handing the frame to RecordFrame.
            std::lock_guard lock(m_mutex);
            if (!m_recording)
                return;
            // m_lastRecordTime is negative until the first frame of a recording
            // is stored, which is exactly "StartRecording has just run": the
            // first tick timestamps at zero, every later tick advances by dt.
            timestamp = (m_lastRecordTime < 0.0f) ? 0.0f : m_captureTime + deltaSeconds;
            if (!std::isfinite(timestamp))
            {
                return;
            }
            m_captureTime = timestamp;
        }
        RecordFrame(entities, timestamp);
    }

    void ReplaySystem::RecordEvent(const ReplayEvent& event)
    {
        if (!std::isfinite(event.timestamp) || event.timestamp < 0.0f || !std::isfinite(event.position.x) ||
            !std::isfinite(event.position.y) || !std::isfinite(event.position.z) ||
            event.type.size() > kMaxStringLength || event.data.size() > kMaxStringLength)
        {
            return;
        }
        std::lock_guard lock(m_mutex);
        if (!m_recording || m_data.events.size() >= kMaxEventCount)
        {
            return;
        }
        m_data.events.push_back(event);
        m_data.duration = std::max(m_data.duration, event.timestamp);
    }

    void ReplaySystem::SetMetadata(const std::string& mapName, const std::string& gameMode)
    {
        std::lock_guard lock(m_mutex);
        m_data.mapName = mapName;
        m_data.gameMode = gameMode;
    }

    // ============================================================================
    // Playback
    // ============================================================================

    void ReplaySystem::StartPlayback()
    {
        std::lock_guard lock(m_mutex);
        if (m_recording)
        {
            m_recording = false;
            FinalizeRecordingDuration(m_data);
        }
        m_killCamActive = false;
        m_playbackTime = 0.0f;
        m_currentFrameIndex = 0;
        m_playbackState = PlaybackState::Playing;
    }

    void ReplaySystem::PausePlayback()
    {
        std::lock_guard lock(m_mutex);
        if (m_playbackState == PlaybackState::Playing)
        {
            m_playbackState = PlaybackState::Paused;
        }
    }

    void ReplaySystem::ResumePlayback()
    {
        std::lock_guard lock(m_mutex);
        if (m_playbackState == PlaybackState::Paused)
        {
            m_playbackState = PlaybackState::Playing;
        }
    }

    void ReplaySystem::StopPlayback()
    {
        std::lock_guard lock(m_mutex);
        m_killCamActive = false;
        m_playbackState = PlaybackState::Stopped;
        m_playbackTime = 0.0f;
        m_currentFrameIndex = 0;
    }

    void ReplaySystem::UpdatePlayback(float deltaTime)
    {
        if (!std::isfinite(deltaTime) || deltaTime <= 0.0f)
        {
            return;
        }
        std::lock_guard lock(m_mutex);
        if (m_playbackState != PlaybackState::Playing)
        {
            return;
        }

        const float safeDuration = (std::isfinite(m_data.duration) && m_data.duration > 0.0f) ? m_data.duration : 0.0f;
        const float step = deltaTime * m_playbackSpeed;
        if (!std::isfinite(step))
        {
            m_playbackTime = (m_playbackSpeed >= 0.0f) ? safeDuration : 0.0f;
            m_playbackState = PlaybackState::Stopped;
            m_currentFrameIndex = FindFrameIndex(m_playbackTime);
            return;
        }

        m_playbackTime += step;

        // Clamp and stop at end
        if (!std::isfinite(m_playbackTime) || m_playbackTime >= safeDuration)
        {
            m_playbackTime = safeDuration;
            m_playbackState = PlaybackState::Stopped;
        }
        else if (m_playbackTime < 0.0f)
        {
            m_playbackTime = 0.0f;
            m_playbackState = PlaybackState::Stopped;
        }

        // Update current frame index via binary search
        m_currentFrameIndex = FindFrameIndex(m_playbackTime);
    }

    void ReplaySystem::SeekTo(float timestamp)
    {
        if (!std::isfinite(timestamp))
        {
            return;
        }
        std::lock_guard lock(m_mutex);
        const float safeDuration = (std::isfinite(m_data.duration) && m_data.duration > 0.0f) ? m_data.duration : 0.0f;
        m_playbackTime = std::clamp(timestamp, 0.0f, safeDuration);
        m_currentFrameIndex = FindFrameIndex(m_playbackTime);
    }

    void ReplaySystem::SetPlaybackSpeed(float speed)
    {
        if (!std::isfinite(speed))
        {
            return;
        }
        std::lock_guard lock(m_mutex);
        m_playbackSpeed = std::clamp(speed, -64.0f, 64.0f);
    }

    float ReplaySystem::GetPlaybackSpeed() const
    {
        std::lock_guard lock(m_mutex);
        return m_playbackSpeed;
    }

    PlaybackState ReplaySystem::GetPlaybackState() const
    {
        std::lock_guard lock(m_mutex);
        return m_playbackState;
    }

    float ReplaySystem::GetPlaybackTime() const
    {
        std::lock_guard lock(m_mutex);
        return m_playbackTime;
    }

    float ReplaySystem::GetDuration() const
    {
        std::lock_guard lock(m_mutex);
        return m_data.duration;
    }

    size_t ReplaySystem::GetFrameCount() const
    {
        std::lock_guard lock(m_mutex);
        return m_data.frames.size();
    }

    const ReplayFrame* ReplaySystem::GetCurrentFrame() const
    {
        std::lock_guard lock(m_mutex);
        if (m_data.frames.empty())
        {
            return nullptr;
        }
        thread_local ReplayFrame s_threadFrameSnapshot;
        const size_t idx = std::min(m_currentFrameIndex, m_data.frames.size() - 1);
        s_threadFrameSnapshot = m_data.frames[idx];
        return &s_threadFrameSnapshot;
    }

    std::optional<ReplayFrame> ReplaySystem::GetCurrentFrameCopy() const
    {
        std::lock_guard lock(m_mutex);
        if (m_data.frames.empty())
            return std::nullopt;
        const size_t idx =
            (m_currentFrameIndex < m_data.frames.size()) ? m_currentFrameIndex : (m_data.frames.size() - 1);
        return m_data.frames[idx];
    }

    namespace
    {
        XMFLOAT3 LerpFloat3(const XMFLOAT3& a, const XMFLOAT3& b, float alpha)
        {
            return XMFLOAT3{std::lerp(a.x, b.x, alpha), std::lerp(a.y, b.y, alpha), std::lerp(a.z, b.z, alpha)};
        }

        XMFLOAT4 NormalizeQuat(const XMFLOAT4& q)
        {
            const float lenSq = q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w;
            if (!std::isfinite(lenSq) || lenSq <= 1e-12f)
                return XMFLOAT4{0.0f, 0.0f, 0.0f, 1.0f};
            const float invLen = 1.0f / std::sqrt(lenSq);
            return XMFLOAT4{q.x * invLen, q.y * invLen, q.z * invLen, q.w * invLen};
        }

        XMFLOAT4 ShortestArcSlerp(const XMFLOAT4& rawA, const XMFLOAT4& rawB, float alpha)
        {
            const XMFLOAT4 qa = NormalizeQuat(rawA);
            XMFLOAT4 qb = NormalizeQuat(rawB);

            float dot = qa.x * qb.x + qa.y * qb.y + qa.z * qb.z + qa.w * qb.w;
            if (dot < 0.0f)
            {
                qb.x = -qb.x;
                qb.y = -qb.y;
                qb.z = -qb.z;
                qb.w = -qb.w;
                dot = -dot;
            }

            if (dot > 0.9995f)
            {
                return NormalizeQuat(XMFLOAT4{qa.x + (qb.x - qa.x) * alpha, qa.y + (qb.y - qa.y) * alpha,
                                              qa.z + (qb.z - qa.z) * alpha, qa.w + (qb.w - qa.w) * alpha});
            }

            const float clampedDot = std::clamp(dot, -1.0f, 1.0f);
            const float theta = std::acos(clampedDot);
            const float sinTheta = std::sin(theta);
            if (sinTheta <= 1e-6f)
                return qa;

            const float wA = std::sin((1.0f - alpha) * theta) / sinTheta;
            const float wB = std::sin(alpha * theta) / sinTheta;
            return NormalizeQuat(
                XMFLOAT4{qa.x * wA + qb.x * wB, qa.y * wA + qb.y * wB, qa.z * wA + qb.z * wB, qa.w * wA + qb.w * wB});
        }
    } // namespace

    std::optional<ReplayFrame> ReplaySystem::SampleInterpolatedFrame(float timestamp) const
    {
        if (!std::isfinite(timestamp))
            return std::nullopt;
        std::lock_guard lock(m_mutex);
        if (m_data.frames.empty())
            return std::nullopt;

        const float clampedTime =
            std::clamp(timestamp, m_data.frames.front().timestamp, m_data.frames.back().timestamp);
        const size_t idx = FindFrameIndex(clampedTime);
        const ReplayFrame& frameA = m_data.frames[idx];
        if (idx + 1 >= m_data.frames.size())
            return frameA;

        const ReplayFrame& frameB = m_data.frames[idx + 1];
        const float span = frameB.timestamp - frameA.timestamp;
        if (!std::isfinite(span) || span <= 1e-9f)
        {
            return frameA;
        }

        const float rawAlpha = (clampedTime - frameA.timestamp) / span;
        if (!std::isfinite(rawAlpha))
        {
            return frameA;
        }
        const float alpha = std::clamp(rawAlpha, 0.0f, 1.0f);

        std::unordered_map<uint32_t, const ReplayEntityState*> nextById;
        nextById.reserve(frameB.entities.size());
        for (const auto& entityB : frameB.entities)
            nextById.emplace(entityB.entityId, &entityB);

        ReplayFrame result;
        result.timestamp = clampedTime;
        result.frameNumber = frameA.frameNumber;
        result.entities.reserve(frameA.entities.size());

        for (const auto& entityA : frameA.entities)
        {
            const auto itB = nextById.find(entityA.entityId);
            if (itB == nextById.end())
            {
                result.entities.push_back(entityA);
                continue;
            }
            const ReplayEntityState& entityB = *itB->second;
            ReplayEntityState blended;
            blended.entityId = entityA.entityId;
            blended.position = LerpFloat3(entityA.position, entityB.position, alpha);
            blended.rotation = ShortestArcSlerp(entityA.rotation, entityB.rotation, alpha);
            blended.velocity = LerpFloat3(entityA.velocity, entityB.velocity, alpha);
            blended.health = std::lerp(entityA.health, entityB.health, alpha);
            blended.animationState = (alpha < 0.5f) ? entityA.animationState : entityB.animationState;
            blended.flags = (alpha < 0.5f) ? entityA.flags : entityB.flags;
            result.entities.push_back(blended);
        }

        return result;
    }

    std::optional<ReplayFrame> ReplaySystem::SampleInterpolatedFrame() const
    {
        float playbackTime = 0.0f;
        {
            std::lock_guard lock(m_mutex);
            playbackTime = m_playbackTime;
        }
        return SampleInterpolatedFrame(playbackTime);
    }

    std::vector<ReplayEvent> ReplaySystem::GetEventsNearTime(float windowSeconds) const
    {
        if (!std::isfinite(windowSeconds) || windowSeconds < 0.0f)
        {
            return {};
        }
        std::lock_guard lock(m_mutex);
        std::vector<ReplayEvent> result;
        float lo = m_playbackTime - windowSeconds;
        float hi = m_playbackTime + windowSeconds;
        for (const auto& ev : m_data.events)
        {
            if (ev.timestamp >= lo && ev.timestamp <= hi)
                result.push_back(ev);
        }
        return result;
    }

    // ============================================================================
    // Kill Cam
    // ============================================================================

    void ReplaySystem::StartKillCam(float rewindSeconds, uint32_t focusEntity)
    {
        if (!std::isfinite(rewindSeconds) || rewindSeconds < 0.0f)
        {
            return;
        }
        // Take the lock once and touch every shared member under it. SeekTo() and
        // StopPlayback() also lock m_mutex (which is non-recursive), so their bodies are
        // inlined here rather than called, to avoid self-deadlock.
        std::lock_guard lock(m_mutex);
        if (m_recording)
        {
            m_recording = false;
            FinalizeRecordingDuration(m_data);
        }

        // Seek to the rewind point.
        const float safeDuration = (std::isfinite(m_data.duration) && m_data.duration > 0.0f) ? m_data.duration : 0.0f;
        float seekTime = safeDuration - rewindSeconds;
        if (!std::isfinite(seekTime) || seekTime < 0.0f)
        {
            seekTime = 0.0f;
        }
        m_playbackTime = std::clamp(seekTime, 0.0f, safeDuration);
        m_currentFrameIndex = FindFrameIndex(m_playbackTime);

        m_killCamActive = true;
        m_playbackSpeed = 0.5f;
        m_camera = PlaybackCamera::KillCam;
        m_followEntity = focusEntity;
        m_playbackState = PlaybackState::Playing;
    }

    void ReplaySystem::StopKillCam()
    {
        // Inline StopPlayback()'s body under a single lock (StopPlayback() would relock
        // the non-recursive m_mutex and deadlock).
        std::lock_guard lock(m_mutex);
        m_killCamActive = false;
        m_playbackSpeed = 1.0f;
        m_playbackState = PlaybackState::Stopped;
        m_playbackTime = 0.0f;
        m_currentFrameIndex = 0;
    }

    bool ReplaySystem::IsKillCamActive() const
    {
        std::lock_guard lock(m_mutex);
        return m_killCamActive;
    }

    // ============================================================================
    // Camera
    // ============================================================================

    void ReplaySystem::SetCamera(PlaybackCamera mode)
    {
        std::lock_guard lock(m_mutex);
        m_camera = mode;
    }

    PlaybackCamera ReplaySystem::GetCamera() const
    {
        std::lock_guard lock(m_mutex);
        return m_camera;
    }

    void ReplaySystem::SetFollowEntity(uint32_t entityId)
    {
        std::lock_guard lock(m_mutex);
        m_followEntity = entityId;
    }

    // ============================================================================
    // File I/O
    // ============================================================================

    namespace
    {

        void WriteString(std::ostream& file, const std::string& str)
        {
            uint32_t len = static_cast<uint32_t>(str.size());
            file.write(reinterpret_cast<const char*>(&len), sizeof(len));
            if (len > 0)
                file.write(str.data(), len);
        }

        bool IsConfinedReplayFilePath(const std::string& filePath, std::filesystem::path& outNative) noexcept
        {
            if (filePath.empty() || SaveFileDurability::HasControlOrNullChars(filePath))
            {
                return false;
            }
            try
            {
                outNative = std::filesystem::path(std::u8string(filePath.begin(), filePath.end()));
                if (SaveFileDurability::HasUnsafePathComponents(outNative, /*rejectTraversalSegments=*/true))
                {
                    return false;
                }
                if (SaveFileDurability::PathContainsLinkOrReparseEscape(outNative))
                {
                    return false;
                }
                return true;
            }
            catch (...)
            {
                return false;
            }
        }

        // Smallest on-disk record behind each declared count (see SaveToFile). A count is
        // accepted only if that many minimal records still fit in the file, so a
        // few-dozen-byte file can no longer make LoadFromFile resize to ~1M frames and
        // ~1M events (~130 MB) before the first payload read fails.
        constexpr uint64_t kFrameRecordMinBytes = sizeof(float) + sizeof(uint32_t) + sizeof(uint32_t);
        constexpr uint64_t kEntityRecordBytes = sizeof(uint32_t) + sizeof(XMFLOAT3) + sizeof(XMFLOAT4) +
                                                sizeof(XMFLOAT3) + sizeof(float) + sizeof(int) + sizeof(uint32_t);
        constexpr uint64_t kEventRecordMinBytes = sizeof(float) + sizeof(uint32_t) + sizeof(uint32_t) +
                                                  sizeof(uint32_t) + sizeof(XMFLOAT3) + sizeof(uint32_t);

        /// Bytes between the read position and fileEnd; 0 once the stream has failed.
        uint64_t BytesRemaining(std::ifstream& file, std::streamoff fileEnd)
        {
            if (!file)
            {
                return 0;
            }
            const std::streamoff position = file.tellg();
            if (position < 0 || position > fileEnd)
            {
                return 0;
            }
            return static_cast<uint64_t>(fileEnd - position);
        }

        bool ReadString(std::ifstream& file, std::string& str, std::streamoff fileEnd, uint64_t requiredTail)
        {
            uint32_t len = 0;
            file.read(reinterpret_cast<char*>(&len), sizeof(len));
            const uint64_t remaining = BytesRemaining(file, fileEnd);
            if (!file || len > kMaxStringLength || remaining < requiredTail || len > remaining - requiredTail)
            {
                return false;
            }
            str.resize(len);
            if (len > 0)
            {
                file.read(str.data(), len);
            }
            // A short read leaves failbit set: a truncated file must be rejected,
            // not accepted with a partially filled string.
            return static_cast<bool>(file);
        }

        /// True when `count` records of at least `recordBytes` each fit in what is left of the file.
        bool CountFitsRemaining(const std::string& filePath, const char* what, uint32_t count, uint64_t recordBytes,
                                std::ifstream& file, std::streamoff fileEnd)
        {
            const uint64_t remaining = BytesRemaining(file, fileEnd);
            if (count <= remaining / recordBytes)
            {
                return true;
            }
            SPARK_LOG_WARN(Spark::LogCategory::Core,
                           "ReplaySystem::LoadFromFile: '%s' declares %u %s (>= %llu bytes each) but only %llu bytes "
                           "remain in the file",
                           filePath.c_str(), count, what, static_cast<unsigned long long>(recordBytes),
                           static_cast<unsigned long long>(remaining));
            return false;
        }

        bool IsFinite(const XMFLOAT3& value)
        {
            return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
        }

        bool IsFinite(const XMFLOAT4& value)
        {
            return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z) && std::isfinite(value.w);
        }

        /// Values the byte layout can carry but playback cannot use. A negative or NaN duration
        /// breaks std::clamp's precondition in SeekTo and the kill cam and keeps UpdatePlayback
        /// from ever reaching the end; unsorted or NaN frame timestamps break FindFrameIndex's
        /// std::lower_bound; non-finite entity and event values would reach the renderer and
        /// camera. SaveToFile also checks this before writing.
        bool IsPlayableReplay(const ReplayData& data)
        {
            if (!std::isfinite(data.duration) || data.duration < 0.0f)
            {
                return false;
            }
            float previousTimestamp = 0.0f;
            for (const ReplayFrame& frame : data.frames)
            {
                if (!std::isfinite(frame.timestamp) || frame.timestamp < previousTimestamp ||
                    frame.timestamp > data.duration)
                {
                    return false;
                }
                previousTimestamp = frame.timestamp;
                for (const ReplayEntityState& entity : frame.entities)
                {
                    if (!IsFinite(entity.position) || !IsFinite(entity.rotation) || !IsFinite(entity.velocity) ||
                        !std::isfinite(entity.health))
                    {
                        return false;
                    }
                }
            }
            for (const ReplayEvent& event : data.events)
            {
                if (!std::isfinite(event.timestamp) || event.timestamp < 0.0f || event.timestamp > data.duration ||
                    !IsFinite(event.position))
                {
                    return false;
                }
            }
            return true;
        }

        /// Refuse to write a file that the bounded version-1 loader would reject (version, string
        /// lengths, counts, timeline and values). Checked before opening the destination, so a
        /// refused save leaves any existing file alone.
        bool IsWritableReplay(const ReplayData& data)
        {
            if (data.version != kReplayVersion || data.mapName.size() > kMaxStringLength ||
                data.gameMode.size() > kMaxStringLength || data.frames.size() > kMaxFrameCount ||
                data.events.size() > kMaxEventCount)
            {
                return false;
            }
            for (const ReplayFrame& frame : data.frames)
            {
                if (frame.entities.size() > kMaxEntityCount)
                {
                    return false;
                }
            }
            for (const ReplayEvent& event : data.events)
            {
                if (event.type.size() > kMaxStringLength || event.data.size() > kMaxStringLength)
                {
                    return false;
                }
            }
            return IsPlayableReplay(data);
        }

    } // anonymous namespace

    bool SaveReplayDataToFile(const ReplayData& data, const std::string& filePath)
    {
        std::filesystem::path nativePath;
        if (!IsConfinedReplayFilePath(filePath, nativePath))
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Core,
                            "ReplaySystem::SaveToFile: refusing unsafe or link-escaping path '%s'", filePath.c_str());
            return false;
        }

        if (!IsWritableReplay(data))
        {
            SPARK_LOG_WARN(Spark::LogCategory::Core,
                           "ReplaySystem::SaveToFile: replay exceeds the loadable version-1 format limits");
            return false;
        }

        std::ostringstream file(std::ios::binary);

        // Header
        uint32_t magic = kReplayMagic;
        file.write(reinterpret_cast<const char*>(&magic), sizeof(magic));
        file.write(reinterpret_cast<const char*>(&data.version), sizeof(data.version));

        // Metadata
        WriteString(file, data.mapName);
        WriteString(file, data.gameMode);
        file.write(reinterpret_cast<const char*>(&data.duration), sizeof(data.duration));

        // Frames
        uint32_t frameCount = static_cast<uint32_t>(data.frames.size());
        file.write(reinterpret_cast<const char*>(&frameCount), sizeof(frameCount));
        for (const auto& frame : data.frames)
        {
            file.write(reinterpret_cast<const char*>(&frame.timestamp), sizeof(frame.timestamp));
            file.write(reinterpret_cast<const char*>(&frame.frameNumber), sizeof(frame.frameNumber));
            uint32_t entityCount = static_cast<uint32_t>(frame.entities.size());
            file.write(reinterpret_cast<const char*>(&entityCount), sizeof(entityCount));
            for (const auto& entity : frame.entities)
            {
                file.write(reinterpret_cast<const char*>(&entity.entityId), sizeof(entity.entityId));
                file.write(reinterpret_cast<const char*>(&entity.position), sizeof(entity.position));
                file.write(reinterpret_cast<const char*>(&entity.rotation), sizeof(entity.rotation));
                file.write(reinterpret_cast<const char*>(&entity.velocity), sizeof(entity.velocity));
                file.write(reinterpret_cast<const char*>(&entity.health), sizeof(entity.health));
                file.write(reinterpret_cast<const char*>(&entity.animationState), sizeof(entity.animationState));
                file.write(reinterpret_cast<const char*>(&entity.flags), sizeof(entity.flags));
            }
        }

        // Events
        uint32_t eventCount = static_cast<uint32_t>(data.events.size());
        file.write(reinterpret_cast<const char*>(&eventCount), sizeof(eventCount));
        for (const auto& event : data.events)
        {
            file.write(reinterpret_cast<const char*>(&event.timestamp), sizeof(event.timestamp));
            WriteString(file, event.type);
            file.write(reinterpret_cast<const char*>(&event.sourceEntity), sizeof(event.sourceEntity));
            file.write(reinterpret_cast<const char*>(&event.targetEntity), sizeof(event.targetEntity));
            file.write(reinterpret_cast<const char*>(&event.position), sizeof(event.position));
            WriteString(file, event.data);
        }

        if (!file.good())
            return false;

        std::error_code error;
        if (!SaveFileDurability::WriteFileAtomically(nativePath, file.view(), false, error))
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Core, "ReplaySystem::SaveToFile: cannot publish '%s': %s",
                            filePath.c_str(), error.message().c_str());
            return false;
        }
        return true;
    }

    bool ReplaySystem::SaveToFile(const std::string& filePath) const
    {
        std::lock_guard lock(m_mutex);
        return SaveReplayDataToFile(m_data, filePath);
    }

    bool ReplaySystem::LoadFromFile(const std::string& filePath)
    {
        std::filesystem::path nativePath;
        if (!IsConfinedReplayFilePath(filePath, nativePath))
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Core,
                            "ReplaySystem::LoadFromFile: refusing unsafe or link-escaping path '%s'", filePath.c_str());
            return false;
        }
        std::error_code statusError;
        if (std::filesystem::symlink_status(nativePath, statusError).type() != std::filesystem::file_type::regular ||
            statusError)
        {
            return false;
        }

        std::lock_guard lock(m_mutex);

        std::ifstream file(nativePath, std::ios::binary);
        if (!file.is_open())
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Core, "ReplaySystem::LoadFromFile: cannot open '%s' (errno=%d)",
                            filePath.c_str(), errno);
            return false;
        }

        file.seekg(0, std::ios::end);
        const std::streamoff fileEnd = file.tellg();
        file.seekg(0, std::ios::beg);
        if (!file || fileEnd < 0)
        {
            SPARK_LOG_WARN(Spark::LogCategory::Core, "ReplaySystem::LoadFromFile: cannot size '%s'", filePath.c_str());
            return false;
        }

        // Header
        uint32_t magic = 0;
        file.read(reinterpret_cast<char*>(&magic), sizeof(magic));
        if (!file || magic != kReplayMagic)
        {
            SPARK_LOG_WARN(Spark::LogCategory::Core,
                           "ReplaySystem::LoadFromFile: '%s' has invalid magic (got 0x%08X, expected 0x%08X)",
                           filePath.c_str(), magic, kReplayMagic);
            return false;
        }

        // Parse into a local ReplayData and commit only on full success, so a
        // truncated or corrupt file cannot leave m_data half-overwritten.
        ReplayData loaded;
        file.read(reinterpret_cast<char*>(&loaded.version), sizeof(loaded.version));
        if (!file)
        {
            return false;
        }
        if (loaded.version != kReplayVersion)
        {
            SPARK_LOG_WARN(Spark::LogCategory::Core,
                           "ReplaySystem::LoadFromFile: '%s' has unsupported version %u (expected %u)",
                           filePath.c_str(), loaded.version, kReplayVersion);
            return false;
        }

        // Metadata
        constexpr uint64_t metadataTail = sizeof(float) + sizeof(uint32_t); // duration and frame count
        if (!ReadString(file, loaded.mapName, fileEnd, sizeof(uint32_t) + metadataTail))
        {
            return false;
        }
        if (!ReadString(file, loaded.gameMode, fileEnd, metadataTail))
        {
            return false;
        }
        file.read(reinterpret_cast<char*>(&loaded.duration), sizeof(loaded.duration));
        if (!file || !std::isfinite(loaded.duration) || loaded.duration < 0.0f)
        {
            return false;
        }

        // Frames
        uint32_t frameCount = 0;
        file.read(reinterpret_cast<char*>(&frameCount), sizeof(frameCount));
        if (!file || frameCount > kMaxFrameCount)
        {
            return false;
        }
        if (!CountFitsRemaining(filePath, "frames", frameCount, kFrameRecordMinBytes, file, fileEnd))
        {
            return false;
        }
        // The per-frame entity check below reserves the final event count. Read the
        // frame header first so a truncated entity array reports the declared count.
        // Grow only as frames validate. A bad first timestamp must not materialize
        // the entire declared frame/event array just because the file has padding.
        float previousTimestamp = 0.0f;
        for (uint32_t f = 0; f < frameCount; ++f)
        {
            auto& frame = loaded.frames.emplace_back();
            file.read(reinterpret_cast<char*>(&frame.timestamp), sizeof(frame.timestamp));
            file.read(reinterpret_cast<char*>(&frame.frameNumber), sizeof(frame.frameNumber));

            uint32_t entityCount = 0;
            file.read(reinterpret_cast<char*>(&entityCount), sizeof(entityCount));
            if (!file || !std::isfinite(frame.timestamp) || frame.timestamp < previousTimestamp ||
                frame.timestamp > loaded.duration || entityCount > kMaxEntityCount)
            {
                return false;
            }
            previousTimestamp = frame.timestamp;
            if (!CountFitsRemaining(filePath, "entities", entityCount, kEntityRecordBytes, file, fileEnd))
            {
                return false;
            }
            const uint64_t subsequentFramesMinBytes =
                static_cast<uint64_t>(frameCount - 1u - f) * kFrameRecordMinBytes + sizeof(uint32_t);
            const uint64_t remainingNow = BytesRemaining(file, fileEnd);
            if (remainingNow < subsequentFramesMinBytes ||
                static_cast<uint64_t>(entityCount) > (remainingNow - subsequentFramesMinBytes) / kEntityRecordBytes)
            {
                return false;
            }

            frame.entities.resize(entityCount);
            for (uint32_t e = 0; e < entityCount; ++e)
            {
                auto& entity = frame.entities[e];
                file.read(reinterpret_cast<char*>(&entity.entityId), sizeof(entity.entityId));
                file.read(reinterpret_cast<char*>(&entity.position), sizeof(entity.position));
                file.read(reinterpret_cast<char*>(&entity.rotation), sizeof(entity.rotation));
                file.read(reinterpret_cast<char*>(&entity.velocity), sizeof(entity.velocity));
                file.read(reinterpret_cast<char*>(&entity.health), sizeof(entity.health));
                file.read(reinterpret_cast<char*>(&entity.animationState), sizeof(entity.animationState));
                file.read(reinterpret_cast<char*>(&entity.flags), sizeof(entity.flags));
                if (!file || !IsFinite(entity.position) || !IsFinite(entity.rotation) || !IsFinite(entity.velocity) ||
                    !std::isfinite(entity.health))
                {
                    return false;
                }
            }
        }

        // Events
        uint32_t eventCount = 0;
        file.read(reinterpret_cast<char*>(&eventCount), sizeof(eventCount));
        if (!file || eventCount > kMaxEventCount)
        {
            return false;
        }
        if (!CountFitsRemaining(filePath, "events", eventCount, kEventRecordMinBytes, file, fileEnd))
        {
            return false;
        }

        for (uint32_t i = 0; i < eventCount; ++i)
        {
            const uint64_t subsequentEventsMinBytes = static_cast<uint64_t>(eventCount - 1u - i) * kEventRecordMinBytes;
            if (BytesRemaining(file, fileEnd) < kEventRecordMinBytes + subsequentEventsMinBytes)
            {
                return false;
            }
            auto& event = loaded.events.emplace_back();
            file.read(reinterpret_cast<char*>(&event.timestamp), sizeof(event.timestamp));
            constexpr uint64_t eventTail = kEventRecordMinBytes - sizeof(float) - sizeof(uint32_t);
            if (!file || !std::isfinite(event.timestamp) || event.timestamp < 0.0f ||
                event.timestamp > loaded.duration ||
                !ReadString(file, event.type, fileEnd, eventTail + subsequentEventsMinBytes))
            {
                return false;
            }
            file.read(reinterpret_cast<char*>(&event.sourceEntity), sizeof(event.sourceEntity));
            file.read(reinterpret_cast<char*>(&event.targetEntity), sizeof(event.targetEntity));
            file.read(reinterpret_cast<char*>(&event.position), sizeof(event.position));
            if (!file || !IsFinite(event.position) || !ReadString(file, event.data, fileEnd, subsequentEventsMinBytes))
            {
                return false;
            }
        }

        if (!file || BytesRemaining(file, fileEnd) != 0)
        {
            return false;
        }

        // Commit and reset playback/recording state cleanly
        m_data = std::move(loaded);
        m_playbackState = PlaybackState::Stopped;
        m_playbackTime = 0.0f;
        m_currentFrameIndex = 0;
        m_killCamActive = false;
        m_recording = false;
        m_lastRecordTime = -1.0f;
        m_captureTime = 0.0f;
        m_frameCounter = 0;

        return true;
    }

    // ============================================================================
    // Console
    // ============================================================================

    std::string ReplaySystem::Console_GetStatus() const
    {
        std::lock_guard lock(m_mutex);

        std::ostringstream ss;
        ss << "=== Replay System ===\n";
        ss << "Recording: " << (m_recording ? "YES" : "NO") << "\n";

        const char* stateStr = "Stopped";
        switch (m_playbackState)
        {
        case PlaybackState::Playing:
            stateStr = "Playing";
            break;
        case PlaybackState::Paused:
            stateStr = "Paused";
            break;
        case PlaybackState::Rewinding:
            stateStr = "Rewinding";
            break;
        case PlaybackState::FastForward:
            stateStr = "FastForward";
            break;
        default:
            break;
        }
        ss << "Playback: " << stateStr << "\n";
        ss << "Playback time: " << m_playbackTime << "s / " << m_data.duration << "s\n";
        ss << "Speed: " << m_playbackSpeed << "x\n";
        ss << "Frames recorded: " << m_data.frames.size() << "\n";
        ss << "Events recorded: " << m_data.events.size() << "\n";
        ss << "Map: " << (m_data.mapName.empty() ? "(none)" : m_data.mapName) << "\n";
        ss << "Mode: " << (m_data.gameMode.empty() ? "(none)" : m_data.gameMode) << "\n";
        ss << "Kill cam: " << (m_killCamActive ? "ON" : "OFF") << "\n";
        return ss.str();
    }

    // ============================================================================
    // Internal Helpers
    // ============================================================================

    size_t ReplaySystem::FindFrameIndex(float timestamp) const
    {
        if (m_data.frames.empty())
            return 0;

        // Return the active frame with timestamp <= requested timestamp (upper_bound - 1).
        auto it = std::upper_bound(m_data.frames.begin(), m_data.frames.end(), timestamp,
                                   [](float t, const ReplayFrame& f) { return t < f.timestamp; });

        if (it == m_data.frames.begin())
            return 0;

        return static_cast<size_t>(std::distance(m_data.frames.begin(), std::prev(it)));
    }

} // namespace Spark
