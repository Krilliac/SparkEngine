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
        m_data.frames.clear();
        m_data.events.clear();
        m_data.duration = 0.0f;
        m_frameCounter = 0;
        m_lastRecordTime = -1.0f;
        m_captureTime = 0.0f;
        m_recording = true;
    }

    void ReplaySystem::StopRecording()
    {
        std::lock_guard lock(m_mutex);
        m_recording = false;
        if (!m_data.frames.empty())
            m_data.duration = m_data.frames.back().timestamp;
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
        if (!std::isfinite(timestamp))
            return;
        std::lock_guard lock(m_mutex);
        if (!m_recording)
            return;

        // Throttle recording to the configured interval
        if (m_lastRecordTime >= 0.0f && (timestamp - m_lastRecordTime) < m_recordInterval)
            return;

        ReplayFrame frame;
        frame.timestamp = timestamp;
        frame.frameNumber = m_frameCounter++;
        frame.entities = entities;
        m_data.frames.push_back(std::move(frame));
        m_lastRecordTime = timestamp;
        m_data.duration = timestamp;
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
            m_captureTime = (m_lastRecordTime < 0.0f) ? 0.0f : m_captureTime + deltaSeconds;
            timestamp = m_captureTime;
        }
        RecordFrame(entities, timestamp);
    }

    void ReplaySystem::RecordEvent(const ReplayEvent& event)
    {
        std::lock_guard lock(m_mutex);
        if (!m_recording)
            return;
        m_data.events.push_back(event);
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
        m_playbackTime = 0.0f;
        m_currentFrameIndex = 0;
        m_playbackState = PlaybackState::Playing;
    }

    void ReplaySystem::PausePlayback()
    {
        std::lock_guard lock(m_mutex);
        if (m_playbackState == PlaybackState::Playing)
            m_playbackState = PlaybackState::Paused;
    }

    void ReplaySystem::ResumePlayback()
    {
        std::lock_guard lock(m_mutex);
        if (m_playbackState == PlaybackState::Paused)
            m_playbackState = PlaybackState::Playing;
    }

    void ReplaySystem::StopPlayback()
    {
        std::lock_guard lock(m_mutex);
        m_playbackState = PlaybackState::Stopped;
        m_playbackTime = 0.0f;
        m_currentFrameIndex = 0;
    }

    void ReplaySystem::UpdatePlayback(float deltaTime)
    {
        if (!std::isfinite(deltaTime) || deltaTime <= 0.0f)
            return;
        std::lock_guard lock(m_mutex);
        if (m_playbackState != PlaybackState::Playing)
            return;

        m_playbackTime += deltaTime * m_playbackSpeed;

        // Clamp and stop at end
        if (m_playbackTime >= m_data.duration)
        {
            m_playbackTime = m_data.duration;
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
            return;
        std::lock_guard lock(m_mutex);
        m_playbackTime = std::clamp(timestamp, 0.0f, m_data.duration);
        m_currentFrameIndex = FindFrameIndex(m_playbackTime);
    }

    void ReplaySystem::SetPlaybackSpeed(float speed)
    {
        if (!std::isfinite(speed))
            return;
        std::lock_guard lock(m_mutex);
        m_playbackSpeed = speed;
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
            return XMFLOAT3{a.x + (b.x - a.x) * alpha, a.y + (b.y - a.y) * alpha, a.z + (b.z - a.z) * alpha};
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
        if (!std::isfinite(span) || span <= 0.0f)
            return frameA;

        const float alpha = std::clamp((clampedTime - frameA.timestamp) / span, 0.0f, 1.0f);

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
            blended.health = entityA.health + (entityB.health - entityA.health) * alpha;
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
            return;
        // Take the lock once and touch every shared member under it. SeekTo() and
        // StopPlayback() also lock m_mutex (which is non-recursive), so their bodies are
        // inlined here rather than called, to avoid self-deadlock.
        std::lock_guard lock(m_mutex);

        // Seek to the rewind point.
        float seekTime = m_data.duration - rewindSeconds;
        if (seekTime < 0.0f)
            seekTime = 0.0f;
        m_playbackTime = std::clamp(seekTime, 0.0f, m_data.duration);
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

        bool ReadString(std::ifstream& file, std::string& str, uint32_t maxLen = kMaxStringLength)
        {
            uint32_t len = 0;
            file.read(reinterpret_cast<char*>(&len), sizeof(len));
            if (!file || len > maxLen)
                return false;
            str.resize(len);
            if (len > 0)
                file.read(str.data(), len);
            // A short read leaves failbit set: a truncated file must be rejected,
            // not accepted with a partially filled string.
            return static_cast<bool>(file);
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
            const std::streamoff position = file.tellg();
            if (position < 0 || position > fileEnd)
            {
                return 0;
            }
            return static_cast<uint64_t>(fileEnd - position);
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
            float previousTimestamp = -std::numeric_limits<float>::infinity();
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
                if (!std::isfinite(event.timestamp) || !IsFinite(event.position))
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

    bool ReplaySystem::SaveToFile(const std::string& filePath) const
    {
        std::lock_guard lock(m_mutex);

        if (!IsWritableReplay(m_data))
        {
            SPARK_LOG_WARN(Spark::LogCategory::Core,
                           "ReplaySystem::SaveToFile: replay exceeds the loadable version-1 format limits");
            return false;
        }

        std::ostringstream file(std::ios::binary);

        // Header
        uint32_t magic = kReplayMagic;
        file.write(reinterpret_cast<const char*>(&magic), sizeof(magic));
        file.write(reinterpret_cast<const char*>(&m_data.version), sizeof(m_data.version));

        // Metadata
        WriteString(file, m_data.mapName);
        WriteString(file, m_data.gameMode);
        file.write(reinterpret_cast<const char*>(&m_data.duration), sizeof(m_data.duration));

        // Frames
        uint32_t frameCount = static_cast<uint32_t>(m_data.frames.size());
        file.write(reinterpret_cast<const char*>(&frameCount), sizeof(frameCount));
        for (const auto& frame : m_data.frames)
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
        uint32_t eventCount = static_cast<uint32_t>(m_data.events.size());
        file.write(reinterpret_cast<const char*>(&eventCount), sizeof(eventCount));
        for (const auto& event : m_data.events)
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
        if (!SaveFileDurability::WriteFileAtomically(filePath, file.view(), false, error))
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Core, "ReplaySystem::SaveToFile: cannot publish '%s': %s",
                            filePath.c_str(), error.message().c_str());
            return false;
        }
        return true;
    }

    bool ReplaySystem::LoadFromFile(const std::string& filePath)
    {
        std::lock_guard lock(m_mutex);

        std::ifstream file(filePath, std::ios::binary);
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
            return false;
        if (loaded.version != kReplayVersion)
        {
            SPARK_LOG_WARN(Spark::LogCategory::Core,
                           "ReplaySystem::LoadFromFile: '%s' has unsupported version %u (expected %u)",
                           filePath.c_str(), loaded.version, kReplayVersion);
            return false;
        }

        // Metadata
        if (!ReadString(file, loaded.mapName))
            return false;
        if (!ReadString(file, loaded.gameMode))
            return false;
        file.read(reinterpret_cast<char*>(&loaded.duration), sizeof(loaded.duration));
        if (!file)
            return false;

        // Frames
        uint32_t frameCount = 0;
        file.read(reinterpret_cast<char*>(&frameCount), sizeof(frameCount));
        if (!file || frameCount > kMaxFrameCount)
            return false;
        if (!CountFitsRemaining(filePath, "frames", frameCount, kFrameRecordMinBytes, file, fileEnd))
        {
            return false;
        }

        loaded.frames.resize(frameCount);
        for (uint32_t f = 0; f < frameCount; ++f)
        {
            auto& frame = loaded.frames[f];
            file.read(reinterpret_cast<char*>(&frame.timestamp), sizeof(frame.timestamp));
            file.read(reinterpret_cast<char*>(&frame.frameNumber), sizeof(frame.frameNumber));

            uint32_t entityCount = 0;
            file.read(reinterpret_cast<char*>(&entityCount), sizeof(entityCount));
            if (!file || entityCount > kMaxEntityCount)
                return false;
            if (!CountFitsRemaining(filePath, "entities", entityCount, kEntityRecordBytes, file, fileEnd))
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
                if (!file)
                    return false;
            }
        }

        // Events
        uint32_t eventCount = 0;
        file.read(reinterpret_cast<char*>(&eventCount), sizeof(eventCount));
        if (!file || eventCount > kMaxEventCount)
            return false;
        if (!CountFitsRemaining(filePath, "events", eventCount, kEventRecordMinBytes, file, fileEnd))
        {
            return false;
        }

        loaded.events.resize(eventCount);
        for (uint32_t i = 0; i < eventCount; ++i)
        {
            auto& event = loaded.events[i];
            file.read(reinterpret_cast<char*>(&event.timestamp), sizeof(event.timestamp));
            if (!ReadString(file, event.type))
                return false;
            file.read(reinterpret_cast<char*>(&event.sourceEntity), sizeof(event.sourceEntity));
            file.read(reinterpret_cast<char*>(&event.targetEntity), sizeof(event.targetEntity));
            file.read(reinterpret_cast<char*>(&event.position), sizeof(event.position));
            if (!ReadString(file, event.data))
                return false;
        }

        if (!IsPlayableReplay(loaded))
        {
            SPARK_LOG_WARN(Spark::LogCategory::Core,
                           "ReplaySystem::LoadFromFile: '%s' has a non-finite, negative or out-of-order timeline",
                           filePath.c_str());
            return false;
        }

        // Commit and reset playback state
        m_data = std::move(loaded);
        m_playbackState = PlaybackState::Stopped;
        m_playbackTime = 0.0f;
        m_currentFrameIndex = 0;
        m_recording = false;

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
