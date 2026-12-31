/**
 * @file CinematicAudioPreview.h
 * @brief Bounded editor-thread playback of validated WAV files using private WinMM voices.
 *
 * Unlike process-wide PlaySound, individual devices permit overlapping cues and
 * let us close only the panel's voices. No engine/runtime audio state is touched.
 */
#pragma once

#include <algorithm>
#include <filesystem>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <mmsystem.h>
#endif

namespace SparkEditor
{
    class CinematicAudioPreview
    {
      public:
        CinematicAudioPreview() = default;
        CinematicAudioPreview(const CinematicAudioPreview&) = delete;
        CinematicAudioPreview& operator=(const CinematicAudioPreview&) = delete;
        ~CinematicAudioPreview() { Stop(); }

#ifdef _WIN32
        bool Play(const std::filesystem::path& file)
        {
            Update();
            if (m_voices.size() >= 16)
                return false;
            MCI_OPEN_PARMSW open{};
            open.lpstrDeviceType = L"waveaudio";
            open.lpstrElementName = file.c_str();
            if (mciSendCommandW(0, MCI_OPEN, MCI_OPEN_TYPE | MCI_OPEN_ELEMENT | MCI_WAIT,
                                reinterpret_cast<DWORD_PTR>(&open)) != 0)
                return false;
            MCI_PLAY_PARMS play{};
            if (mciSendCommandW(open.wDeviceID, MCI_PLAY, 0, reinterpret_cast<DWORD_PTR>(&play)) != 0)
            {
                Close(open.wDeviceID);
                return false;
            }
            m_voices.push_back(open.wDeviceID);
            return true;
        }

        void Update()
        {
            std::erase_if(m_voices,
                          [](MCIDEVICEID id)
                          {
                              MCI_STATUS_PARMS status{};
                              status.dwItem = MCI_STATUS_MODE;
                              if (!mciSendCommandW(id, MCI_STATUS, MCI_STATUS_ITEM | MCI_WAIT,
                                                   reinterpret_cast<DWORD_PTR>(&status)) &&
                                  status.dwReturn != MCI_MODE_STOP)
                                  return false;
                              Close(id);
                              return true;
                          });
        }

        bool SetPaused(bool pause)
        {
            bool ok = true;
            std::erase_if(
                m_voices,
                [&](MCIDEVICEID id)
                {
                    MCI_PLAY_PARMS play{};
                    if (!mciSendCommandW(id, pause ? MCI_PAUSE : MCI_PLAY, 0, reinterpret_cast<DWORD_PTR>(&play)))
                        return false;
                    Close(id);
                    ok = false;
                    return true;
                });
            return ok;
        }

        void Stop()
        {
            for (auto id : m_voices)
                Close(id);
            m_voices.clear();
        }

      private:
        static void Close(MCIDEVICEID id) { mciSendCommandW(id, MCI_CLOSE, MCI_WAIT, 0); }

        std::vector<MCIDEVICEID> m_voices;
#else
        bool Play(const std::filesystem::path&) { return false; }
        void Update() {}
        bool SetPaused(bool) { return true; }
        void Stop() {}
#endif
    };
} // namespace SparkEditor
