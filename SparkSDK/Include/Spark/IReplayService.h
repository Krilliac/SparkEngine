/**
 * @file IReplayService.h
 * @brief Commands for the host replay recorder and player.
 *
 * Game-thread contract. The host owns the service, which a module borrows for
 * one call. No arguments or callbacks are retained by reference. Content and
 * file operations can allocate and are intended for setup or explicit actions.
 */
#pragma once

#include <string>

namespace Spark
{
    /// Replay control without access to the runtime frame buffers.
    class IReplayService
    {
      public:
        virtual ~IReplayService() = default;
        virtual void SetRecordInterval(float seconds) = 0;
        virtual void SetMetadata(const std::string& mapName, const std::string& gameMode) = 0;
        virtual void StartRecording() = 0;
        virtual void StopRecording() = 0;
        virtual void StartPlayback() = 0;
        virtual void PausePlayback() = 0;
        virtual void SeekTo(float timestamp) = 0;
        virtual void SetPlaybackSpeed(float speed) = 0;
        virtual bool SaveToFile(const std::string& filePath) const = 0;
        virtual bool LoadFromFile(const std::string& filePath) = 0;
        virtual std::string Console_GetStatus() const = 0;
    };
} // namespace Spark
