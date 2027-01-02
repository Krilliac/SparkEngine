/**
 * @file CinematicSequencerPanel.h
 * @brief Editor-thread camera key and project WAV cue authoring for Game View.
 */
#pragma once

#include "../Core/EditorPanel.h"
#include "CinematicTimeline.h"
#include "Engine/Cinematic/EnvironmentPreset.h"
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace SparkEditor
{
    class CinematicAudioPreview;

    /**
     * @brief Owns the active take and its preview voices. Capture reads the underlying
     * Game View camera. Preview supplies a temporary override, never a scene edit.
     * Callbacks run only on the editor thread and should hold weak references.
     */
    class CinematicSequencerPanel : public EditorPanel
    {
      public:
        using Capture = std::function<std::optional<CinematicCameraPose>()>;
        using Preview = std::function<void(std::optional<CinematicCameraPose>)>;

        CinematicSequencerPanel();
        ~CinematicSequencerPanel() override;

        bool Initialize() override;
        void Update(float deltaTime) override;
        void Render() override;
        void Shutdown() override;

        /// Set the absolute directory containing the active project, or empty on close.
        void SetProjectRoot(const std::filesystem::path& directory);
        /// A successful project open always replaces the take, including a reopen of the same directory.
        void ResetForProject(const std::filesystem::path& directory);
        void SetCameraCallbacks(Capture capture, Preview preview);
        /// Restore Game View and stop only this panel's audio.
        void Stop();
        /// Copy this snapshot before beginning a background export.
        const CinematicTimeline& GetTimeline() const { return m_timeline; }

      private:
        void RenderFiles();
        void RenderTransport();
        void RenderTimeline();
        void RenderCamera();
        void RenderAudio();
        void RenderTempestPreset();
        void TransferTempestPreset(bool save);
        void RenderEnvironmentPreset();
        void Scrub(float time);
        void PublishCamera();
        void TogglePlay();
        void PlayCue(const CinematicAudioCue& cue);
        void ResetTake();
        void SelectCue(int index);

        CinematicTimeline m_timeline;
        std::unique_ptr<CinematicAudioPreview> m_audio;
        std::filesystem::path m_projectRoot;
        Capture m_capture;
        Preview m_preview;
        std::string m_status;
        char m_take[96] = "Take 1";
        char m_cueName[96] = {};
        char m_cuePath[512] = {};
        // A separate interchange file, never part of the camera/audio take.
        struct TempestPreset
        {
            float sea = 1;
            float wind = 1;
            float buoyancy = 1;
        };
        TempestPreset m_tempest;
        Spark::Cinematic::EnvironmentPreset m_environment;
        char m_environmentPath[512] = "Environment.sparkenv";
        std::string m_environmentStatus;
#ifndef _WIN32
        char m_presetPath[512] = "Tempest.preset";
#endif
        int m_selectedKey = -1;
        int m_selectedCue = -1;
        float m_time = 0;
        bool m_playing = false;
        bool m_paused = false;
        bool m_loop = false;
        bool m_previewing = false;
        bool m_openPending = false;
    };
} // namespace SparkEditor
