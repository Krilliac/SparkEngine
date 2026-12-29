#pragma once

#include <Spark/SparkSDK.h>

#include "Game/TemplateRuntime.h"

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
        m_context = context;
        m_updateCount = 0;
        m_elapsedSeconds = 0.0f;
        m_lastDeltaTime = 0.0f;
        m_paused = false;
        m_controlsLegendHeld = false;
        m_controlsLegendVisible = true;
        ResetPreviewHandles();

        const bool graphicalRun = context && context->GetGraphics();
        const auto contract = [this](const Spark::Templates::TemplateRuntimeScene& scene)
        {
            // Required: the camera this module renders through. Everything else is
            // decorative and only degrades the preview when an author removes it.
            m_previewCameraEntity = scene.Find("Preview Camera");
            if (!scene.Get<Transform>(m_previewCameraEntity) || !scene.Get<Camera>(m_previewCameraEntity))
                return false;

            // Decoration: nothing outside this contract drives the props or the
            // light, so a missing one only warns instead of being tracked.
            WarnOnMissingVisual(scene, "Preview Ground");
            WarnOnMissingVisual(scene, "Preview Origin");
            const uint32_t light = scene.Find("Preview Light");
            if (!scene.Get<Transform>(light) || !scene.Get<LightComponent>(light))
                SPARK_LOG_WARN(Spark::LogCategory::Game,
                               "EmptyProject scene has no usable 'Preview Light'; the preview stays unlit");
            return true;
        };

        // The runtime preview is the scene this module drives whether or not a
        // graphics device exists; a cooked Startup.sparkscene is the fallback.
        // Scenes/Default.sparkscene is deliberately NOT a candidate: it is the
        // empty authoring scene the editor opens, and an empty scene can never
        // satisfy the 'Preview Camera' contract above, so listing it only
        // pretended to offer a fallback that could never be taken.
        const bool loaded = m_runtime.Load(context, "EmptyProject",
                                           {"Scenes/RuntimePreview.sparkscene", "Startup.sparkscene"}, contract);
        if (!loaded)
        {
            ResetPreviewHandles();
            m_context = nullptr;
            return false;
        }

        if (graphicalRun && m_runtime.IsActive())
        {
            m_previewHudEntity = m_runtime.CreateSprite(
                "EmptyProject Starter HUD", "Assets/empty_project_runtime_sheet.png",
                Spark::Templates::TemplateRuntimeScene::SheetCell(0, 0), {0.75f, 0.9f, 1.0f, 0.92f});
            PlacePreviewHud();
        }
        return true;
    }

    void OnUnload() override
    {
        m_runtime.Unload();
        ResetPreviewHandles();
        m_controlsLegendHeld = false;
        m_context = nullptr;
        m_paused = false;
    }

    void OnUpdate(float deltaTime) override
    {
        UpdateControlsLegendToggle();
        if (m_paused || !std::isfinite(deltaTime) || deltaTime <= 0.0f)
            return;
        ++m_updateCount;
        m_lastDeltaTime = deltaTime;
        m_elapsedSeconds += deltaTime;
    }

    void OnPause() override { m_paused = true; }
    void OnResume() override { m_paused = false; }
    void OnRender() override { m_runtime.Render(m_previewCameraEntity); }
    void OnResize(int width, int height) override
    {
        m_runtime.Resize(width, height);
        PlacePreviewHud();
    }
    void OnImGui() override
    {
#ifdef SPARK_HAS_IMGUI
        if (!m_runtime.IsActive() || ImGui::GetCurrentContext() == nullptr)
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
    [[nodiscard]] bool IsPreviewActive() const
    {
        return m_previewCameraEntity != Spark::Templates::TemplateRuntimeScene::InvalidEntity;
    }
    [[nodiscard]] bool IsControlsLegendVisible() const { return m_controlsLegendVisible; }
    void SetControlsLegendVisible(bool visible) { m_controlsLegendVisible = visible; }
    void ToggleControlsLegend() { m_controlsLegendVisible = !m_controlsLegendVisible; }

    [[nodiscard]] std::string FormatHudSummary() const
    {
        const Transform* cam = m_runtime.Get<Transform>(m_previewCameraEntity);
        const DirectX::XMFLOAT3 pos = cam ? cam->position : DirectX::XMFLOAT3{0.0f, 0.0f, 0.0f};
        char buf[256];
        std::snprintf(buf, sizeof(buf),
                      "EmptyProject | Scene: %s | Frames: %llu | FPS: %.0f | Cam: (%.1f, %.1f, %.1f) | %s",
                      IsPreviewActive() ? "RuntimePreview" : "Headless", static_cast<unsigned long long>(m_updateCount),
                      GetEstimatedFps(), pos.x, pos.y, pos.z, m_paused ? "Paused" : "Active");
        return buf;
    }

  private:
    static void WarnOnMissingVisual(const Spark::Templates::TemplateRuntimeScene& scene, const char* name)
    {
        const uint32_t entity = scene.Find(name);
        if (scene.Get<Transform>(entity) && scene.Get<MeshRenderer>(entity))
            return;
        SPARK_LOG_WARN(Spark::LogCategory::Game, "EmptyProject scene has no usable '%s' preview prop", name);
    }

    void UpdateControlsLegendToggle()
    {
        InputManager* input = m_runtime.GetInput();
        if (!input)
            return;
        const bool legendDown = input->IsKeyDown(VK_F1);
        if (legendDown && !m_controlsLegendHeld)
            ToggleControlsLegend();
        m_controlsLegendHeld = legendDown;
    }

    void PlacePreviewHud()
    {
        m_runtime.PlaceHud(m_previewCameraEntity, m_previewHudEntity, -0.13f, 0.085f, 0.32f, 0.06f, 0.06f);
    }

    void ResetPreviewHandles()
    {
        constexpr uint32_t invalid = Spark::Templates::TemplateRuntimeScene::InvalidEntity;
        m_previewCameraEntity = invalid;
        m_previewHudEntity = invalid;
    }

#ifdef SPARK_HAS_IMGUI
    void RenderOverlay() const
    {
        using Spark::Ui::Sdk::HudFont;
        using Spark::Ui::Sdk::HudFontBold;

        const ImGuiViewport* vp = ImGui::GetMainViewport();
        if (!vp || vp->Size.x <= 0.0f || vp->Size.y <= 0.0f)
            return;
        ImDrawList* dl = ImGui::GetBackgroundDrawList();
        if (!dl)
            return;

        const Spark::Templates::Hud::OverlayPalette p = Spark::Templates::Hud::CurrentPalette();
        const float margin = p.Px(18.0f);
        const float cardW = p.Px(290.0f);
        const float cardH = p.Px(96.0f);
        const ImVec2 cardMin(vp->Pos.x + margin, vp->Pos.y + margin);
        const ImVec2 cardMax(cardMin.x + cardW, cardMin.y + cardH);
        Spark::Templates::Hud::DrawCard(dl, p, cardMin, cardMax, m_paused ? p.warn : p.accent);

        dl->AddText(HudFontBold(), p.Px(13.0f), ImVec2(cardMin.x + p.Px(12.0f), cardMin.y + p.Px(10.0f)),
                    m_paused ? p.warn : p.accent, "EMPTY PROJECT   |   PREVIEW");

        char perfBuf[96];
        std::snprintf(perfBuf, sizeof(perfBuf), "Frames: %llu   FPS: %.0f   %s",
                      static_cast<unsigned long long>(m_updateCount), GetEstimatedFps(),
                      m_paused ? "[PAUSED]" : "[ACTIVE]");
        dl->AddText(HudFont(), p.Px(12.0f), ImVec2(cardMin.x + p.Px(12.0f), cardMin.y + p.Px(34.0f)), p.text, perfBuf);

        const Transform* cam = m_runtime.Get<Transform>(m_previewCameraEntity);
        const DirectX::XMFLOAT3 pos = cam ? cam->position : DirectX::XMFLOAT3{0.0f, 0.0f, 0.0f};
        char poseBuf[96];
        std::snprintf(poseBuf, sizeof(poseBuf), "Camera Pose: (%.1f, %.1f, %.1f)", pos.x, pos.y, pos.z);
        dl->AddText(HudFont(), p.Px(11.0f), ImVec2(cardMin.x + p.Px(12.0f), cardMin.y + p.Px(58.0f)), p.muted, poseBuf);

        Spark::Templates::Hud::DrawControlsLegend(
            dl, p, vp, "STARTER CONTROLS [F1]",
            {{"F1", "Toggle Controls"}, {"ESC", "Host Menu / Pause"}, {"Source/", "Edit GameModule.h"}},
            m_controlsLegendVisible);
    }
#endif

    Spark::IEngineContext* m_context = nullptr;
    Spark::Templates::TemplateRuntimeScene m_runtime;
    uint64_t m_updateCount = 0;
    float m_elapsedSeconds = 0.0f;
    float m_lastDeltaTime = 0.0f;
    uint32_t m_previewCameraEntity = Spark::Templates::TemplateRuntimeScene::InvalidEntity;
    uint32_t m_previewHudEntity = Spark::Templates::TemplateRuntimeScene::InvalidEntity;
    bool m_paused = false;
    bool m_controlsLegendHeld = false;
    bool m_controlsLegendVisible = true;
};
