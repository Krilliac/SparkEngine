#pragma once

#include <Spark/SparkSDK.h>

#if defined(SPARK_HAS_IMGUI) && __has_include(<imgui.h>)
#include <Spark/UiTheme.h>
#endif

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>

class EmptyProjectModule final : public Spark::IModule
{
  public:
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
        m_updateCount = 0;
        m_elapsedSeconds = 0.0f;
        m_lastDeltaTime = 0.0f;
        m_paused = false;
        m_controlsLegendHeld = false;
        m_controlsLegendVisible = true;
        if (!context)
            return true;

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
            Warn("EmptyProject scene has no usable 'Preview Light'. The preview stays unlit.");

        if (context->GetGraphics())
        {
            constexpr float cell = 1.0f / 3.0f;
            m_previewHudEntity = m_scene->CreateHudSprite(m_session, "EmptyProject Starter HUD",
                                                          "Assets/empty_project_runtime_sheet.png",
                                                          {0.0f, 0.0f, cell, cell}, {0.75f, 0.9f, 1.0f, 0.92f});
            PlacePreviewHud();
        }
        return true;
    }

    void OnUnload() override
    {
        ClosePreview();
        m_scene = nullptr;
        m_controlsLegendHeld = false;
        m_context = nullptr;
        m_paused = false;
        m_controlsLegendVisible = true;
    }

    void OnUpdate(float deltaTime) override
    {
        if (!std::isfinite(deltaTime) || deltaTime <= 0.0f)
            return;
        UpdateControlsLegendToggle();
        if (m_paused)
            return;

        // Bound simulation work after stalls; invalid frame times above advance nothing.
        deltaTime = std::min(deltaTime, 0.25f);

        ++m_updateCount;
        m_lastDeltaTime = deltaTime;
        m_elapsedSeconds += deltaTime;
    }

    void OnPause() override { m_paused = true; }
    void OnResume() override { m_paused = false; }
    void OnRender() override
    {
        if (m_scene)
            m_scene->RenderSession(m_session, m_previewCameraEntity);
    }
    void OnResize(int width, int height) override
    {
        if (width <= 0 || height <= 0)
        {
            return;
        }

        if (m_scene)
            m_scene->ResizeViewport(m_session, width, height);
        PlacePreviewHud();
    }
    void OnImGui() override
    {
#if defined(SPARK_HAS_IMGUI) && __has_include(<imgui.h>)
        if (!IsPreviewActive() || ImGui::GetCurrentContext() == nullptr)
            return;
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
    [[nodiscard]] bool IsPaused() const { return m_paused; }
    [[nodiscard]] bool HasEngineContext() const { return m_context != nullptr; }
    [[nodiscard]] bool IsPreviewActive() const { return m_scene && m_scene->IsSessionActive(m_session); }
    [[nodiscard]] bool IsControlsLegendVisible() const { return m_controlsLegendVisible; }
    void SetControlsLegendVisible(bool visible) { m_controlsLegendVisible = visible; }
    void ToggleControlsLegend() { m_controlsLegendVisible = !m_controlsLegendVisible; }

    [[nodiscard]] std::string FormatHudSummary() const
    {
        Spark::TemplateTransform camera{};
        if (m_scene)
            m_scene->GetTransform(m_session, m_previewCameraEntity, camera);
        char buf[256];
        std::snprintf(buf, sizeof(buf),
                      "EmptyProject | Scene: %s | Frames: %llu | FPS: %.0f | Cam: (%.1f, %.1f, %.1f) | %s",
                      IsPreviewActive() ? "RuntimePreview" : "Headless", static_cast<unsigned long long>(m_updateCount),
                      GetEstimatedFps(), camera.posX, camera.posY, camera.posZ, m_paused ? "Paused" : "Active");
        return buf;
    }

  private:
    bool LoadPreview()
    {
        // A cooked startup scene can still work when the authored scene has a
        // camera but lacks this module's required named camera.
        for (const char* path : {"Scenes/RuntimePreview.sparkscene", "Startup.sparkscene"})
        {
            m_session = m_scene->OpenSession("EmptyProject");
            if (m_session == Spark::InvalidTemplateSceneSession)
                return false;
            if (m_scene->LoadSceneFromCandidates(m_session, &path, 1))
            {
                m_previewCameraEntity = m_scene->FindEntity(m_session, "Preview Camera");
                if (m_scene->HasTransform(m_session, m_previewCameraEntity) &&
                    m_scene->HasCamera(m_session, m_previewCameraEntity))
                    return true;
            }
            ClosePreview();
        }
        return false;
    }

    void ClosePreview()
    {
        if (m_scene && m_session != Spark::InvalidTemplateSceneSession)
            m_scene->CloseSession(m_session);
        m_session = Spark::InvalidTemplateSceneSession;
        m_previewCameraEntity = Spark::InvalidTemplateEntity;
        m_previewHudEntity = Spark::InvalidTemplateEntity;
    }

    void Warn(const char* message) const
    {
        if (auto* logger = m_context->GetLogger())
            logger->Warn(message);
    }

    void WarnOnMissingVisual(const char* name) const
    {
        const auto entity = m_scene->FindEntity(m_session, name);
        if (m_scene->HasTransform(m_session, entity) && m_scene->HasMeshRenderer(m_session, entity))
            return;
        const std::string message = std::string("EmptyProject scene has no usable preview prop '") + name + "'.";
        Warn(message.c_str());
    }

    void UpdateControlsLegendToggle()
    {
        constexpr int f1 = 0x70;
        const bool legendDown = m_scene && m_scene->IsKeyDown(f1);
        if (legendDown && !m_controlsLegendHeld)
            ToggleControlsLegend();
        m_controlsLegendHeld = legendDown;
    }

    void PlacePreviewHud()
    {
        if (m_scene && m_previewHudEntity != Spark::InvalidTemplateEntity)
            m_scene->PlaceHudSprite(m_session, m_previewCameraEntity, m_previewHudEntity, -0.13f, 0.085f, 0.32f, 0.06f,
                                    0.06f);
    }

#if defined(SPARK_HAS_IMGUI) && __has_include(<imgui.h>)
    void RenderOverlay() const
    {
        using namespace Spark::Ui::Sdk;
        const auto* viewport = ImGui::GetMainViewport();
        auto* draw = ImGui::GetBackgroundDrawList();
        if (!viewport || !draw || viewport->Size.x <= 0 || viewport->Size.y <= 0)
            return;

        const auto* theme = Runtime();
        const float scale = theme && theme->scale > 0 ? theme->scale : 1.0f;
        const auto text = Color(UiRole::Text, kFallbackSuccess);
        const auto accent = Color(m_paused ? UiRole::Warning : UiRole::Accent, kFallbackWarning);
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
             m_controlsLegendVisible ? "F1  Toggle controls     ESC  Host menu / pause     Source/  Edit GameModule.h"
                                     : "Press F1 to show controls");
    }
#endif

    Spark::IEngineContext* m_context = nullptr;
    Spark::ITemplateSceneService* m_scene = nullptr;
    Spark::TemplateSceneSessionId m_session = Spark::InvalidTemplateSceneSession;
    uint64_t m_updateCount = 0;
    float m_elapsedSeconds = 0.0f;
    float m_lastDeltaTime = 0.0f;
    Spark::TemplateEntityId m_previewCameraEntity = Spark::InvalidTemplateEntity;
    Spark::TemplateEntityId m_previewHudEntity = Spark::InvalidTemplateEntity;
    bool m_paused = false;
    bool m_controlsLegendHeld = false;
    bool m_controlsLegendVisible = true;
};
