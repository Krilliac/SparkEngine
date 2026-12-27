/**
 * @file ISequenceService.h
 * @brief Host-owned sequence authoring, playback and inspection.
 *
 * Game-thread contract. The host owns the service, which a module borrows for
 * one call. No arguments or callbacks are retained by reference. Content and
 * file operations can allocate and are intended for setup or explicit actions.
 */
#pragma once

#include <Spark/NativeTypes.h>
#include <string>
#include <vector>

namespace Spark::Cinematic
{
    enum class InterpolationMode
    {
        Step,
        Linear,
        CubicBezier,
        CatmullRom
    };

    struct CameraKeyframe
    {
        float time = 0.0f;
        XMFLOAT3 position{0, 0, 0};
        XMFLOAT3 lookAt{0, 0, 0};
        float fov = 60.0f;
        float roll = 0.0f;
        InterpolationMode interpolation = InterpolationMode::CatmullRom;
    };

    struct FadeKeyframe
    {
        float time = 0.0f;
        float opacity = 0.0f;
        XMFLOAT3 color{0, 0, 0};
        InterpolationMode interpolation = InterpolationMode::Linear;
    };

    struct EventCue
    {
        float time = 0.0f;
        std::string eventName;
        std::string parameters;
    };

    struct SubtitleCue
    {
        float startTime = 0.0f;
        float endTime = 0.0f;
        std::string text;
        std::string speaker;
        XMFLOAT4 color{1.0f, 1.0f, 1.0f, 1.0f};
    };

    /// A sequence of named tracks. Empty tracks are omitted.
    struct SequenceDefinition
    {
        std::string name;
        std::string cameraTrack;
        std::vector<CameraKeyframe> cameras;
        std::string subtitleTrack;
        std::vector<SubtitleCue> subtitles;
        std::string fadeTrack;
        std::vector<FadeKeyframe> fades;
        std::string eventTrack;
        std::vector<EventCue> events;
    };

    /// The host owns every track and copies the supplied values.
    class ISequenceService
    {
      public:
        virtual ~ISequenceService() = default;
        virtual bool PlaySequence(const std::string& name) = 0;
        virtual void StopSequence(const std::string& name) = 0;
        virtual void StopAll() = 0;
        virtual std::string Console_ListSequences() const = 0;
        virtual std::string Console_GetSequenceInfo(const std::string& name) const = 0;
        virtual bool RegisterSequence(const SequenceDefinition& definition) = 0;
        virtual bool SeekSequence(const std::string& name, float seconds) = 0;
    };
} // namespace Spark::Cinematic
