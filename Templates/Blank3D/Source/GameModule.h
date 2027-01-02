#pragma once

#include <Spark/ModuleLog.h>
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

struct Blank3DCameraState
{
    float x = 2.0f;
    float y = 2.5f;
    float z = -6.0f;
    float yawDegrees = -15.0f;
    float pitchDegrees = 15.0f;
    float moveSpeed = 5.0f;
};

class Blank3DModule final : public Spark::IModule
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
                                        "Assets/Textures/Badges/blank_3d_badge.png",
                                        "Assets/Audio/Showcase/blank_3d.wav",
                                        "Northlight",
                                        Spark::WeatherPreset::Clear,
                                        11.0f,
                                        {1.0f, 0.957f, 0.843f},
                                        1.0f,
                                        {{{"Cool Shape Gallery",
                                           {-4.4822f, 2.6915f, -4.6321f, 18.0f, -26.0f, 0.0f, 1.0f, 1.0f, 1.0f},
                                           {{{"Cool Gallery Plinth",
                                              "Assets/Models/studio_block.obj",
                                              {-6.4f, 0.24f, -0.7f, 0.0f, 0.0f, 0.0f, 2.0f, 0.48f, 2.0f},
                                              {0.18f, 0.27f, 0.4f, 1.0f}},
                                             {"Cool Gallery Sphere",
                                              "__spark_primitive_Sphere.obj",
                                              {-6.4f, 1.2f, -0.7f, 0.0f, 0.0f, 0.0f, 1.35f, 1.35f, 1.35f},
                                              {0.22f, 0.72f, 0.9f, 1.0f}}}}},
                                          {"Warm Silhouette Gallery",
                                           {4.4822f, 2.8915f, -3.5321f, 18.0f, 26.0f, 0.0f, 1.0f, 1.0f, 1.0f},
                                           {{{"Warm Gallery Plinth",
                                              "Assets/Models/studio_block.obj",
                                              {6.4f, 0.24f, 0.4f, 0.0f, 0.0f, 0.0f, 1.9f, 0.48f, 1.9f},
                                              {0.18f, 0.27f, 0.4f, 1.0f}},
                                             {"Warm Gallery Spire",
                                              "__spark_primitive_Cylinder.obj",
                                              {6.4f, 1.6f, 0.4f, 0.0f, 0.0f, 0.0f, 0.65f, 2.25f, 0.65f},
                                              {0.95f, 0.64f, 0.24f, 1.0f}}}}},
                                          {"Depth Study",
                                           {-1.9178f, 2.5315f, 4.7679f, 18.0f, 26.0f, 0.0f, 1.0f, 1.0f, 1.0f},
                                           {{{"Depth Study Dais",
                                              "Assets/Models/studio_block.obj",
                                              {0.0f, 0.17f, 8.7f, 0.0f, 0.0f, 0.0f, 4.8f, 0.34f, 1.4f},
                                              {0.18f, 0.27f, 0.4f, 1.0f}},
                                             {"Depth Study Orb",
                                              "__spark_primitive_Sphere.obj",
                                              {0.0f, 0.95f, 8.7f, 0.0f, 0.0f, 0.0f, 1.15f, 1.15f, 1.15f},
                                              {0.31f, 0.8f, 0.63f, 1.0f}}}}}}}};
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
        return !stage.sky.empty() && stage.weather <= Spark::WeatherPreset::Cloudy &&
               stage.hour >= 0.0f && stage.hour < 24.0f && stage.keyIntensity > 0.0f && stage.keyIntensity <= 4.0f &&
               key.x >= 0.0f && key.x <= 1.0f && key.y >= 0.0f && key.y <= 1.0f && key.z >= 0.0f && key.z <= 1.0f &&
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
        info.name = "Blank3D";
        info.version = "0.2.0";
        info.sdkVersion = SPARK_SDK_VERSION;
        info.loadOrder = 1000;
        return info;
    }

    bool OnLoad(Spark::IEngineContext* context) override
    {
        OnUnload();
        m_context = context;
        ResetCamera();
        m_resetHeld = false;
        m_controlsLegendHeld = false;
        m_controlsLegendVisible = true;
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

        // Authors may freely remove composition guides. Only the camera is required.
        for (const char* prop : {"Starter Cube", "Scale Study - Tall", "Scale Study - Wide", "Composition Arch - Left",
                                 "Composition Arch - Right", "Composition Arch - Lintel"})
        {
            const auto entity = m_scene->FindEntity(m_session, prop);
            if (!m_scene->HasTransform(m_session, entity) || !m_scene->HasMeshRenderer(m_session, entity))
            {
                Spark::ModuleLog::Warn(context, "Blank3D scene has no usable '{}' composition prop", prop);
            }
        }
        const auto fillLight = m_scene->FindEntity(m_session, "Composition Fill Light");
        if (!m_scene->HasTransform(m_session, fillLight) || !m_scene->HasLight(m_session, fillLight))
        {
            Spark::ModuleLog::Warn(context, "Blank3D scene has no usable 'Composition Fill Light'");
        }

        if (context->GetGraphics())
        {
            constexpr Spark::Color white{};
            constexpr Spark::TemplateColorRgba tint{white.r, white.g, white.b, white.a};
            constexpr auto sheet = "Assets/blank3d_runtime_sheet.png";
            m_hudEntity = m_scene->CreateHudSprite(m_session, "Blank3D Transform HUD", sheet,
                                                   Spark::MakeTemplateSheetCell(0, 0), tint);
        }
        SyncRuntimeState();
        if (m_scene && context->GetGraphics())
        {
            const auto& stage = GetShowcase();
            const auto utf8 = m_scene->GetProjectRootUtf8(m_session);
            const std::filesystem::path root(std::u8string(utf8.begin(), utf8.end()));
            std::error_code ec;
            if (!root.empty() && std::filesystem::is_regular_file(root / stage.badge, ec))
            {
                m_badge =
                    m_scene->CreateHudSprite(m_session, "Showcase Badge", stage.badge, {0, 0, 1, 1}, {1, 1, 1, 1});
                if (m_badge != Spark::InvalidTemplateEntity)
                {
                    m_scene->SetSpriteMetrics(m_session, m_badge, 128, 128, 128.0f, 101);
                    m_scene->SetEntityVisible(m_session, m_badge, false);
                }
            }
            if (!root.empty() && context->GetAudio() && std::filesystem::is_regular_file(root / stage.cue, ec))
            {
                const auto file = (root / stage.cue).generic_u8string();
                m_cueLoaded =
                    m_scene->LoadSoundCue(stage.cue, {reinterpret_cast<const char*>(file.data()), file.size()});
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
        m_showcaseProps = kNoShowcaseProps;
        m_showcaseView = 0;
        m_viewSeconds = 0.0f;
        m_badge = Spark::InvalidTemplateEntity;
        if (m_scene && m_session != Spark::InvalidTemplateSceneSession)
        {
            m_scene->CloseSession(m_session);
        }
        m_session = Spark::InvalidTemplateSceneSession;
        m_scene = nullptr;
        m_cameraEntity = Spark::InvalidTemplateEntity;
        m_hudEntity = Spark::InvalidTemplateEntity;
        m_controlsLegendHeld = false;
        m_context = nullptr;
        m_elapsedSeconds = 0.0f;
        m_frameCount = 0;
        m_lastDeltaTime = 0.0f;
        m_resetHeld = false;
        m_cameraSpawn = {};
        m_camera = {};
        m_controlsLegendVisible = true;
    }

    bool SupportsHotReload() const override { return false; }

    void OnUpdate(float deltaTime) override
    {
        if (!std::isfinite(deltaTime) || deltaTime <= 0.0f)
        {
            return;
        }

        if (m_scene && m_bindings.Poll())
        {
            Spark::TemplateTransform pose{};
            if (m_bindings.Read(m_cameraEntity, pose) && IsValidPose(pose))
            {
                if (m_bindings.Moved(m_cameraEntity))
                {
                    m_camera.x = m_cameraSpawn.x = pose.posX;
                    m_camera.y = m_cameraSpawn.y = pose.posY;
                    m_camera.z = m_cameraSpawn.z = pose.posZ;
                }
                if (m_bindings.Turned(m_cameraEntity))
                {
                    m_camera.yawDegrees = m_cameraSpawn.yawDegrees = std::remainder(pose.rotY, 360.f);
                    m_camera.pitchDegrees = m_cameraSpawn.pitchDegrees = std::clamp(pose.rotX, -89.f, 89.f);
                }
            }
        }

        // Bound simulation work after stalls; invalid frame times above advance nothing.
        deltaTime = std::min(deltaTime, 0.25f);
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

        ++m_frameCount;
        m_lastDeltaTime = deltaTime;
        m_elapsedSeconds += deltaTime;
        UpdateRuntimeInput(deltaTime);
        SyncRuntimeState();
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
            m_scene->RenderSession(m_session, m_cameraEntity);
            if (touring)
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

    void Move(float forward, float right, float vertical, float deltaTime)
    {
        if (!std::isfinite(forward) || !std::isfinite(right) || !std::isfinite(vertical) || !std::isfinite(deltaTime) ||
            deltaTime <= 0.0f)
        {
            return;
        }
        IntegrateMove(forward, right, vertical, deltaTime);
    }

    void Look(float yawDeltaDegrees, float pitchDeltaDegrees)
    {
        if (!std::isfinite(yawDeltaDegrees) || !std::isfinite(pitchDeltaDegrees))
        {
            return;
        }
        const float turn = std::remainder(yawDeltaDegrees, 360.0f);
        m_camera.yawDegrees = std::remainder(m_camera.yawDegrees + turn, 360.0f);
        m_camera.pitchDegrees = std::clamp(m_camera.pitchDegrees + pitchDeltaDegrees, -89.0f, 89.0f);
    }

    void SetMoveSpeed(float speed)
    {
        if (std::isfinite(speed))
        {
            m_camera.moveSpeed = std::clamp(speed, 0.5f, 50.0f);
        }
    }

    /// Apply a complete fly-camera bookmark or keep the previous pose intact.
    bool TrySetCameraState(const Blank3DCameraState& camera)
    {
        if (!std::isfinite(camera.x) || !std::isfinite(camera.y) || !std::isfinite(camera.z) ||
            !std::isfinite(camera.yawDegrees) || !std::isfinite(camera.pitchDegrees) ||
            std::abs(camera.pitchDegrees) > 89.0f || !(camera.moveSpeed >= 0.5f && camera.moveSpeed <= 50.0f))
        {
            return false;
        }
        m_camera = camera;
        m_camera.yawDegrees = std::remainder(camera.yawDegrees, 360.0f);
        return true;
    }

    void ResetCamera() { m_camera = m_cameraSpawn; }

    [[nodiscard]] const Blank3DCameraState& GetCameraState() const { return m_camera; }
    [[nodiscard]] float GetElapsedSeconds() const { return m_elapsedSeconds; }
    [[nodiscard]] uint64_t GetFrameCount() const { return m_frameCount; }
    [[nodiscard]] float GetEstimatedFps() const
    {
        return m_lastDeltaTime > 1.0e-5f ? std::min(1000.0f, 1.0f / m_lastDeltaTime) : 0.0f;
    }
    [[nodiscard]] bool IsControlsLegendVisible() const { return m_controlsLegendVisible; }
    void SetControlsLegendVisible(bool visible) { m_controlsLegendVisible = visible; }
    void ToggleControlsLegend() { m_controlsLegendVisible = !m_controlsLegendVisible; }

    [[nodiscard]] std::string FormatHudSummary() const
    {
        if (const auto* view = GetShowcaseView())
        {
            return std::string(view->name) + " | " + std::string(GetShowcase().sky) + " | F2";
        }
        char buf[256];
        std::snprintf(buf, sizeof(buf),
                      "Blank3D | Scene: %s | Frames: %llu | FPS: %.0f | Cam: (%.1f, %.1f, %.1f) Yaw:%.0f Pitch:%.0f",
                      m_scene && m_scene->IsSessionActive(m_session) ? "Default" : "Headless",
                      static_cast<unsigned long long>(m_frameCount), GetEstimatedFps(), m_camera.x, m_camera.y,
                      m_camera.z, m_camera.yawDegrees, m_camera.pitchDegrees);
        return buf;
    }

  private:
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
        for (const char* candidate : {"Startup.sparkscene", "Scenes/Default.sparkscene"})
        {
            m_session = m_scene->OpenSession("Blank3D");
            if (m_session == Spark::InvalidTemplateSceneSession)
            {
                return false;
            }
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
        m_bindings.Begin(*m_scene, m_session);
        m_cameraEntity = m_scene->FindEntity(m_session, "Main Camera");
        Spark::TemplateTransform camera{};
        if (!m_scene->HasCamera(m_session, m_cameraEntity) ||
            !m_bindings.Read(m_cameraEntity, camera) || !IsValidPose(camera))
        {
            return false;
        }
        // Keep the authored composition as the fly camera's reset pose.
        m_cameraSpawn = {camera.posX, camera.posY, camera.posZ, std::remainder(camera.rotY, 360.0f),
                         std::clamp(camera.rotX, -89.0f, 89.0f), 5.0f};
        ResetCamera();
        return true;
    }

    /** Yaw-relative fly integration shared by the public Move() and the live input path. */
    void IntegrateMove(float forward, float right, float vertical, float deltaTime)
    {
        const float yaw = m_camera.yawDegrees * (std::numbers::pi_v<float> / 180.0f);
        auto next = m_camera;
        next.x += (forward * std::sin(yaw) + right * std::cos(yaw)) * m_camera.moveSpeed * deltaTime;
        next.z += (forward * std::cos(yaw) - right * std::sin(yaw)) * m_camera.moveSpeed * deltaTime;
        next.y += vertical * m_camera.moveSpeed * deltaTime;
        TrySetCameraState(next);
    }

    void UpdateRuntimeInput(float deltaTime)
    {
        if (!m_scene || !m_context->GetInput() || !m_scene->IsSessionActive(m_session))
        {
            return;
        }

        float forward = 0.0f;
        float right = 0.0f;
        float vertical = 0.0f;
        if (m_scene->IsKeyDown('W'))
        {
            forward += 1.0f;
        }
        if (m_scene->IsKeyDown('S'))
        {
            forward -= 1.0f;
        }
        if (m_scene->IsKeyDown('D'))
        {
            right += 1.0f;
        }
        if (m_scene->IsKeyDown('A'))
        {
            right -= 1.0f;
        }
        if (m_scene->IsKeyDown('E'))
        {
            vertical += 1.0f;
        }
        if (m_scene->IsKeyDown('Q'))
        {
            vertical -= 1.0f;
        }

        const float length = std::sqrt(forward * forward + right * right + vertical * vertical);
        if (length > 1.0f)
        {
            forward /= length;
            right /= length;
            vertical /= length;
        }
        IntegrateMove(forward, right, vertical, deltaTime);

        if (m_scene->IsMouseButtonDown(1))
        {
            int dx = 0;
            int dy = 0;
            m_scene->GetMouseDelta(dx, dy);
            Look(static_cast<float>(dx) * 0.12f, static_cast<float>(dy) * 0.12f);
        }
        const bool resetDown = m_scene->IsKeyDown('R');
        if (resetDown && !m_resetHeld)
        {
            ResetCamera();
        }
        m_resetHeld = resetDown;

        const bool legendDown = m_scene->IsKeyDown(Spark::TemplateKey::F1);
        if (legendDown && !m_controlsLegendHeld)
        {
            ToggleControlsLegend();
        }
        m_controlsLegendHeld = legendDown;
    }

    void SyncRuntimeState()
    {
        Spark::TemplateTransform camera{};
        if (!m_scene || !m_scene->GetTransform(m_session, m_cameraEntity, camera))
        {
            return;
        }
        camera.posX = m_camera.x;
        camera.posY = m_camera.y;
        camera.posZ = m_camera.z;
        camera.rotX = m_camera.pitchDegrees;
        camera.rotY = m_camera.yawDegrees;
        camera.rotZ = 0.0f;
        m_bindings.Write(m_cameraEntity, camera);
        if (m_hudEntity != Spark::InvalidTemplateEntity)
        {
            m_scene->PlaceHudSprite(m_session, m_cameraEntity, m_hudEntity, -0.12f, 0.08f, 0.32f, 0.055f, 0.055f);
        }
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
        const float cardW = p.Px(290.0f);
        const float cardH = p.Px(96.0f);
        const ImVec2 cardMin(vp->Pos.x + margin, vp->Pos.y + margin);
        const ImVec2 cardMax(cardMin.x + cardW, cardMin.y + cardH);
        Spark::Templates::Hud::DrawCard(dl, p, cardMin, cardMax, p.accent);

        dl->AddText(HudFontBold(), p.Px(13.0f), ImVec2(cardMin.x + p.Px(12.0f), cardMin.y + p.Px(10.0f)), p.accent,
                    "BLANK 3D   |   SCENE: DEFAULT");

        char perfBuf[96];
        std::snprintf(perfBuf, sizeof(perfBuf), "Frames: %llu   FPS: %.0f   Speed: %.1f",
                      static_cast<unsigned long long>(m_frameCount), GetEstimatedFps(), m_camera.moveSpeed);
        dl->AddText(HudFont(), p.Px(12.0f), ImVec2(cardMin.x + p.Px(12.0f), cardMin.y + p.Px(34.0f)), p.text, perfBuf);

        char poseBuf[96];
        std::snprintf(poseBuf, sizeof(poseBuf), "Cam: (%.1f, %.1f, %.1f)  Y:%.0f P:%.0f", m_camera.x, m_camera.y,
                      m_camera.z, m_camera.yawDegrees, m_camera.pitchDegrees);
        dl->AddText(HudFont(), p.Px(11.0f), ImVec2(cardMin.x + p.Px(12.0f), cardMin.y + p.Px(58.0f)), p.muted, poseBuf);

        Spark::Templates::Hud::DrawControlsLegend(dl, p, vp, "BLANK 3D CONTROLS [F1]",
                                                  {{"WASD", "Fly Horizontal"},
                                                   {"Q / E", "Fly Down / Up"},
                                                   {"RMB + Mouse", "Look Around"},
                                                   {"R", "Reset Camera"},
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
    Spark::TemplateEntityId m_badge = Spark::InvalidTemplateEntity;
    Spark::ITemplateSceneService* m_scene = nullptr;
    Spark::TemplateSceneBindings m_bindings;
    Spark::TemplateSceneSessionId m_session = Spark::InvalidTemplateSceneSession;
    Blank3DCameraState m_camera;
    Blank3DCameraState m_cameraSpawn; // Value-owned reset pose, accessed on the game thread.
    uint64_t m_frameCount = 0;
    float m_lastDeltaTime = 0.0f;
    float m_elapsedSeconds = 0.0f;
    Spark::TemplateEntityId m_cameraEntity = Spark::InvalidTemplateEntity;
    Spark::TemplateEntityId m_hudEntity = Spark::InvalidTemplateEntity;
    bool m_resetHeld = false;
    bool m_controlsLegendHeld = false;
    bool m_controlsLegendVisible = true;
};
