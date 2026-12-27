/**
 * @file IMusicService.h
 * @brief Public music track, intensity and mixer commands.
 *
 * Game-thread contract. The host owns the service, which a module borrows for
 * one call. No arguments or callbacks are retained by reference. Content and
 * file operations can allocate and are intended for setup or explicit actions.
 */
#pragma once

#include <string>

namespace Spark::Audio
{
    enum class AudioBus
    {
        Master,
        SFX,
        Music,
        Voice,
        Ambient,
        UI,
        Count
    };

    struct MusicTrack
    {
        std::string name;
        std::string filepath;
        float bpm = 120.0f;         ///< Beats per minute (for sync)
        float loopStartTime = 0.0f; ///< Where to loop back to
        float loopEndTime = -1.0f;  ///< Where loop ends (-1 = end of file)
        bool loop = true;
        std::string nextTrack; ///< Name of next track to play automatically
    };

    enum class CombatIntensity
    {
        Exploration, ///< Calm ambient music
        LowThreat,   ///< Tension building
        Combat,      ///< Full combat music
        BossFight    ///< Maximum intensity
    };

    struct DynamicMusicState
    {
        std::string explorationTrack;
        std::string lowThreatTrack;
        std::string combatTrack;
        std::string bossFightTrack;
        CombatIntensity currentIntensity = CombatIntensity::Exploration;
        float transitionDuration = 2.0f; ///< Crossfade time between intensity levels
    };

    /// Uses the host mixer and track registry. Intensity may be updated each frame.
    class IMusicService
    {
      public:
        virtual ~IMusicService() = default;
        virtual void RegisterTrack(const MusicTrack& track) = 0;
        virtual void SetDynamicMusicState(const DynamicMusicState& state) = 0;
        virtual void SetCombatIntensity(CombatIntensity intensity) = 0;
        virtual void Play(const std::string& trackName, float fadeInDuration) = 0;
        virtual void SetBusVolume(AudioBus bus, float volume) = 0;
    };
} // namespace Spark::Audio
