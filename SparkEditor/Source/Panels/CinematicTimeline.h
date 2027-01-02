/**
 * @file CinematicTimeline.h
 * @brief Camera and WAV tracks shared by the editor preview and offline frame capture.
 *
 * Editor thread owns the mutable timeline. Copy it for offline export. Editing
 * allocates, sampling is logarithmic and allocation-free. Times are seconds.
 */
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <numbers>
#include <optional>
#include <string>
#include <vector>

namespace SparkEditor
{
    /// Game View world position, yaw/pitch in radians and vertical FOV in degrees.
    struct CinematicCameraPose
    {
        float x = 0, y = 0, z = 0;
        float yaw = 0, pitch = 0, fov = 60;

        bool IsValid() const
        {
            return std::isfinite(x) && std::isfinite(y) && std::isfinite(z) && std::isfinite(yaw) &&
                   std::isfinite(pitch) && fov >= 10 && fov <= 160;
        }
    };

    struct CinematicCameraKey
    {
        float time = 0;
        CinematicCameraPose pose;
        bool cut = false; ///< Hold the preceding pose until this exact timestamp.
    };

    struct CinematicAudioCue
    {
        float time = 0;
        std::string name;
        std::string path; ///< Project-relative UTF-8 path with forward slashes.
    };

    struct CinematicTimeline
    {
        float duration = 10;
        float fps = 30;
        std::vector<CinematicCameraKey> keys;
        std::vector<CinematicAudioCue> cues;

        /// Evaluate both sides of a cut consistently even for out-of-order export requests.
        std::optional<CinematicCameraPose> Sample(float seconds) const
        {
            if (keys.empty() || !std::isfinite(seconds))
            {
                return std::nullopt;
            }

            const auto next = std::upper_bound(keys.begin(), keys.end(), seconds,
                                               [](float t, const auto& key) { return t < key.time; });
            if (next == keys.begin())
            {
                return next->pose;
            }
            const auto& prev = *(next - 1);
            if (next == keys.end() || next->cut || prev.time == seconds)
            {
                return prev.pose;
            }

            const auto& a = prev.pose;
            const auto& b = next->pose;
            const float t = (seconds - prev.time) / (next->time - prev.time);
            // Crossing +179 to -179 degrees should pan two degrees, not spin around.
            const double yawDelta = std::remainder(static_cast<double>(b.yaw) - a.yaw, 2 * std::numbers::pi);
            return CinematicCameraPose{std::lerp(a.x, b.x, t),         std::lerp(a.y, b.y, t),
                                       std::lerp(a.z, b.z, t),         static_cast<float>(a.yaw + t * yawDelta),
                                       std::lerp(a.pitch, b.pitch, t), std::lerp(a.fov, b.fov, t)};
        }

        /// Return the key's index. Capturing twice at the same time replaces that pose.
        std::optional<std::size_t> SetCameraKey(float time, const CinematicCameraPose& pose)
        {
            if (!(time >= 0 && time <= duration) || !pose.IsValid())
            {
                return std::nullopt;
            }
            auto it =
                std::lower_bound(keys.begin(), keys.end(), time, [](const auto& key, float t) { return key.time < t; });
            if (it != keys.end() && it->time == time)
            {
                it->pose = pose;
            }
            else
            {
                it = keys.insert(it, {time, pose, false});
            }
            return static_cast<std::size_t>(it - keys.begin());
        }

        /// Include the start only on a fresh play or loop. Scrubbing never dispatches cues.
        template <class PlayCue> void VisitCues(float start, float end, bool includeStart, PlayCue play) const
        {
            const auto first = std::lower_bound(cues.begin(), cues.end(), start,
                                                [](const auto& cue, float t) { return cue.time < t; });
            for (auto it = first; it != cues.end() && it->time <= end; ++it)
            {
                if (includeStart || it->time > start)
                {
                    play(*it);
                }
            }
        }
    };
} // namespace SparkEditor
