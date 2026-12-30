#pragma once

#include <Spark/ModuleLog.h>
#include <Spark/SparkSDK.h>

#if defined(SPARK_HAS_IMGUI) && __has_include(<imgui.h>)
#include <Spark/TemplateHud.h>
#include <Spark/UiTheme.h>
#include <imgui.h>
#endif

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <numbers>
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
        OnUnload();
        m_context = context;
        ResetCamera();
        m_elapsedSeconds = 0.0f;
        m_frameCount = 0;
        m_lastDeltaTime = 0.0f;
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
        return true;
    }

    void OnUnload() override
    {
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

        // Bound simulation work after stalls; invalid frame times above advance nothing.
        deltaTime = std::min(deltaTime, 0.25f);

        ++m_frameCount;
        m_lastDeltaTime = deltaTime;
        m_elapsedSeconds += deltaTime;
        UpdateRuntimeInput(deltaTime);
        SyncRuntimeState();
    }

    void OnRender() override
    {
        if (m_scene)
        {
            m_scene->RenderSession(m_session, m_cameraEntity);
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
        m_camera.yawDegrees += yawDeltaDegrees;
        m_camera.pitchDegrees = std::clamp(m_camera.pitchDegrees + pitchDeltaDegrees, -89.0f, 89.0f);
    }

    void SetMoveSpeed(float speed)
    {
        if (std::isfinite(speed))
        {
            m_camera.moveSpeed = std::clamp(speed, 0.5f, 50.0f);
        }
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
        char buf[256];
        std::snprintf(buf, sizeof(buf),
                      "Blank3D | Scene: %s | Frames: %llu | FPS: %.0f | Cam: (%.1f, %.1f, %.1f) Yaw:%.0f Pitch:%.0f",
                      m_scene && m_scene->IsSessionActive(m_session) ? "Default" : "Headless",
                      static_cast<unsigned long long>(m_frameCount), GetEstimatedFps(), m_camera.x, m_camera.y,
                      m_camera.z, m_camera.yawDegrees, m_camera.pitchDegrees);
        return buf;
    }

  private:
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
        m_cameraEntity = m_scene->FindEntity(m_session, "Main Camera");
        Spark::TemplateTransform camera{};
        if (!m_scene->HasCamera(m_session, m_cameraEntity) || !m_scene->GetTransform(m_session, m_cameraEntity, camera))
        {
            return false;
        }
        // Keep the authored composition as the fly camera's reset pose.
        m_cameraSpawn = {camera.posX, camera.posY, camera.posZ, camera.rotY, camera.rotX, 5.0f};
        ResetCamera();
        return true;
    }

    /** Yaw-relative fly integration shared by the public Move() and the live input path. */
    void IntegrateMove(float forward, float right, float vertical, float deltaTime)
    {
        const float yaw = m_camera.yawDegrees * (std::numbers::pi_v<float> / 180.0f);
        m_camera.x += (forward * std::sin(yaw) + right * std::cos(yaw)) * m_camera.moveSpeed * deltaTime;
        m_camera.z += (forward * std::cos(yaw) - right * std::sin(yaw)) * m_camera.moveSpeed * deltaTime;
        m_camera.y += vertical * m_camera.moveSpeed * deltaTime;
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
        m_scene->SetTransform(m_session, m_cameraEntity, camera);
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
                                                   {"F1", "Toggle Controls"}},
                                                  m_controlsLegendVisible);
    }
#endif

    Spark::IEngineContext* m_context = nullptr;
    Spark::ITemplateSceneService* m_scene = nullptr;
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
