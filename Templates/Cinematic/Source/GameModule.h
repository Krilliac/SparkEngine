/**
 * @file GameModule.h
 * @brief Skyrail Express runtime, using only the installed Spark SDK.
 */
#pragma once
#include <Spark/SparkSDK.h>
#include <Spark/TemplateSceneBindings.h>
#include "Skyrail.h"
#include "FlightAudio.h"

#if defined(SPARK_HAS_IMGUI) && __has_include(<imgui.h>)
#include <Spark/TemplateHud.h>
#include <Spark/UiTheme.h>
#include <imgui.h>
#endif

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <string_view>
#include <system_error>

class CinematicModule final : public Spark::IModule
{
    using Id = Spark::TemplateEntityId;
    using Pose = Spark::TemplateTransform;
    using Session = Spark::TemplateSceneSessionId;
    static constexpr auto NoId = Spark::InvalidTemplateEntity;
    static constexpr auto NoSession = Spark::InvalidTemplateSceneSession;
    enum Role : std::size_t
    {
        Lens,
        Kestrel,
        PortRotor,
        StarboardRotor,
        PortWake,
        StarboardWake,
        PortLamp,
        StarboardLamp,
        PortWheel,
        StarboardWheel,
        TailWheel,
        Shadow,
        West,
        East,
        Fire,
        Roles
    };
    static constexpr std::array<const char*, Roles> Names{
        "Main Camera",       "Kestrel",       "Port Rotor",     "Starboard Rotor", "Port Exhaust",
        "Starboard Exhaust", "Port Lamp",     "Starboard Lamp", "Port Wheel",      "Starboard Wheel",
        "Tail Wheel",        "Runway Shadow", "Skygate West",   "Skygate East",    "Beacon Fire"};
    struct Slot
    {
        Id id = NoId;
        Pose bind{};
    };

  public:
    Spark::ModuleInfo GetModuleInfo() const override
    {
        Spark::ModuleInfo info{};
        info.name = "Cinematic";
        info.version = "0.1.0";
        info.sdkVersion = SPARK_SDK_VERSION;
        info.loadOrder = 1000;
        return info;
    }
    bool SupportsHotReload() const override { return false; }

    bool OnLoad(Spark::IEngineContext* context) override
    {
        OnUnload();
        if (!ReadCaptureOptions())
        {
            return false;
        }
        m_playing = true;
        if (!context)
        {
            return true; // A detached director can still be sampled and scrubbed.
        }
        m_scene = context->GetTemplateSceneService();
        if (m_scene)
        {
            for (const char* candidate : {"Startup.sparkscene", "Scenes/Default.sparkscene"})
            {
                m_session = m_scene->OpenSession("Cinematic");
                if (m_session == NoSession)
                {
                    break;
                }
                if (m_scene->LoadSceneFromCandidates(m_session, &candidate, 1) && Bind() && Apply())
                {
                    m_audio.Open(context, m_session, m_capture);
                    return true;
                }
                m_scene->CloseSession(m_session);
                m_session = NoSession;
                m_slots = {};
            }
        }
        OnUnload();
        return false;
    }

    void OnUnload() override
    {
        m_audio.Close();
        m_live.reset();
        if (m_scene && m_session != NoSession)
        {
            m_scene->CloseSession(m_session);
        }
        m_session = NoSession;
        m_bindings = {};
        m_scene = nullptr;
        m_slots = {};
        m_position = 0;
        m_captureTick = 0;
        m_preroll = 0;
        m_playing = m_capture = m_help = m_hostPaused = false;
        m_sample = m_origin;
    }

    // A host pause suspends the voice and film clock together, without changing
    // the user's independent transport state or the capture update sequence.
    void OnPause() override
    {
        if (!m_capture && !m_hostPaused)
        {
            m_hostPaused = true;
            m_audio.Sync(m_position, false);
        }
    }

    void OnResume() override
    {
        if (m_hostPaused)
        {
            m_hostPaused = false;
            SyncTransport();
        }
    }

    void OnRender() override
    {
        if (m_scene && m_scene->IsSessionActive(m_session))
        {
            // Some hosts suspend updates while paused but still draw the editor preview.
            if (!IsPlaying() && !Apply(true))
            {
                OnUnload();
                return;
            }
            m_scene->RenderSession(m_session, m_slots[Lens].id);
        }
    }
    void OnResize(int width, int height) override
    {
        if (m_scene && width > 0 && height > 0 && m_scene->IsSessionActive(m_session))
        {
            m_scene->ResizeViewport(m_session, width, height);
        }
    }

    [[nodiscard]] int GetFrame() const { return static_cast<int>(m_position); }
    [[nodiscard]] double GetSeconds() const { return m_position / Skyrail::FramesPerSecond; }
    [[nodiscard]] bool IsPlaying() const { return m_playing && !m_hostPaused; }
    [[nodiscard]] bool IsCapturing() const { return m_capture; }
    [[nodiscard]] bool ControlsVisible() const { return m_help; }
    [[nodiscard]] const Skyrail::Sample& GetSample() const { return m_sample; }

    bool Replay()
    {
        if (m_capture)
        {
            return false;
        }
        m_playing = true;
        // Also restart a voice when replay is requested twice on frame zero.
        m_audio.Sync(0., false);
        return SampleFrame(0.);
    }
    bool SeekFrame(int frame)
    {
        if (m_capture || frame < 0 || frame >= Skyrail::Frames)
        {
            return false;
        }
        m_playing = false;
        return SampleFrame(frame);
    }
    bool StepFrame(int direction) { return (direction == -1 || direction == 1) && SeekFrame(GetFrame() + direction); }
    bool TogglePlayback()
    {
        if (m_capture)
        {
            return false;
        }
        m_playing = !m_playing;
        SyncTransport();
        return true;
    }

    void OnUpdate(float deltaTime) override
    {
        if (m_capture)
        {
            // Fixed recording samples host UPDATE indices, never dt, fixed updates, presents
            // or input. Hold the final frame so a delayed readback cannot wrap the movie.
            const int index = std::max(0, m_captureTick - m_preroll);
            if (index < Skyrail::Frames - 1)
            {
                ++m_captureTick;
            }
            else
            {
                m_playing = false;
            }
            SampleFrame(index);
            return;
        }
        if (m_hostPaused || (m_scene && Controls()) || !m_playing || !std::isfinite(deltaTime) || deltaTime <= 0.f)
        {
            // Changes at the playhead must not seek the soundtrack or advance the film.
            if (m_scene && !Apply(true))
            {
                OnUnload();
            }
            return;
        }
        if (m_audio.Available())
        {
            // The device keeps running while the host clamps and smooths dt.
            // On the first live update present exactly the requested frame.
            double frame = m_position;
            if (m_live)
            {
                const std::chrono::duration<double> elapsed = Clock::now() - m_live->time;
                frame = m_live->frame + elapsed.count() * Skyrail::FramesPerSecond;
                if (frame >= Skyrail::Frames)
                {
                    // Explicitly restart even if a stall skipped entire laps and
                    // the wrapped frame is later than the last displayed sample.
                    frame = std::fmod(frame, static_cast<double>(Skyrail::Frames));
                    m_audio.Sync(0., false);
                    m_live.reset();
                    if (frame < 1.)
                    {
                        frame = 0.; // Use the master for normal cuts, no temporary seek file.
                    }
                }
            }
            if (SampleFrame(frame, true) && !m_live)
            {
                m_live = Anchor{Clock::now(), m_position};
            }
            return;
        }
        const double next = m_position + static_cast<double>(deltaTime) * Skyrail::FramesPerSecond;
        SampleFrame(std::fmod(next, static_cast<double>(Skyrail::Frames)), true);
    }

    // The film has no permanent overlay. F1 requests a temporary transport guide
    // on hosts which provide the optional ImGui layer.
    void OnImGui() override
    {
#if defined(SPARK_HAS_IMGUI) && __has_include(<imgui.h>)
        if (!m_help || m_capture || ImGui::GetCurrentContext() == nullptr)
        {
            return;
        }
        const auto* vp = ImGui::GetMainViewport();
        auto* dl = ImGui::GetBackgroundDrawList();
        if (!vp || !dl || vp->Size.x <= 0.f || vp->Size.y <= 0.f)
        {
            return;
        }
        namespace Hud = Spark::Templates::Hud;
        const auto p = Hud::CurrentPalette();
        const float s = std::min({p.Px(1.f), vp->Size.x / 406.f, vp->Size.y / 140.f});
        if (!(s > 0.f))
        {
            return;
        }
        const ImVec2 start{vp->Pos.x + 16.f * s, vp->Pos.y + vp->Size.y - 124.f * s};
        Hud::DrawCard(dl, p, start, {start.x + 374.f * s, start.y + 108.f * s}, p.accent);
        const auto place = [&](float y) { return ImVec2{start.x + 14.f * s, start.y + s * y}; };
        const auto name = Skyrail::Titles[static_cast<std::size_t>(m_sample.shot)];
        char strip[112];
        std::snprintf(strip, sizeof(strip), "%s   %03d / %03d    %s", m_playing ? "PLAY" : "PAUSED", GetFrame() + 1,
                      Skyrail::Frames, name.data());
        dl->AddText(Spark::Ui::Sdk::HudFontBold(), 13.f * s, place(12), p.accent, strip);
        Hud::DrawProgressBar(dl, p, place(34), 346.f * s, 4.f * s, static_cast<float>(m_position) / Skyrail::Frames,
                             p.accent);
        auto* font = Spark::Ui::Sdk::HudFont();
        dl->AddText(font, 12.f * s, place(47), p.text, "Space  Play / pause       R  Replay");
        dl->AddText(font, 12.f * s, place(65), p.text, "Left / Right  Frame       Up / Down  Shot");
        dl->AddText(font, 12.f * s, place(83), p.muted,
                    !m_audio.Available() ? "1 / 9  First / last    F1  Hide    Audio off"
                    : m_audio.Muted()    ? "1 / 9  First / last    F1  Hide    M  Unmute"
                                         : "1 / 9  First / last    F1  Hide    M  Mute");
#endif
    }

  private:
    // Reject malformed settings instead of quietly recording interactive, variable-time playback.
    static bool ReadNumber(const char* key, int& result, int fallback = 0)
    {
        result = fallback;
#if defined(_MSC_VER)
        char value[16]{};
        std::size_t n = 0;
        if (getenv_s(&n, value, sizeof(value), key) != 0)
        {
            return false;
        }
        if (n == 0)
        {
            return true;
        }
#else
        const char* value = std::getenv(key);
        if (!value)
        {
            return true;
        }
#endif
        const std::string_view text(value);
        if (text.empty() || text.size() > 3 || text.front() < '0' || text.front() > '9')
        {
            return false;
        }
        const auto end = text.data() + text.size();
        const auto parsed = std::from_chars(text.data(), end, result);
        return parsed.ec == std::errc{} && parsed.ptr == end;
    }

    bool ReadCaptureOptions()
    {
        int fps = 0;
        if (!ReadNumber("SPARK_CINEMATIC_CAPTURE_FPS", fps, -1))
        {
            return false;
        }
        if (fps < 0)
        {
            return true;
        }
        if (fps != Skyrail::FramesPerSecond || !ReadNumber("SPARK_CINEMATIC_CAPTURE_PREROLL", m_preroll) ||
            m_preroll > 240)
        {
            return false;
        }
        m_capture = true;
        return true;
    }

    bool Controls()
    {
        using namespace Spark::TemplateKey;
        const auto down = [&](int key) { return m_scene->WasKeyPressed(key); };
        if (down(F1))
        {
            m_help = !m_help;
        }
        if (down('M'))
        {
            m_audio.ToggleMute();
        }
        if (down('R'))
        {
            return Replay();
        }
        if (down(Space))
        {
            return TogglePlayback();
        }
        constexpr int homeKey = 0x24, endKey = 0x23;
        if (down('1') || down(homeKey))
        {
            return SeekFrame(0);
        }
        if (down('9') || down(endKey))
        {
            return SeekFrame(Skyrail::Frames - 1);
        }
        if (down(Left))
        {
            return SeekFrame(std::max(0, GetFrame() - 1));
        }
        if (down(Right))
        {
            return SeekFrame(std::min(Skyrail::Frames - 1, GetFrame() + 1));
        }
        const auto index = static_cast<std::size_t>(m_sample.shot);
        if (down(Up))
        {
            return SeekFrame(Skyrail::Shots[index == 0 ? 0 : index - 1].begin);
        }
        if (down(Down))
        {
            return SeekFrame(index + 1 < Skyrail::Shots.size() ? Skyrail::Shots[index + 1].begin : Skyrail::Frames - 1);
        }
        return false;
    }

    using Clock = std::chrono::steady_clock;
    struct Anchor
    {
        Clock::time_point time;
        double frame;
    };

    void SyncTransport(bool liveUpdate = false)
    {
        m_audio.Sync(m_position, IsPlaying(), liveUpdate);
        // Anchor after replay or resume has loaded its voice. A transport action
        // before the first positive live tick must not start the clock.
        if (!liveUpdate && IsPlaying() && m_live)
        {
            m_live = Anchor{Clock::now(), m_position};
        }
    }

    bool SampleFrame(double position, bool liveUpdate = false)
    {
        m_position = position;
        if (!m_scene)
        {
            m_sample = Skyrail::At(static_cast<float>(position));
        }
        if (!m_scene || Apply())
        {
            SyncTransport(liveUpdate);
            return true;
        }
        // Close only this session if an owned part disappears during playback.
        OnUnload();
        return false;
    }

    static Skyrail::Point Position(const Pose& t) { return {t.posX, t.posY, t.posZ}; }

    bool Bind()
    {
        m_bindings.Begin(*m_scene, m_session);
        for (std::size_t i = 0; i < m_slots.size(); ++i)
        {
            m_slots[i].id = m_scene->FindEntity(m_session, Names[i]);
        }
        return ReadAnchors();
    }

    bool ReadAnchors()
    {
        for (auto& slot : m_slots)
        {
            if (slot.id == NoId || !m_bindings.Read(slot.id, slot.bind))
            {
                return false;
            }
        }
        return m_slots[West].bind.posX < m_slots[East].bind.posX;
    }

    // Apply the authored change at frame zero to each absolute track sample. Never
    // integrate an edit into the previous sample when seeking or replaying a shot.
    static Pose OffsetTrack(Pose track, const Pose& origin, const Pose& authored)
    {
        track.posX += authored.posX - origin.posX;
        track.posY += authored.posY - origin.posY;
        track.posZ += authored.posZ - origin.posZ;
        track.rotX += authored.rotX - origin.rotX;
        track.rotY += authored.rotY - origin.rotY;
        track.rotZ += authored.rotZ - origin.rotZ;
        track.scaleX *= authored.scaleX;
        track.scaleY *= authored.scaleY;
        track.scaleZ *= authored.scaleZ;
        return track;
    }

    bool Apply(bool editsOnly = false)
    {
        const bool edited = m_bindings.Poll();
        if (editsOnly && !edited)
        {
            return true;
        }
        if ((edited && !ReadAnchors()) || !m_scene->IsSessionActive(m_session) ||
            !m_scene->HasCamera(m_session, m_slots[Lens].id))
        {
            return false;
        }
        for (std::size_t i = Kestrel; i < Roles; ++i)
        {
            if (!m_scene->HasMeshRenderer(m_session, m_slots[i].id))
            {
                return false;
            }
        }

        m_sample = Skyrail::At(static_cast<float>(m_position));
        m_sample.camera = OffsetTrack(m_sample.camera, m_origin.camera, m_slots[Lens].bind);
        m_sample.aircraft = OffsetTrack(m_sample.aircraft, m_origin.aircraft, m_slots[Kestrel].bind);
        const auto put = [&](std::size_t i, const Pose& t) { return m_bindings.Write(m_slots[i].id, t); };
        const auto glow = [&](std::size_t i, float amount)
        { return m_scene->SetEntityEmissive(m_session, m_slots[i].id, amount); };
        const auto& ship = m_sample.aircraft;
        if (!put(Lens, m_sample.camera) || !put(Kestrel, ship))
        {
            return false;
        }

        // Scene poses are the bind pose at frame zero. Never integrate from the last
        // rendered pose, so seeking to a cut cannot accumulate socket or rotor drift.
        for (std::size_t i = PortRotor; i <= TailWheel; ++i)
        {
            auto part = m_slots[i].bind;
            // Sockets are authored in the original aircraft's frame. A change to
            // Kestrel carries the rig, while a change to one socket moves only that part.
            auto mount = Position(part) - Position(m_origin.aircraft);
            mount.x *= ship.scaleX;
            mount.y *= ship.scaleY;
            mount.z *= ship.scaleZ;
            part.scaleX *= ship.scaleX;
            part.scaleY *= ship.scaleY;
            part.scaleZ *= ship.scaleZ;
            const auto p = Position(ship) + Skyrail::Rotate(mount, ship);
            part.posX = p.x;
            part.posY = p.y;
            part.posZ = p.z;
            part.rotX += ship.rotX;
            part.rotY += ship.rotY;
            part.rotZ += ship.rotZ;
            if (i == PortRotor || i == StarboardRotor)
            {
                part.rotZ += i == PortRotor ? m_sample.rotor : -m_sample.rotor;
            }
            else if (i == PortWake || i == StarboardWake)
            {
                part.scaleZ *= std::max(.001f, m_sample.thrust);
                if (!m_scene->SetEntityVisible(m_session, m_slots[i].id, m_sample.thrust > .001f) ||
                    !glow(i, .11f * m_sample.thrust))
                {
                    return false;
                }
            }
            else if (i >= PortWheel)
            {
                part.rotX += i == TailWheel ? m_sample.tailSpin : m_sample.mainSpin;
            }
            else if (!glow(i, m_sample.lamp))
            {
                return false;
            }
            if (!put(i, part))
            {
                return false;
            }
        }
        auto shade = m_slots[Shadow].bind;
        shade.posX = ship.posX + (shade.posX - m_origin.aircraft.posX);
        shade.posZ = ship.posZ + (shade.posZ - m_origin.aircraft.posZ);
        shade.posY = m_sample.shadowY + (shade.posY - m_origin.shadowY);
        shade.scaleX *= std::max(.001f, m_sample.shadowScale);
        shade.scaleZ *= std::max(.001f, m_sample.shadowScale);
        if (!put(Shadow, shade) ||
            !m_scene->SetEntityVisible(m_session, m_slots[Shadow].id, m_sample.shadowScale > .001f))
        {
            return false;
        }
        auto west = m_slots[West].bind;
        auto east = m_slots[East].bind;
        const float middle = (west.posX + east.posX) * .5f;
        const float opening = m_sample.gateHalfWidth / m_origin.gateHalfWidth;
        west.posX = std::lerp(middle, west.posX, opening);
        east.posX = std::lerp(middle, east.posX, opening);
        auto fire = m_slots[Fire].bind;
        // Grow radially so the column stays attached to the top of the beacon.
        fire.scaleX *= m_sample.flameWidth;
        fire.scaleZ *= m_sample.flameWidth;
        return put(West, west) && put(East, east) && put(Fire, fire) && glow(Fire, m_sample.flameGlow) &&
               m_scene->SetEntityVisible(m_session, m_slots[Fire].id, m_sample.burning);
    }

    Skyrail::FlightAudio m_audio;
    std::optional<Anchor> m_live;
    Spark::ITemplateSceneService* m_scene = nullptr;
    Session m_session = NoSession;
    std::array<Slot, Roles> m_slots{};
    Spark::TemplateSceneBindings m_bindings;
    const Skyrail::Sample m_origin = Skyrail::At(0.f);
    Skyrail::Sample m_sample = m_origin;
    double m_position = 0.;
    int m_captureTick = 0;
    int m_preroll = 0;
    bool m_playing = false;
    bool m_capture = false;
    bool m_help = false;
    bool m_hostPaused = false;
};
