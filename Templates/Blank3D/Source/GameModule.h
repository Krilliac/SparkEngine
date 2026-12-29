#pragma once

#include <Spark/SparkSDK.h>

#include "Game/TemplateRuntime.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>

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
        m_context = context;
        ResetCamera();
        m_elapsedSeconds = 0.0f;
        m_frameCount = 0;
        m_lastDeltaTime = 0.0f;
        m_resetHeld = false;
        m_controlsLegendHeld = false;
        m_controlsLegendVisible = true;
        if (!m_runtime.Load(context, "Blank3D", {"Startup.sparkscene", "Scenes/Default.sparkscene"},
                            [this](const Spark::Templates::TemplateRuntimeScene& scene)
                            {
                                // Required: the fly camera. The authored props and the fill light are
                                // composition guides an author may rename or delete, so a missing one
                                // warns and degrades the preview instead of refusing the load.
                                m_cameraEntity = scene.Find("Main Camera");
                                if (!scene.Get<Transform>(m_cameraEntity) || !scene.Get<Camera>(m_cameraEntity))
                                    return false;

                                for (const char* prop : {"Starter Cube", "Scale Study - Tall", "Scale Study - Wide",
                                                         "Composition Arch - Left", "Composition Arch - Right",
                                                         "Composition Arch - Lintel"})
                                {
                                    const uint32_t entity = scene.Find(prop);
                                    if (!scene.Get<Transform>(entity) || !scene.Get<MeshRenderer>(entity))
                                        SPARK_LOG_WARN(Spark::LogCategory::Game,
                                                       "Blank3D scene has no usable '%s' composition prop", prop);
                                }
                                const uint32_t fillLight = scene.Find("Composition Fill Light");
                                if (!scene.Get<Transform>(fillLight) || !scene.Get<LightComponent>(fillLight))
                                    SPARK_LOG_WARN(Spark::LogCategory::Game,
                                                   "Blank3D scene has no usable 'Composition Fill Light'");
                                return true;
                            }))
            return false;
        if (m_runtime.IsActive() && m_runtime.GetGraphics())
            m_hudEntity = m_runtime.CreateSprite("Blank3D Transform HUD", "Assets/blank3d_runtime_sheet.png",
                                                 Spark::Templates::TemplateRuntimeScene::SheetCell(0, 0));
        SyncRuntimeState();
        return true;
    }

    void OnUnload() override
    {
        m_runtime.Unload();
        m_cameraEntity = Spark::Templates::TemplateRuntimeScene::InvalidEntity;
        m_hudEntity = Spark::Templates::TemplateRuntimeScene::InvalidEntity;
        m_controlsLegendHeld = false;
        m_context = nullptr;
    }

    bool SupportsHotReload() const override { return false; }

    void OnUpdate(float deltaTime) override
    {
        if (!std::isfinite(deltaTime) || deltaTime <= 0.0f)
            return;
        ++m_frameCount;
        m_lastDeltaTime = deltaTime;
        m_elapsedSeconds += deltaTime;
        UpdateRuntimeInput(deltaTime);
        SyncRuntimeState();
    }

    void OnRender() override { m_runtime.Render(m_cameraEntity); }
    void OnResize(int width, int height) override { m_runtime.Resize(width, height); }

    void OnImGui() override
    {
#ifdef SPARK_HAS_IMGUI
        if (!m_runtime.IsActive() || ImGui::GetCurrentContext() == nullptr)
            return;
        RenderOverlay();
#endif
    }

    void Move(float forward, float right, float vertical, float deltaTime)
    {
        if (!std::isfinite(forward) || !std::isfinite(right) || !std::isfinite(vertical) || !std::isfinite(deltaTime) ||
            deltaTime <= 0.0f)
            return;
        IntegrateMove(forward, right, vertical, deltaTime);
    }

    void Look(float yawDeltaDegrees, float pitchDeltaDegrees)
    {
        if (!std::isfinite(yawDeltaDegrees) || !std::isfinite(pitchDeltaDegrees))
            return;
        m_camera.yawDegrees += yawDeltaDegrees;
        m_camera.pitchDegrees = std::clamp(m_camera.pitchDegrees + pitchDeltaDegrees, -89.0f, 89.0f);
    }

    void SetMoveSpeed(float speed)
    {
        if (std::isfinite(speed))
            m_camera.moveSpeed = std::clamp(speed, 0.5f, 50.0f);
    }

    void ResetCamera() { m_camera = {}; }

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
        char buf[256];
        std::snprintf(buf, sizeof(buf),
                      "Blank3D | Scene: %s | Frames: %llu | FPS: %.0f | Cam: (%.1f, %.1f, %.1f) Yaw:%.0f Pitch:%.0f",
                      m_runtime.IsActive() ? "Default" : "Headless", static_cast<unsigned long long>(m_frameCount),
                      GetEstimatedFps(), m_camera.x, m_camera.y, m_camera.z, m_camera.yawDegrees,
                      m_camera.pitchDegrees);
        return buf;
    }

  private:
    /** Yaw-relative fly integration shared by the public Move() and the live input path. */
    void IntegrateMove(float forward, float right, float vertical, float deltaTime)
    {
        const float yaw = DirectX::XMConvertToRadians(m_camera.yawDegrees);
        m_camera.x += (forward * std::sin(yaw) + right * std::cos(yaw)) * m_camera.moveSpeed * deltaTime;
        m_camera.z += (forward * std::cos(yaw) - right * std::sin(yaw)) * m_camera.moveSpeed * deltaTime;
        m_camera.y += vertical * m_camera.moveSpeed * deltaTime;
    }

    void UpdateRuntimeInput(float deltaTime)
    {
        InputManager* input = m_runtime.GetInput();
        if (!input)
            return;

        float forward = 0.0f;
        float right = 0.0f;
        float vertical = 0.0f;
        if (input->IsKeyDown('W'))
            forward += 1.0f;
        if (input->IsKeyDown('S'))
            forward -= 1.0f;
        if (input->IsKeyDown('D'))
            right += 1.0f;
        if (input->IsKeyDown('A'))
            right -= 1.0f;
        if (input->IsKeyDown('E'))
            vertical += 1.0f;
        if (input->IsKeyDown('Q'))
            vertical -= 1.0f;

        const float length = std::sqrt(forward * forward + right * right + vertical * vertical);
        if (length > 1.0f)
        {
            forward /= length;
            right /= length;
            vertical /= length;
        }
        IntegrateMove(forward, right, vertical, deltaTime);

        if (input->IsMouseButtonDown(1))
        {
            const MousePoint delta = input->GetMouseDelta();
            Look(static_cast<float>(delta.x) * 0.12f, static_cast<float>(delta.y) * 0.12f);
        }
        const bool resetDown = input->IsKeyDown('R');
        if (resetDown && !m_resetHeld)
            ResetCamera();
        m_resetHeld = resetDown;

        const bool legendDown = input->IsKeyDown(VK_F1);
        if (legendDown && !m_controlsLegendHeld)
            ToggleControlsLegend();
        m_controlsLegendHeld = legendDown;
    }

    void SyncRuntimeState()
    {
        m_runtime.SetTransform(m_cameraEntity, {m_camera.x, m_camera.y, m_camera.z},
                               {m_camera.pitchDegrees, m_camera.yawDegrees, 0.0f});
        m_runtime.PlaceHud(m_cameraEntity, m_hudEntity, -0.12f, 0.08f, 0.32f, 0.055f, 0.055f);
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
                                                   {"F1", "Toggle Controls"}},
                                                  m_controlsLegendVisible);
    }
#endif

    Spark::IEngineContext* m_context = nullptr;
    Spark::Templates::TemplateRuntimeScene m_runtime;
    Blank3DCameraState m_camera;
    uint64_t m_frameCount = 0;
    float m_lastDeltaTime = 0.0f;
    float m_elapsedSeconds = 0.0f;
    uint32_t m_cameraEntity = Spark::Templates::TemplateRuntimeScene::InvalidEntity;
    uint32_t m_hudEntity = Spark::Templates::TemplateRuntimeScene::InvalidEntity;
    bool m_resetHeld = false;
    bool m_controlsLegendHeld = false;
    bool m_controlsLegendVisible = true;
};
