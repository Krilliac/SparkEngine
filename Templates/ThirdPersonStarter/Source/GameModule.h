#pragma once

#include "MistralTerrace.h"
#include "MistralWind.h"
#include <Spark/NativeGraphics.h>
#include <Spark/SparkSDK.h>
#include <Spark/TemplateSceneBindings.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <filesystem>
#include <numbers>
#include <optional>
#include <string>
#include <string_view>

struct ThirdPersonStarterState
{
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float verticalVelocity = 0.0f;
    float orbitYawDegrees = 0.0f;
    float orbitPitchDegrees = 25.0f;
    float orbitDistance = 8.0f;
    float elapsedSeconds = 0.0f;
    bool grounded = true;
    bool sprinting = false;
    bool pickupCollected = false;
    bool goalReached = false;
};

class ThirdPersonStarterModule final : public Spark::IModule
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
        static constexpr Showcase stage{"Assets/Materials/weathered_ashlar_stone.json",
                                        "Assets/Textures/Badges/third_person_starter_badge.png",
                                        "Assets/Audio/Showcase/third_person_starter.wav",
                                        "Summit sunset",
                                        Spark::WeatherPreset::Cloudy,
                                        17.5f,
                                        {1.0f, 0.906f, 0.741f},
                                        1.45f,
                                        {{{"Waystation",
                                           {-3.9921f, 2.7791f, -5.2857f, 18.0f, -33.0f, 0.0f, 1.0f, 1.0f, 1.0f},
                                           {{{"Waystation Plinth",
                                              "Assets/Models/Mistral/plinth.obj",
                                              {-7.1f, 0.0f, -0.5f, 0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f},
                                              {1.0f, 1.0f, 1.0f, 1.0f}},
                                             {"Waystation Crystal",
                                              "Assets/Models/Mistral/amber.obj",
                                              {-7.1f, 0.0f, -0.5f, 0.0f, 0.0f, 0.0f, 1.4f, 1.4f, 1.4f},
                                              {1.0f, 1.0f, 1.0f, 1.0f}}}}},
                                          {"Trail Shelter",
                                           {4.2421f, 2.4041f, -2.7857f, 18.0f, 33.0f, 0.0f, 1.0f, 1.0f, 1.0f},
                                           {{{"Trail Shelter Arch",
                                              "Assets/Models/Mistral/shelter.obj",
                                              {8.0f, 0.0f, 2.5f, 0.0f, -18.0f, 0.0f, 1.0f, 1.0f, 1.0f},
                                              {1.0f, 1.0f, 1.0f, 1.0f}},
                                             {"Trail Shelter Guide",
                                              "Assets/Models/Mistral/keeper.obj",
                                              {6.517f, 0.0f, 1.056f, 0.0f, 210.0f, 0.0f, 1.8f, 1.8f, 1.8f},
                                              {1.0f, 1.0f, 1.0f, 1.0f}}}}},
                                          {"Ridge Shrine",
                                           {6.261f, 2.52f, -12.7f, 20.0f, 28.0f, 0.0f, 1.0f, 1.0f, 1.0f},
                                           {{{"Ridge Shrine Plinth",
                                              "Assets/Models/Mistral/plinth.obj",
                                              {8.65f, 0.0f, -8.2f, 0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f},
                                              {1.0f, 1.0f, 1.0f, 1.0f}},
                                             {"Ridge Shrine Crystal",
                                              "Assets/Models/Mistral/instrument.obj",
                                              {8.65f, 0.736f, -8.2f, 0.0f, 18.0f, 0.0f, 1.0f, 1.0f, 1.0f},
                                              {1.0f, 1.0f, 1.0f, 1.0f}}}}}}}};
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
        if (entering && m_scene && m_cueLoaded)
        {
            m_scene->PlaySoundEffect(stage.cue, 0.45f, 1.0f);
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
        info.name = "ThirdPersonStarter";
        info.version = "0.2.0";
        info.sdkVersion = SPARK_SDK_VERSION;
        info.loadOrder = 1000;
        return info;
    }

    bool OnLoad(Spark::IEngineContext* context) override
    {
        OnUnload();
        m_context = context;
        ResetSceneDefaults();
        m_jumpHeld = false;
        m_interactHeld = false;
        m_restartHeld = false;
        m_cameraResetHeld = false;
        m_controlsLegendHeld = false;
        m_controlsLegendVisible = true;
        m_sprintInput = false;

        if (context)
        {
            m_scene = context->GetTemplateSceneService();
            if (!m_scene || !LoadScene())
            {
                OnUnload();
                return false;
            }
        }

        ResetAdventure();
        if (context && context->GetGraphics() != nullptr)
        {
            if (!context->IsHeadless())
            {
                const Spark::NativeGraphics window(*context->GetGraphics());
                if (window.GetWindowWidth() && window.GetWindowHeight())
                {
                    m_aspect =
                        static_cast<float>(window.GetWindowWidth()) / static_cast<float>(window.GetWindowHeight());
                }
                m_wind.Bind(*m_scene, m_session, m_playerEntity, m_playerSpawnPosition, m_pickupPosition,
                            m_goalPosition);
                m_wind.ResetStride();
            }
            m_hudEntity = m_scene->CreateHudSprite(m_session, "ThirdPerson Objective HUD",
                                                   "Assets/third_person_runtime_sheet.png",
                                                   Spark::MakeTemplateSheetCell(1, 0), {1.0f, 1.0f, 1.0f, 1.0f});
        }
        SyncRuntimeState();
        if (m_scene)
        {
            const auto& stage = GetShowcase();
            const auto utf8 = m_scene->GetProjectRootUtf8(m_session);
            const std::filesystem::path root(std::u8string(utf8.begin(), utf8.end()));
            std::error_code ec;
            if (context->GetGraphics() && !root.empty() && std::filesystem::is_regular_file(root / stage.badge, ec))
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
                const auto load = [&](std::string_view key, std::string_view asset)
                {
                    const auto path = root / asset;
                    if (!std::filesystem::is_regular_file(path, ec))
                    {
                        return false;
                    }
                    const auto file = path.generic_u8string();
                    return m_scene->LoadSoundCue(key, {reinterpret_cast<const char*>(file.data()), file.size()});
                };
                m_cueLoaded = context->GetGraphics() && load(stage.cue, stage.cue);
                if (!context->IsHeadless())
                {
                    // The mixer is shared. Keep the route sounds local to this adventure.
                    const auto prefix = "ThirdPersonStarter/" + std::to_string(m_session) + "/";
                    if (load(prefix + "leap", "Assets/Audio/Showcase/leap.wav"))
                    {
                        m_leapCue = prefix + "leap";
                    }
                    if (load(prefix + "beacon", "Assets/Audio/Showcase/beacon.wav"))
                    {
                        m_beaconCue = prefix + "beacon";
                    }
                }
            }
        }
        return true;
    }

    void OnUnload() override
    {
        if (m_scene && m_cueLoaded)
        {
            m_scene->UnloadSoundCue(GetShowcase().cue);
        }
        m_cueLoaded = false;
        for (auto* key : {&m_leapCue, &m_beaconCue})
        {
            if (m_scene && !key->empty())
            {
                m_scene->UnloadSoundCue(*key);
            }
            key->clear();
        }
        m_showcaseProps = kNoShowcaseProps;
        m_showcaseView = 0;
        m_viewSeconds = 0.0f;
        m_badge = Spark::InvalidTemplateEntity;
        m_wind = {};
        CloseScene();
        m_bindings = {};
        m_scene = nullptr;
        m_sprintInput = false;
        m_controlsLegendHeld = false;
        m_context = nullptr;
        ResetSceneDefaults();
        ResetAdventure();
        m_jumpHeld = false;
        m_interactHeld = false;
        m_restartHeld = false;
        m_cameraResetHeld = false;
        m_controlsLegendVisible = true;
    }

    bool SupportsHotReload() const override { return false; }

    void OnUpdate(float deltaTime) override
    {
        if (!std::isfinite(deltaTime) || deltaTime <= 0.0f)
        {
            return;
        }

        // Bound simulation work after stalls; invalid frame times above advance nothing.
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

        UpdateRuntimeInput(deltaTime);
        m_state.elapsedSeconds += deltaTime;
        if (!m_state.grounded)
        {
            m_state.verticalVelocity -= 18.0f * deltaTime;
            m_state.y += m_state.verticalVelocity * deltaTime;
            if (m_state.y <= m_groundY)
            {
                m_state.y = m_groundY;
                m_state.verticalVelocity = 0.0f;
                m_state.grounded = true;
            }
        }
        SyncRuntimeState(deltaTime);
    }

    void OnRender() override
    {
        if (m_scene && m_scene->IsSessionActive(m_session))
        {
            // Borrow the existing lens for the draw only. Never replace the gameplay camera.
            Spark::TemplateTransform saved{};
            const auto shot = GetShowcaseCamera();
            const bool touring = shot && m_scene->GetTransform(m_session, m_cameraEntity, saved) &&
                                 IsValidPose(saved) && m_scene->SetTransform(m_session, m_cameraEntity, *shot);
            if (m_badge != Spark::InvalidTemplateEntity)
            {
                m_scene->SetEntityVisible(m_session, m_badge, touring);
                if (touring)
                {
                    m_scene->PlaceHudSprite(m_session, m_cameraEntity, m_badge, 0.13f, 0.08f, 0.32f, 0.055f, 0.055f);
                }
            }
            // Borrow the lens for this draw, even if the player is standing on the set.
            if (touring)
            {
                m_wind.SetVisible(false);
                if (m_hudEntity != Spark::InvalidTemplateEntity)
                {
                    m_scene->SetEntityVisible(m_session, m_hudEntity, false);
                }
                m_scene->SetEntityVisible(m_session, m_playerEntity, false);
                m_scene->SetEntityVisible(m_session, m_pickupEntity, false);
            }
            m_scene->RenderSession(m_session, m_cameraEntity);
            if (touring)
            {
                m_wind.SetVisible(true);
                if (m_hudEntity != Spark::InvalidTemplateEntity)
                {
                    m_scene->SetEntityVisible(m_session, m_hudEntity, true);
                }
                m_scene->SetEntityVisible(m_session, m_playerEntity, !m_wind.Active());
                m_scene->SetEntityVisible(m_session, m_pickupEntity, !m_state.pickupCollected);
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
            PlaceObjectiveIcon();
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

    void Move(float xAxis, float zAxis, float deltaTime)
    {
        if (!std::isfinite(xAxis) || !std::isfinite(zAxis) || !std::isfinite(deltaTime) || deltaTime <= 0.0f ||
            m_state.goalReached)
        {
            return;
        }

        xAxis = std::clamp(xAxis, -1.0f, 1.0f);
        zAxis = std::clamp(zAxis, -1.0f, 1.0f);
        NormalizeAxes(xAxis, zAxis);
        const float yaw = m_state.orbitYawDegrees / kRadiansToDegrees;
        const float worldX = std::cos(yaw) * xAxis + std::sin(yaw) * zAxis;
        const float worldZ = std::cos(yaw) * zAxis - std::sin(yaw) * xAxis;
        const float previousX = m_state.x;
        const float previousZ = m_state.z;
        const float moveSpeed = m_sprintInput ? 8.0f : 5.0f;
        m_state.sprinting = m_sprintInput && (std::abs(worldX) > 0.0001f || std::abs(worldZ) > 0.0001f);
        const Mistral::Point desired{std::clamp(previousX + worldX * moveSpeed * deltaTime, -20.0f, 20.0f),
                                     std::clamp(previousZ + worldZ * moveSpeed * deltaTime, -20.0f, 20.0f)};
        const auto next = m_terrace.Walk({previousX, previousZ}, desired, m_state.pickupCollected);
        m_state.x = std::clamp(next.x, -20.0f, 20.0f);
        m_state.z = std::clamp(next.z, -20.0f, 20.0f);
        const float movedX = m_state.x - previousX;
        const float movedZ = m_state.z - previousZ;
        if (std::abs(movedX) > 0.0001f || std::abs(movedZ) > 0.0001f)
        {
            m_playerYawDegrees = std::atan2(movedX, movedZ) * kRadiansToDegrees;
        }
    }

    bool Jump()
    {
        if (!m_state.grounded || m_state.goalReached)
        {
            return false;
        }
        m_state.grounded = false;
        m_state.verticalVelocity = 7.0f;
        PlayCue(m_leapCue, .48f, m_state.sprinting ? 1.12f : 1.f);
        return true;
    }

    void Orbit(float yawDeltaDegrees, float pitchDeltaDegrees, float zoomDelta)
    {
        if (!std::isfinite(yawDeltaDegrees) || !std::isfinite(pitchDeltaDegrees) || !std::isfinite(zoomDelta))
        {
            return;
        }
        const float turn = std::remainder(yawDeltaDegrees, 360.0f);
        m_state.orbitYawDegrees = std::remainder(m_state.orbitYawDegrees + turn, 360.0f);
        m_state.orbitPitchDegrees = std::clamp(m_state.orbitPitchDegrees + pitchDeltaDegrees, -10.0f, 75.0f);
        m_state.orbitDistance = std::clamp(m_state.orbitDistance + zoomDelta, 3.0f, 14.0f);
    }

    void SetSprintInput(bool sprinting) { m_sprintInput = sprinting; }

    void ResetCamera()
    {
        m_boom = 1.0f;
        m_state.orbitYawDegrees = m_orbitSpawnYawDegrees;
        m_state.orbitPitchDegrees = m_orbitSpawnPitchDegrees;
        m_state.orbitDistance = m_orbitSpawnDistance;
    }

    [[nodiscard]] float GetObjectiveDistance() const
    {
        if (m_state.goalReached)
        {
            return 0.0f;
        }
        const auto& target = m_state.pickupCollected ? m_goalPosition : m_pickupPosition;
        return std::sqrt(DistanceSquared(target.x, target.z));
    }

    [[nodiscard]] bool IsObjectiveInReach() const
    {
        return !m_state.goalReached && GetObjectiveDistance() <= (m_state.pickupCollected ? 2.0f : 1.5f);
    }

    bool TryCollectPickup()
    {
        if (m_state.pickupCollected || !IsObjectiveInReach())
        {
            return false;
        }
        m_state.pickupCollected = true;
        PlayCue(m_beaconCue, .48f, .91f);
        return true;
    }

    bool TryReachGoal()
    {
        if (!m_state.pickupCollected || !IsObjectiveInReach())
        {
            return false;
        }
        m_state.goalReached = true;
        PlayCue(m_beaconCue, .68f, 1.21f);
        m_state.sprinting = false;
        m_sprintInput = false;
        return true;
    }

    void ResetAdventure()
    {
        m_state = {};
        m_state.x = m_playerSpawnPosition.x;
        m_state.y = m_playerSpawnPosition.y;
        m_state.z = m_playerSpawnPosition.z;
        m_state.orbitYawDegrees = m_orbitSpawnYawDegrees;
        m_state.orbitPitchDegrees = m_orbitSpawnPitchDegrees;
        m_state.orbitDistance = m_orbitSpawnDistance;
        m_sprintInput = false;
        m_groundY = m_playerSpawnPosition.y;
        m_playerYawDegrees = m_playerSpawnRotation.y;
        m_wind.ResetStride();
        SyncRuntimeState();
    }

    [[nodiscard]] const ThirdPersonStarterState& GetState() const { return m_state; }
    [[nodiscard]] bool IsControlsLegendVisible() const { return m_controlsLegendVisible; }
    void SetControlsLegendVisible(bool visible) { m_controlsLegendVisible = visible; }
    void ToggleControlsLegend() { m_controlsLegendVisible = !m_controlsLegendVisible; }

    [[nodiscard]] std::string FormatHudSummary() const
    {
        if (const auto* view = GetShowcaseView())
        {
            return std::string(view->name) + " | " + std::string(GetShowcase().sky) + " | F2";
        }
        const char* goalState = m_state.goalReached ? "Reached" : (m_state.pickupCollected ? "Unlocked" : "Locked");
        const char* distMode =
            m_state.orbitDistance < 5.5f ? "Close" : (m_state.orbitDistance > 10.5f ? "Wide" : "Standard");
        char buf[256];
        std::snprintf(buf, sizeof(buf),
                      "ThirdPersonStarter | Pickups: %u/1 | Goal Beacon: %s | Orbit: %s (%.1fm Yaw:%.0f Pitch:%.0f) | "
                      "Move: %s / %s",
                      m_state.pickupCollected ? 1u : 0u, goalState, distMode, m_state.orbitDistance,
                      m_state.orbitYawDegrees, m_state.orbitPitchDegrees, m_state.sprinting ? "Sprinting" : "Walking",
                      m_state.grounded ? "Grounded" : "Airborne");
        return buf;
    }

  private:
    void PlayCue(std::string_view key, float volume, float pitch) const
    {
        if (m_scene && !key.empty() && m_scene->IsSessionActive(m_session))
        {
            m_scene->PlaySoundEffect(key, volume, pitch);
        }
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

    static constexpr float kRadiansToDegrees = 57.29577951308232f;

    static void NormalizeAxes(float& xAxis, float& zAxis)
    {
        const float magnitude = std::sqrt(xAxis * xAxis + zAxis * zAxis);
        if (magnitude > 1.0f)
        {
            xAxis /= magnitude;
            zAxis /= magnitude;
        }
    }

    void UpdateRuntimeInput(float deltaTime)
    {
        if (!m_context || !m_context->GetInput())
        {
            return;
        }

        float xAxis = 0.0f;
        float zAxis = 0.0f;
        if (m_scene->IsKeyDown('D'))
        {
            xAxis += 1.0f;
        }
        if (m_scene->IsKeyDown('A'))
        {
            xAxis -= 1.0f;
        }
        if (m_scene->IsKeyDown('W'))
        {
            zAxis += 1.0f;
        }
        if (m_scene->IsKeyDown('S'))
        {
            zAxis -= 1.0f;
        }
        SetSprintInput(m_scene->IsKeyDown(Spark::TemplateKey::Shift));
        Move(xAxis, zAxis, deltaTime);

        if (m_scene->IsMouseButtonDown(1))
        {
            int dx = 0;
            int dy = 0;
            m_scene->GetMouseDelta(dx, dy);
            Orbit(static_cast<float>(dx) * 0.12f, static_cast<float>(dy) * 0.12f, 0.0f);
        }
        if (m_scene->IsKeyDown('Z'))
        {
            Orbit(0.0f, 0.0f, -6.0f * deltaTime);
        }
        if (m_scene->IsKeyDown('X'))
        {
            Orbit(0.0f, 0.0f, 6.0f * deltaTime);
        }

        const bool cameraResetDown = m_scene->IsKeyDown('C');
        if (cameraResetDown && !m_cameraResetHeld)
        {
            ResetCamera();
        }
        m_cameraResetHeld = cameraResetDown;

        const bool jumpDown = m_scene->IsKeyDown(Spark::TemplateKey::Space);
        if (jumpDown && !m_jumpHeld)
        {
            Jump();
        }
        m_jumpHeld = jumpDown;

        const bool interactDown = m_scene->IsKeyDown('E');
        if (interactDown && !m_interactHeld)
        {
            if (!TryCollectPickup())
            {
                TryReachGoal();
            }
        }
        m_interactHeld = interactDown;

        const bool restartDown = m_scene->IsKeyDown('R');
        if (restartDown && !m_restartHeld)
        {
            ResetAdventure();
        }
        m_restartHeld = restartDown;

        const bool legendDown = m_scene->IsKeyDown(Spark::TemplateKey::F1);
        if (legendDown && !m_controlsLegendHeld)
        {
            ToggleControlsLegend();
        }
        m_controlsLegendHeld = legendDown;
    }

    bool LoadScene()
    {
        // A loadable startup scene can still lack this game's required entities.
        for (const char* path : {"Startup.sparkscene", "Scenes/Adventure.sparkscene"})
        {
            m_session = m_scene->OpenSession("ThirdPersonStarter");
            if (m_session == Spark::InvalidTemplateSceneSession)
            {
                return false;
            }
            m_bindings.Begin(*m_scene, m_session);
            if (m_scene->LoadSceneFromCandidates(m_session, &path, 1) && CaptureScene())
            {
                return true;
            }
            CloseScene();
        }
        return false;
    }

    void CloseScene()
    {
        if (m_scene && m_session != Spark::InvalidTemplateSceneSession)
        {
            m_scene->CloseSession(m_session);
        }
        m_session = Spark::InvalidTemplateSceneSession;
        ResetEntityHandles();
    }

    bool ReadVisual(Spark::TemplateEntityId entity, Spark::TemplateTransform& transform)
    {
        return m_scene->HasMeshRenderer(m_session, entity) && m_bindings.Read(entity, transform);
    }

    bool CaptureScene()
    {
        m_cameraEntity = m_scene->FindEntity(m_session, "Main Camera");
        m_playerEntity = m_scene->FindEntity(m_session, "Player");
        m_pickupEntity = m_scene->FindEntity(m_session, "Adventure Pickup");
        m_goalEntity = m_scene->FindEntity(m_session, "Goal Beacon");
        return ReadGameplayLayout();
    }

    void ApplySceneEdits()
    {
        if (!ReadGameplayLayout())
        {
            return;
        }
        if (m_bindings.Moved(m_playerEntity))
        {
            m_state.x = m_playerSpawnPosition.x;
            m_state.y = m_groundY = m_playerSpawnPosition.y;
            m_state.z = m_playerSpawnPosition.z;
            m_state.grounded = true;
            m_state.verticalVelocity = 0.0f;
        }
        if (m_bindings.Turned(m_playerEntity))
        {
            m_playerYawDegrees = m_playerSpawnRotation.y;
        }
        if (m_bindings.Moved(m_cameraEntity) || m_bindings.Turned(m_cameraEntity))
        {
            ResetCamera();
        }
        m_wind.SetRoute(m_playerSpawnPosition, m_pickupPosition, m_goalPosition);
    }

    bool ReadGameplayLayout()
    {
        Spark::TemplateTransform camera{}, player{}, pickup{}, goal{};
        if (!m_scene->HasCamera(m_session, m_cameraEntity) ||
            !m_bindings.Read(m_cameraEntity, camera) || !IsValidPose(camera) ||
            !ReadVisual(m_playerEntity, player) || !ReadVisual(m_pickupEntity, pickup) ||
            !ReadVisual(m_goalEntity, goal))
        {
            return false;
        }

        m_terrace.Bind(*m_scene, m_session, &m_bindings);
        if (!IsValidPose(player) || !m_terrace.Open({player.posX, player.posZ}))
        {
            return false;
        }
        m_playerSpawnPosition = {player.posX, player.posY, player.posZ};
        m_playerSpawnRotation = {player.rotX, player.rotY, player.rotZ};
        m_pickupPosition = {pickup.posX, pickup.posY, pickup.posZ};
        m_pickupBaseYaw = pickup.rotY;
        m_goalPosition = {goal.posX, goal.posY, goal.posZ};
        m_goalBaseScale = {goal.scaleX, goal.scaleY, goal.scaleZ};

        const float offsetX = camera.posX - player.posX;
        const float offsetY = camera.posY - player.posY;
        const float offsetZ = camera.posZ - player.posZ;
        const float horizontalDistance = std::sqrt(offsetX * offsetX + offsetZ * offsetZ);
        // Use the authored lens as well as its position. Intersect the opening sightline with
        // the vertical line through the player to find the focus point for the orbit.
        const float pitch = std::clamp(camera.rotX, -10.0f, 75.0f);
        m_focus = std::clamp(offsetY - std::tan(pitch / kRadiansToDegrees) * horizontalDistance, 0.0f, 2.3f);
        const float aboveFocus = offsetY - m_focus;
        const float distance = std::hypot(horizontalDistance, aboveFocus);
        if (distance > 0.001f)
        {
            m_orbitSpawnDistance = std::clamp(distance, 3.0f, 14.0f);
            m_orbitSpawnPitchDegrees =
                std::clamp(std::atan2(aboveFocus, horizontalDistance) * kRadiansToDegrees, -10.0f, 75.0f);
            m_orbitSpawnYawDegrees = std::atan2(-offsetX, -offsetZ) * kRadiansToDegrees;
        }
        return true;
    }

    void SyncRuntimeState(float deltaTime = 0.0f)
    {
        if (!m_scene)
        {
            return;
        }

        if (m_wind.Active() &&
            (!m_scene->HasTransform(m_session, m_playerEntity) || !m_scene->HasTransform(m_session, m_goalEntity) ||
             !m_scene->HasTransform(m_session, m_pickupEntity)))
        {
            m_wind.Retire();
        }

        Spark::TemplateTransform t{};
        if (m_scene->GetTransform(m_session, m_playerEntity, t))
        {
            t.posX = m_state.x;
            t.posY = m_state.y;
            t.posZ = m_state.z;
            t.rotY = m_playerYawDegrees;
            m_bindings.Write(m_playerEntity, t);
        }

        if (m_scene->GetTransform(m_session, m_cameraEntity, t))
        {
            const float yaw = m_state.orbitYawDegrees / kRadiansToDegrees;
            const float pitch = m_state.orbitPitchDegrees / kRadiansToDegrees;
            const float radius = m_state.orbitDistance;
            // Aim nearer the torso at minimum zoom. Leave the requested orbit alone so reset
            // and camera-relative steering stay independent of temporary occluders.
            const float weight = std::clamp((radius - 3.0f) / std::max(.01f, m_orbitSpawnDistance - 3.0f), 0.0f, 1.0f);
            const float focus = m_state.y + std::lerp(std::min(1.0f, m_focus), m_focus, weight);
            const float rise = std::max(m_groundY + .65f - focus, std::sin(pitch) * radius);
            const float reach = std::sqrt(std::max(0.0f, radius * radius - rise * rise));
            const Mistral::Point offset{-std::sin(yaw) * reach, -std::cos(yaw) * reach};
            const float safe = m_terrace.SafeFraction({m_state.x, m_state.z}, offset, m_state.y, focus + rise,
                                                      m_state.pickupCollected);
            // Cut inward before entering a wall. Lift to keep the character framed and ease back out.
            m_boom = deltaTime > 0.0f ? std::min(safe, m_boom + 1.8f * deltaTime) : safe;
            t.posX = m_state.x + offset.x * m_boom;
            t.posZ = m_state.z + offset.z * m_boom;
            t.posY = focus + std::lerp(radius, rise, m_boom);
            t.rotX = std::atan2(t.posY - focus, reach * m_boom) * kRadiansToDegrees;
            t.rotY = m_state.orbitYawDegrees;
            t.rotZ = 0.0f;
            m_bindings.Write(m_cameraEntity, t);
        }

        if (m_scene->GetTransform(m_session, m_pickupEntity, t))
        {
            t.posY = m_pickupPosition.y + std::sin(m_state.elapsedSeconds * 2.2f) * 0.10f;
            t.rotY = std::fmod(m_pickupBaseYaw + m_state.elapsedSeconds * 65.0f, 360.0f);
            m_bindings.Write(m_pickupEntity, t);
        }
        m_scene->SetEntityVisible(m_session, m_pickupEntity, !m_state.pickupCollected);
        m_scene->SetEntityEmissive(m_session, m_pickupEntity, 0.18f);
        if (m_scene->GetTransform(m_session, m_goalEntity, t))
        {
            // Pulse relative to the authored scale so successive frames never compound.
            const float pulse = 1.0f + std::sin(m_state.elapsedSeconds * 1.8f) * 0.035f;
            t.scaleX = m_goalBaseScale.x * pulse;
            t.scaleY = m_goalBaseScale.y * pulse;
            t.scaleZ = m_goalBaseScale.z * pulse;
            m_bindings.Write(m_goalEntity, t);
            m_wind.Update({{m_state.x, m_state.y, m_state.z},
                           m_playerYawDegrees,
                           m_groundY,
                           m_state.elapsedSeconds,
                           deltaTime,
                           m_state.sprinting,
                           m_state.pickupCollected,
                           m_state.goalReached},
                          t);
        }
        m_scene->SetEntityVisible(m_session, m_goalEntity, true);
        m_scene->SetEntityEmissive(m_session, m_goalEntity,
                                   m_state.goalReached ? 0.45f : (m_state.pickupCollected ? 0.20f : 0.05f));

        if (m_hudEntity != Spark::InvalidTemplateEntity)
        {
            if (m_state.goalReached)
            {
                m_scene->SetSpriteUvRect(m_session, m_hudEntity, Spark::MakeTemplateSheetCell(2, 2));
                m_scene->SetSpriteColor(m_session, m_hudEntity, {0.3f, 1.0f, 0.55f, 0.95f});
            }
            else if (m_state.pickupCollected)
            {
                m_scene->SetSpriteUvRect(m_session, m_hudEntity, Spark::MakeTemplateSheetCell(2, 0));
                m_scene->SetSpriteColor(m_session, m_hudEntity, {0.6f, 0.85f, 1.0f, 0.95f});
            }
            else
            {
                m_scene->SetSpriteUvRect(m_session, m_hudEntity, Spark::MakeTemplateSheetCell(1, 0));
                const float proximityPulse =
                    IsObjectiveInReach() ? 0.85f + std::sin(m_state.elapsedSeconds * 6.0f) * 0.15f : 1.0f;
                m_scene->SetSpriteColor(m_session, m_hudEntity, {proximityPulse, 1.0f, 1.0f, 0.95f});
            }
            PlaceObjectiveIcon();
        }
    }

    void PlaceObjectiveIcon()
    {
        if (m_hudEntity != Spark::InvalidTemplateEntity)
        {
            // Keep the icon in the top margin and clear of the archive in the opening view.
            const float right = std::clamp(.035f - .157f * m_aspect, -.265f, 0.f);
            m_scene->PlaceHudSprite(m_session, m_cameraEntity, m_hudEntity, right, .125f, .32f, .034f, .034f);
        }
    }

    [[nodiscard]] float DistanceSquared(float x, float z) const
    {
        const float dx = m_state.x - x;
        const float dz = m_state.z - z;
        return dx * dx + dz * dz;
    }

    void ResetSceneDefaults()
    {
        m_terrace = {};
        m_aspect = 4.f / 3.f;
        m_focus = 1.0f;
        m_boom = 1.0f;
        m_playerSpawnPosition = {0.0f, 0.0f, 0.0f};
        m_playerSpawnRotation = {};
        m_pickupPosition = {3.0f, 0.5f, 2.0f};
        m_goalPosition = {7.0f, 1.0f, 5.0f};
        m_pickupBaseYaw = 0.0f;
        m_goalBaseScale = {1.35f, 1.35f, 1.35f};
        m_orbitSpawnYawDegrees = 0.0f;
        m_orbitSpawnPitchDegrees = 25.0f;
        m_orbitSpawnDistance = 8.0f;
        m_groundY = 0.0f;
    }

    void ResetEntityHandles()
    {
        m_cameraEntity = Spark::InvalidTemplateEntity;
        m_playerEntity = Spark::InvalidTemplateEntity;
        m_pickupEntity = Spark::InvalidTemplateEntity;
        m_goalEntity = Spark::InvalidTemplateEntity;
        m_hudEntity = Spark::InvalidTemplateEntity;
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

        // Top-left adventure progress & movement card
        const float leftW = p.Px(265.0f);
        const float leftH = p.Px(104.0f);
        const ImVec2 leftMin(vp->Pos.x + margin, vp->Pos.y + margin);
        const ImVec2 leftMax(leftMin.x + leftW, leftMin.y + leftH);
        const ImU32 goalCol = m_state.goalReached ? p.success : (m_state.pickupCollected ? p.info : p.accent);
        Spark::Templates::Hud::DrawCard(dl, p, leftMin, leftMax, goalCol);

        dl->AddText(HudFontBold(), p.Px(14.0f), ImVec2(leftMin.x + p.Px(12.0f), leftMin.y + p.Px(10.0f)), goalCol,
                    "THIRD-PERSON ADVENTURE");

        char pickupBuf[64];
        std::snprintf(pickupBuf, sizeof(pickupBuf), "Pickups: %u / 1", m_state.pickupCollected ? 1u : 0u);
        dl->AddText(HudFontBold(), p.Px(13.0f), ImVec2(leftMin.x + p.Px(12.0f), leftMin.y + p.Px(34.0f)), p.text,
                    pickupBuf);

        const char* goalText = m_state.goalReached ? "Goal Beacon: REACHED [R: Reset]"
                                                   : (m_state.pickupCollected ? "Goal Beacon: UNLOCKED [E]"
                                                                              : "Goal Beacon: LOCKED (Find Pickup)");
        dl->AddText(HudFont(), p.Px(12.0f), ImVec2(leftMin.x + p.Px(12.0f), leftMin.y + p.Px(56.0f)), goalCol,
                    goalText);

        char moveBuf[96];
        std::snprintf(moveBuf, sizeof(moveBuf), "State: %s | %s", m_state.sprinting ? "SPRINTING" : "WALKING",
                      m_state.grounded ? "GROUNDED" : "AIRBORNE");
        dl->AddText(HudFont(), p.Px(12.0f), ImVec2(leftMin.x + p.Px(12.0f), leftMin.y + p.Px(76.0f)), p.muted, moveBuf);

        // Top-right camera orbit telemetry card
        const float rightW = p.Px(220.0f);
        const float rightH = p.Px(76.0f);
        const ImVec2 rightMin(vp->Pos.x + vp->Size.x - margin - rightW, vp->Pos.y + margin);
        const ImVec2 rightMax(rightMin.x + rightW, rightMin.y + rightH);
        Spark::Templates::Hud::DrawCard(dl, p, rightMin, rightMax, p.accent);
        const char* distMode =
            m_state.orbitDistance < 5.5f ? "CLOSE" : (m_state.orbitDistance > 10.5f ? "WIDE" : "STANDARD");
        char camTitle[64];
        std::snprintf(camTitle, sizeof(camTitle), "ORBIT CAMERA  [%s]", distMode);
        dl->AddText(HudFontBold(), p.Px(12.0f), ImVec2(rightMin.x + p.Px(12.0f), rightMin.y + p.Px(10.0f)), p.accent,
                    camTitle);
        char camStats[96];
        std::snprintf(camStats, sizeof(camStats), "Dist: %.1fm   Yaw: %.0f  Pitch: %.0f", m_state.orbitDistance,
                      m_state.orbitYawDegrees, m_state.orbitPitchDegrees);
        dl->AddText(HudFont(), p.Px(12.0f), ImVec2(rightMin.x + p.Px(12.0f), rightMin.y + p.Px(34.0f)), p.text,
                    camStats);
        dl->AddText(HudFont(), p.Px(11.0f), ImVec2(rightMin.x + p.Px(12.0f), rightMin.y + p.Px(54.0f)), p.muted,
                    "[RMB] Orbit   [Z/X] Zoom   [C] Reset");

        Spark::Templates::Hud::DrawControlsLegend(dl, p, vp, "THIRD-PERSON CONTROLS [F1]",
                                                  {{"WASD", "Move"},
                                                   {"Shift / Space", "Sprint / Jump"},
                                                   {"RMB + Mouse", "Orbit Camera"},
                                                   {"Z / X / C", "Zoom / Reset Cam"},
                                                   {"E / R", "Interact / Restart"},
                                                   {"F2", "Cycle Showcase"},
                                                   {"F1", "Toggle Controls"}},
                                                  m_controlsLegendVisible);
    }
#endif

    Spark::IEngineContext* m_context = nullptr;
    std::size_t m_showcaseView = 0;
    float m_viewSeconds = 0.0f;
    ShowcasePropIds m_showcaseProps = kNoShowcaseProps;
    bool m_cueLoaded = false;
    std::string m_leapCue, m_beaconCue;
    Spark::TemplateEntityId m_badge = Spark::InvalidTemplateEntity;
    Spark::ITemplateSceneService* m_scene = nullptr;
    Spark::TemplateSceneBindings m_bindings;
    Spark::TemplateSceneSessionId m_session = Spark::InvalidTemplateSceneSession;
    ThirdPersonStarterState m_state;
    Spark::Vec3 m_playerSpawnPosition{};
    Spark::Vec3 m_playerSpawnRotation{};
    Spark::Vec3 m_pickupPosition{3.0f, 0.5f, 2.0f};
    Spark::Vec3 m_goalPosition{7.0f, 1.0f, 5.0f};
    float m_pickupBaseYaw = 0.0f;
    Spark::Vec3 m_goalBaseScale{1.35f, 1.35f, 1.35f};
    float m_groundY = 0.0f;
    Mistral::Terrace m_terrace;
    Mistral::Wind m_wind;
    float m_aspect = 4.f / 3.f;
    float m_focus = 1.0f;
    float m_boom = 1.0f;
    float m_orbitSpawnYawDegrees = 0.0f;
    float m_orbitSpawnPitchDegrees = 25.0f;
    float m_orbitSpawnDistance = 8.0f;
    float m_playerYawDegrees = 0.0f;
    Spark::TemplateEntityId m_cameraEntity = Spark::InvalidTemplateEntity;
    Spark::TemplateEntityId m_playerEntity = Spark::InvalidTemplateEntity;
    Spark::TemplateEntityId m_pickupEntity = Spark::InvalidTemplateEntity;
    Spark::TemplateEntityId m_goalEntity = Spark::InvalidTemplateEntity;
    Spark::TemplateEntityId m_hudEntity = Spark::InvalidTemplateEntity;
    bool m_jumpHeld = false;
    bool m_interactHeld = false;
    bool m_restartHeld = false;
    bool m_cameraResetHeld = false;
    bool m_sprintInput = false;
    bool m_controlsLegendHeld = false;
    bool m_controlsLegendVisible = true;
};
