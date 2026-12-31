/**
 * @file GameModule.h
 * @brief MultiplayerArena -- bounded local arena game module
 *
 * The deterministic lobby and match rules are transport-neutral. When loaded
 * by SparkEngine, the module supplies a two-player keyboard match around them.
 */

#pragma once

#include "IonCourtMotion.h"
#include <Spark/NativeGraphics.h>
#include <Spark/SparkSDK.h>
#include <Spark/TemplateSceneBindings.h>

#if defined(SPARK_HAS_IMGUI) && __has_include(<imgui.h>)
#include <Spark/TemplateHud.h>
#include <Spark/UiTheme.h>
#include <imgui.h>
#endif

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <numbers>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

enum class ArenaTeam : uint8_t
{
    Unassigned = 0,
    Cyan = 1,
    Magenta = 2
};

[[nodiscard]] constexpr bool IsPlayableArenaTeam(uint8_t team)
{
    return team == static_cast<uint8_t>(ArenaTeam::Cyan) || team == static_cast<uint8_t>(ArenaTeam::Magenta);
}

struct NetPlayer
{
    uint32_t playerId = 0;
    std::string name;
    uint8_t team = static_cast<uint8_t>(ArenaTeam::Unassigned); ///< Stable wire IDs: 1 = cyan, 2 = magenta
    float health = 100.0f;
    uint32_t kills = 0;
    uint32_t deaths = 0;
    uint32_t assists = 0;
    uint32_t score = 0;
    bool isReady = false;
    bool isAlive = true;
    float respawnTimer = 0.0f;
};

enum class MatchPhase : uint8_t
{
    Lobby = 0,
    Countdown = 1,
    InProgress = 2,
    Overtime = 3,
    PostMatch = 4
};

struct MatchState
{
    MatchPhase phase = MatchPhase::Lobby;
    float matchTimer = 0.0f;
    float matchDuration = 300.0f;
    float countdownTimer = 5.0f;
    uint32_t teamCyanScore = 0;
    uint32_t teamMagentaScore = 0;
    uint32_t scoreLimit = 50;
    uint32_t minPlayers = 2;
};

class MultiplayerArenaModule final : public Spark::IModule
{
  public:
    /// F2 tours three optional sets. Meshes live in this project, media in the shared Assets pack.
    struct ShowcaseProp
    {
        std::string_view name, mesh;
        Spark::TemplateTransform pose;
        Spark::TemplateColorRgba tint;
    };
    struct ShowcaseZone
    {
        std::string_view name;
        Spark::TemplateTransform camera;
        std::array<ShowcaseProp, 2> props;
    };
    struct Showcase
    {
        std::string_view material, badge, cue;
        std::string_view sky;
        Spark::WeatherPreset weather;
        float hour;
        Spark::Vec3 keyColor;
        float keyIntensity;
        std::array<ShowcaseZone, 3> zones;
    };

    [[nodiscard]] static const Showcase& GetShowcase()
    {
        static constexpr Showcase stage{"Assets/Materials/racing_asphalt_curb.json",
                                        "Assets/Textures/Badges/multiplayer_arena_badge.png",
                                        "Assets/Audio/Showcase/multiplayer_arena.wav",
                                        "Floodlit dusk",
                                        Spark::WeatherPreset::Clear,
                                        19.0f,
                                        {1.0f, 0.957f, 0.843f},
                                        1.0f,
                                        {{{"Cyan Equipment Bay",
                                           {-4.7694f, 3.9302f, -6.2708f, 34.0f, -26.0f, 0.0f, 1.0f, 1.0f, 1.0f},
                                           {{{"Cyan Equipment Screen",
                                              "Assets/Models/IonCourt/rapids.obj",
                                              {-7.65f, 0.0f, -1.8f, 0.0f, 90.0f, 0.0f, 2.2f, 1.0f, 0.68f},
                                              {0.89f, 0.99f, 1.0f, 1.0f}},
                                             {"Cyan Equipment Cell",
                                              "Assets/Models/IonCourt/crest.obj",
                                              {-6.6f, 0.05f, -1.8f, 0.0f, 0.0f, 0.0f, 0.8f, 0.8f, 0.8f},
                                              {1.0f, 0.96f, 0.9f, 1.0f}}}}},
                                          {"Magenta Equipment Bay",
                                           {4.7694f, 3.9302f, 6.2708f, 34.0f, 154.0f, 0.0f, 1.0f, 1.0f, 1.0f},
                                           {{{"Magenta Equipment Screen",
                                              "Assets/Models/IonCourt/flare.obj",
                                              {7.65f, 0.0f, 1.8f, 0.0f, 90.0f, 0.0f, 2.2f, 1.0f, 0.68f},
                                              {1.0f, 0.88f, 0.95f, 1.0f}},
                                             {"Magenta Equipment Cell",
                                              "Assets/Models/IonCourt/crest.obj",
                                              {6.6f, 0.05f, 1.8f, 0.0f, 0.0f, 0.0f, 0.8f, 0.8f, 0.8f},
                                              {1.0f, 0.96f, 0.9f, 1.0f}}}}},
                                          {"Spectator Gantry",
                                           {-2.1806f, 4.2802f, 4.2292f, 34.0f, 26.0f, 0.0f, 1.0f, 1.0f, 1.0f},
                                           {{{"Spectator Gantry Rail",
                                              "Assets/Models/IonCourt/wicket.obj",
                                              {0.0f, 0.0f, 8.7f, 0.0f, 0.0f, 0.0f, 4.0f, 0.8f, 1.0f},
                                              {0.89f, 0.92f, 1.0f, 1.0f}},
                                             {"Spectator Signal Beacon",
                                              "Assets/Models/IonCourt/crest.obj",
                                              {0.0f, 0.86f, 8.7f, 0.0f, 0.0f, 0.0f, 0.65f, 0.65f, 0.65f},
                                              {1.0f, 0.96f, 0.9f, 1.0f}}}}}}}};
        return stage;
    }

    [[nodiscard]] static bool IsValidPose(const Spark::TemplateTransform& pose)
    {
        return std::isfinite(pose.posX) && std::isfinite(pose.posY) && std::isfinite(pose.posZ) &&
               std::isfinite(pose.rotX) && std::isfinite(pose.rotY) && std::isfinite(pose.rotZ) &&
               std::isfinite(pose.scaleX) && std::isfinite(pose.scaleY) && std::isfinite(pose.scaleZ) &&
               pose.scaleX > 0.0f && pose.scaleY > 0.0f && pose.scaleZ > 0.0f;
    }

    [[nodiscard]] static bool IsValidShowcaseLighting(const Showcase& stage)
    {
        // These are normalized key colors with up to two stops of gain.
        const auto& key = stage.keyColor;
        return !stage.sky.empty() && stage.weather <= Spark::WeatherPreset::Cloudy && stage.hour >= 0.0f &&
               stage.hour < 24.0f && stage.keyIntensity > 0.0f && stage.keyIntensity <= 4.0f && key.x >= 0.0f &&
               key.x <= 1.0f && key.y >= 0.0f && key.y <= 1.0f && key.z >= 0.0f && key.z <= 1.0f &&
               (key.x > 0.0f || key.y > 0.0f || key.z > 0.0f);
    }

    [[nodiscard]] static bool IsValidShowcaseZone(const ShowcaseZone& zone)
    {
        const auto& camera = zone.camera;
        if (zone.name.empty() || !IsValidPose(camera) || std::abs(camera.rotX) > 90.0f ||
            std::abs(camera.rotY) > 360.0f || std::abs(camera.rotZ) > 180.0f)
        {
            return false;
        }
        for (const auto& prop : zone.props)
        {
            const auto& tint = prop.tint;
            if (prop.name.empty() || prop.mesh.empty() || !IsValidPose(prop.pose) ||
                !(tint.r >= 0 && tint.r <= 1 && tint.g >= 0 && tint.g <= 1 && tint.b >= 0 && tint.b <= 1 &&
                  tint.a > 0 && tint.a <= 1))
            {
                return false;
            }
        }

        // With fixed orientation and a straight dolly, checking both ends of the 60-degree
        // viewing cone covers the entire move. Positive pitch looks down.
        const double pitch = camera.rotX * std::numbers::pi / 180.0;
        const double yaw = camera.rotY * std::numbers::pi / 180.0;
        const double forwardX = std::sin(yaw) * std::cos(pitch);
        const double forwardY = -std::sin(pitch);
        const double forwardZ = std::cos(yaw) * std::cos(pitch);
        for (const auto& eye : {camera, SampleShowcaseCamera(zone, kShowcaseMoveSeconds)})
        {
            for (const auto& prop : zone.props)
            {
                const double x = static_cast<double>(prop.pose.posX) - eye.posX;
                const double y = static_cast<double>(prop.pose.posY) - eye.posY;
                const double z = static_cast<double>(prop.pose.posZ) - eye.posZ;
                const double depth = x * forwardX + y * forwardY + z * forwardZ;
                if (depth <= 0.1 || depth * depth < 0.75 * (x * x + y * y + z * z))
                {
                    return false;
                }
            }
        }
        return true;
    }

    /// Index zero resumes gameplay. Commit a cut only after both new props are ready.
    bool SelectShowcaseView(std::size_t index)
    {
        const auto& stage = GetShowcase();
        if (index == m_showcaseView)
        {
            return true;
        }
        if (index > stage.zones.size() ||
            (index != 0 && (!IsValidShowcaseLighting(stage) || !IsValidShowcaseZone(stage.zones[index - 1]))))
        {
            return false;
        }

        auto next = kNoShowcaseProps;
        if (m_scene && index != 0)
        {
            if (!m_scene->IsSessionActive(m_session))
            {
                return false;
            }
            const auto& props = stage.zones[index - 1].props;
            for (std::size_t i = 0; i < props.size(); ++i)
            {
                const auto& prop = props[i];
                next[i] = m_scene->CreateMeshProp(m_session, prop.name, prop.mesh, prop.pose);
                // Apply the key locally. Global weather and time belong to the host.
                const auto& color = stage.keyColor;
                const Spark::TemplateColorRgba tint{std::min(1.0f, prop.tint.r * color.x * stage.keyIntensity),
                                                    std::min(1.0f, prop.tint.g * color.y * stage.keyIntensity),
                                                    std::min(1.0f, prop.tint.b * color.z * stage.keyIntensity),
                                                    prop.tint.a};
                if (next[i] == Spark::InvalidTemplateEntity || !m_scene->SetEntityColorTint(m_session, next[i], tint))
                {
                    RemoveShowcaseProps(next);
                    return false;
                }
            }
        }
        RemoveShowcaseProps(m_showcaseProps);
        m_showcaseProps = next;
        const bool entering = m_showcaseView == 0 && index != 0;
        m_showcaseView = index;
        m_viewSeconds = 0.0f;
        if (entering)
        {
            m_motion.HideSparks();
            PlayCue(m_tourCue, 0.45f);
        }
        return true;
    }

    void CycleShowcaseView()
    {
        // A broken optional set must never trap the player in the tour.
        if (!SelectShowcaseView((m_showcaseView + 1) % (GetShowcase().zones.size() + 1)))
        {
            SelectShowcaseView(0);
        }
    }

    [[nodiscard]] const ShowcaseZone* GetShowcaseView() const
    {
        return m_showcaseView ? &GetShowcase().zones[m_showcaseView - 1] : nullptr;
    }
    [[nodiscard]] float GetShowcaseSeconds() const { return m_viewSeconds; }

    /// Ease toward the featured prop over two seconds. Always sample the authored pose, never the last draw.
    [[nodiscard]] std::optional<Spark::TemplateTransform> GetShowcaseCamera() const
    {
        const auto* view = GetShowcaseView();
        if (!view)
        {
            return std::nullopt;
        }
        return SampleShowcaseCamera(*view, m_viewSeconds);
    }

    Spark::ModuleInfo GetModuleInfo() const override
    {
        Spark::ModuleInfo info{};
        info.name = "MultiplayerArena";
        info.version = "0.2.0";
        info.sdkVersion = SPARK_SDK_VERSION;
        info.loadOrder = 1000;
        return info;
    }

    bool OnLoad(Spark::IEngineContext* context) override
    {
        OnUnload();
        m_context = context;
        m_match = MatchState{};
        m_players.clear();
        m_cyanAmmo = kMaxAmmo;
        m_magentaAmmo = kMaxAmmo;
        m_controlsLegendHeld = false;
        m_controlsLegendVisible = true;
        ResetRuntimeHandles();
        ResetInputEdges();

        if (!context)
        {
            return true;
        }

        m_scene = context->GetTemplateSceneService();
        if (!m_scene || !LoadScene())
        {
            OnUnload();
            return false;
        }

        ConfigurePlayableMatch();
        const bool interactive = context->GetGraphics() && !context->IsHeadless();
        if (interactive)
        {
            const Spark::NativeGraphics window(*context->GetGraphics());
            if (window.GetWindowWidth() && window.GetWindowHeight())
            {
                m_aspect = static_cast<float>(window.GetWindowWidth()) / static_cast<float>(window.GetWindowHeight());
            }
            constexpr Spark::Color white{};
            constexpr Spark::TemplateColorRgba tint{white.r, white.g, white.b, white.a};
            constexpr auto sheet = "Assets/multiplayer_arena_runtime_sheet.png";
            m_cyanHudEntity =
                m_scene->CreateHudSprite(m_session, "Arena Cyan HUD", sheet, Spark::MakeTemplateSheetCell(0, 0), tint);
            m_magentaHudEntity = m_scene->CreateHudSprite(m_session, "Arena Magenta HUD", sheet,
                                                          Spark::MakeTemplateSheetCell(1, 0), tint);
            m_phaseHudEntity =
                m_scene->CreateHudSprite(m_session, "Arena Phase HUD", sheet, Spark::MakeTemplateSheetCell(2, 1), tint);
        }

        if (interactive || context->GetAudio())
        {
            const auto& stage = GetShowcase();
            const auto utf8 = m_scene->GetProjectRootUtf8(m_session);
            const std::filesystem::path root(std::u8string(utf8.begin(), utf8.end()));
            std::error_code ec;
            if (interactive)
            {
                m_motion.Bind(*m_scene, m_session, m_shieldEntity, root);
            }
            if (interactive && !root.empty() && std::filesystem::is_regular_file(root / stage.badge, ec))
            {
                m_badge =
                    m_scene->CreateHudSprite(m_session, "Showcase Badge", stage.badge, {0, 0, 1, 1}, {1, 1, 1, 1});
                if (m_badge != Spark::InvalidTemplateEntity)
                {
                    m_scene->SetSpriteMetrics(m_session, m_badge, 128, 128, 128.0f, 101);
                    m_scene->SetEntityVisible(m_session, m_badge, false);
                }
            }
            if (!root.empty() && context->GetAudio())
            {
                // The sound registry is shared by sessions. Retain only successful registrations.
                const auto prefix = "MultiplayerArena/" + std::to_string(m_session) + "/";
                const auto load = [&](std::string_view path)
                {
                    const auto asset = root / path;
                    if (!std::filesystem::is_regular_file(asset, ec))
                    {
                        return std::string{};
                    }
                    const auto file = asset.generic_u8string();
                    const auto key = prefix + std::string(path);
                    const std::string_view utf8Path{reinterpret_cast<const char*>(file.data()), file.size()};
                    return m_scene->LoadSoundCue(key, utf8Path) ? key : std::string{};
                };
                m_tourCue = load(stage.cue);
                m_shieldCue = load("Assets/Audio/Showcase/shield.wav");
                m_blastCue = load("Assets/Audio/Showcase/blast.wav");
            }
        }
        SyncRuntimeState();
        return true;
    }

    void OnUnload() override
    {
        for (auto* key : {&m_tourCue, &m_shieldCue, &m_blastCue})
        {
            if (m_scene && !key->empty())
            {
                m_scene->UnloadSoundCue(*key);
            }
            key->clear();
        }
        m_motion = {};
        m_aspect = 4.0f / 3.0f;
        m_showcaseProps = kNoShowcaseProps;
        m_showcaseView = 0;
        m_viewSeconds = 0.0f;
        m_badge = Spark::InvalidTemplateEntity;
        if (m_scene && m_session != Spark::InvalidTemplateSceneSession)
        {
            m_scene->CloseSession(m_session);
        }
        m_session = Spark::InvalidTemplateSceneSession;
        m_bindings = {};
        m_scene = nullptr;
        ResetRuntimeHandles();
        m_controlsLegendHeld = false;
        m_context = nullptr;
        m_match = {};
        m_players.clear();
        m_cyanSpawn = {};
        m_magentaSpawn = {};
        m_cyanAmmo = kMaxAmmo;
        m_magentaAmmo = kMaxAmmo;
        ResetInputEdges();
        m_controlsLegendVisible = true;
    }

    bool SupportsHotReload() const override { return false; }

    void OnUpdate(float deltaTime) override
    {
        if (!std::isfinite(deltaTime) || deltaTime <= 0.0f)
        {
            return;
        }

        // Deadlines use a bounded wall clock; movement and physics use at most 250 ms.
        const float clockDeltaTime = std::min(deltaTime, m_match.matchDuration);
        deltaTime = std::min(deltaTime, 0.25f);
        if (m_bindings.Poll())
        {
            ApplySceneEdits();
        }
        constexpr int tourKey = 0x71; // F2
        if (m_scene && m_scene->WasKeyPressed(tourKey))
        {
            CycleShowcaseView();
        }
        if (GetShowcaseView())
        {
            m_viewSeconds += deltaTime;
            return;
        }

        m_motion.Advance(clockDeltaTime);
        const auto previousPhase = m_match.phase;
        switch (m_match.phase)
        {
        case MatchPhase::Lobby:
            UpdateLobby();
            break;
        case MatchPhase::Countdown:
            m_match.countdownTimer = std::max(0.0f, m_match.countdownTimer - clockDeltaTime);
            if (m_match.countdownTimer == 0.0f)
            {
                m_match.phase = MatchPhase::InProgress;
            }
            break;
        case MatchPhase::InProgress:
        case MatchPhase::Overtime:
            UpdateMatch(clockDeltaTime);
            break;
        case MatchPhase::PostMatch:
            break;
        }

        UpdateRuntimeInput(deltaTime);
        if (previousPhase == MatchPhase::Countdown && m_match.phase == MatchPhase::InProgress)
        {
            PlayCue(m_shieldCue, 0.52f);
        }
        SyncRuntimeState();
    }

    void OnRender() override
    {
        if (m_scene && m_scene->IsSessionActive(m_session))
        {
            // Borrow the existing lens for the draw only. Never replace the gameplay camera.
            Spark::TemplateTransform saved{};
            const auto shot = GetShowcaseCamera();
            const bool ready = m_scene->GetTransform(m_session, m_cameraEntity, saved) && IsValidPose(saved);
            const bool touring = ready && shot && m_scene->SetTransform(m_session, m_cameraEntity, *shot);
            const bool interactive = m_context->GetGraphics() && !m_context->IsHeadless();
            const bool broadcast = !shot && ready && interactive && m_motion.Active() &&
                                   m_scene->SetTransform(m_session, m_cameraEntity,
                                                         IonCourtMotion::BroadcastCamera(saved, Intro(), m_aspect));
            if (interactive)
            {
                PlaceMatchHud(touring);
            }
            if (m_badge != Spark::InvalidTemplateEntity)
            {
                m_scene->SetEntityVisible(m_session, m_badge, touring);
                if (touring)
                {
                    m_scene->PlaceHudSprite(m_session, m_cameraEntity, m_badge, 0.13f, 0.08f, 0.32f, 0.055f, 0.055f);
                }
            }
            m_scene->RenderSession(m_session, m_cameraEntity);
            if (touring || broadcast)
            {
                m_scene->SetTransform(m_session, m_cameraEntity, saved);
            }
        }
    }
    void OnResize(int width, int height) override
    {
        if (width <= 0 || height <= 0)
        {
            return;
        }

        if (m_scene)
        {
            m_aspect = static_cast<float>(width) / static_cast<float>(height);
            m_scene->ResizeViewport(m_session, width, height);
        }
    }

    void OnImGui() override
    {
#if defined(SPARK_HAS_IMGUI) && __has_include(<imgui.h>)
        if (!m_scene || !m_scene->IsSessionActive(m_session) || ImGui::GetCurrentContext() == nullptr)
        {
            return;
        }
        RenderOverlay();
#endif
    }

    bool AddPlayer(uint32_t playerId, const std::string& name, uint8_t team)
    {
        if (m_match.phase != MatchPhase::Lobby || name.empty() || !IsPlayableArenaTeam(team) ||
            std::ranges::any_of(m_players, [playerId](const NetPlayer& player) { return player.playerId == playerId; }))
        {
            return false;
        }
        NetPlayer player;
        player.playerId = playerId;
        player.name = name;
        player.team = team;
        m_players.push_back(std::move(player));
        return true;
    }

    bool SetReady(uint32_t playerId, bool ready)
    {
        if (m_match.phase != MatchPhase::Lobby)
        {
            return false;
        }
        const auto player = FindPlayer(playerId);
        if (player == m_players.end())
        {
            return false;
        }
        player->isReady = ready;
        return true;
    }

    bool RecordElimination(uint32_t killerId, uint32_t victimId)
    {
        if ((m_match.phase != MatchPhase::InProgress && m_match.phase != MatchPhase::Overtime) || killerId == victimId)
        {
            return false;
        }
        const auto killer = FindPlayer(killerId);
        const auto victim = FindPlayer(victimId);
        if (killer == m_players.end() || victim == m_players.end() || !killer->isAlive || !victim->isAlive ||
            killer->team == victim->team)
        {
            return false;
        }

        ++killer->kills;
        killer->score += 10;
        if (killer->team == static_cast<uint8_t>(ArenaTeam::Cyan) && m_cyanAmmo > 0)
        {
            --m_cyanAmmo;
        }
        else if (killer->team == static_cast<uint8_t>(ArenaTeam::Magenta) && m_magentaAmmo > 0)
        {
            --m_magentaAmmo;
        }
        ++victim->deaths;
        victim->health = 0.0f;
        victim->isAlive = false;
        victim->respawnTimer = 3.0f;
        uint32_t& teamScore =
            killer->team == static_cast<uint8_t>(ArenaTeam::Cyan) ? m_match.teamCyanScore : m_match.teamMagentaScore;
        ++teamScore;
        m_motion.Strike(EntityForTeam(victim->team));
        PlayCue(m_blastCue, 0.62f);
        if (teamScore >= m_match.scoreLimit ||
            (m_match.phase == MatchPhase::Overtime && m_match.teamCyanScore != m_match.teamMagentaScore))
        {
            m_match.phase = MatchPhase::PostMatch;
        }
        return true;
    }

    void RestartMatch()
    {
        m_motion.Reset();
        m_match = MatchState{};
        if (m_scene && m_scene->IsSessionActive(m_session))
        {
            m_match.matchDuration = RuntimeMatchDuration;
            m_match.scoreLimit = RuntimeScoreLimit;
        }
        for (auto& player : m_players)
        {
            const uint32_t id = player.playerId;
            const std::string name = player.name;
            const uint8_t team = player.team;
            player = {};
            player.playerId = id;
            player.name = name;
            player.team = team;
        }
        m_cyanAmmo = kMaxAmmo;
        m_magentaAmmo = kMaxAmmo;
        ResetPlayerTransform(static_cast<uint8_t>(ArenaTeam::Cyan));
        ResetPlayerTransform(static_cast<uint8_t>(ArenaTeam::Magenta));
    }

    [[nodiscard]] bool IsLobbyReady() const
    {
        if (m_match.phase != MatchPhase::Lobby || m_players.size() < m_match.minPlayers)
        {
            return false;
        }
        bool cyanReady = false;
        bool magentaReady = false;
        for (const auto& player : m_players)
        {
            if (!player.isReady)
            {
                return false;
            }
            cyanReady = cyanReady || player.team == static_cast<uint8_t>(ArenaTeam::Cyan);
            magentaReady = magentaReady || player.team == static_cast<uint8_t>(ArenaTeam::Magenta);
        }
        return cyanReady && magentaReady;
    }

    [[nodiscard]] float GetPhaseSecondsRemaining() const
    {
        return m_match.phase == MatchPhase::Countdown ? m_match.countdownTimer
                                                      : std::max(0.0f, m_match.matchDuration - m_match.matchTimer);
    }

    [[nodiscard]] const MatchState& GetMatchState() const { return m_match; }
    [[nodiscard]] const std::vector<NetPlayer>& GetPlayers() const { return m_players; }
    [[nodiscard]] uint32_t GetTeamAmmo(ArenaTeam team) const
    {
        return team == ArenaTeam::Cyan ? m_cyanAmmo : (team == ArenaTeam::Magenta ? m_magentaAmmo : 0u);
    }
    [[nodiscard]] bool IsControlsLegendVisible() const { return m_controlsLegendVisible; }
    void SetControlsLegendVisible(bool visible) { m_controlsLegendVisible = visible; }
    void ToggleControlsLegend() { m_controlsLegendVisible = !m_controlsLegendVisible; }

    [[nodiscard]] const char* GetPhaseDisplayName() const
    {
        switch (m_match.phase)
        {
        case MatchPhase::Lobby:
            return "Warmup";
        case MatchPhase::Countdown:
            return "Countdown";
        case MatchPhase::InProgress:
            return "Active";
        case MatchPhase::Overtime:
            return "Overtime";
        case MatchPhase::PostMatch:
            return "PostMatch";
        }
        return "Warmup";
    }

    [[nodiscard]] std::string FormatHudSummary() const
    {
        if (const auto* view = GetShowcaseView())
        {
            return std::string(view->name) + " | " + std::string(GetShowcase().sky) + " | F2";
        }
        float maxRespawn = 0.0f;
        for (const auto& player : m_players)
        {
            if (!player.isAlive)
            {
                maxRespawn = std::max(maxRespawn, player.respawnTimer);
            }
        }
        char buf[256];
        std::snprintf(buf, sizeof(buf),
                      "MultiplayerArena | Phase: %s | Cyan %u - %u Magenta (Limit %u) | Timer: %.1fs | Ammo: %u/%u | "
                      "Respawn: %.1fs",
                      GetPhaseDisplayName(), m_match.teamCyanScore, m_match.teamMagentaScore, m_match.scoreLimit,
                      GetPhaseSecondsRemaining(), m_cyanAmmo, m_magentaAmmo, maxRespawn);
        return buf;
    }

  private:
    void PlayCue(const std::string& key, float volume) const
    {
        if (!key.empty() && m_scene && m_scene->IsSessionActive(m_session))
        {
            m_scene->PlaySoundEffect(key, volume, 1.0f);
        }
    }

    float Intro() const
    {
        return m_match.phase == MatchPhase::Countdown || m_match.phase == MatchPhase::Lobby ? m_match.countdownTimer
                                                                                            : 0.0f;
    }

    using ShowcasePropIds = std::array<Spark::TemplateEntityId, 2>;
    static constexpr ShowcasePropIds kNoShowcaseProps{Spark::InvalidTemplateEntity, Spark::InvalidTemplateEntity};

    static constexpr float kShowcaseMoveSeconds = 2.0f;

    static Spark::TemplateTransform SampleShowcaseCamera(const ShowcaseZone& view, float seconds)
    {
        auto shot = view.camera;
        const auto& subject = view.props.back().pose;
        const float t = std::min(1.0f, seconds / kShowcaseMoveSeconds);
        const float weight = 0.08f * t * t * (3.0f - 2.0f * t);
        shot.posX = std::lerp(shot.posX, subject.posX, weight);
        shot.posY = std::lerp(shot.posY, subject.posY, weight);
        shot.posZ = std::lerp(shot.posZ, subject.posZ, weight);
        return shot;
    }

    void RemoveShowcaseProps(const ShowcasePropIds& ids) const
    {
        if (m_scene)
        {
            for (const auto id : ids)
            {
                if (id != Spark::InvalidTemplateEntity)
                {
                    m_scene->DestroyOwnedEntity(m_session, id);
                }
            }
        }
    }

    bool LoadScene()
    {
        for (const char* candidate : {"Startup.sparkscene", "Scenes/Arena.sparkscene"})
        {
            m_session = m_scene->OpenSession("MultiplayerArena");
            if (m_session == Spark::InvalidTemplateSceneSession)
            {
                return false;
            }
            m_bindings.Begin(*m_scene, m_session);
            if (m_scene->LoadSceneFromCandidates(m_session, &candidate, 1) && BindScene())
            {
                return true;
            }
            m_scene->CloseSession(m_session);
            m_session = Spark::InvalidTemplateSceneSession;
        }
        return false;
    }

    bool BindScene()
    {
        m_cameraEntity = m_scene->FindEntity(m_session, "Main Camera");
        m_cyanEntity = m_scene->FindEntity(m_session, "Cyan Player");
        m_magentaEntity = m_scene->FindEntity(m_session, "Magenta Player");
        m_shieldEntity = m_scene->FindEntity(m_session, "Shield Pickup");
        for (std::size_t i = 0; i < kCoverNames.size(); ++i)
        {
            m_coverEntities[i] = m_scene->FindEntity(m_session, kCoverNames[i]);
        }
        return ReadGameplayLayout();
    }

    void ApplySceneEdits()
    {
        // Movement and line of sight already read both actors and the cover directly.
        // Keep the edited spawn points for the next round without touching the match clock.
        ReadGameplayLayout();
    }

    bool ReadGameplayLayout()
    {
        Spark::TemplateTransform camera{};
        return m_scene->HasCamera(m_session, m_cameraEntity) &&
               m_bindings.Read(m_cameraEntity, camera) && IsValidPose(camera) &&
               m_bindings.Read(m_cyanEntity, m_cyanSpawn) &&
               m_scene->HasMeshRenderer(m_session, m_cyanEntity) &&
               m_bindings.Read(m_magentaEntity, m_magentaSpawn) &&
               m_scene->HasMeshRenderer(m_session, m_magentaEntity) &&
               m_scene->HasTransform(m_session, m_shieldEntity) && m_scene->HasMeshRenderer(m_session, m_shieldEntity);
    }

    static constexpr uint32_t CyanPlayerId = 1;
    static constexpr uint32_t MagentaPlayerId = 2;
    static constexpr uint32_t RuntimeScoreLimit = 3;
    static constexpr uint32_t kMaxAmmo = 12;
    static constexpr float RuntimeMatchDuration = 90.0f;
    static constexpr float PlayerMoveSpeed = 6.0f;
    static constexpr float ArenaLimit = 9.0f;
    static constexpr float AttackRangeSquared = 9.0f;

    // The court pieces are drawn as unit XZ footprints. Read their transforms
    // through the scene service so moving or rescaling a panel also moves its cover.
    static constexpr std::array kCoverNames{
        "Cyan Midfield Cover",    "Magenta Midfield Cover", "Southwest Cover",        "Northeast Cover",
        "Northwest Corner Pylon", "Northeast Corner Pylon", "Southwest Corner Pylon", "Southeast Corner Pylon"};
    static constexpr float PlayerRadius = 0.65f;

    struct Cover
    {
        float x, z, halfX, halfZ, cosine, sine;

        // Test both local axes and the segment normal. A parallel strike
        // beside the panel remains clear without a reciprocal direction.
        [[nodiscard]] bool Blocks(const Spark::TemplateTransform& a, const Spark::TemplateTransform& b) const
        {
            const float dx = (b.posX - a.posX) * 0.5f;
            const float dz = (b.posZ - a.posZ) * 0.5f;
            const float mx = a.posX + dx - x;
            const float mz = a.posZ + dz - z;
            const float u = dx * cosine - dz * sine;
            const float v = dx * sine + dz * cosine;
            return std::abs(mx * cosine - mz * sine) <= halfX + std::abs(u) &&
                   std::abs(mx * sine + mz * cosine) <= halfZ + std::abs(v) &&
                   std::abs(mx * dz - mz * dx) <= halfX * std::abs(v) + halfZ * std::abs(u);
        }

        // Closest point on the oriented footprint. Preserve tangential motion
        // along the face and roll around the end of the panel.
        bool Separate(float& worldX, float& worldZ) const
        {
            const float u = (worldX - x) * cosine - (worldZ - z) * sine;
            const float v = (worldX - x) * sine + (worldZ - z) * cosine;
            float dx = u - std::clamp(u, -halfX, halfX);
            float dz = v - std::clamp(v, -halfZ, halfZ);
            const float distanceSq = dx * dx + dz * dz;
            if (distanceSq >= PlayerRadius * PlayerRadius - 1e-6f)
            {
                return false;
            }

            if (distanceSq > 1e-8f)
            {
                const float adjustment = PlayerRadius / std::sqrt(distanceSq) - 1.0f;
                dx *= adjustment;
                dz *= adjustment;
            }
            else if (halfX - std::abs(u) < halfZ - std::abs(v))
            {
                dx = std::copysign(halfX + PlayerRadius, u) - u;
            }
            else
            {
                dz = std::copysign(halfZ + PlayerRadius, v) - v;
            }
            worldX += cosine * dx + sine * dz;
            worldZ += cosine * dz - sine * dx;
            return true;
        }
    };

    void ReadCover()
    {
        m_coverCount = 0;
        for (const auto id : m_coverEntities)
        {
            Spark::TemplateTransform pose{};
            if (id == Spark::InvalidTemplateEntity || !m_scene->GetTransform(m_session, id, pose) ||
                !m_scene->HasMeshRenderer(m_session, id) || !IsValidPose(pose))
            {
                continue;
            }

            const float yaw = pose.rotY * (std::numbers::pi_v<float> / 180.0f);
            m_cover[m_coverCount++] = {pose.posX,          pose.posZ,     pose.scaleX * 0.5f,
                                       pose.scaleZ * 0.5f, std::cos(yaw), std::sin(yaw)};
        }
    }

    void MoveOnCourt(Spark::TemplateTransform& pose, float dx, float dz) const
    {
        // Even at the 250 ms input cap, each step is smaller than half a player radius.
        const int steps = std::max(1, static_cast<int>(std::ceil(std::hypot(dx, dz) / 0.25f)));
        for (int step = 0; step < steps; ++step)
        {
            float x = pose.posX + dx / static_cast<float>(steps);
            float z = pose.posZ + dz / static_cast<float>(steps);
            // A pylon can push into the perimeter. Settle both constraints,
            // keeping the last valid position if this step cannot fit.
            for (int pass = 0; pass < 6; ++pass)
            {
                x = std::clamp(x, -ArenaLimit, ArenaLimit);
                z = std::clamp(z, -ArenaLimit, ArenaLimit);
                bool corrected = false;
                for (std::size_t i = 0; i < m_coverCount; ++i)
                {
                    corrected = m_cover[i].Separate(x, z) || corrected;
                }
                if (!corrected)
                {
                    pose.posX = x;
                    pose.posZ = z;
                    break;
                }
            }
        }
    }

    std::vector<NetPlayer>::iterator FindPlayer(uint32_t playerId)
    {
        return std::find_if(m_players.begin(), m_players.end(),
                            [playerId](const NetPlayer& player) { return player.playerId == playerId; });
    }

    std::vector<NetPlayer>::const_iterator FindPlayer(uint32_t playerId) const
    {
        return std::find_if(m_players.cbegin(), m_players.cend(),
                            [playerId](const NetPlayer& player) { return player.playerId == playerId; });
    }

    void ResetRuntimeHandles()
    {
        m_coverEntities.fill(Spark::InvalidTemplateEntity);
        m_coverCount = 0;
        m_cameraEntity = Spark::InvalidTemplateEntity;
        m_cyanEntity = Spark::InvalidTemplateEntity;
        m_magentaEntity = Spark::InvalidTemplateEntity;
        m_shieldEntity = Spark::InvalidTemplateEntity;
        m_cyanHudEntity = Spark::InvalidTemplateEntity;
        m_magentaHudEntity = Spark::InvalidTemplateEntity;
        m_phaseHudEntity = Spark::InvalidTemplateEntity;
    }

    void ResetInputEdges()
    {
        m_cyanAttackHeld = false;
        m_magentaAttackHeld = false;
        m_resetHeld = false;
    }

    void ConfigurePlayableMatch()
    {
        m_match.matchDuration = RuntimeMatchDuration;
        m_match.scoreLimit = RuntimeScoreLimit;
        AddPlayer(CyanPlayerId, "Cyan", static_cast<uint8_t>(ArenaTeam::Cyan));
        AddPlayer(MagentaPlayerId, "Magenta", static_cast<uint8_t>(ArenaTeam::Magenta));
        SetReady(CyanPlayerId, true);
        SetReady(MagentaPlayerId, true);
        ResetPlayerTransform(static_cast<uint8_t>(ArenaTeam::Cyan));
        ResetPlayerTransform(static_cast<uint8_t>(ArenaTeam::Magenta));
    }

    void RestartPlayableMatch()
    {
        RestartMatch();
        SetReady(CyanPlayerId, true);
        SetReady(MagentaPlayerId, true);
    }

    void UpdateLobby()
    {
        if (IsLobbyReady())
        {
            m_match.phase = MatchPhase::Countdown;
            m_match.countdownTimer = 5.0f;
        }
    }

    void UpdateMatch(float deltaTime)
    {
        m_match.matchTimer = std::min(m_match.matchDuration, m_match.matchTimer + deltaTime);

        for (auto& player : m_players)
        {
            if (!player.isAlive)
            {
                player.respawnTimer = std::max(0.0f, player.respawnTimer - deltaTime);
                if (player.respawnTimer == 0.0f)
                {
                    player.isAlive = true;
                    player.health = 100.0f;
                    if (player.team == static_cast<uint8_t>(ArenaTeam::Cyan))
                    {
                        m_cyanAmmo = kMaxAmmo;
                    }
                    else if (player.team == static_cast<uint8_t>(ArenaTeam::Magenta))
                    {
                        m_magentaAmmo = kMaxAmmo;
                    }
                    ResetPlayerTransform(player.team);
                }
            }
        }

        if (m_match.teamCyanScore >= m_match.scoreLimit || m_match.teamMagentaScore >= m_match.scoreLimit)
        {
            m_match.phase = MatchPhase::PostMatch;
            return;
        }

        if (m_match.phase == MatchPhase::InProgress && m_match.matchTimer >= m_match.matchDuration)
        {
            m_match.phase =
                m_match.teamCyanScore == m_match.teamMagentaScore ? MatchPhase::Overtime : MatchPhase::PostMatch;
        }
    }

    [[nodiscard]] Spark::TemplateEntityId EntityForTeam(uint8_t team) const
    {
        return team == static_cast<uint8_t>(ArenaTeam::Cyan) ? m_cyanEntity : m_magentaEntity;
    }

    void ResetPlayerTransform(uint8_t team)
    {
        if (!m_scene || !IsPlayableArenaTeam(team))
        {
            return;
        }
        const auto entity = EntityForTeam(team);
        const auto& spawn = team == static_cast<uint8_t>(ArenaTeam::Cyan) ? m_cyanSpawn : m_magentaSpawn;
        Spark::TemplateTransform transform{};
        if (m_scene->GetTransform(m_session, entity, transform))
        {
            transform.posX = spawn.posX;
            transform.posY = spawn.posY;
            transform.posZ = spawn.posZ;
            transform.rotY = spawn.rotY;
            m_bindings.Write(entity, transform);
        }
    }

    void MovePlayer(uint32_t playerId, float x, float z, float deltaTime)
    {
        const auto player = FindPlayer(playerId);
        if (player == m_players.end() || !player->isAlive ||
            (m_match.phase != MatchPhase::InProgress && m_match.phase != MatchPhase::Overtime))
        {
            return;
        }
        const float length = std::sqrt(x * x + z * z);
        if (length > 1.0f)
        {
            x /= length;
            z /= length;
        }
        const auto entity = EntityForTeam(player->team);
        Spark::TemplateTransform transform{};
        if (m_scene->GetTransform(m_session, entity, transform))
        {
            const auto before = transform;
            MoveOnCourt(transform, x * PlayerMoveSpeed * deltaTime, z * PlayerMoveSpeed * deltaTime);
            // Face the actual slide along a panel.
            const float dx = transform.posX - before.posX;
            const float dz = transform.posZ - before.posZ;
            if (dx * dx + dz * dz > 1.0e-8f)
            {
                transform.rotY = std::atan2(dx, dz) * (180.0f / std::numbers::pi_v<float>);
            }
            m_bindings.Write(entity, transform);
        }
    }

    [[nodiscard]] bool PlayersAreInAttackRange() const
    {
        Spark::TemplateTransform cyan{};
        Spark::TemplateTransform magenta{};
        if (!m_scene->GetTransform(m_session, m_cyanEntity, cyan) ||
            !m_scene->GetTransform(m_session, m_magentaEntity, magenta))
        {
            return false;
        }
        const float x = cyan.posX - magenta.posX;
        const float z = cyan.posZ - magenta.posZ;
        if (!(x * x + z * z <= AttackRangeSquared))
        {
            return false;
        }
        for (std::size_t i = 0; i < m_coverCount; ++i)
        {
            if (m_cover[i].Blocks(cyan, magenta))
            {
                return false;
            }
        }
        return true;
    }

    void UpdateRuntimeInput(float deltaTime)
    {
        if (!m_scene || !m_context->GetInput() || !m_scene->IsSessionActive(m_session))
        {
            return;
        }

        const bool resetDown = m_scene->IsKeyDown('R');
        if (resetDown && !m_resetHeld)
        {
            RestartPlayableMatch();
            ResetInputEdges();
            m_resetHeld = true;
            return;
        }
        m_resetHeld = resetDown;

        const bool legendDown = m_scene->IsKeyDown(Spark::TemplateKey::F1);
        if (legendDown && !m_controlsLegendHeld)
        {
            ToggleControlsLegend();
        }
        m_controlsLegendHeld = legendDown;

        ReadCover();
        float cyanX = 0.0f;
        float cyanZ = 0.0f;
        if (m_scene->IsKeyDown('W'))
        {
            cyanZ += 1.0f;
        }
        if (m_scene->IsKeyDown('S'))
        {
            cyanZ -= 1.0f;
        }
        if (m_scene->IsKeyDown('D'))
        {
            cyanX += 1.0f;
        }
        if (m_scene->IsKeyDown('A'))
        {
            cyanX -= 1.0f;
        }
        MovePlayer(CyanPlayerId, cyanX, cyanZ, deltaTime);

        float magentaX = 0.0f;
        float magentaZ = 0.0f;
        if (m_scene->IsKeyDown('I'))
        {
            magentaZ += 1.0f;
        }
        if (m_scene->IsKeyDown('K'))
        {
            magentaZ -= 1.0f;
        }
        if (m_scene->IsKeyDown('L'))
        {
            magentaX += 1.0f;
        }
        if (m_scene->IsKeyDown('J'))
        {
            magentaX -= 1.0f;
        }
        MovePlayer(MagentaPlayerId, magentaX, magentaZ, deltaTime);

        const bool cyanAttackDown = m_scene->IsKeyDown('F');
        if (cyanAttackDown && !m_cyanAttackHeld && PlayersAreInAttackRange())
        {
            RecordElimination(CyanPlayerId, MagentaPlayerId);
        }
        m_cyanAttackHeld = cyanAttackDown;

        const bool magentaAttackDown = m_scene->IsKeyDown('O');
        if (magentaAttackDown && !m_magentaAttackHeld && PlayersAreInAttackRange())
        {
            RecordElimination(MagentaPlayerId, CyanPlayerId);
        }
        m_magentaAttackHeld = magentaAttackDown;
    }

    void SyncRuntimeState()
    {
        if (!m_scene || !m_scene->IsSessionActive(m_session))
        {
            return;
        }
        const auto cyan = FindPlayer(CyanPlayerId);
        const auto magenta = FindPlayer(MagentaPlayerId);
        m_scene->SetEntityVisible(m_session, m_cyanEntity, cyan != m_players.end() && cyan->isAlive);
        m_scene->SetEntityEmissive(m_session, m_cyanEntity, 0.12f);
        m_scene->SetEntityVisible(m_session, m_magentaEntity, magenta != m_players.end() && magenta->isAlive);
        m_scene->SetEntityEmissive(m_session, m_magentaEntity, 0.12f);
        const bool active = m_match.phase == MatchPhase::InProgress || m_match.phase == MatchPhase::Overtime;
        m_scene->SetEntityVisible(m_session, m_shieldEntity, active);

        if (!m_context->GetGraphics() || m_context->IsHeadless())
        {
            return;
        }
        m_motion.DrawCourt(Intro(), active, m_match.phase == MatchPhase::Overtime, m_cyanSpawn, m_magentaSpawn);
        Spark::TemplateSpriteUvRect phase{};
        switch (m_match.phase)
        {
        case MatchPhase::Lobby:
            phase = Spark::MakeTemplateSheetCell(2, 1);
            break;
        case MatchPhase::Countdown:
            phase = Spark::MakeTemplateSheetCell(0, 2);
            break;
        case MatchPhase::InProgress:
            phase = Spark::MakeTemplateSheetCell(1, 2);
            break;
        case MatchPhase::Overtime:
        case MatchPhase::PostMatch:
            phase = Spark::MakeTemplateSheetCell(2, 2);
            break;
        }
        m_scene->SetSpriteUvRect(m_session, m_phaseHudEntity, phase);
    }

    // World-space sprites must follow the lens actually used for this draw.
    void PlaceMatchHud(bool touring) const
    {
        bool visible = !touring;
#if defined(SPARK_HAS_IMGUI) && __has_include(<imgui.h>)
        // The overlay already carries the phase and team results at the top of the screen.
        visible = visible && ImGui::GetCurrentContext() == nullptr;
#endif
        for (const auto id : {m_cyanHudEntity, m_phaseHudEntity, m_magentaHudEntity})
        {
            m_scene->SetEntityVisible(m_session, id, visible);
        }
        if (!visible)
        {
            return;
        }
        const float span = std::min(0.17f, m_aspect * 0.158f);
        const float size = std::min(0.034f, span * 0.42f);
        const float side = span - 0.5f * size;
        m_scene->PlaceHudSprite(m_session, m_cameraEntity, m_cyanHudEntity, -side, 0.133f, 0.32f, size, size);
        m_scene->PlaceHudSprite(m_session, m_cameraEntity, m_phaseHudEntity, 0.0f, 0.133f, 0.32f, size, size);
        m_scene->PlaceHudSprite(m_session, m_cameraEntity, m_magentaHudEntity, side, 0.133f, 0.32f, size, size);
    }

#if defined(SPARK_HAS_IMGUI) && __has_include(<imgui.h>)
    void RenderOverlay() const
    {
        using Spark::Ui::Sdk::HudFont;
        using Spark::Ui::Sdk::HudFontBold;

        const ImGuiViewport* vp = ImGui::GetMainViewport();
        if (!vp || vp->Size.x <= 0.0f || vp->Size.y <= 0.0f)
        {
            return;
        }
        ImDrawList* dl = ImGui::GetBackgroundDrawList();
        if (!dl)
        {
            return;
        }

        const Spark::Templates::Hud::OverlayPalette p = Spark::Templates::Hud::CurrentPalette();
        const float margin = p.Px(18.0f);
        const float centerX = vp->Pos.x + vp->Size.x * 0.5f;

        // Top-center Team Cyan vs Team Magenta Scoreboard & Match Phase
        const float available = std::max(1.0f, vp->Size.x - 2.0f * margin);
        const float boardW = std::min(p.Px(390.0f), available);
        const float boardScale = boardW / p.Px(390.0f);
        const float boardH = p.Px(68.0f);
        const ImVec2 boardMin(centerX - boardW * 0.5f, vp->Pos.y + margin);
        const ImVec2 boardMax(boardMin.x + boardW, boardMin.y + boardH);
        const ImU32 phaseCol = m_match.phase == MatchPhase::PostMatch
                                   ? p.success
                                   : (m_match.phase == MatchPhase::Overtime ? p.warn : p.accent);
        Spark::Templates::Hud::DrawCard(dl, p, boardMin, boardMax, phaseCol);

        char phaseBuf[96];
        std::snprintf(phaseBuf, sizeof(phaseBuf), "PHASE: %s   |   TIMER: %.1fs   |   LIMIT: %u", GetPhaseDisplayName(),
                      GetPhaseSecondsRemaining(), m_match.scoreLimit);
        dl->AddText(HudFontBold(), p.Px(12.0f) * boardScale, ImVec2(boardMin.x + p.Px(14.0f), boardMin.y + p.Px(10.0f)),
                    phaseCol, phaseBuf);

        char scoreBuf[96];
        std::snprintf(scoreBuf, sizeof(scoreBuf), "TEAM CYAN  %u   vs   %u  TEAM MAGENTA", m_match.teamCyanScore,
                      m_match.teamMagentaScore);
        dl->AddText(HudFontBold(), p.Px(16.0f) * boardScale, ImVec2(boardMin.x + p.Px(14.0f), boardMin.y + p.Px(34.0f)),
                    p.text, scoreBuf);

        // Top-right Ammo & Respawn telemetry card
        const float statW = p.Px(265.0f);
        const float statH = p.Px(46.0f) + p.Px(22.0f) * static_cast<float>(std::max<std::size_t>(m_players.size(), 1u));
        const bool stacked = available < boardW + 2.0f * (statW + margin);
        const ImVec2 statMin(stacked ? centerX - 0.5f * statW : vp->Pos.x + vp->Size.x - margin - statW,
                             stacked ? boardMax.y + p.Px(6.0f) : vp->Pos.y + margin);
        const ImVec2 statMax(statMin.x + statW, statMin.y + statH);
        Spark::Templates::Hud::DrawCard(dl, p, statMin, statMax, p.info);
        dl->AddText(HudFontBold(), p.Px(12.0f), ImVec2(statMin.x + p.Px(12.0f), statMin.y + p.Px(10.0f)), p.info,
                    "COMBATANTS  (K/D | AMMO | STATUS)");

        float rowY = statMin.y + p.Px(34.0f);
        for (const auto& player : m_players)
        {
            const uint32_t ammo = player.team == static_cast<uint8_t>(ArenaTeam::Cyan) ? m_cyanAmmo : m_magentaAmmo;
            char rowBuf[128];
            if (player.isAlive)
            {
                std::snprintf(rowBuf, sizeof(rowBuf), "%s  %u/%u  Ammo:%u  ALIVE", player.name.c_str(), player.kills,
                              player.deaths, ammo);
            }
            else
            {
                std::snprintf(rowBuf, sizeof(rowBuf), "%s  %u/%u  RESPAWN %.1fs", player.name.c_str(), player.kills,
                              player.deaths, player.respawnTimer);
            }
            dl->AddText(HudFont(), p.Px(12.0f), ImVec2(statMin.x + p.Px(12.0f), rowY), player.isAlive ? p.text : p.warn,
                        rowBuf);
            rowY += p.Px(22.0f);
        }

        Spark::Templates::Hud::DrawControlsLegend(dl, p, vp, "ARENA CONTROLS [F1]",
                                                  {{"WASD + F", "Cyan Move / Strike"},
                                                   {"IJKL + O", "Magenta Move / Strike"},
                                                   {"R", "Restart Match"},
                                                   {"F2", "Cycle Showcase"},
                                                   {"F1", "Toggle Controls"}},
                                                  m_controlsLegendVisible);
    }
#endif

    Spark::IEngineContext* m_context = nullptr;
    std::size_t m_showcaseView = 0;
    float m_viewSeconds = 0.0f;
    ShowcasePropIds m_showcaseProps = kNoShowcaseProps;
    IonCourtMotion m_motion;
    float m_aspect = 4.0f / 3.0f;
    std::string m_tourCue, m_shieldCue, m_blastCue;
    Spark::TemplateEntityId m_badge = Spark::InvalidTemplateEntity;
    Spark::ITemplateSceneService* m_scene = nullptr;
    Spark::TemplateSceneBindings m_bindings;
    Spark::TemplateSceneSessionId m_session = Spark::InvalidTemplateSceneSession;
    MatchState m_match;
    std::vector<NetPlayer> m_players;
    std::array<Spark::TemplateEntityId, kCoverNames.size()> m_coverEntities{};
    std::array<Cover, kCoverNames.size()> m_cover{};
    std::size_t m_coverCount = 0;
    Spark::TemplateTransform m_cyanSpawn{};
    Spark::TemplateTransform m_magentaSpawn{};
    Spark::TemplateEntityId m_cameraEntity = Spark::InvalidTemplateEntity;
    Spark::TemplateEntityId m_cyanEntity = Spark::InvalidTemplateEntity;
    Spark::TemplateEntityId m_magentaEntity = Spark::InvalidTemplateEntity;
    Spark::TemplateEntityId m_shieldEntity = Spark::InvalidTemplateEntity;
    Spark::TemplateEntityId m_cyanHudEntity = Spark::InvalidTemplateEntity;
    Spark::TemplateEntityId m_magentaHudEntity = Spark::InvalidTemplateEntity;
    Spark::TemplateEntityId m_phaseHudEntity = Spark::InvalidTemplateEntity;
    uint32_t m_cyanAmmo = kMaxAmmo;
    uint32_t m_magentaAmmo = kMaxAmmo;
    bool m_cyanAttackHeld = false;
    bool m_magentaAttackHeld = false;
    bool m_resetHeld = false;
    bool m_controlsLegendHeld = false;
    bool m_controlsLegendVisible = true;
};
