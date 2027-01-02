#pragma once

#include <Spark/SparkSDK.h>

#if defined(SPARK_HAS_IMGUI) && __has_include(<imgui.h>)
#include <Spark/UiTheme.h>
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

class EmptyProjectModule final : public Spark::IModule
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
        static constexpr Showcase stage{"Assets/Materials/forged_trim_bronze.json",
                                        "Assets/Textures/Badges/empty_project_badge.png",
                                        "Assets/Audio/Showcase/empty_project.wav",
                                        "Blue hour",
                                        Spark::WeatherPreset::Cloudy,
                                        18.5f,
                                        {0.762f, 0.872f, 0.979f},
                                        1.3f,
                                        {{{"Surface Preview",
                                           {-2.4207f, 2.6879f, -0.8139f, 23.0f, -22.0f, 0.0f, 1.0f, 1.0f, 1.0f},
                                           {{{"Surface Preview Plinth",
                                              "Assets/Models/starter_stage.obj",
                                              {-3.8f, 0.2f, 2.6f, 0.0f, 0.0f, 0.0f, 2.0f, 0.4f, 1.6f},
                                              {0.18f, 0.27f, 0.4f, 1.0f}},
                                             {"Surface Preview Sample",
                                              "Assets/Models/origin_marker.obj",
                                              {-3.8f, 0.95f, 2.6f, 0.0f, 25.0f, 0.0f, 1.05f, 1.05f, 1.05f},
                                              {0.95f, 0.64f, 0.24f, 1.0f}}}}},
                                          {"Volume Preview",
                                           {2.4207f, 2.7879f, -0.8139f, 23.0f, 22.0f, 0.0f, 1.0f, 1.0f, 1.0f},
                                           {{{"Volume Preview Plinth",
                                              "Assets/Models/starter_stage.obj",
                                              {3.8f, 0.2f, 2.6f, 0.0f, 0.0f, 0.0f, 1.6f, 0.4f, 1.6f},
                                              {0.18f, 0.27f, 0.4f, 1.0f}},
                                             {"Volume Preview Sphere",
                                              "__spark_primitive_Sphere.obj",
                                              {3.8f, 1.15f, 2.6f, 0.0f, 0.0f, 0.0f, 1.45f, 1.45f, 1.45f},
                                              {0.22f, 0.72f, 0.9f, 1.0f}}}}},
                                          {"Scale Preview",
                                           {-2.4207f, 2.8879f, -7.0139f, 23.0f, -22.0f, 0.0f, 1.0f, 1.0f, 1.0f},
                                           {{{"Scale Preview Plinth",
                                              "Assets/Models/starter_stage.obj",
                                              {-3.8f, 0.2f, -3.6f, 0.0f, 0.0f, 0.0f, 1.6f, 0.4f, 1.6f},
                                              {0.18f, 0.27f, 0.4f, 1.0f}},
                                             {"Scale Preview Column",
                                              "__spark_primitive_Cylinder.obj",
                                              {-3.8f, 1.35f, -3.6f, 0.0f, 0.0f, 0.0f, 0.65f, 1.9f, 0.65f},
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
        info.name = "EmptyProject";
        info.version = "0.2.0";
        info.sdkVersion = SPARK_SDK_VERSION;
        info.loadOrder = 1000;
        return info;
    }

    bool OnLoad(Spark::IEngineContext* context) override
    {
        OnUnload();
        m_context = context;
        m_paused = false;
        m_controlsLegendHeld = false;
        m_controlsLegendVisible = true;
        if (!context)
        {
            return true;
        }

        m_scene = context->GetTemplateSceneService();
        if (!m_scene || !LoadPreview())
        {
            OnUnload();
            return false;
        }

        WarnOnMissingVisual("Preview Ground");
        WarnOnMissingVisual("Preview Origin");
        const auto light = m_scene->FindEntity(m_session, "Preview Light");
        if (!m_scene->HasTransform(m_session, light) || !m_scene->HasLight(m_session, light))
        {
            Warn("EmptyProject scene has no usable 'Preview Light'. The preview stays unlit.");
        }

        if (context->GetGraphics())
        {
            constexpr float cell = 1.0f / 3.0f;
            m_previewHudEntity = m_scene->CreateHudSprite(m_session, "EmptyProject Starter HUD",
                                                          "Assets/empty_project_runtime_sheet.png",
                                                          {0.0f, 0.0f, cell, cell}, {0.75f, 0.9f, 1.0f, 0.92f});
            PlacePreviewHud();
        }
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
        ClosePreview();
        m_scene = nullptr;
        m_controlsLegendHeld = false;
        m_context = nullptr;
        m_updateCount = 0;
        m_elapsedSeconds = 0.0f;
        m_lastDeltaTime = 0.0f;
        m_previewPaused = false;
        m_paused = false;
        m_controlsLegendVisible = true;
    }

    void OnUpdate(float deltaTime) override
    {
        if (!std::isfinite(deltaTime) || deltaTime <= 0.0f)
        {
            return;
        }
        UpdateControlsLegendToggle();
        // Pause the preview independently so the host can keep delivering input for single steps.
        if (!m_paused && m_scene && m_scene->WasKeyPressed('P'))
        {
            m_previewPaused = !m_previewPaused;
        }
        if (IsPaused())
        {
            constexpr int stepKey = 0x72; // F3
            if (m_scene && m_scene->WasKeyPressed(stepKey))
            {
                StepPreview();
            }
            return;
        }

        // Bound simulation work after stalls; invalid frame times above advance nothing.
        deltaTime = std::min(deltaTime, 0.25f);
        constexpr int tourKey = 0x71; // F2
        if (m_scene && m_scene->WasKeyPressed(tourKey))
        {
            CycleShowcaseView();
        }
        AdvancePreview(deltaTime);
    }

    /// Frame-step the active preview or shot without resuming the host.
    bool StepPreview()
    {
        if (!IsPaused())
        {
            return false;
        }
        AdvancePreview(1.0f / 60.0f);
        return true;
    }

    void OnPause() override { m_paused = true; }
    void OnResume() override { m_paused = false; }
    void OnRender() override
    {
        if (m_scene && m_scene->IsSessionActive(m_session))
        {
            // Borrow the existing lens for the draw only. Never replace the gameplay camera.
            Spark::TemplateTransform saved{};
            const auto shot = GetShowcaseCamera();
            const bool touring = shot && m_scene->GetTransform(m_session, m_previewCameraEntity, saved) &&
                                 IsValidPose(saved) && m_scene->SetTransform(m_session, m_previewCameraEntity, *shot);
            if (m_badge != Spark::InvalidTemplateEntity)
            {
                m_scene->SetEntityVisible(m_session, m_badge, touring);
                if (touring)
                {
                    m_scene->PlaceHudSprite(m_session, m_previewCameraEntity, m_badge, 0.13f, 0.08f, 0.32f, 0.055f,
                                            0.055f);
                }
            }
            m_scene->RenderSession(m_session, m_previewCameraEntity);
            if (touring)
            {
                m_scene->SetTransform(m_session, m_previewCameraEntity, saved);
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
        PlacePreviewHud();
    }
    void OnImGui() override
    {
#if defined(SPARK_HAS_IMGUI) && __has_include(<imgui.h>)
        if (!IsPreviewActive() || ImGui::GetCurrentContext() == nullptr)
        {
            return;
        }
        RenderOverlay();
#endif
    }
    bool SupportsHotReload() const override { return false; }

    [[nodiscard]] uint64_t GetUpdateCount() const { return m_updateCount; }
    [[nodiscard]] float GetElapsedSeconds() const { return m_elapsedSeconds; }
    [[nodiscard]] float GetEstimatedFps() const
    {
        return m_lastDeltaTime > 1.0e-5f ? std::min(1000.0f, 1.0f / m_lastDeltaTime) : 0.0f;
    }
    [[nodiscard]] bool IsPaused() const { return m_paused || m_previewPaused; }
    [[nodiscard]] bool HasEngineContext() const { return m_context != nullptr; }
    [[nodiscard]] bool IsPreviewActive() const { return m_scene && m_scene->IsSessionActive(m_session); }
    [[nodiscard]] bool IsControlsLegendVisible() const { return m_controlsLegendVisible; }
    void SetControlsLegendVisible(bool visible) { m_controlsLegendVisible = visible; }
    void ToggleControlsLegend() { m_controlsLegendVisible = !m_controlsLegendVisible; }

    [[nodiscard]] std::string FormatHudSummary() const
    {
        if (const auto* view = GetShowcaseView())
        {
            return std::string(view->name) + " | " + std::string(GetShowcase().sky) + " | F2";
        }
        Spark::TemplateTransform camera{};
        if (m_scene)
        {
            m_scene->GetTransform(m_session, m_previewCameraEntity, camera);
        }
        char buf[256];
        std::snprintf(buf, sizeof(buf),
                      "EmptyProject | Scene: %s | Frames: %llu | FPS: %.0f | Cam: (%.1f, %.1f, %.1f) | %s",
                      IsPreviewActive() ? "RuntimePreview" : "Headless", static_cast<unsigned long long>(m_updateCount),
                      GetEstimatedFps(), camera.posX, camera.posY, camera.posZ, IsPaused() ? "Paused" : "Active");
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

    void AdvancePreview(float deltaTime)
    {
        if (GetShowcaseView())
        {
            m_viewSeconds += deltaTime;
            return;
        }

        ++m_updateCount;
        m_lastDeltaTime = deltaTime;
        m_elapsedSeconds += deltaTime;
    }

    bool LoadPreview()
    {
        // A cooked startup scene can still work when the authored scene has a
        // camera but lacks this module's required named camera.
        for (const char* path : {"Scenes/RuntimePreview.sparkscene", "Startup.sparkscene"})
        {
            m_session = m_scene->OpenSession("EmptyProject");
            if (m_session == Spark::InvalidTemplateSceneSession)
            {
                return false;
            }
            if (m_scene->LoadSceneFromCandidates(m_session, &path, 1))
            {
                m_previewCameraEntity = m_scene->FindEntity(m_session, "Preview Camera");
                Spark::TemplateTransform camera{};
                if (m_scene->HasCamera(m_session, m_previewCameraEntity) &&
                    m_scene->GetTransform(m_session, m_previewCameraEntity, camera) && IsValidPose(camera))
                {
                    return true;
                }
            }
            ClosePreview();
        }
        return false;
    }

    void ClosePreview()
    {
        if (m_scene && m_session != Spark::InvalidTemplateSceneSession)
        {
            m_scene->CloseSession(m_session);
        }
        m_session = Spark::InvalidTemplateSceneSession;
        m_previewCameraEntity = Spark::InvalidTemplateEntity;
        m_previewHudEntity = Spark::InvalidTemplateEntity;
    }

    void Warn(const char* message) const
    {
        if (auto* logger = m_context->GetLogger())
        {
            logger->Warn(message);
        }
    }

    void WarnOnMissingVisual(const char* name) const
    {
        const auto entity = m_scene->FindEntity(m_session, name);
        if (m_scene->HasTransform(m_session, entity) && m_scene->HasMeshRenderer(m_session, entity))
        {
            return;
        }
        const std::string message = std::string("EmptyProject scene has no usable preview prop '") + name + "'.";
        Warn(message.c_str());
    }

    void UpdateControlsLegendToggle()
    {
        constexpr int f1 = 0x70;
        const bool legendDown = m_scene && m_scene->IsKeyDown(f1);
        if (legendDown && !m_controlsLegendHeld)
        {
            ToggleControlsLegend();
        }
        m_controlsLegendHeld = legendDown;
    }

    void PlacePreviewHud()
    {
        if (m_scene && m_previewHudEntity != Spark::InvalidTemplateEntity)
        {
            m_scene->PlaceHudSprite(m_session, m_previewCameraEntity, m_previewHudEntity, -0.13f, 0.085f, 0.32f, 0.06f,
                                    0.06f);
        }
    }

#if defined(SPARK_HAS_IMGUI) && __has_include(<imgui.h>)
    void RenderOverlay() const
    {
        using namespace Spark::Ui::Sdk;
        const auto* viewport = ImGui::GetMainViewport();
        auto* draw = ImGui::GetBackgroundDrawList();
        if (!viewport || !draw || viewport->Size.x <= 0 || viewport->Size.y <= 0)
        {
            return;
        }

        const auto* theme = Runtime();
        const float scale = theme && theme->scale > 0 ? theme->scale : 1.0f;
        const auto text = Color(UiRole::Text, kFallbackSuccess);
        const auto accent = Color(IsPaused() ? UiRole::Warning : UiRole::Accent, kFallbackWarning);
        const auto surface = Color(UiRole::SurfaceOverlay, kFallbackTextOnAccent);
        auto card = [&](float y, const char* title, const char* body)
        {
            const float x = viewport->Pos.x + 18.0f * scale;
            const float width = std::max(ImGui::CalcTextSize(title).x, ImGui::CalcTextSize(body).x);
            draw->AddRectFilled({x, y}, {x + width + 28.0f * scale, y + 58.0f * scale}, surface, 6.0f * scale);
            draw->AddText(HudFontBold(), 13.0f * scale, {x + 12.0f * scale, y + 10.0f * scale}, accent, title);
            draw->AddText(HudFont(), 12.0f * scale, {x + 12.0f * scale, y + 32.0f * scale}, text, body);
        };
        card(viewport->Pos.y + 18.0f * scale, "EMPTY PROJECT   |   PREVIEW", FormatHudSummary().c_str());
        card(viewport->Pos.y + viewport->Size.y - 76.0f * scale, "STARTER CONTROLS [F1]",
             m_controlsLegendVisible
                 ? "F1  Controls     F2  Showcase     P  Pause preview     F3  Step     ESC  Host menu"
                 : "Press F1 to show controls");
    }
#endif

    Spark::IEngineContext* m_context = nullptr;
    std::size_t m_showcaseView = 0;
    float m_viewSeconds = 0.0f;
    ShowcasePropIds m_showcaseProps = kNoShowcaseProps;
    bool m_cueLoaded = false;
    Spark::TemplateEntityId m_badge = Spark::InvalidTemplateEntity;
    Spark::ITemplateSceneService* m_scene = nullptr;
    Spark::TemplateSceneSessionId m_session = Spark::InvalidTemplateSceneSession;
    uint64_t m_updateCount = 0;
    float m_elapsedSeconds = 0.0f;
    float m_lastDeltaTime = 0.0f;
    Spark::TemplateEntityId m_previewCameraEntity = Spark::InvalidTemplateEntity;
    Spark::TemplateEntityId m_previewHudEntity = Spark::InvalidTemplateEntity;
    bool m_paused = false;
    bool m_previewPaused = false;
    bool m_controlsLegendHeld = false;
    bool m_controlsLegendVisible = true;
};
