/**
 * @file GameModule.h
 * @brief Silent Skyrail Express runtime, using only the installed Spark SDK.
 */
#pragma once
#include <Spark/SparkSDK.h>
#include "Skyrail.h"

#if defined(SPARK_HAS_IMGUI) && __has_include(<imgui.h>)
#include <Spark/TemplateHud.h>
#include <Spark/UiTheme.h>
#include <imgui.h>
#endif

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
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
        West,
        East,
        Fire,
        Roles
    };
    static constexpr std::array<const char*, Roles> Names{
        "Main Camera", "Kestrel",        "Port Rotor",   "Starboard Rotor", "Port Exhaust", "Starboard Exhaust",
        "Port Lamp",   "Starboard Lamp", "Skygate West", "Skygate East",    "Beacon Fire"};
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
        if (m_scene && m_session != NoSession)
        {
            m_scene->CloseSession(m_session);
        }
        m_session = NoSession;
        m_scene = nullptr;
        m_slots = {};
        m_position = 0;
        m_captureTick = 0;
        m_preroll = 0;
        m_playing = m_capture = m_help = false;
        m_sample = Skyrail::At(0.f);
    }

    void OnRender() override
    {
        if (m_scene && m_scene->IsSessionActive(m_session))
        {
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
    [[nodiscard]] bool IsPlaying() const { return m_playing; }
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
        if (m_scene && Controls())
        {
            return;
        }
        if (!m_playing || !std::isfinite(deltaTime) || deltaTime <= 0.f)
        {
            return;
        }
        const double next = m_position + static_cast<double>(deltaTime) * Skyrail::FramesPerSecond;
        SampleFrame(std::fmod(next, static_cast<double>(Skyrail::Frames)));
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
        dl->AddText(font, 12.f * s, place(83), p.muted, "1 / 9  First / last       F1  Hide");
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

    bool SampleFrame(double position)
    {
        m_position = position;
        m_sample = Skyrail::At(static_cast<float>(position));
        if (!m_scene || Apply())
        {
            return true;
        }
        // Close only this session if an owned part disappears during playback.
        OnUnload();
        return false;
    }

    static Skyrail::Point Position(const Pose& t) { return {t.posX, t.posY, t.posZ}; }

    bool Bind()
    {
        for (std::size_t i = 0; i < m_slots.size(); ++i)
        {
            auto& slot = m_slots[i];
            slot.id = m_scene->FindEntity(m_session, Names[i]);
            if (slot.id == NoId || !m_scene->GetTransform(m_session, slot.id, slot.bind))
            {
                return false;
            }
            if (i == Lens ? !m_scene->HasCamera(m_session, slot.id) : !m_scene->HasMeshRenderer(m_session, slot.id))
            {
                return false;
            }
        }
        return m_slots[West].bind.posX < m_slots[East].bind.posX;
    }

    bool Apply()
    {
        if (!m_scene->IsSessionActive(m_session) || !m_scene->HasCamera(m_session, m_slots[Lens].id))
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

        const auto put = [&](std::size_t i, const Pose& t)
        { return m_scene->SetTransform(m_session, m_slots[i].id, t); };
        const auto glow = [&](std::size_t i, float amount)
        { return m_scene->SetEntityEmissive(m_session, m_slots[i].id, amount); };
        const auto& ship = m_sample.aircraft;
        if (!put(Lens, m_sample.camera) || !put(Kestrel, ship))
        {
            return false;
        }

        // Scene poses are the bind pose at frame zero. Never integrate from the last
        // rendered pose, so seeking to a cut cannot accumulate socket or rotor drift.
        for (std::size_t i = PortRotor; i <= StarboardLamp; ++i)
        {
            auto part = m_slots[i].bind;
            const auto mount = Position(part) - Position(m_slots[Kestrel].bind);
            const auto p = Position(ship) + Skyrail::Rotate(mount, ship);
            part.posX = p.x;
            part.posY = p.y;
            part.posZ = p.z;
            part.rotX = ship.rotX;
            part.rotY = ship.rotY;
            part.rotZ += ship.rotZ;
            if (i == PortRotor || i == StarboardRotor)
            {
                part.rotZ += i == PortRotor ? m_sample.rotor : -m_sample.rotor;
            }
            else if (i == PortWake || i == StarboardWake)
            {
                part.scaleZ *= m_sample.thrust;
                if (!glow(i, .11f * m_sample.thrust))
                {
                    return false;
                }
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
        auto west = m_slots[West].bind;
        auto east = m_slots[East].bind;
        const float middle = (west.posX + east.posX) * .5f;
        west.posX = middle - m_sample.gateHalfWidth;
        east.posX = middle + m_sample.gateHalfWidth;
        auto fire = m_slots[Fire].bind;
        // Grow radially so the column stays attached to the top of the beacon.
        fire.scaleX *= m_sample.flameWidth;
        fire.scaleZ *= m_sample.flameWidth;
        return put(West, west) && put(East, east) && put(Fire, fire) && glow(Fire, m_sample.flameGlow) &&
               m_scene->SetEntityVisible(m_session, m_slots[Fire].id, m_sample.burning);
    }

    Spark::ITemplateSceneService* m_scene = nullptr;
    Session m_session = NoSession;
    std::array<Slot, Roles> m_slots{};
    Skyrail::Sample m_sample = Skyrail::At(0.f);
    double m_position = 0.;
    int m_captureTick = 0;
    int m_preroll = 0;
    bool m_playing = false;
    bool m_capture = false;
    bool m_help = false;
};
