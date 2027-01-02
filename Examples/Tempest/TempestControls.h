#pragma once

#include "TempestOffline.h"
#include "Spatial.h"
#include "Pressure.h"
#include "PreviewBake.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <exception>
#include <filesystem>
#include <format>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <windows.h>
#include <mmsystem.h>

namespace Tempest::Audio
{
    class Playback
    {
      public:
        explicit Playback(bool muted) : m_muted(muted)
        {
            WAVEFORMATEX format{WAVE_FORMAT_PCM, 2, Rate, Rate * 4, 4, 16, 0};
            if (muted || waveOutOpen(&m_device, WAVE_MAPPER, &format, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR)
                return;
            for (auto& slot : m_ring)
            {
                slot.header.lpData = reinterpret_cast<char*>(slot.block.data());
                slot.header.dwBufferLength = sizeof(Block);
                if (waveOutPrepareHeader(m_device, &slot.header, sizeof(WAVEHDR)) != MMSYSERR_NOERROR)
                {
                    Close();
                    break;
                }
            }
        }
        Playback(const Playback&) = delete;
        Playback& operator=(const Playback&) = delete;
        ~Playback() { Close(); }

        const wchar_t* Status() const
        {
            return m_muted ? L"Muted" : m_device ? L"Spatial stereo" : L"Audio unavailable";
        }

        void Update(double seconds, bool sync, bool paused, const Dynamics& dynamics, float sea, float wind,
                    std::optional<Listener> free)
        {
            if (!m_device)
                return;
            const int now = std::clamp(int(std::lround(seconds * Rate / Frames)), 0, Duration / Frames - 1) * Frames;
            // Retire old blocks on seek/edit, or recover if a long graphics
            // frame has exhausted the 100 ms queue.
            // Compare against consumed samples, not just the end of the queued mix.
            MMTIME cursor{};
            cursor.wType = TIME_SAMPLES;
            bool drift = false;
            if (!sync && !paused && waveOutGetPosition(m_device, &cursor, sizeof(cursor)) == MMSYSERR_NOERROR)
            {
                const int frames = cursor.wType == TIME_SAMPLES ? int(cursor.u.sample)
                                 : cursor.wType == TIME_BYTES ? int(cursor.u.cb / 4)
                                 : cursor.wType == TIME_MS ? int(cursor.u.ms * (Rate / 1000)) : -1;
                drift = frames >= 0 && std::abs(m_origin + frames - now) > 5 * Frames;
            }
            if (sync || drift ||
                (!paused && (now > m_stream.next + Frames || m_stream.next > now + int(m_ring.size() + 4) * Frames)))
            {
                if (waveOutReset(m_device) != MMSYSERR_NOERROR)
                    return Close();
                m_origin = now;
                m_stream.Seek(now);
                m_slot = 0;
            }
            if (paused)
                return;
            for (std::size_t i = 0; i < m_ring.size() && m_stream.next < Duration; ++i)
            {
                auto& slot = m_ring[m_slot];
                if (slot.header.dwFlags & WHDR_INQUEUE)
                    break;
                m_stream.Fill(slot.block, dynamics, sea, wind, free);
                if (waveOutWrite(m_device, &slot.header, sizeof(WAVEHDR)) != MMSYSERR_NOERROR)
                    return Close();
                m_slot = (m_slot + 1) % m_ring.size();
            }
        }

      private:
        void Close()
        {
            if (!m_device)
                return;
            waveOutReset(m_device);
            for (auto& slot : m_ring)
                if (slot.header.dwFlags & WHDR_PREPARED)
                    waveOutUnprepareHeader(m_device, &slot.header, sizeof(WAVEHDR));
            waveOutClose(m_device);
            m_device = nullptr;
        }
        struct Slot
        {
            WAVEHDR header{};
            Block block;
        };
        bool m_muted;
        HWAVEOUT m_device{};
        int m_origin = 0;
        Stream m_stream;
        std::array<Slot, 12> m_ring{};
        std::size_t m_slot = 0;
    };
} // namespace Tempest::Audio

namespace Tempest
{
    void RunPreviewChecks();

    struct Camera
    {
        bool active = false;
        float x = 84, y = 26, z = 128, yaw = -2.56f, pitch = -0.12f;
        void Look(float dx, float dy)
        {
            yaw = std::remainder(yaw + dx, 6.2831853f);
            pitch = std::clamp(pitch + dy, -1.55f, 1.55f);
        }
    };

    // Render-thread state. Rebuild only after an edit, then sample the same
    // trajectory for preview, scrubbing, export, and diagnostics.
    struct Scene
    {
        bool section = false, hasVolume = true;
        Camera camera;
        Controls controls;
        std::unique_ptr<Dynamics> dynamics;
        std::unique_ptr<WaterPlayback> water;
        bool feedback, pressureEnabled;
        explicit Scene(Controls c, bool feedbackEnabled = true, bool pressure = true)
            : feedback(feedbackEnabled), pressureEnabled(pressure) { Apply(c); }
        void Apply(Controls c)
        {
            if (dynamics && controls == c)
                return;
            dynamics = PressureDynamics(c.sea, c.wind, c.buoyancy, feedback, pressureEnabled, pressureEnabled);
            controls = c;
        }
    };

    class Editor
    {
      public:
        explicit Editor(Scene& scene, const std::filesystem::path& directory, bool muted = false)
            : m_scene(scene), m_pending(scene.controls), m_preset(directory / L"Tempest.preset"), m_audio(muted)
        {
        }

        bool Input(HWND window, UINT message, WPARAM key, LPARAM data)
        {
            auto& camera = m_scene.camera;
            if (message == WM_KILLFOCUS)
            {
                m_down.fill(false);
                if (GetCapture() == window)
                    ReleaseCapture();
            }
            if (message == WM_RBUTTONDOWN && camera.active)
            {
                SetCapture(window);
                m_last = Mouse(data);
                return true;
            }
            if (message == WM_RBUTTONUP && GetCapture() == window)
            {
                ReleaseCapture();
                return true;
            }
            if (message == WM_MOUSEMOVE && camera.active && GetCapture() == window)
            {
                const auto cursor = Mouse(data);
                camera.Look(float(cursor.x - m_last.x) * 0.003f, float(m_last.y - cursor.y) * 0.003f);
                m_last = cursor;
                return true;
            }
            if ((message != WM_KEYDOWN && message != WM_KEYUP) || key >= m_down.size())
                return false;
            m_down[key] = (message == WM_KEYDOWN);
            if (message == WM_KEYUP)
                return true;
            const bool repeat = (data & (1u << 30)) != 0;
            if (m_down[VK_CONTROL] && (key == 'S' || key == 'O'))
            {
                if (!repeat)
                    Preset(key == 'S');
                return true;
            }
            if (key >= '1' && key <= '6')
            {
                const auto step = key % 2 ? -0.05f : 0.05f;
                auto& value = key <= '2' ? m_pending.sea : key <= '4' ? m_pending.wind : m_pending.buoyancy;
                value = std::clamp(std::round((value + step) * 20) / 20, key <= '4' ? 0.f : 0.8f,
                                   key <= '4' ? 1.25f : 1.2f);
                m_note.clear();
                return true;
            }
            if (key == VK_OEM_4 || key == VK_OEM_6 || key == VK_OEM_COMMA || key == VK_OEM_PERIOD)
            {
                const int step = key == VK_OEM_4 ? -60 : key == VK_OEM_6 ? 60 : key == VK_OEM_COMMA ? -1 : 1;
                m_time = std::clamp(std::floor(m_time * 60 + 0.00001) + step, 0., 2999.) / 60.;
                m_paused = true;
                m_sync = true;
            }
            if (!repeat)
            {
                if (key == 'V' && m_scene.hasVolume)
                {
                    m_scene.section = !m_scene.section;
                    m_captionTimer = 0;
                }
                if (key == 'F')
                    camera.active = !camera.active;
                if (key == VK_HOME)
                {
                    m_pending = {};
                    camera = {};
                    m_scene.section = false;
                    m_note.clear();
                }
                if (key == VK_SPACE || key == 'R')
                {
                    if (key == 'R')
                        m_time = 0;
                    m_paused = key == VK_SPACE && !m_paused;
                    m_sync = true;
                }
            }
            return true;
        }

        template <typename Prepare>
        float Tick(HWND window, double elapsed, Prepare&& prepareWater)
        {
            // The visible scene stays coherent while edits are being solved.
            // Catch up to a moving playhead in bounded slices before swapping.
            try
            {
                if (m_next && m_next->controls != m_pending)
                    RetireNext();
                if (!m_next)
                {
                    m_bake.Request(m_pending, m_scene.controls, m_scene.feedback, m_scene.pressureEnabled,
                                   m_scene.hasVolume);
                    m_next = m_bake.Poll();
                }
                if (m_next && m_next->controls == m_pending)
                {
                    const int budget = 2 + int(std::clamp(elapsed * Fluid::Hz, 0., 4.));
                    if (!m_scene.hasVolume ||
                        m_next->water->Prepare(*m_next->dynamics, m_pending.sea, m_pending.wind, m_pending.buoyancy,
                                               m_scene.feedback, float(m_time), false, budget))
                    {
                        m_scene.controls = m_pending;
                        m_scene.dynamics.swap(m_next->dynamics);
                        if (m_scene.hasVolume)
                            m_scene.water.swap(m_next->water);
                        RetireNext();
                        m_sync = true;
                    }
                }
            }
            catch (const std::exception&)
            {
                RetireNext();
                m_pending = m_scene.controls;
                m_note = L"Storm edit failed, keeping previous settings";
                m_captionTimer = 0;
            }
            if (!m_paused && !m_sync)
            {
                m_time += elapsed;
                if (m_time >= 50)
                {
                    m_time = std::fmod(m_time, 50.);
                    m_sync = true;
                }
            }
            auto& camera = m_scene.camera;
            if (camera.active && !m_down[VK_CONTROL])
            {
                auto axis = [&](int plus, int minus) { return float(m_down[plus]) - float(m_down[minus]); };
                const float dt = float(std::min(elapsed, 0.08));
                camera.Look(axis(VK_RIGHT, VK_LEFT) * dt, axis(VK_UP, VK_DOWN) * dt);
                const float step = dt * (m_down[VK_SHIFT] ? 80.f : 24.f);
                const float forward = axis('W', 'S') * step, side = axis('D', 'A') * step;
                const float horizontal = forward * std::cos(camera.pitch);
                camera.x += std::sin(camera.yaw) * horizontal + std::cos(camera.yaw) * side;
                camera.z += std::cos(camera.yaw) * horizontal - std::sin(camera.yaw) * side;
                camera.y += forward * std::sin(camera.pitch) + step * axis('E', 'Q');
            }
            if (m_sync)
                prepareWater(float(m_time));
            std::optional<Listener> free;
            if (camera.active)
                free = FreeListener(camera.x, camera.y, camera.z, camera.yaw, camera.pitch);
            m_audio.Update(m_time, m_sync, m_paused, *m_scene.dynamics, m_scene.controls.sea, m_scene.controls.wind, free);
            m_captionTimer -= elapsed;
            if (m_sync || m_captionTimer <= 0)
            {
                std::wstring status = m_note.empty() ? m_audio.Status() : m_note.c_str();
                if (m_next)
                    status = L"Syncing new water";
                else if (m_pending != m_scene.controls)
                    status = std::format(L"Preparing storm {}%", m_bake.Percent());
                auto title = std::format(
                    L"Tempest {:.2f}s {} | 1/2 Sea {:.2f}   3/4 Wind {:.2f}   5/6 Buoyancy {:.2f}  {} | {} | Space "
                    L"pause   [] seek   , . frame   R replay   Home reset   Ctrl+S/O preset",
                    m_time, m_paused ? L"Paused" : L"Playing", m_pending.sea, m_pending.wind, m_pending.buoyancy,
                    status,
                    m_scene.section ? L"V film   Slice +21m   teal rising / blue falling / ivory spray" :
                    camera.active ? L"F film   WASD/QE   arrows/RMB drag" : m_scene.hasVolume ? L"F free camera   V slice" : L"F free camera");
                if (window)
                    SetWindowTextW(window, title.c_str());
                m_captionTimer = 0.1;
            }
            m_sync = false;
            return float(m_time);
        }

      private:
        void RetireNext()
        {
            if (m_next)
            {
                m_bake.Retire(std::move(*m_next));
                m_next.reset();
            }
        }

        static POINT Mouse(LPARAM data) { return {short(LOWORD(data)), short(HIWORD(data))}; }
        void Preset(bool save)
        {
            try
            {
                if (save)
                    m_pending.Save(m_preset);
                else
                    m_pending = Controls::Load(m_preset);
                m_note = save ? L"Saved" : L"Loaded";
            }
            catch (const std::exception&)
            {
                m_note = save ? L"Save failed" : L"Load failed";
            }
        }
        PreviewBake m_bake;
        std::optional<PreviewBake::Result> m_next;
        Scene& m_scene;
        Controls m_pending;
        std::filesystem::path m_preset;
        std::wstring m_note;
        double m_time = 0, m_captionTimer = 0;
        bool m_paused = false, m_sync = true;
        Audio::Playback m_audio;
        std::array<bool, 256> m_down{};
        POINT m_last{};
    };
} // namespace Tempest
